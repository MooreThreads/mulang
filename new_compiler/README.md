# Mulang 自举编译器

编译流程的 lexer、parser、模块链接、名称解析、类型检查、VM 代码生成及 CLI 均由 Mulang 实现。C++ 部分提供 VM、GC、文件与进程操作及二进制数值编码，不实现编译器语义。原 OCaml 实现已从主目录移除，参考结果保存在固定回归样本中。

## 构建与使用

仓库根目录执行：

```sh
bootstrap/build.sh
bin/mlc examples/fact.ms
bin/mlc --check new_compiler/cli.ms
bin/mlc --write-bytecode /tmp/program.mlgb examples/closure.ms
```

构建需要 CMake、C++17 编译器和 POSIX 工具，不运行 OCaml、Dune 或 Menhir。构建和执行不需要 Python。`bin/mlc` 默认使用 Mulang 编译器，兼容 `--frontend mulang`。`--frontend ocaml` 已不提供。

`bootstrap/build.sh` 先校验 [种子](../bootstrap/seed/README.md) 的 SHA-256，再构建最小 VM，执行：

```text
bootstrap/seed/compiler.mlgb
    → 编译 new_compiler/main.ms → build/bootstrap/compiler-stage1.mlgb
    → 编译 new_compiler/main.ms → build/bootstrap/compiler.mlgb
    → 比较两轮完整字节码
    → 编译 cli.ms 和 tau/main.ms
```

连续两轮产物必须逐字节一致；失败则停止构建。VM 指令和文件格式保持兼容，Mulang 后端自行管理寄存器、闭包、常量和函数表。简单程序保留历史字节布局快照；完整产物通过自举固定点验证。

独立安装：

```sh
bootstrap/install.sh /path/to/prefix
cd /tmp
/path/to/prefix/bin/mlc /path/to/program.ms
```

安装目录包含启动脚本、VM、native 库、标准库和编译器字节码。运行不依赖源码仓库或 OCaml。安装脚本默认目标为 `build/install`。

## 实现

- `codegen.ms`：消费 checker 的 AST、类型 arena 和表达式类型表，生成 VM 指令；实现局部变量与全局变量、捕获单元、闭包、递归、部分应用、函数组合、record/variant、trait 方法分派、数组、循环、模式匹配、extern 和泛型擦除。
- `bytecode.ms`：指令及常量表、函数/类型描述符、跳转地址修补和 MLBC 文件编码；检查格式索引与计数上限。
- `main.ms`：独立编译进程入口，接收 `mulang-link-v1` 字节长度帧，成功输出 MLBC，失败输出结构化错误。
- `cli.ms`：参数、FILE/MODULE 入口、搜索目录、检查、字节码输出与执行。阶段间直接传递内存中的 arena，不交回 OCaml 做语义处理。

后置条件表达式先计算一次条件，再通过 VM 跳转选择分支并合并结果寄存器；不会提前计算两边。三引号字符串、Int 新写法与字面量尾逗号由 Mulang 前端处理，复用已有字节码格式。对应规范与执行回归见 `doc/mulang_spec.md` 和 `bin/tau test --test spec`。

构造器与同名函数或变量按声明顺序确定可见范围；先前定义的函数和闭包保留其定义处的构造器绑定。回归覆盖构造器柯里化、名称遮蔽和局部参数。

函数类型可能把返回函数展平，而实际值可能是多参数函数或逐层返回的闭包。VM 后端对未知函数值通过 callable 的内部 `__arity__` 查询分段应用；已知定义直接使用实际参数数目。该查询使用已有 BIND_METHOD 指令，CALL 的参数数量校验保持不变。

native 扩展 `std.binary` 仅提供字节、整数与 IEEE 浮点编码；`std.process` 提供参数、环境、临时文件和直接启动 VM。进程执行使用参数数组，不经 shell 拼接路径。`std.io` 的原始输出保留 NUL 和高位字节。

## 数据类型声明迁移

和类型源码使用 data，透明别名使用 type；enum 声明无载荷 case 类型，联合类型使用类型表达式 `A | B`。生成器复用原有 variant / record 指令和对象表示，enum 上转与联合成员注入保持原值，不新增包装或隐式数值转换。VM 为零字段构造器维护 GC 可见的运行实例单例；普通零参数函数仍每次执行。

标准库、示例和固定回归输入中的旧 type 和类型已迁移为 data。新种子能够直接读取该源码；从旧种子升级时先生成兼容两种声明的过渡编译器，再迁移源码并验证新编译器固定点，见 bootstrap/seed/README.md。类型测试语法仍暂缓，enum 实现与泛型类型约束按设计文档中的剩余边界处理。

## 入口及环境

`bin/mlc [OPTIONS] FILE|MODULE` 支持 `--check`、`--backend vm`、`--emit-bytecode`、`--write-bytecode PATH` 和帮助。未增加独立 parser/checker/codegen 开关。检查成功无输出；源程序错误退出 1，参数错误退出 2，checker 尚未支持的特性退出 3。

必须提供 FILE 或 MODULE 输入，缺少输入时退出 2。Python 后端、Python 运行时和依赖它的 REPL 已退役；`--backend python`、`--emit-python` 和 `--write-python` 均作为无效参数拒绝。

- `MULANG_CLASSPATH`：冒号分隔的模块搜索根目录。
- `MULANG_HOME`：安装根目录；启动脚本默认设为自身所在安装目录。
- `MULANG_VM`、`MULANG_EXT_PATH`：VM 与 native 库路径。
- `MULANG_CLI_BYTECODE`：覆盖启动脚本使用的 CLI 产物；默认优先 `build/bootstrap/cli.mlgb`，再尝试安装目录。

CLI 的预编译标准库路径目前需要显式设置 `MULANG_STDLIB_CACHE=1`。首次编译建立库快照，后续编译从快照中的符号、类型和方法签名检查用户代码，并复用已生成的库代码；`MULANG_NO_CACHE=1` 可关闭该路径。缓存默认位于 `$HOME/.cache/mulang`，可用 `MULANG_CACHE_DIR` 指定独立目录。缓存版本变化后会自动重建。

缓存同时记录编译器字节码的内容指纹、模块搜索路径及其顺序、实际加载的全部直接和传递依赖的路径与内容指纹。命中前会重新检查依赖文件和模块解析结果；源码变化、依赖删除、优先级更高的同名模块出现或编译器变化均会触发重建。热缓存检查不重新解析依赖源码。指纹清单缺失或格式无效的旧缓存也会重建；这些指纹用于缓存失效判断，不用于发布包的签名认证。

这组选项目前作用于 CLI 的文件入口。Tau 默认优先调用 C++ frontend；仅当 C++ frontend 不可用、回退到 self-hosted 编译器时，`build/run/check/test` 才使用 `MULANG_STDLIB_CACHE=1` 建立/复用标准库快照。`bootstrap/build.sh` 使用 `main.ms` 的帧协议入口，不走这条缓存路径。

标准库发布的第一阶段目标是目录形式的完整二进制语言库：由独立构建清单决定发布范围，在目录中提供模块接口、类型和方法签名、初始化入口及可执行代码，并支持编译器直接从该目录加载，无需标准库源码。当前快照仍由用户程序的导入集合触发，完整语言库的构建和无源码加载留待后续实现。类似 `rt.jar` 的单文件归档打包优先级较低，作为目录发布之后的后续工作。

## 调试打点

设置 `MULANG_DEBUG_TIMING=1` 后，`mlc` 会把 `link`、`check`、`codegen`、`write`、`run` 的增量耗时和总耗时输出到 stderr；typechecker 还会打印超过 20ms 的顶层语句和方法的子阶段。默认不设置环境变量时没有额外输出，也不改变编译结果：

```sh
MULANG_DEBUG_TIMING=1 bin/mlc --check examples/mugame/snake.ms
MULANG_DEBUG_TIMING=1 bin/mlc --write-bytecode /tmp/snake.mlgb examples/mugame/snake.ms
```

打点基于 `std.debug`；同一接口也可以用在普通 Mulang 程序里。

## 类型检查性能

父作用域的变量和函数表在子作用域中保持相同前缀，因此 `restrict`、`merge` 和 `merge_functions` 对公共前缀走线性快路径，只在不匹配时回退到逐名查找；这避免了每个 `if`/`while` 块上的 O(N²) 名称比较。codegen 的 `globals_at` 也改为预记录全局声明位置和构造函数冲突列表，不再为每个函数重扫全部顶层声明。

优化后 `snake.ms` 的 `check` 从约 29 秒降到约 3.7 秒，`mlc --write-bytecode` 从约 39 秒降到约 9 秒（同一开发机，含打点）。改动在 `new_parser/type_support.ms` 的 `prefix_*` 辅助函数、`new_parser/typechecker.ms` 的三个合并/恢复点，以及 `new_compiler/codegen.ms` 的全局可见性预计算。

## 验证与现有边界

```sh
bin/tau test
bin/tau test --test frontend
bin/tau test --test language
bin/tau test --test modules
bin/tau test --test backend
bin/tau test --test spec
# 重新执行完整的编译器自举固定点检查。
bootstrap/build.sh
ctest --test-dir build/vm --output-on-failure
```

代码生成测试比较实际执行结果，覆盖 VM 后端、模块、泛型、trait、闭包、部分应用、高阶函数、字节传输、大输入、错误处理和 CLI。隔离测试清空工具链 PATH 及独立 parser/checker 产物路径。冷构建和独立安装另行验证完整运行链路。

自举完成的是编译工具链替换，类型系统继续遵循迁移前的规则。泛型函数正文只登记，泛型方法使用抽象参数检查，不做逐实例证明；整数泛型及参数包的边界见 [checker 文档](../new_parser/README.md)。缺少类型信息的泛型正文中，后端仍可能无法解析成员访问并明确报错。完整编译过程没有自动回退到 OCaml 的分支。

Tensor 首版通过具体泛型实例发出 NEW_TENSOR，构造镜像使用 MLBC 1.1，其它镜像保持 1.0。get/set 和 view 元数据方法沿用原生方法分派；image cache v2 保存所需的 minor 版本。运行 `bin/tau test --test tensor` 与 CTest 的 tensor-runtime 验证，设计见 [tensor.md](../doc/design/tensor.md)。
