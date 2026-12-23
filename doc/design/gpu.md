# Mulang GPU 设计：@shader 内核、GPU 字节码、SPIR-V 后端、SDL GPU 运行与高层 GPU DSL

状态：设计草案，尚未实现。本文讨论语法、编译链路、运行时边界和高层 DSL，不表示这些能力已经进入语言规范或已有实现。

本文统一并取代两组已删除的历史文档，其结论已按下表裁决并入本文：

- 早期版本（2026-04）：gpu_dsl.md、gpu_dsl_ir.md、gpu_dsl_spirv.md、gpu_dsl_examples.md（GPU DSL 语言、四层 IR 与早期 SPIR-V 后端方案）。该版本写作时还没有独立 GPU 字节码的决议，设想的实现载体是已退休的 OCaml 编译器，运行时假设原生 Vulkan，资源 ABI 采用 push constants。
- 近期版本（2026-10）：spirv_shader.md（@shader 注解、GPU 字节码与 C++ SPIR-V 后端、SDL GPU 运行设计，含 Vulkan 版本策略）。该版本确定了现行架构，但只覆盖底层 `@shader` 内核，对高层 DSL 只做了分工说明。

两组文档的分歧已在本文第 2 节逐条重新裁决；裁决的总原则是：**近期版本的架构决议（GPU 字节码接口、C++ 后端、SDL_GPU 运行时）优先，早期版本中不与架构冲突的内容（Stage/Pipeline 语义、四层 IR、调度哲学）整体保留，并把它原先直连 SPIR-V 的终点改接到 GPU 字节码接口上。**

关联文档：[Tensor 规范](tensor.md)、[数据类型规范](data_types.md)、[外部 Native 模块](../external_native_module.md)、[SDL 集成](../sdl_integration.md)、[前端说明](../../new_parser/README.md)。

## 1. 结论：两层入口、一条后端

Mulang 的 GPU 能力分两层入口，共用同一条后端链路：

```text
高层入口：@gpu_dsl 文件（tensor pipeline）
  -> Pipeline IR -> Stage Tensor IR -> TargetSchedule IR -> Lower IR
  -> 每个 stage 实例生成 @shader 源（或直接生成 GPU 字节码）
底层入口：@shader 文件（单 kernel 源）
  -> 共用 lexer / parser / typechecker（带注解 AST）
两路汇合：
  -> GPU 目标合法性检查 + GPU 字节码生成器
  -> GPU 专用字节码 .mgbc
  -> C++ 字节码验证 / SPIR-V lowering / emitter（mulang-spirv）
  -> foo.spv + foo.spv.json 清单

宿主 .ms
  -> 普通 Mulang 编译器 / VM（CPU 字节码 .mlgb）
  -> extern gpu.sdl
  -> SDL_GPU（强制 vulkan 驱动）
  -> Vulkan device / pipeline / buffer / texture / dispatch
```

- `@gpu_dsl` 负责张量语义、调度和 pipeline 组合；`@shader` 负责单 kernel 的标量/向量/`Tensor` 参数语义。
- 两者共享 GPU 字节码接口、C++ SPIR-V 后端、SDL_GPU 运行时和清单格式；直接生成字节码的 DSL 同样必须通过原生验证器。
- 先用手写 `@shader` 打通编译与运行，再让 `@gpu_dsl` 生成 `@shader`。这样第一版范围可控，也不会把高层 DSL 的未决问题（tile、schedule、shape 多态）拖进 SPIR-V 后端。

架构决定与首版建议如下：

| 议题 | 建议 |
|---|---|
| 注解范围 | 只保留 `@shader` / `@compute` / `@workgroup_size` 等入口元数据；Vulkan 数据不再要求注解，由 entry 参数自动映射 |
| shader 前端 | 共用 lexer / parser / typechecker；增加 GPU 目标合法性检查，分别实现 CPU/GPU 字节码生成器 |
| GPU 字节码 | 新的带类型、带资源和结构化控制流信息的字节码；暂用 `.mgbc` 后缀，独立于 `.mlgb` |
| 字节码扩展路线 | 首版只实现标量/向量子集；以格式版本化为机制，在 `@gpu_dsl` 落地前扩展 Workgroup 存储分配、barrier 等指令族，subgroup / 协作矩阵 / async copy 维持显式失败 |
| SPIR-V 生成 | C++ 后端读取 GPU 字节码，验证、lower 并直接发射 SPIR-V 和清单；不重复解析源码或做语言类型推导 |
| SPIR-V 版本 | 第一版固定 SPIR-V 1.0，匹配 SDL_GPU 默认 Vulkan 1.0；SDL 3.4+ 可 opt-in 1.1+，但默认不升级 |
| 首版阶段 | compute-only；图形管线与高层 DSL 放到后续阶段 |
| 运行时 | 新增 `gpu.sdl` native 扩展，基于 SDL_GPU，强制 `"vulkan"` 驱动；不使用原生 Vulkan runtime |
| 数据接口 | `@shader` entry 的 `Tensor` / `var Tensor` / `record` / 标量参数就是资源接口；不提供 `@uniform` / `@storage_buffer` / `@readonly` / `@readwrite` |
| 资源 ABI | 参数自动映射到 SDL_GPU 绑定顺序；无 push constant，小常量走 uniform buffer 与 `SDL_PushGPUComputeUniformData` |
| 产物 | kernel 级 `.spv` + `.spv.json`；可独立导出 `.mgbc`；pipeline 编排信息进清单，单文件容器后续再做；不引入 `.mgpuo` |
| DSL 语义 | `Stage[In, Out]` / `Pipeline[In, Out]` 一等图节点类型；`>>` 是 pipeline 构造器，`|>` 是 stage 内算子流 |
| 调度哲学 | 显式调度即 target-specific；严格验证、明确失败、不静默降级 |

## 2. 分歧裁决记录

早期版本与近期版本的主要分歧及重新决策如下。后续实现与修订以本表为准。

| # | 议题 | 早期版本 | 近期版本 | 裁决 |
|---|---|---|---|---|
| 1 | 编译链路终点 | 四层 IR 在编译器内部直接做 SPIR-V codegen | 共享前端 → `.mgbc` → C++ 后端 → SPIR-V | 采纳近期版本：GPU 字节码是前后端之间唯一跨语言接口；四层 IR 的 Lower IR 输出目标从 SPIR-V 改为 GPU 字节码 |
| 2 | 实现载体 | OCaml 模块 `compiler/gpu_*.ml`、`spirv_backend.ml` | Mulang 自举 `new_compiler/shader/*.ms` + C++ `spirv/` 工具 | 采纳近期版本；OCaml 编译器已退休，DSL 层未来落在 `new_compiler/gpu/` |
| 3 | 运行时 | 原生 Vulkan runtime（artifact loader / pipeline instantiator / binder / executor） | SDL_GPU 扩展 `gpu.sdl`，强制 vulkan 驱动 | 采纳近期版本；早期"runtime 四职责"由 `gpu.sdl` + 清单驱动绑定承担 |
| 4 | 资源 ABI | descriptor set 0 = storage buffers；push constants；specialization constants | SDL_GPU 绑定顺序（compute：set 0 只读、set 1 读写、set 2 uniform）；无 push constant | 采纳近期版本；早期 push-constant 承载的小元数据改走 uniform buffer；spec constant 延后到高层 DSL 阶段 |
| 5 | dtype 基线 | I32/U32/F32 baseline；F16/I64/U64 feature-gated；BF16 非 baseline | SPIR-V 1.0、I32/Float/Bool/向量/Buffer；不启用 Int64/Float64/16-bit storage/subgroup | 合并：首版基线一致；F16、16-bit storage、subgroup 归入 Vulkan 1.1+ opt-in 路线（第 7.1.1 节）；BF16 仍非 GPU 基线（宿主侧 dtype 不受影响） |
| 6 | 产物模型 | 每 stage `.spv` + 模块级 `.mgpuo`（内嵌 SPIR-V blobs + manifest） | `.spv` + `.spv.json`；可选 `.mgbc`；未来单文件容器 | 不引入 `.mgpuo`：kernel 级产物为 `.spv` + 清单；pipeline 编排进清单扩展与未来单文件容器（第 15 节 M6） |
| 7 | SPIR-V 版本 | 未固定 | SPIR-V 1.0 / Vulkan 1.0；3.4+ 可显式 opt-in 1.1+ | 采纳近期版本（含 Vulkan 版本策略一节） |
| 8 | target 词表 | `cuda` / `metal` / `npu` / `vulkan` | 第一版只有 `vulkan` | target 词表保留多目标命名，SPIR-V 路径首版只实现 `vulkan`；其它 target 的调度函数在该路径上显式报不支持 |
| 9 | 调度原语 | SetWarp / Tensorize / AsyncCopy feature-gated；Workgroup / Barrier 属核心 | GPU 字节码首版指令集没有 workgroup / barrier / subgroup | GPU 字节码以版本化扩展预留这些指令族；`@gpu_dsl` 落地前先实现 Workgroup 分配与 barrier；subgroup / 协作矩阵 / async copy 维持显式失败，不静默降级 |
| 10 | 首个 demo | compute 画三角形（向图像 buffer 写三角形） | plasma compute + blit | plasma 为 M3 可视 demo；compute 三角形保留为无头 compute 测试样例（覆盖 storage buffer、dispatch、workgroup、uniform 关键路径） |
| 11 | shape 处理 | 高层保留符号 shape，codegen 前单态化 | `@shader` 首版无泛型 | 单态化机制保留在 DSL 层（第 12.1 节）；`@shader` 首版无泛型，两者一致 |
| 12 | 验证链路 | 四层：DSL 语义 / TargetSchedule / SPIR-V 结构 / Vulkan target | 前端检查 + C++ 字节码验证 + `spirv-val` | 映射到新架构（第 14 节）：语义与调度验证在前端，字节码验证在 C++ 验证器，SPIR-V 结构验证用 `spirv-val`；显式失败原则贯穿全链 |
| 13 | dtype 拼写 | 示例用 `FP32` / `F16` / `BF16` 等 | 未涉及 | 示例统一改为现行 enum case 拼写（`F32` / `F16` / `BF16`，见 [数据类型规范第 10 节](data_types.md)） |
| 14 | @shader 数据接口 | 顶层 `@uniform` / `@storage_buffer` 资源注解 | entry 参数 + 注解式全局资源 | 采纳参数自动映射：`Tensor` / `var Tensor` / `record` / 标量即接口；删除必选资源注解；entry 仍用 `@compute` / `@workgroup_size` |

2026-11-01 追加裁决（第 14 项）：`@shader` 的 Vulkan 数据不再通过 `@uniform` / `@storage_buffer` / `@readonly` / `@readwrite` 标注。entry 函数参数就是资源接口；`Tensor` 映射 storage buffer，`var Tensor` 映射读写 storage buffer，`record` / 标量 / 向量打包进 uniform block。绑定顺序、set/binding、layout 和 host 侧编组全部由编译器与清单生成。第 4.4 节按此重写；第 13 节把 Tensor 参数 ABI 扩展为 `@shader` 与 DSL stage 共用。

## 3. 现状与约束

### 3.1 语言与编译器

- 当前 lexer 没有 `@` token；`#` 到行尾是注释，块注释是 `(* ... *)`。
- parser 只处理声明、语句和类型注解，没有声明注解（attribute）语法。
- `mlc` 目前只有 VM 后端，输出 bytecode 或执行 `--check`；没有 `--emit spirv` 一类的目标选择。
- 编译器由 Mulang 自举，构建过程从仓库中的 bytecode 种子开始，连续生成两轮并比较字节。共享前端与两种字节码生成器继续使用 Mulang；C++ SPIR-V 后端作为可选原生编译工具构建，普通 CPU 自举不依赖它。
- `Tensor[DType, M : Int, N : Int]` 形状化类型与 enum case dtype（`F32` / `BF16` / `I64` 等）已在语言中确定，为高层 DSL 提供了宿主类型基础。

### 3.2 SDL 与 native 扩展

- 仓库已 vendor SDL3 与 SDL_ttf；`ui.sdl` / `mugame.sdl` 是现有的 SDL native 扩展。
- `vm/CMakeLists.txt` 当前显式关闭 `SDL_GPU`、`SDL_VULKAN`。要使用 SDL_GPU 的 Vulkan 后端，需要打开这两个选项。
- 外部扩展 ABI（`vm/include/mulang_vm/external_abi.h`）支持 Unit、Bool、I64、F64、String 和受约束的 Tensor 参数（`MLG_EXT_TENSOR` / `MLG_EXT_MUT_TENSOR`）。本文 SDL 扩展使用标量、String、`Int` 句柄和 Tensor 参数；Tensor 描述符只在调用期间借用，扩展负责 upload/download，不把宿主指针留在 VM 堆。`MLGTensorView` 当前只描述 host 内存，设备常驻数据另有 resident view。
- String 在外部 ABI 中按 `(data, length)` 传递，VM 侧使用 `std::string` 保存，因此可以承载 NUL 字节和二进制数据。`std.fs.read_text` / `write_text` 也按二进制方式读写。
- 扩展不支持 GC finalizer，资源需要显式销毁；这与现有 SDL 扩展的生命周期约定一致。

### 3.3 共享前端与后端分界

名字解析、类型推导、函数签名检查以及已支持的泛型和运算符解析复用现有 typechecker。GPU 的 `Tensor` 参数、向量和内建函数通过明确的声明及类型规则接入共享前端，不再维护一套平行的 shader 类型推导器。GPU 目标检查在共享检查结果上判断哪些构造可以进入 GPU 路线。

现有 VM 字节码的寄存器存放对象引用，带有 GC、闭包、动态方法调用和数组等执行语义；其跳转也没有保留 GPU 所需的结构化控制流描述。因此 CPU 和 GPU 在字节码生成时分开，各自定义格式和执行约定。共享 typechecker 不要求 GPU 支持全部 Mulang 特性，也不要求先重构 CPU codegen 或引入 CPU/GPU 通用 IR。

数值位宽、引用别名和可变状态必须有明确规则。例如，现有 `Int` 的 64 位语义不能在 GPU emitter 中悄悄改为 32 位。第 5 节以拟新增的固定宽度 `I32` 说明首版 GPU 类型；具体类型拼写仍是待定项。

## 4. 注解语法（两层共用）

### 4.1 词法与文法

新增 `@` 为单字符 token。注解只允许出现在声明之前：

```text
annotation      ::= "@" ID [ "(" [ arg { "," arg } ] ")" ]
arg             ::= [ ID "=" ] value
value           ::= INT | STRING | "true" | "false" | ID
```

约束：

- 不支持参数尾逗号，与现有调用语法一致。
- 注解参数只能是字面量，不允许表达式、变量或函数调用。
- 同一位置可以有多个注解，按源码顺序保存。
- 注解名不是关键字，可以与普通标识符同名；只有出现在 `@` 后面才按注解解析。

选择 `@` 而不是 `#!spirv` 一类注释 pragma 的理由：

- `#` 已经是行注释，pragma 需要在 lexer 之前做特殊扫描，错误定位和工具支持都更差。
- 声明级信息（entry、workgroup、资源绑定、stage / target / schedule）需要附着到具体声明；注释 pragma 很难稳定地表达“下一条声明”的归属。
- `@name(args)` 的参数可以做类型和范围检查，未来也能复用于其他元数据。
- `@` 当前不是合法 token，不会与现有代码冲突。

同一套注解文法同时服务 `@shader`（第 5—11 节）与未来的 `@gpu_dsl` / `@model` / `@stage` / `@pipeline` / `@target` / `@schedule_for`（第 12 节）。第一版只开放 `@shader` 白名单，避免语义不清的注解扩散。

### 4.2 文件级 `@shader`

```mulang
@shader(target = "vulkan")
module plasma;
```

语义：

- 该文件进入 shader 模式；`@shader` 必须直接修饰 `module` 声明，并且一个文件最多一个。
- 第一版 `target` 只接受 `"vulkan"`；省略时默认 `"vulkan"`。
- shader 文件不允许 `import` / `from ... import`；需要的内建能力由 shader 方言直接提供。
- `module` 只作为模块名和产物名，不参与普通模块链接。
- 第一版固定 SPIR-V 1.0。暂不提供 `spv = "1.3"` 参数，避免把 SPIR-V 版本选择过早暴露给用户。

### 4.3 entry 注解

```mulang
@compute
@workgroup_size(8, 8, 1)
def main() { ... }
```

- `@compute` / `@vertex` / `@fragment` 标记 entry；第一版只实现 `@compute`，另外两个先保留语法并明确报“尚未支持”。
- 一个 shader 文件第一版只允许一个 entry，避免多 entry 的产物命名、清单和 pipeline ABI 复杂化。
- compute entry 必须返回 `Unit`；vertex entry 返回输出 record，fragment entry 返回颜色向量或输出 record（见 4.5）。compute entry 的参数就是资源接口：`Tensor` 映射为只读 storage buffer，`var Tensor` 映射为读写 storage buffer，`record` / 标量 / 向量打包进 uniform block；不再用 `@uniform` / `@storage_buffer` 声明全局资源。
- compute entry 参数只允许 `Tensor`、record、标量/向量；`var` 只用于 Tensor 输出；`Tensor` 不能嵌套在 record 里，也不能在 shader 内构造或返回。参数数量、dtype 和静态 shape 在编译期确定；动态维度走 metadata uniform。图形 entry 的参数/返回值是顶点/片元接口，规则见 4.5。
- `@workgroup_size(x, y, z)` 只用于 compute entry，三个参数必须是正整数字面量，且满足 Vulkan 的 workgroup 限制（每维不超过 1024，总数不超过 1024）；缺省时报错，不猜默认值。
- entry 名默认使用函数名；SPIR-V 的 `OpEntryPoint` 和 SDL_GPU 的 `entrypoint` 字符串使用同一个名字。

stage 与 SPIR-V execution model 对应：

| 注解 | SPIR-V execution model | 说明 |
|---|---|---|
| `@compute` | `GLCompute` | compute shader；必须配 `@workgroup_size` |
| `@vertex` | `Vertex` | 顶点 shader；输入按参数顺序、输出按返回 record 字段顺序 |
| `@fragment` | `Fragment` | 像素 shader；Vulkan 术语是 fragment；输出按返回 record 字段顺序 |
| `@geometry` / `@mesh` / `@task` | 后续 | 第一版不实现 |

- `@compute` 表示“这是一个 compute shader entry”，等价于 GLSL 的 compute `main` / WGSL 的 `@compute`，不是通用的“计算函数”标记。
- “pixel shader”在 Vulkan/SPIR-V 中叫 fragment shader，统一写 `@fragment`；如果团队更习惯 `@pixel`，可以在注解层做别名，但产物、清单和文档使用 `fragment`。
- `@workgroup_size` 仅用于 compute；`@vertex` / `@fragment` 出现它是错误。vertex/fragment 的输入/输出 location 由参数和返回 record 字段顺序推断，不使用数据注解。
- 第一版一个文件一个 entry。图形管线用两个文件分别编译，例如 `triangle.vert.ms` + `triangle.frag.ms`，pipeline 清单引用两个 `.spv`；以后允许多 entry 时，同一个 module 可以有多个 stage 函数，宿主用不同 `entrypoint` 字符串创建 shader。
- `@stage` 这个名字已经被高层 `@gpu_dsl` 的 stage 构造器占用，因此底层 shader stage 用 `@compute` / `@vertex` / `@fragment`，避免语义冲突。

### 4.4 资源参数自动映射（取代资源注解）

数据不再写成顶层带注解的 `var`，而是 entry 函数的普通参数：

```mulang
@shader(target = "vulkan")
module plasma;

record Params {
    width : I32,
    height : I32,
    time : Float,
}

@compute
@workgroup_size(8, 8, 1)
def main(var pixels : Tensor[F32, 540, 960, 4], params : Params) {
    val id = builtin.global_invocation_id();
    ...
    pixels.set(y, x, 0, v);
}
```

映射规则：

| entry 参数 | Vulkan 资源 | 说明 |
|---|---|---|
| `Tensor[DType, ...]` | storage buffer，只读 | 没有 `var`；映射到 compute set 0 |
| `var Tensor[DType, ...]` | storage buffer，读写 | 复用 Mulang 的 `var` 参数；映射到 compute set 1 |
| `record`（小、只读） | uniform block | std140；按值；和标量一起打包 |
| 标量 / 向量 | uniform block | 按参数顺序打包；不单独占 binding |
| 大 record / 含 Tensor 的 record | 暂不支持 | 第一版拒绝；后续用多个 Tensor 参数或 storage record |
| `Texture2D` / `Sampler`（后续） | texture / sampler | 由类型决定，不用注解 |

- 绑定顺序：`Tensor` 参数按源码顺序分配。只读 Tensor 走 set 0 binding 0..n-1；`var` Tensor 走 set 1 binding 0..n-1。uniform block 固定 set 2 binding 0。用户不写 slot。
- `var` 在 shader entry 中只作为“可写资源”标记，沿用 Mulang 的参数修饰语法，不引入引用传递；helper 的 `var Tensor` 表示允许写入该借用视图，调用者的绑定语义不变。
- `record` / 标量 / 向量统一进入一个合成 uniform block，字段按源码顺序、std140 布局；没有这类参数时没有 uniform buffer。
- `Tensor` 的 dtype、rank、静态 shape 进入资源描述；动态维度进入 metadata（uniform block）；stride/offset 由宿主 Tensor view 提供并校验。
- 不允许顶层资源 `var`，也不要求 `@uniform` / `@storage_buffer` / `@readonly` / `@readwrite` / `@group` / `@binding`。这些名字从第一版 shader 方言中移除，避免用户手工维护 ABI。
- `@compute` / `@workgroup_size` 仍属于 entry 元数据，不是数据注解；后续可以再讨论是否改成 `val workgroup_size` 或命名约定。
- 如果将来需要显式 binding、shared memory、texture slot 等高级控制，再以独立的 low-level 形式加入；第一版不提供。

自动映射的边界：

- 同一个 `Tensor` 作为多个参数时，运行时检测别名；读写别名默认拒绝，避免同一 dispatch 内的未定义顺序。
- 只读 Tensor 在 shader 中调用 `.set` 是编译错误；`var Tensor` 未写入也可以，运行时仍按读写参数上传/下载（第一版保守处理）。
- `Tensor` 不能在 shader 内 `new`、返回、存入 record 或转成 `Array`；它只是资源视图。
- `Tensor` 参数的元素类型必须落在 GPU dtype 基线内（第 8 节）；首版建议先只开放 `F32`，`I64` / `BF16` 显式拒绝或由宿主转换，不静默截断。
- 非连续 Tensor：第一版要求连续，或由运行时 repack；`strides` / `offset` 必须与清单一致。

### 4.5 图形阶段：继续减少数据注解

图形管线也沿用“参数即接口”的原则，优先靠类型和顺序推断，而不是给每个数据加注解：

```mulang
@vertex
def vs_main(position : Vec3, color : Vec3) : VsOut {
    ...
}

record VsOut {
    position : Vec4,   # 约定：BuiltIn Position
    color : Vec3,      # Location 0
}

@fragment
def fs_main(color : Vec3) : Vec4 { ... }   # 输出 Location 0
```

计划规则：

- 顶点输入 location 按 entry 参数顺序分配；fragment 输入 location 按参数顺序分配；vertex/fragment 输出 location 按返回 record 字段顺序分配。
- vertex 返回 record 的 `position : Vec4` 是保留字段，映射 `BuiltIn Position`；其他字段按顺序分配 Location。如果不想依赖保留字段名，后续可以用 `BuiltInPosition` 类型或可选 `@builtin(position)`。
- fragment 返回 `Vec4` 时直接是 Location 0；返回 record 时按字段顺序分配 Location。`gl_FragCoord` 等输入 builtin 通过 `builtin.frag_coord()` 读取。
- compute builtin（`global_invocation_id` 等）和 fragment 输入 builtin 通过 `builtin.*` 内建函数读取；`gl_Position` 是 vertex 输出，不是读取函数。
- 纹理和采样器由类型区分（`Texture2D` / `Sampler`），不写 `@texture` / `@sampler`。
- 只有无法从类型和顺序推断的插值模式保留可选注解（如 `@flat` / `@interpolate(...)`）；第一版不实现，后续按需加入。
- 如果以后需要显式 location 覆盖（与外部 mesh/材质 ABI 对齐），再增加可选 `@location(n)`，不作为默认写法。

这些参数/字段注解需要 parser 扩展；第一版不实现，但设计上不再把“每个资源都要标注”作为前提。

### 4.6 AST 影响

建议新增：

```text
SAnnotated
  children[0] = List[Annotation]
  children[1] = 被修饰的声明

Annotation
  text = 注解名
  children[0] = List[AnnArg]

AnnArg
  text = 参数名（位置参数为空串）
  children[0] = 字面量节点
```

处理方式：

- parser 在 `statement()` 入口遇到 `@` 时解析注解列表，再解析后面的声明，最后包成 `SAnnotated`。
- linker、typechecker、codegen 在顶层声明循环中统一拆开 `SAnnotated`，普通文件里遇到已知 GPU 注解直接报错；后续若要支持通用注解，再扩展白名单。
- 共享前端保留 `Annotation` 元数据并检查声明类型，GPU 目标检查消费文件 / entry 注解与参数资源映射；CPU 路径拒绝不适用的 shader 注解。
- `@shader` 识别发生在 `mlc` 的入口路由阶段：先 parse 一次，扫描顶层 `SAnnotated`，选择目标配置。两条路线均经过共享 typechecker；shader 首版禁止 import，因此不做宿主模块链接。

位置信息需要单独处理：当前 `Node` 只有 `tag` / `text` / `children`，没有行列。建议在 `ParseResult` 增加一个可选的 `spans` 侧表（节点索引 -> 行列），parser 在创建注解节点和顶层声明时登记；普通编译路径和 AST JSON 忽略该表，避免改动现有 cache / golden。GPU 诊断从侧表取位置。若以后所有诊断都需要位置，再把 span 并入 `Node`。

### 4.7 错误规则

| 情况 | 结果 |
|---|---|
| 普通文件出现 `@shader` 以外的注解 | 编译错误：注解只允许用于 `@shader` 文件 |
| `@shader` 不在 `module` 前 | 编译错误 |
| 同一文件多个 `@shader` | 编译错误 |
| shader 文件出现 `import` / `from` | 编译错误 |
| 未知注解 | shader 编译错误，列出可用注解 |
| 注解重复（同一常量键） | 编译错误 |
| 注解参数个数或类型不符 | 编译错误，带行列 |
| entry 参数类型不是 `Tensor` / record / 标量 / 向量 | 编译错误 |
| `var` 用在非 Tensor 参数 | 编译错误 |
| `Tensor` 嵌套在 record、返回或被 `new` | 编译错误 |
| 只读 `Tensor` 被写入 | 编译错误 |
| `Tensor` dtype / rank / 静态 shape 不合法 | 编译错误 |
| record 含不支持字段或含 `Tensor` | 编译错误 |
| 同一 `Tensor` 参数读写别名冲突 | 启动期错误 |
| entry 数量不为 1 | 编译错误 |
| `@workgroup_size` 越界 | 编译错误 |

## 5. Shader 方言（底层 kernel 源）

### 5.1 类型

第一版建议支持：

| Mulang 写法 | SPIR-V 类型 | 说明 |
|---|---|---|
| `I32`（拟新增） | `OpTypeInt 32 1` | 固定宽度 i32；由共享 typechecker 识别 |
| `Float` | `OpTypeFloat 32` | f32 |
| `Bool` | `OpTypeBool` | 条件与逻辑 |
| `Vec2` / `Vec3` / `Vec4` | `OpTypeVector f32 N` | f32 向量 |
| `IVec2` / `IVec3` / `IVec4` | `OpTypeVector i32 N` | i32 向量 |
| `UVec2` / `UVec3` / `UVec4` | `OpTypeVector u32 N` | u32 向量，第二阶段 |
| `Mat2` / `Mat3` / `Mat4` | `OpTypeMatrix` | 第二阶段 |
| `Tensor[DType, ...]`（entry 参数） | storage buffer + metadata | 资源视图；只读或 `var` 读写；不是普通 shader 值 |
| `Buffer[T]`（内部/低层） | `BufferBlock` + runtime array | lowering 内部类型；首版用户写 `Tensor` |
| `record` | `OpTypeStruct` | 只允许 shader 类型字段；首版作 uniform block，storage record 第二阶段 |
| `Unit` | `OpTypeVoid` | 仅作返回类型 |

明确不支持：

- 现有 `Int` 的运行期 64 位运算：首版 GPU 不启用 Int64 capability；常量必须经显式或上下文确定的 I32 检查并验证范围。
- `Double`：需要 Float64 capability，第一版不引入。
- `String`、`print`、`Array[T]`、`Tuple`、`data` / `enum`、trait、闭包、lambda。
- 泛型函数、泛型 record、trait 方法、运算符重载。
- 运行期堆分配、模块导入、递归。
- `match`（第一版不实现；需要时用 if/else 链）。

`Buffer[T]` 与普通 `Array[T]` 是两种东西：前者是 GPU storage buffer 的内部视图，没有宿主堆对象，也没有越界检查；后者是 VM 的 GC 数组，在 shader 模式中禁止。`Tensor[DType, ...]` 是 entry 参数层的资源类型：它把数据平面（storage buffer）和 shape/stride metadata 组合在一起，用户写 `Tensor`，lowering 后变成 `Buffer` + metadata。

`Tensor` 在 shader 中只作为 entry 参数或 helper 的借用参数存在，不是可以自由构造的值：不能 `new`、不能作为返回值、不能存进 record，也不能从 `Tensor` 取出 `Array`。读取/写入用 `.get(indices...)` / `.set(indices..., value)`；只读参数禁止 `.set`，`var` 参数允许。`Tensor` 的 dtype、rank 和静态 shape 由类型携带；运行期动态维度从 metadata block 读取。

为什么首版用 `Tensor` 而不是 `Array[T]` 作为 GPU buffer：`Array[T]` 是 GC 堆对象，外部 ABI 没有数组视图；直接传指针会绕过 GC、长度和元素类型校验。`Tensor` 已经有 `MLG_EXT_TENSOR` / `MLG_EXT_MUT_TENSOR` 视图，自带 dtype/shape/stride，和 Vulkan buffer 的映射最直接。后续若要把连续 `Array` 也当 buffer，需要新增 ABI 标签和固定/复制协议，不混进首版。

`I32`、向量、`Buffer` 与对应数值转换目前是拟新增能力，应接入共享类型系统，不能只在 C++ emitter 中按名字替换。整数字面量在 I32 上下文中需检查范围；无上下文的字面量推导与显式构造/转换写法须在实现固定宽度类型时确定。下文示例均依赖这项前端扩展。

GPU 首版只接受能够按值表达的 record 使用，不携带 VM 对象身份。涉及 record 别名的字段原地修改等共享可变语义须由 GPU 目标检查拒绝；后续支持时必须先定义存储空间和别名规则，不能用值复制改变源码可观察行为。

Bool 不作为宿主可见的裸 buffer 元素：内部计算可保留 `Bool`，接口 / storage buffer 上若必须传递布尔数组，约定按 i32/u32 编码。

### 5.2 表达式与语句

允许：

- 字面量：经范围和上下文类型检查的 I32 整数、`Float`、`Bool`。
- 变量、参数、局部 `val` / `var`、赋值。
- 文件顶层 `val` 可以声明编译期常量，初始值必须是字面量或常量表达式；顶层 `var` 不允许，资源只来自 entry 参数。
- 算术、比较、逻辑、位运算、一元负号/取反。
- 字段访问：record 字段、向量 `.x` / `.y` / `.z` / `.w`。
- `Tensor` 参数用 `.get(indices...)` / `.set(indices..., value)`；只读 Tensor 禁止 `.set`。`Buffer[T][i]` 只出现在 lowering 后的内部 IR，不作为用户首版语法。
- 函数调用：同文件内非递归的普通函数；`Tensor` / `record` / 标量都可以作为参数，helper 可以读 `Tensor`，也可以写 `var Tensor`。
- `if` / `else`、`while`、`for (i in a:b)`、`break`、`continue`、`return`。
- 块作用域。
- 条件表达式 `a if cond else b`：只允许两侧都是可 `OpSelect` 的简单值时使用；复杂分支降级为临时变量加选择块。

限制：

- 所有局部变量必须在函数入口以 `OpVariable`（Function storage class）声明；第一版用 load/store 表达局部值，不构建 SSA phi。这样控制流合并简单，代价是少了优化。
- 函数参数按值传递；`Tensor` 参数是借用视图（`var Tensor` 是可写借用），不是拷贝；`record` / 标量按值传递。
- 资源来源只能是 entry 参数：helper 可以接收并读写 `Tensor` 视图，但不能自己创建、返回或保存 `Tensor`；`var Tensor` 的写权限沿调用传播，只读参数在任意可达函数中写入都报错。
- 函数调用图必须无环；第一版拒绝直接或间接递归。
- `return` 必须覆盖函数的所有路径；compute entry 的隐式返回是 `return;`。

### 5.3 内建能力

shader 模式直接解析以下名字，不通过 `import`：

| 名字 | 返回 | SPIR-V |
|---|---|---|
| `builtin.global_invocation_id()` | `IVec3` | `BuiltIn GlobalInvocationId`（uvec3 经 `OpBitcast`） |
| `builtin.local_invocation_id()` | `IVec3` | `BuiltIn LocalInvocationId` |
| `builtin.workgroup_id()` | `IVec3` | `BuiltIn WorkgroupId` |
| `builtin.num_workgroups()` | `IVec3` | `BuiltIn NumWorkgroups` |
| `builtin.local_invocation_index()` | `I32` | `BuiltIn LocalInvocationIndex` 经范围约束转换 |
| `tensor.dim(t, axis)` / `tensor.length(t)` | `I32` | 静态 shape 直接常量；动态维度读 metadata |
| `buffer_length(buf)` | `I32` | `OpArrayLength` 经范围约束转换；内部 `Buffer` 用 |
| `cvtI32(x)`（拟新增） / `cvtFloat(x)` | 标量转换 | `OpConvertFToS` / `OpConvertSToF` |
| `sqrt`、`sin`、`cos`、`tan`、`exp`、`log`、`abs` | `Float` | `GLSL.std.450` |
| `min`、`max`、`clamp`、`mix`、`pow` | `Float` | `GLSL.std.450` |
| `dot`、`length`、`normalize` | `Float` / 向量 | `GLSL.std.450` |

说明：

- `builtin.*` 是保留命名空间；用户不能声明同名模块或函数。
- invocation ID 等内建以 GPU 字节码的固定 builtin 编号表示，不以待解析的源码名字传给 C++。首版索引使用 I32；生成 `uvec3` 输入后转换为 `ivec3`，运行时限制各维调用 ID 和 buffer 元素数在 I32 范围内。
- `tensor.dim` / `tensor.length` 优先使用静态 shape；动态维度从 metadata block 读取，实际值由启动时校验。`buffer_length` 保留给 lowering 后的内部 `Buffer`，用户首版一般用 `tensor.length`。
- 数学内建函数使用 `OpExtInstImport "GLSL.std.450"`，不引入额外库。

### 5.4 一个完整的 compute 示例

```mulang
@shader(target = "vulkan")
module plasma;

record Params {
    width : I32,
    height : I32,
    time : Float,
}

def wave(x : Float, y : Float, t : Float) : Float {
    return sin(x * 12.0f + t) * cos(y * 9.0f);
}

@compute
@workgroup_size(8, 8, 1)
def main(var pixels : Tensor[F32, 540, 960, 4], params : Params) {
    val id = builtin.global_invocation_id();
    val x = id.x;
    val y = id.y;
    if (x >= params.width or y >= params.height) {
        return;
    }
    val fx = cvtFloat(x) / cvtFloat(params.width);
    val fy = cvtFloat(y) / cvtFloat(params.height);
    val v = wave(fx, fy, params.time) * 0.5f + 0.5f;
    pixels.set(y, x, 0, v);
    pixels.set(y, x, 1, v * 0.6f);
    pixels.set(y, x, 2, 1.0f - v);
    pixels.set(y, x, 3, 1.0f);
}
```

宿主侧不再手工创建 buffer、上传或下载；普通 Tensor 直接作为参数：

```mulang
val pixels = zeros[F32, 540, 960, 4]();
plasma.launch((120, 68), pixels, Params(960, 540, 0.0f));
# pixels 已被写回；没有手写 host->device 转换
```

`launch` 读取清单，把 `pixels` 上传到 storage buffer、把 `params` 打包进 uniform block，dispatch 后把 `var pixels` 写回；随后宿主把 `pixels` 按 RGBA32F 上传到纹理并 blit 到窗口。第一版不需要 fragment shader。

注意：`Params` 的 `I32` 字段与宿主 `Int` 构造之间的转换/范围检查尚未定稿；M1a 先固化固定宽度类型，示例按最终拼写调整。

编译：

```text
mlc --emit spirv -o build/plasma.spv examples/shader/plasma.ms
# 宿主程序另行用 mlc 编译成 bytecode 后运行
```

`mlc` 产出 `plasma.spv` 和同名的 `plasma.spv.json` 清单；宿主 wrapper（`plasma.launch`）根据清单完成绑定、uniform 编码和 Tensor 上传/下载。

### 5.5 函数式语法的边界：Cyfra 参考

[Cyfra](https://github.com/ComputeNode/cyfra) 把 Scala 3 的函数式 DSL 编译到 SPIR-V，在 Vulkan compute 上运行。它说明函数式表面语法可以用于 GPU，但前提是**受限的 staged DSL**，不是把通用函数式语言直接搬到 GPU。

Cyfra 保留的语法与抽象：

- 表达式导向、lambda（`GFunction: x => ...`）、纯函数；
- case class / `GStruct` 作为 GPU struct；
- `GSeq` 的 `map` / `filter` / `takeWhile` / `fold` / `count` 等组合子（[GSeq 源码](https://github.com/ComputeNode/cyfra/blob/main/cyfra-foton/src/main/scala/io/computenode/cyfra/foton/library/GSeq.scala)）；
- `GIO` monad 的 `for` / `yield` 组合（[GIO 源码](https://github.com/ComputeNode/cyfra/blob/main/cyfra-dsl/src/main/scala/io/computenode/cyfra/dsl/direct/GIO.scala)）；
- 类型类、编译期宏和隐式，把宿主 Scala 值提升为 GPU 表达式。

Cyfra 限制或改写的部分：

- GPU 值类型是 `Float32` / `Int32` / `GBoolean` / `Vec` / `Mat` / `GStruct`，不是任意 Scala 值；[GPU Functions](https://cyfra.computenode.io/docs/gpu-functions) 明确说这是“与标准 Scala 值完全分离的世界”。
- `if` 改成 `when` / `elseWhen` / `otherwise`；因为嵌入 DSL 里的 Scala `if` 在宿主阶段求值，不能直接表达 GPU 分支。
- `GSeq` 必须 `limit`，没有无限序列；`GIO` 用 monad 表达读写、分支和循环，副作用不是任意语句。
- 函数值主要在宿主侧构造；GPU 端没有运行期闭包或一等函数。`GFunction` / `GProgram` 的组合在宿主 pipeline 层完成。
- 从文档和 DSL 结构看，没有通用 ADT / 模式匹配；`GStruct` 是 product struct，分支靠 `when`。
- 控制流是结构化的 loop / branch；迭代主要靠 `GSeq` / `GIO.loop`，不是通用递归函数。
- 它是 **compute-only**：`GProgram` 是 compute shader；ray tracing 也是 compute，不是 vertex/fragment 图形管线。

对 Mulang 的启示：

- 函数式语法可以进入 shader，但进入的是“语法 + 纯函数 + record + 受限控制流”，不是完整 Mulang 运行时语义。
- Mulang 拥有自己的 parser / typechecker / codegen，可以保留比嵌入式 DSL 更多的语法：`if` / `else`、`while`、`for`、局部 `val`、纯函数、record 可以直接 lower，不需要像 Cyfra 那样把 `if` 换成 `when`。
- `match` / ADT 只有在构造器封闭、能 lower 成 switch/branch、且不依赖堆分配或引用身份时才考虑；首版不建议开放。
- 高阶函数 / lambda 只有在能静态单态化、内联、不产生运行期闭包时才能进入 shader；否则报错。
- trait / 动态分派、GC 对象、String、异常、任意递归、可变全局状态不进入首版。
- Cyfra 的 compute-only 不解决 vertex/fragment；图形 stage 仍按 4.3 / 4.5 的注解与 pipeline 机制处理。
- 不需要照搬 `GIO` monad；Mulang 的语句式 buffer 读写可以直接 lower 成 GPU IR，但必须保持 effect 顺序和结构化控制流。

结论：**函数式语法可以保留，但必须经过 GPU 子集检查和单态化；保留的是函数式表达方式，不是闭包、动态分派和完整对象模型。** 具体 allow / deny 判定见 6.4.1。

## 6. 编译流水线

### 6.1 CLI

建议新增：

```text
mlc --check-shader FILE.ms
mlc --emit gpu-bytecode -o OUT.mgbc FILE.ms
mlc --emit gpu-ir -o OUT.txt FILE.ms
mlc --emit spirv -o OUT.spv FILE.ms
mulang-spirv --input OUT.mgbc -o OUT.spv
mulang-spirv --dump OUT.mgbc -o OUT.txt
```

行为：

| 输入 | 选项 | 结果 |
|---|---|---|
| 普通文件 | 默认 | 现有 VM 路径，不变 |
| 普通文件 | `--emit spirv` / `--emit gpu-bytecode` / `--emit gpu-ir` | 错误：输入没有 `@shader` |
| shader 文件 | 默认 | 错误：需要显式选择 GPU 输出或 `--check-shader` |
| shader 文件 | `--check-shader` / `--check` | 共用类型检查 + GPU 目标检查，不写文件 |
| shader 文件 | `--emit gpu-bytecode -o foo.mgbc` | 写独立 GPU 字节码，无需 C++ SPIR-V 工具或 GPU 设备 |
| shader 文件 | `--emit gpu-ir -o foo.txt` | 生成 GPU 字节码后调用原生工具输出规范化文本 |
| shader 文件 | `--emit spirv -o foo.spv` | 生成 GPU 字节码并调用 C++ 后端，写 `foo.spv`、`foo.spv.json`，并生成 `foo.host.ms` wrapper |
| shader 文件 | 现有 `--emit-bytecode` / `--write-bytecode` | 错误：这些选项只生成 CPU MLGB；GPU 使用 `--emit gpu-bytecode` |

`--emit spirv` 不指定 `-o` 时，默认输出到当前目录的 `<模块名>.spv`；`--emit gpu-bytecode` 默认输出 `<模块名>.mgbc`。清单路径固定为 `<SPIR-V 输出>.json`，宿主 wrapper 默认是 `<模块名>.host.ms`。`.mgbc` 与 `mulang-spirv` 暂为格式/工具名提案。

宿主 wrapper 由 Mulang 前端根据 entry 参数和清单生成，导出 `launch(grid, args...)` 以及参数 record；它负责 Tensor 绑定、uniform 编码和 `var` 下载。若选择通用 launcher，则只生成清单，由运行时按 `parameters` 顺序绑定；两种方式必须共享同一份清单语义。

`--emit spirv` 使用临时 `.mgbc` 调用随工具链提供的原生编译工具；正常完成或失败后清理临时文件，诊断保留原源码位置。用户需要保留中间产物时使用独立的两步命令。C++ 工具缺失时应明确报“SPIR-V 后端未安装”，仍可执行 CPU 编译、GPU 检查和 GPU 字节码导出。

`mlc` 根据自身安装位置或明确的后端路径配置定位原生工具，使用参数数组传递文件名，透传非零退出状态；不拼接 shell 命令。原生编译工具不进入 VM 的运行时依赖集合。

`@gpu_dsl` 文件落地后按同一风格扩展 `--gpu-dsl --target vulkan --emit pipeline-ir / stage-ir`；`target` 词表保留多目标命名，首版只实现 `vulkan`。

### 6.2 入口路由

在 `new_compiler/cli.ms` 中：

1. 对 file 模式先读取源码并 `parser.parse`。
2. 扫描顶层节点，找 `SAnnotated` 中的 `@shader`。
3. 有 `@shader` 时先校验文件/注解结构，再按 GPU 配置调用共享 `new_parser.typechecker`。该配置提供向量、`Tensor` / record / 标量参数映射、固定宽度数值和 GPU 内建声明；不复制类型推导实现。
4. 在共享 `CheckResult` 上执行 GPU 目标合法性检查：校验 entry 参数、`var` 输出、Tensor dtype/shape、只读写入、别名与调用图，并把已解析调用与具体类型 lower 到 GPU 字节码。shader 首版禁止 import，不经过宿主模块链接，也不进入 CPU codegen。
5. 根据输出选项保存 `.mgbc`，或调用 C++ 后端生成 SPIR-V / 字节码文本，并生成宿主 wrapper 与参数清单。
6. 没有 `@shader` 时走现有 linker、共享 typechecker 和 CPU codegen；GPU 输出选项报错。

共享前端需要支持注解、GPU 类型与目标配置；CPU 类型语义和 MLGB 格式保持兼容。类型检查完成后，不再从源码或无类型 AST 重建类型；GPU lowering 读取并补全已检查的具体类型和符号信息。

`@gpu_dsl` 文件的路由在同一入口增加分支：先走 DSL 前端与分层 IR（第 12 节），单态化后的 stage 进入与 `@shader` 相同的 GPU 目标检查与字节码生成，不再另建一条直达 SPIR-V 的编译路径。

### 6.3 GPU 专用字节码

GPU 路线定义独立的、可序列化的带类型寄存器字节码。Mulang 实现字节码生成器，C++ 实现解码、验证与 SPIR-V 后端。可以各自使用临时内存 IR，但跨语言接口以完整字节码模块为准；首版无需建立 CPU/GPU 通用 IR，也不修改 MLGB loader。

建议的模块内容：

```text
GpuBytecodeModule
  header: magic, format_version, target_profile, section_directory
  strings, types, constants, resources, functions, entries, source_locations

Type
  Void | Bool | I32 | U32 | F32 | Vector(element_type, lanes)
  | Struct(fields) | Buffer(element_type, storage, access)
  | LocalAddress(value_type)

Function
  id, name, parameter_types, result_type
  register_types, local_types, blocks, instruction_source_locations

Resource
  id, name, type, kind, access, logical_slot, layout_policy
  # kind: Tensor | UniformBlock
  # Tensor: element_type, rank, shape, strides, offset, host_upload, host_download

Entry
  function_id, stage, workgroup_size, parameters

Parameter
  name, resource_id, source: entry_parameter | synthesized_uniform

Instruction families
  Constant | Move | LocalLoad | LocalStore
  Arithmetic | Compare | Logical | Convert | Composite
  ResourceLoad | ResourceStore | TensorDim | BufferLength | Builtin
  Call(function_id) | Intrinsic(intrinsic_id)
  SelectionMerge(merge_block) | LoopMerge(merge_block, continue_block)
  Branch | BranchConditional | Return | ReturnValue
```

以上是语义结构草案；opcode 数值、记录尺寸和完整二进制表须在实现前单独固化，文中列出后续类型不表示首版立即支持。

**扩展路线（裁决 #9）**：首版指令集只覆盖标量 / 向量 / 资源子集。`@gpu_dsl` 的调度原语（第 12.3 节）需要 Workgroup 存储分配、barrier 与复合访存，这些以**格式版本化扩展**的方式加入指令族（例如 `WorkgroupAllocate`、`WorkgroupLoad` / `WorkgroupStore`、`ControlBarrier` / `MemoryBarrier`），并在 DSL 阶段实现前固化编码；subgroup、协作矩阵与 async copy 在目标能力与 SPIR-V 版本支持前不加入，出现即显式报错。GPU 字节码是两层入口的唯一汇合点，任何一层新增能力都先扩展字节码格式与 C++ 验证器，再扩展前端。

接口约束：

- 类型表包含明确位宽、有符号性、向量元素和 record 字段；每个寄存器、局部变量及函数签名都有具体类型，不携带未解析的泛型或 Unknown。
- 使用独立的虚拟寄存器编号与 block ID。字节码首版不强制 SSA；可变值通过类型固定的寄存器/局部槽位表达，C++ 后端据此构造 load/store 和临时结果。
- GPU 字节码生成器在 lowering `if`、循环、`break`、`continue` 时保留 merge/continue 目标与嵌套结构。C++ 后端无需从 CPU 跳转重建源码控制流；每个 block 有明确终结指令。
- `Call` 使用确定的函数 ID，内建使用版本化编号；首版不支持函数值、间接调用、递归、闭包或运行时方法查找。泛型/重载能力以后开放时，也必须先在前端解析成具体类型与静态调用。
- resource 描述由 entry 参数生成，不由用户写 slot：Tensor 参数按顺序得到逻辑槽位，`var` 决定 access；record / 标量打包成合成 uniform block。C++ 后端统一计算 SDL_GPU 对应的 set/binding、字段 offset 与 stride，并从同一份布局结果生成 SPIR-V 和清单。
- 局部地址仅引用受限的函数内存，不开放任意指针、GC 对象引用或宿主句柄。资源地址与局部地址的类型、可读写性必须可验证。
- 字符串表只保存名称、路径和诊断文本；不引入 shader 运行期 String。源码位置使用文件 ID 和行列/跨度，随指令与声明传递。

文件编码建议使用独立 magic（暂记 `MGBC`）、major/minor 版本和带 offset/length 的 section 目录，整数按明确的小端宽度编码，不直接写 C++ struct 内存。所有引用均使用文件内 ID，section 与 ID 排列确定，不包含宿主地址、时间戳或依赖分配顺序的内容。

前端 writer 与 C++ reader 按同一份格式表实现；不支持的版本、未知必需 opcode/section 或目标能力必须明确拒绝。解码器在分配前检查文件边界、尺寸乘法溢出及数量上限。`.mgbc` 的格式版本、GPU 目标 profile 和最终 SPIR-V 版本分别记录，不能互相代替。

### 6.4 共用 typechecker 与 GPU 目标检查

共享 typechecker 负责：

- 名字、作用域、record 字段与函数签名解析；表达式、调用参数和返回值的类型检查与推导。
- 固定宽度整数、向量、Tensor/record/标量参数与 GPU 内建的明确类型规则，包括数值转换和整数字面量范围。
- 对语言支持的泛型与运算符保留共用解析机制；是否允许进入首版 GPU 目标由后续检查决定。

GPU 目标检查负责：

1. 注解与文件模式：位置、参数、重复、未知注解、禁止 import、唯一 entry、entry 参数形状。
2. 能力子集：拒绝不支持的数值类型、堆分配、闭包、宿主 I/O、递归、动态调用和别名可变状态。
3. 参数资源：`Tensor` / `var Tensor` / record / 标量的映射，dtype/rank/静态 shape 合法，只读 Tensor 不被写，`var` 只用于 Tensor，参数别名冲突，slot 按参数顺序连续。
4. 调用图：在已解析调用上检测环，并确保所有可达函数均属于可编译的 GPU 子集；`var Tensor` 的写权限沿调用传播。
5. entry 与控制流：entry 参数合法、返回 Unit、workgroup size 合法，返回路径完整，循环与跳转具有合法目标。

错误信息需要包含文件、行、列和注解名；位置从 parser 的 `spans` 侧表取得并写入 GPU 字节码。GPU 检查通过后生成字节码，C++ 后端仍验证文件中的类型、指令和资源约束；该验证保障输入模块合法，不重复语言类型推导。

### 6.4.1 GPU 子集 allow / deny 规则

下表是首版 `@shader` 目标检查的判定基线；`target_check.ms`、测试 fixture 和诊断文案共用同一份规则。判定：**A** = 允许；**C** = 有条件允许，必须能静态证明；**D** = 首版拒绝（后续可重新评估）。

#### A：首版允许

| 构造 | 约束 |
|---|---|
| 标量 / 向量 / record 值运算 | `I32`、`F32`、`Bool`、`Vec`、仅含 shader 类型字段的 record；算术、比较、逻辑、位运算、显式转换 |
| 局部 `val` / `var`、赋值、块作用域 | 只能持有 shader 值；不能持有 `Tensor`、`Array`、函数或宿主对象 |
| 纯函数（非递归） | 参数是 shader 值或借用 `Tensor` 视图；返回值只能是 shader 值，不能创建/返回 `Tensor` |
| `if` / `else`、`while`、`for (i in a:b)` | 条件必须是 GPU `Bool`；lower 成结构化 branch/loop；`break` / `continue` / `return` 目标合法 |
| 条件表达式 `a if cond else b` | 简单值用 `OpSelect`；复杂分支降级为临时变量 + 选择块 |
| `Tensor` / `var Tensor` entry 参数 | 只读 / 读写 access；`.get(...)` / `.set(...)`；`tensor.length` / `tensor.dim`；只读参数禁止 `.set`；首版 dtype 仅 F32 |
| `record` / 标量 / 向量 entry 参数 | 打包进合成 uniform block；按值传递；不能含 `Tensor` |
| GPU builtin 与数学内建 | `builtin.*`、`GLSL.std.450` 子集；不能调用宿主 I/O |
| 文件顶层 `val` 常量 | 初始值必须是编译期常量表达式；顶层 `var` 不允许 |

#### C：有条件允许

| 构造 | 条件 | 首版 |
|---|---|---|
| helper 函数接收 `Tensor` / record | 借用视图，不创建/返回 `Tensor`；写权限沿调用传播 | A |
| helper 函数接收 `var Tensor` | 只能写该借用视图；entry 的 `var` 决定最终 access | A |
| 动态边界的 `while` / `for` | 必须是结构化 loop；边界是 GPU `I32`；不允许不可归约的跳转 | A |
| `match` / ADT | 构造器封闭、无堆分配/引用身份、能 lower 成 switch/branch | D（后续 C） |
| lambda / 高阶函数 | 必须静态单态化、内联，不产生运行期闭包或函数值 | D（后续 C） |
| 泛型函数 / 泛型 record | 必须在 GPU 目标检查前完全单态化 | D（后续 C） |
| `Tensor` 元素为 record / 嵌套 `Tensor` | 需要固定布局、无引用字段、明确 stride | D（后续 C） |
| `Texture2D` / `Sampler` | 类型决定 texture/sampler，不需要数据注解 | D（图形阶段） |
| 多 entry / 多 stage 同文件 | 每个 entry 有明确 stage；产物和清单可区分 | D（后续 C） |
| const generic 的 shape / workgroup | 单态化后固定；不能留运行期 shape 解释 | D（后续 C） |
| 非连续 `Tensor` | 运行时 repack 或明确拒绝；不能静默按连续处理 | C（运行时） |

#### D：首版拒绝

| 构造 | 原因 |
|---|---|
| 运行期闭包、捕获宿主值的 lambda、一等函数、部分应用后作为 GPU 值 | SPIR-V 端没有闭包对象/动态调用 |
| 动态调用、trait 方法分派、record 方法 / `implement`、运算符重载 | 需要静态解析成具体函数；首版不做运行期方法查找，record 只读取字段 |
| `String`、`print`、宿主 I/O、异常 | shader 没有宿主对象/异常模型 |
| GC `Array`、`data` / `enum` 作为 GPU 值、构造器值 | 需要堆分配/标签/引用身份；`enum case` 只允许作为 dtype 类型实参（如 `Tensor[F32, ...]`） |
| `new` / 堆分配；创建、返回、保存 `Tensor`；把 `Tensor` 存进 record | 资源只能来自 entry 参数 |
| 直接/间接递归 | 调用图必须无环；迭代用结构化 loop |
| 可变全局状态、顶层 `var` | 没有全局可变存储；资源只来自参数 |
| `Double` / `Float64`、`Int64` / `U64`、宿主 64 位 `Int` 运算 | 首版不启用 Float64/Int64 capability；用 `I32` / `F32` |
| `BF16` / `I64` 作为 entry Tensor dtype | dtype 映射不在首版基线；显式拒绝或宿主转换 |
| `match` / 模式匹配 | 首版不实现；用 `if` / `else` 链 |
| `import` / 模块链接、未知 AST tag | shader 首版是独立编译单元；未知构造必须显式失败 |
| 依赖对象身份/别名的语义、同一 Tensor 读写别名 | 无法在 GPU 值模型里稳定表达；运行时检测并拒绝 |

#### 运行时检查（不属于编译期 allow / deny）

- Tensor 的 dtype、rank、静态 shape、stride、offset、连续性、别名；与清单/类型声明不一致时在 launch 前报错。
- workgroup size、dispatch grid、device Vulkan 版本和 capability；不满足时明确失败，不降级。
- buffer 长度与元素范围：首版不做 shader 内越界检查；错误 dispatch 可能读写越界，后续可加 debug 边界。
- `host_upload` / `host_download` 与 `var` access 是否一致；只读 Tensor 不允许写回。

#### 诊断与实现约定

- 违反 A/C/D 的构造统一报“Unsupported feature”（退出 3），类型错误仍走普通类型错误（退出 1）；不得静默回退 CPU 或猜一个近似实现。
- 诊断必须包含源码位置、构造名、拒绝原因和可行替代（例如“用 `if/else` 代替 `match`”“把闭包改成显式参数”）。
- `target_check.ms` 的建议顺序：文件/entry 检查 → 参数资源映射 → typed AST 能力遍历 → 调用图/递归/写权限传播 → 控制流与返回路径 → 生成字节码或诊断。
- allow / deny 表必须有对应的正向和负向 fixture；新增语法先更新本表，再改实现和测试，避免“实现支持了但文档/诊断没跟上”。

#### 与 Cyfra 的对应

Cyfra 的 `when` / `GSeq` / `GStruct` / `GIO` 分别对应 Mulang 的 `if` / `for` / record / 语句式 buffer 操作；Mulang 不需要照搬 monad，也不把 Cyfra 的 compute-only 限制带进图形 stage。Cyfra 的经验只用于确认“函数式表面语法 + 受限 GPU 子集”可行，具体边界以上表为准。

### 6.5 C++ SPIR-V 后端

建议作为可选原生库和小型 CLI 工具实现，例如 `spirv/` 下的 reader、validator、layout、lowering、emitter 与工具入口；路径和 target 名在实现时确定。对外核心接口接收 GPU 字节码字节序列及编译选项，返回 SPIR-V、布局清单和带源码位置的诊断；不接收 VM 堆对象或 Mulang AST 指针。

处理流程：

1. 解码并验证 GPU 字节码：版本与文件边界、ID/类型引用、寄存器定义与使用、操作数类型、调用签名、控制流、资源访问权限及目标能力。
2. 从 entry 参数资源描述计算布局和 SDL_GPU binding，按目标 profile lower 内建、地址与复合类型；所有语言调用已在字节码中解析。
3. 分配 SPIR-V ID，构造类型、常量、资源和函数指令，保留字节码给出的结构化控制流。
4. 按 SPIR-V 模块顺序发射 `uint32_t` words 与文件头：magic `0x07230203`、version `0x00010000`、generator、bound、schema 0。以明确的小端编码写出字节，不依赖宿主端序。
5. 从同一份布局与 entry 结果生成 `.spv.json`；失败时不留下貌似完整的输出，成功后再发布成对产物。

实现要点：

- 类型和常量去重缓存；ID 从 1 开始，0 保留。
- 按确定的函数顺序输出；调用图无环，先验证再 lower。
- 所有类型、常量、全局变量在函数体之前发射；函数体内部先 `OpVariable`，再指令。
- `OpName` / `OpMemberName` 默认保留，便于 `spirv-dis` 调试；可以提供 `--strip-debug` 后续再加。
- 输出是确定性的：同一输入、同一编译器版本应产生相同字节，便于缓存和 golden 测试。
- Mulang 侧只写 GPU 专用字节码；SPIR-V 指令选择、ID 分配、最终 words 与清单均由 C++ 后端负责。
- 编译工具直接生成 SPIR-V，不要求 glslang 或设备驱动。开发与 SPIR-V 专项 CI 使用 `spirv-val` / `spirv-dis` 验证和检查输出；发布后的编译工具不必依赖它们。缺少验证工具的普通 CPU 测试可继续运行，但不能据此认定 SPIR-V 后端已通过验收。

### 6.6 布局

- storage buffer 使用 std430：标量 4 字节对齐，vec2 8，vec3/vec4 16，数组元素按元素对齐和 stride。
- uniform buffer 使用 std140：规则同上，但 struct 对齐向上取到 16，数组 stride 向上取到 16。
- `Tensor` 的数据平面按元素 dtype 和连续 stride 布局；静态 shape 直接 baked，动态维度与 stride/offset 进入 metadata block。metadata 本身走 uniform（小）或 storage（大）。
- `record` / 标量参数统一打包进合成 uniform block：字段按源码顺序、std140 对齐；没有这类参数时不生成 uniform buffer。
- record 字段顺序保持源码顺序；emitter 生成 `OpMemberDecorate Offset`、`ArrayStride`、`MatrixStride`（矩阵在第二阶段）。
- C++ 布局模块在清单中写出每个 Tensor / uniform 参数的 dtype、shape、stride、大小和字段偏移，宿主据此编码数据，避免手写布局；Mulang 前端只记录参数类型、布局策略与逻辑顺序，避免两边重复计算。
- 第一版不支持显式 `@offset`；需要精确控制布局时，用字段顺序和填充字段表达。

## 7. SPIR-V 映射

### 7.1 模块头与执行模型

```text
OpCapability Shader
OpMemoryModel Logical GLSL450
OpEntryPoint GLCompute %main "main" %gid
OpExecutionMode %main LocalSize 8 8 1
```

- 目标 SPIR-V 1.0。原因：SDL_GPU 的 Vulkan 后端默认创建 Vulkan 1.0 instance；SPIR-V 1.3 的 `StorageBuffer` storage class 需要 Vulkan 1.1，不能作为第一版基线。
- 不启用 Float64、Int64、16-bit storage、subgroup 等 capability。
- 图形阶段第二阶段再加 `OriginUpperLeft` 等 execution mode。

### 7.1.1 Vulkan 版本策略

SDL 3.4 起提供 `SDL_GPUVulkanOptions`：应用可以通过 `SDL_PROP_GPU_DEVICE_CREATE_VULKAN_OPTIONS_POINTER` 显式请求 Vulkan 1.1 / 1.2 / 1.3，并挂接对应的 feature chain。不传该结构时，SDL 仍然创建 Vulkan 1.0 instance。当前 vendored SDL 3.4.0、最新稳定版 3.4.18 和上游 main 的文档都保持“默认 1.0”；所以 SDL 并不是不能升级，而是把升级做成显式 opt-in，不自动改变已有应用的行为。

第一版仍然固定 1.0，理由是：

- compute pipeline、`Uniform` + `BufferBlock` 的 storage buffer、uniform buffer、storage image、workgroup/builtin、vertex/fragment、render pass、texture/sampler 都是 Vulkan 1.0 core。
- SDL_GPU 自身以 Vulkan 1.0 为基线，vendor 的 sample SPIR-V 也是 1.0；第一版没有必须使用 1.1+ 的语义。
- 不 opt-in 可以覆盖更多老设备和软件 Vulkan（如 lavapipe），也避免在 `gpu.sdl` 里提前引入 Vulkan feature chain 的复杂度。

后续需要 1.1+ 时再 opt-in：

| 能力 | 最低 API 版本 |
|---|---|
| subgroup 基本操作 | 1.1 |
| 16-bit storage（F16 dtype 的前置） | 1.1 |
| SPIR-V 1.3 `StorageBuffer` storage class | 1.1 |
| `vkCmdDispatchBase` | 1.1 |
| 8-bit storage / shader float16 | 1.2 |
| descriptor indexing / bindless | 1.2 |
| timeline semaphore | 1.2 |
| synchronization2 / dynamic rendering | 1.3 |

实现方式：`gpu.sdl` 的 device 创建从 `SDL_CreateGPUDevice` 改为 `SDL_CreateGPUDeviceWithProperties`，把 `SDL_GPUVulkanOptions.vulkan_api_version` 设为目标版本；shader 编译增加 `--spv-version` 或注解参数，按目标生成 1.0 / 1.3 变体；运行时按设备实际能力选择。未指定时继续走 1.0。

### 7.2 类型与存储类

| 源类型 | SPIR-V |
|---|---|
| `I32` | `OpTypeInt 32 1` |
| `Float` | `OpTypeFloat 32` |
| `Bool` | `OpTypeBool` |
| `VecN` | `OpTypeVector %f32 N` |
| `Tensor[DType, ...]`（entry 参数） | storage buffer + metadata；只读或 `var` 读写 |
| `Buffer[T]` | `OpTypeStruct { OpTypeRuntimeArray T }`，装饰 `BufferBlock` |
| `record` | `OpTypeStruct`；首版 uniform 用 `Block`，storage record 第二阶段 |
| 资源指针 | `OpTypePointer Uniform %struct`（SPIR-V 1.0 的 storage buffer 也用 `Uniform` + `BufferBlock`） |
| 局部变量 | `OpTypePointer Function %T` |
| Workgroup 资源（扩展阶段） | `OpTypePointer Workgroup %T` |

`Tensor` 先 lower 成 storage buffer 结构：数据平面是 runtime array，静态 shape 直接进代码，动态维度/stride 进 metadata block；`var Tensor` 使用读写 access，非 `var` 使用只读 access。`Buffer[T]` 是 lowering 后的内部类型，其 runtime array 是 struct 的最后一个成员；`OpArrayLength` 可以直接取长度。只读资源可选生成 `NonWritable` 装饰；SDL_GPU 侧仍通过绑定函数区分读写。

### 7.3 资源与 SDL_GPU descriptor set

这是编译器 ABI 的关键部分。SDL_GPU 对 SPIR-V 的资源绑定顺序有硬性要求：

compute：

| descriptor set | 内容 |
|---|---|
| 0 | sampled textures，随后 read-only storage textures，随后 read-only storage buffers |
| 1 | read-write storage textures，随后 read-write storage buffers |
| 2 | uniform buffers |

graphics：

| 阶段 | set | 内容 |
|---|---|---|
| vertex | 0 | sampled textures、storage textures、storage buffers |
| vertex | 1 | uniform buffers |
| fragment | 2 | sampled textures、storage textures、storage buffers |
| fragment | 3 | uniform buffers |

因此：

- entry 的只读 `Tensor` 参数按源码顺序映射到 compute 的 set 0、binding 0..n-1；`var Tensor` 参数映射到 set 1、binding 0..n-1。用户不写 slot。
- `record` / 标量 / 向量打包成一个合成 uniform block，固定 compute set 2、binding 0。
- 同一类别内的 binding 从 0 开始连续；参数顺序就是 binding 顺序。清单记录实际 `set` / `binding`，宿主 wrapper 按参数顺序绑定。
- 第一阶段没有纹理和 sampler；compute 的 set 0 只用于只读 Tensor。
- 同一个 Tensor 作为多个参数时，运行时检测别名；读写别名默认拒绝。宿主 wrapper 不按名字猜绑定，而是使用清单里的参数顺序。

SPIR-V 侧生成 `OpDecorate %var DescriptorSet N` 和 `OpDecorate %var Binding M`，并在清单中写出同样的值。第一版不提供 `@storage_buffer` / `@uniform` / `@group` / `@binding` 这类手工 ABI 注解；需要显式 binding 的高级场景后续再设计。

早期版本的“descriptor set 0 = storage buffers + push constants + specialization constants”原生 Vulkan ABI 由本节 SDL_GPU 约束取代（裁决 #4）：push constant 改为 uniform buffer 与 `SDL_PushGPUComputeUniformData`，specialization constants 延后到高层 DSL 阶段按需设计。

### 7.4 entry 与 builtin

- compute entry 生成 `OpEntryPoint GLCompute %fn "main" %gid`；接口列表只放 Input/Output 变量。SPIR-V 1.0 不要求把 storage buffer / uniform 列入接口。
- compute entry 的 `Tensor` 参数 lower 成 storage buffer 全局变量，`record` / 标量参数 lower 成合成 uniform block；这些变量不在 `OpEntryPoint` 的接口列表里，通过 `DescriptorSet` / `Binding` 访问。
- `gl_GlobalInvocationID` 生成一个 `Input` 变量，类型 `uvec3`，装饰 `BuiltIn GlobalInvocationId`；在函数入口 `OpLoad` 后 `OpBitcast` 成 `ivec3` 返回给 `builtin.global_invocation_id()`。
- `@workgroup_size(8, 8, 1)` 生成 `OpExecutionMode %fn LocalSize 8 8 1`，并与清单、SDL_GPU pipeline 的 `threadcount_*` 保持一致。
- 第二阶段图形 entry 的顶点输入按参数顺序分配 location，fragment 输出按返回 record 字段顺序分配 location；需要显式覆盖时再加可选注解。

### 7.5 控制流

第一版用 Function 存储类的局部变量表达所有可变局部值，不生成 phi：

```text
%x = OpVariable %ptr_fn_i32 Function
OpStore %x %init
...
%v = OpLoad %x
```

控制流：

- `if`：由 GPU 字节码的 selection merge 与条件分支生成 `OpSelectionMerge %merge None` + `OpBranchConditional`；未终结的分支跳到 merge，已 return/break/continue 的路径不追加第二个终结指令。
- `while`：`OpLoopMerge %merge %continue None`，header 判断条件，body 末尾 `OpBranch %continue`，continue 再回 header。
- `for (i in a:b)`：降级成 init + while + continue 中的自增。
- `break` / `continue`：`OpBranch` 到 merge / continue target。
- `return`：`OpReturn`；非 entry 函数用 `OpReturnValue`。

这种写法不是最优，但正确、容易实现，也便于后续替换成 SSA + phi。

### 7.6 数学内建

前端把已解析的数学内建编码成固定 intrinsic ID；C++ 后端按 ID 选择 `GLSL.std.450` 扩展指令或核心指令。对应关系如下：

| Mulang | SPIR-V / GLSL.std.450 |
|---|---|
| `sqrt` | `Sqrt` |
| `sin` / `cos` / `tan` | `Sin` / `Cos` / `Tan` |
| `exp` / `log` | `Exp` / `Log` |
| `abs` | `FAbs` |
| `min` / `max` | `FMin` / `FMax` |
| `clamp` | `FClamp` |
| `mix` | `FMix` |
| `pow` | `Pow` |
| `dot` | 核心指令 `OpDot` |
| `length` | `Length` |
| `normalize` | `Normalize` |

第一版只处理 f32 标量和 f32 向量；整数版本按需再加。

### 7.7 调度原语经 GPU 字节码的映射

高层 DSL 的调度原语不再直接映射到 SPIR-V 指令，而是先落入 GPU 字节码的扩展指令族，再由 C++ 后端发射。映射关系如下（“扩展”指第 6.3 节的版本化扩展指令族）：

| 调度原语 | GPU 字节码 | SPIR-V |
|---|---|---|
| `SetBlock(x, y, z)` | Entry.workgroup_size | `OpExecutionMode LocalSize` |
| `Bind(axis, binding)` | 索引表达式重写 + Builtin | 使用哪个 builtin 与循环重写，无单独指令 |
| `Allocate(shared)` | `WorkgroupAllocate`（扩展） | `Workgroup` storage class 变量 |
| `Allocate(local/register)` | 局部槽位 / SSA 值 | `Function` 变量或 SSA |
| `Barrier(control)` | `ControlBarrier`（扩展） | `OpControlBarrier` |
| `Barrier(storage)` | `MemoryBarrier`（扩展） | `OpMemoryBarrier` |
| `DoubleBuffer` | Lower IR 展开为双份 buffer 与交替索引 | 无单独概念 |
| `CacheRead` / `CacheWrite` | Lower IR 展开为显式 allocate + copy | 无单独概念 |
| `SetWarp`（subgroup） | 暂不加入 | 需 Vulkan 1.1；出现即报错 |
| `Tensorize` | 暂不加入 | 需协作矩阵 capability；出现即报错 |
| `Vectorize` | 向量类型与向量 load/store | 无法合法实现目标宽度时报错 |
| `AsyncCopy` | 暂不加入 | 无稳定 baseline 原语；出现即报错 |
| `SetStream` / `SetQueue` | 不进入 kernel | 留在 pipeline 编排清单（第 10.3 节） |

## 8. dtype 与能力基线

GPU 侧区分“逻辑 dtype”与“Vulkan baseline 能稳定支持的物理类型”：

- **首版基线**：`I32` / `U32`（内部）/ `F32`，加 `Bool`（不进 buffer ABI）与向量。这与宿主 Tensor 的 enum case dtype 集合（`F32` / `BF16` / `I64` 等）是两个层面：宿主 dtype 不因此增删。
- **入口 Tensor dtype 映射**：第一版建议只开放 `Tensor[F32, ...]`；`I32` 用于标量、索引和 record 字段；宿主 `Tensor[I64]` / `Tensor[BF16]` 在 GPU 入口显式拒绝，或由宿主先转换，不静默截断。宿主 `Tensor[F32]` 与 shader `Tensor[F32]` 一一对应；后续增加 `Tensor[I32]` 或 `F16` 时必须同时定义 dtype 映射、capability 与清单编码。
- **opt-in 路线**：`F16` 与 16-bit storage、subgroup、SPIR-V 1.3 `StorageBuffer` 归入 Vulkan 1.1+ 显式 opt-in（第 7.1.1 节）；`I64` / `U64` 需 Int64 capability，同样不进首版。
- **非 GPU 基线**：`BF16` 与 vendor packed 类型。`BF16` 不是稳妥的 Vulkan/SPIR-V baseline；需要 BF16 计算时在宿主侧转换或在 opt-in 阶段单独设计，不静默换成 F16。

原则：验证链路做扎实优先于扩 dtype；每个新 dtype 都必须同时给出 capability 声明、布局规则与清单编码。

## 9. 产物与清单

### 9.1 文件

```text
build/plasma.spv
build/plasma.spv.json
build/plasma.host.ms      # 生成的宿主 wrapper（可选）
# 显式 --emit gpu-bytecode 时可单独保存：
build/plasma.mgbc
```

`.mgbc` 是 Mulang GPU 专用字节码，属于构建期的编译器接口；`.spv` 是原始 SPIR-V 二进制；`.json` 是给宿主和工具链用的清单；`.host.ms` 是编译器生成的宿主 wrapper，导出 `launch` 和参数 record。运行应用只需要 `.spv`、清单和 wrapper，不需要携带 GPU 字节码或原生编译工具。也可以不生成 wrapper，由通用 launcher 读取清单完成同样的绑定。

早期版本的 `.mgpuo`（模块级对象、内嵌 SPIR-V blobs）不再引入（裁决 #6）：kernel 级产物就是 `.spv` + 清单；pipeline 级编排信息以清单扩展表达（第 10.3 节）。后续可以增加应用资源单文件容器（magic + JSON 长度 + SPIR-V 长度），第一版不做；该容器与 GPU 字节码是不同格式。

### 9.2 清单草案

```json
{
  "format": "mulang-spirv-v1",
  "module": "plasma",
  "entry": "main",
  "stage": "compute",
  "spirv_version": "1.0",
  "vulkan_api_version": "1.0",
  "workgroup": [8, 8, 1],
  "parameters": [
    {
      "name": "pixels",
      "kind": "tensor",
      "access": "read_write",
      "set": 1,
      "binding": 0,
      "dtype": "f32",
      "shape": [540, 960, 4],
      "strides": [3840, 4, 1],
      "host_upload": true,
      "host_download": true
    },
    {
      "name": "params",
      "kind": "uniform",
      "source": "synthesized_uniform",
      "set": 2,
      "binding": 0,
      "size": 16,
      "fields": [
        {"name": "width", "offset": 0, "type": "i32"},
        {"name": "height", "offset": 4, "type": "i32"},
        {"name": "time", "offset": 8, "type": "f32"}
      ]
    }
  ]
}
```

清单的 `parameters` 是 entry 参数映射结果，顺序与源码一致；`host_upload` / `host_download` 告诉宿主 wrapper 是否需要自动 upload/download。`Tensor` 的 `shape` / `strides` 静态时直接写入，动态维度和运行期 stride 走 metadata block。只读 Tensor 的 `host_download` 为 false；`var Tensor` 为 true。若宿主传入设备常驻 `Value[Tensor]`，wrapper 可以把两者覆盖为 false，走零拷贝路径。

清单是宿主侧生成绑定参数、编码 uniform、计算 buffer 大小和自动搬运的依据。`std.json` 已存在，可由 Mulang 宿主读取。清单同时记录 Vulkan API 版本（以及后续的 feature profile）；同一份源码可以生成 1.0 / 1.3 变体，运行时按设备能力选择对应的 `.spv` 和清单。

### 9.3 缓存

- GPU 字节码缓存键包含源码内容、共享前端/字节码生成器版本、GPU 字节码版本与目标 profile；SPIR-V 缓存键包含字节码内容、C++ 后端版本、目标 profile、SPIR-V 版本和编译选项。后端变化必须使最终输出缓存失效。
- 缓存位置：默认与输出同目录的 `.mlc-shader-cache/`，或由 `MULANG_SHADER_CACHE` 指定；第一版可以只做输出文件比较，不做跨进程缓存。
- 不缓存包含绝对路径的调试名；`OpName` 只使用模块内名字，保证可复现。

## 10. SDL GPU 扩展

### 10.1 模块与构建

建议新增 native 模块 `gpu.sdl`，对应：

```text
stdlib/gpu/sdl.ms
vm/ext/gpu_sdl.cpp
```

构建选项：

```cmake
option(MULANG_VM_ENABLE_GPU "Build the SDL GPU external module" OFF)

if(MULANG_VM_ENABLE_GPU AND TARGET SDL3::SDL3)
  set(SDL_GPU ON CACHE BOOL "" FORCE)
  set(SDL_VULKAN ON CACHE BOOL "" FORCE)
  set(SDL_RENDER_VULKAN OFF CACHE BOOL "" FORCE)

  add_library(mulang_ext_gpu_sdl SHARED ext/gpu_sdl.cpp)
  target_include_directories(mulang_ext_gpu_sdl PRIVATE include)
  target_link_libraries(mulang_ext_gpu_sdl PRIVATE SDL3::SDL3)
  target_compile_definitions(mulang_ext_gpu_sdl PRIVATE MULANG_GPU_HAS_SDL=1)
endif()
```

注意：

- 当前 `vm/CMakeLists.txt` 显式把 `SDL_GPU` 和 `SDL_VULKAN` 设为 `OFF`；需要改成由 `MULANG_VM_ENABLE_GPU` 控制。
- SDL_GPU 的 Vulkan 后端需要 `SDL_VIDEO_VULKAN`；打开 `SDL_VULKAN` 即可，SDL 会动态加载 `libvulkan.so.1`，不需要在链接期依赖 Vulkan loader。
- 不在默认构建中打开，避免没有 Vulkan 的开发机/CI 受影响的构建时间与依赖。
- 设备创建时强制使用 `"vulkan"` 驱动：`SDL_CreateGPUDevice(SDL_GPU_SHADERFORMAT_SPIRV, debug, "vulkan")`。如果失败，明确报错，不回退到 D3D12/Metal，因为那些后端不接受 SPIR-V。
- 上述调用是默认 Vulkan 1.0 路径。若以后要 opt-in 1.1+，改用 `SDL_CreateGPUDeviceWithProperties`，设置 `SDL_PROP_GPU_DEVICE_CREATE_VULKAN_OPTIONS_POINTER` 指向 `SDL_GPUVulkanOptions`；该结构自 SDL 3.4.0 起提供。

### 10.2 Mulang 侧 API 草案

```mulang
module gpu.sdl;

export record Device { handle : Int }
export record Window { handle : Int }
export record Pipeline { handle : Int }
export record Buffer { handle : Int, size : Int }
export record Texture { handle : Int, width : Int, height : Int, format : Int }

export extern def create_device_raw(debug : Bool) : Int;
export extern def destroy_device_raw(handle : Int) : Unit;

export extern def create_window_raw(device : Int, title : String, width : Int, height : Int) : Int;
export extern def destroy_window_raw(window : Int) : Unit;

# spv 是 .spv 的完整内容；compute 的 SDL_GPU pipeline 直接接收代码，不需要单独的 shader 对象
export extern def create_compute_pipeline_raw(
    device : Int,
    spv : String,
    entry : String,
    wg_x : Int, wg_y : Int, wg_z : Int,
    num_uniform_buffers : Int,
    num_readonly_storage_buffers : Int,
    num_readwrite_storage_buffers : Int
) : Int;

export extern def create_buffer_raw(device : Int, size : Int, usage : Int) : Int;
export extern def write_buffer_raw(device : Int, buffer : Int, offset : Int, bytes : String) : Unit;
export extern def read_buffer_raw(device : Int, buffer : Int, size : Int) : String;

# Tensor 参数的自动绑定；slot 是清单里的 binding（同类别内按参数顺序），不是用户注解
export extern def bind_tensor_read_raw[Shape : Int...](device : Int, slot : Int, value : Tensor[F32, Shape...]) : Unit;
export extern def bind_tensor_write_raw[Shape : Int...](device : Int, slot : Int, var value : Tensor[F32, Shape...]) : Unit;

export extern def begin_frame_raw(device : Int, window : Int) : Unit;
export extern def bind_pipeline_raw(device : Int, pipeline : Int) : Unit;
export extern def bind_storage_buffer_raw(device : Int, set : Int, slot : Int, buffer : Int) : Unit;
export extern def push_uniform_raw(device : Int, slot : Int, bytes : String) : Unit;
export extern def dispatch_raw(device : Int, x : Int, y : Int, z : Int) : Unit;
export extern def blit_texture_raw(device : Int, texture : Int) : Unit;
export extern def end_frame_raw(device : Int) : Unit;
```

说明：

- 这是草案，具体函数名和参数会在实现时按 `ui.sdl` 的风格收敛；native 边界传标量、String、`Int` 句柄和受约束的 `Tensor[F32, ...]` 参数。
- 高层 `plasma.launch(grid, args...)` 是编译器生成的宿主 wrapper。它读取 `.spv.json`，按 `parameters` 顺序调用 `bind_tensor_read_raw` / `bind_tensor_write_raw`、`push_uniform_raw`、`dispatch_raw`，并在提交后把 `var Tensor` 下载回宿主。
- Tensor 参数在 native 侧对应 `MLG_EXT_TENSOR`（只读）或 `MLG_EXT_MUT_TENSOR`（`var`）；扩展从 `MLGTensorView` 上传/下载，不保留宿主指针。`MUT_TENSOR` 的写入由 VM 在调用成功后 bump storage version。
- `bind_tensor_read_raw` / `bind_tensor_write_raw` 的 `slot` 是清单里的 binding；同类别内按参数顺序分配，不是用户注解。扩展内部按调用顺序暂存，结束时统一 submit，不需要可变参数 ABI。
- SDL_GPU 的 compute pipeline 创建接口本身接收 SPIR-V 代码和资源计数，没有独立的 compute shader 对象；所以第一版直接暴露 `create_compute_pipeline_raw`。图形阶段再增加 `create_shader_raw` + graphics pipeline。
- `spv` 接收字节而不是路径，扩展不依赖文件系统；宿主用 `std.fs.read_text` 读取 `.spv`。也可以再加一个按路径读取的便利包装。
- `num_*` 来自清单，避免扩展解析 JSON；宿主 Mulang 侧读取清单后传计数。
- `begin_frame` / `end_frame` 把 command buffer 的生命周期收在扩展内；第一版单线程、同步提交，不做多帧并行。
- `bind_storage_buffer_raw` / `bind_tensor_*` 的绑定信息直接来自清单；扩展不重新解释资源分类。
- `blit_texture_raw` 用于把 RGBA32F 纹理 blit 到 swapchain；第一版不写 fragment shader。
- 纹理创建、上传等 API 在实现阶段补齐；上面的 surface 只覆盖 compute demo 所需。

### 10.3 pipeline 编排清单（高层 DSL 阶段）

早期版本中由 runtime `pipeline instantiator` 承担的编排职责，在 SDL_GPU 路线中改由宿主 Mulang 代码 + 清单扩展承担。`@gpu_dsl` 落地时，清单在 kernel 级字段之外增加 pipeline 级段落：

```text
PipelineManifest {
  pipeline_export_name
  input_signature, output_signature     # 形状与 dtype
  dispatches : [ DispatchRef ]          # 每项引用一个 stage 的 .spv + 清单
  intermediate_buffers                  # 中间 buffer 的元素类型与大小
  barriers                              # stage 间同步要求
  stream / queue 约束                   # SetStream / SetQueue 的落点
}
```

要点：

- SPIR-V 只承载 stage 级 kernel 代码；`Pipeline` 导出对应“宿主侧执行计划”，不是单个 shader。一个 stage 实例对应一个 SPIR-V compute entry；一条 pipeline 对应一串 dispatch 与 barrier。
- 中间值是否物化、哪些 intermediate 可以复用，由 pipeline 清单决定，不在 codegen 前抹平成“大 kernel”。
- 宿主按清单依次 `bind_pipeline` / `bind_storage_buffer` / `dispatch`，并在 dispatch 之间插入同步；第一版串行提交即可满足。

### 10.4 句柄与生命周期

沿用 `ui.sdl` 的模式：

```text
Mulang record { handle : Int }
        |
        v
gpu_sdl registry: handle -> SDL_GPUDevice* / SDL_Window* / SDL_GPUShader* ...
```

- 句柄在扩展内分配，0 保留为失败/无效。
- 所有资源显式销毁；第一版不依赖 GC finalizer。
- `destroy_device` 前必须销毁其子资源；扩展可以做兜底检查并报错，不静默泄漏。
- window / swapchain 操作限制在主线程；compute-only 的 buffer 测试可以在无窗口路径运行。
- 扩展内部不保存 Mulang 对象指针，不回调 VM。

### 10.5 宿主示例

#### 10.5.1 自动映射路径（推荐）

```mulang
module plasma_app;

import std.tensor as tensor;
import plasma.host as plasma;

def main() {
    val pixels = tensor.zeros[F32, 540, 960, 4]();
    plasma.launch((120, 68), pixels, plasma.Params(960, 540, 0.0f));
    # pixels 已被写回；没有 create_buffer / upload / download
}
```

`plasma.launch` 是编译器生成的宿主 wrapper，读取 `.spv.json`：

- 只读 `Tensor` 参数自动 upload，不 download；
- `var Tensor` 参数 upload + dispatch + download；
- `record` / 标量参数由 wrapper 按清单 offset 打包成 uniform bytes；
- 后续传入设备常驻 `Value[Tensor]` 时走零拷贝路径，不触发 upload/download；这依赖 Vulkan resident backend。
- 用户代码不接触 device buffer、binding slot 或 command buffer。

#### 10.5.2 低层 raw 路径

下面是扩展实现和特殊场景使用的低层形状，不是普通用户需要写的代码：

```mulang
module plasma_app;

import std.fs as fs;
import std.binary as bin;
import std.string as str;
import gpu.sdl as gpu;

def uniform_bytes(width : Int, height : Int, time : Float) : String {
    val w = str.substring(bin.int64_le(width), 0, 4);
    val h = str.substring(bin.int64_le(height), 0, 4);
    val t = bin.float32_le(time);
    val pad = bin.byte(0) + bin.byte(0) + bin.byte(0) + bin.byte(0);
    return w + h + t + pad;
}

def main() {
    val device = gpu.create_device(true);
    val window = gpu.create_window(device, "plasma", 960, 540);
    val spv = fs.read_text("build/plasma.spv");
    val pipeline = gpu.create_compute_pipeline(device, spv, "main", 8, 8, 1, 1, 0, 1);
    val buffer = gpu.create_buffer(device, 960 * 540 * 4 * 4, gpu.buffer_compute_write());
    val texture = gpu.create_texture_rgba32f(device, 960, 540);

    gpu.begin_frame(device, window);
    gpu.bind_pipeline(device, pipeline);
    gpu.bind_storage_buffer(device, 1, 0, buffer);
    gpu.push_uniform(device, 0, uniform_bytes(960, 540, 0.0f));
    gpu.dispatch(device, 120, 68, 1);
    gpu.end_frame(device);

    gpu.read_buffer_into_texture(device, buffer, texture);
    gpu.blit_texture(device, texture);
    gpu.present(device, window);
}
```

这段是 API 形状示意，不是可运行代码；实际实现会把“读回 buffer、上传纹理、blit、present”合并成更少的同步调用，避免每帧两次往返。第一版正确性优先，性能优化放到 storage texture 阶段。

### 10.6 无头测试

- compute-only 测试不创建 window：`create_device` -> pipeline -> Tensor bind -> dispatch -> download。
- Tensor 参数 roundtrip：构造 Host `Tensor[F32]`，经 `plasma.launch` 写入 pattern，比较下载后的值；覆盖只读输入（只 upload）和 `var` 输出（upload + download）。
- compute 三角形样例（向图像 buffer 写入三角形，每个 invocation 负责一个像素，用边函数判断内部/外部）保留为无头 compute 测试：它覆盖 storage buffer、dispatch、workgroup、uniform 关键路径，又不需要图形管线。
- CI 没有 Vulkan 设备时，`SDL_CreateGPUDevice` 失败，测试按现有 SDL 测试的方式跳过，不把失败当语言错误。
- 有 lavapipe / 软件 Vulkan 时，可以用 `SDL_VIDEODRIVER=dummy` 跑完整 compute 路径。
- 图形 demo 需要真实窗口或离屏 surface，放到后续阶段。

## 11. 高层 GPU DSL（@gpu_dsl）

本节整体保留早期版本的设计结论，只把终点接到 GPU 字节码接口，并把示例 dtype 改为现行拼写。`@gpu_dsl` 在 `@shader` 链路（M0—M4）打通后再实现（M5+）。

### 11.1 目标与哲学

核心目标：

- 用 Mulang 语法描述 Tensor 计算与 pipeline 结构；
- DSL 作为独立文件存在，天然支持分离编译；
- 利用现有 `Tensor[DType, ...]` 形状类型在编译期检查 shape / dtype 相容性。

设计哲学：

- **类型驱动的静态验证**：不模仿“shape / tile 错误留到运行期”的风格；tile 大小、张量 shape、stage 输入输出、pipeline 组合兼容性、调度资源来源空间都尽量在类型层可见，编译期报错。典型希望在编译期发现的错误：matmul 两侧维度不匹配、attention 的 head/seq/hidden 不匹配、gather/scatter 的 index shape 不匹配、`stage1 >> stage2` 接口类型不一致、调度函数引用了错误大小的 tile。
- **显式调度即 target-specific**：block/warp/thread 绑定、shared memory 分配、async copy、barrier、tensorize、DMA/queue/stream 排布，只要显式写出就绑定具体 target；调度不是 hint，而是程序的一部分。
- **严格验证、明确失败、不静默降级**：调度超出目标约束（shared memory 超预算、维度不合法、intrinsic 不支持、barrier 组合非法）一律报错；不自动降 tile、不自动关闭 tensorize、不静默换保守 kernel。

### 11.2 两层语义：`|>` 与 `>>`

- `|>`：stage 内部的数据流与算子组合。`x |> f |> g` 等价于 `g(f(x))`，只在 stage body 内部使用，左值是 Tensor/Tile 值，右值是单输入算子或 operator fragment。
- `>>`：stage 与 stage 之间的 pipeline 组合，**结果不再是普通函数复合，而是显式的 `Pipeline`**。

`>>` 不能只表示普通函数复合的原因：pipeline 有几级 stage、边界在哪里、每级输入输出 Tensor 类型、哪些中间值要物化、哪些边界是显式 barrier、哪些阶段映射到不同 stream/queue——这些信息是 lowering 必须保留的。

形式化类型规则（`Γ ⊢ e : T` 记号）：

```text
T-Compose-SS:  Γ ⊢ s1 : Stage[A, B]   Γ ⊢ s2 : Stage[B, C]
               --------------------------------------------
               Γ ⊢ s1 >> s2 : Pipeline[A, C]

T-Compose-PS:  Γ ⊢ p : Pipeline[A, B]  Γ ⊢ s : Stage[B, C]
               ---------------------------------------------
               Γ ⊢ p >> s : Pipeline[A, C]

T-Compose-SP:  Γ ⊢ s : Stage[A, B]    Γ ⊢ p : Pipeline[B, C]
               ---------------------------------------------
               Γ ⊢ s >> p : Pipeline[A, C]

T-Compose-PP:  Γ ⊢ p1 : Pipeline[A, B] Γ ⊢ p2 : Pipeline[B, C]
               ------------------------------------------------
               Γ ⊢ p1 >> p2 : Pipeline[A, C]

失败规则:      Γ ⊢ s1 : Stage[A, B]   Γ ⊢ s2 : Stage[C, D]   B ≠ C
               -----------------------------------------------------
               Γ ⊢ s1 >> s2 : type error
```

关键点：`>>` 的结果总是 `Pipeline`，不退化成 `A -> C`。stage 边界保留在类型层与 IR 层，后端直接看到 pipeline 拓扑。

`>>` 定义为显式硬边界：第一版不做跨 `>>` 自动融合；后续优化通过显式的 `fuse` / `inline_stage` / `materialize` / `barrier` 引入，不把这些语义混进 `>>` 本身。

文件模式决定 `>>` 语义：普通文件中 `>>` 维持现有行为；`@gpu_dsl` 文件中 `>>` 是 pipeline 构造器，两侧必须是 `Stage` 或 `Pipeline`，普通 `A -> B` 函数直接用于 `>>` 报错。这比同一文件内上下文猜测更稳定、更容易诊断。

### 11.3 Stage 与 Pipeline 类型

- `Stage[In, Out]`：单输入、单输出的数据流阶段，可编译的边界单元。主数据流接口保持单输入单输出；权重、bias、常量张量通过构造期参数绑定（captures）进入。stage 内部保持纯语义或受控 effect，只允许可分析的 Tensor / scalar / meta 运算；禁止任意 I/O 与宿主副作用、不可静态分析的递归；动态控制流受限或降级到可分析 IR。
- `Pipeline[In, Out]`：由一个或多个 Stage 串接而成的显式 pipeline，保留 stage 列表与边界，是后端 lowering 的直接输入，不自动退化成单个大函数。
- `Stage` / `Pipeline` 是 DSL 的一等图节点类型，不是普通函数别名；它们在 codegen 前被消解为 artifact manifest，不会出现在 SPIR-V module 的 type section。

### 11.4 声明与注解

```mulang
@gpu_dsl
module linear_pipeline;
```

- 文件级 `@gpu_dsl` 是模式开关；建议双重标识：文件名 `*.gpu.ms` + 文件头注解（文件名便于工具链识别，注解防止误编译）。可选参数：`target`（默认目标，首版只有 `"vulkan"`）、`emit`、`separate_compile`。
- `@stage def` 声明 stage 构造器：复用现有 `def` 语法，返回类型必须显式写成 `Stage[In, Out]`。多参数通过外层绑定形成单输入 stage，不做多输入主数据流。
- `@model def`（或 `@gpu_dsl` 文件里可靠区分时的普通 `def`）声明模型层函数，必须显式写出张量返回类型。
- `@pipeline` 可选标注 pipeline 导出常量；没有它时，表达式类型是 `Pipeline[...]` 也合法。
- `@target("...")` + `@schedule_for("gemm")` 声明某逻辑模型的 target-specific 调度实现：不含显式调度的高层 model/stage 可以不写 `@target`；一旦进入显式调度函数，`@target` 必填；同一逻辑模型可有多个 target 版本；当前编译目标没有匹配实现时报错。
- 不新增 `model def` / `schedule def` / `stage def` 关键字组合。

导出规则：`@gpu_dsl` 文件重点导出 `Stage[...]`、`Pipeline[...]`、shape 常量与调度元数据，不鼓励导出任意普通宿主函数；宿主侧看到的主要是签名。分离编译工作流：`mlc --gpu-dsl --target <target> -c foo.gpu.ms` 单独编译，产物携带导出符号、tensor 签名与 pipeline 清单；宿主模块只通过导出签名引用 pipeline，链接阶段再组合。

### 11.5 两层语言分层

- **model-oriented 层**：张量类型与 shape、高层算子语义、stage/pipeline 逻辑结构、dense/sparse/gather/scatter 模型计算。只负责“算什么”。不出现 shared memory、register fragment、async copy、barrier、block/warp/thread binding。
- **target-specific 调度层**：数据装载到哪级存储、哪些步骤允许预取、哪里必须等待、资源何时释放、stage 间如何 pipeline、block/warp/thread/stream/DMA 结构。只要涉及显式调度就必须带 `@target(...)`。

两层通过类型隔开：model 层用 `Tensor[...]` / `SparseTensor[...]` / `Tile[...]`；调度层用 `Shared[T]` / `Reg[T]` / `Async[T]` / `Local[T]` 资源类型。代码中出现 `Shared` / `Reg` / `Async` 即意味着进入 target-specific 调度世界。

**类型化资源对象**（不引入新语法，复用 `var`、类型注解、方法调用）：

| 类型 | 含义 | SPIR-V 落点 |
|---|---|---|
| `Tile[...]` | 逻辑/视图层 tile | 最终落到 StorageBuffer、Workgroup、SSA fragment 或协作矩阵 operand |
| `Shared[T]` | 片上共享存储资源 | `Workgroup` storage class |
| `Reg[T]` | 寄存器级资源 / fragment | SSA value，必要时 `Function` 临时变量 |
| `Async[T]` | 未完成的异步加载/预取结果 | 不是 storage class，是调度/时序语义；实现取决于 target feature |
| `Local[T]` / 局部临时 | 函数私有 | `Function` 或 `Private` |

调度 API 风格：`tile(...)`、`value.load_shared()`、`value.load_reg()`、`value.prefetch_shared() -> Async[Shared[...]]`、`future.wait() -> Shared[...]`、`value.release()`、`barrier()`。

**同名方法的 receiver 分派**：`Tile::load_reg()`（global memory 直接进寄存器，对应 `LoadRegFromGlobal`）与 `Shared::load_reg()`（shared memory 进寄存器，对应 `LoadRegFromShared`）不是同一个原语。表面 API 同名，类型语义、IR 节点、来源空间、同步规则、lowering 结果都必须区分，不能在编译器内部抹平成“泛化 load_reg 再猜来源”。

### 11.6 算子集合

model 层不只围绕 dense matmul 设计：

- **primitive op**：`matmul`、`reduce`、`broadcast`、`reshape`、`transpose`、`slice` / `tile`、`gather`、`scatter`、`scatter_add`、`sparse_matmul`。
- **composite op**：`attention`、`relu`、`gelu`、`softmax`、`rmsnorm`、`layernorm`、`ffn`、`moe_dispatch`、`moe_combine`。可保留为一等算子，也可在 lowering 中展开为 primitive 图。
- **稀疏与重排**：`SparseTensor[DType, Format, ...]`、`IndexTensor[DType, ...]`、`Tile[DType, ...]` 让 sparse 结构与索引语义在 model 层可见；调度层只负责搬运与执行，不重新发明算子语义。

### 11.7 示例：2x2 分块 MatMul 的两层写法

model 层（注意 dtype 用现行 enum case 拼写）：

```mulang
@model
def mm2x2(
  a : Tensor[F32, 256, 128],
  b : Tensor[F32, 128, 256]
) -> Tensor[F32, 256, 256] {
  var a11 : Tile[F32, 128, 128] = upper_half(a);
  var a12 : Tile[F32, 128, 128] = lower_half(a);
  var b11 : Tile[F32, 128, 128] = left_half(b);
  var b12 : Tile[F32, 128, 128] = right_half(b);

  var c11 = matmul(a11, b11);
  var c12 = matmul(a11, b12);
  var c21 = matmul(a12, b11);
  var c22 = matmul(a12, b12);

  return stitch_2x2(c11, c12, c21, c22);
}
```

这一层只有逻辑 tile 与模型计算语义，没有 shared memory / reg / async copy / barrier。

target-specific 调度层：

```mulang
@target("vulkan")
@schedule_for("mm2x2")
def mm2x2_vk(
  a11 : Tile[F32, 128, 128],
  a12 : Tile[F32, 128, 128],
  b11 : Tile[F32, 128, 128],
  b12 : Tile[F32, 128, 128]
) {
  var b12_prefetch : Async[Shared[Tile[F32, 128, 128]]];
  var a12_prefetch : Async[Shared[Tile[F32, 128, 128]]];

  def stage1() {
    var sa11 : Shared[Tile[F32, 128, 128]] = a11.load_shared();
    var sb11 : Shared[Tile[F32, 128, 128]] = b11.load_shared();
    b12_prefetch = b12.prefetch_shared();
    var ra11 : Reg[Tile[F32, 128, 128]] = sa11.load_reg();
    var rb11 : Reg[Tile[F32, 128, 128]] = sb11.load_reg();
    c11 = matmul(ra11, rb11);
  }

  def stage2() {
    a12_prefetch = a12.prefetch_shared();
    var sb12 : Shared[Tile[F32, 128, 128]] = b12_prefetch.wait();
    var rb12 : Reg[Tile[F32, 128, 128]] = sb12.load_reg();
    var ra11 : Reg[Tile[F32, 128, 128]] = a11.load_reg();
    c12 = matmul(ra11, rb12);
    ra11.release();
  }

  def stage3() {
    var sa12 : Shared[Tile[F32, 128, 128]] = a12_prefetch.wait();
    var ra12 : Reg[Tile[F32, 128, 128]] = sa12.load_reg();
    var rb11 : Reg[Tile[F32, 128, 128]] = b11.load_reg();
    c21 = matmul(ra12, rb11);
    rb11.release();
  }

  def stage4() {
    var ra12 : Reg[Tile[F32, 128, 128]] = a12.load_reg();
    var rb12 : Reg[Tile[F32, 128, 128]] = b12.load_reg();
    c22 = matmul(ra12, rb12);
  }

  return stage1 >> stage2 >> stage3 >> stage4;
}
```

（`Async` / `prefetch` 原语在 Vulkan baseline 上按第 7.7 节显式报错；此例展示目标语言的完整形态，首个可运行 target 上的调度子集以第 14 节验证链为准。）

三个原则：逻辑 view 与 target-local 资源必须区分；调度动作用普通方法调用表达；`stage1 >> stage2 >> ...` 仍是 pipeline 核心组合方式。

其它讨论样例（GEMM+bias+ReLU 融合、block attention 在线 softmax、gather/scatter_add、sparse matmul）保留早期版本的讨论点：composite op 是否留在 model 层、`Accum[T]` 是否需要独立类型、`IndexTensor` 与普通 `Tensor[I32, ...]` 是否区分、sparse format 是否严格进类型、`scatter_add` 是否必须进入 effect-aware IR、调度层是否需要显式原子写回原语。这些在 DSL 实现阶段逐项决议，不预先固定。

## 12. DSL 分层 IR

### 12.0 总体分层与裁决

四层 IR 结构保留；唯一改动是第四层的输出目标（裁决 #1）：

```text
@gpu_dsl source
  -> Pipeline IR            （stage 如何连接）
  -> Stage Tensor IR        （stage 内算什么）
  -> TargetSchedule IR      （该 target 上怎么执行）
  -> Lower IR（TIR-like）    （把显式调度机械展开成低层结构）
  -> GPU 字节码 .mgbc       【改动：原为直接 SPIR-V codegen】
  -> C++ 后端 -> SPIR-V
```

为什么第一层不能直接是 TIR 式 loop IR：文件级编译单元、Stage/Pipeline、`>>` 显式边界、stage 内 operator flow 这些结构如果一开始就降到 loop IR，会过早丢失边界来源（哪些边界来自用户写下的 `>>`）、物化位置和调度归属层级。为什么不能只有单层低层 IR：stage 边界被过早抹平、难以表达 `Pipeline` 独立导出、难以支持 NPU 类 dataflow/DMA 后端、难以在 stage 层做 backend-independent 分析。

分离编译固化与导出的层不是最低层 Lower IR，而是 `GpuModule` / `StageDef` / `PipelineDef` / 类型签名 / 目标信息 / 可选 TargetSchedule：这层更稳定，适合跨版本、跨后端的中间产物与链接输入。Lower IR 与 GPU 字节码更适合具体 target 的后端缓存。

### 12.1 Pipeline IR 与单态化

顶层结构：

```text
GpuModule
  - module_name        # 对应 @gpu_dsl 文件模块名
  - target             # 来自 @gpu_dsl(target = ...)
  - exports            # 导出的 stage / pipeline 符号
  - constants
  - stage_defs
  - pipeline_defs

StageDef
  - stage_id, name
  - generic_params
  - captures           # 构造期绑定的权重 / bias / meta 参数
  - input_param, input_ty, output_ty
  - body : StageGraph
  - target_schedule : TargetSchedule option   # 调度附着在 stage 级
  - attrs, provenance

PipelineDef
  - pipeline_id, name
  - input_ty, output_ty
  - items : [PipelineStage | PipelineBarrier | PipelineMaterialize]
  - attrs, provenance
```

类型系统显式保留：`ScalarType`、`TensorType(dtype, shape, layout?)`、`StageType(in, out)`、`PipelineType(in, out)`、`TupleType`、`IndexType`。`TensorType.shape` 保留符号表达式（`DimConst` / `DimVar` / `DimAdd` / `DimMul` / `DimDiv` / `DimMax`），不立刻常量化。

`PipelineItem` 不只含 `StageRef`，是为显式 `barrier` / `materialize` 预留扩展空间；第一版只启用 `PipelineStage`。

类型检查后的不变量：

- 每个 `PipelineDef.items` 至少一个 `PipelineStage`；相邻 stage 输出/输入类型一致；pipeline 首尾类型与声明一致。
- `StageDef.body` 不得引用未声明 capture；applied stage 必须引用同模块内可见的 `StageDef`。

后续 lowering 不再重复语义合法性判断，只做目标相关变换。

**单态化**：进入 codegen 前先把编译单元实例化——每个 stage 实例得到 `stage_instance_id`、`entry_name`、实例化后的输入/输出类型、capture 绑定、stage graph 与 schedule；每条 pipeline 得到实例化后的 item 序列（`DispatchStage` / `PipelineBarrier`）。与 kernel 代码生成相关的 rank、dtype、tile 形状、schedule 参数必须在 codegen 前固定；运行期动态量尽量小（dispatch extent、动态边界、少量 offset/length），不支持完全动态 rank、完全动态 stride 推导或 shape symbolic runtime 解释。GPU 字节码生成器与 C++ 后端只吃单态化后的 stage，不处理高层泛型实例化。

### 12.2 Stage Tensor IR

SSA 风格数据流图：

```text
StageGraph { inputs, captures, nodes, outputs, attrs }

TensorNodeKind =
  InputNode | ConstNode
  | ElementWiseNode(op, inputs)
  | BroadcastNode(input, out_shape)
  | ReduceNode(op, input, axes, keepdims)
  | MatMulNode(lhs, rhs, transpose_lhs, transpose_rhs, acc_dtype?)
  | ReshapeNode | TransposeNode(perm) | SliceNode | ConcatNode(axis)
  | CustomCallNode(callee, args, effects)
```

节点带显式 `result : ValueDef` 与最小充分语义字段，便于 shape inference、fusibility 分析与多目标 lowering。`CustomCallNode.effects` 非 pure 时该 stage 默认不可跨边界融合。

不变量：`nodes` 拓扑有序；每个 `ValueRef` 单一定义；`outputs` 只引用 inputs/captures/已有节点；每个节点结果类型在该层可确定。

这一层不决定 tile 大小、block/thread 绑定、async copy 策略、double buffering——同一个算子图可以映射到 GPU thread block + shared memory、NPU DMA + local SRAM、vendor kernel 等不同策略，过早降 loop IR 会把高层张量语义埋掉。

### 12.3 TargetSchedule IR

显式调度程序 ADT（不是 hint 集合）：

```text
TargetSchedule { target, attrs, items : [ScheduleStmt] }

ScheduleStmt =
  SetGrid | SetBlock | SetWarp
  | Split(axis, factors) | Reorder(axes) | Bind(axis, binding)
  | Allocate(name, ty, scope)          # scope: global/shared/local/register/sram
  | CacheRead(tensor, scope, layout?) | CacheWrite(tensor, scope, layout?)
  | LoadRegFromGlobal | LoadRegFromShared | LoadSharedFromGlobal | PrefetchSharedFromGlobal
  | AsyncCopy(dst, src, region?)
  | Barrier(kind) | DoubleBuffer(buffer?)
  | Tensorize(intrinsic) | Vectorize(axis, width) | Unroll(axis, factor?)
  | SetStream(stream_id) | SetQueue(queue_id)
```

装载类原语把来源空间编码进 IR（`Tile::load_reg()` 与 `Shared::load_reg()` 对应不同节点），表面 API 同名但 typechecker 与 IR 必须区分。

附着位置：真正的 kernel 调度附着在 stage 级（`StageDef.target_schedule`）；模块级只保留默认 target、target family、可见 intrinsic 集合；pipeline 级只保留 materialize、pipeline barrier、inter-stage stream/queue 约束。

**验证，而不是 resolution**：流程是 `Stage Tensor IR + TargetSchedule IR -> target verification -> target lowering -> Lower IR`。verification 负责目标能力、shared memory/SRAM 预算、block/thread 限制、intrinsic 支持性、对齐与 layout、barrier/async copy 合法性、显式分配生命周期、receiver 装载原语合法性；失败即报错。不负责归一化成更小 tile、自动关掉 tensorize、自动改写保守实现——不采用“用户给意图、编译器猜实现、资源不够自动退化”的 hint 风格，因为那会让性能不可预测、写下的调度与实际执行不一致。

调度原语到 GPU 字节码 / SPIR-V 的映射见第 7.7 节。首版 vulkan baseline 支持的调度子集：`SetBlock`、`Bind`、`Allocate(shared/local/register)`、`Barrier`、`CacheRead/CacheWrite` 的展开式 lowering、`DoubleBuffer`；`SetWarp` / `Tensorize` / `AsyncCopy` 显式报不支持。

### 12.4 Lower IR（TIR-like）

最接近 codegen 的内部表示，codegen 友好而非优化器友好：

```text
LowerFunc { name, params(buffers, descriptor 绑定), local_size, body }

Stmt = Seq | Let | StoreBuffer(buffer, indices, value)
     | If(cond, then, else?) | For(iv, min, extent, kind, body)   # serial/parallel/vectorized/unrolled/thread_binding
     | Barrier(kind) | Return

Expr = Var | IntImm | FloatImm | Bool
     | BufferLoad(buffer, indices) | Binary(op, l, r) | Select
     | Builtin(GlobalInvocationId.x/y/z, LocalInvocationId.*, WorkgroupId.*)
     | CallIntrinsic(name, args)
```

进入 Lower IR 前必须满足：所有 tensor 访问已转成显式 buffer 访问、memory space 确定、loop/binding 明确、schedule feature gate 验证完成、控制流结构化。此时到 GPU 字节码的生成是机械映射，不再做高层推理。

NPU 分叉：`Pipeline IR` 与 `Stage Tensor IR` 是 GPU/NPU 统一高层入口；GPU 走 TIR-like Lower IR → GPU 字节码；NPU 将来可走 dataflow/DMA-oriented Lower IR 与对应后端，高层结构不变。

### 12.5 建议模块（替代早期 OCaml 草案）

DSL 层未来落在 Mulang 自举编译器内（裁决 #2），建议：

```text
new_compiler/gpu/pipeline_ir.ms    # GpuModule / StageDef / PipelineDef
new_compiler/gpu/stage_ir.ms       # StageGraph / TensorNode
new_compiler/gpu/schedule_ir.ms    # TargetSchedule ADT
new_compiler/gpu/lower.ms          # Lower IR 与 target lowering
new_compiler/gpu/bytecode_gen.ms   # Lower IR -> GPU 字节码（复用 shader 字节码编码器）
new_compiler/gpu/manifest.ms       # pipeline 编排清单生成
```

错误类型显式区分：不支持的 dtype、不支持的调度原语、不支持的目标 feature、非法 local size、shared memory 超预算、非法存储映射、非法 lowering——与“严格验证、明确失败”哲学一致。

## 13. Tensor 参数 ABI（@shader entry 与 DSL stage 共用）

`Tensor[DType, M, N]` 作为 entry 参数时不直接变成一个 SPIR-V 复合类型，而拆成数据平面与可选 metadata 平面：

```text
TensorArgABI {
  data_binding       # 通常一个 storage buffer binding
  element_type
  rank, shape, strides, offset
  access             # read_only | read_write
  host_upload        # 宿主 wrapper 是否需要 upload
  host_download      # 宿主 wrapper 是否需要 download
}
```

- `@shader` entry 的 `Tensor` 参数没有 `var` 时是 read-only，映射到 compute set 0；`var Tensor` 是 read-write，映射到 set 1。DSL stage 的输入、输出和 capture 使用同一 ABI，只是由 Pipeline/Stage IR 生成参数描述。
- shape/stride 全静态时直接 baked into codegen；存在运行期动态维度时进入 metadata block（uniform buffer；裁决 #4：不再用 push constants 承载，小 metadata 用 uniform，大 metadata 用 storage/uniform metadata block）。
- 输入/输出 tensor 与只读权重都走 storage buffer；小型只读标量/record 走合成 uniform block。Tensor 本身不塞进 uniform。
- 逻辑签名（entry 参数或 stage capture + 主输入输出）→ shader interface ABI（storage/uniform 绑定）→ pipeline 编排 ABI（清单 dispatch 计划）三层分离；`Stage` / `Pipeline` 在 codegen 前消解为 artifact manifest，不进入 SPIR-V type section。

### 13.1 宿主侧编组与自动搬运

编译器生成的宿主 wrapper（`plasma.launch`）读取 `.spv.json`，按参数顺序完成绑定：

- Host `Tensor` 通过 `MLG_EXT_TENSOR`（只读）或 `MLG_EXT_MUT_TENSOR`（`var`）传入。二者载荷都是借用的 `MLGTensorView`；该结构只描述 host 内存，扩展在调用期间 upload，返回后不保留指针。
- `MLG_EXT_MUT_TENSOR` 允许 staged writes；VM 在调用成功后对每个不同的 storage 恰好 bump 一次 version。扩展在写出前完成校验，失败不修改数据。
- 只读 Tensor：`host_upload = true`、`host_download = false`；`var Tensor`：两者都为 true。第一版每次 launch 都按这两个标志搬运，不做跨 launch 缓存。
- 设备常驻的 `Value[Tensor]` 走独立的 resident 路径，不把 GPU 地址塞进 `MLGTensorView`；Vulkan resident backend 落地后，wrapper 识别到 resident value 时跳过 upload/download。`Value[T]` 的现状见 [常驻设备 Tensor](tensor_resident.md)。
- wrapper 按清单里的参数顺序调用 `bind_tensor_read_raw` / `bind_tensor_write_raw`，不需要可变参数 native ABI；扩展内部暂存绑定，结束时统一 submit。

ABI 定义见 [external_abi.h](../../vm/include/mulang_vm/external_abi.h) 与 [backend.h](../../tensor/include/mulang_tensor/backend.h)；`MLGTensorView` 的 strides、offset、storage_elements 以元素为单位，`data` 指向 storage 起点。

### 13.2 与 Triton 的区别

Triton 的 kernel 参数是 device tensor 指针，launch 只传指针和 grid；它默认 tensor 已经在 device 上，不在 kernel launch 时自动做 H2D（官方 tutorial 直接断言 `x.device == DEVICE`，见 [Triton Vector Addition](https://triton-lang.org/main/getting-started/tutorials/01-vector-add.html)）。它的“自然”来自参数就是数据、grid 就是 launch 参数，而不是自动搬运。

Mulang 的 `@shader` 入口采用同样的参数形状，但提供两条语义不同的路径：

- Host `Tensor[...]`：wrapper 自动 upload/download，用户不写转换代码；物理拷贝仍然发生。
- 设备常驻 `Value[Tensor[...]]`：零拷贝，前提是数据已经在对应设备上；这是后续 Vulkan resident backend 的目标。

不能把“自动拷贝”说成“没有传输”；也不能把 host `Tensor` 直接当成 device pointer 使用。两条路径在类型和清单上必须区分，避免把 host view 误传给 GPU。

### 13.3 限制

- 第一版要求连续 Tensor；非连续输入由 wrapper repack 或明确拒绝，输出必须连续。
- 入口 Tensor dtype 首版建议只开放 `F32`；`I64` / `BF16` 显式拒绝或由宿主转换，不静默截断（第 8 节）。
- 同一个 Tensor 作为多个参数时检测别名；读写别名默认拒绝。
- 动态 shape/stride 进入 metadata；静态 shape 直接 baked。运行期 shape 与类型声明不一致时报错。
- `var Tensor` 默认 upload + download；如果后续能证明 shader 全写，可跳过 upload，但第一版不做这个优化。

## 14. 验证链路

四层验证映射到统一架构，全部显式失败：

| 层 | 内容 | 承担者 |
|---|---|---|
| DSL 语义验证 | Stage/Pipeline 类型兼容、tensor shape/dtype 合法、stage 输入输出匹配、`>>` 边界一致 | DSL 前端（共享 typechecker + Pipeline IR 不变量） |
| TargetSchedule 验证 | workgroup 约束、shared memory 预算、alignment/layout、subgroup/tensorize 支持性、barrier 合法性、资源来源空间 | DSL 前端 target verifier（对 `@shader` 是 GPU 目标检查，第 6.4 节） |
| 字节码结构验证 | 版本与边界、ID/类型引用、寄存器定义使用、操作数类型、调用签名、控制流、资源权限 | C++ 验证器（第 6.5 节） |
| SPIR-V / Vulkan target 验证 | 模块结构、capability 组合、storage class、结构化控制流、descriptor/push/local size 限制 | `spirv-val`（专项 CI）+ 清单与设备能力对齐 |

## 15. 分阶段实现

### M0：注解语法与 AST

- lexer 增加 `@`；parser 增加 `SAnnotated` / `Annotation` / `AnnArg`。
- linker、typechecker、codegen 拆开 `SAnnotated`；普通文件对 GPU 注解报错。
- 测试：注解位置、重复、未知、参数类型、`@shader` 检测。

验收：现有 `bin/tau test` 全部通过；`bootstrap/build.sh` 仍能完成两轮自举。

### M1a：共享前端接入与 GPU 字节码（无 GPU）

- `new_compiler/shader/annotation.ms`：注解校验（文件 / entry 元数据，不含数据资源注解）。
- `new_parser/typechecker.ms` 及类型支持模块：GPU 目标配置、entry 参数资源映射（`Tensor` / `var Tensor` / record / 标量）、固定宽度类型、向量与内建声明；复用现有类型推导与调用检查。
- `new_compiler/shader/target_check.ms`：GPU 子集、参数资源映射、只读写入、别名、entry 和调用图检查。
- `new_compiler/shader/bytecode.ms` / `codegen.ms`：GPU 字节码结构、参数资源描述、独立编码器与 lowering。
- `new_compiler/shader/pipeline.ms`：共享检查结果到 GPU 字节码的编排，并生成宿主 wrapper 所需的参数清单。
- 固化 GPU 字节码的 magic/version、section、类型、opcode、目标 profile 和源码位置格式，不变更 MLGB。
- `mlc --check-shader` / `--emit gpu-bytecode`。
- 测试：最小 compute、Tensor/record/标量参数、`var` 输出、类型推导、固定宽度整数范围、向量运算、if/while/break/continue、参数与错误诊断。

验收：`plasma.ms` 能生成确定性的 `.mgbc`，不需要 C++ SPIR-V 后端或 GPU；CPU 编译、自举与现有类型检查测试通过。固定宽度类型、Tensor dtype/shape 和 record 值/别名约束必须先明确。

### M1b：C++ GPU 字节码验证与 SPIR-V（无 GPU）

- 可选原生库/`mulang-spirv` 工具：GPU 字节码 reader、validator、layout、lowering、SPIR-V emitter、清单及文本 dump。
- 后端读取 `.mgbc`，不读取 Mulang 源码、不运行 CPU VM，也不依赖 SDL 或设备驱动。
- `mlc --emit spirv` / `--emit gpu-ir` 编排原生工具；缺少工具时诊断明确，CPU 编译与 M1a 导出仍可用。
- Mulang writer 与 C++ reader 使用共享格式 fixture 校验；测试损坏输入、未知版本、错误类型/调用、非法控制流和只读资源写入。
- 最小 compute、向量运算、循环、Tensor/record 参数与 helper 调用生成 SPIR-V；清单包含 `parameters`、shape/stride、`host_upload` / `host_download`；用 `spirv-val` 与 `spirv-dis` 检查，输出确定。

验收：直接执行 `mulang-spirv --input plasma.mgbc -o plasma.spv` 与一体化 `mlc --emit spirv` 得到相同 SPIR-V 与清单；SPIR-V 专项 CI 必须通过目标环境的 `spirv-val`。C++ 后端可独立构建、测试，不要求 GPU。

### M2：`gpu.sdl` compute 路径

- CMake 增加 `MULANG_VM_ENABLE_GPU`，打开 SDL_GPU / SDL_VULKAN。
- `vm/ext/gpu_sdl.cpp`：device、buffer、shader、compute pipeline、dispatch、readback；`bind_tensor_read_raw` / `bind_tensor_write_raw` 使用 `MLG_EXT_TENSOR` / `MLG_EXT_MUT_TENSOR` 自动 upload/download。
- `stdlib/gpu/sdl.ms`：record 包装、raw extern 与 Tensor 参数绑定。
- 生成宿主 wrapper（`plasma.launch`）或等价的清单驱动态 launcher；参数按清单顺序绑定，`var Tensor` 下载回宿主。
- 无头测试：只读 Tensor 输入、`var` Tensor 输出、`record` uniform、dispatch 写已知 pattern、下载比较；compute 三角形样例在此阶段接入。
- 失败时跳过，不影响无 Vulkan 环境。

验收：无窗口 compute 测试通过；Tensor 参数无需手写 buffer/upload/download；`SDL_GPU` 未启用时扩展不构建、调用点给出明确错误。

### M3：可视 demo 与清单驱动绑定

- 读取 `.spv.json` 的 `parameters`，自动生成 `num_*`、Tensor slot、uniform 大小和 upload/download 标志。
- compute 写 RGBA32F Tensor，wrapper 自动下载，宿主上传纹理并 blit 到窗口。
- 增加 `examples/shader/plasma.ms`、生成的宿主 wrapper 和运行脚本。
- 截图/无头帧测试。

验收：窗口显示 plasma；宿主只写 `plasma.launch((120,68), pixels, params)`，不写 buffer 或 upload/download；`GAME_FRAMES` 一类无头参数可退出并保存截图。

### M4：图形管线

- `@vertex` / `@fragment`；顶点输入 location 按参数顺序、fragment 输出 location 按返回 record 字段顺序自动分配。
- builtin 通过 `builtin.*` 读取；纹理/采样器由类型区分；只有插值模式保留可选注解。
- vertex buffer / index buffer / render pass / graphics pipeline。
- 经典三角形 demo。

验收：顶点/片元 SPIR-V 通过 Vulkan 验证；窗口渲染三角形；数据接口不要求手写 location/binding 注解。

### M5：高层 DSL 前端与分层 IR

- `@gpu_dsl` 文件模式、`@model` / `@stage` / `@pipeline` / `@target` / `@schedule_for` 注解语义。
- `Stage` / `Pipeline` 类型与 `>>` 组合规则接入共享 typechecker。
- Pipeline IR / Stage Tensor IR / TargetSchedule IR 与单态化。
- GPU 字节码扩展 Workgroup 分配与 barrier 指令族并固化编码（裁决 #9）。
- 多 entry、specialization constants、storage texture、sampler。
- 调试名剥离。

### M6：DSL lowering 与 pipeline 编排

- 单态化 stage 生成 `@shader` 源或直接生成 GPU 字节码。
- TargetSchedule 验证与 target lowering（首版调度子集，第 12.3 节）。
- pipeline 编排清单（第 10.3 节）与宿主 dispatch 计划。
- 单文件应用资源容器（magic + JSON 长度 + SPIR-V 长度）、增量缓存。
- 多目标 target 词表（cuda / musa / npu 的调度函数）按需评估；SPIR-V 路径之外不承诺。

## 16. 测试与验证

| 层次 | 测试 |
|---|---|
| 注解 parser | 位置、嵌套、重复、未知注解、参数类型、错误行列 |
| 共享 typechecker | CPU/GPU 共用的类型推导与调用错误、GPU 内建声明、I32 范围、现有 CPU 语义不回退 |
| GPU 目标检查 | entry 参数映射、Tensor/record/标量、`var` 输出、只读写入、dtype/shape、别名、递归、禁止构造、entry 约束；按 6.4.1 的 A/C/D 表建立正向与负向 fixture |
| GPU 字节码生成 | 类型/函数/参数资源引用、Tensor shape/stride、merge/continue 信息、源码位置、确定性、独立于 MLGB |
| C++ reader / validator | writer/reader fixture 一致、截断/溢出/坏 ID、未知版本/opcode、类型/调用/控制流/参数资源约束 |
| C++ SPIR-V 后端 | header、bound、ID 唯一、类型/常量去重、确定性；专项 CI 必须通过 `spirv-val` |
| 清单 | `parameters`、set/binding、shape/stride、offset/size、`host_upload`/`host_download` 与 emitter 一致；pipeline 段与 dispatch 计划一致 |
| 编排 | 一体化与两步编译结果相同、缺少原生后端、错误状态与原源码位置、临时文件清理 |
| 运行时 | Tensor 参数 roundtrip（只读输入、`var` 输出、record uniform、compute 三角形）、自动 upload/download、错误路径、无设备跳过 |
| 宿主 wrapper | 生成的 `plasma.launch` 与 raw API 结果一致；参数顺序、uniform 编码、`var` 下载正确 |
| DSL 层（M5+） | `>>` 类型规则四则与失败规则、单态化、调度验证（超预算/不支持原语/非法 barrier 均报错）、receiver 装载原语区分 |
| 自举 | `bootstrap/build.sh`、`bin/tau test`、现有 SDL 测试不回退 |
| 图形（后续） | 三角形像素、截图、验证层无错误 |

GPU 字节码的 golden 使用原生 `--dump` 产生的规范化文本，并保留最小二进制 fixture 验证跨语言格式；SPIR-V golden 使用 `spirv-dis` 的反汇编文本，另检查输出字节确定性。源码诊断从 GPU 字节码映射回原文件，避免只显示后端内部 ID。

## 17. 风险与待定项

1. **SPIR-V 1.0 与 storage buffer**：第一版用 `Uniform` + `BufferBlock`，不是更现代的 `StorageBuffer`。SDL 3.4+ 已可通过 `SDL_GPUVulkanOptions` 显式请求 1.1/1.2/1.3，但默认仍是 1.0；第一版不 opt-in，后续按需生成 `spv = "1.3"` 变体。
2. **SDL_GPU 绑定顺序**：set/binding 规则来自当前 vendored SDL 头文件。升级 SDL 时需要回归；建议在清单里记录 SDL 版本或 ABI 版本。
3. **std140 布局**：uniform 的 vec3/struct 对齐容易出错；第一版建议只允许标量和 vec4 作为 uniform 字段，或提供宿主侧编码器。
4. **没有 push constant**：小常量也要走 uniform buffer 和 `SDL_PushGPUComputeUniformData`；这会影响 API 设计，但比引入额外 Vulkan 路径简单。
5. **调试困难**：保留源码位置，M1b 提供 GPU 字节码 dump、SPIR-V 反汇编与可读清单；输入字节码验证和 `spirv-val` 覆盖不同边界。
6. **注解语法扩散**：`@` 一旦进入语言，后续可能被用于其他元数据。第一版严格限制在 `@shader` 文件，DSL 注解随 M5 白名单化开放。
7. **性能**：Function 变量 + load/store 的代码质量一般；第一版不追求性能，先保证正确性。
8. **跨平台**：SPIR-V 只在 Vulkan 后端有效；强制 `"vulkan"` 驱动意味着 D3D12/Metal 不支持。这是有意为之，不是缺陷。
9. **无越界检查**：`Tensor.get` / `Tensor.set` 不检查范围；错误 dispatch 可能读写越界。第一版依赖用户传对尺寸，后续可加 debug 边界。
10. **宿主/设备数据交换**：第一版通过 `MLG_EXT_TENSOR` / `MUT_TENSOR` 自动 upload/download，每次 launch 都拷贝；storage texture、跨 launch 缓存和设备常驻零拷贝放到后续。
11. **跨语言格式漂移**：Mulang writer 与 C++ reader 独立实现；以版本化格式、共享 fixture 和坏输入测试约束，不直接序列化 AST/VM 对象。
12. **共享前端的语义一致性**：Int64 不可静默缩窄为 I32，record 别名不可静默变为值复制；GPU 目标应拒绝不支持的语义。固定宽度类型、整数字面量推导与声明规则是 M1a 的前置工作。
13. **工具链分发**：C++ 编译工具需要随启用 SPIR-V 的开发工具链构建和分发，版本必须与字节码兼容；运行应用只分发 SPIR-V 和资源，不携带编译工具。
14. **DSL 未决问题**：tile/schedule/shape 多态、sparse format 类型化、effect-aware IR、多目标调度词表都留在 M5/M6 逐项决议；不因后端先行而预先固定。
15. **自动拷贝成本**：host Tensor 每次 launch 都 upload/download，可能成为瓶颈；第一版先保证正确性，后续在 ABI 暴露 storage version 后按版本缓存，或让用户改用 resident `Value[Tensor]`。不能把“自动拷贝”宣传成“零拷贝”。
16. **设备常驻 Tensor**：当前 `MLGTensorView` 只描述 host 内存，Vulkan resident backend 还没有；`Value[Tensor]` 的 CPU/MUSA 区域不能直接当作 Vulkan device pointer。需要独立 resident view 与生命周期/同步设计。
17. **dtype / 连续性 / 别名**：首版只开放 F32 Tensor，非连续输入需 repack 或拒绝，读写别名默认拒绝；这些是运行时校验点，不能静默降级。
18. **宿主 wrapper 生成**：`plasma.launch` 需要编译器生成固定 arity 的 wrapper（或等价的命令绑定）。参数顺序、uniform offset、`var` 下载标志必须与清单完全一致，否则会出现难查的 ABI 错位。

## 18. 需要确认的问题

架构已确定：共享 parser/typechecker；CPU 与 GPU 在字节码生成时分离；GPU 使用新的专用字节码；C++ 实现其验证、SPIR-V lowering 与 emitter；高层 DSL 经分层 IR 汇入同一字节码接口。下面是剩余的范围与接口问题。

1. 第一版是否接受 **compute-only**，用 compute + blit 做可视 demo？还是必须从 vertex/fragment 三角形开始？
2. 注解名用 `@shader`，还是复用已有的 `@gpu_dsl`？建议区分：`@shader` 是底层 kernel，`@gpu_dsl` 是高层 pipeline。
3. 运行时是否确定用 **SDL_GPU + 强制 Vulkan 驱动**，而不是直接 `SDL_Vulkan_CreateSurface` + 原生 Vulkan？前者代码量小得多，但资源绑定顺序受 SDL_GPU 约束。
4. 产物第一版用 `.spv` + `.json` 旁路文件，还是必须单文件打包？
5. 向量类型用 `Vec3` / `IVec3` 这种短名字，还是 `Vec3[Float]` 这种泛型写法？前者更接近 shader 习惯，后者更贴近现有类型系统。
6. 固定宽度整数暂写 `I32`，最终源码类型/转换拼写、整数字面量推导和跨目标支持范围如何定义？GPU 首版不改变现有 `Int` 的 64 位语义。
7. GPU 字节码后缀暂写 `.mgbc`，原生工具暂写 `mulang-spirv`；在格式表与工具入口实现前确认命名和版本兼容策略。
8. DSL 调度层是否首版就引入 `Async`/`prefetch` 语义原语（在 vulkan baseline 上显式报错），还是等到有可运行的异步拷贝路径再进语言？
9. `@shader` entry 的 Tensor dtype 首版是否只开放 `F32`？`I64` / `BF16` 是拒绝、宿主转换，还是在首版就加 dtype 映射？
10. 第一版优先做 host Tensor 自动 upload/download，还是同时做设备常驻 `Value[Tensor]` 零拷贝？前者易用但每次 launch 拷贝，后者需要 Vulkan resident backend。
11. 宿主 API 用编译器生成的 `plasma.launch` 固定 arity wrapper，还是用清单驱动的通用 launcher？前者类型安全、实现简单；后者无需为每个 shader 生成宿主代码。
12. `@compute` / `@workgroup_size` 是否保留为注解？如果连入口元数据也想去掉，可改成 `main` 命名约定 + 模块级 `val workgroup_size = (8,8,1)`；第一版建议先保留，减少语法变动。

M0、M1a、M1b 均可在无 GPU 的机器上开发与验证；先完成共享前端到 GPU 字节码、再完成 C++ 后端，最后接 SDL_GPU 运行路径；DSL 层在链路打通后实施。
