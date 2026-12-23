# Mulang C++ 前端

`frontend/` 是 Mulang 的 C++17 编译器：字节级 lexer、递归下降 parser、AST arena、模块链接器、类型检查器、typed Core IR 和 VM 字节码生成器。构建和编译不依赖 Mulang 自举产物，用 CMake/CTest 构建和验证。编码器使用 VM 格式头文件和独立的 `mulang_bytecode` 解码库，不链接 VM 执行器；运行生成的字节码需要 C++ VM。

当前 `bin/mlc` 默认使用这条 C++ 编译路径，**C++ 前端是唯一活跃的 golden 实现**。新类型规则、语法、负例和诊断先在这里落地；`new_parser/` 和 `new_compiler/` 保留用于后续自举工作，自举前端临时冻结，等语言 spec 完全成熟后再迁移。

- 完整复现当前 Mulang 前端的固定行为，用仓库中的 frozen frames 做逐字节/逐类型对拍。
- 在同一套 AST/类型模型上落地规范中已经确定、但 Mulang 前端尚未实现的语法。
- 直接生成 MLBC 字节码并交给 VM 执行，暂不调用 Mulang 自举编译器。

## 当前状态

| 能力 | 状态 |
| --- | --- |
| 词法 / parser / AST | 已实现当前已定语法；126 个 frozen case 中 125 个保持原结果，1 个历史 Tuple 拒绝改为精确新 AST 断言；另覆盖仓库源码和边界回归 |
| 模块搜索、导入导出、名称改写 | 99/99 module bundle 通过；原始数据保留，已审查的语言/stdlib 变更由测试侧明确适配 |
| 类型检查（core、函数、record、data/enum、trait、泛型、常量参数、模式） | 2001/2001 checker case 通过；当前安全规则有显式期望修订及独立 `frontend-types-test` 正反例 |
| 零参函数类型与 lambda | 已实现：`() -> T`、`$() => expr` |
| tuple val 解构 | 已实现：`val (a, b) = e;`、`_` 忽略项 |
| 完整模式 | 已实现：通配、Int/String/Bool/Unit 字面量、嵌套构造器、tuple |
| Tuple 类型参数 | 支持普通类型名、泛型类型参数、限定名和嵌套类型；如 `Tuple[T, Point]` 无需额外括号 |
| match 表达式 | 已实现：`match e { case p => expr; ... }` |
| apply 协议 | 已实现：`f.apply(args)` 与带 `apply` 成员对象的 `obj(args)` 类型检查 |
| match 语句扩展 | 已实现：字面量/通配/递归/tuple 模式，递归字段组合覆盖与不可达检查；分支局部绑定与后继初始化合并 |
| Tensor 类型、内建方法与算子签名 | 已实现：dtype/静态/动态维度、`get/set/shape/transpose/clone`、数值算子、广播加法 |
| Tensor 模板专用化 | 已实现：`defer_generic`/`defer_matmul`、按实参复制并检查函数体、生成 `@tensor:` 实例 |
| 增量检查 | 已实现 `CheckerBase`/`check_with_base`；基础声明、函数、record/variant/trait、泛型与 Tensor 模板可延续到下一次检查 |
| MLLIB 编解码 | 已实现 `MLLIB` v1 的 types/symbols/descriptors 读写、校验和 descriptor → `CheckerBase` 元数据构造 |
| MLMI 模块接口缓存 | 已实现 `MLMI` v1 读写；linker 可只用接口链接、不再加载依赖源码 |
| 类型关系与安全检查 | 已实现：equal/assignable 分离、组合类型不变性、名义应用校验、重复声明、内部推导变量、泛型正文、字段级覆盖、BindingId、图内 BinderId/参数序号与 typed artifact；源码不开放 `_` 类型占位符，省略注解即可推导；`frontend-types-test` |
| 类型测试 / 分支收窄 | 规范拼写未定，AST 未开放 |
| 类型错误位置 | 已实现：parser 节点带 byte/line/column span，lexer 记录 token 在源码中的实际结束位置，覆盖转义字符串、跨行 raw string 和规范化数字；checker 错误输出 `line`/`column` |
| VM codegen | 已实现：函数/闭包/部分应用、控制流、record/variant/trait、数组/tuple、模式、原生 extern、Tensor、Task 和自动微分；以固定语言与模块案例验证 |
| Core IR | checker → Core lowering/验证 → Core→MLBC；普通/泛型函数、方法、闭包及初始化使用独立 Core 操作；详见 [Core 设计](../doc/design/core_ir.md) |
| Visitor | checker 使用 AST Visitor；host codegen 使用独立 Core Visitor，节点种类分别由 `ast_nodes.def` / `core_ops.def` 声明 |
| 编译缓存 / 预编译库 | 已实现：自动缓存导入依赖闭包；`.mlgb` 同时保存字节码、类型 ID、接口和泛型模板，命中时直接恢复并复用已有函数代码 |

`checker-*.frames` 的对拍比较接受/拒绝、全局绑定数量、名称、类型 JSON、可变性和初始化状态，与 `test/mulang/programs/frontend_driver.ms` 的 checker 协议一致。

历史 frames 保留原始自举行为。Unknown 通配、模式变量泄漏、无约束泛型算术等与当前规则不一致的期望，由 C++ 测试侧逐例断言新的错误或精确全局状态；源码输入不跳过，数据不从实现重新生成。迁移规则见 [测试数据说明](../test/mulang/fixtures/README.md#current-c-type-system-expectations)。当前 34/34 前端 CTest 通过；漏洞修复及剩余边界见 [类型系统设计与实现状态](../doc/design/type_system.md#已修复问题与历史编号)。联合类型测试模式仍未开放；裸 `case Int` 不表示类型测试。

## 构建与运行

```sh
cmake -S vm -B build/vm -DMULANG_VM_ENABLE_SDL=OFF
cmake --build build/vm -j 4
```

`frontend/` 由 `vm/CMakeLists.txt` 通过 `add_subdirectory` 纳入构建。以上命令同时生成 CLI、VM、native 扩展和测试，不需要执行 `bootstrap/build.sh`。

```sh
# 单文件解析，输出 AST JSON
build/vm/frontend/mulang-frontend --parse examples/fact.ms

# 查看字节码生成前的 Core IR（也支持 stdin 和模块）
bin/mlc --no-cache --print-core examples/fact.ms

# 输出与 parser.frames 对拍使用的 canonical preorder tree
build/vm/frontend/mulang-frontend --tree new_parser/tests/syntax.ms

# 文件入口：按 MULANG_CLASSPATH 搜索导入，然后链接 + 检查
MULANG_CLASSPATH=.:stdlib build/vm/frontend/mulang-frontend --check examples/modules/app/main.ms

# 默认入口直接编译并运行；--frontend cpp 可显式指定同一路径
bin/mlc examples/fact.ms
bin/mlc --write-bytecode /tmp/fact.mlgb examples/fact.ms
bin/mlc --emit-bytecode examples/fact.ms > /tmp/fact.mlgb
bin/mlc-cpp --check examples/fact.ms
bin/mlc --frontend cpp --check examples/fact.ms

# 模块入口
MULANG_CLASSPATH=stdlib build/vm/frontend/mulang-frontend --check-module std.list

# 只链接，不检查
build/vm/frontend/mulang-frontend --link examples/fact.ms

# 类型系统微基准（非 CTest；同一构建参数下比较）
build/vm/frontend/mulang-type-benchmark

# 校验预编译库（MLLIB v1）和模块接口（MLMI v1）
build/vm/frontend/mulang-frontend --inspect-library ~/.cache/mulang/stdlib-*/library
build/vm/frontend/mulang-frontend --inspect-interfaces ~/.cache/mulang/stdlib-*/iface

# 使用预编译接口链接，并用 MLLIB descriptor 基座检查（不加载依赖源码）
CACHE=$(dirname ~/.cache/mulang/stdlib-*/library | head -1)
build/vm/frontend/mulang-frontend --interfaces "$CACHE/iface" \
  --library "$CACHE/library" --check app/main.ms

# 从一次源码链接生成模块接口缓存
build/vm/frontend/mulang-frontend --write-interfaces /tmp/std.mlmi --link std.list

# stdin 单源码检查（不做模块导入）
build/vm/frontend/mulang-frontend --check - < examples/fact.ms
```

`--root DIR` 可以重复，显式提供模块搜索根；未提供时依次使用 `MULANG_CLASSPATH`，否则使用仓库根和 `stdlib`。

`bin/mlc-cpp` 默认寻找 `build/vm/frontend/mulang-frontend` 或安装目录的 `bin/mulang-frontend`。非默认构建目录可通过 `MULANG_CPP_FRONTEND` 指定可执行文件；`MULANG_VM` 可指定运行字节码使用的 VM。

## AOT 首切片

`--aot` 已接入第一个 AArch64 标量子集切片，详见 [aot/README.md](../aot/README.md) 与 [AOT 设计](../doc/design/aot.md#18-实现记录第一个可运行切片)。

```sh
bin/mlc --aot=asm examples/fact.ms -o build/aot-test/fact.s  # 只发射 GNU 汇编
bin/mlc --aot examples/fact.ms -o build/aot-test/fact       # 生成 .s 并调用 g++
build/aot-test/fact
ctest --test-dir build/vm -R '^aot-scalar$' --output-on-failure
```

当前只支持 Int/Bool/Unit、算术/比较、if/while/for、Cell、最多 8 参数和静态 code-object 直接调用；GC/对象/字符串/闭包/Task/Tensor 尚未接入。`--aot=so` 暂未实现。

检查成功输出 `mulang-check-v1` JSON（AST + globals）；失败输出 `{"kind":"type"|"unsupported","error":"..."}`。模块/语法错误分别保持 `kind:"module"` 和 `error/line/column` 形状。

## 编译缓存与预编译库

普通执行、字节码输出和 `--check` 默认启用依赖缓存。首次编译入口的导入依赖闭包；后续使用相同导入集合时，从缓存 `.mlgb` 恢复类型、接口和已编译代码，仅检查并生成入口代码。缓存命中仍读取依赖文件计算内容哈希，但不重新解析、检查或生成依赖的普通函数。`--check` 没有可用缓存时执行源码检查，不要求先成功生成依赖字节码。

```sh
# 显示 miss / hit；第二次 import 直接复用已编译的依赖
MULANG_CACHE_TRACE=1 bin/mlc examples/tensor.ms
MULANG_CACHE_TRACE=1 bin/mlc examples/tensor.ms

# 显式构建一个模块及其传递依赖
bin/mlc --build-library /tmp/tensor.mlgb std.tensor
bin/mlc --library /tmp/tensor.mlgb examples/tensor.ms
bin/mlc --library /tmp/tensor.mlgb --check examples/tensor.ms
bin/mlc --inspect-library /tmp/tensor.mlgb

# 多模块库：deps.ms 中列出希望预编译的 import，文件正文不进入库
bin/mlc --build-library /tmp/deps.mlgb deps.ms

# 关闭自动缓存
bin/mlc --no-cache examples/tensor.ms
MULANG_NO_CACHE=1 bin/mlc examples/tensor.ms
```

`--library` 加载新格式的预编译 MLBC 时，直接从该文件恢复全部类型和代码，不要求依赖源码仍存在。已有的 MLLIB v1 文件仍可用于类型检查，但不能作为可执行字节码库。

`MULANG_CACHE_DIR` 指定缓存目录。源码仓库默认使用 `build/cache/cpp`；独立安装默认使用 `$XDG_CACHE_HOME/mulang/cpp` 或 `$HOME/.cache/mulang/cpp`。缓存键包含编译器可执行文件的 SHA-256、模块搜索根和按顺序排列的导入集合；依赖清单校验实际解析路径和源码 SHA-256，包括传递依赖。入口正文变化保持命中；依赖内容变化、搜索路径变化、编译器变化或缓存损坏会重新构建。文件用临时文件加原子 rename 发布。

库的编译元数据位于 MLBC 的可选 `CompilerSection`（kind 10），不使用额外的类型 sidecar。类型 arena、函数签名、作用域、record/variant/trait 和泛型模板均在该文件中。加载后保留库的类型 ID、代码 ID、全局槽位、字符串与常量索引；入口所需内容追加到表尾。库初始化代码在入口正文前执行一次；已编译函数的指令字节保持不变。泛型在新使用方需要新实例时，使用文件中保存的模板信息生成实例。

## 多库链接与标准库重建

```sh
# 两个独立库可以各自包含同一依赖；共享初始化和状态只保留一份。
bin/mlc --library /tmp/A.mlgb --library /tmp/B.mlgb main.ms

# 使用已有库构建另一个库，不要求依赖源码存在。
bin/mlc --library /tmp/A.mlgb --build-library /tmp/B.mlgb B

# 重建全部标准库独立模块、去重后的聚合库和当前 C++ 自动缓存。
python3 frontend/rebuild_libraries.py --refresh-cache
```

多次 `--library` 使用模块 IR 链接：当前 C++ 库在 `CompilerSection` 中保留 checker 特化前的 AST、声明来源引用和顶层语句所属模块。链接器核对依赖内容摘要、公共接口及模块 IR，合并共享模块后重新检查、生成最终字节码，不读取依赖源码，也不直接拼接两个文件的本地整数。初始化、代码、全局变量/Cell、闭包和 record 布局统一生成；同库重复输入、菱形依赖及合并库再次参与链接均会去重。无依赖模块按库输入次序初始化，依赖始终先执行；共享来源内容或接口冲突会报错，要求重建相关库，不保留旧 ABI。

私有库容器升级为 `mulang-cpp-library-v2-module-ir`，缓存 key 为 `mulang-cpp-cache-v7-module-ir`；公共 schema 仍为 5、checker checkpoint 仍为 v6。旧 v1 私有库直接要求重建。上述多库执行需要完整当前格式库；剥离私有 section 的公共库继续沿用已有单库导入范围，不能作为 module-IR 链接输入。

重建工具从 `stdlib/**/*.ms` 枚举 module 声明，先独立构建当前全部 60 个模块，再以这些库生成聚合产物。成功后输出 `build/vm/libraries/modules/`、`build/vm/libraries/stdlib.mlgb` 和 `manifest.json`，manifest 记录编译器、输入和产物 SHA-256。`--refresh-cache` 删除旧 C++ 私有库缓存并预热各模块导入闭包；不改写应用可执行物、冻结 fixtures，也不运行自举或标准库顶层原生初始化。可用 `--frontend`、`--output`、`--jobs`、`--cache-dir` 指定构建环境。

## 测试

```sh
ctest --test-dir build/vm -R '^frontend-' --output-on-failure
# 或直接运行
build/vm/frontend/frontend-parser-test .
build/vm/frontend/frontend-checker-test .
build/vm/frontend/frontend-module-test .
build/vm/frontend/frontend-syntax-test
build/vm/frontend/frontend-types-test
build/vm/frontend/frontend-type-properties-test
```

各测试分别覆盖：

- `frontend-type-metadata` 的生产覆盖矩阵：逐项核对参数/结果/capture/值定义/合并点，覆盖普通/擦除泛型、构造器、方法、闭包与部分应用；具体函数严格 complete=true，缺失生产记录明确拒绝。
- `frontend-constant-generics-cli`：enum 域/有限子集、整数表达式/溢出、尾包/空包/列表展开、局部遮蔽、静动态边界、Tensor dtype String、源码与无源码/无私有 section 的库实例/传递导出。
- `frontend-bounds-specialization` / `frontend-bounds-specialization-cli`：具体 bounds 函数无方法查找/隐藏参数、同型实例复用、trait 值动态派发；Self、结果推导、函数值/部分应用/闭包/递归/转发、源码及跨库新实例、缓存及错误拒绝。
- `frontend-coherence` / `frontend-coherence-cli`：源码与公共声明的孤儿/重叠检查、无源码及无私有 checkpoint 的库导入、通用 impl、Equal[Other]、对象安全正反例和 enum 目标拒绝。
- `frontend-type-exit`：嵌套 Array/Tuple/Func/名义类型中的失败状态、失效 binder、循环图、合法动态维度/泛型、Core 篡改、公共导入及完整/不完整 CodeTypes 边界；已有用户错误保持原诊断。
- `frontend-core-templates-cli`：移除私有 section 和依赖源码；不同 dtype/shape/pack、嵌套模板、私有 helper、名义类型、局部遮蔽、双库重定位、函数值/部分应用、传递导出、新实例及替换依赖后的暖缓存失效；载荷损坏、缺正文及实例类型错误拒绝。
- `frontend-core`：所有函数类别、类型应用、Core 操作事实；清除 AST/操作表后执行、修改 Core 常量改变结果；损坏节点/类型/调用/成员/循环事实拒绝；命名实参、复合赋值、短路及捕获 Cell 的求值顺序。

- `frontend-parser-test`：`test/mulang/fixtures/parser.frames`，canonical AST 逐字节比较；错误样例检查拒绝和错误位置。唯一有意修正为 `invalid-8.ms` 的 `type T = Tuple[T];`：现在允许把裸名字作为 Tuple 元素类型，使用固定的新 AST 断言，未修改 frozen frames。另扫描 `new_parser`、`new_compiler`、`stdlib`、`examples`、`tau` 的 `.ms` 源码，要求全部可解析。
- `frontend-parser-edge-test`：泛型与命名 Tuple 元素、非法类型参数、括号模式的绑定上下文、嵌套限定构造器，以及 UTF-8 字节列、转义 / 跨行字符串、各进制数字、字段 / 形参 / case / 程序的源码范围。
- `frontend-checker-test`：`checker-*.frames` 全部语义组，比较接受性、globals 与类型 JSON。
- `frontend-module-test`：`modules/bundle-*.frames`，物化临时文件树、链接、比较 canonical linked AST；`module-check` 和执行类 bundle 还要求类型检查通过（`module-check` 同时比较 globals），`module-type-error` 要求检查失败，`link-error` 只比较模块错误。`link-ast` 按参考驱动只比较 AST，不要求类型检查。
- `frontend-syntax-test`：C++ 先行的新语法回归，包括零参函数、tuple 解构、递归模式、match 表达式、apply 协议、标量穷尽性、跨模块限定构造器模式、错误边界和类型错误位置。
- `frontend-types-test`：C++ golden 的类型安全负例，覆盖 trait/enum/union 组合类型不变性、名义应用校验、重复声明、省略注解推导及 `_` 类型占位符拒绝、泛型正文、控制流、BindingId、覆盖/不可达和 typed artifact。
- `frontend-base-test`：`CheckerBase`/`check_with_base` 的 record、函数、全局类型延续和二次扩展。
- `frontend-tensor-test`：`examples/tensor.ms`、`stdlib/std/tensor.ms`、静态 matmul 内维检查和 Tensor 模板实例。
- `frontend-library-test`：`MLLIB` v1 types/symbols/descriptors 的往返、字段内容、损坏输入拒绝，以及 descriptor 元数据经 `base_from_library` 进入 `check_with_base`。
- `frontend-interfaces-test`：`MLMI` v1 往返、损坏输入拒绝，以及只用外部接口链接一个不存在的依赖模块。
- `frontend-visitor-test`：所有 111 种节点的类型化分派和 tag 名称往返。
- `frontend-codegen-test`：直接用 C++ 编译并加载字节码，覆盖 243 个语言案例、14 个可执行示例、41 个模块案例（其中 11 个 UI 案例只编译），以及新语法、求值顺序、闭包 cell、Tensor/自动微分/Task ABI 和 CLI。模块案例额外比较冷缓存与命中后的字节码并运行；预编译库回归删除直接和传递依赖源码，验证类型、trait、泛型、闭包与初始化，以及原函数指令和 ID 保持不变。还覆盖内容哈希失效、入口修改、损坏缓存重建和 `--check` 复用。测试把自举路径设为不存在的文件，不调用自举测试驱动。

固定数据仍以 `test/mulang/fixtures/` 为准；不要从当前实现重新生成 `parser.frames` 或 `checker-*.frames`。新增行为应加到 `frontend-syntax-test` 或独立的普通测试中。

## 目录

```text
frontend/
  include/mulang_frontend/
    ast.hpp        Tag/Node/Arena、canonical tree、JSON 转义
    ast_nodes.def  节点种类的统一列表
    visitor.hpp    NodeView<Tag> 与静态 visit_ast 分派
    type_exit.hpp  类型交付阶段/角色规则及递归出口审计
    core.hpp       structured typed Core、函数目录、lower/verify/print
    core_templates.hpp 符号 Core 模板、序列化、重定位及 checker 适配器
    core_ops.def   独立 Core 操作 schema
    codegen.hpp    CheckResult → Core → MLBC 字节码
    cache.hpp      自动依赖缓存与预编译库构建
    library.hpp    MLLIB v1 预编译库的 types/symbols/descriptors 编解码
    lexer.hpp      Token、位置、LexError
    parser.hpp     ParseResult、parse、to_json
    types.hpp      TypeArena、TypeTag、mulang-check-v1 类型 JSON
    checker.hpp    Binding/Bindings、CheckResult、check
    linker.hpp     LinkResult、link、link_to_json
  src/
    lexer.cpp      字节级词法，数字规范化、raw string、注释
    parser.cpp     递归下降 parser 与新增语法
    types.cpp      类型 interning、Union 归一化、JSON
    checker.cpp    类型检查、作用域、泛型、模式、trait、推断
    core.cpp       checker 契约验证、Core lowering/验证/打印
    codegen.cpp    Visitor 字节码生成、闭包、控制流与运行时 ABI
    bytecode.*     MLBC 编码、寄存器分配、标签与跳转回填
    cache.cpp      依赖闭包缓存、失效检查与原子发布
    snapshot.hpp   有边界检查的编译元数据编解码
    fingerprint.* SHA-256 内容指纹
    linker.cpp     模块加载、导出表、名称改写
    library.cpp    MLLIB v1 编解码与边界校验
  tools/main.cpp   CLI
  tests/           frames 驱动与语法回归
```

## 实现说明

- **Core**：host 编译统一经 `core::lower`，VM 后端只遍历 Core 节点并消费 Core 操作事实。类型注解不再携带源码拼写，TypeApply 与数组下标分离。私有 checkpoint 仍保存 AST 模板，device callback 仍消费 CheckResult，独立 CoreTemplateSection 已提供无 checkpoint / 无依赖源码的 Tensor 模板供给，符号 Core 通过 checker 适配器完成依赖操作检查后生成具体 Core；普通泛型继续复用通用实现。
- **AST**：`Tag` 枚举 + `std::deque<Node>` arena。`NodeId` 稳定，parser/checker 追加节点不会使已持有的 `Node&` 失效；canonical tree 与 parser.frames 的字段长度帧完全一致。`SCompoundAssign` 在 `canonical_tree` 中按历史快照投影为 `SAssign`/`SFieldAssign`/`SSubscriptAssign` + `EBinOp`，仅用于对拍。
- **Visitor**：`visit_ast` 将 tag 分派到 `visit(NodeView<Tag::...>, context...)`，checker 的表达式、语句、类型注解和模式检查分别定义处理函数；host codegen 使用独立的 `core::visit`。遍历顺序由具体 Visitor 控制，因此可以保留作用域、短路和分支语义，无需虚函数或逐节点堆分配。
- **字节码**：整程序收集全局、类型与方法后生成代码对象，闭包捕获 local cell，分配寄存器并回填标签，再按小端编码 MLBC。相同输入生成确定的字节，但不要求与旧编译器的寄存器分配或产物逐字节一致。tuple 解构/模式投影使用 MLBC 1.3 的 `LOAD_FIELD` 扩展；普通代码保持较低格式版本。
- **类型**：`TypeArena` 固定 id 0..6（Unknown/Int/Float/Double/Bool/String/Unit），组合类型结构 interning；Union 递归展平、按 canonical id 排序、单成员归约。名义类型的名字在 `Type::text`，与 checker JSON 的 `["Record",["Name",...]]` 布局一致。
- **作用域**：`Scope`/`Bindings`/`Table` 为值语义容器，对应 Mulang 实现中显式的 `copy()` 边界；函数记录单独在 `functions_` arena 中递增分配，`scope()` 会像原实现一样复制当前函数表的记录。
- **泛型**：类型参数、`N : Int`、`N : Int...`、参数包、别名展开、record/variant/trait 的实例化与延迟推断均按原实现移植；`deferred_` 保存部分应用的单态推导状态。
- **模块**：链接器保持原实现的“依赖优先、按导入顺序展开、入口最后输出”的顺序，以及 `__mod_<module>__<name>` 名称前缀、导出表、subscriptable 集合和循环检测。
- **新增语法在 C++ 中的 AST**：
  - `() -> T` → `TZeroFuncType`；`$() => expr` → `EZeroLambda`。
  - `val (a, b) = e` → `STupleBinding`，元素为 `TupleItem`（`_` 保留为 text）。
  - 通配/字面量/tuple → `PWildcard`/`PInt`/`PString`/`PBool`/`PUnit`/`PTuple`；构造器字段的普通绑定仍保留历史 `Name` 形状，便于旧 frames 逐字节一致。
  - match 表达式 → `EMatch` + `MatchExprCase`，结果表达式在分支局部作用域中检查。
- **模式上下文**：括号不改变顶层构造器与字段 / tuple 局部绑定的区分；模块限定名在嵌套位置仍生成 `PConstructor`，不能生成带点号的绑定名。
- **错误处理**：parser 节点记录 1 基 line/column/byte span；checker 保留首个类型错误及其 `line`/`column`。当前 C++ 前端不承诺与旧 golden 的错误措辞逐字一致，只对齐接受性、绑定和位置约束。

## 已知边界

- 类型测试和分支收窄的具体源码拼写尚未确定，因此 parser 不开放新语法；内部 `TypeTest`/`TypeBind` 设计保留在文档中。
- 每个自动缓存文件保存一个导入闭包，导入集合改变会构建另一个缓存；声明按模块/owner/kind/源码名称解析，DeclId/BinderId 仅为会话句柄（文件中为本地索引）；类型、成员、owner 和符号随导入重映射，运行时代码/槽位单独映射。完整多库合并和共享依赖去重仍待验收。普通非泛型 record 可使用 schema 5 公共字段类型和可变性 metadata 导入；trait/variant 和泛型模板仍需 compiler checkpoint。可通过 import 列表文件预编译多个模块，再用一个 `--library` 加载。
- 一个预编译库是一个初始化单元；显式加载后会初始化该库的整个依赖闭包，尚不按使用的导出符号裁剪库内容。
- `CompilerSection` 使用版本化的 C++ 编译元数据格式，不能直接复用旧自举编译器的 stdlib 缓存。仅含 MLMI 接口或 MLLIB 类型信息的文件可用于公共签名检查；trait/variant、泛型模板和未被公共契约覆盖的 lowering 仍需当前格式 checkpoint。
- 普通泛型沿用现有动态值表示与检查边界，Tensor 使用 checker 生成的专用化实例。尚未为所有泛型运算生成专用版本。
- UI 模块只验证编译，不在无显示环境中打开窗口。Tau 自身仍是独立的自举工具，本目录测试不依赖它。

P1-06：enum 成员是编译期常量，不是运行时 case 类型；dtype() 返回 String，所有 std.tensor dtype 参数显式为 D:DType/有限子集。当前 schema 8、checkpoint v11、Core 模板 v3、cache v19，旧产物重建。详见 [设计](../doc/design/constant_generics.md)。


P1-07a / P0-05c：当前错误报告统一提供 `code/source/origins`，类型关系不匹配提供
`expected/found`，仍只返回首个错误。嵌套实例化保存调用点/定义点，导入错误保存来源链；
冷暖缓存、无源码公共 Core 模板保留位置。详见[诊断契约](../doc/design/diagnostics.md)。
当前格式统一为 MLBC 1.8 / schema 8 / checkpoint v14 / 私有库 v3 / Core 模板 v5 / cache v23；
本节之前带批次的版本记录仅描述交付当时状态。旧内部产物重建，不增加兼容分支。
MLLIB v1 与 MLMI 接口仅供检查；执行、AOT 与构建使用 `--build-library OUT INPUT` 生成的
MLBC 库。独立库支持重复 `--library`，公共声明和 Core 模板不依赖私有 checkpoint。
