# MuLang VM Parallel Copy 与 CMS 设计

状态：设计草案。本文使用 LLM 辅助整理。

MuLang VM 的目标回收组合是：年轻代采用暂停 mutator 的 Parallel Copy，老年代采用常规周期不搬动对象的 Concurrent Mark Sweep，简称 CMS。第一阶段保持一个执行字节码的 mutator，使用多个 GC worker 并行复制年轻对象，并为以后增加 mutator 留出注册、根枚举和分配接口。正确性与可实现性优先，暂停和吞吐优化由测量驱动。

本文定义目标架构、正确性条件、失败处理和分阶段验收，不改变当前 VM 实现。HotSpot 的参考组合是 ParNew 加 CMS；这里的 Parallel Copy 指算法，不指 HotSpot 的 `UseParallelGC` 收集器。

## 1 主要设计结论

| 问题 | 设计选择 | 原因与边界 |
| --- | --- | --- |
| 是否需要新建执行程序的线程 | 当前执行 `VM::execute` 的线程注册为 mutator | 保持现有调用方式与 UI 线程归属，不必为角色命名增加线程 |
| GC 如何组织 | 一个协调线程、一个 CMS 后台线程、一个常驻 worker 池 | 协调线程执行暂停协议；worker 并行处理年轻代；CMS 与程序并发执行 |
| 年轻代是否并发回收 | 不并发，使用 STW Parallel Copy | 复制期间暂停 mutator 与 CMS，避免引入并发搬迁的读屏障 |
| 老年代是否搬动 | 常规 CMS 周期不搬动 | 简化并发扫描；碎片和分配失败必须有明确处理 |
| CMS 标记如何追踪修改 | 第一版采用保守的 incremental update 插入屏障 | 对标记期间写入堆槽位的老年代目标引用补标记，不混用 SATB 删除屏障 |
| 是否照搬 HotSpot 卡表与 mod union | 分代 remembered set 与 CMS 补标记分开实现 | 避免 Minor GC 清理卡表时丢失 CMS 所需的修改记录 |
| 是否先实现低暂停优化 | 先保证根、发布、屏障、失败路径正确 | 并发预清理、并行 CMS 标记等后续再评估 |
| 失败时是否必然压缩老年代 | 第一版不要求压缩，先 STW 完整追踪、扩容或明确 OOM | 非移动 mark sweep 无法保证消除碎片；后续压缩需要独立设计 |

CMS 有初始标记和重新标记两个 STW 阶段，并发阶段也会消耗 CPU 和内存带宽。引入专门线程建立的是协作架构，不保证应用立即更快，也不消除所有暂停。

## 2 当前 VM 的基础与缺口

以下历史事实对应 MuLang 提交 `93b4668` 中的 VM 源码；已有编译器工作区改动不属于本设计范围。

当前实现已从单 mutator 扩展到同一共享堆上的多个 mutator：每线程独立根链、TLAB 分配和 N 方安全点握手已经落地，具体以 [`gc_runtime.hpp`](../../vm/include/mulang_vm/gc_runtime.hpp) 与 [`heap.cpp`](../../vm/src/heap.cpp) 为准。下面关于早期单执行线程的描述保留为演进背景。

### 当前是单执行线程的完整复制回收

[`heap.cpp`](../../vm/src/heap.cpp) 中，`Heap::allocate` 为每个对象创建 `unique_ptr`，由 `active_space_` 统一持有。`collect_garbage` 把现有对象集合转为 `from_space_`，从根开始调用 `evacuate` 克隆对象，再顺序扫描新集合，最后释放旧集合。

这已经具备复制、转发与引用更新的基本语义，但两个 space 是宿主对象集合，不是连续内存半空间。当前回收没有年轻代与老年代之分；`allocated_bytes_` 是对象及部分宿主 payload 的估算，不等于一个受限 GC arena 的实际占用。

[`vm.cpp`](../../vm/src/vm.cpp) 在全局初始化和每条指令前调用 `maybe_collect`。根来自全局槽位和所有活动 frame 的寄存器，适合作为第一版精确根枚举入口。它扫描的是所有寄存器槽位，尚未利用寄存器活跃性缩小根集合。

### 当前分配失败与临时根的核查

当前 `Heap::allocate` 不检查 GC 阈值，也不触发回收或重试。它先通过 `std::make_unique` 构造对象，再计入堆对象集合并返回。宿主分配失败会抛出 `std::bad_alloc`，沿执行路径传播；命令行入口捕获异常并退出。默认 4 MiB 是回收触发阈值，不是受限堆容量，一条指令可以分配到远超阈值才进入下一次回收检查。

对于 `A.field = new B()`，已有寄存器根在指令边界回收时会被更新；B 成功分配并存入寄存器后，字段写入也能取得更新后的引用。如果 B 分配失败，该字段写入尚未执行，原字段保持不变。当前核查没有复现“分配 B 中途发生 GC，导致 A 的局部地址失效”的现存执行路径，因为分配入口目前不会触发 GC。

这一保证依赖整条指令内部不回收。当前没有可供运行时 helper 使用的 scoped handle 根集合；局部 `ObjPtr`、C++ 对象引用和 `std::vector<ObjPtr>` 不会自动参与 `VM::roots_do`。

| 机制 | 当前 MuLang | HotSpot 8 |
| --- | --- | --- |
| 分配失败 | 宿主异常传播，缺少 GC 后重试 | 分配慢路径提交 VM GC 操作，回收后重试，必要时扩容或进入 OOM 路径 |
| VM 内部临时引用 | 依赖指令内部不回收，普通 C++ 局部引用不入根 | 跨安全点使用 Handle 等可更新根机制 |
| 执行中的程序引用 | 当前全局槽位和 frame 寄存器 | 解释器局部变量与操作数栈的引用映射，编译代码的 OopMap |
| 对象初始化 | C++ 构造完成后加入堆对象集合 | 原始内存建立零初始化和类型布局，再进入可扫描状态；语言构造可继续跨安全点 |

以下入口在引入分配中 GC 前必须改造：

| 入口 | 当前临时状态 | 分配中 GC 的风险 |
| --- | --- | --- |
| `NewArray` | 已创建的默认值暂存在局部 `items`，最后才生成数组并写入寄存器 | 临时元素没有根，可能被回收；局部容器中的旧地址也不会自动更新 |
| `native_array_iter_next` | 保存 `RecordObj& iter` 与局部 `value`，随后分配新的索引对象 | 分配若搬迁对象，旧 `iter` 仍被用于写入，返回的 `value` 也可能失效 |
| `bind_method` | 临时创建 `self_cell`，再分配捕获它的 closure | 第二次分配若回收，尚未入根的 cell 与 capture 参数可能失效 |
| `MakeRecord`、`MakeClosure` 等 | 将寄存器引用复制到局部 fields 或 captures | 即使原寄存器已更新，局部副本也不会随之更新 |

因此，分配失败恢复和临时根保护必须配套交付。不能只在 `Heap::allocate` 中增加 `collect_garbage`，也不能只依赖原寄存器保活对象而继续使用已缓存的旧地址。

### 当前行为的最小验证

使用独立临时 C++ 程序直接链接当前 VM 源码，在 ASan 与 UBSan 下完成以下核查；泄漏检测关闭。这些结果验证现有行为，不替代未来分配慢路径的正式回归测试。

| 场景 | 操作 | 核查结果 |
| --- | --- | --- |
| 分配失败 | 超过阈值后，为 B 的首次宿主分配注入 bad_alloc | 异常传播，不自动 GC 重试，A 的原字段和地址保持不变 |
| 既有对象图搬迁 | 仅把 A 注册为根，显式回收 A 与其引用的 B | A 地址被更新，A 到 B 的引用及 B 内容保持正确 |
| 单指令大量分配 | 执行 AllocCell、LoadConst、NewArray、StoreCell、Return，数组含 200000 个 Int 默认值 | NewArray 内超过默认阈值，下一指令前回收仍保留 A、B 与所有数组元素 |

核查程序未加入仓库测试套件。正式测试需要增加可控的分配失败、分配安全点和搬迁调度钩子，覆盖每个 helper 跨安全点的中间状态。

### 当前对象不能直接做并发扫描或按字节搬迁

[`object.hpp`](../../vm/include/mulang_vm/object.hpp) 中的 `ArrayObj`、`RecordObj`、`FunctionObj` 等含有 `std::vector<ObjPtr>`，字符串含有 `std::string`。当前 `clone_object` 使用具体类型的构造函数复制这些成员。

因此，不能把现有对象直接改成 `memcpy`；那会破坏 C++ 对象、容器及其内存所有权。也不能让 CMS 直接读取现有普通 `ObjPtr` 字段，同时让 mutator 写入它们：即使机器上的指针读写看起来不可分割，C++ 层面仍会产生数据竞争。

现有 `OopIterator` 与 `OopClosure` 的扫描抽象可以保留概念，但 `ObjPtr*` 访问接口需要区分根槽位与并发可访问的堆引用槽位。

### 已知需要屏障覆盖的写入

| 写入入口 | 当前行为 | 目标规则 |
| --- | --- | --- |
| `StoreCell` | 直接写 `CellObj::value` | 统一堆引用写接口 |
| `StoreField` | 直接写 record 字段 | 统一堆引用写接口 |
| `ArraySet` | 直接写数组元素 | 统一堆引用写接口 |
| 内建数组迭代器 `next` | 直接更新 iterator record 的索引对象引用 | 同样经过堆引用写接口 |
| 构造对象与闭包 | 构造时批量安装引用 | 初始化与发布协议负责等价的屏障工作 |
| GC 晋升与复制 | 当前仅完整复制 | 晋升需要补 remembered set 与 CMS 记录 |
| `StoreGlobal` 与寄存器赋值 | 直接写根槽位 | 第一版通过初始标记与 remark 重扫根保证正确性 |

屏障不能只覆盖字节码 opcode。内建方法、批量初始化和 GC 自己安装的引用也需要统一审计。

## 3 必须维持的正确性条件

1. **根完整且可更新。** 所有跨越可搬迁安全点的 VM 引用都存在于可枚举槽位或 handle 中；不能仅留在 C++ 局部裸指针里。
2. **复制前已暂停所有相关访问者。** mutator 和可能读取年轻代引用的 CMS 扫描线程都确认暂停，GC worker 才能搬迁。
3. **每个源对象只有一个最终副本。** 多 worker 竞争复制时，通过原子转发状态确定唯一目标，别名和对象身份保持一致。
4. **老到年轻的引用不会漏扫。** 每次 Minor GC 都扫描根与 remembered set，并保留仍指向年轻代的记录。
5. **并发标记不漏掉新增可达路径。** CMS 插入屏障、初始根、remark 根和年轻代重扫共同保证这一点。
6. **未初始化对象不可被扫描。** 分配、初始化、发布、回收使用可区分的状态；对象尺寸和引用布局在发布后稳定。
7. **并发访问符合 C++ 内存模型。** 堆引用通过原子接口访问，队列、位图和分配元数据通过规定的同步协议访问。
8. **移动开始后不能直接撤退。** 发布转发或修改根之后，不能因空间不足而直接恢复 mutator；正常复制路径必须已有足够资源。
9. **资源回收以对应完整可达性证明为依据。** Minor GC 的年轻代结果不能决定整个堆外资源表的生死。

## 4 堆布局与对象表示

### 目标分区

```text
Managed Heap
  Young Generation
    Eden
    Survivor A
    Survivor B
  Old Generation
    Pages and free blocks
    Allocation metadata
    Block Offset Table
    CMS mark bitmap
    Generational card table

Nonmoving Metadata
  Type descriptors and method tables
  Stable Bool and Unit objects

External Resource Registry
  Stable resource IDs and host resource entries
```

年轻对象通常在 Eden 分配；Minor GC 把存活对象复制到空闲 Survivor，或按年龄、大小与 Survivor 容量晋升老年代。完成后交换两个 Survivor 的角色。

老年代使用按页管理的空闲块。第一版可采用受锁保护的 size class 空闲链表与合并相邻空闲块，先确保并发分配和 sweep 的所有权正确，不要求无锁分配。

元数据保持非移动。第一版不支持类型卸载；类型描述符不持有普通可回收对象引用。若未来增加这种引用，必须把它们纳入根与屏障协议。大型字符串和引用数组可以按可配置阈值直接进入老年代，避免反复复制；阈值由分配与存活统计决定。

### 对象布局迁移

每个堆对象在类型标签之后有一个 64 位 mark word，集中保存搬动与身份状态：

```text
bits 1..0    tag：00 normal，01 forwarded，10 copying，11 reserved
bits 9..2    age：晋升年龄，0..255
bits 63..10  identity：54 位懒分配身份，0 表示未分配
```

- 新对象的 mark word 全为零：normal、age 0、无 identity。
- 复制回收先把源对象 CAS 成 copying，再把目标地址写成 forwarded；目标对象继承 identity，并按晋升规则更新 age。因此 identity 和年龄状态跨回收保持稳定。
- `identity` 在第一次需要时由 CAS 懒分配，进程内唯一；它不表示语言层可见的哈希，只用于对象图复制映射和后续身份语义。
- CMS 标记位、老年代分配目录和卡表仍放在侧表，不进入 mark word；mark word 只保存搬动与身份必需的字段。
- 堆对象至少按 `alignof(std::max_align_t)` 对齐，低两位可用于 tag。实现以静态断言要求 64 位宿主和 lock-free 的 64 位原子。

引用数组、record 字段与 closure captures 使用固定长度的引用存储；字符串字节保持不可变。GC 管理的 payload 尽量与对象内联，或通过明确拥有的稳定存储表示。禁止在对象发布后任意改变引用数组长度或搬动其 backing storage；动态集合的扩容通过安装新的 backing 对象表达。

这不要求立即取消所有虚函数。可以先保留按类型扫描的抽象，逐步迁移分配与槽位表示。但连续年轻代、对象边界枚举和可并发访问的槽位，是目标分代回收启用前的交付项。

保留现有容器、让 worker 通过类型构造函数克隆对象，也能作为 STW 并行正确性原型。不过它仍依赖宿主分配和 payload 深拷贝，不用于推断连续 nursery 的吞吐收益。

### TLAB 分配

每个 mutator 从 eden 预留一块 TLAB，在本地 bump 分配，避免每次分配都竞争 eden 锁。对象先记录在线程局部的 `objects` 列表；在响应安全点之前，mutator 必须退休当前 TLAB，把对象合并进 eden 的全局对象表，否则这些对象对收集器不可见。

- TLAB 用尽时在 eden 锁内重新预留；预留失败再由分配安全点请求回收，仍失败则退到不移动的老年代。
- 一次 minor 或 full 回收清空 eden 后递增 eden epoch；mutator 恢复执行时发现 epoch 变化就丢弃旧 TLAB 并重新领取。
- `detach` 也必须退休 TLAB，即使当时没有待处理的 GC 周期；否则已脱离 mutator 的对象可能仍被老对象引用，却不进入 eden 对象表。
- 退休只丢失 TLAB 尾部未使用的空间，上界是 `线程数 × TLAB 大小`；这是可接受的代价。

### 引用槽位与发布

| 存储 | 并发访问规则 |
| --- | --- |
| frame 寄存器、全局变量、临时根 handle | mutator 运行时归 mutator；GC 仅在其暂停后访问，可继续使用普通根槽位 |
| 已发布对象中的引用 | mutator、CMS 和 GC 通过原子引用槽位接口访问，禁止混入普通读写 |
| 对象长度、类型、引用布局 | 初始化后不变，通过对象发布协议保证可见 |
| CMS 标记位与分配目录 | 使用同步后的侧表，不能依赖普通容器并发迭代 |

第一版原子引用读写使用保守的顺序一致语义，队列使用互斥锁；验证完整算法后再逐项放宽内存序。`volatile` 不能替代这些同步。包含原子成员的对象也不能通过普通结构体复制或 `memcpy` 搬迁，复制入口要分别初始化头部、引用槽位与可直接复制的纯数据。

老年代分配块依次经过 `Reserved → Initialized → Published`。CMS 只扫描 `Published` 对象；其余块通过分配目录跳过。发布之前引用槽位已初始化，发布操作还必须完成本周期的新对象保护与初始出边记录。

这里的 `Initialized` 表示类型、尺寸和引用布局已经建立，引用槽位至少具有可扫描的初始值，例如 null；`Published` 表示对象已经对 GC 可见，不等同于语言层构造函数已经执行完成，也不表示对象已经向其他程序线程公开。后续构造允许继续初始化字段和分配子对象，但所有引用写入遵守屏障协议。

预留原始内存到建立可扫描布局的短区间不得进入分配安全点，也不得向根或其他对象暴露不可扫描对象。分配结果通过已注册的返回根槽位接收，在下一个可能触发 GC 的操作前已经具备可扫描布局和根保护。不能把整个语言构造过程都视为不可扫描区间，否则构造 A 的过程中分配 B 时就无法正确回收。

### BOT 与对象边界定位

老年代采用 Block Offset Table，简称 BOT，为任意已提交堆地址定位其所属块的起点。卡表确定需要扫描的地址区间，BOT 确定从哪个块开始遍历，分配目录确定块的状态和尺寸，对象描述符确定引用槽位。这几类元数据分别承担不同职责。

| 元数据 | 回答的问题 | 不承担的职责 |
| --- | --- | --- |
| 分代卡表 | 哪个老年代区间可能包含年轻代引用 | 不定位对象头，不记录存活性 |
| BOT | 给定区间或内部地址，应从哪个块起点开始查找 | 不判断块是对象还是空闲，也不描述引用字段 |
| 分配目录与块尺寸 | 块是否空闲、预留或已发布，以及下一块在哪里 | 不替代 CMS 存活标记 |
| 类型与布局描述符 | 已发布对象有哪些引用槽位 | 不负责从对象内部地址反查对象头 |
| CMS 标记位图 | 老对象在本轮是否已发现或受存活保护 | 不作为通用的对象边界表 |

脏卡起点可能落在对象内部。例如一个对象从上一张卡开始，其数组元素位于当前脏卡。扫描必须先定位横跨卡片起点的块，再按块尺寸向后遍历所有与脏卡相交的块；遇到已发布对象才枚举其引用槽位，遇到空闲或未发布块则按分配目录中的尺寸跳过。不能从卡片起点直接解释对象头，也不能漏掉从前一张卡延伸过来的对象。

#### 第一版表项与查询

第一版采用直接保存块起点地址的 BOT，按老年代地址每 512 字节设置一个表项，覆盖区间与提交边界对齐。表项指向包含该区间第一个字节的块；如果查询地址位于该区间内的后续小块，则再通过块尺寸向后推进，直到找到真正包含查询地址的块。

在 64 位平台上，8 字节表项相对其覆盖的 512 字节约占 1.56%，另有分配目录的空间成本。这是为了简化查询和验证而接受的第一版开销。卡表与 BOT 可以采用相同粒度以便管理，但使用独立存储，各自粒度也可单独调整。

HotSpot 8 CMS 的 `BlockOffsetArrayNonContigSpace` 使用更紧凑的实现：每 512 字节一个字节表项，较近的起点使用向后偏移，跨越许多区间的大块使用编码后的向后跳转，之后同样按块尺寸向前遍历。表项开销约 0.20%；它不是每个对象一条完整地址记录。MuLang 第一版先验证直接地址表，压缩偏移编码作为测量后的优化。

#### 分配与清扫中的维护

| 操作 | BOT 与分配目录的维护 |
| --- | --- |
| 老年代提交新页 | 将提交区间表示为尺寸已知的空闲块，初始化对应 BOT 覆盖范围 |
| 分配并拆分空闲块 | 建立预留块与剩余空闲块，更新相关区间起点对应的表项，再允许读者观察新布局 |
| 初始化并发布对象 | 先完成引用和类型布局初始化，再把块状态改为 Published；块边界保持有效 |
| sweep 回收对象 | 撤销原对象身份，将同一边界转为空闲块；单纯状态变化无需重写未改变的起点 |
| 合并相邻空闲块 | 更新合并后的尺寸与所有受影响表项，不能保留指向已经消失的中间块起点 |
| worker 领取晋升块 | 预留区间也作为尺寸已知的块管理；块内对象边界在批次提交时更新，CMS 恢复前全部可解析 |
| 老年代扩容或收缩 | BOT 覆盖范围与已提交内存同步调整；收缩仅处理确认空闲且没有读者持有的区间 |

第一版使用统一的老年代空间元数据锁保护 BOT、分配目录与相关块拆分合并操作；可先与空闲链表锁合并，避免建立复杂锁顺序。读者在锁内取得一致的块起点、尺寸、状态和分配身份快照，不读取更新到一半的表项与块头。对已发布对象的引用扫描在锁外进行；CMS 标记阶段不回收这些对象，Minor GC 扫描时 CMS sweep 已暂停，因而对象扫描期间保持有效。

扫描器跳过预留块时使用目录中已知的尺寸，不能等待未初始化对象头变得可解析。释放锁后也不能继续沿用空闲块的旧头部读取尺寸。CMS sweep 的布局查询和回收更新必须遵守同一元数据锁协议。暂停 CMS 不等于暂停并行晋升 worker，它们的预留与提交同样需要这把锁。

年轻代的顺序遍历可以从 Eden 或 Survivor 起点按对象尺寸前进，第一版不要求为年轻代增加同样的 BOT。老年代 CMS 的空闲块、拆分合并和脏卡内部地址定位是这张表的主要用途。

## 5 线程职责与安全点

### Safepoint 的终极目标

Safepoint 是 VM 的协作式执行协议：参与线程停在根引用完整可枚举和更新、中间状态可恢复的位置，并确认在恢复前不访问需要保护的对象存储。它不仅表示 OS 线程不再运行；任意时刻强制暂停线程，可能留下不可见的 C++ 临时引用或被占用的运行时锁，不能据此开始 GC。

终极目标是建立覆盖所有 mutator 与相关运行时访问者的统一暂停机制，支持多 mutator 注册与退出、分配慢路径、native 调用转换、异常和 VM 关闭。协调线程针对明确的 epoch 等待所有参与者安全，执行需要全局一致性的操作，再统一发布恢复。每个新增执行入口都必须定义根枚举、允许暂停的位置以及恢复方式。

年轻代复制时，所有 mutator 必须停在安全点，CMS 必须完成自己的挂起握手；CMS 初始标记与 remark 也使用同一全局暂停协议。CMS 并发标记和 sweep 保持 mutator 运行，通过原子引用访问、写屏障及分配协议维持正确性。Safepoint 不替代这些并发机制。

| 操作 | mutator 的要求 | CMS 后台的要求 |
| --- | --- | --- |
| Minor GC 与 Parallel Copy | 所有参与者发布根并暂停 | 完成有界扫描批次，释放借用引用与锁并挂起 |
| CMS Initial Mark | 暂停，稳定枚举根和年轻代引用 | 等待协调线程完成初始标记，再进入并发扫描 |
| CMS Remark | 暂停，停止产生新引用并完成已开始的屏障 | 交接队列与扫描状态，完成补标记后才能进入 sweep |
| CMS Concurrent Mark 与 Sweep | 正常执行，响应后续安全点请求 | 分批工作，能够为 Minor GC 或关闭请求让出执行权 |

长期暂停控制首先要求纯 VM 执行路径具有明确的轮询间隔，长时间工作能够在保护中间状态后分段让出；不接触可搬迁存储的阻塞 native 工作逐步采用 `NativeSafe` 协议。对确实需要借用内部指针的 `NativeUnsafe` 区间，保留延迟暂停的语义并报告等待原因。多 mutator 的语言内存模型与对象共享规则另行定义，不由 safepoint 自动提供。

### Safepoint 的第一版目标

第一版交付单 mutator 字节码解释器上的完整协作协议：原子请求标志或请求 epoch、当前 mutator 的确认 epoch、根发布、互斥锁与条件变量等待，以及协调线程的恢复通知。mutator 的暂停确认和 CMS 的挂起确认分别记录；协调线程取得两者后才能启动年轻代搬迁。

| 范围 | 第一版目标 |
| --- | --- |
| mutator 数量 | 一个执行 `VM::execute` 的线程注册为 mutator；接口保留未来扩展能力 |
| 轮询位置 | 每条字节码指令开始前、全局初始化的安全边界、native 返回及关闭流程 |
| 主动发起请求 | mutator 可因分配压力请求 GC；CMS 可通过协调线程请求初始标记与 remark |
| 检查条件 | 安全点请求独立于 `heap.needs_collection()`，没有分配的循环也持续检查 |
| 根集合 | frame 寄存器、全局槽位和 scoped handle；第一版不依赖寄存器活跃性分析 |
| 分配慢路径 | 仅在 helper 已保护全部临时引用并定义恢复位置后允许暂停 |
| native 调用 | 现有入口先归为 NativeUnsafe，返回时检查；NativeSafe 作为后续能力 |
| 等待机制 | 带条件谓词的条件变量等待，校验 epoch，处理提前通知与伪唤醒 |
| 可观察性 | 记录请求、双方确认、GC 开始与恢复的时间，以及延迟确认的线程状态 |

解释器的逻辑轮询如下；GC 压力检测和安全点请求检查是不同条件：

```text
在下一条指令开始前：
    若存在未完成的安全点请求：
        发布根并确认该 epoch
        等待该 epoch 完成或 VM 进入 fatal 状态
        恢复后重新读取可能被更新的对象引用
    检查是否需要提出新的分配压力回收请求
    执行下一条指令
```

请求发布、根确认与恢复必须建立内存可见性关系。第一版使用原子请求检查和同一暂停状态互斥锁完成确认及条件等待，GC 在确认之后访问根，mutator 在恢复同步之后读取更新后的引用。不能只设置一个普通布尔变量，也不能把条件变量的一次唤醒当作本轮已完成。

单 mutator 主动请求 GC 后直接发布根并等待 worker，本身就是一次安全点，仍然经过统一协调协议。保留独立轮询的原因是后台 CMS 必须能够在程序不再分配时完成 remark；只在分配失败时等待 GC 无法满足这一要求。

第一版不引入轮询页保护、OS 信号或任意位置强制挂起，也不以 JIT 栈映射作为解释器实现前提。长指令和 NativeUnsafe 调用允许延迟暂停，因此第一版不承诺所有场景下固定的最大安全点等待时间。它必须能正确报告延迟、保证根完整，并在参与者到达安全位置后可靠完成暂停与恢复。

### 线程划分

| 角色 | 第一阶段数量 | 职责 |
| --- | --- | --- |
| `MutatorThread` | N，至少 1 | 执行字节码、分配、引用读写、响应安全点；每个线程有独立根链和 TLAB |
| `GcCoordinator` | 1 | 合并 GC 请求，协调暂停，执行 GC 状态转换与失败升级 |
| `GcWorker` | N，可配置为 1 | 在 STW 期间扫描根、复制、晋升、处理扫描任务 |
| `CmsThread` | 1 | 并发老年代标记与 sweep，分批让出执行权 |

`MutatorThread` 是当前调用线程的运行时身份，不强制对应另一个新建 OS 线程。所有 mutator 共享同一个 Heap、MetadataSpace 和全局槽，协调线程在全部 mutator 确认暂停后统一收集根。N 大于 1 才产生并行复制；保留 N 等于 1 的模式用于差分验证。默认 worker 数需要尊重进程可用 CPU 与容器配额，测量时避免与 mutator、CMS 过度争抢。

第一版 worker 池专用于 STW 工作，CMS 并发阶段不占用该池。CMS 的初始标记与 remark 先串行执行；之后可评估复用暂停期间的 worker 池。不同 GC 任务不能同时拥有同一 worker 池。

### mutator 状态

```text
Detached → Running → SafepointParked → Running
                   → NativeUnsafe → Running
                   → NativeSafe   → Running
Running → Detached
```

上图是完整目标状态模型。第一版使用 `Detached`、`Running`、`SafepointParked` 与 `NativeUnsafe`，暂不开放 `NativeSafe` 入口。`Running` 执行 VM 代码；`SafepointParked` 已发布根并等待。`NativeUnsafe` 仍可能访问对象、分配或持有未注册的内部指针，不能算作已经停在安全点。`NativeSafe` 只用于不接触可搬迁对象存储、且所需对象由 handle 保活的外部工作。

第一版先把现有 native 调用归为 `NativeUnsafe`，返回后再响应安全点。因此长时间阻塞的 native 调用可能延迟 GC。之后仅对满足独立参数拷贝和 handle 条件的入口开放 `NativeSafe`；返回 VM 前必须检查暂停请求。

### 暂停与恢复协议

1. 协调线程发布新的安全点 epoch，同时请求 mutator 暂停和 CMS 挂起。
2. mutator 在指令边界检查请求，发布 frame、全局根和 handle 状态，然后确认该 epoch 并等待。
3. CMS 在有界扫描批次边界结束当前对象或分片访问，释放借用的年轻对象引用和内部锁，确认挂起；队列仅保留稳定老对象任务。
4. 协调线程确认双方已经安全，关闭分配快路径，确保所有待扫描对象可解析，然后启动 STW 任务。
5. 完成引用更新、晋升记录、队列排空和分配状态提交后，协调线程结束该 epoch，恢复 mutator 与 CMS。

```mermaid
sequenceDiagram
    participant M as Mutator
    participant C as GC Coordinator
    participant B as CMS Thread
    participant W as GC Workers
    M->>C: 请求 Minor GC
    C->>M: 请求安全点
    C->>B: 请求挂起
    M->>C: 已停放且根已发布
    B->>C: 已释放借用引用与内部锁
    C->>W: 分发根扫描与复制任务
    W->>W: 复制 晋升 窃取与扫描
    W->>C: 全局任务终止
    C->>C: 提交引用与分代状态
    C->>B: 恢复后台周期
    C->>M: 恢复字节码执行
```

初始轮询位置复用当前每条指令之前的检查，并覆盖全局初始化。长指令与 native 入口不能随意增加中途轮询：必须先把中间引用放入 handle，并定义可恢复状态。第一版允许这些操作延迟暂停，但要测量等待时间。

锁规则是：请求与等待安全点时，不持有 mutator 或 CMS 可能需要的分配锁、标记队列锁或资源表锁。CMS 请求初始标记、remark 时通过协调线程排队，并在等待前释放自身锁；此时其等待状态本身可确认不再访问堆，不能再要求该线程执行一次轮询才算挂起。异常、退出和线程注销也必须走同一生命周期协议，不能在线程仍扫描时销毁堆。

## 6 年轻代 Parallel Copy

### Minor GC 的输入与步骤

输入是全局与 frame 根、handle 根，以及 remembered set 中老到年轻引用的槽位。年轻代回收不会从所有老对象重新遍历整个对象图；它把仍存在的老到年轻引用保守视为年轻代根，包括来自暂未清扫老对象的引用。

步骤如下：

1. 完成暂停协议与目标空间预留。
2. 把根和 remembered set 分成互不重叠的任务。
3. worker 遇到 Eden 或 From Survivor 的引用时，获取该对象唯一转发目标，并更新当前引用槽位。
4. 新副本的引用扫描任务进入工作队列；年龄增加，满足晋升条件或 Survivor 放不下时进入老年代。
5. 扫描产生更多复制任务，worker 完成本地工作后从其他队列窃取任务。
6. 全局任务终止协议确认所有根、扫描、溢出和晋升任务完成。
7. 更新 remembered set 与 CMS 本周期记录，回收原 Eden 和 From Survivor，交换 Survivor，恢复执行。

老年代和非移动元数据引用直接保留。指向本轮 To Survivor 的引用也直接保留，不能再次复制。

### 原子转发与唯一副本

每个源对象的转发状态为 `Unforwarded`、`Copying` 或最终目标地址。worker 使用 CAS 取得复制权；胜者完成目标对象的浅层初始化，以 release 语义发布目标地址；其他 worker 以 acquire 语义等待并取得同一地址。

胜者在发布目标地址后才递归处理其引用。先发布、后扫描可避免自引用和环状对象在 `Copying` 状态互相等待。仅胜者提交该对象的扫描任务。

复制权持有期间不能因分配失败或工作队列扩容失败而遗留永久 `Copying`。目标空间与任务资源预留属于开始复制的前置条件。第一版不采用多个候选副本竞争后再回滚的优化。

### 并行分配与任务终止

每个 worker 从 Survivor 和老年代晋升预算领取私有分配块，块内 bump pointer 分配。块领取与归还由共享分配器同步，避免每复制一个小对象都竞争全局锁。大对象单独分配；未用空间必须可统计与归还。

对象扫描、根扫描与大数组分片使用显式任务。每个引用槽位在本轮只有一个任务负责更新；卡片跨越同一个老对象时先去重对象任务，再按需要拆成不重叠的槽位区间。

任务队列包含本地队列与溢出存储。终止条件不能是“所有队列这一瞬间为空”，还必须保证没有执行中的任务会继续发布工作。第一版采用经过统一锁与条件变量保护的在途任务计数，发布子任务前增加计数，完成父任务后减少计数；worker 窃取只是转移所有权。根任务尚未全部发布时也不能终止。复杂无锁队列属于后续优化。

### remembered set 的维护

Remembered set 是跨代引用记录机制的总称，card table 是本设计选用的保守实现。第一版采用独立的老年代卡表，例如以 512 字节作为可调整的起始卡片大小，记录可能包含年轻代引用的老年代地址区间。写屏障按引用槽位地址标记卡片，大数组按实际被写入元素所在的位置标记，不能只标对象头。

Minor GC 扫描脏卡时，使用 BOT 定位卡片起点所在的块，结合分配目录与对象描述符查找引用槽位。Parallel Copy 把这些块去重为对象任务，必要时再拆分不重叠的槽位区间；BOT 查找本身不授权多个任务同时改写同一槽位。

每次 Minor GC 扫描脏卡对应槽位并更新引用，随后重新保留仍含老到年轻引用的卡片。不能把所有已扫描卡片直接清成干净，因为对象可能仍指向新的 Survivor。

新晋升对象也可能引用未晋升的年轻对象。因此 GC 自己安装引用时，要把相应老年代卡片记脏。单靠 mutator 写屏障覆盖不了这类引用。

## 7 老年代 CMS

### 周期与暂停范围

```text
Idle
  → Initial Mark       STW
  → Concurrent Mark    mutator 与 CMS 并发
  → Remark             STW
  → Concurrent Sweep   mutator 与 CMS 并发
  → Reset
  → Idle
```

第一版省略并发 preclean，保留两个必要的暂停。HotSpot 还有预清理、并行重新标记及更多策略；这里只采用所需的基本状态机。

| 阶段 | 主要工作 | 必须保证 |
| --- | --- | --- |
| Initial Mark | 建立 epoch，枚举根的老年代目标与整个已分配年轻代中的老年代引用 | 对象可解析，插入屏障在恢复前已启用 |
| Concurrent Mark | 扫描已发现老对象的出边，消费新增目标记录 | 队列只保留老对象，堆引用原子读取 |
| Remark | 重扫根与当前年轻代，完成所有补标记的传递闭包 | mutator、CMS 与相关分配者暂停，队列真正排空 |
| Concurrent Sweep | 回收本轮候选集合中未标记的老对象，合并空闲块 | 本周期新分配块受保护，分配器与 sweep 不争用块所有权 |
| Reset | 清理本轮队列与标记状态 | 本轮 sweep 与任务已全部结束，才能复用位图 |

初始标记和 remark 把整个已分配年轻代视为老年代的保守根来源，而不是在 CMS 并发阶段遍历年轻代对象图。这样会暂时保留从年轻代垃圾引用的老对象，但简化年轻对象移动与可达性变化的处理。年轻代较大时，这两次扫描也可能成为暂停成本。

### 选择 incremental update 插入屏障

考虑 CMS 已扫描对象 A，mutator 随后安装 `A.field = B`，并删除 B 原有的可达路径。如果 CMS 不知道新增引用，B 可能没有被标记。第一版对所有堆引用写入使用保守规则：CMS 标记活动期间，新值若为老对象，就把它发现并加入补标记队列。

语义伪代码如下，具体原子操作和锁封装在引用槽位接口中：

```text
store_heap_ref(owner, slot, value):
    atomic_store(slot, value)
    if owner is old and value is young:
        remember_card(slot)
    if cms_marking_active and value is old:
        cms_discover_and_enqueue(value)
```

`cms_discover_and_enqueue` 在同步协议下完成“未发现变为已发现”和“入队”。已发现对象不用重复入队，但不能出现置位成功后因队列不足而丢任务。队列容量、扩展和溢出恢复必须有预留资源；无法保证时，先发布本周期必须完整重追踪的状态，再请求 STW 恢复。该状态禁止正常进入 sweep；恢复使用清空或独立的标记状态从完整根重算，不能沿用可能缺少扫描任务的已发现位图。

这个规则覆盖年轻与老对象中的引用写入，不要求先判断 owner 是否黑色，代价是可能标记最终不可达的目标和增加写入开销。它保留增量更新的方向，不记录被覆盖的旧引用，因此不是 SATB。

根槽位不走这个堆屏障。根在两个 STW 阶段重扫；remark 还重扫当前年轻代，并对新增发现求传递闭包。mutator 进入安全点前必须完成已开始的引用写入及其屏障，不能把暂停点放在两者中间。

这是 MuLang 的保守简化方案。HotSpot CMS 主要使用卡表与 mod union 累计修改，重新扫描被修改对象；不把其具体屏障代码与本方案混为一谈。

### 新老对象与晋升对象

CMS 开始时记录候选分配集合或分配序号边界。标记开始后新增的老对象，包括 Minor GC 晋升的对象，按本轮存活处理，并记录分配 epoch，避免被本轮 sweep 回收。

新对象按存活处理仍不够：初始化字段可能指向本轮尚未发现的老对象。因此在并发标记阶段，老对象发布和晋升完成时必须处理所有初始老年代出边。晋升对象中的年轻代出边还需要更新分代卡表。

CMS 并发标记期间，老对象目录、尺寸和引用布局保持稳定。未发布块不能被扫描；同一个物理地址被复用时必须使用新的分配身份，不能继承上一对象的标记状态。

### 并发 sweep 与分配

CMS 只 sweep 本轮候选对象。分配器与 sweeper 通过页或空闲链表锁转交块所有权；第一次实现允许较粗的锁，只要扫描批次有界且不跨安全点等待。

本周期新分配、正在初始化、已经预留给晋升的块不属于可回收候选。空闲块先从对象目录撤销原身份，再在受锁保护下发布到分配器；后续分配重新建立身份和发布状态。

标记后变得不可达的对象可能存活到下一周期，称为 floating garbage。CMS 常规周期不压缩老年代，空闲总量足够也可能没有能满足大对象的连续块。这两种情况需要容量余量和失败恢复，而不是只提高 sweep 线程数。

## 8 Minor GC 与 CMS 的交互

### CMS 的暂停是 Minor GC 前置条件

CMS 并发阶段只把老对象放进任务队列，但扫描老对象时仍会读取其字段，字段可能指向年轻代。因此 Minor GC 必须让 CMS 完成当前有界读取并确认挂起，不能只检查它是否“通常不扫描年轻代”。

暂停后才能搬迁年轻对象、改写老到年轻槽位、更新晋升元数据。恢复时，CMS 不能继续使用挂起前缓存的年轻对象地址、内部槽位地址或已经失效的扫描迭代器。

### 不同阶段发生 Minor GC

| CMS 状态 | Minor GC 的处理 |
| --- | --- |
| Idle | 正常暂停与复制 |
| Initial Mark 或 Remark | 协调线程串行安排，必要时合并在同一次暂停内 |
| Concurrent Mark | 先挂起 CMS；晋升对象受本轮保护，初始老出边加入标记工作；恢复后继续标记 |
| Concurrent Sweep | 先挂起 CMS；预留晋升空间，新晋升块免于本轮 sweep；恢复后继续 sweep |
| Reset | 等待有界 reset 批次结束或挂起后串行处理 |

协调线程必须统一处理这些状态，不能让 Minor GC 和 CMS 的状态转换各自检查布尔变量后同时开始。

### 两类记录有不同生命周期

分代卡表跨 Minor GC 保留仍存在的老到年轻引用。CMS 发现位图和补标记队列跨整个标记阶段保留老年代存活工作。Minor GC 清理卡表不会清空 CMS 记录；CMS 完成周期也不会清掉仍有效的分代卡片。

后续若改用 HotSpot 式 dirty card 重扫描，需要单独设计 CMS 修改累计表与清卡握手。第一版通过独立的目标发现队列避免引入这套共享清理协议。

## 9 触发条件与失败恢复

### 回收触发

Eden 无法满足分配时请求 Minor GC。普通分配入口只提出请求或在允许的安全点执行慢路径；不能在仍有未注册 C++ 临时引用的任意 `make_*` 内突然回收。

单条指令也可能分配很多对象，例如逐元素构造数组默认值，不能假设指令开始时空间足够就能坚持到下一次轮询。允许触发分配慢路径的 helper 必须先为 receiver、参数和中间结果建立 handle，再进入分配安全点；恢复后通过 handle 重新读取对象与内部槽位。第一版先识别并改造这些入口，不能一边保留裸临时引用，一边宣称任何分配点均可回收。超大 payload 直接老年代分配也仍需遵守这一协议。

对于 A 的字段接收新对象 B，目标流程是先注册 A 与分配结果的根槽位，再分配并构造 B；过程中允许 GC 更新这些根。构造完成后重新读取 A 与 B，通过字段偏移重新定位槽位，再执行引用写入和屏障，期间不插入安全点。禁止跨分配调用缓存 `A` 的裸地址、`RecordObj&` 或 `&A.field`。最终 OOM 时不执行该次字段赋值，但不承诺回滚构造过程已经产生的其他副作用。

已有对象的内部字段、局部引用容器和新建子对象需要分别审计。可以把构造中的数组提前建立为可扫描对象并根保护，或给临时元素集合提供可枚举、可更新的根作用域；不能把尚未进入对象图的临时元素交给普通 vector 后直接进入 GC。部分改造期间，要明确区分允许回收与禁止回收的 helper，不先开放任意分配点回收。

CMS 应在老年代耗尽前启动。第一版提供可配置的占用触发阈值，同时记录晋升速度、直接老年代分配速度和 CMS 周期耗时。随后采用以下容量判断辅助提前触发：

```text
预计回收前新增老年代字节
    = (晋升速率 + 直接老年代分配速率) × CMS 周期预计时长

所需余量
    = 预计回收前新增字节 + Minor GC 晋升预留 + 波动余量
```

该估计还要检查最大可用块和分配尺寸分布，不能仅依赖空闲字节总数。阈值与余量不宣称继承 HotSpot 默认值，需从 MuLang 工作负载测量得到。

### 复制前预留与晋升失败

正常 Minor GC 在改写根或转发状态之前，预留足够的 Survivor、晋升空间和任务元数据。简单但保守的晋升预算可以按本轮已分配年轻对象总尺寸上界计算；还要计入对齐、worker 私有块尾部浪费和不可分割大对象。

空间不足时，进入压力慢路径：暂停 CMS 和 mutator，从完整根进行 STW 全堆存活分析，回收老年代垃圾，必要时根据年轻代实际存活集合计算搬迁与晋升计划，再预留目标空间。只有成功预留才开始搬迁。

若仍无法满足，则在配置允许范围内扩容；达到上限或无法提供连续块时，报告明确 OOM。压力分析与失败过程保留源对象和根的完整状态。不能以“先搬一点，失败后重新来过”代替恢复协议。

复制核心使用预留资源后必须能完成；对无法恢复的宿主分配异常或内部不变量失败，应终止该 VM 执行，不能把部分搬迁的堆交还 mutator。worker 失败时发布本周期 fatal 状态；转发等待、队列等待和终止等待都必须检查这一状态并退出。协调线程停止所有后台堆访问后，把 VM 标为不可继续执行，只允许释放与关闭。单独的故障注入测试验证异常不会导致无限等待，也不会把部分搬迁堆用于下一次 execute。

### CMS 赶不上分配

老年代分配无法等待 CMS 完成时，协调线程冻结后台周期，进入 STW 完整追踪和回收。这样可能产生较长暂停，但保持完整失败路径。

完整追踪从真实根遍历年轻与老对象；不能把 Minor GC 的 remembered set 当成全堆存活证明。完成或中止原 CMS 周期后重建标记状态，避免把不同 epoch 的结果混用。

第一版的 STW 老年代 mark sweep 仍然不压缩。合并空闲块、扩容和压力分配计划都无法满足请求时允许 OOM，并记录碎片原因。未来增加 Full GC 压缩需要覆盖所有老对象引用、handle、native 约束和资源句柄，不在此处隐含承诺。

## 10 Native 调用与堆外资源

### 临时根与参数借用

当前 C++ `NativeFunction` 可以直接访问 `Heap&`、receiver 和参数对象，因此属于受管理的运行时入口：堆引用写入走统一屏障，跨安全点的对象使用 scoped handle，长时间持有内部指针时不得声明 `NativeSafe`。

当前外部 ABI 仅传递基本值和字符串 view，但字符串 view 指向对象内的字符存储。即使外部函数不理解 `ObjPtr`，GC 搬动字符串仍可能使借用指针失效。第一版在这类调用期间维持 `NativeUnsafe`；若要允许回收并发进行，需把参数复制到非移动临时缓冲区，或建立明确的固定与借用协议。

`VM::execute` 返回的裸 `ObjPtr` 仅在所属 VM 未重置和未再次搬迁该对象时有效。跨执行、跨安全点或异步宿主使用需要显式持久 handle；后台 CMS 在 execute 返回后不能继续依赖已经销毁的局部 frame 和全局根容器。

第一版执行结束时，由协调线程进入 closing 状态并禁止启动新 CMS 周期。返回值先放入临时根 handle，执行根容器保持有效；mutator 以可响应安全点的停放状态等待当前后台周期完成，然后从 handle 取出更新后的返回值，注销根与 mutator，再返回宿主。不能让 mutator 直接阻塞在普通 join 上，同时让 CMS 等待它参与 remark。异常退出使用同一关闭协议，只是没有返回值根。

### 堆外资源的回收边界

[`runtime_memory.md`](../runtime_memory.md) 中的 `RawBuffer` 与资源 registry 是已有设计方向，当前 `ObjectKind` 尚未包含该对象。这里沿用稳定 `resource_id`，不把 native 资源地址当作可移动对象地址。

分代之后不能在每次 Minor GC 后 sweep 整个资源表：老年代 wrapper 即使未被本次年轻代扫描，仍可能存活。第一版资源自动释放只依赖一次覆盖全部 wrapper 的 STW 完整可达性分析，普通 Minor GC 和 CMS 不单独据其局部结果释放资源。以后可以设计统一的资源 epoch，并允许保守延迟释放。

显式 dispose、资源标记与资源释放队列需要一次性释放状态和同步。释放 GPU、UI 或其他有线程归属的资源时，将工作投递给规定的宿主执行点；不能默认在 CMS sweep 线程调用所有 deleter。GC 内部锁下不执行任意用户回调。

## 11 分阶段实施与验收

每阶段先通过正确性门槛，再进入下一阶段；阶段划分不要求一次提交全部运行时重构。

| 阶段 | 交付内容 | 验收条件 |
| --- | --- | --- |
| 0 运行时协议 | 单 mutator 注册、协调线程、独立于分配的 epoch 轮询、可更新的 scoped handle、条件等待、线程退出 | 原回收语义不变；临时根保活且能被搬迁更新；无分配循环仍响应请求；暂停恢复无丢唤醒或跨 epoch 误确认；native 阻塞行为可观察 |
| 1 布局与访问 | 年轻 arena、稳定引用布局、原子堆槽位、分配目录、老年代 BOT、统一写入与发布 | 对象逐类型搬迁正确；内部地址定位与块拆分合并正确；所有引用写入口有清单；无普通并发读写 |
| 2 单 worker 分代 | Eden 与 Survivor、年龄晋升、卡表、已审计 helper 的分配失败 GC 重试、STW 老年代完整追踪、预留和 OOM | 老到年轻引用、循环、别名和压力失败路径正确；慢路径恢复后重新读取根，失败不执行后续字段赋值 |
| 3 Parallel Copy | 常驻 worker、原子转发、分片任务、在途计数、私有分配块 | N 为 1、2、4 时对象图和输出等价；队列溢出与竞争不漏对象 |
| 4 CMS | 初始标记、并发标记、插入屏障、remark、并发 sweep、Minor GC 握手 | 修改引用、晋升、新分配与 sweep 的并发压力测试通过 |
| 5 测量与优化 | 参数与事件日志、CPU 和暂停分解；评估 preclean、并行 CMS 与低成本屏障 | 在指定机器和工作负载下报告收益、退化与内存代价 |

### 必须覆盖的场景

- 两个根指向同一对象，多个 worker 竞争复制后仍指向同一副本。
- 自环、双向环、深链和宽图；复制发布顺序不死锁，扫描不依赖 C++ 递归深度。
- 老 record、老 Cell、老数组和内建 iterator 安装年轻对象，原年轻根消失后目标仍保活。
- 一张卡内多个对象、跨卡对象和大数组分片，既不漏槽位也不重复并发写同一槽位。
- 查询块起点、块最后一个字节、卡片边界和大对象中部，BOT 均返回正确块；同一卡片内多个小块通过尺寸前进定位。
- 空闲块拆分、相邻块合并、页提交和晋升块批次提交后，对覆盖区间中的地址逐一或随机检查 BOT，禁止悬留旧块起点。
- CMS 查询布局时交错老年代分配、初始化与 sweep，不能读取不一致的边界或未初始化对象头；未提交地址必须在查表前被拒绝。
- 晋升对象同时引用年轻对象和尚未标记老对象，跨 Minor GC 和 CMS 仍正确。
- CMS 已扫描 A 后安装 `A → B` 并删除 B 原路径，验证补标记覆盖 B。
- 标记中新增老对象与初始引用，sweep 中复用空闲块，验证 epoch 与发布规则。
- CMS 扫描中强制请求 Minor GC，确认后台已挂起才发生转发与根更新。
- mutator 进入没有分配的字节码循环，后台请求初始标记或 remark，轮询仍能促成暂停与完成。
- 请求先于 mutator 开始等待、连续两次安全点请求和条件变量伪唤醒，不丢通知、不误用上一 epoch 的确认。
- 长指令或 NativeUnsafe 调用延迟确认时，不提前搬迁；返回后及时响应，并记录等待原因。
- 在已改造的分配慢路径中触发复制，临时 receiver、参数与中间结果由 handle 保活，恢复后不沿用旧地址。
- 在 NewArray 的每个默认元素分配点、绑定方法的 cell 与 closure 分配之间、iterator next 的索引分配点强制 GC，验证临时对象图与返回值均保持正确。
- 为 B 注入一次可通过 GC 重试恢复的分配失败，以及最终 OOM；前者使用更新后的 A 和 B 安装引用，后者保留该字段原值。
- 所有队列暂空但某 worker 正在发布子任务，终止判定不得提前完成。
- 队列溢出、Survivor 不足、晋升预算不足、老年代碎片、扩容失败和 OOM；不得恢复部分搬迁堆或永久等待。
- 字符串 native 借用、长时间阻塞 native、异常退出和重复 execute；handle、根生命周期与线程关闭正确。
- 若引入资源 registry，年轻与老 wrapper 共享资源、dispose 与释放竞争，不发生提前释放或重复释放。

测试使用小堆、低晋升年龄和调度钩子稳定触发边界。运行地址与未定义行为检查，并用线程检查器覆盖 CMS 与 mutator 的共享访问；这些工具不能替代可达性断言。对同一分配和修改序列，使用单 worker STW 完整追踪作为差分基准，比较存活对象关系和语言输出。

### 性能指标

GC 日志至少记录回收原因、epoch、各代占用、分配与晋升字节、复制对象数、卡片扫描量、CMS 标记量、队列峰值、worker 忙闲时间、失败升级次数和碎片统计。

暂停时间拆为安全点等待、根扫描、复制、晋升、remark 与提交；请求到 mutator 确认和 CMS 挂起确认的耗时分别记录，区分等待线程变安全与实际 GC 工作。并发周期耗时与应用暂停分别报告。基准覆盖短命对象密集计算、长寿命 record 与 closure 图、频繁改写引用、大数组和含阻塞外部调用的应用。记录吞吐、暂停分位数、最大暂停、RSS、实际堆占用与 CPU 时间，不预设 worker 越多越快。

## 12 实现前需要补充的测量与后续边界

已经确定单 mutator 与正确性优先。以下参数按测量确定：年轻与老年代尺寸、直接老年代分配阈值、晋升年龄、worker 数、CMS 触发余量、卡片大小，以及允许的 native 安全点等待范围。

未来多 mutator 需要额外定义线程间对象发布、语言级内存模型、每线程分配区、线程创建退出与 STW 的竞争，以及 native 回调重入。当前原子堆槽位主要服务 CMS 正确性，不代表语言已经支持共享内存并发。

当前扫描所有寄存器可能把死值延长为根，降低年轻代回收率并增加 CMS 根来源。若测量证实这一问题，需要编译器或字节码层的槽位清理和活跃性元数据；它与本次 GC 算法分开评审。

## 13 参考与代码入口

### MuLang

- [`heap.hpp`](../../vm/include/mulang_vm/heap.hpp) 与 [`heap.cpp`](../../vm/src/heap.cpp)：当前分配、阈值、克隆、转发与完整复制。
- [`object.hpp`](../../vm/include/mulang_vm/object.hpp) 与 [`object.cpp`](../../vm/src/object.cpp)：对象布局、容器 payload 与引用扫描。
- [`vm.hpp`](../../vm/include/mulang_vm/vm.hpp) 与 [`vm.cpp`](../../vm/src/vm.cpp)：frame 根、轮询位置、直接引用写入与 native 调用。
- [`external_abi.h`](../../vm/include/mulang_vm/external_abi.h)：字符串 view 与外部参数表示。
- [`main.cpp`](../../vm/src/main.cpp)：当前分配异常的命令行退出路径。
- [`runtime_memory.md`](../runtime_memory.md)：堆外资源与稳定资源句柄的既有设计。

### 本地 HotSpot 参考

参考目录 `/home/mtuser/hinusDocs/jdk8u`，提交 `5cffbcb034`。采用线程职责、算法不变量和阶段划分作为分析依据；MuLang 的对象表示、C++ 并发访问和错误恢复按自身约束设计。

| 文件 | 阅读入口 | 对应问题 |
| --- | --- | --- |
| [arguments.cpp](/home/mtuser/hinusDocs/jdk8u/hotspot/src/share/vm/runtime/arguments.cpp) | `set_cms_and_parnew_gc_flags` | ParNew 与 CMS 的组合关系 |
| [collectorPolicy.cpp](/home/mtuser/hinusDocs/jdk8u/hotspot/src/share/vm/memory/collectorPolicy.cpp) | `GenCollectorPolicy::mem_allocate_work`、`satisfy_failed_allocation` | 分配失败、GC 请求与重试 |
| [handles.hpp](/home/mtuser/hinusDocs/jdk8u/hotspot/src/share/vm/runtime/handles.hpp) 与 [handles.cpp](/home/mtuser/hinusDocs/jdk8u/hotspot/src/share/vm/runtime/handles.cpp) | `Handle`、`HandleArea::oops_do` | C++ 临时引用的可更新根槽位 |
| [frame.cpp](/home/mtuser/hinusDocs/jdk8u/hotspot/src/share/vm/runtime/frame.cpp) | `oops_interpreted_do`、`oops_code_blob_do` | 解释执行与编译执行的根映射 |
| [collectedHeap.inline.hpp](/home/mtuser/hinusDocs/jdk8u/hotspot/src/share/vm/gc_interface/collectedHeap.inline.hpp) | `common_mem_allocate_init`、`post_allocation_setup_common` | 零初始化、类型发布与 GC 可扫描布局 |
| [vmThread.cpp](/home/mtuser/hinusDocs/jdk8u/hotspot/src/share/vm/runtime/vmThread.cpp) | `VMThread::loop`、`execute` | VM 操作排队与 STW 协调 |
| [safepoint.cpp](/home/mtuser/hinusDocs/jdk8u/hotspot/src/share/vm/runtime/safepoint.cpp) | `SafepointSynchronize::begin`、`end` | 暂停与恢复、线程生命周期 |
| [parNewGeneration.cpp](/home/mtuser/hinusDocs/jdk8u/hotspot/src/share/vm/gc_implementation/parNew/parNewGeneration.cpp) | `collect`、`copy_to_survivor_space_avoiding_promotion_undo` | 并行复制、转发竞争、晋升和失败处理 |
| [parOopClosures.inline.hpp](/home/mtuser/hinusDocs/jdk8u/hotspot/src/share/vm/gc_implementation/parNew/parOopClosures.inline.hpp) | `ParScanClosure::do_oop_work` | 复制后的引用更新与 GC 屏障 |
| [taskqueue.hpp](/home/mtuser/hinusDocs/jdk8u/hotspot/src/share/vm/utilities/taskqueue.hpp) | `ParallelTaskTerminator` | 全局工作终止与窃取队列 |
| [concurrentMarkSweepGeneration.cpp](/home/mtuser/hinusDocs/jdk8u/hotspot/src/share/vm/gc_implementation/concurrentMarkSweep/concurrentMarkSweepGeneration.cpp) | `checkpointRootsInitialWork`、`checkpointRootsFinalWork`、`direct_allocated`、`promoted`、`sweep` | CMS 根、修改累计、新分配与晋升保护 |
| [concurrentMarkSweepThread.cpp](/home/mtuser/hinusDocs/jdk8u/hotspot/src/share/vm/gc_implementation/concurrentMarkSweep/concurrentMarkSweepThread.cpp) | `synchronize`、`desynchronize` | CMS 后台与 STW 的执行权交接 |
| [cardTableModRefBS.hpp](/home/mtuser/hinusDocs/jdk8u/hotspot/src/share/vm/memory/cardTableModRefBS.hpp) | `inline_write_ref_field` | 卡表记录引用修改 |
| [blockOffsetTable.hpp](/home/mtuser/hinusDocs/jdk8u/hotspot/src/share/vm/memory/blockOffsetTable.hpp) 与 [blockOffsetTable.cpp](/home/mtuser/hinusDocs/jdk8u/hotspot/src/share/vm/memory/blockOffsetTable.cpp) | `BlockOffsetSharedArray`、`BlockOffsetArrayNonContigSpace::block_start_unsafe` | CMS 块起点偏移编码与内部地址定位 |
| [compactibleFreeListSpace.hpp](/home/mtuser/hinusDocs/jdk8u/hotspot/src/share/vm/gc_implementation/concurrentMarkSweep/compactibleFreeListSpace.hpp) | `_bt`、`block_start_const`、`block_size`、`block_is_obj` | BOT、对象块与空闲块的配合 |
| [compactibleFreeListSpace.cpp](/home/mtuser/hinusDocs/jdk8u/hotspot/src/share/vm/gc_implementation/concurrentMarkSweep/compactibleFreeListSpace.cpp) | 空闲块分配与合并相关方法 | 非移动老年代的空间管理 |

### 算法背景

[Java 8 CMS 调优文档](https://docs.oracle.com/javase/8/docs/technotes/guides/vm/gctuning/cms.html) 描述初始标记、remark、并发标记与清扫，以及 floating garbage 和 concurrent mode failure。[分代回收文档](https://docs.oracle.com/javase/8/docs/technotes/guides/vm/gctuning/generations.html) 描述 Eden、两个 Survivor 与晋升的基本关系。本文中的独立 CMS 目标发现队列、第一版锁策略和分阶段恢复方案是 MuLang 的设计选择。
