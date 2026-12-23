# Mulang 测试框架

`std.test` 是用 Mulang 实现的轻量单元测试框架，通过 `tau test` 编译和运行。
它提供命名用例、分组、可扩展的值比较、失败诊断、跳过和每个用例独立的临时目录。
不需要 OCaml、Python、测试注解或新的语言语法。

## 开始使用

在项目的 `tests/arithmetic_test.ms` 中写：

```mulang
import std.test as test;

def addition(ignored : Unit) : Unit {
    test.check(test.int, "addition", 42, 40 + 2);
    test.check_true("positive", 42 > 0);
}

test.run("arithmetic", [
    test.group("integers", [test.test_case("addition", addition)])
]);
```

然后运行：

```sh
tau test
tau test --filter addition
tau test --test arithmetic_test
```

`test_case` 的回调类型是 `Unit -> Unit`；普通无参数函数可写成
`test.test_case("name", $ignored : Unit => existing_test())`。
每个入口文件调用一次 `test.run`，并在调用前完成全部注册。

每个用例使用独立 VM 进程，模块初始化也会重新执行。测试文件顶层应主要放声明
和最后的 `test.run`。共享可变全局状态不会在用例之间保留。

## 断言

`check(kind, label, expected, actual)` 比较期望值与实际值。失败信息包含用例名、
断言标签以及两边的值，当前用例随即结束，后面的用例继续执行。

| 比较器或函数 | 用途 |
| --- | --- |
| `test.int`、`test.bool`、`test.string` | 基本类型精确比较 |
| `test.unit_value` | Unit 比较 |
| `test.double(tolerance)`、`test.float(tolerance)` | 浮点绝对误差比较 |
| `test.array(item)` | 按元素比较数组，支持嵌套 |
| `test.list(item)` | 按元素比较 `std.list.List` |
| `test.check_true(label, actual)` | 要求为真 |
| `test.check_false(label, actual)` | 要求为假 |
| `test.check_contains(label, expected, actual)` | 要求包含子串 |
| `test.fail(message)` | 直接失败 |
| `test.skip(reason)` | 跳过当前用例 |

浮点容差必须有限且非负；相同无穷大与两个 NaN 视为相等。字符串诊断会转义换行、
制表符、引号、反斜杠和 NUL。较长字符串只展示前缀和原始字节数，数组和列表最多
展示 32 项；比较仍检查完整值。当前不提供自动源码行号，断言标签应足够明确。

自定义类型用 `Testable[T]` 提供比较与显示函数：

```mulang
record Point { x : Int, y : Int }
def equal(a : Point, b : Point) : Bool { return a.x == b.x and a.y == b.y; }
def show(p : Point) : String { return "Point(%d,%d)" % (p.x,p.y); }

val point = test.Testable(equal, show);
# 在用例函数中调用：
# test.check(point, "position", Point(1,2), actual);
```

类型参数从两个函数的签名推导。比较器也可嵌套，例如 `test.array(point)`。

## 测试入口和辅助模块

默认继续递归执行 `tests/` 下的 `.ms` 文件，兼容原先的独立测试程序。
有辅助模块或错误源码样本时，建议显式声明入口：

```toml
[package]
name = "sample"
source-root = "src"
test-root = "tests"

[[test]]
name = "unit"
path = "tests/unit_test.ms"
```

`[[test]]` 存在时，只运行声明的入口；其他 `.ms` 文件可以用于导入或保存源码样本。
测试模块名称和导入以 `test-root` 为根，例如 `tests/support/helper.ms` 声明
`module support.helper;`。`test-root` 默认为 `tests`，必须位于项目目录内部。
在 manifest 根级写 `test = []` 可关闭自动发现。

`--test NAME` 按入口名称选择文件；自动发现的名称是相对路径去掉 `.ms`，例如
`nested/example_test`。`--filter TEXT` 按 `suite/group/case` 的完整名称做区分大小写
的子串匹配。命名用例重复会报错，没有匹配用例时返回失败。
原有未使用 `std.test.run` 的脚本仍作为一个用例执行，名称过滤只作用于注册用例；
选择旧脚本请使用 `--test`。

Tau 汇总各入口中的用例数；旧脚本按退出状态计数：0 通过，77 跳过，其他状态失败。
存在失败用例时命令返回 1。注册测试的运行时错误也会计为失败，并继续执行其余用例。
测试入口本身的编译错误会停止本次命令；错误源码应作为数据交给编译器检查。

## 临时文件与输出捕获

`test.temp_dir()` 返回当前用例拥有的临时目录。可在其中使用 `std.fs` 创建文件。
父进程在用例正常结束、断言失败、运行时错误或跳过后删除该目录及子目录。
不要依赖用例之间的临时文件共享。

`std.process.capture(argv, cwd, environment)` 返回 `Output`：

- `status`：退出码；信号终止时为 `128 + signal`。
- `stdout`、`stderr`：原始输出字节，保留 NUL 和非 ASCII 字节。

参数和环境变量使用现有的参数数组接口，不经过 shell。环境变量是交替的名称和值。
输出通过匿名临时文件捕获，同时大量写入两个流也不会造成管道缓冲区死锁。
`std.process.bytecode()` 返回当前 VM 程序路径，框架用它重启当前测试文件。
第一版串行执行，不提供超时、并行调度或异常捕获语言特性。

## 从 OCaml / Alcotest 迁移

| OCaml 写法 | Mulang 写法 |
| --- | --- |
| `check int label expected actual` | `test.check(test.int, label, expected, actual)` |
| `check string ...` | `test.check(test.string, ...)` |
| `check (list int) ...` | `test.check(test.list(test.int), ...)` |
| `test_case name Quick f` | `test.test_case(name, $u : Unit => f())` |
| `fail message` | `test.fail(message)` |
| `run suite [(group, cases)]` | `test.run(suite, [test.group(group, cases)])` |

Quick/Slow 标记当前不区分；可用分组、名称过滤和不同入口组织较慢的测试。
Mulang 目前没有异常捕获语法，负向测试应检查编译器的返回状态和错误信息。
失败的断言通过子进程退出实现，之后的断言不会继续执行。

本仓库的 `tau.toml` 已配置 `test/mulang` 的迁移测试，从仓库根目录运行：

```sh
bin/tau test
bin/tau test --test stdlib
bin/tau test --test compiler --filter "syntax error"
```

`test/mulang/src/test_support/compiler.ms` 提供编译器测试辅助函数：

- `check_source(source)`：调用自举 CLI 的 `--check`，返回状态和输出。
- `run_source(source)`：编译后运行 VM 程序，返回状态和输出。
- `check_stdout(label, source, expected)`：要求成功运行、stdout 相符且 stderr 为空。
- `check_error(label, source, substring)`：要求编译检查失败且 stderr 包含指定信息。

这些辅助函数直接用 VM 启动编译器字节码，不依赖 `mlc` 的 shell 启动脚本、OCaml
或 Python。文件都创建在当前用例的临时目录中。已迁移的用例保留来源说明，覆盖
hash/list/map、运算、递归、短路、闭包、数组以及语法、类型、模块错误。
旧 OCaml 编译器、适配器、测试及 Dune/opam 构建文件已移除，参考实现保存在 Git 历史中。迁移后的完整覆盖及固定数据格式见 [测试数据说明](../test/mulang/fixtures/README.md)。

## 完整回归入口

```sh
bin/tau test
bin/tau test --test frontend
bin/tau test --test language
bin/tau test --test modules
bin/tau test --test backend
bin/tau test --test spec
bin/tau test --test physics2d
ctest --test-dir build/vm --output-on-failure
ctest --test-dir build/vm -R '^frontend-' --output-on-failure
ctest --test-dir build/vm -R '^mulang-unit-' --output-on-failure -j4
```

`mulang-unit-*` 按 `tau.toml` 中的 21 个测试入口分别注册，避免串行汇总超过总时限；每项仍通过空 PATH 的 Tau 子进程运行全部用例。`frontend` 与 `modules` 共享驱动构建缓存，因此由 CTest 互斥执行。修改自举编译器源码后应先运行 `bootstrap/build.sh`，让测试使用最新 CLI。

自举脚本和 `mulang-unit-*` 的测试进程默认配置 1 GiB 老年代预算，避免大型 CLI 或 resident 测试目标编译在 VM 默认 256 MiB 上限下 OOM；显式 `MULANG_GC_OLD_MAX_BYTES` 设置优先，VM 自身默认预算不变。直接运行完整的 `bin/tau test` 时也应设置 `MULANG_GC_OLD_MAX_BYTES=1073741824`；小堆 GC 压力用例仍显式配置自己的容量。

C++ 前端另有 13 个独立 CTest 入口，不依赖自举 CLI；codegen/tasks 在 C++ VM 中验证执行：

- `frontend-visitor`：静态 AST Visitor 的分派与节点覆盖。
- `frontend-parser`：`parser.frames` 的 canonical AST 逐字节比较及错误位置。
- `frontend-parser-edge`：数字、转义、raw string 与源码 span 等解析边界。
- `frontend-checker`：`checker-*.frames` 的接受性、全局绑定类型、可变性与初始化状态。
- `frontend-modules`：`modules/bundle-*.frames` 的模块搜索、名称改写和 linked AST；`module-check` 与执行类 bundle 还要求检查通过，`module-type-error` 要求检查失败。
- `frontend-syntax`：C++ 先行的零参函数、tuple 解构、递归模式、match 表达式、apply 协议、穷尽性和类型错误位置。
- `frontend-types`：当前类型安全正反例、模式覆盖的独立真值表、泛型约束与源码 `_` 类型拒绝。
- `frontend-codegen`：VM 执行、明确回调的泛型/方法/模块、cold/warm 缓存等价与编译器 CLI。
- `frontend-tasks`：任务隔离、消息预算、资源能力、resident 生命周期与执行回归。
- `frontend-base`：`CheckerBase`/`check_with_base` 的声明延续与二次增量检查。
- `frontend-tensor`：Tensor 类型/方法/模板专用化和静态 matmul 内维检查。
- `frontend-library`：MLLIB v1 types/symbols/descriptors 编解码、descriptor → CheckerBase 与损坏输入拒绝。
- `frontend-interfaces`：MLMI v1 模块接口往返、外部接口链接和损坏输入拒绝。

C++ 前端直接由仓库源码构建，不使用 `bootstrap/seed`；`bootstrap/build.sh` 会一并构建它，但自举产物仍只来自 Mulang 编译器。说明见 [frontend/README.md](../frontend/README.md)。

历史 frozen frames 不从被测实现重新生成。C++ 类型规则变化由测试侧显式列出错误诊断或精确 globals 修订；旧的非法程序继续执行拒绝断言，合法回调形式另有 VM 执行测试。模块 stdlib 声明迁移只变换独立 expected AST 中对应的节点，其余字段仍逐字节比较，包含二进制 float payload；自举 checker 的冻结语义保持原样。规则见 [数据说明](../test/mulang/fixtures/README.md#current-c-type-system-expectations)。

`frontend` 在独立 Mulang 进程中批量检查固定的 parser AST 和类型检查矩阵，包含每个全局绑定的类型、可变性及初始化状态。批量驱动程序用当前自举 CLI 构建并缓存；编译器字节码或任何源码依赖改变时重新构建。

`language` 验证历史语言用例及高阶函数的编译、错误类别和实际输出；`modules` 验证模块名称改写、依赖、作用域、错误和执行；`backend` 验证字节布局、类型描述符、损坏产物、CLI、独立输出、原始字节、大输入、VM 示例和大量 stderr 捕获。原宿主 API、JSON bridge 和 Python 源码拼写断言已经退役，其用户行为通过独立入口验证。

`spec` 验证基础规范中新落地的三引号原样字符串、Int 数字分隔符与进制写法、后置条件表达式和字面量尾逗号，包括原始字节、非法 token、常量泛型、选择求值、期望类型、trait 上下文、闭包与跨模块名称。`frontend` 的规范用例直接检查 lexer token、AST / JSON、表达式类型和原样字符串诊断位置；测试程序自身也使用新语法，确保 Tau 和 CLI 前端同步更新。旧 `(1, 2,)` 拒绝样本已按第 9.4 节显式更新为手写成功 AST，其余历史预期保持固定。

Python 后端及其 REPL 已退役。语言语义用例在 VM 上验证，重复的 Python 用例和专属代码输出断言已移除；全部回归不依赖 Python。SDL 扩展不可用时，11 项图形执行用例跳过；其源码和预期输出仍保留。完整自举固定点由 `bootstrap/build.sh` 检查，安装由 `bootstrap/install.sh` 提供。

`mugame` 套件验证 `mugame.sdl` native 扩展的 surface 绘制、alpha 混合、离屏 blit、clip、PNG 往返、transform、字体、Clock 和事件队列；用例通过 `display.init_with_driver("dummy")` 在无显示器环境运行，native 扩展缺失时跳过：

```sh
bin/tau test --test mugame
```

`physics2d` 套件验证纯 Mulang 二维物理引擎的数学、凸形状与质量属性、圆/多边形窄相、射线检测、自由落体、静止、恢复系数、摩擦、复合刚体、碰撞过滤、传感器、堆叠稳定性、确定性、五种关节和点/AABB/射线查询：

```sh
bin/tau test --test physics2d
```

`stdlib` 套件包含 `std.json` native 扩展的 handle 生命周期、kind 判别、转义（含代理对）和语法错误路径用例。SDL 扩展可用时，图形程序可用 `ui.sdl` 的 `save_screenshot` 在 Xvfb 下做无头视觉验证；`examples/gfx/ra_viewer.ms` 通过 `RA_VIEWER_FRAMES` / `RA_VIEWER_STEP` / `RA_VIEWER_SCREENSHOT` 环境变量支持这种运行方式。
