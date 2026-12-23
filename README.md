# Mulang

Mulang 是一门支持函数、泛型、record/variant 和 trait 的语言。当前默认编译器使用 C++ 实现词法分析、语法分析、模块链接、类型检查与 VM 字节码生成，在 C++ VM 上运行；Mulang 编写的编译器源码保留用于后续自举。

正常构建从仓库中的 Mulang 字节码种子出发，不需要 OCaml、Dune 或 Menhir。构建过程会连续生成两轮编译器并比较字节，再用新编译器生成命令行入口和 Tau。实现与验证说明见 [new_compiler](new_compiler/README.md)，类型系统及泛型正文的现有边界见 [new_parser](new_parser/README.md)。旧 OCaml 编译器、宿主适配器和 Dune/opam 配置已移除；旧实现的参考结果已固化为 Mulang 测试数据，源码仍保存在 Git 历史中。

类型系统的实现盘点、已验证缺口与后续实施方案见 [类型系统设计](doc/design/type_system.md)。

Tensor 已支持显式记录作用域的一阶反向自动微分，MNIST 训练使用函数组合和自动梯度；接口、算子规则及运行时边界见 [自动微分](doc/design/autodiff.md)。

UI 的现有能力、Flutter / Swing / Qt 架构参考与分阶段演进方案见 [UI 系统设计](doc/design/ui_system.md)。

GPU 设计已统一为两层入口、一条后端：`@shader` 内核与高层 `@gpu_dsl` tensor pipeline 共用 GPU 字节码、C++ SPIR-V 后端与 SDL GPU 运行时，见 [GPU 设计](doc/design/gpu.md)，尚未实现。

`mlc --aot` 的整程序静态编译设计见 [AOT 设计](doc/design/aot.md)：目标 AArch64 Linux，编译器只发射汇编并复用 GCC 工具链；包含 HIR/LIR、宏扩展指令选择、线性扫描寄存器分配、GC 共享库、写/读屏障与 stack oop map。首个 AArch64 标量子集切片已落地（`--aot=asm/obj/exe`，见 [aot/README.md](aot/README.md)），GC/完整语言面仍在开发。

小游戏使用的 pygame 风格 SDL3 接口见 [mugame 文档](doc/mugame.md)。

黑白棋示例已接入函数式 AlphaZero CPU/MUSA GPU 推理和 MCTS，支持后台加载权重、启动菜单选择设备和首次推理计时；随仓库提供的原始权重来自 [suragnair/alpha-zero-general](https://github.com/suragnair/alpha-zero-general)，具体来源、许可和运行方法见 [黑白棋示例](examples/mugame/README.md#othello--黑白棋)。摩尔线程 S5000 上已经有更优的黑白棋权重，等待开源。

跨任务隔离、普通结构与复合数据的深拷贝规则及实现建议见 [并发设计](doc/design/concurrency.md)；大型权重、GPU/resident 资源和 native 句柄的堆外存储与跨任务资源能力见 [堆外存储设计](doc/design/off_heap_memory.md)。

多线程编程接口与普通任务的运行时全局访问限制见 [任务接口草案](doc/design/task_api.md)。

## 当前支持的特性

- **语句结束符**: 每一行都以 `;` 结束
- **整数**: `42;`, `100;`
- **浮点数**: `1.5f;`, `2.0f;`
- **双精度浮点数**: `1.5;`, `2.0;`
- **字符串常量**: `"hello, world"`
- **原样字符串**: 三引号保留多行内容、缩进和反斜杠
- **Int 新写法**: `1_000`、`0xFF`、`0b1010_0101`
- **条件表达式**: `yes if condition else no`，只执行选中分支
- **字面量尾逗号**: `[1, 2,]`、`(1, "one",)`
- **布尔类型和值**: `Bool`、`true` 和 `false`
- **Unit 类型和值**: `Unit` 和 `unit`
- **内建 Tensor**: `Tensor[F32, 2, 3]`，支持 F32/F64/I64/BOOL、动态维度、view/clone，以及 F32/F64 的 CPU 矩阵乘法、激活和 SGD；数值后端独立为动态库 [libmulang_tensor.so](tensor/README.md)，见 [Tensor 设计](doc/design/tensor.md) 与 [示例](examples/tensor.ms)
- **手写数字识别示例**: 用 Mulang 和 Host Tensor 训练、评估及保存 MNIST 全连接网络（784 → 256 → Sigmoid → 10 → Softmax），见 [运行说明](examples/mnist/README.md)
- **内建数组类型**: `Array[Int]`
- **数组构造与索引**: `new Array[Int](10)`、`a[0]`、`a[0] = 1;`
- **Record 类型**: `record Point { x : Int, y : Int }`
- **Record 构造与字段访问**: `Point(x = 1, y = 2)`、`Point(1, 2)`、`p.x`
- **简单泛型 Record**: `record Box[T] { value : T }`
- **函数类型**: `Int -> Int -> Int`
- **类型别名**: `type Act = Int -> Int;`
- **简单泛型类型别名**: `type Act[T] = T -> T;`
- **变量声明**: `var a : Int = 1;`
- **延迟初始化变量**: `var a : Int; a = 1;`
- **只读变量声明**: `val d = 1;`
- **类型推导**: `var c = "hello";`、`id(1)`、`Box(1)`
- **赋值语句**: `a = a + 1;`
- **算术运算**: `1 + 2 * 3;`，支持括号
- **显式数值转换**: `cvtInt(x)`、`cvtFloat(x)`、`cvtDouble(x)`
- **打印语句**: `print(expr);`
- **注释**: 支持 `# ...` 行注释
- **控制流**: `if (cond) { ... } else { ... }`
- **循环**: `while (cond) { ... }`
- **比较运算**: 支持 `<`、`<=`、`>`、`>=`、`==` 和 `!=`
- **位运算**: 支持 `&`、`|`、`^`、`~`、`<<` 和 `>>`
- **函数返回**: `return expr;`
- **默认 Unit 返回值**: 不带 `return` 的函数默认返回 `unit`
- **函数调用表达式**: `print(add(1, 2));`
- **一等函数**: 函数可以赋值给变量，例如 `var sum_all : Int -> Int -> Int = sum;`
- **递归调用**: 支持如 `def fact(n : Int) : Int { ... fact(n - 1) ... }` 的自递归；递归函数必须声明返回类型
- **小游戏接口**: `mugame.display` / `mugame.draw` / `mugame.event` 等提供 pygame 风格的 SDL3 窗口、输入、绘制、图片、字体与帧率控制
- **二维物理**: `physics2d.*` 是用 Mulang 实现的 Box2D 风格刚体引擎，包含凸形状、接触/摩擦/恢复、关节、睡眠、查询与调试绘制
- **源码后缀**: Mulang 源文件使用 `.ms`

## 构建项目

### 拉取仓库

项目使用 `git submodule` 管理第三方依赖：

- `vm/third_party/SDL`：SDL3，用于 VM 图形扩展
- `vm/third_party/SDL_ttf`：SDL3 字体扩展

`vm/third_party/tomlplusplus` 使用直接纳入仓库的固定版本源码，供 Tau 解析 TOML，无需初始化 submodule。

首次拉取请使用：

```bash
git clone --recurse-submodules <repo-url>
cd mulang
```

如果已经拉过主仓库，再补拉 submodule：

```bash
git submodule update --init --recursive
```

后续更新主仓库后，记得同步更新 submodule：

```bash
git pull --recurse-submodules
git submodule update --init --recursive
```

### C++ 构建与运行

需要 CMake、支持 C++17 的编译器、POSIX 构建工具，以及用于 PyTorch ZIP 权重读写的 pkg-config / minizip 开发库。构建和执行不需要 Python；安装了 Python PyTorch 时可额外运行可选的权重互操作测试。

```bash
cmake -S vm -B build/vm -DMULANG_VM_ENABLE_SDL=OFF
cmake --build build/vm -j 4
bin/mlc examples/fact.ms
bin/mlc --check new_compiler/cli.ms
bin/mlc --write-bytecode /tmp/fact.mlgb examples/fact.ms
```

编译器只提供 VM 后端，必须提供 FILE 或 MODULE 输入；原 Python 后端及其 REPL 已退役。`MULANG_CLASSPATH` 设置模块搜索目录，例如：

```bash
MULANG_CLASSPATH=.:stdlib bin/mlc examples.fact
```

这条构建和编译路径不使用 Mulang 自举产物。`--frontend cpp` 可显式选择当前默认前端，暂不提供 `--frontend mulang` 回退。默认执行输入；`--check` 输出检查结果 JSON，`--write-bytecode` 写出 MLBC 文件。

导入依赖默认缓存为预编译 `.mlgb`，后续从字节码恢复类型 ID 并复用函数代码，省去依赖的重新解析、检查和代码生成。`MULANG_CACHE_TRACE=1` 查看命中，`--no-cache` 关闭自动缓存。也可显式构建和导入，无需依赖源码仍存在：

```bash
bin/mlc --build-library /tmp/tensor.mlgb std.tensor
bin/mlc --library /tmp/tensor.mlgb examples/tensor.ms
```

原自举构建与安装脚本仍保留，用于维护自举工具及安装包（会使用已有字节码种子）：

```bash
bootstrap/install.sh /path/to/prefix
/path/to/prefix/bin/mlc examples/fact.ms
```

安装目录包含 VM、native 库、标准库、C++ 编译器和保留的自举工具产物，不需要 OCaml 或源码仓库。`bin/mlc --help` 查看选项。

### 开发测试

```bash
bin/tau test
bin/tau test --test frontend
bin/tau test --test spec
bin/tau test --test backend --filter "primitive layout"
ctest --test-dir build/vm --output-on-failure
ctest --test-dir build/vm -R '^frontend-' --output-on-failure
```

`frontend-*` CTest 直接用 C++ 验证 parser、模块、类型检查和代码生成，并在 VM 中执行固定语言案例，不依赖自举测试驱动。`bin/tau test`、CTest 的 `tau-project` 和 `mulang-unit-*` 仍使用 Mulang 自举工具。测试不需要 Python；图形执行测试缺少 SDL native 扩展时跳过。测试覆盖及固定参考数据见 [doc/testing.md](doc/testing.md)。

### C++ 编译器

`frontend/` 包含 C++17 lexer / parser / linker / typechecker / bytecode codegen，checker 和 codegen 共用静态 AST Visitor。固定数据覆盖 parser 的 126 个案例（其中 1 个历史 Tuple 拒绝行为已修正）、checker 的 2001 个案例及模块的 99 个案例；codegen 另覆盖 243 个语言案例、14 个执行示例和 41 个模块编译案例。零参函数、tuple 解构、递归/字面量/通配模式、match 表达式、apply 协议、Tensor、Task 和自动微分均有 C++ 编译回归。

```bash
cmake --build build/vm --target mulang-frontend -j 4
build/vm/frontend/mulang-frontend --check examples/fact.ms
MULANG_CLASSPATH=.:stdlib build/vm/frontend/mulang-frontend --check examples/modules/app/main.ms
bin/mlc-cpp --check examples/tensor.ms
bin/mlc examples/fact.ms
ctest --test-dir build/vm -R '^frontend-' --output-on-failure
```

设计、CLI、AST/类型布局、Visitor、预编译库缓存、对拍范围与已知边界见 [frontend/README.md](frontend/README.md)。

自举脚本默认关闭可选的 SDL 扩展；需要 `ui.sdl` / `mugame.sdl` 图形扩展时，先初始化 SDL/SDL_ttf submodule，再显式启用：

```bash
MULANG_VM_ENABLE_SDL=ON bootstrap/build.sh
```

也可以只重新配置 VM：

```bash
cmake -S vm -B build/vm -DMULANG_VM_ENABLE_SDL=ON
cmake --build build/vm -j 4
```

## 图形与 RA 查看器

图形栈由两层组成：`ui.sdl` native 扩展（`vm/ext/ui_sdl.cpp`，窗口、渲染器、TTF 字体、事件与绘图原语、`save_screenshot` 截图）和 `stdlib/gui` 的 Mulang 库（`gui.display` / `gui.draw` / `gui.event` / `gui.time`，以及 `gui.render` / `gui.controls` / `gui.app` 的节点树与消息更新框架）。

`examples/gfx/ra_viewer.ms` 是 mtxas `mtxas-ra-trace-v1` 寄存器分配 trace 的原生查看器，对应 mtxas_tools/RA 的 HTML 版，基于 `gui.imgui` 构建：传输控制、步进 scrubber 和面板是普通 imgui 控件，时间线是自绘 canvas（左 gutter 为寄存器标签，右侧按 machine program point 展开），单步回放 linear-scan 事件的已提交 live range、当前 allocator 动作和 scan position。

```bash
MULANG_CLASSPATH=stdlib bin/mlc --write-bytecode /tmp/ra_viewer.mlgb examples/gfx/ra_viewer.ms
build/vm/mulang-vm /tmp/ra_viewer.mlgb path/to/trace.ra-trace.json
```

trace 路径依次取第一个程序参数、`RA_TRACE` 环境变量和内置示例 `examples/gfx/ra/predicate-spill.ra-trace.json`。交互：`←/→` 单步，`空格` 播放/暂停，`Home/End` 跳转，`+/-` 调速，`b` 切换 register bank，`f` 切换函数，拖动 step 滑块任意跳转，点击画布中的 allocation 选中 vreg，`Esc` 退出；窗口本身可拖动、折叠与滚动，最大化或调整外部窗口大小时内部窗口与时间线随之扩展（`ui.sdl` 的 `WindowResized` 事件 + `imgui.begin_host_window`）。

无头验证（CI / Xvfb）：`RA_VIEWER_FRAMES=N` 运行 N 帧后退出，`RA_VIEWER_STEP=N` 指定初始步，`RA_VIEWER_SCREENSHOT=path.png` 在退出前保存一帧 PNG。

JSON 解析由 `std.json` native 扩展（`vm/ext/std_json.cpp`）提供，接口与 `std.toml` 一致的 handle 式 API；单元测试见 `test/mulang/tests/stdlib_test.ms` 的 `json` 组。

### Immediate mode（gui.imgui）

`stdlib/gui/imgui.ms` 是 Dear ImGui 风格的 immediate mode 层：每帧由应用重建窗口内容，控件调用同时完成布局、命中测试和绘制命令收集；值经由调用方往返（传入→返回），交互状态按控件 id 跨帧持久。这是工具层路线，`gui.render` / `gui.app` 的保留式框架另行演进。与 Dear ImGui 的控件差距盘点及补齐次序见 [imgui 层设计](doc/design/imgui.md)。

```bash
MULANG_CLASSPATH=stdlib bin/mlc --write-bytecode /tmp/imgui_demo.mlgb examples/gfx/imgui_demo.ms
build/vm/mulang-vm /tmp/imgui_demo.mlgb
```

`examples/gfx/imgui_demo.ms` 演示可拖动/折叠/滚动/置顶的窗口、button、checkbox、slider（Int/Double）、drag、selectable、collapsing header、progress、plot_lines、child 滚动区、popup/modal/tooltip 弹层与 `input_text` 文本输入（依赖 `ui.sdl` 的 `EventTextInput`、剪贴板与 alpha 混合）。窗口带双轴可视滚动条。无头逻辑测试见 `test/mulang/tests/imgui_test.ms`（合成事件驱动，无需显示）；`IMGUI_DEMO_FRAMES` / `IMGUI_DEMO_SCREENSHOT` 支持 Xvfb 下的视觉验证。

## mugame 小游戏接口

`mugame` 是面向小游戏的 pygame 风格即时模式层：`display.set_mode` 打开窗口，`event.get` 取事件，`draw.*` 画图元，`screen.blit` 贴图，`display.flip` 提交，`time.Clock` 控制帧率。它建立在独立的 native 模块 `mugame.sdl` 上，不改动 `ui.sdl` / `gui.*` 的既有接口。

需要 SDL3 与 SDL_ttf submodule，并显式启用 SDL 扩展：

```bash
git submodule update --init --recursive
MULANG_VM_ENABLE_SDL=ON bootstrap/build.sh
```

运行示例（首次编译，之后直接复用缓存字节码）：

```bash
examples/mugame/run.sh snake
examples/mugame/run.sh bouncing_ball
examples/mugame/run.sh othello
```

也可以手动编译一次再运行：

```bash
MULANG_CLASSPATH=stdlib bin/mlc --write-bytecode /tmp/ball.mlgb examples/mugame/bouncing_ball.ms
build/vm/mulang-vm /tmp/ball.mlgb
```

`examples/mugame/bouncing_ball.ms` 展示窗口、输入、图形、字体、帧率和截图；`examples/mugame/snake.ms` 是一个带计分、暂停、重开和 Game Over 的完整小游戏；`examples/mugame/othello.ms` 是迁移到新版语法和 mugame 的人机黑白棋，支持合法落点提示、自动跳过和终局计分，见 [示例说明](examples/mugame/README.md)。无头运行可用：

```bash
SDL_VIDEODRIVER=dummy GAME_FRAMES=120 GAME_SCREENSHOT=/tmp/ball.png \
    build/vm/mulang-vm /tmp/ball.mlgb
```

模块、API、pygame 对照和当前边界见 [doc/mugame.md](doc/mugame.md)。编译或启动慢时可以用 `MULANG_DEBUG_TIMING=1` 打开分阶段打点（输出到 stderr）。`mugame` 单元测试通过 `bin/tau test --test mugame` 运行，native 扩展缺失时自动跳过。

## physics2d 二维物理

`physics2d` 是用 Mulang 实现的二维刚体物理库，提供 Box2D 风格的世界、刚体、fixture、凸多边形/圆、距离/旋转/滑动/焊接/鼠标关节、顺序冲量求解、睡眠、点/AABB/射线查询和 mugame 调试绘制。核心模块只依赖 `std.math`，不需要新增 C++ 物理扩展。

```mulang
import physics2d.body as body;
import physics2d.world as physics;

val world = physics.create(0.0, -10.0);
physics.add_box(world, body.static_kind(), 0.0, -0.5, 12.0, 0.5,
    physics.material(1.0, 0.7, 0.0));
val box = physics.add_box(world, body.dynamic_kind(), 0.0, 5.0, 0.5, 0.5,
    physics.material(1.0, 0.5, 0.1));

for (i in 0:180) {
    physics.step(world, 1.0 / 60.0);
}
print(physics.body_at(world, box).position.y);
```

交互示例包含金字塔堆叠、可拖拽刚体、跷跷板、铰接桥、滑轨和斜坡：

```bash
MULANG_VM_ENABLE_SDL=ON bootstrap/build.sh
examples/physics2d/run.sh
```

无头验证：

```bash
SDL_VIDEODRIVER=dummy GAME_FRAMES=180 GAME_SCREENSHOT=/tmp/physics2d.png \
    examples/physics2d/run.sh
```

录制演示视频（脚本化交互 + ffmpeg）：

```bash
examples/physics2d/record.sh physics2d.mp4 10 60
```

模块划分、完整 API、与 Box2D 的对照、求解器细节、性能建议和边界见 [physics2d 文档](doc/physics2d.md)。单元测试：

```bash
bin/tau test --test physics2d
```

## matfig 矩阵乘示意图

`examples/tau/matfig` 是用 Mulang + `gui.imgui` 编写的绘图小工具：调节矩阵形状与高亮行列、播放内积 k 扫描动画，画布绘制 C = A × B 示意图并可导出独立 MetaPost 源码（画布与导出共享同一套几何与高亮判定）。

```bash
bin/tau run --manifest-path examples/tau/matfig/tau.toml
```

说明见 [examples/tau/matfig/README.md](examples/tau/matfig/README.md)。

## Tau 项目工具

Tau 使用 `tau.toml` 描述 Mulang 项目，项目逻辑由 Mulang 实现，TOML 解析复用 C++ toml++。正常构建和运行不需要 OCaml 或 Python：

```bash
bootstrap/build.sh
bin/tau new /tmp/hello
bin/tau run --manifest-path /tmp/hello/tau.toml
bin/tau run --manifest-path examples/tau/hello/tau.toml
bin/tau test --manifest-path examples/tau/hello/tau.toml
```

支持 `new/init/build/run/check/test/clean`、多个 binary 目标和本地路径依赖。产物位于项目的 `build/tau/`，当前采用 VM 后端及完整目标重建。安装脚本同时安装 Tau。配置、模块边界及验证说明见 [tau/README.md](tau/README.md)。

`std.test` 提供命名用例、分组、类型化断言和独立进程执行。在仓库根目录运行迁移后的 Mulang 单元测试：

```bash
bin/tau test
bin/tau test --test stdlib
bin/tau test --test compiler --filter "syntax error"
```

测试框架和测试迁移说明见 [doc/testing.md](doc/testing.md)。

## 项目结构

```text
new_parser/       # Mulang lexer、parser、模块链接和类型检查
new_compiler/     # Mulang VM 代码生成、字节码编码与 CLI
frontend/         # C++ lexer、parser、链接器、类型检查器与字节码生成器
aot/              # AArch64 AOT 首切片：汇编发射、线性扫描、GCC/G++ 驱动
bootstrap/        # 字节码种子、无 OCaml 构建和安装脚本
bin/mlc           # 独立 Mulang 编译器启动入口
bin/tau           # Tau 项目工具启动入口
tau/              # Mulang 实现的 Tau 配置、依赖与构建流程
vm/               # C++ VM、GC、native 扩展与测试
gc/               # 抽取中的 GC 共享库（空间/BOT/卡表/Parallel Copy worker）
stdlib/           # Mulang 标准库（含 std、ui、gui、mugame、physics2d）
```

## 开发计划

### Phase 1: 基础
- [x] 整数和算术运算
- [x] print 语句

### Phase 2: 控制流
- [x] if/then/else
- [x] 布尔值和比较运算

### Phase 3: 函数
- [x] 函数定义
- [x] 函数调用
- [x] 递归

### Phase 4: 类型系统
- [x] 类型注解
- [x] 类型检查

### Phase 5: 高级特性
- [x] 内建数组
- [x] 列表
- [x] 模式匹配
- [ ] let/in 表达式

## 许可证

MIT
