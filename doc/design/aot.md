# Mulang AOT 编译设计

状态：设计草案；AArch64 标量子集的首个可运行切片已实现（见第 18 节），GC 共享库、完整语言面和精确 roots 仍按计划推进。本文定义 `mlc --aot` 的整程序静态编译路径，包括 HIR/LIR 分层、宏扩展指令选择、线性扫描寄存器分配、GC 运行时共享库、写/读屏障与栈 oop map，并给出分阶段开发计划。

2026-11-06 类型接口修订：前端分析结果通过 MLBC 公共类型/符号元数据交给前端导入和 AOT 共用，取代原第 12 节“类型签名仅为可选优化、后端自行恢复”的路线。MLBC 1.5 的公共表、前端导入与标量 AOT 消费已贯通，原 kind 传播已删除；完整语言覆盖继续推进；完整契约见 [类型系统设计](type_system.md#字节码中的公共类型与符号契约)。

本文的“静态编译”指在编译期生成目标机器码并产出本地可执行文件或共享库，不在运行时生成代码。它不要求把所有系统库静态链接；运行时库的链接方式由 `--aot-static` 单独控制。

v1 的目标平台是 **AArch64 Linux（ARM64）**；本文所说的 ARM 均指 ARM64/AArch64，32 位 ARMv7 不在范围内。AOT 编译器只负责发射 GNU 汇编（`.s`），汇编、链接和最终产物由 GCC/G++/binutils 工具链完成；x86-64 等平台后续再补。

## 0 结论摘要

| 主题 | 设计选择 |
| --- | --- |
| 入口 | `bin/mlc --aot INPUT -o OUT`，默认调用 GCC/G++ 产出整程序可执行文件；`--aot=asm/obj/exe/so` 选择产物 |
| 工具链 | AOT 编译器只发射 AArch64 GNU 汇编（`.s`）；汇编、链接、object/共享库/可执行文件全部交给 GCC/G++/binutils（`aarch64-linux-gnu-gcc`/`g++` 或宿主 `gcc`/`g++`） |
| 输入 | MLBC 指令及前端生成的公共静态类型、符号、代码类型映射；先验证再 lift 成 typed HIR，不重新执行源类型推导 |
| 中间表示 | HIR 是值 SSA、带显式 CFG/内存效果/安全点；LIR 是非 SSA、三地址、带虚拟寄存器、栈槽和调用约束；MachIR 是目标指令 |
| 指令选择 | LIR → MachIR 使用宏扩展：每个 LIR 操作匹配一组操作数模式，展开为固定指令模板，再做窥孔合并 |
| 寄存器分配 | 对 MachIR 做线性扫描；GPR/FPR 分类、固定寄存器、调用点切分、溢出与重装 |
| GC | 从 VM 抽出 `libmulang_gc`，VM 与 AOT 共用；GC 核心通过布局回调和根提供者与对象模型解耦 |
| 根 | 采用 statepoint 模型：安全点上所有活引用落到固定栈槽，oop map 是帧槽位位图；不在寄存器位图上做根更新 |
| 写屏障 | 所有堆引用写入走统一屏障：老→年轻卡表 + CMS 插入屏障；初始化/晋升/批量写入同样覆盖 |
| 读屏障 | 默认 STW 复制 + 非搬动 CMS 下不需要读屏障；保留 `ml_gc_load_ref` 与并发搬迁模式，开启后由宏表统一插入加载屏障（需 always-spilled 或间接层） |
| 兼容 | 新 AOT 路径要求完整公共类型元数据；旧镜像继续用于 VM，AOT 需新版前端重生成；不猜测缺失类型 |
| 交付方式 | 分 `libmulang_gc`、`libmulang_runtime`、`mulang_aot` 三层；先打通“全部语义调用 helper”的基线，再逐步内联。首个平台只做 AArch64 Linux，x86-64 等后续补 |

### 0.1 目标

- 提供 `mlc --aot`：AOT 编译器的代码生成只到 AArch64 GNU 汇编（`.s`）；`mlc` 驱动随后调用 GCC/G++ 工具链汇编、链接为可执行文件、共享库或目标文件。
- 与解释器保持语言语义一致；以差分测试作为正确性门槛。
- 复用前端的类型、绑定、泛型替换和 capture 分析；MLBC 保留这些结论，AOT 负责契约验证与机器表示选择。
- 使用 HIR（SSA）→ LIR → MachIR 的分层 IR；指令选择用宏扩展，寄存器分配用线性扫描。
- 精确 GC roots：所有 AOT 帧有 stack oop map；安全点可被 GC 枚举和更新。
- write barrier 覆盖所有堆引用写入；read barrier 由 GC 搬迁契约决定，默认 STW 模式可省略，并发搬迁模式有明确前置条件。
- 把 GC 抽成 `libmulang_gc`，VM 与 AOT 共用；不复制第二套 GC/对象布局。
- 首个也是本计划唯一交付目标：AArch64 Linux（ARM64）。默认动态链接 runtime，`--aot-static` 控制 runtime 归档。x86-64 等目标后续补，不纳入本计划估算。

### 0.2 非目标

- 不做 JIT、不做运行时生成代码；AOT 代码位于普通 text 段。
- v1 不实现 x86-64 或其他架构；不自己实现汇编器、链接器、ELF object writer、重定位和节表，这些全部委托 GCC/G++/binutils。
- v1 不做 AOT/解释器同任务混合调用；整程序 AOT，混合模式单独立项。
- AOT 产物不包含解释器，不能像 `mulang-vm` 一样加载任意 MLBC；只运行编译进去的整程序。
- v1 不承诺并发搬迁/并发压缩；只保留接口和设计门。
- v1 不冻结对象布局做大规模内联；先走 helper，后续版本化 offset。
- 不改变现有 GC 算法（Parallel Copy + CMS），也不改变语言/任务/资源语义。
- 不承诺全静态链接 glibc/外部 native 模块；不覆盖 Windows/macOS；不实现完整 DWARF 调试信息。
- 不要求 AOT 编译器直接产出 `.o`/ELF；`--aot=obj` 只是对生成的 `.s` 调用 `gcc -c` 的便捷模式。

### 0.3 首个可运行切片（已实现）

2026-11-05 的首个切片在 AArch64 Linux 上打通了“MLBC → 受限 HIR → LIR → 线性扫描 → AArch64 汇编 → GCC/G++ → 可执行文件”的路径：

- 新增 `aot/`：MLBC 解码、受限 HIR、LIR、线性扫描寄存器分配（含溢出）、AArch64 GNU 汇编发射、GCC/G++ 驱动。
- `bin/mlc --aot=asm` 只发射汇编；`--aot` / `--aot=obj` 调用 GCC/G++ 产出可执行文件/目标文件；`--aot=so` 暂未实现。
- 支持标量子集：`Int/Bool/Unit`、算术/比较、`if/while/for`、Cell 局部变量、最多 8 个参数、静态已知 code-object 直接调用、`print`、除零诊断。
- 新增 `aot-scalar` CTest：对 fact/fib/循环/布尔/算术/控制流/溢出/for/包装函数/8 参数/Unit/Bool 参数跨调用/除零做 VM 与 AOT 差分，验证 `.s` 可被 GNU as 接受，并用 `MULANG_AOT_MAX_REGS=2` 强制触发溢出路径；`MULANG_AOT_RA_TRACE=1` 可打印 RA 结果。
- 当前限制：无 GC/对象模型/字符串/record/array/闭包/Task/Tensor；HIR 已是严格 SSA（支配边界 phi + 支配树重命名），LIR 用前驱边 move 消除 phi；指令选择暂由发射器直接完成，宏表抽取和 FPR 属于后续工作。

## 1 术语

| 术语 | 含义 |
| --- | --- |
| MLBC | 现有 Mulang 字节码格式，寄存器式三地址指令，见 [bytecode_spec.md](../bytecode_spec.md) |
| AOT | Ahead-of-time，编译期生成本地机器码 |
| HIR | High-level IR，值 SSA、带类型/值类别、显式 CFG 与安全点 |
| LIR | Low-level IR，接近机器码但仍与目标无关；虚拟寄存器、栈槽、调用、内存操作 |
| MachIR | 宏扩展后的目标指令序列，仍使用虚拟寄存器，等待寄存器分配 |
| statepoint | 可触发 GC 的程序点；进入前把活引用写入栈槽，并把 map id 写入当前帧 |
| oop map | 某个 statepoint 上，帧内哪些 8 字节槽位持有 GC 引用的位图 |
| safepoint poll | AOT 代码主动检查 GC 请求并停泊的调用点 |
| card table | 老年代按 512 字节卡记录跨代引用的 remembered set |
| CMS | 老年代并发标记清扫；当前为不搬动对象 |
| 根提供者 | GC 暂停时枚举某个 mutator 所有根槽位的回调 |

## 2 现状与约束

### 2.1 当前编译与执行路径

当前活跃编译器是 C++ 前端：`frontend/` 完成 lexer、parser、模块链接、类型检查和字节码生成；`frontend/src/codegen.cpp` 直接把 checked AST 降低为寄存器式 MLBC，`frontend/src/bytecode.cpp` 编码为文件。`bin/mlc` 默认编译后交给 `mulang-vm` 执行，见 [frontend/README.md](../../frontend/README.md)。

现有字节码已经是三地址虚拟寄存器形式（`ADD_I r3, r1, r2`、`CALL r5, r0, [r1, r2]`），有显式跳转和基本块；局部变量和参数通常被降低为 Cell（`AllocCell`/`LoadCell`/`StoreCell`），由解释器统一以 `ObjPtr` 表示。指令集定义在 [format.hpp](../../vm/include/mulang_vm/format.hpp)，加载器在 `mulang_bytecode` 中。

### 2.2 当前 GC 与对象模型

当前 GC 位于 `vm/`，与解释器和 C++ 对象模型同库：

- 年轻代：暂停 mutator 的 Parallel Copy，Eden + 双 Survivor，见 [gc_parallel_copy_cms.md](../vm/gc_parallel_copy_cms.md)。
- 老年代：不搬动对象的 CMS；写屏障采用卡表 + incremental update 插入屏障。
- 根：全局槽位和所有活动解释器 frame 的**全部寄存器**；解释器不区分寄存器里是引用还是标量。
- 写路径：`Heap::store` 在写入后按 owner/value 的代际标脏卡，并在 CMS 标记阶段对新值做插入标记；对象发布时 `record_edges_locked` 补初始化屏障。
- 对象头：`Obj` 含 mark word（tag/age/identity/forwarding）、generation、allocation_size，引用槽位统一为 `HeapRef`（原子指针）。
- 当前没有读屏障，也不做并发搬迁；`Heap::identity` 明确拒绝在运行代码中持有 forwarded 指针。
- 根提供者是 `Mutator::Roots`，返回 `std::vector<ObjPtr*>`；暂停协议、epoch、TLAB 退休、native 状态见 [gc_runtime.hpp](../../vm/include/mulang_vm/gc_runtime.hpp)。

### 2.3 直接翻译字节码会遇到的问题

| 问题 | 现状 | AOT 需要的能力 |
| --- | --- | --- |
| 值类别 | 解释器所有值都是 `ObjPtr`，不区分引用/标量 | HIR/LIR 必须有值类别；安全点 map 要知道哪些槽位是引用 |
| 栈帧 | 解释器 frame 是 `std::vector<Frame>`，不是机器栈 | 机器栈帧布局、帧链、返回地址、oop map |
| 精确根 | 解释器扫描所有寄存器，天然保守但正确 | AOT 必须精确：漏一个引用就会在搬动后访问旧地址 |
| 对象布局 | `Obj` 有 vtable、`std::string`/`std::vector` 等宿主成员 | AOT 不能直接依赖 C++ 布局；先走 helper，再冻结可内联布局 |
| GC 链接 | GC 与解释器、对象模型在同一静态库 | AOT 需要独立的 GC 共享库和稳定 ABI |
| 读写屏障 | 写屏障在 `Heap::store` 中；读屏障不存在 | 所有堆写入统一入口；为并发搬动预留加载屏障 |
| 调用/异常 | 解释器用 C++ 异常和 frame 栈 | AOT 需要机器栈上的 CFI 与顶层捕获边界 |
| 直接调用 | `CALL` 的 callee 在寄存器中，解释器动态分派 | AOT 可先统一走 `mlrt_invoke`，后续恢复直接调用 |

这些约束决定了下面的分层：AOT 不重新实现语言语义，而是把控制流编译成本地代码，把对象/算术/调用/GC 语义先交给共享运行时 helper；然后按测量结果逐步内联热点。

## 3 总体架构

### 3.1 编译期流水线

```text
source .ms
  -> C++ frontend: lex / parse / link / typecheck
  -> bytecode codegen: MLBC instructions + static types/symbols/code types
  -> mulang_bytecode: decode and validate the shared contract
  -> build CFG, lift to typed HIR (SSA), preserve frontend semantic types
  -> HIR verifier + optional HIR passes
  -> lower HIR to LIR (non-SSA, explicit memory/calls)
  -> statepoint lowering (spill live refs, assign map ids)
  -> macro expansion: LIR -> MachIR
  -> linear scan register allocation
  -> frame layout + oop maps + code descriptors
  -> AArch64 GNU assembly (.s) + .cfi + .rodata
  -> GCC/G++/binutils: assemble + link
  -> executable / shared library / object
```

AOT 编译器的职责边界就停在 `.s`：

- 代码生成只输出 GNU as 可接受的 AArch64 汇编、`.cfi`、数据段和符号；
- `gcc`（或 `aarch64-linux-gnu-gcc`）负责汇编；`g++`（或 `aarch64-linux-gnu-g++`）负责链接、CRT、`-pie`、`-shared`、RPATH 和 C++ 运行时依赖；
- 编译器不实现 ELF object writer、重定位、节表、链接器和汇编器；
- `--aot=obj`、`--aot=exe`、`--aot=so`、默认 `--aot` 都是“生成 `.s` 后调用 GCC/G++ 驱动”的便捷模式，不是编译器后端的额外职责。

关键决策是：**AOT 以 MLBC 为输入，而不是重新从 AST 降低。** 理由：

1. 现有 `frontend/src/codegen.cpp` 是唯一活跃的语义 golden 实现，覆盖闭包、模式、trait、泛型、Tensor、Task 和自动微分；重写一份 AST→HIR 会复制大量边界行为，并带来长期分叉。
2. MLBC 已经是显式 CFG 的三地址寄存器代码，lift 成 SSA 的成本可控。
3. 带公共类型契约的预编译库 `.mlgb` 和缓存依赖能直接进入 AOT，不需要重新解析、检查依赖的普通函数体；旧格式产物按第 12 节迁移。
4. AOT 后端只依赖公共 MLBC 指令和类型契约，不依赖前端私有 checkpoint；前端将来若直接产出 typed HIR，也只需替换 lift 层。

前端必须在 MLBC 中保留已经确定的语义类型，避免后端从调用关系或 Cell 写入再次恢复。边界装箱、局部去箱化与全 Ref helper 基线仍是机器表示的选择；它们不取代源类型契约，也不能把未知 Bool 参数默认为 Int。公共类型、符号与代码映射见第 12 节。

这一选择不排斥未来把 HIR 变成前端的主 IR：届时 MLBC 成为 HIR→bytecode 的一个后端，AOT 直接消费 HIR，当前“MLBC→HIR lift”层可替换，LIR/宏/RA/帧/map 不变。

### 3.2 运行时分界

```text
+------------------------------+
| AOT 生成的机器码              |
| - 控制流、调用序列、栈帧      |
| - 安全点、屏障、helper 调用   |
+--------------+---------------+
               | mlrt_* / ml_gc_* C ABI
               v
+------------------------------+        +---------------------------+
| libmulang_runtime            |        | libmulang_gc              |
| - 对象模型、MetadataSpace    |<------>| - Eden/Survivor/Old       |
| - 常量/全局/类型/闭包        | C++    | - card table / CMS        |
| - invoke/builtin/extern      |        | - 暂停协议 / safepoint    |
| - AOT 栈遍历 / roots         |        | - 分配 / 屏障 / 统计      |
| - Task / Tensor / Autodiff   |        | - layout 回调 / 根回调    |
+--------------+---------------+        +---------------------------+
               |
               v
     libmulang_tensor / ext/*.so / 系统库
```

`libmulang_gc` 被 VM 和 AOT 同时链接。这样 VM 与 AOT 共享同一份对象头解释、卡表、CMS 标记队列、TLAB、暂停 epoch 和统计，不会出现“两套 GC 对 write barrier 理解不同”的问题。

### 3.3 组件与目录

| 组件 | 位置（计划） | 职责 |
| --- | --- | --- |
| GC 共享库 | `gc/` | 堆空间、复制/CMS、卡表、TLAB、暂停协议、根槽位、布局回调、C ABI |
| 运行时共享库 | `runtime/` | 对象模型、MetadataSpace、常量/全局、invoke、builtin、extern、栈遍历、AOT 启动 |
| AOT 编译器 | `aot/` | MLBC 解码/验证、HIR、LIR、宏表、寄存器分配、帧/map、**AArch64 汇编发射**；产物止于 `.s` |
| 目标描述 | `aot/target/aarch64/` | 寄存器、ABI、宏模板、GNU as 语法、CFI；x86-64 等后续目录不进 v1 构建 |
| GCC/G++ 驱动 | `aot/src/link.cpp` | 调用 `gcc` 汇编（`-c`）、`g++` 链接（exe/so）、`-shared` 和 RPATH |
| AOT 运行时入口 | `runtime/aot_main.cpp` | `main`、模块描述符、全局初始化、主 mutator、退出 |
| 解释器 | `vm/` | 保留现有 `VM`/`vm.cpp`，改为使用 runtime 与 GC |

计划中的文件树：

```text
gc/
  include/mulang_gc/gc.h          # 稳定 C ABI（AOT 使用）
  include/mulang_gc/gc.hpp        # runtime/VM 的 C++ 门面
  src/gc_core.cpp                 # 分配/复制/标记
  src/gc_space.cpp                # Eden/Survivor/Old/BOT/卡表
  src/gc_workers.cpp              # 复制 worker
  src/gc_runtime.cpp              # 暂停/epoch/根提供者
runtime/
  include/mulang_aot/rt.h         # mlrt_* helper ABI
  src/program_runtime.cpp         # image/globals/const/types/code registry
  src/aot_main.cpp                # AOT main/启动/退出
  src/aot_stack.cpp               # AOT 帧链/栈遍历
  src/invoke.cpp                  # mlrt_invoke/builtin/extern
  src/layout.cpp                  # ObjectKind -> MlGcLayout
aot/
  src/main.cpp                    # CLI/driver
  src/mlbc_decode.cpp             # 解码/验证
  src/hir.cpp                     # HIR/CFG/SSA/verifier
  src/lir.cpp                     # lowering/phi 消除/statepoint
  src/macro.cpp                   # 宏表/展开/窥孔
  src/regalloc.cpp                # 线性扫描
  src/frame.cpp                   # 帧/map/描述符
  src/emit.cpp                    # 汇编/CFI/rodata
  src/link.cpp                    # gcc 汇编 / g++ 链接（不做 ELF writer）
  src/target/aarch64.cpp          # v1 唯一目标
  # 后续：src/target/x86_64.cpp
```

CMake 目标：`mulang_gc`（SHARED + STATIC）、`mulang_runtime`（SHARED + STATIC，链接 `mulang_gc`）、`mulang_aot_start`（STATIC，AOT `main` 启动对象，PIC 编译以便 PIE/so 复用）、`mulang_aot`（STATIC，只产汇编的编译器）、`mulang-vm`（解释器，链接 runtime/GC）。`vm/CMakeLists.txt` 负责新增子目录和链接关系；安装脚本新增 `libmulang_gc.so`、`libmulang_runtime.so` 和 AOT 启动对象。

### 3.4 CLI

```text
mlc --aot INPUT -o OUT               # 生成 .s，并调用 g++ 链接为可执行文件（默认）
mlc --aot=exe INPUT -o OUT           # 显式可执行文件，同样由 g++ 链接
mlc --aot=so INPUT -o libfoo.so      # 生成 .s，再由 g++ -shared 产出共享库
mlc --aot=obj INPUT -o OUT.o         # 生成 .s，再由 gcc -c 产出目标文件
mlc --aot=asm INPUT -o OUT.s         # 只发射 AArch64 GNU 汇编；不调用 gcc
mlc --aot --target aarch64-linux ... # v1 默认且唯一支持的目标
mlc --aot --cc aarch64-linux-gnu-gcc # 汇编驱动，默认 aarch64-linux-gnu-gcc 或宿主 gcc
mlc --aot --cxx aarch64-linux-gnu-g++ # 链接驱动，默认 aarch64-linux-gnu-g++ 或宿主 g++
mlc --aot --aot-static ...           # 静态链接 runtime 归档（系统库仍可动态）
mlc --aot --aot-debug ...            # 保留符号、打开 HIR/RA/map 检查
mlc --aot --aot-keep-asm ...         # 保留中间汇编
mlc --aot --aot-trace=ra ...         # 输出寄存器分配 trace
mlc --aot --aot-conservative-roots   # 调试用：保守根，绕过精确 map（仅 bring-up）
mlc --aot --aot-no-poll              # 仅基准对照；禁用 poll，不可用于会触发 GC 的程序
```

`--backend vm` 仍表示现有解释器路径；`--aot` 与 `--write-bytecode`、`--build-library` 互斥。`--aot` 的输入可以是 `.ms` 文件、模块名或已有 `.mlgb`；v1 要求整程序可解析，不加载外部解释器代码。`--aot=asm` 不需要 GCC；默认/exe/so/obj 需要可用的 AArch64 GCC 工具链。

## 4 运行时 ABI 与对象模型

### 4.1 值表示

v1 采用“边界装箱、局部去箱化”的两层表示：

| 层 | 表示 | 用途 |
| --- | --- | --- |
| 堆/调用边界 | `MlValue`/`ObjPtr`，64 位指针，指向 `Obj` | 与解释器、builtin、extern、全局、闭包和 GC 兼容 |
| HIR 局部值 | `Ref` / `I64` / `F32` / `F64` / `Bool` / `Unit` | 算术、比较、分支、局部变量；由表示选择 pass 决定 |

全语言 helper 基线可以把所有 HIR 值的机器表示保持为 `Ref`，即每个算术操作调用 `mlrt_add_int` 之类的 helper；当前标量切片则已使用未装箱值。两种路径都必须保留前端的语义类型。全 Ref 基线把 GC/map 正确性与表示选择解耦，不需要后端重新做源类型推断。基线通过后，表示选择 pass 根据既有类型和操作契约选择未装箱表示：

- HIR 的 `AddI/SubI/MulI/...` 强制操作数为 `I64`，在需要时插入 `UnboxInt`；
- `AddF/AddD` 强制 `F32/F64`；
- `LoadField/ArrayGet/LoadCell/LoadGlobal/Call` 默认返回 `Ref`，在算术/比较使用点插入 `Unbox`；
- 需要 `Ref` 的使用点（`StoreField`、`MakeRecord`、`Call`、`Print`）插入 `Box`；
- Phi 的语义类型来自前端记录的合并点；仅当机器表示不一致时统一使用 `Ref` 并插入合法的 `Box`/适配。语义类型矛盾时报错，不能靠装箱掩盖。

未装箱值不是 GC 根；装箱值才是。这样 oop map 只需要记录 `Ref` 类型的槽位。

### 4.2 对象头与布局描述符

AOT 不直接依赖 C++ 对象布局。GC 共享库通过 `MlGcLayout` 访问对象：

```c
typedef struct MlSlotVisitor MlSlotVisitor;   /* 定义见 5.2 */

typedef struct MlGcLayout {
  uint32_t id;
  uint32_t flags;                 /* METADATA / LARGE / HAS_REFS ... */
  size_t mark_offset;             /* offsetof(Obj, mark) */
  size_t generation_offset;       /* offsetof(Obj, generation) */
  size_t allocation_size_offset;  /* offsetof(Obj, allocation_size) */
  size_t fixed_size;
  size_t (*object_size)(void* obj);          /* 可变长对象 */
  void   (*scan)(void* obj, MlSlotVisitor*); /* 调用 references()/oops_do */
  void*  (*clone_at)(void* dest, void* src, void* aux); /* 逐类型构造，禁止 memcpy；
                                                           aux 传入已预复制的宿主 payload */
} MlGcLayout;
```

`libmulang_runtime` 在启动时为每个 `ObjectKind` 注册一份 layout；`mark_offset` 等由 `offsetof` 计算。GC 核心只做地址运算，不包含 `object.hpp`。这样既保留现有 C++ 对象模型，又让 GC 可以独立成库。

AOT v1 的所有堆操作都走 runtime helper，不直接读对象头。后续把常用 layout 的 offset 发布为 `aot_layout.h` 常量，AOT 才能内联字段访问、分配快路径和屏障；启动时校验 `ml_layout_abi_version`、对象大小和关键 offset，不匹配则拒绝运行。

`TypeObj`、`Bool`、`Unit` 属于 MetadataSpace，不参与年轻代复制；layout 标记为 `METADATA`，GC 不移动、不回收。

### 4.3 调用约定

AOT 内部使用两类调用，并约定错误传递：

1. **AOT 内部调用（v1 统一 boxed）**
   ```c
   typedef uintptr_t MlValue;
   typedef MlValue (*MlAotEntry)(MlThread* t, MlValue closure, MlValue* args, uint32_t argc);
   MlValue ml_entry(MlThread* t, MlValue closure, MlValue* args, uint32_t argc);
   ```
   所有参数和返回值都是 `MlValue`。`ml_entry` 的 prologue 把 `closure` 和 `args` 中的引用参数落到本帧 home 槽位，然后设置 code descriptor 与 map id。动态调用统一经 `mlrt_invoke`：
   ```c
   MlValue mlrt_invoke(MlThread* t, MlValue callee, MlValue* args, uint32_t argc);
   ```
   `mlrt_invoke` 负责 FunctionObj/BuiltinFunction/ExternalFunction/部分应用的统一分派。v1 的 `CALL` 全部走这里；后续可通过 HIR 的 callee 传播或新增 `CALL_KNOWN` 恢复直接调用，并使用 typed entry。

2. **AOT → C++ helper（C ABI）**
   ```c
   MlValue mlrt_add_int(MlThread* t, MlValue a, MlValue b);
   MlValue mlrt_new_record(MlThread* t, uint32_t type_id, MlValue* fields, uint32_t n);
   ```
   第一个参数固定为 `MlThread*`。AOT 把线程上下文放在一个被调用者保存的寄存器中（v1 AArch64 用 `x28`；x86-64 后续用 `r15`），所有 helper 调用把它作为第一个参数传入；C++ helper 按 C ABI 保存该寄存器，因此跨 helper 调用保持有效。

   外部 native 模块仍走现有 C ABI；`mlrt_invoke` 在调用前后执行 `enter_native`/`leave_native`，并用 handle 保护参数与返回值。

3. **返回值与错误**
   - v1 所有 helper 返回 `MlValue`；可能抛 `VmError`/`GcOutOfMemory`/`TaskCancelled`。
   - AOT 帧不捕获异常；helper 的 C++ 异常沿机器栈展开到 task/main 顶层捕获。
   - 每个 AOT 帧发射 `.cfi_startproc/.cfi_def_cfa_offset/.cfi_offset`，保证 `.eh_frame` 能穿过汇编帧；AOT 帧不需要 LSDA，因为没有 catch/cleanup。

### 4.4 机器栈帧

```text
        高地址
        ┌────────────────────────────┐
        │ 调用者栈上传入参数          │  [fp + 16 ...]
        ├────────────────────────────┤
        │ return address             │  [fp + 8]
        │ saved caller fp            │  [fp]  <- fp
        ├────────────────────────────┤
        │ code descriptor pointer    │  [fp - 8]
        │ current map id (u32)       │  [fp - 16]
        │ previous AOT frame pointer │  [fp - 24]
        │ callee-saved registers     │  按目标 ABI
        │ spill slots                │
        │ statepoint ref slots       │  oop map 覆盖
        │ outgoing argument area     │  [sp, ...)
        └────────────────────────────┘  <- sp（16 字节对齐）
        低地址
```

`fp` 指向保存的调用者 `fp`；`[fp + 8]` 是返回地址；AOT 自己的元数据在 `fp` 下方。AOT 不依赖 `[fp]` 跨 C++ 帧，而使用 `[fp - 24]` 的 **AOT 帧链**。`MlThread` 保存 `aot_top`：

```text
prologue:
  stp x29, x30, [sp, #-16]!
  mov x29, sp
  sub sp, sp, #frame_size
  str xDesc, [x29, #-8]            ; code descriptor
  str wzr,  [x29, #-16]            ; map id，0 = empty map
  ldr x9, [x28, #THREAD_AOT_TOP]   ; x28 = MlThread*
  str x9, [x29, #-24]              ; previous AOT frame
  str x29, [x28, #THREAD_AOT_TOP]
  ... 把引用参数落到 home 槽位 ...
```

`frame_size` 是 `sub sp` 的字节数，覆盖 `[fp - frame_size, fp)`；保存的 `fp/lr` 占 `fp` 上方 16 字节，不计入 `frame_size`。

从 C++ 进入 AOT 时 `x28` 还没有设置。因此每个函数有两个符号：

```asm
ml_code_42_entry:          ; MlAotCode.entry，C++/动态调用入口
    .cfi_startproc
    stp x29, x30, [sp, #-32]!
    .cfi_def_cfa_offset 32
    .cfi_offset x29, -32
    .cfi_offset x30, -24
    mov x29, sp
    str x28, [sp, #16]     ; 保存 C++ 调用者的 x28
    .cfi_offset x28, -16
    mov x28, x0            ; 第一个参数是 MlThread*
    bl  ml_code_42_body
    ldr x28, [sp, #16]
    ldp x29, x30, [sp], #32
    ret
    .cfi_endproc

ml_code_42_body:           ; AOT→AOT 直接调用入口，假定 x28 已设置
    ... prologue（把 x28 当作 callee-saved 保存/恢复） ...
```

`MlAotCode.entry` 指向 `_entry` shim；AOT→AOT 直接调用可跳过 shim。x86-64 后续用 `mov r15, rdi` 对应，并在 shim 中保存/恢复 r15；v1 只实现 AArch64。body 的 callee-saved 列表包含 x28，因此 AOT→AOT 调用保存/恢复的是同一个 `MlThread*`。shim 不修改 `aot_top`，栈遍历从 body 帧开始。

这样即使 AOT 调用 C++ helper、helper 再回调 AOT，`aot_top` 链也只包含 AOT 帧，栈遍历不会误入 C++ 帧。该链的代价是每次调用两次访存；后续可把 `aot_top` 放到第二个保留寄存器或线程本地缓存中优化。

`frame_size` 在寄存器分配后确定，包含 callee-saved、spill、statepoint 槽和最大 outgoing 参数区；必须 16 字节对齐。

### 4.5 程序镜像与启动

AOT 可执行文件嵌入原始 MLBC 字节和一张代码描述表：

```c
typedef struct MlOopMap MlOopMap;   /* 定义见 10.2 */
typedef struct MlCaptureLayout MlCaptureLayout;

typedef struct MlAotCode {
  uint32_t code_id;
  const char* name;
  MlAotEntry entry;              /* boxed entry */
  uint32_t frame_size;
  uint32_t map_count;
  const MlOopMap* maps;
  uint16_t param_count;
  uint16_t capture_count;
  uint32_t static_signature_id;  /* public semantic function type */
  const MlCaptureLayout* captures; /* forward-declared runtime layout */
  uint32_t flags;
} MlAotCode;

typedef struct MlAotModule {
  uint32_t abi_version;
  const uint8_t* mlbc;
  size_t mlbc_size;
  const MlAotCode* codes;
  uint32_t code_count;
  uint32_t entry_code_id;
  const char* module_name;
} MlAotModule;
```

`MlCaptureLayout` 为运行时捕获布局描述符（具体编码待实现），由定义方的有序 capture 类型和选定的装箱/Cell 表示生成。闭包实例继续保存 code ID/描述符关联及具体环境值；间接调用始终传入对应环境，调用方不需要从源码推测 captures。此处的 `static_signature_id` 属于公共静态类型表，不是现有 `TypeSection` 的运行时类型 ID。

启动顺序：

1. `main` 从链接进来的 `ml_aot_module` 读取 MLBC，调用 `Loader` 解析并验证。
2. 创建 `MlRuntime`：`MetadataSpace`、`Heap`（GC 配置来自 `GcOptions::from_environment`）、`ExternalModuleRegistry`、全局槽位、常量缓存、类型描述符。
3. 初始化全局（`Uninitialized`/`Const`/`CodeObject`/`ExternalFunction`），与 [vm.cpp](../../vm/src/vm.cpp) 的 `initialize_globals` 语义一致。
4. 注册 `MlAotCode` 表：`code_id → descriptor`。
5. 附加主 `MlThread`，设置根提供者（AOT 栈 + handles + 全局 + pending/channel）。
6. 设置 `MULANG_VM_ARGUMENTS`/`MULANG_VM_EXECUTABLE`/`MULANG_VM_BYTECODE`，保持 `std.process` 行为与 VM 一致。AOT 没有独立字节码文件，`MULANG_VM_BYTECODE` 指向可执行文件自身。
7. 兼容 `std.test` 的子进程自调用：它使用 `process.executable()` + `process.bytecode()` 启动，并把 `MULANG_TEST_CASE` 放在环境变量中。AOT `main` 按 realpath 识别 `argv[1]` 等于自身可执行文件时，把它当作“字节码路径占位符”丢弃，剩余 argv 才是程序参数；普通启动则 `argv[1..]` 都是程序参数。
8. 调用 entry 的 native 入口；捕获异常并输出与 VM 一致的错误；正常退出前 `end`、detach、关闭 GC。
9. 打印返回值时遵循 `MULANG_VM_QUIET`，与 [vm/src/main.cpp](../../vm/src/main.cpp) 一致。

`mlbc` 仍由运行时解析，因此反射、类型表、方法表、常量和全局初始化不需要在汇编里重复编码；AOT 只替换“代码执行”部分。

## 5 GC 共享库

### 5.1 抽取边界

把现有 `Heap` 中与对象模型无关的部分下沉到 `libmulang_gc`：

| 现有位置 | 目标 | 说明 |
| --- | --- | --- |
| `vm/src/gc_space.cpp` | `gc/src/gc_space.cpp` | Eden/Survivor/Old、BOT、卡表；只依赖 layout 回调 |
| `vm/src/gc_workers.cpp` | `gc/src/gc_workers.cpp` | 复制 worker 池；不变 |
| `vm/src/gc_runtime.cpp` | `gc/src/gc_runtime.cpp` | 暂停协议、epoch、mutator 状态；根提供者回调 |
| `heap.cpp` 的分配/复制/标记 | `gc/src/gc_core.cpp` | `GcCore`；通过 `MlGcLayout` 扫描/复制 |
| `heap.cpp` 的对象构造 helper | 保留在 `runtime/` | `make_record`、`make_array` 等属于对象模型 |
| `object.cpp` 的 `check_read/check_write`、`references` | 保留在 `runtime/` | 由 layout 的 `scan` 回调调用 |
| `ScopedRoots/Handle` | `runtime/` + GC 根槽位 API | 根槽位注册在 GC，语义在 runtime |

`Heap` 保留为 runtime 的 C++ 门面，API 尽量不变，以免重写解释器和测试。`Heap` 内部持有 `GcCore`，把分配、屏障、root 注册转发给 GC。

抽取进度（2026-11-05）：`gc_space`/`gc_workers`/`gc_runtime`/`Mutator`/`Tlab`/`ScopedRoots` 已进入独立的 `libmulang_gc` 共享库；`GcHost` 定义 GC 库与宿主的回调，`Heap` 继承它并实现 `retire_tlab`、Minor/Full/CMS 入口和 `cms_*`。GC 库不包含 `object.hpp`，对象以 `void*` 传递、析构走回调。`GcCore` 已接管空间、TLAB 分配、`reserve/publish`、Minor/Full/CMS 编排和 `GcLayout`；`Heap` 只保留对象构造/`make_*`/`store`/`identity`。稳定 C ABI（`gc.h`）和 `gc-abi` 测试已落地；下一阶段是 AOT runtime 的对象 helper。当前 M1 状态为“部分完成”，详见 [gc/README.md](../../gc/README.md)。

### 5.2 GC C ABI

`gc/include/mulang_gc/gc.h` 是对 AOT 稳定的 C ABI；`gc/include/mulang_gc/gc.hpp` 是对 runtime/VM 的 C++ 门面（同版本构建，不承诺跨版本 ABI）。其余 C++ 符号隐藏可见性，AOT 只使用 C ABI。

```c
#define MLG_ABI_VERSION 1
typedef void* MlObject;
typedef struct MlHeap MlHeap;
typedef struct MlThread MlThread;

typedef struct MlSlotVisitor {
  void* ctx;
  void (*visit)(void* ctx, void* slot);   /* slot 指向一个 MlObject 槽位 */
} MlSlotVisitor;

typedef void (*MlRootVisitor)(void* ctx, void* slot);
typedef void (*MlRootProvider)(MlThread* t, MlRootVisitor visit, void* ctx);

/* MlThread 的公开前缀；AOT 用固定偏移访问，后续字段只能追加。 */
typedef struct MlThreadPublic {
  void* aot_top;        /* offset 0：当前 AOT 帧 */
  uint32_t poll_flag;   /* offset 8：GC 请求标志 */
  uint32_t state;       /* offset 12：调试状态 */
} MlThreadPublic;

typedef struct MlGcConfig {
  uint32_t abi_version;
  size_t eden_bytes;
  size_t survivor_bytes;
  size_t old_max_bytes;
  size_t large_object_bytes;
  size_t tlab_bytes;
  uint32_t workers;
  uint8_t promotion_age;
  double cms_trigger;
  int cms_enabled;
  int log;
  int stress_allocations;
} MlGcConfig;

MlHeap*  ml_gc_create(const MlGcConfig*, const MlGcLayout* layouts, size_t layout_count);
void     ml_gc_destroy(MlHeap*);
uint32_t ml_gc_abi_version(void);

MlThread* ml_gc_attach(MlHeap*, MlRootProvider provider);
void      ml_gc_set_stack_bounds(MlThread*, void* stack_low, void* stack_high);
void      ml_gc_detach(MlThread*);
void      ml_gc_poll(MlThread*);
void      ml_gc_safepoint_enter(MlThread*);
void      ml_gc_safepoint_leave(MlThread*);

void* ml_gc_alloc(MlThread*, uint32_t layout_id, size_t size);
void  ml_gc_publish(MlThread*, MlObject, int old_hint);
void  ml_gc_write_barrier(MlThread*, MlObject owner, void* slot, MlObject value);
MlObject ml_gc_load_ref(MlThread*, void* slot);   /* 并发搬迁模式使用 */

void ml_gc_handle_open(MlThread*, void* slot);
void ml_gc_handle_close(MlThread*, void* slot);

void ml_gc_request(MlThread*, int operation);
void ml_gc_wait(MlThread*, uint64_t epoch);
void ml_gc_enter_native(MlThread*);
void ml_gc_leave_native(MlThread*);
```

约束：

- `MlThread` 的实际定义以 `MlThreadPublic` 开头，私有字段只能追加；AOT 只使用 offset 0/8（`THREAD_AOT_TOP=0`、`THREAD_POLL_FLAG=8`），启动时校验 ABI 版本和前缀大小。
- `MlGcLayout` 在 `ml_gc_create` 时注册，之后不可变；`layout_id` 是稳定的小整数。`scan`/`clone_at`/`object_size` 回调使用 C 调用约定，不能触发 GC，不能分配 GC 对象；除宿主 `bad_alloc` 外不得抛异常。
- `ml_gc_alloc` 返回已对齐、未构造的内存；调用者必须在**没有任何 GC 点**的区间内完成对象构造和引用初始化，再 `ml_gc_publish`。这与现有 `Heap::allocate` 的“reserve → placement new → publish”协议一致。
- `ml_gc_write_barrier` 只负责标脏卡/CMS 插入标记，不写槽位；实际写入由 runtime/AOT 完成（保证 `HeapRef` 的原子访问）。
- `ml_gc_load_ref` 默认就是普通加载；只有 `--gc-concurrent-reloc` 模式才检查 forwarded tag 并自愈槽位。
- `ml_gc_safepoint_enter/leave` 用于 runtime helper 临时安装/恢复 AOT 帧状态（例如回调桥）；普通 AOT 代码只用 `ml_gc_poll`。
- 根提供者在暂停后由协调线程调用，必须只读被暂停线程的栈和根表，不能分配或获取可能阻塞的锁。

### 5.3 分配协议

AOT 的分配最终落在 runtime helper，而不是直接调用 `ml_gc_alloc`：

1. helper 把需要保活的引用参数复制到 `ScopedRoots`/`Handle`（宿主分配，不触发 GC）。
2. 调用 GC 分配入口：内部先 poll，必要时请求 Minor/Full，然后预留内存（TLAB/Eden/Old）。
3. helper 用 C++ placement new 构造对象；引用槽位通过 `HeapRef` 初始化。
4. `ml_gc_publish`：老年代记录初始出边（卡表/CMS），年轻代加入 Eden/TLAB 可见集合。
5. 返回 `MlObject`。

这与现有 `Heap::allocate`/`publish` 完全一致。AOT 的 statepoint 保证在步骤 2 时当前帧的活引用都在 map 覆盖的栈槽里；helper 的 `ScopedRoots` 保证参数不会因为步骤 2 的搬动而失效。

### 5.4 写屏障

所有**堆内引用槽位**的写入必须经过统一屏障。当前语义：

```text
store(slot, value)
  if owner.generation == Old && value != null && value.generation == Young:
      card_table.dirty(&slot)
  if cms_phase == Mark || cms_phase == AwaitRemark:
      cms.discover(value)        // insertion barrier
```

AOT 的写入点与处理：

| 写入点 | 处理 |
| --- | --- |
| `StoreField` | `mlrt_set_field` → `Heap::store`（写 + 卡表 + CMS） |
| `ArraySet` | `mlrt_array_set` → 同上，按实际元素槽位标卡 |
| `StoreCell` | `mlrt_cell_set` → 同上 |
| 闭包捕获、record/array/tuple 构造 | 构造后 `publish`；老年代对象在 `record_edges_locked` 中补卡/CMS |
| `StoreGlobal` | 根槽位写入，不标卡；CMS 的初始标记/remark 重扫根保证正确 |
| statepoint spill / reload | 栈上根槽位，不标卡；GC 暂停时统一扫描/更新 |
| 内建 iterator / 方法绑定 / GC 自身晋升 | runtime 内部仍走 `Heap::store` 或 `record_edges_locked` |

优化路径：

- **v1**：AOT 每个写操作调用 `mlrt_set_field`/`mlrt_array_set`/`mlrt_cell_set`，由 C++ helper 完成原子写和屏障。正确性优先。
- **v2**：宏展开为内联快路径：
  ```text
  str value, [owner, #field]
  ldrb wtmp, [owner, #GEN_OFF]
  cmp wtmp, #OLD
  b.ne done
  cbz value, done
  ldrb wtmp, [value, #GEN_OFF]
  cmp wtmp, #YOUNG
  b.ne cms
  bl ml_gc_card_mark_slow
  cms:
  ldr wtmp, [gc_cms_phase]
  cbnz wtmp, ml_gc_shade_slow
  done:
  ```
  这里仍然通过 GC C ABI 的慢路径处理标卡与 CMS，AOT 只内联判断。所有内联 offset 来自版本化 `aot_layout.h`。
- **批量初始化**：`mlrt_new_array_from(values, n)` 在发布时一次性记录出边；不要先发布空数组再逐元素写而不标卡。若语言语义要求先分配后填充，则每个 `ArraySet` 仍走屏障，或提供 `mlrt_array_fill_refs` 批量接口并在结束时标卡/CMS 扫描。

写屏障不能只覆盖字节码 opcode。AOT 必须覆盖所有 helper 内部的写入路径（方法绑定、iterator、record 构造、Tensor/Autodiff 内部引用、资源 payload），这也是把写入集中到 `Heap::store` 的原因。

写入本身必须先于屏障完成，并具有 release/顺序一致语义，CMS 线程才能看到“新值已发布”后再决定是否补标记。AOT 内联写 AArch64 使用 `stlr`；x86-64 后续按 TSO 用普通 store。v1 由 `Heap::store` 的原子接口统一保证。

### 5.5 读屏障

当前 GC 的搬动只发生在 STW 暂停期间：所有 mutator 停泊、根被枚举、对象复制完成后才恢复。AOT 的 statepoint 模型保证恢复后代码从已更新的栈槽重新加载引用，不会持有未登记的旧指针。因此**默认模式不需要读屏障**，堆引用加载可以直接 `ldr`。这也是当前设计可以只讨论写屏障的原因。

设计仍然保留读屏障接口和 `--gc-concurrent-reloc` 模式，但它是**独立的设计门**，不是简单加一个开关：

- 并发搬迁要求 mutator 在任意时刻都能被 GC 找到并更新它持有的引用。寄存器不在根提供者的枚举范围内；如果对象在 mutator 运行期间被搬动，寄存器里的旧指针就会失效。
- 因此并发搬迁模式必须满足以下之一：
  1. **always-spilled**：引用在任意 GC 可能发生的时刻都位于可映射的栈槽/handle 中，寄存器只在单条不触发 GC 的指令内短暂持有引用；所有从堆槽位、全局、handle 加载引用的操作都经过 `ml_gc_load_ref`；
  2. **间接层**：对象访问统一经由 Brooks 指针/句柄，寄存器保存的是稳定间接地址。
- 当前 statepoint 设计允许引用在两条 safepoint 之间驻留寄存器，**不足以支撑并发搬迁**。启用该模式需要把“引用可否驻留寄存器”的策略改成 always-spilled，并重新验证 RA/map；不能只打开读屏障宏。
- 在该模式下，加载序列为：
  ```text
  ldr x0, [slot]
  cbz x0, done
  ldr x9, [x0, #MARK_OFF]
  tbnz x9, #0, slow          ; mark tag == forwarded
  done:
  ```
  慢路径读取 forwardee，用 CAS 自愈 `slot`，返回新地址。堆槽位、全局/handle 槽位以及 always-spilled 的局部槽位都需要该序列。
- 写屏障在并发搬迁模式下还必须配合 SATB 或增量更新策略；当前 CMS 的 insertion barrier 已覆盖标记正确性，搬迁本身由转发协议保证。
- 该模式必须先通过“每次 safepoint 强制搬迁”的压力测试，才能用于生产。

换句话说：**读屏障不是无条件加的；它由 GC 的并发搬迁契约决定。** 默认 STW 模式下省略它是正确的；开启 `--gc-concurrent-reloc` 时，必须同时满足 always-spilled 或间接层，并由宏表统一插入加载屏障，不能靠人工在每个加载点判断。v1 只提供 `ml_gc_load_ref` 的 identity 实现和宏表开关，不承诺并发搬迁可用。

### 5.6 安全点

AOT 在以下位置插入 poll：

- 函数入口之后（参数已落栈）、循环回边、`return` 之前（可选）；
- 所有可能分配或进入 runtime 的 helper 调用之前；
- `mlrt_invoke`、外部 native 调用、Task 操作之前；
- 显式 `mlrt_safepoint`（调试/压力模式）。

v1 可以保守地把所有 `mlrt_*` helper 调用都当作安全点（即使其中一部分不会分配），M6 再按 helper 元数据分类，减少不必要的 spill。

poll 的快路径只读一个全局/线程标志：

```text
ldar w9, [x28, #THREAD_POLL_FLAG]   ; x86-64 后续用普通 mov
cbnz w9, slow_poll
```

`poll_flag` 由 GC 以 release 写入，AOT 以 acquire 读取；这是“请求可见”与“停泊确认”之间的同步点。不能用 relaxed 读并假设最终可见。

慢路径调用 `ml_gc_poll(t)`；GC 协调线程设置请求后，mutator 在下一个 poll 停泊，`GcRuntime` 调用该线程的根提供者。停泊协议、epoch、TLAB 退休沿用 [gc_runtime.cpp](../../vm/src/gc_runtime.cpp)。

AOT 必须保证任何长循环都有回边 poll；否则另一个 mutator 触发的 GC 可能永远等不到该线程。这是 AOT 与解释器“每条指令前 poll”最大的不同，需要 HIR/LIR 的循环识别和 verifier 检查。

### 5.7 线程、native 与 Task

- 每个 AOT 执行线程在启动时 `ml_gc_attach`，注册根提供者和栈边界；结束时 detach。
- `MlThread` 保存 `aot_top`、handle 链、native depth、poll 状态、栈顶/栈底。
- native helper 调用 `ml_gc_enter_native`/`leave_native`；native 期间仍响应暂停，但根必须由 handle 保护。
- Task 线程是一个独立的 `MlThread` + native 栈；`spawn` 创建线程并运行目标 code_id 的 native entry；join/cancel/channel 由 runtime 管理。
- 根提供者必须覆盖：AOT 帧链、handles、全局、pending task initial、channel 队列、构造函数 singleton、常量缓存。

### 5.8 VM 共用

`Heap` 的公开 API 与测试保持不变；内部改为 `GcCore`。验收要求：

- `ldd build/vm/mulang-vm` 显示 `libmulang_gc.so`；
- `ctest -R 'gc|heap|vm-gc'` 全绿，worker 1/2/4、CMS、压力、native 生命周期不回归；
- `gc-bench` 与抽取前同一量级（不要求首版更快）；
- `MULANG_GC_*` 环境变量语义不变；
- ASAN/TSAN 构建通过。

## 6 HIR

### 6.1 设计原则

1. **值 SSA**：每个 SSA 值只定义一次，使用受支配；Phi 在控制流合并点。
2. **显式 CFG**：基本块 + 终止指令；没有隐式 fallthrough。
3. **显式效果**：分配、调用、写内存、poll 都是显式指令；优化不能跨过未知效果。
4. **值类别**：`Ref` 与非引用标量区分；这直接决定 oop map。
5. **可验证**：dominance、类型、safepoint 覆盖、map 完整性都能独立检查。
6. **不建 Memory SSA**：v1 的内存操作按程序顺序保守处理；Cell/字段/数组的 load/store 是显式指令，别名分析后置。

### 6.2 类型与值类别

```text
HirValueType = (static_type_id, form, representation)
form = Value | Cell     // frontend lowering result; Cell(T) holds T
representation =
  Ref              // boxed value / Cell / heap object; GC reference
  I64
  F32
  F64
  Bool
  Unit
  RawPtr            // 仅 runtime 内部/调试，不进入用户值
```

`static_type_id` 是前端确定的语义类型，`form` 来自 MLBC lowering 元数据，二者不是调试附加信息。AOT 选择 `representation`：装箱 Int 为 `(Int, Value, Ref)`，共享 Bool Cell 为 `(Bool, Cell, Ref)`；不能从寄存器宽度反推源类型。`Ref` 是唯一可能成为 GC 根的表示。Bool 可以用 64 位寄存器承载，但仍保留 Bool 语义；Unit 表示可以不占值槽位。

### 6.3 指令集（草案）

| 类别 | 指令 |
| --- | --- |
| 常量/参数 | `ConstInt/ConstFloat/ConstDouble/ConstString/ConstUnit/Param` |
| 全局/内存 | `GlobalLoad/GlobalStore`、`CellAlloc/CellLoad/CellStore`、`FieldLoad/FieldStore`、`ArrayLoad/ArrayStore`、`TupleLoad` |
| 分配 | `NewRecord/NewArray/NewTuple/NewClosure/NewString` |
| 算术 | `AddI/SubI/MulI/DivI/ModI/BitAnd/BitOr/BitXor/Shl/Shr`、`AddF/...`、`AddD/...` |
| 比较/转换 | `Cmp(kind, a, b)`、`UnboxInt/UnboxFloat/UnboxDouble`、`Box`、`TypeId` |
| 调用 | `CallDirect(code_id, args)`、`CallIndirect(callee, args)`、`BindMethod`、`Return` |
| 控制流 | `Jump`、`Branch(cond, true, false)`、`Switch`、`Phi`、`Unreachable` |
| 运行时 | `Print`、`FormatString`、`RuntimeCall(op, args)`（Tensor/Task/Resource/Autodiff/字符串/动态算术） |
| GC | `Safepoint`（map id 在 LIR/RA 后分配）、`Alloc`（隐含 safepoint）、`WriteBarrier`（可由 store 隐含） |

全语言 helper 基线的 `CallIndirect` 可覆盖 MLBC `CALL`；`CallDirect` 需要已确定的目标身份、ABI 和环境来源，可复用前端操作记录。`Cmp` 的 `kind` 对应 MLBC `CmpKind`，语义类型来自公共元数据，机器操作数表示由表示选择决定。已知联合/trait 等类型可按契约调用动态 helper；缺失类型必须拒绝，不能以动态比较掩盖元数据缺失。

### 6.4 从 MLBC 构造 SSA

1. **解码与验证**：读取指令及第 12 节的公共类型、符号、代码映射；检查记录覆盖、ID/pc 边界、参数/返回/capture/Cell/调用契约，以及操作数范围、跳转目标和参数表。缺失或矛盾时拒绝，不进入源类型恢复路径。
2. **CFG**：以跳转目标、跳转后继、`Return` 为 leader 划分基本块；删除不可达块；为每个块记录 `pc` 范围。
3. **局部值编号**：MLBC 寄存器视为可变变量；`Mov` 是定义；`AllocCell` 等产生引用值。
4. **SSA 构造**：用 sealed-block 算法或 dominance frontier 插入 Phi。大部分 `fn.reg()` 分配的寄存器本来就是单赋值，Phi 主要出现在 `And/Or`、`match`、分支合并和循环回边。函数参数按 `param_count + capture_count` 展开；captures 从 `closure.captures` 读取，在入口落到 home 槽位。
5. **类型附着与表示选择**：参数/capture、各定义和合并点使用前端记录的语义类型及 Value/Cell 形式。SSA 重命名保持这些关联；表示选择决定 Ref/标量并插入 Box/Unbox，不从调用者或 StoreCell 推断签名，不替前端求解泛型/公共分支类型。
6. **效果标注**：`Call`、`New*`、`Safepoint`、`RuntimeCall` 标为 may-allocate/may-GC；`FieldStore/ArrayStore/CellStore/GlobalStore` 标为写效果。
7. **循环识别**：标出自然循环/回边，确保回边有 `Safepoint`；IR verifier 拒绝没有 poll 的循环。
8. **构造 map 的输入**：每个 `Safepoint` 记录当时的活 `Ref` 值集合；LIR 的 statepoint lowering 再分配槽位。
9. **HIR dump**：`--aot-emit-hir` 输出文本，供测试和调试；格式稳定，便于 diff。

### 6.5 内存与 GC 语义

- `New*`、`Call*`、`RuntimeCall` 是 safepoint；它们可能触发 GC，因此其后的引用值必须从 map 覆盖的槽位重新加载。
- `FieldStore/ArrayStore/CellStore` 隐含写屏障；HIR 不暴露裸 `StoreRef`，除非是 statepoint spill。
- `GlobalStore` 是根槽位写，不需要卡表；CMS 依赖 remark 重扫根。
- `Ref` 值不能由整数伪造；`Unbox/Box` 不能改变对象身份。
- 默认 STW 模式下，GC 不会在两条 HIR 指令之间异步搬动；只在 safepoint 发生。优化可以把非 safepoint 的相邻指令重排，但不能跨 safepoint 移动引用加载/存储，除非证明没有别名且不改变根集合。`--gc-concurrent-reloc` 模式不满足该前提，需要按第 5.5 节的 always-spilled/间接层约束重新验证优化规则。

### 6.6 HIR 优化（分阶段）

v1 只做必要清理，避免优化引入语义风险：

- 常量折叠、复制传播、死代码删除；
- `Mov` 消除；
- 不可达块删除；
- 简单分支合并（`Cmp` + `Branch`）。

后续（M6）：

- **Cell 标量替换**：MLBC 为局部变量/参数生成 Cell；如果 Cell 不逃逸（不进入闭包、record、array、全局，不被取地址），把 `AllocCell/LoadCell/StoreCell` 转成 SSA 变量，循环处生成 Phi。这是 AOT 性能的关键，否则每个局部变量都是一次分配 + 一次加载。
- 逃逸分析、闭包捕获优化；
- 字段/数组 load-store 转发（同址、无中间写）；
- 小函数内联；
- 直接调用恢复；
- 循环不变量外提（谨慎，需保持 safepoint 位置合法）。

浮点优化不做重结合，除非显式 `--ffast-math`（默认关闭），以保持与 VM 一致。

### 6.7 HIR 验证

`--aot-debug` 默认开启：

- 每个值恰好一个定义；所有使用被定义支配；
- Phi 的入边数量与前驱一致；
- 每个值的语义类型及 Cell/capture/调用契约与公共元数据一致；合并点不重新推导源类型；
- `Ref`/标量类别一致；`Box/Unbox` 类型匹配；
- 每个可能分配/调用的指令前有安全点状态；
- 每个循环至少一个 `Safepoint`；
- 每个 `Safepoint` 的活 `Ref` 集合可被后续 map 覆盖；
- 没有从 `Unit` 到 `Ref` 的隐式转换。

验证失败视为编译器 bug，直接报错而不是生成代码。

## 7 LIR

### 7.1 定位

LIR 是 HIR 与目标指令之间的中间层：

- 非 SSA；Phi 在 HIR→LIR 时消除为块边上的并行复制；
- 三地址；操作数可以是虚拟寄存器、立即数、栈槽、符号、内存 `[base + offset]`；
- 显式调用约定、clobber、固定寄存器；
- 显式 `Safepoint`/`StackStore`/`StackLoad`；
- 目标无关；目标相关的部分只在宏表和 Target 描述中。

### 7.2 指令（草案）

```text
Label, Jump, Branch(cond, true, false), Return
Move, Const, Load, Store, Lea
Add/Sub/Mul/Div/Mod/And/Or/Xor/Shl/Shr/Cmp
Call(callee, args, result, clobbers, safepoint?)
CallRuntime(symbol, args, result, clobbers, map_id)
Safepoint(map_id)
StackStore(slot, value), StackLoad(value, slot)
ParallelCopy(pairs)
```

v1 的大多数 HIR 指令直接变成 `CallRuntime`，例如 `AddI` → `CallRuntime("mlrt_add_int")`。这保证语义，同时让寄存器分配/帧/map/调用序列先跑通。

### 7.3 HIR → LIR

- Phi 消除：在临界边插入并行复制；用临时寄存器打破环。
- 表示选择：插入 `Box/Unbox`；v1 可以全 `Ref`，不插入。
- 调用：v1 所有 `Call` → `CallRuntime("mlrt_invoke", [callee, args...])`；args 先写入 outgoing 参数区/数组。后续 `CallDirect` → 目标 ABI 调用。
- 分配：`NewRecord` → `CallRuntime("mlrt_new_record")`；后续宏展开为分配快路径 + 慢路径。
- 内存：`FieldLoad` → `Load [obj + offset]` 或 `CallRuntime("mlrt_get_field")`；v1 后者。
- 安全点：在每个 `CallRuntime`/`Call`/`Safepoint` 前插入 statepoint lowering（第 9.4 节）。
- 分支：`Branch(cond)` → `Cmp` + 条件跳转（宏融合）；条件为 `Ref` 时调用 `mlrt_truthy`。

### 7.4 示例

Mulang：

```mulang
def fact(n : Int) : Int {
    if (n <= 1) { return 1; }
    return n * fact(n - 1);
}
```

HIR（v1 全 Ref，示意）：

```text
fn fact(%n: Ref) -> Ref {
entry:
  %one = const.int 1
  %cmp = call @mlrt_cmp(Le, %n, %one)    ; safepoint
  branch %cmp, then, else
then:
  return %one
else:
  %n1 = call @mlrt_sub_int(%n, %one)      ; safepoint
  %c = global.load fact                   ; Ref
  %r = call @mlrt_invoke(%c, [%n1])       ; safepoint
  %out = call @mlrt_mul_int(%n, %r)       ; safepoint
  return %out
}
```

LIR（示意）：

```text
fact:
L0: v0 = arg0
    v1 = const 1
    v2 = callrt mlrt_cmp(Le, v0, v1) map=1
    branch v2, L1, L2
L1: return v1
L2: v3 = callrt mlrt_sub_int(v0, v1) map=1
    v4 = global.load fact
    v5 = callrt mlrt_invoke(v4, [v3]) map=2
    v6 = callrt mlrt_mul_int(v0, v5) map=1
    return v6
```

宏展开后，每个 `callrt` 变成“参数搬移 + `bl helper` + 结果搬移”，并在调用前写入当前 map id、溢出活引用。

## 8 指令选择：宏扩展

### 8.1 为什么用宏扩展

完整的树模式匹配/自动指令选择对 v1 过重，且难以审计 ABI、屏障和安全点。宏扩展把“一个 LIR 操作对应哪段目标指令”写成显式表：

- 每个宏声明操作数模式、结果约束、clobber、固定寄存器、额外慢路径；
- 展开结果确定、可 diff、可单测；
- ABI/屏障/安全点这些“不能错”的序列集中在一处；
- 后续优化只需增加/替换宏，不需要重写选择器。

宏不是 C 预处理器；它是编译器内部的 `Macro` 数据结构，按优先级匹配。

### 8.2 宏描述

```cpp
struct Macro {
  LirOp op;
  OperandPattern dst, lhs, rhs;   // Reg / Imm / Mem / Stack / Any
  uint32_t priority;
  std::vector<MachInst> body;     // 目标指令模板
  RegMask clobbers;
  RegMask fixed_uses;
  bool emits_call;
  bool is_safepoint;
  const char* slow_path;          // 可选：慢路径符号
};
```

展开算法：

1. 按 `op` 取候选宏，按操作数模式匹配，选择优先级最高且约束可满足者。
2. 为模板中的虚拟寄存器分配新的 vreg 编号；立即数/栈槽/全局符号直接替换。
3. 记录 clobber 和固定寄存器，供 RA 使用。
4. 如果宏带慢路径，生成 `FastPath`/`SlowPath` 两个块，慢路径调用 helper 后跳回。
5. 对展开后的 MachIR 做窥孔：`Const + Add` → 立即数、`Cmp + Branch` → 融合、`Load + Add` → 寻址模式、连续 `Move` 消除。

### 8.3 典型宏

| LIR | AArch64 宏（v2 内联示意） | 说明 |
| --- | --- | --- |
| `AddI d,a,b` | `add d,a,b` | 标量未装箱时 |
| `Cmp + Branch` | `cmp a,b; b.cond L` | 条件码/标志 |
| `FieldLoad d,o,#off` | `ldr d,[o,#off]` + 可选读屏障 | 默认无读屏障 |
| `FieldStore o,#off,v` | `str v,[o,#off]` + 写屏障宏 | 见 5.4 |
| `CallRuntime` | `mov x0,ctx; mov x1,...; bl sym; mov d,x0` | 参数按 C ABI |
| `Safepoint` | `str map_id,[fp,#-16]; bl ml_gc_poll` | statepoint |
| `NewRecord` | `mov args; bl mlrt_new_record` | v1 慢路径 |
| `Alloc` 快路径 | TLAB bump + header init + `bl ml_gc_publish` | v2 |

写屏障宏（v2）必须保留 clobber 声明，尤其是临时寄存器、条件标志和 `lr`。任何宏都不能隐式破坏 `x28`/`r15` 的线程上下文。

### 8.4 窥孔与调度

v1 不做指令调度，依赖 CPU 乱序；只做局部窥孔：

- 立即数折叠（`add d,a,#imm`）；
- 条件分支融合；
- 冗余 `mov` 删除；
- 栈槽 load/store 合并（在 RA 之后，基于实际 spill）；
- 常量池物化（大立即数/浮点常量）。

v2 可在 MachIR 上做基本块内调度，但必须保持 safepoint、调用和屏障的相对顺序；v1 明确不做。

## 9 线性扫描寄存器分配

### 9.1 活跃性与区间

在 MachIR 上：

1. 线性化基本块，给每条指令编号。
2. 计算每个块的 use/def，反向数据流得到 live-in/live-out。
3. 对每个 vreg 构造 live interval：`[start, end]`，可带 holes（循环/分支导致的不连续）。
4. 按寄存器类分组：`GPR`、`FPR32`、`FPR64`；v1 全 Ref 时只有 GPR。
5. 固定区间：ABI 参数寄存器、返回值寄存器、`x28`/`r15` 上下文、栈指针/帧指针不可分配。

### 9.2 算法

```text
for each class:
  sort intervals by start
  active = []
  for interval in intervals:
    expire old intervals where end < interval.start
    if no free register:
      spill = interval with farthest end
      if spill.end > interval.end:
        assign spill's register to interval
        spill spill
      else:
        spill interval
    else:
      assign a free register (prefer callee-saved for long/ref intervals)
    add to active
rewrite: replace spilled vregs with stack slots; insert loads/stores
```

v1 只做一轮分配 + 重写；如果重写引入新的短区间，允许再跑一轮，最多两轮。溢出槽位按寄存器类复用，由活跃性着色。

### 9.3 调用点与安全点规则

这是 AOT 正确性的核心：

- **调用者保存寄存器不跨调用保活**：RA 在调用点切分区间；跨调用的值分配到 callee-saved 或溢出。
- **所有 `Ref` 在 safepoint 必须位于栈槽**：statepoint lowering 在 RA 之前插入 `StackStore/StackLoad`，因此 RA 不需要“寄存器根位图”。这是本设计选择 statepoint 模型的原因。
- **调用参数**：v1 所有参数先写入 outgoing 参数区/临时数组，再由 helper 读取；helper 在第一个 GC 点前把引用参数复制到 `ScopedRoots`。调用点 map 只覆盖 caller 的 live-across 引用。
- **返回寄存器**：`MlValue` 返回在 ABI 返回寄存器；调用后立即落到 vreg/栈槽，再参与后续 map。
- **固定寄存器**：`x28`/`r15` 不可分配；`sp`/`fp` 不可分配；ABI 参数/返回寄存器通过固定区间和 move 处理。
- **callee-saved 引用**：跨调用仍在寄存器中的引用必须溢出到 caller 的 statepoint 槽。callee 在 prologue 里保存的 callee-saved 寄存器副本**不是权威根**，也不会被 GC 更新；返回后 caller 必须从 statepoint 槽 reload，不能使用 callee 恢复的旧寄存器值。RA 用区间切分保证旧寄存器在调用后不再被使用。

### 9.4 Statepoint lowering

在 HIR→LIR 之后、RA 之前执行：

```text
for each safepoint S:
  live = { v | v is Ref and live at S }
  for v in live:
    slot = allocate_statepoint_slot(v, S)
    insert StackStore(slot, v) before S
    replace uses of v after S with v' = StackLoad(slot)
  map_id = intern_map(bitset(slots))
  S.map_id = map_id
```

细节：

- 每个 `v` 在 S 之后的使用都改成从槽位重新加载；这自然切断了 RA 的区间，避免在 safepoint 后继续使用旧寄存器。
- 槽位可以按活跃性复用；v1 允许每个 safepoint 独立分配，帧稍大但实现简单。
- map id 0 保留为“无根”；没有 live Ref 的 safepoint 使用 0。
- map 位图覆盖整个帧（`frame_size / 8` 个槽位）；bit i 对应 `[fp - 8*(i+1)]`。帧内的 code desc/map id/prev fp 槽位（slot 0..2）永远为 0；返回地址在 `fp` 上方，不在 map 范围内。
- 相同位图去重，`MlAotCode.maps` 保存唯一 map；safepoint 只存 map id。
- 这个 pass 也让“所有引用在 safepoint 都在栈上”成为可验证不变量；RA 不需要知道 GC。

### 9.5 帧布局

RA 完成后：

```text
frame_size =
  8 (code desc)
  + 8 (map id)
  + 8 (prev aot fp)
  + callee_saved_bytes
  + spill_slots * 8
  + statepoint_slots * 8
  + outgoing_args_bytes
  + padding to 16
```

`frame_size` 只计算 `fp` 下方的局部帧；保存的 `fp/lr` 额外占 16 字节，总栈增长为 `16 + frame_size`。`sp` 在 prologue 后固定不变；outgoing 参数区位于 `[sp, sp + outgoing_args_bytes)`。调用时只写该区域，不调整 `sp`（变参调用除外，v1 不使用）。

### 9.6 确定性与 trace

- 区间排序使用 `(start, vreg_id)` 全序；活跃列表按 `end` 排序，平局按 vreg id。
- 不遍历 `unordered_map` 生成代码；所有表排序。
- `--aot-trace=ra` 输出 JSON：函数、区间、分配、溢出、map id；可选兼容现有 RA 查看器的 schema（后续）。
- 同一输入、同一编译器、同一目标应产生逐字节相同的汇编。

## 10 栈 oop map 与 GC roots

### 10.1 根集合

AOT 进程的根由 runtime 根提供者枚举：

1. 所有已附加 `MlThread` 的 AOT 帧链；
2. 每个线程的 handle/ScopedRoots；
3. 全局槽位；
4. pending task initial、channel 队列、构造函数 singleton、常量缓存；
5. 解释器 frame（仅混合模式；v1 不启用）。

GC 核心不关心这些来源，只接收 `void* slot` 列表。

### 10.2 帧描述

每个 AOT 函数有：

```c
typedef struct MlOopMap {
  uint32_t slot_count;      /* frame_size / 8 */
  uint64_t bits[];          /* bit i => [fp - 8*(i+1)] */
} MlOopMap;

typedef struct MlAotCode {
  ...
  uint32_t frame_size;
  uint32_t map_count;
  const MlOopMap* maps;
} MlAotCode;
```

帧内 `[fp-8]` 存 `MlAotCode*`，`[fp-16]` 存当前 `map_id`，`[fp-24]` 存上一层 AOT 帧。栈遍历不需要按返回地址查表，也不需要保存 PC；map id 在每次 safepoint 前写入，正好描述该调用点的根集合。这样：

- 叶子函数的 poll、helper 调用、AOT 调用都走同一个序列；
- 下层帧的 map id 保留在它的调用点，栈遍历直接读取；
- 不需要 DWARF/ unwind table 才能找根（`.eh_frame` 只用于异常展开）。

### 10.3 Map 编码

- `slot_count = frame_size / 8`，帧大小在 RA 后确定。
- 位图按 64 位字存储；map 去重；`map_count` 通常远小于指令数。
- 如果帧很大且 map 稀疏，可增加 `slot_base + span` 压缩；v1 先用完整位图，简单且可验证。
- map 中只包含 `Ref` 槽位；未装箱标量、返回地址、code desc、map id、prev fp 都是 0。
- 每个 map 在 `--aot-debug` 下可由 `ml_aot_dump_maps` 打印为 `slot -> 类型`，便于和 RA trace 对照。

### 10.4 栈遍历

```text
walk(thread):
  frame = thread->aot_top
  while frame:
    desc   = *(MlAotCode**)(frame - 8)
    map_id = *(uint32_t*)(frame - 16)
    prev   = *(void**)(frame - 24)
    map    = desc->maps[map_id]
    for each set bit i:
      visit(frame - 8*(i+1))
    frame = prev
```

- `thread->aot_top` 在每次 AOT prologue 更新、epilogue 恢复；C++ helper 帧不在链上。
- GC 只在 mutator 停泊后遍历；栈内存稳定，不需要原子读。
- 遍历时把槽位地址交给 GC；GC 通过 runtime 的 visitor 读取/更新（堆槽位用原子接口，栈槽位在暂停期可普通写）。
- 如果某个 frame 的 `map_id` 超出 `map_count`，视为堆损坏/fatal，拒绝继续。

### 10.5 Safepoint 序列

下面的 `MAP_ID = -16`，`SP0` 是一个 statepoint 槽位（例如 `-32`）。

```text
; v3 是跨调用活引用
str x3, [fp, #SP0]          ; statepoint spill
mov w9, #7
str w9, [fp, #MAP_ID]       ; 当前帧的 map
bl  mlrt_new_record         ; 可能 GC
ldr x3, [fp, #SP0]          ; reload（GC 可能已更新）
```

对于 `ml_gc_poll` 本身：

```text
str x3, [fp, #SP0]
mov w9, #7
str w9, [fp, #MAP_ID]
bl  ml_gc_poll
ldr x3, [fp, #SP0]
```

对于 AOT→AOT 调用：caller 在调用前设置自己的 call-site map id；callee prologue 设置自己的 map id。GC 在 callee 内发生时，两个帧分别用自己的 map 更新。

对于 helper 调用：caller 设置 call-site map id；helper 在第一个 GC 点前把引用参数复制到 handle；helper 内部若回调 AOT，回调 trampoline 设置新的 `aot_top`，链完整。

### 10.6 调用点/分配点/屏障的分工

| 位置 | 谁负责根 |
| --- | --- |
| AOT 调用 AOT | caller 的 call-site map + callee 的 prologue map |
| AOT 调用 runtime helper | caller 的 call-site map（live-across）+ helper 的 `ScopedRoots`（参数/临时） |
| runtime helper 回调 AOT | 回调 trampoline 建立新帧；外层 AOT 帧仍在链上 |
| AOT 调用 external native | `mlrt_invoke` 用 handle 保护参数/返回值；`enter_native` |
| allocation helper | helper 先 root 参数，再 poll；caller map 覆盖 live-across |
| 写屏障 helper | 不分配、不触发 GC；不需要额外 map（但仍按调用点处理） |
| poll | 当前帧 map 就是 poll 的 map |

### 10.7 Native 边界与异常

- AOT→C++ helper：C++ 帧不入 AOT 链；`MlThread::aot_top` 仍指向 AOT 调用者。
- C++→AOT 回调：trampoline 保存/设置 `MlThread*` 上下文和 `aot_top`；返回时恢复。
- C++ 帧中的 `ObjPtr` 局部变量/callee-saved 寄存器不是 GC 根。任何跨 AOT 调用的引用必须放进 `Handle`/`ScopedRoots`；否则 AOT 的 oop map 看不到它，搬动后会变成悬空指针。
- 异常展开：`.cfi` 允许 C++ 异常穿过 AOT 帧；AOT 帧没有 cleanup，不执行 `aot_top` 恢复。异常到达 task/main 顶层时，runtime 重置 `thread->aot_top = nullptr` 并重新同步 handle 链。
- 如果某个 C++ helper 捕获异常后继续执行，它必须在 catch 中恢复进入前的 `aot_top` 和相关状态；这是 helper 实现约束。
- 取消（`TaskCancelled`）与异常同路径；不能在展开过程中触发 GC。

### 10.8 验证与压力测试

- `--aot-debug` 在每个 safepoint 生成断言：所有 live `Ref` 都在 map 中；没有未映射的引用槽位。
- `MULANG_GC_STRESS=1`：每个可回收分配点触发 Minor；所有语言测试在 AOT 下重跑。
- `MULANG_GC_VERIFY_MAPS=1`：收集器在搬动前检查每个 map 槽位是否指向合法对象；搬动后检查没有未更新引用。
- 保守兜底：`--aot-conservative-roots` 在 bring-up 阶段扫描帧内的数据槽（跳过 slot 0..2 的 code desc/map id/prev fp 和返回地址），按指针对齐与堆地址范围过滤，用于区分“语义错误”与“map 漏项”；不进入发布路径，也不适用于未装箱标量。
- 每次 safepoint 强制搬迁的测试模式（`MULANG_GC_STRESS_RELOC=1`）用于读屏障/转发协议；默认模式不启用。

## 11 代码生成与链接

### 11.1 汇编与 CFI

- **AOT 编译器的最终产物只有 AArch64 GNU 汇编文本（`.s`）**。它不生成 `.o`，不写 ELF、重定位、节表，也不调用 `as`/`ld`。
- 汇编使用 GNU as 语法：`.text`/`.section`/`.rodata`、`.globl`、`.type`、`.size`、`.p2align`、`.cfi_*`、`.loc`（可选）。
- 每个函数：`.globl ml_code_<id>`、`.type ml_code_<id>, %function`、`.cfi_startproc`、prologue/epilogue、`.cfi_endproc`。
- `.cfi_def_cfa_offset`、`.cfi_offset x29/x30`（v1 AArch64）必须覆盖 prologue/epilogue 的每个阶段；这是异常穿过 AOT 帧的唯一依赖。
- 生成 `.rodata`/`.data.rel.ro`：字符串、常量池、`MlAotCode` 表、`MlOopMap`、`MlAotModule`、源文件/行号表（可选）；含函数指针/重定位的表放 `.data.rel.ro`。
- 位置无关/`-pie`/`-shared`/RPATH/CRT 由 GCC/G++ 驱动处理，编译器只保证汇编在 PIE 下可重定位（PC-relative、GOT/PLT 语法）。
- v1 以 ARMv8-A baseline 发射，不生成 SVE/SVE2/依赖 LSE 的专属指令；运行时库由同一工具链编译，避免指令集不一致。需要更高 baseline 时再扩展目标描述（v1 不提供该开关）。
- 不生成可写可执行段；AOT 不需要 JIT/W^X。

只到汇编是刻意的范围控制：ELF/重定位/CRT/动态库/RPATH 交给成熟工具链，AOT 团队把精力放在 HIR/LIR/宏/RA/GC/map；ARM 上 `gcc` 已可用，交叉也只需换 GCC 驱动。代价是用户需要 AArch64 GCC/G++ 工具链，且汇编语法/ABI 必须与目标工具链匹配。v1 不引入 LLVM/Clang 依赖，以 GNU as/GCC 语法和 binutils 行为为准。

### 11.2 启动与链接

- runtime 提供 `main`（`runtime/aot_main.cpp`），编译为静态启动库 `libmulang_aot_start.a`；AOT 模块提供 `ml_aot_module` 符号。
- `mlc --aot` 的默认流程：
  ```text
  1. AOT 编译器 -> out.s
  2. aarch64-linux-gnu-g++ out.s -o out \
       -L <install>/lib -lmulang_aot_start -lmulang_runtime -lmulang_gc -lmulang_tensor \
       -Wl,-rpath,'$ORIGIN/../lib'
  ```
  构建树中也可直接链接 `aot_main.o`，安装树用 `libmulang_aot_start.a`。
- `--aot=asm` 只执行第 1 步；`--aot=obj` 执行 `gcc -c out.s -o out.o`；`--aot=so` 执行 `g++ -shared ...`；`--aot=exe` 与默认相同。最小可用实现可先只交付 `--aot=asm`，其余模式只是同一份 `.s` 上的 GCC 包装。
- 安装树：`libmulang_gc.so`、`libmulang_runtime.so`、`libmulang_tensor.so` 位于 `lib/`，`libmulang_aot_start.a` 也位于 `lib/`；AOT 产物 RPATH `$ORIGIN/../lib`。
- `--cc` 指定汇编驱动，`--cxx` 指定链接驱动；默认优先 `aarch64-linux-gnu-gcc`/`g++`，否则宿主 `gcc`/`g++`。`mlc` 只做 `fork/exec` 和参数拼接，不解析 GCC 输出格式。v1 以原生 AArch64 工具链为主；交叉编译只需切换 `--cc`/`--cxx` 和对应 runtime 目标，作为 M7 验证项。
- `--aot=asm` 不探测任何驱动；`--aot=obj` 探测 `--cc`；exe/so 探测 `--cc` 与 `--cxx`。探测失败时明确提示“需要 AArch64 GCC/G++ 工具链”，而不是让汇编/链接错误难以定位。
- `--aot=so` 导出 `ml_aot_module` 和 `ml_aot_init`；宿主可加载并调用 `ml_aot_run`。
- `--aot=obj` 供外部构建系统链接；文档给出所需符号/库。

GCC/G++ 在流水线中承担：汇编器（`gcc -c`）、链接器驱动（`g++`/`g++ -shared`）、CRT 与 `libc`/`libstdc++`/`pthread`/`dl` 依赖、PIE/共享库/RPATH、可选 DWARF（汇编 `.loc` + `-g`）、交叉编译的 `--sysroot`/`-march`。AOT 编译器不把 Mulang 函数交给 GCC 优化；GCC 只消费已经生成的 AArch64 汇编。v1 以 Ubuntu 22.04 / GCC 11 / binutils 2.38 一类的 AArch64 工具链为基线，不承诺更老版本。

### 11.3 全局、常量、类型

- 全局槽位由 runtime 初始化；AOT `GlobalLoad` 可先走 `mlrt_global_get(index)`，优化后内联为 `[global_base + 8*index]`。
- `GlobalStore` 走 `mlrt_global_set(index, value)`；根槽位写，不标卡；CMS 依赖 remark。
- 常量：`LoadConst` 的 `const_refs` 在编译期解析为全局 const id；runtime 首次使用时物化并缓存；AOT 可内联为常量表加载。
- `LoadTypeId`、`MakeRecord`、`BindMethod` 走 runtime helper，保证类型/方法表语义与 VM 一致。
- 构造函数 singleton、零字段 record 复用，由 runtime 初始化；AOT 不复制该逻辑。

### 11.4 调用

v1 所有 MLBC `Call` → `mlrt_invoke`：

```c
MlValue mlrt_invoke(MlThread* t, MlValue callee, MlValue* args, uint32_t argc);
```

`mlrt_invoke`：

1. 复制 `callee`/`args` 到 rooted vector；
2. `FunctionObj`：查 code registry；有 AOT descriptor 则调用 `entry`，否则（混合模式）转解释器或报错；
3. `BuiltinFunction`：`enter_native`，调用 `native_fn`，root 返回值；
4. `ExternalFunction`：`enter_native`，外部模块调用；
5. 部分应用/方法绑定：按 VM 语义展开；
6. 返回前 `leave_native`/poll。

优化（M6）：

- HIR callee 传播恢复 `CallDirect`；
- 每个函数生成 typed entry + boxed adapter；
- 直接调用使用寄存器参数和未装箱返回值；
- 间接调用仍走 `mlrt_invoke`。

### 11.5 Task、Tensor、Autodiff

- Task：`Spawn` → `mlrt_task_spawn(code_id, initial, options)`；runtime 创建 `MlThread`，运行目标 code_id 的 native entry；join/cancel/channel 复用现有 Task/Channel 语义。v1 可先不支持 Task，M5 补齐。
- Tensor：`NewTensor` 及 `Tensor` 方法走 runtime helper / `mlrt_invoke`；`TensorObj` 的 clone/scan 由 layout 回调处理。
- Autodiff：`Autodiff` 模式 0 由 `mlrt_ad_record(callback)` 完成：创建 scope、`mlrt_invoke` 回调、`ad_finish`、包装 Recording；scope 用 handle 保护。模式 1 走 `mlrt_ad_dispatch`。
- Resource：`ResourceOwn/Share/Move/Get/Close` 走 runtime helper；保持现有 capability/所有权检查。

### 11.6 错误与退出

- helper 抛出的 `VmError` 与 VM 的 stderr 文本尽量一致；AOT 顶层捕获后输出 `mulang-vm error: ...` 或与 `mlc` 约定一致。
- 退出码：正常 0；异常 2（与 `mulang-vm` 一致）；任务失败按 TaskResult。
- `MULANG_VM_QUIET` 控制是否打印结果，保持脚本兼容。

### 11.7 调试

- `--aot-debug`：保留符号、HIR/RA/map dump、map 断言、未初始化栈填充（0xCD）。
- `--aot-keep-asm`：保留 `.s`，打印汇编器/链接器命令。
- `MULANG_AOT_LOG=1`：编译阶段耗时、函数数、map 数、溢出数。
- 崩溃诊断：注册 signal handler，打印 PC、最近的 code desc/map id、AOT 帧链；可选，不替代 core dump。
- 行号表：v1 可只保留 `code_id -> 源函数名`；DWARF 行号后置。

## 12 MLBC 公共类型契约与兼容

### 12.1 前端分析一次，生产者和消费者共用类型

2026-11-06 已确定采用公共类型契约，替代原“v1 不修改 MLBC、v2 才加可选 value map”的方案。类型系统的完整定义见 [公共类型与符号契约](type_system.md#字节码中的公共类型与符号契约)，本节规定 AOT 接口与迁移。首批公共表和标量 AOT 消费已实现；完整声明身份、成员/泛型和逐操作证据仍待补齐。

| 层 | 负责 | 不承担 |
| --- | --- | --- |
| 前端 checker | 类型推导、绑定/成员解析、约束检查、泛型替换、合法转换和分支共同类型 | 机器寄存器/栈帧布局 |
| 前端 codegen/装配器 | 复用检查结果，标注合成临时值、Cell、capture、适配器，绑定最终 pc/code/global 引用 | 另设一套源类型规则 |
| `mulang_bytecode` | 公共模型、版本化读写、引用及类型契约验证；供前端导入与 AOT 共用 | 反序列化 checker 私有状态后重检查源码 |
| AOT | typed HIR/SSA、表示选择、Box/Unbox、活跃性、逃逸分析、ABI/GC lowering | 沿调用链或 Cell 写入恢复参数/返回/成员类型，重新求解泛型 |

原 `propagate_call_kinds`、`finalize_kinds` 以及 HIR 构造中的 16 轮类型恢复已删除。把 16 轮扩大或改为不动点不能作为本设计完成条件。类型缺失、未求解或矛盾一律明确拒绝；已知类型尚未支持时给出子集限制诊断。

### 12.2 公共表及 HIR 消费

新增 `StaticTypeSection`、`SymbolSection`、`CodeTypeSection`（编号 11/12/13，首批 schema 1，当前编码见字节码规范第 4.9 节），分别保存语义类型图、声明到类型及运行实体的关联、代码的参数/返回/capture/逐定义/合并点类型和已解析操作。普通输出、预编译库、缓存都生成；不能只为导出的具名函数生成签名。

- `static_type_id`、进程内前端 `TypeId` 和运行时 `type_id` 分别管理并显式映射。导入别名不改变声明身份，多库合并须重映射所有关联，不能仅拼接整数 ID。
- 用 `(code_id, pc, dst_reg)` 指定定义的类型，用 `(block_pc, reg)` 指定合并点类型；不要求可变字节码寄存器具有单一类型。SSA 值继承前端类型，不通过 Phi 输入重新推导源语言共同类型。
- 使用 `(static_type_id, Value/Cell)` 表达降低结果：共享 `Cell<Bool>` 的指针是 GC 引用，加载出的 Bool 可以去箱化。调用结果取已记录的函数签名，成员访问取已实例化的类型。
- 闭包定义方保存有序捕获及实际入口签名。AOT 生成静态代码/捕获描述符；运行期创建环境实例，间接调用传入环境。import 方用公共函数类型检查调用，不需要知道具体闭包的捕获值或重新分析自由变量。
- 目标身份分析、直接调用和内联可以保留，但必须遵守前端签名、实际 ABI 和环境来源。源类型相同不代表函数目标或捕获布局相同。
- 公共元数据描述语义及 lowering 契约，机器 Ref/I64/FPR 等表示由后端选择。安全点栈槽、oop map 和帧布局仍由 AOT 的活跃性/RA/statepoint 生成，不把旧 ValueMap 草案中的机器栈图当成前端类型事实。

`CompilerSection` 继续承载泛型模板及私有恢复状态，公共表承载前端导入/AOT 共用的结论。过渡期旧 checkpoint 和公共表必须一致；标量/函数库的前端导入也可只用公共表，名义声明/模板仍需 checkpoint。AOT 不链接 checker，也不依赖私有 checkpoint。剥离 checkpoint 或调试局部名后，仍保留公共类型契约。

### 12.3 版本、旧镜像与切换条件

公共表已有 schema 1 和逐 code 的 `complete` 覆盖声明；文件版本已升级为 1.5，依赖缓存 key 升级为 `mulang-cpp-cache-v2-types`。未知或未完整覆盖的代码明确拒绝用于 AOT；旧 reader 是否忽略新 section 按其支持的文件版本决定，不能假定所有旧 reader 都兼容。现有 `CodeObjectHeader` 和运行时 `TypeSection` 优先保留布局，通过附加表关联；当前编号及字节编码见 [字节码规范第 4.9 节](../bytecode_spec.md#49-公共类型符号和代码类型表15schema-1)，后续扩展须版本化。

- 当前 VM 继续加载旧格式镜像；旧格式、缺少公共元数据的冻结自举产物不进入新的 AOT 路径，需新版前端重新生成。
- 不从不完整记录推测类型，也不自动降级为当前尚未实现的全装箱兼容后端。若未来提供兼容后端，应显式选择并独立验证。
- 迁移按公共读写/ID 映射 → 符号与签名 → 完整值/Cell/capture/合并点 → AOT 消费顺序进行；每阶段未覆盖的输入明确拒绝。C++ 是当前生产者，自举扩展记入迁移台账。
- 默认切换前必须删除 AOT 源类型恢复路径，并通过超过 16 层的 Bool/Unit 转发、递归/SCC、跨文件/预编译库、缓存、真实 phi 及畸形元数据测试。当前支持子集差分比较 stdout/stderr/退出码，导入普通函数不得依赖源码重检查；闭包不同环境/共享 Cell 等在 M3 验证元数据，在 M4/M5 接入对应语义后补执行差分。

## 13 测试策略

### 13.1 测试层次

| 层 | 内容 | 工具/命令 |
| --- | --- | --- |
| 单元 | MLBC 解码、HIR 构造/验证、LIR lowering、宏匹配、RA、map 编码、栈遍历 | `aot-unit-test` |
| 类型契约 | 公共表 round-trip/ID 映射/覆盖；深调用链、跨库签名、Cell/capture/phi；缺失或矛盾元数据拒绝 | 前端与 `mulang_bytecode`/AOT 定向测试（待新增） |
| 差分 | 同一程序 VM vs AOT 的 stdout/stderr/退出码 | `aot-diff` + `test/mulang/programs`、`examples` |
| GC | 小 Eden、stress、worker 1/2/4、CMS 开关、promotion age | `MULANG_GC_STRESS=1` 等 |
| Map | 强制搬迁、map 完整性、毒化栈槽、保守模式对照 | `MULANG_GC_VERIFY_MAPS=1` |
| RA | 大量活跃值、调用 clobber、FPR/GPR、溢出/重装、确定性 | `aot-ra-test`、`--aot-trace=ra` |
| 异常 | helper 抛异常穿过多层 AOT 帧；task 取消 | `aot-unwind-test` |
| 模糊 | 随机/变异 MLBC；AOT 必须拒绝或安全编译 | `aot-fuzz`（libFuzzer 可选） |
| 性能 | fact/fib、循环、record/array、分配密集、Tensor | `aot-bench` |
| 安装 | 安装树 RPATH、`mlc --aot` 在仓库外运行 | `bootstrap/install.sh` + smoke |

### 13.2 差分测试

`aot-diff` 对每个程序：

1. 用 `bin/mlc --write-bytecode` 生成 MLBC；
2. 用 `mulang-vm` 运行，记录 stdout/stderr/exit；
3. 用 `mlc --aot` 生成可执行文件并运行，记录相同三项；
4. 归一化地址、时间、临时路径后比较；
5. 对交互/图形程序设置 `*_FRAMES`/无头模式，比较退出码和关键输出。

首批覆盖：`examples/fact.ms`、闭包/递归、record/variant/模式、数组/tuple、字符串/格式化、trait/泛型、Tensor、Autodiff、Task、错误路径。

### 13.3 GC 压力矩阵

```text
eden: 64 KiB / 1 MiB / 4 MiB
survivor: 32 KiB / 512 KiB / 2 MiB
workers: 1 / 2 / 4
promotion_age: 1 / 2
CMS: on / off
stress: off / every allocation
reloc stress: off / every safepoint（仅并发模式）
```

每个组合至少跑 closure、array、record、string、tensor、task 六类程序；失败必须能区分“语义错误”“map 漏项”“屏障漏项”。

### 13.4 验收命令

```sh
cmake -S vm -B build/vm -DMULANG_VM_ENABLE_SDL=OFF -DMULANG_AOT=ON
cmake --build build/vm -j 4

ctest --test-dir build/vm --output-on-failure
ctest --test-dir build/vm -R '^aot-' --output-on-failure
ctest --test-dir build/vm -R '^gc|^heap|^vm-gc' --output-on-failure

bin/mlc --aot=asm examples/fact.ms -o /tmp/fact.s
cc -c /tmp/fact.s -o /tmp/fact.o   # 只验证汇编可被 GNU as 接受（ARM 主机）

bin/mlc --aot examples/fact.ms -o /tmp/fact
/tmp/fact
MULANG_GC_STRESS=1 MULANG_GC_EDEN_BYTES=65536 /tmp/fact

bin/mlc --aot --aot-debug --aot-keep-asm examples/tensor.ms -o /tmp/tensor_aot
MULANG_GC_STRESS=1 /tmp/tensor_aot
```

## 14 性能目标与度量

目标不是“首版一定更快”，而是给出可验证的方向：

| 指标 | 目标（相对 VM） | 度量 |
| --- | --- | --- |
| 整数/控制流密集（fib、循环、分支） | 1.5–3× | `aot-bench`，release，重复取样 |
| 分配/闭包密集 | 1.1–2× | 同上；stress 关闭，GC 参数固定 |
| Tensor/Autodiff | 不劣化，理想 1.2–2× | 现有 tensor/autodiff 测试的墙钟 |
| 启动时间 | 不显著劣化 | 冷启动到 entry 返回 |
| 代码大小 | 可接受（记录基线） | `size`/section 统计 |
| 编译时间 | 记录基线；后续优化 | `MULANG_AOT_LOG=1` 分阶段耗时 |
| GC 暂停 | 不回归 | `gc-bench` 分位数 |
| safepoint 开销 | 热循环 < 5%（目标） | 对照 `--aot-no-poll`（仅基准） |

所有数字必须在同一机器、同一 GC 参数、release 构建下记录；不预设多 worker 收益。首版基线（全 helper）可能只比解释器快 1.2–2×，真正的提升来自 M6 的去箱化/内联。

## 15 风险与缓解

| 风险 | 影响 | 缓解 |
| --- | --- | --- |
| GC 抽取破坏现有并发语义 | 高 | 先做 C++ 门面适配，不改算法；全量 GC 测试 + ASAN/TSAN + 压力矩阵 |
| oop map 漏项 | 高 | statepoint 不变量、map verifier、每次分配强制 GC、毒化栈槽、保守兜底对照 |
| 写屏障漏项 | 高 | 所有写入集中到 `Heap::store`/publish；AOT 不暴露裸 store；审计表（5.4） |
| 读屏障模式与 CMS 语义冲突 | 中高 | 默认不启用；并发搬迁作为独立实验模式；转发协议和 SATB/插入屏障分别验证 |
| AOT 语义与解释器分叉 | 高 | v1 全部走 runtime helper；差分测试覆盖全部语言案例 |
| runtime 拆分与 VM/Task 耦合 | 中高 | 先抽 ProgramRuntime/全局初始化/对象模型；Task 保留在 VM 直到 M5；AOT v1 主任务优先 |
| 前端类型信息在 MLBC 中丢失或跨库映射错误 | 高 | 公共类型/符号/代码映射作为 AOT 输入契约；覆盖验证、跨库/缓存/深调用链回归，缺失时拒绝；禁止默认 Int |
| 异常展开穿过汇编帧 | 中 | 严格 `.cfi`；AOT 不 catch；顶层边界恢复 `aot_top`；专门 unwind 测试 |
| 对象布局/offset 漂移 | 中 | layout ABI 版本、启动断言、v1 不内联布局 |
| 长循环没有 poll | 高 | HIR verifier 检查回边；生成时强制插入；运行时长循环测试 |
| 混合 AOT/解释器栈 | 中 | v1 整程序 AOT；混合模式单独立项，不混入首版 |
| Task/多 mutator 根 | 中高 | 每个 native task 独立 `MlThread`；根提供者枚举所有线程；压力测试 |
| 静态链接依赖复杂 | 中 | 默认动态 runtime；`--aot-static` 只保证 runtime 归档，不承诺全静态 glibc |
| 编译时间/内存 | 中 | 分阶段统计；AOT cache 后置；大程序先只做单模块 |
| 目标代码 bug | 高 | 小步目标子集、差分、fuzz；AArch64 先稳定，x86-64 后续再用第二目标互证 |

## 16 开发计划

### 16.1 原则

- 先正确后性能：v1 允许所有语义走 helper，先把 HIR/RA/帧/map/GC 打通。
- 类型结论复用前端：公共 MLBC 类型与符号契约先于扩展 AOT 语言面；后端表示优化不承担源语言类型恢复。
- 先共享后分裂：GC 先抽成库并被 VM 使用，再让 AOT 链接；避免两套实现。
- 先单线程后 Task：主 mutator + 单线程程序先通过，再扩多 mutator。
- 每个阶段都有可执行的验收命令，不以“代码写完”作为完成。
- 性能优化必须由测量驱动；不在 map/屏障未验证时做内联。

### 16.2 里程碑

| 阶段 | 工作 | 交付/验收 | 估算（人周） | 依赖 | 状态 |
| --- | --- | --- | --- | --- | --- |
| M0 基线 | 记录 MLBC 解码/指令尺寸；对象 offset/layout 表；AOT 测试骨架；CI 开关 | `aot-unit-test` 可跑；offset 断言；文档评审通过 | 1 | — | 部分：解码/测试/CMake 已有；offset 表/CI 未 |
| M1 GC 抽取 | `libmulang_gc`：GcCore、C ABI、layout 回调、根槽位、暂停协议；`Heap` 门面适配 | VM 链接 `.so`；`gc/heap/vm-gc` 全绿；ASAN/TSAN；`gc-bench` 基线 | 5–6 | M0 | 部分：spaces/workers/runtime/roots/GcCore/collector/C ABI 已完成；AOT runtime helper 未 |
| M2 运行时拆分与 AOT 骨架 | `libmulang_runtime`：对象模型、MetadataSpace、全局初始化、常量缓存、extern、代码注册；AOT driver、GCC/G++ 驱动、模块描述符、`main`、嵌入 MLBC | `--aot=asm` 生成可汇编的空/常量/返回程序；启动/退出/参数一致 | 3–4 | M0/M1 | 部分：AOT 驱动/最小启动/汇编已通；`libmulang_runtime` 已提供 Int/String/root/GC helper 并通过 runtime-test；AOT codegen/嵌入 MLBC 未 |
| M3 HIR/LIR/宏/RA 基线 | 公共类型/符号/代码映射生产与消费、MLBC 验证、typed SSA HIR、LIR、宏表、RA、帧、汇编、链接 | 前端导入/AOT 共用类型；删除 kind 恢复；跨库/深调用链/phi 与原标量回归通过 | 4–5（原估算，未计新增类型契约迁移） | M2 | 部分：标量 HIR/LIR/RA/汇编/SSA 与公共类型契约首批已通；全语言类型覆盖、宏表/FPR 未 |
| M4 GC 集成 | statepoint lowering、oop map、栈遍历、写屏障、分配 helper、safe point poll；record/array/cell/closure | `MULANG_GC_STRESS=1` 下 closure/array/record 通过；map verifier 无漏项 | 4–5 | M1/M3 | 未开始 |
| M5 全语言面 | 模式/trait/泛型、字符串/格式化、Tensor、Autodiff、Task、Resource、extern；错误路径 | 全量差分通过；Task/Tensor 压力；异常展开 | 5–6 | M4 | 未开始 |
| M6 优化 | 表示选择/去箱化、Cell 标量替换、直接调用/typed ABI、字段/数组/cell 内联、分配/屏障快路径、窥孔 | 性能目标记录；map 覆盖不回归；基准对比 | 4–5 | M5 | 未开始 |
| M7 工具链与交付 | AOT cache；RA trace、map dump、行号/符号；安装/RPATH；`--aot=asm/obj/exe/so`；GCC/G++ 驱动/交叉工具链兼容性 | AArch64 安装树 smoke；工具文档；x86-64 不在此阶段 | 3 | M6 | 未开始 |
| M8 加固与发布 | fuzz、sanitizer、压力矩阵、性能报告、文档、打包 | 发布检查单；全部验收命令绿；已知限制清单 | 2–3 | M7 | 未开始 |

原计划估算：单人约 31–38 人周；两人并行（GC/运行时 与 HIR/后端 分线）约 18–23 周。该估算未计 2026-11-06 新增的公共类型契约迁移，需在拆分实现任务后重估。估算只覆盖 AArch64 Linux；不含 x86-64 等后续目标、语言新特性、GPU 后端和 Windows/macOS。

### 16.3 依赖与并行

```text
M0 ──> M1 ──> M2 ──> M3 ──> M4 ──> M5 ──> M6 ──> M7 ──> M8
        └──────────────┘
```

- M1（GC）与 M2（runtime/AOT 骨架）可以在 M0 后并行；M2 只依赖 M1 的 C ABI 头，不依赖实现完成。
- 若 runtime 与 VM/Task 的耦合超出预期，M2 可先只抽 ProgramRuntime、全局初始化和对象模型，Task 留到 M5；AOT v1 只要求主任务。
- M3 的 HIR 部分可以先于 M2 完成（用离线 MLBC dump 测试）；汇编/链接依赖 M2。
- M4 的 map/栈遍历依赖 M3 的帧布局；GC 屏障部分可以先用单线程测试。
- M6 的性能工作必须等 M4/M5 的 map/屏障稳定；否则会把正确性 bug 误判为性能问题。

x86-64 等后续目标不纳入本计划。它们复用 HIR/LIR/宏/RA/帧/map/GC/runtime，只新增 Target 描述：寄存器集合、调用 ABI、宏模板、GNU as 语法和 CFI；预计是独立的后端适配阶段，而不是重做 AOT 流水线。

### 16.4 任务清单（按阶段）

**M0**

- [ ] 为每个 `ObjectKind` 记录 `offsetof`/大小，写入 `runtime/layout.cpp`。
- [ ] 抽出 MLBC 指令解码器（可复用 `bcdump` 逻辑），加边界检查。
- [ ] 建立 `aot/tests`、CMake 开关 `MULANG_AOT`、CI job；确认 CI/开发机有 AArch64 GCC（原生或交叉）与 binutils，并记录版本。
- [ ] 评审并冻结本文的 ABI/帧/map 决策。

**M1**

- [ ] 新建 `gc/`，移动 `gc_space/gc_workers/gc_runtime`。
- [ ] `GcCore` 使用 `MlGcLayout` 扫描/复制；去掉对 `Obj` 的直接依赖。
- [ ] C ABI + 版本检查；`Heap` 门面转发。
- [ ] 根槽位/handle API；native 状态。
- [ ] VM 全量 GC 测试、ASAN/TSAN、benchmark。

**M2**

- [ ] 拆出 `runtime/`：对象模型、MetadataSpace、heap 门面、resource、tensor、autodiff、external。
- [ ] `MlRuntime`：image/globals/const/type/code registry/启动/关闭。
- [ ] AOT driver：CLI、MLBC 读取、模块描述符、`gcc`/`g++` 调用、RPATH。
- [ ] 最小 entry：常量 + 返回 + 打印；与 VM 对比。

**M3**

- [ ] 公共静态类型/符号/代码类型表的版本化模型、读写、验证；复用前端 arena/绑定/实例化，覆盖普通输出/预编译库/缓存。
- [ ] 前端导入读取公共契约；AOT 按每个参数/返回/capture/定义/合并点的类型构建 HIR，删除 `propagate_call_kinds` 和默认 Int。
- [ ] 深 Bool/Unit 调用链、递归/SCC、跨库、真实 phi 执行回归；闭包/capture/共享 Cell 的元数据与验证器测试；畸形或未覆盖类型明确拒绝。
- [ ] HIR 数据结构、CFG、SSA、verifier、dump。
- [ ] LIR、Phi 消除、调用 lowering。
- [ ] AArch64 宏表：常量/移动/加减/比较/分支/调用/返回。
- [ ] 线性扫描 RA：GPR、溢出、调用 clobber、固定寄存器。
- [ ] 帧布局、AArch64 汇编发射、`.cfi`、GCC 汇编/G++ 链接。
- [ ] fact/fib/循环/分支/调用 smoke（保守根 bring-up）+ RA 单测。

**M4**

- [ ] Statepoint lowering、map 编码/去重、`MlAotCode`。
- [ ] AOT 帧链、`MlThread`、根提供者、栈遍历。
- [ ] 写屏障 helper（field/array/cell/global）、分配 helper、`mlrt_invoke`。
- [ ] poll 插入/回边校验、GC stress、map verifier。
- [ ] 异常展开测试。

**M5**

- [ ] 模式/构造器/方法绑定/trait/泛型实例。
- [ ] 字符串/格式化/动态算术/转换。
- [ ] Tensor/Autodiff helper。
- [ ] Task/Channel/Resource；多 mutator 根。
- [ ] `std.test` 子进程自调用/`process.bytecode()` 兼容。
- [ ] 全量差分、错误路径、无头图形/Tensor 测试。

**M6**

- [ ] 表示选择/Box/Unbox；FPR 类。
- [ ] Cell 标量替换/逃逸分析。
- [ ] `CallDirect`/typed entry/boxed adapter。
- [ ] 字段/数组/cell 内联；分配/屏障快路径；窥孔。
- [ ] 性能基准与回归门槛。

**M7**

- [ ] AOT cache（key：MLBC hash + 编译器指纹 + target + flags）。
- [ ] GCC/G++ 驱动：宿主与交叉两条路径、`-c`/`-shared`/PIE/RPATH、`libstdc++` 链接。
- [ ] RA trace/map dump/符号/行号；`--aot=asm/obj/so`。
- [ ] 安装树 RPATH、smoke、文档。

**M8**

- [ ] MLBC fuzz/负例；AOT 拒绝路径。
- [ ] 压力矩阵、sanitizer、长循环/大帧/多 mutator。
- [ ] 性能报告、已知限制、发布说明。

### 16.5 完成定义（v1）

- AArch64 Linux 干净构建后 `bin/mlc --aot examples/fact.ms -o /tmp/fact && /tmp/fact` 成功；`--aot=asm` 只产出可被 GNU as 接受的 `.s`。
- 现有语言测试在 AOT 下差分通过；`MULANG_GC_STRESS=1` 下通过。
- 前端导入与 AOT 消费同一公共类型契约；不重检查普通依赖函数、不通过 AOT kind 传播恢复源类型，缺失/矛盾元数据明确拒绝。
- GC 测试与 VM 测试不回归；`libmulang_gc.so` 被 VM/AOT 共用。
- map verifier 在全部 AOT 测试中无漏项；读屏障模式有独立压力测试（若启用）。
- 安装树可运行 AOT 产物；文档、CLI、错误信息完整。
- 性能报告记录基线，不以未测量数字作为承诺。

### 16.6 后续目标（不计入本计划）

- x86-64 Linux 及其他架构后续补；复用 HIR/LIR/宏/RA/帧/map/GC/runtime，只新增 Target 描述。
- 每个新 Target 至少包含：寄存器类/保留寄存器、调用 ABI、宏模板、GNU as 语法、CFI、栈对齐、PIE/共享库重定位验证。
- 工具链可继续用 GCC/G++（或目标交叉工具链）；`--aot=asm` 仍是最小验收产物。
- 验收：VM 差分、GC stress、map verifier、ABI/回调、性能基准；不要求与 AArch64 逐字节相同。

## 17 开放问题与决策记录

| 编号 | 问题 | 建议 | 状态 |
| --- | --- | --- | --- |
| D1 | AOT 输入用 AST 还是 MLBC？ | MLBC；复用 golden 语义和缓存，避免第二套 lowering | 建议采纳 |
| D2 | v1 是否支持 AOT/解释器混合调用？ | 否，整程序 AOT；混合模式单独立项 | 建议采纳 |
| D3 | 运行时库动态还是静态？ | 默认动态 `libmulang_gc`/`libmulang_runtime`；`--aot-static` 只静态链接 runtime 归档 | 建议采纳 |
| D4 | v1 值表示？ | 全 `Ref` 基线；M6 再做去箱化/typed ABI | 建议采纳 |
| D5 | 读屏障是否默认开启？ | 默认关闭；`--gc-concurrent-reloc` 需 always-spilled/间接层，v1 只保留接口 | 建议采纳 |
| D6 | 首个目标架构？ | AArch64 Linux（ARM64）为 v1 唯一目标；x86-64 后续独立阶段 | 建议采纳 |
| D7 | 对象布局是否冻结？ | v1 helper 调用；v2 发布版本化 offset 并断言 | 建议采纳 |
| D8 | Task 是否进 v1？ | M5；先单线程主 mutator | 建议采纳 |
| D9 | 是否做 AOT cache？ | M7；先保证正确性和可调试性 | 建议采纳 |
| D10 | 自举编译器是否同步写公共类型表？ | 否；C++ 前端优先，冻结产物继续用于 VM；AOT 需新版前端生成完整契约 | 方向已定，待实现 |
| D11 | 直接调用如何恢复？ | M6：HIR callee 传播或新增 `CALL_KNOWN`；不要依赖 MLBC 现有 `CALL` | 待评审 |
| D12 | map 压缩格式？ | v1 完整位图 + 去重；大帧再考虑 base/span | 待评审 |
| D13 | 静态链接 glibc/外部模块的边界？ | 文档声明 best-effort；默认动态 | 待评审 |
| D14 | 调试信息格式？ | v1 符号 + 行号表；DWARF 后置 | 待评审 |
| D15 | AOT 后端是否自己生成 object/ELF？ | 否；只到 AArch64 汇编，GCC/G++ 负责汇编/链接/so/exe；x86 等后续 | 建议采纳 |
| D16 | 谁确定跨文件签名、值类型与捕获信息？ | 前端分析并写公共类型/符号/代码映射；前端导入/AOT 共用，后端只校验与选择表示 | 2026-11-06 用户确定，待实现 |

## 18 实现记录：第一个可运行切片

### 18.1 已落地内容

首个切片已落地在 `aot/`，目标平台为 AArch64 Linux，使用宿主 GCC/G++；使用说明见 [aot/README.md](../../aot/README.md)：

| 文件 | 作用 |
| --- | --- |
| `aot/include/mulang_aot/aot.hpp` | 编译器公开选项/结果 |
| `aot/src/aot.cpp` | MLBC 解码、受限 HIR、LIR、线性扫描、AArch64 汇编发射、GCC/G++ 驱动 |
| `aot/runtime/aot_main.cpp` | 最小启动 `main`、标量 `print`、除零诊断 |
| `aot/tests/run_aot_tests.sh` | VM/AOT 差分与汇编可接受性测试 |
| `aot/tests/programs/*.ms` | fib/循环/布尔/算术/控制流/溢出/for/包装/8 参数/Unit/除零等案例 |
| `frontend/tools/main.cpp` | `--aot[=asm|obj|exe]`、`-o`、GCC/G++ 驱动调用 |
| `vm/CMakeLists.txt`、`frontend/CMakeLists.txt` | `mulang_aot`、`mulang_aot_start` 与 CTest 接线 |

支持范围：

- 标量 `Int`、`Bool`、`Unit`；
- `AddI/SubI/MulI/DivI/ModI`、`Cmp`、`Mov`；
- `Jmp/JmpIfFalse`、`if`、`while`、`for`；
- `AllocCell/LoadCell/StoreCell` 映射为栈槽；
- 最多 8 个参数、静态已知 code-object 的直接调用；
- `LoadConst` 的 Int/Bool/Unit、`LoadGlobal` 的 CodeObject；
- `Print` 的 Int/Bool/Unit；
- 除零输出 `mulang-vm error: Division by zero` 并退出 2；
- `--aot=asm` 只写 `.s`；`--aot=obj` 调 `gcc -c`；`--aot`/`--aot=exe` 调 `g++` 链接 `libmulang_aot_start.a`。

### 18.2 当前明确限制

- 无 GC、对象模型、字符串、record/array/tuple、闭包、Task、Tensor、Resource；遇到这些 opcode 或常量会报“unsupported”，不会静默生成错误代码。
- 编译当前会遍历所有 code object；如果未使用的导入函数包含不支持 opcode，也会失败。下一阶段加可达性裁剪。
- HIR 在字节码翻译时先用 mutable register scaffold，随后 `ssa_convert` 进行严格 SSA：支配边界插入 phi、支配树重命名、每个使用值恰好一个定义；HIR verifier 校验 block/terminator、phi 位置/输入、参数绑定、cell/scalar 约束、跳转目标和 return kind。
- LIR 保持 non-SSA；`lower_hir` 把每个 phi 消除为前驱边上的并行拷贝：先写临时 vreg，再写 phi 目的，每个 phi 前驱边生成独立 edge block，从而同时处理 critical edge 和 fallthrough。
- code object 已按 entry 的 Call/FuncConst 可达性裁剪；block 级不可达路径在 HIR 构造时已删除。
- 指令选择目前由发射器直接完成；宏表、FPR、浮点/字符串/对象 helper 尚未落地。
- 线性扫描只覆盖 GPR 和溢出（`MULANG_AOT_MAX_REGS` 可强制触发）；无 FPR、无区间切分、无 coalescing。
- 公共类型/符号/代码映射首批已实现。AOT 从前端记录读取签名、Cell 内容及逐定义/合并类型，删除 `propagate_call_kinds`、`finalize_kinds` 和构造期的 16 轮传播。缺少公共表或 code 标为不完整时明确拒绝；泛型/合成操作的完整覆盖、声明身份和运行时成员关联仍需补齐。
- 还没有 statepoint、oop map、写/读屏障、GC 共享库抽取；这些是 M1/M4 的工作。
- `--aot=so` 尚未实现。

### 18.3 复现命令

```sh
cmake -S vm -B build/vm -DMULANG_VM_ENABLE_SDL=OFF
cmake --build build/vm --target mulang-frontend mulang-vm -j 4

# 只看汇编；不调用 GCC
bin/mlc --aot=asm examples/fact.ms -o build/aot-test/fact.s
cc -c build/aot-test/fact.s -o build/aot-test/fact.o

# 默认 exe：编译器生成 .s，g++ 负责汇编/链接
bin/mlc --aot examples/fact.ms -o build/aot-test/fact
build/aot-test/fact

# 差分测试
ctest --test-dir build/vm -R '^aot-scalar$' --output-on-failure
```

### 18.4 下一步

1. **M3 类型契约补齐**：公共表/前端导入/标量 AOT 已贯通；继续完善声明身份、成员/泛型及合成操作的类型覆盖与第 12 节验收，再推进宏表、FPR/浮点和可重复汇编 diff。
2. **M1 收尾**：`GcCore`/layout 回调/稳定 C ABI；spaces、workers、runtime、Mutator、ScopedRoots 已抽到 `libmulang_gc`。
3. **M4 GC 集成**：statepoint lowering、oop map、栈遍历、写屏障、分配 helper、GC stress。
4. 达到标量子集稳定后，再进入 M5 的对象/闭包/字符串/Task/Tensor 语义 helper 与 runtime 拆分。

## 附录 A：AOT helper ABI 草案

```c
/* runtime/include/mulang_aot/rt.h */
typedef uintptr_t MlValue;

MlValue mlrt_const(MlThread*, uint32_t const_id);
MlValue mlrt_global_get(MlThread*, uint32_t index);
void    mlrt_global_set(MlThread*, uint32_t index, MlValue value);

MlValue mlrt_new_record(MlThread*, uint32_t type_id, MlValue* fields, uint32_t n);
MlValue mlrt_new_array(MlThread*, uint32_t default_kind, int64_t size);
MlValue mlrt_new_tuple(MlThread*, MlValue* items, uint32_t n);
MlValue mlrt_new_closure(MlThread*, uint32_t code_id, MlValue* captures, uint32_t n);
MlValue mlrt_new_cell(MlThread*, MlValue value);

MlValue mlrt_get_field(MlThread*, MlValue obj, uint32_t index);
void    mlrt_set_field(MlThread*, MlValue obj, uint32_t index, MlValue value);
MlValue mlrt_array_get(MlThread*, MlValue array, MlValue index);
void    mlrt_array_set(MlThread*, MlValue array, MlValue index, MlValue value);
MlValue mlrt_cell_get(MlThread*, MlValue cell);
void    mlrt_cell_set(MlThread*, MlValue cell, MlValue value);

MlValue mlrt_add_int(MlThread*, MlValue a, MlValue b);
MlValue mlrt_sub_int(MlThread*, MlValue a, MlValue b);
MlValue mlrt_mul_int(MlThread*, MlValue a, MlValue b);
MlValue mlrt_div_int(MlThread*, MlValue a, MlValue b);
MlValue mlrt_cmp(MlThread*, uint32_t kind, MlValue a, MlValue b);
MlValue mlrt_truthy(MlThread*, MlValue value);

MlValue mlrt_invoke(MlThread*, MlValue callee, MlValue* args, uint32_t argc);
MlValue mlrt_bind_method(MlThread*, MlValue receiver, uint32_t name_sid, uint32_t overload_key);
MlValue mlrt_print(MlThread*, MlValue value);

MlValue mlrt_type_id(MlThread*, MlValue value);
MlValue mlrt_format_string(MlThread*, MlValue format, MlValue args);

/* 复杂/内建操作按同一模式扩展：tensor_*、ad_*、task_*、resource_*。 */
```

约定：

- 所有 `MlValue` 参数在 helper 入口处仍是堆引用；helper 若可能 GC，必须在第一个 GC 点前把引用复制到 `ScopedRoots`/`Handle`。
- 返回 `MlValue` 由 helper 负责保活到返回；调用者在拿到值后若要跨下一个 safepoint，必须写入 statepoint 槽位或 helper handle。
- helper 可以抛异常；AOT 不捕获。
- helper 不得假设调用者的 map 覆盖了传入参数寄存器。

## 附录 B：Map/帧示例

```text
frame_size = 96, slot_count = 12
slot index i -> address fp - 8*(i+1)

[fp-8]   slot 0   code descriptor (never ref)
[fp-16]  slot 1   map id (never ref)
[fp-24]  slot 2   prev aot fp (never ref)
[fp-32]  slot 3   callee-saved x19 (Ref)
[fp-40]  slot 4   statepoint Ref
[fp-48]  slot 5   spill (I64)
[fp-56]  slot 6   outgoing arg (Ref)
...
[fp-96]  slot 11  padding

map 7 bits = {3, 4}
```

```c
static const uint64_t map7_bits[1] = { (1ull<<3) | (1ull<<4) };
static const MlOopMap map7 = { 12, map7_bits };
```

栈遍历：`desc = *(MlAotCode**)(frame - 8)`，`map_id = *(uint32_t*)(frame - 16)`；对每个置位 i 访问 `frame - 8*(i+1)`，交给 root visitor。

## 附录 C：一次调用点的完整序列（AArch64 示意）

```asm
; ml_code_42: 调用 mlrt_new_record，v3 (x19) 是活引用
    stp x29, x30, [sp, #-16]!
    mov x29, sp
    sub sp, sp, #96
    str xDesc, [x29, #-8]       ; code descriptor
    mov w9, #0
    str w9, [x29, #-16]         ; map 0
    ldr x9, [x28, #THREAD_AOT_TOP]
    str x9, [x29, #-24]         ; prev aot fp
    str x29, [x28, #THREAD_AOT_TOP]

    ; ... v3 = something ...

    str x19, [x29, #-32]        ; statepoint spill (slot 3)
    mov w9, #7
    str w9, [x29, #-16]         ; map 7
    mov x0, x28                 ; MlThread*
    mov x1, xTypeId
    add x2, x29, #-64           ; fields
    mov x3, #2
    bl  mlrt_new_record         ; may GC
    ldr x19, [x29, #-32]        ; reload updated ref

    ; epilogue
    ldr x9, [x29, #-24]
    str x9, [x28, #THREAD_AOT_TOP]
    mov sp, x29
    ldp x29, x30, [sp], #16
    ret
```

注意：示例省略了 callee-saved 保存、参数搬移和异常 `.cfi`；实际发射由宏和帧布局统一生成，不能手写。

## 附录 D：与现有文档的关系

- 字节码格式/指令：[bytecode_spec.md](../bytecode_spec.md)、[bytecode_reg.md](../bytecode_reg.md)。
- GC 算法与实现：[gc_parallel_copy_cms.md](../vm/gc_parallel_copy_cms.md)、[gc_development_plan.md](../vm/gc_development_plan.md)。
- 前端/代码生成：[frontend/README.md](../../frontend/README.md)。
- 任务/资源边界：[task_api.md](task_api.md)、[off_heap_memory.md](off_heap_memory.md)、[concurrency.md](concurrency.md)。

本文不改变上述文档已确定的语义；AOT 只增加一条新的执行后端。
