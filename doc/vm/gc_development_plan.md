# GC 开发计划与执行记录

依据：[Parallel Copy 与 CMS 设计](gc_parallel_copy_cms.md)。已从单 mutator 扩展为共享堆上的多 mutator；继续保留精确可更新根、常规老年代不搬迁，以及先正确性后优化的约束。`runtime_memory.md` 的 RawBuffer 尚无语言入口，本轮不增加 RawBuffer API；资源释放不能使用 Minor GC 的局部可达性结果。

## 实施顺序

| 阶段 | 工作与代码边界 | 验收门槛 | 状态 |
| --- | --- | --- | --- |
| 0 运行时协议 | scoped roots/handles；单 mutator 注册；协调线程；epoch 请求、指令轮询、条件等待；native 与退出生命周期 | 搬迁更新临时根；无分配轮询响应外部请求；连续 epoch、不丢通知；异常关闭 | 已完成 |
| 1 布局与访问 | 连续年轻 arena；固定长度内联原子引用槽位；老年代页、块目录、BOT；统一写屏障和发布 | 所有对象类型复制；内部地址定位；拆分合并；写入口审计 | 已完成 |
| 2 单 worker 分代 | Eden/双 Survivor；年龄晋升；独立卡表；helper 根改造；分配慢路径；全堆追踪、预留、OOM | 跨代引用持续保活；环与别名；小堆内指令中回收；搬迁前失败可恢复 | 已完成 |
| 3 Parallel Copy | 常驻 worker；原子转发；非重叠任务、在途计数；复制前资源预留与 fatal 唤醒 | worker 1/2/4 差分；自环、深链、宽图；复制异常不会挂起或重用损坏堆 | 已完成 |
| 4 CMS | 初始标记、并发标记、插入屏障、remark、并发 sweep；与 Minor GC 握手；新分配身份保护 | 标记期间引用改写、晋升与新对象出边；sweep 复用；无分配 remark；关闭不死锁 | 已完成 |
| 5 测量与验证 | 配置与事件统计；确定性回归；地址/未定义行为/线程检查；语言回归及可复现基准 | 记录实测结果、环境限制及优化边界，不预设多 worker 的收益 | 已完成 |
| 6 多 mutator 与 TLAB | 每线程根链与 TLAB；TLAB 预留、退休、eden epoch 失效；N 方安全点握手；detach 退休 TLAB；多线程压测 | 多 mutator 并发分配与回收；根完整；ASAN/TSAN；既有单 mutator 回归 | 已完成 |

每阶段完成实现和针对性检查后更新状态。完整构建与既有语言回归在布局和运行时接入后执行；并发算法以确定性可达性断言为主，sanitizer 为补充。

## 2026-11-05 共享库抽取（阶段 1–2）

已把 GC 空间、Parallel Copy worker 池和暂停/根协议抽到 `libmulang_gc` 共享库，`mulang-vm` 通过 RUNPATH 链接该库：

- `gc/` 包含 `YoungSpace`（Eden/Survivor）、`OldSpace`（页/块目录/BOT/卡表）、`GcWorkers`、`GcRuntime`、`Mutator`、`Tlab`、`GcScopedRoots`、`GcCore`；
- `GcCore` 持有空间、worker、TLAB 分配、`reserve/publish`、Minor/Full/CMS 编排和 `GcLayout` 表；`Heap` 继承它，只保留对象构造、`make_*`、`store`、`identity` 与 Layout 注册；
- `GcHost` 是 GC 库对宿主的抽象：`Heap` 实现 `retire_tlab`、Minor/Full/CMS 入口和 `cms_*` 状态，GC 库负责 epoch/停泊/根槽位/关闭；
- GC 库不包含 `object.hpp`，对象以 `void*` 传递，析构由 `GcDestroyFn` 回调；
- `Heap` 不再包含复制/CMS 编排，收集器通过 `GcLayout` 的 scan/ref_count/clone/payload/after_clone 回调访问对象；
- `bootstrap/install.sh` 会安装 `libmulang_gc.so*`；
- `ctest -R '^(gc|heap|vm-gc)'` 全部通过，`gc-bench` 冒烟通过；`ldd` 显示 VM 链接 `libmulang_gc.so`。

稳定 C ABI 已落地（`gc/include/mulang_gc/gc.h`，`gc-abi` 测试覆盖 Minor/Full 搬迁与根更新）。下一步提供 runtime 对象 helper，并让 AOT 使用同一套 allocation/barrier/poll 入口。

## 关键实现约束

- 分配入口在触发安全点之前注册其引用参数；多次分配 helper 还必须保护 receiver、中间结果和临时集合，恢复后重新定位内部槽位。
- C++ 构造函数逐类型复制对象，不 `memcpy` 原子或宿主容器。引用 payload 固定长度；字符串不可变且明确拥有其宿主存储。
- 正常 Minor GC 在转发前完成目标对象、任务容量及晋升空间预留。压力路径从真实根完整追踪，不能使用卡表证明老对象死亡。
- 分代卡表和 CMS 标记队列独立。初始化、晋升、内建 iterator、Cell、Record、Array 的写入均需覆盖。
- native 借用期间不强制搬迁；执行结束保留根并响应待完成暂停，再停止后台访问。

## 验证命令

```sh
cmake -S vm -B build/vm -DMULANG_VM_ENABLE_SDL=OFF
cmake --build build/vm -j 4
ctest --test-dir build/vm --output-on-failure
# sanitizer 使用独立 build 目录，避免污染正常构建
```

## 执行记录

- 初始审计：当前只有完整复制堆及一个阈值测试；普通对象引用槽位为裸指针，分配不会回收；设计指出的 NewArray、iterator next、bind_method 临时根问题均需在开放分配安全点之前修复。
- 工作区已有文档改动保持原样；新增本计划记录实现状态。

## 已交付的实现

- `gc_runtime.hpp/.cpp`：一个协调线程和一个 CMS 线程；请求按种类合并，通过单调 epoch、确认和带谓词的条件等待发布根与恢复。字节码、全局初始化、已审计分配入口、native 返回和关闭都会轮询。关闭期间仍参与 remark，返回值由 handle 保活。
- `object.hpp/.cpp`：`HeapRef` 以顺序一致原子访问堆引用，外部写入只能经 `Heap::store`；Array、Tuple、Record、Function、BuiltinFunction 的引用 payload 固定长度、内联在对象块中。String 和外部函数名不可变；字符串字节仍由宿主 `std::string` 明确拥有，搬迁前预复制宿主 payload，再逐类型构造，禁止 `memcpy`。
- `gc_space.hpp/.cpp`：连续 Eden 和双 Survivor；老年代按页提交，使用独立块目录、空闲块尺寸索引、每 512 字节一项的 BOT 和独立卡表。布局变更在堆元数据锁内完成，查询返回快照。空闲索引使用尺寸、页身份、偏移的唯一键，避免同尺寸空闲块释放时线性遍历。
- `heap.hpp/.cpp`：年龄晋升、大对象直接老年代、引用参数 roots、分配失败的 Minor/Full 重试、真实根全堆追踪、搬迁前资源预留、明确 OOM、搬迁后 fatal 禁止复用。Minor 保留仍有年轻目标的卡片，晋升与初始化补齐写屏障。
- `gc_workers.hpp/.cpp`：常驻可配置 worker 池，CAS 唯一转发，先发布后扫描，256 槽位的大对象分片，队列和在途计数共同确定终止，fatal 唤醒所有等待者。
- CMS：初始标记、并发标记、remark、并发 sweep；后台每批最多扫描 256 个槽位或处理一个 sweep 候选。候选分配身份边界保护新分配与晋升；标记队列只保存老对象。队列溢出禁止正常 sweep，改用全新完整追踪结果。

### 第一版的明确取舍

当前实现采用共享、有界、受锁保护的任务队列，以及暂停期间逐对象确定的搬迁目标。目标地址在 worker 启动前已保留，worker 不在复制核心竞争目标分配器。设计中的每 worker 动态领取私有块、局部队列与工作窃取作为后续优化保留；它们不作为本轮正确性交付的前置条件。

Minor 增加年轻代可达性预扫描，只沿年轻引用、真实根与脏卡来源追踪，避免为已经死亡的 Survivor 对象预留晋升块。这个串行预扫描增加一次年轻图遍历，换取搬迁前明确的资源上界和更低的预留开销。压力 Full GC 仍独立从真实根追踪整个对象图。

CMS 标记 epoch 保存在分配目录侧表中，尚未压缩成位图。所有堆原子访问维持顺序一致内存序；卡表粒度暂固定为 512 字节。默认一个 worker，不以可用 CPU 数直接推断最优并行度。

字符串 backing storage、目录与 GC 工作元数据仍有宿主分配，年轻 arena 的计费为对齐块尺寸并为字符串字节预留等量预算；该预算不等于进程 RSS。老年代达到上限或碎片无法提供连续块时允许 OOM；不支持老年代压缩、NativeSafe、任务级调度或类型卸载。RawBuffer/资源 registry 的语言入口仍属于独立功能。

## 写入与跨安全点审计

| 入口 | 保护与屏障 |
| --- | --- |
| StoreCell、StoreField、ArraySet | `Heap::store(owner, slot, value)` |
| iterator next | receiver 与返回值的 Handle；分配索引后重新取得 record，通过 store 写回 |
| Array.iter | receiver 的 Handle；创建索引后从 Handle 读取 receiver |
| NewArray | 固定长度临时元素 vector 在第一次子分配前注册 ScopedRoots |
| MakeRecord、MakeClosure、MakeArray、MakeTuple | Heap 入口注册引用参数 vector，分配恢复后读取已更新槽位 |
| bind_method | self cell 通过 Heap 的捕获参数根保护进入 closure；类型与方法表非移动 |
| 内建 native 调用 | receiver、参数副本和返回值分别根保护；返回时轮询 |
| 外部 ABI 调用 | NativeUnsafe 保留字符串借用；返回字符串在安全点前复制到独立宿主存储 |
| 初始化与晋升 | 发布或提交时记录初始老出边和老到年轻卡片 |
| 全局、frame 寄存器、handle | 普通根槽位；暂停后更新，CMS 初始标记和 remark 重扫 |

ScopedRoots 注册的 vector 在作用域内不可扩容。宿主未注册 mutator 时，Heap 不隐式搬迁普通 C++ 裸指针；Eden 溢出会使用非移动老年代，由宿主显式提交完整根进行回收。注册期间的显式回收须使用请求接口交给协调线程，不能从宿主并发调用底层回收方法。

## 配置与运行

可通过 `GcOptions` 为嵌入式 VM 配置，命令行 VM 也读取下列环境变量。所有容量单位为字节。

| 环境变量 | 默认值 | 含义 |
| --- | --- | --- |
| MULANG_GC_EDEN_BYTES | 4194304 | Eden 容量 |
| MULANG_GC_SURVIVOR_BYTES | 2097152 | 每个 Survivor 容量 |
| MULANG_GC_OLD_MAX_BYTES | 268435456 | 老年代提交上限 |
| MULANG_GC_LARGE_BYTES | 262144 | 直接进入老年代的阈值 |
| MULANG_GC_WORKERS | 1 | 常驻复制 worker 数，范围 1–64 |
| MULANG_GC_PROMOTION_AGE | 2 | 晋升年龄，范围 1–255 |
| MULANG_GC_CMS_TRIGGER | 0.65 | 老年代占上限比例触发 CMS，每 1024 次策略轮询检查一次 |
| MULANG_GC_LOG | 未设置 | 设置后向 stderr 输出 GC 事件和统计 |
| MULANG_GC_STRESS | 未设置 | 设置后每个可回收分配入口请求 Minor GC，用于验证 |
| MULANG_GC_NO_CMS | 未设置 | 设置后关闭自动 CMS，压力路径仍可全堆回收 |

统计包括安全点 epoch、mutator/CMS 确认等待、根枚举、预留、复制、提交、remark、各代占用、老年代最大空闲块、分配与晋升字节、复制数、卡片数、标记数、队列峰值、worker 工作时间及压力升级次数。基准另记录墙钟、CPU、RSS 与显式暂停分位数。统计是测量接口，不承诺暂停上界。

```sh
cmake -S vm -B build/vm-release -DMULANG_VM_ENABLE_SDL=OFF -DCMAKE_BUILD_TYPE=Release
cmake --build build/vm-release -j 4
ctest --test-dir build/vm-release --output-on-failure

# 参数：worker 数、short/rewrite/strings/graph、full 或 minor
build/vm-release/gc-bench 1 graph full
build/vm-release/gc-bench 1 graph minor
build/vm-release/gc-bench 2 graph minor
build/vm-release/gc-bench 4 graph minor
```

## 回归覆盖

- `gc-runtime-test`：请求先于等待、连续 epoch、无分配轮询、临时根更新、NativeUnsafe 延迟和返回轮询、重新注册与关闭。
- `gc-test`（worker 1/2/4）：BOT 全字节及随机拆分合并、非提交地址、所有可搬迁对象类型、metadata 稳定、自环/双向环/深链/宽图、别名、卡片保留与远端数组槽位、晋升出边、精确完整追踪与 Minor 图快照差分。
- 分配与故障：宿主分配失败注入后重试，临时元素集合保活，晋升预留 OOM 不改根、不遗留转发，最终 OOM 不执行字段赋值；复制 worker 异常和协调线程传播，fatal 堆拒绝 reset 和下一次注册。
- CMS：已扫描对象新增白目标、初始出边、新分配/sweep 身份、标记队列溢出完整追踪、Minor 中晋升、真实后台并发引用改写与无分配 remark。
- `vm-gc-test`：每次分配都请求回收，检查 500 个数组默认值、Array.iter、iterator.next、方法绑定、闭包、返回值与异常后重复 execute；覆盖 1/2/4 worker。
- 既有 heap、native TOML、Tau 项目及 Mulang 全部语言测试继续由 CTest 执行。SDL 仍按既有可选依赖规则跳过。

## 2026-10-15 测量记录

环境：Linux 6.6.10、aarch64、glibc 2.35、GCC 11.4，进程 CPU affinity 为 12 个 CPU；Release 构建。桌面和验证任务仍在运行，以下是单次初步样本，不是隔离机器上的稳定性能结论。原始数据：[CSV](gc_benchmark_20261015.csv)。

基准每组执行 30 轮、每轮 10000 次分配；`short` 只保留少量新对象，`rewrite` 改写大数组全部引用，`strings` 创建不可变字符串，`graph` 将新 Cell 连到此前的长寿命图。`full` 为本实现的单 worker STW 全堆完整追踪基准，并非仓库旧复制堆；`minor+cms` 启用本实现分代与后台 CMS。只有 graph 样本达到 CMS 触发阈值，其他样本不能用于声称 CMS 的并发收益。

| 负载 | full/1 墙钟 ms | minor/1 墙钟 ms | minor/2 墙钟 ms | minor/4 墙钟 ms | full/1 → minor/1 暂停 p95 ms |
| --- | --- | --- | --- | --- | --- |
| short | 34.32 | 33.12 | 33.06 | 40.21 | 0.82 → 0.50 |
| rewrite | 103.32 | 90.38 | 98.67 | 101.51 | 4.30 → 3.49 |
| strings | 222.45 | 213.25 | 190.74 | 235.88 | 5.88 → 4.85 |
| graph | 1432.43 | 1229.39 | 1842.89 | 1692.50 | 64.21 → 27.01 |

在此样本中，graph 单 worker 分代墙钟减少约 14%，显式暂停 p95 减少约 58%，峰值 RSS 从约 68 MiB 降至约 47 MiB；多 worker 在同一图上增加 CPU 和墙钟开销。strings 样本保留了更多 floating garbage，分代的托管占用约 4.18 MB，对照完整追踪约 2.16 MB。默认保留一个 worker；提高线程数需用实际负载测量。

分位数只涵盖每轮末显式请求的暂停，不涵盖分配慢路径自动暂停，也不等同于应用最大停顿；gc 事件统计用于进一步分解。以后优化私有块、局部任务队列、卡片扫描范围或原子内存序时，保留这些可达性差分与 CPU/RSS 对照。

编译器兼容性另用提交 `ddf4f15` 的原版 VM 做对照：编译含 `std.test` 的同一输入，产物均为 27104 字节，SHA-256 均为 `78fdc8b10c4fd38df4ed088d6facfe7331f084500768178d9ba7301863f1a779`。原版约 1.64 s，年轻代预扫描加入后的样本约 1.93 s；该样本仍存在约 18% 墙钟退化，不把 GC 架构升级描述为全面提速。

测量驱动的两处调整：

1. 采样显示同尺寸空闲块的释放搜索耗时占比很高；空闲索引改用尺寸、页身份、偏移唯一键，实现对数查找与删除，并只更新受拆分/合并影响的 BOT 区间。
2. 最初为全部年轻对象预留目标，死亡 Survivor 也会产生老年代目录操作。年轻图预扫描去除了这类无用晋升预留；同一编译样本从约 7.46 s 降至约 1.93 s，Tau 项目回归从超时降到约 18 s。

## 最终验收结果

- Release CTest：**9/9 通过**，总耗时 194.45 s；其中 Tau 项目 18.33 s、完整 Mulang 语言回归 166.37 s。图形用例按既有依赖规则跳过，CTest 的语言入口整体通过。
- ASan + UBSan（开启泄漏检测和遇错终止）：GC 专项 **5/5 通过**，36.04 s。
- TSan（遇到数据竞争终止）：GC 专项 **5/5 通过**，81.80 s。
- 以上 GC 专项包含 VM 强制分配回收、worker 1/2/4 的图差分、CMS 并发及 OOM/fatal 路径。
- 命令行小堆与日志冒烟：Eden/Survivor 各 4096 字节，含 std.test 的产物执行通过，输出正常，stderr 中包含安全点 epoch、Minor GC、卡片和暂停分解统计。
- `git diff --check` 通过。用户原有文档修改保持原样。

Sanitizer 可复现配置（分别使用独立构建目录）：

```sh
cmake -S vm -B build/vm-asan -DMULANG_VM_ENABLE_SDL=OFF -DCMAKE_BUILD_TYPE=RelWithDebInfo \
  -DCMAKE_CXX_FLAGS="-fsanitize=address,undefined -fno-omit-frame-pointer" \
  -DCMAKE_EXE_LINKER_FLAGS="-fsanitize=address,undefined"
cmake --build build/vm-asan -j 4 --target gc-test gc-runtime-test vm-gc-test
ASAN_OPTIONS=detect_leaks=1:halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1 \
  ctest --test-dir build/vm-asan -R 'gc-' --output-on-failure

cmake -S vm -B build/vm-tsan -DMULANG_VM_ENABLE_SDL=OFF -DCMAKE_BUILD_TYPE=RelWithDebInfo \
  -DCMAKE_CXX_FLAGS="-fsanitize=thread -fno-omit-frame-pointer" \
  -DCMAKE_EXE_LINKER_FLAGS="-fsanitize=thread"
cmake --build build/vm-tsan -j 4 --target gc-test gc-runtime-test vm-gc-test
TSAN_OPTIONS=halt_on_error=1 ctest --test-dir build/vm-tsan -R 'gc-' --output-on-failure
```
