# MuLang 图形界面与 SDL 集成设计（v1 草案）

> 历史设计说明：Python 后端及其运行时现已退役；文中相关对照保留为设计背景，当前编译与执行使用 C++ VM。

本文档定义 MuLang 引入图形界面的第一版方案。当前建议以 **SDL3 + VM 外部 native 模块** 的方式落地，而不是把图形 API 直接硬编码进语言核心或 Python backend。

本文档重点回答以下问题：

- 为什么 SDL 是当前较合适的图形后端
- SDL 能力应该落在 VM 的哪一层
- MuLang 侧 API 应该长什么样
- SDL 句柄与 moving GC 应如何隔离
- 事件循环、渲染和资源生命周期如何组织

## 核心结论

一句话概括：

- **先只支持 VM backend**
- **先做 SDL3 最小图形模块**
- **通过外部 native 模块机制接入**
- **MuLang 堆里只放稳定句柄，不直接保存 SDL 指针**

也就是说，推荐路线不是：

- 给语言新增专门的 `window` / `canvas` 语法
- 在 Python backend 中直接拼 `pygame` 或 `tkinter`
- 把 `SDL_Window*` / `SDL_Renderer*` 直接塞进 GC heap

而是：

- 在编译期通过模块接口做静态类型检查
- 在运行期由 VM 装载 SDL 模块共享库
- 由模块内部管理真实 SDL 资源
- MuLang 程序通过受限 API 做窗口、事件和绘制

## 为什么选 SDL

SDL 的优点不是“功能最全”，而是它刚好适合 MuLang 当前阶段：

- 跨平台
- 文档完整
- 窗口、事件循环、2D 渲染能力够用
- 后续可以平滑扩展到音频、输入、纹理、字体
- 不强迫 MuLang 一开始就暴露 OpenGL/Vulkan 这类更底层抽象

对于 MuLang 这样的语言项目，SDL 最合适的定位是：

- **最小可用 GUI / 游戏循环宿主层**

而不是：

- 完整跨平台 UI toolkit

## 为什么不先做 Python backend 图形

当前项目虽然有 Python backend，但图形能力不应优先落在它上面。

原因：

- Python backend 更像转译执行路径，不是最终 runtime 边界
- 图形系统依赖稳定的事件循环、窗口生命周期和资源管理
- 一旦先做 Python 图形，再做 VM 图形，就会重复设计两套语义
- MuLang 真正需要的是“语言级图形模型”，而不是某个后端临时拼装出的效果

因此更稳的策略是：

- **先在 VM backend 建立语义**
- Python backend 后续再决定是降级、报错、还是另做适配

## 与外部 native 模块设计的关系

本方案默认建立在 [external_native_module.md](/home/mtuser/hinusDocs/inner_repo/mulang/doc/external_native_module.md) 之上。

也就是说：

- SDL 不应复用 `BuiltinFunctionObj`
- SDL 更适合通过 `ExternalFunctionObj` 或等价外部模块对象接入
- SDL 模块不直接暴露 VM 内部 `Obj*`
- VM 与 SDL 模块通过稳定 C ABI 通信

这样做的收益：

- SDL 集成不冻结 VM 内部对象布局
- moving GC 与宿主资源解耦
- 后续除了 SDL，还能接更多外部模块

## 设计目标

### 1. 让 MuLang 能写最小窗口程序

最低目标应包括：

- 创建窗口
- 轮询事件
- 清屏
- 画基础图元
- 提交一帧

### 2. 不破坏 VM 的对象模型

MuLang VM 当前仍然以对象引用为统一值表示，SDL 集成不应引入“裸指针值”。

### 3. 明确区分 VM 对象 与 宿主资源

SDL 的窗口、渲染器、纹理等都属于宿主资源，不应进入 copying heap。

### 4. 先支持最小图形循环，不追求完整 UI toolkit

v1 不尝试做：

- 控件系统
- 布局系统
- 文本编辑
- 声明式 GUI

## 非目标

v1 不试图解决：

- 通用跨平台桌面 UI 框架
- OpenGL / Vulkan 抽象统一
- 跨线程渲染
- 热重载资源管线
- 高级字体排版
- 全功能图像 / 音频 / 游戏引擎接口
- Python backend 与 VM backend 的完全一致图形语义

## 总体架构

推荐结构如下：

```text
MuLang 源码
  -> import ui.sdl
  -> 编译器读取 ui/sdl.ms 接口
  -> VM backend 记录 external symbol
  -> VM 首次使用 ui.sdl 时装载共享库
  -> SDL 模块初始化 SDL runtime
  -> MuLang 通过外部函数操作窗口 / 渲染器 / 事件
```

更细一点：

```text
MuLang object graph
  WindowHandleObj ----handle_id----> SDLResourceRegistry[handle_id]
                                       |
                                       +--> SDL_Window*
                                       +--> SDL_Renderer*
                                       +--> SDL_Texture*
                                       +--> other host resource
```

这里最重要的边界是：

- MuLang 堆里保存的是“稳定句柄”
- 真实 SDL 指针在 VM 外部 registry 中管理

## 为什么不能把 SDL 指针直接放进 GC heap

因为当前 VM 是 moving / copying 风格的 GC。

如果把宿主资源直接依附在 GC 对象本体上，会马上遇到这些问题：

- 对象地址不稳定
- from-space 丢弃不适合做复杂析构
- 宿主资源与 GC 内部细节耦合过深
- 后续外部模块 ABI 会被 VM 内部对象布局绑死

更稳的做法是：

- VM heap 中只放 `handle_id`
- `SDLResourceRegistry` 维护 `handle_id -> SDL 资源条目`
- GC 或显式 `destroy_*` 只回收 registry 条目

这个思路与 [runtime_memory.md](/home/mtuser/hinusDocs/inner_repo/mulang/doc/runtime_memory.md) 中 “对象包装 + 堆外资源 registry” 的设计完全一致。

## 模块命名建议

推荐提供单一模块：

```text
ui.sdl
```

不要直接叫 `std.sdl`，原因是它更像平台 / 图形子系统，而不是纯函数标准库。

未来可扩展为：

- `ui.sdl`
- `ui.ttf`
- `ui.image`
- `audio.sdl`

当前实现先把 TrueType 字体能力挂在 `ui.sdl` 内：

- `sdl.load_font(path, size) : Font`
- `sdl.destroy_font(font)`
- `sdl.draw_ttf_text(renderer, font, x, y, text)`

VM 扩展会在 CMake 中可选检测 `SDL3_ttf::SDL3_ttf`。检测到时启用真实 SDL_ttf 渲染；没有检测到时仍然构建 `ui.sdl`，但调用这些 TTF API 会返回 `SDL_ttf support is not enabled`。原有 `draw_text` 保持 5x7 bitmap 字体实现，继续作为无外部字体依赖的 fallback。

## v1 API 设计原则

### 1. API 必须小

先只暴露最少一组能力：

- 初始化
- 创建窗口
- 创建渲染器
- 拉取事件
- 清屏
- 画矩形
- present
- 销毁资源
- 延时

### 2. 优先轮询，不做回调注册

回调注册会引出：

- MuLang 闭包跨 native 边界保活
- 宿主线程调用 VM
- GC root 维护
- callback 生命周期管理

这些复杂度在 v1 完全没有必要。

更稳的方式是：

- MuLang 自己写 `while` 循环
- 每帧 `poll_event`
- 按事件决定更新 / 绘制

### 3. 用显式资源对象，不要做隐式全局 renderer

即便 v1 能偷懒，也不建议让 API 变成：

```mulang
init();
clear(...);
present();
```

这会把状态全塞进隐式全局单例里，后续很难扩展多窗口。

更稳的是显式持有：

- `Window`
- `Renderer`

## MuLang 侧接口草案

先假设 MuLang 已支持 `extern def` 和外部模块导入，则模块接口可以长这样：

```mulang
module ui.sdl;

export type EventKind = Quit | KeyDown | KeyUp | MouseMove | MouseDown | MouseUp | None;

export record Window {
    handle : Int
}

export record Renderer {
    handle : Int
}

export record Event {
    kind : EventKind,
    key : Int,
    x : Int,
    y : Int,
    button : Int
}

export extern def init() : Unit;
export extern def shutdown() : Unit;

export extern def create_window(title : String, width : Int, height : Int) : Window;
export extern def destroy_window(window : Window) : Unit;

export extern def create_renderer(window : Window) : Renderer;
export extern def destroy_renderer(renderer : Renderer) : Unit;

export extern def poll_event() : Event;
export extern def delay(ms : Int) : Unit;

export extern def set_draw_color(renderer : Renderer, r : Int, g : Int, b : Int, a : Int) : Unit;
export extern def clear(renderer : Renderer) : Unit;
export extern def fill_rect(renderer : Renderer, x : Int, y : Int, w : Int, h : Int) : Unit;
export extern def present(renderer : Renderer) : Unit;
```

### 为什么 `Window` / `Renderer` 先用 record 包一层

这样做有几个实际好处：

- MuLang 类型系统能区分不同资源，不会把窗口句柄当渲染器句柄乱传
- 以后如果要加 flags / size / debug name，不需要改所有函数签名
- 即使底层只是 `handle : Int`，语言层语义依然清晰

### 为什么 `Event` 先做成普通 record

因为：

- 轮询事件天然适合“返回一个值”
- Mulang 已经支持 record / variant / match
- 用普通数据对象比直接暴露 SDL 事件联合体简单很多

如果后续 variant 支持更成熟，也可以改成：

```mulang
type Event = Quit() | KeyDown { key : Int } | MouseMove { x : Int, y : Int } | None();
```

但 v1 用 record 更低成本。

## 最小示例

目标示例应该足够简单：

```mulang
from ui.sdl import init, shutdown, create_window, create_renderer, poll_event, delay;
from ui.sdl import set_draw_color, clear, fill_rect, present;

init();

var window = create_window("MuLang SDL Demo", 640, 480);
var renderer = create_renderer(window);

var running : Bool = true;
var x : Int = 100;

while (running) {
    var ev = poll_event();
    if (ev.kind == Quit()) {
        running = false;
    }

    set_draw_color(renderer, 20, 20, 30, 255);
    clear(renderer);

    set_draw_color(renderer, 220, 80, 80, 255);
    fill_rect(renderer, x, 120, 80, 80);
    present(renderer);

    x = x + 1;
    delay(16);
}

shutdown();
```

这个例子能覆盖：

- SDL 初始化
- 资源创建
- 事件轮询
- 每帧渲染
- 程序退出

## VM 运行时对象设计

### 方案 A：直接用现有 `record Window { handle : Int }`

最简单路线是：

- MuLang 层 `Window` / `Renderer` 就是普通 record
- external module 只把 `handle : Int` 当索引

优点：

- 不需要 VM 新增 `ExternalHandleObj`
- 前端和 VM backend 的改动量更小

缺点：

- 每个资源类型都要在语言层手写一个包裹 record
- 运行时校验只能在 native adapter 里做

### 方案 B：新增 VM 级 `ExternalHandleObj`

也可以考虑引入统一对象：

```text
ExternalHandleObj
  - resource_kind
  - handle_id
```

优点：

- 更接近 VM 原生资源模型
- 多种外部模块可复用

缺点：

- 需要改对象模型、GC clone、打印、调用编组
- 对当前项目阶段来说偏重

### 结论

v1 建议先走 **方案 A**。

也就是：

- MuLang record 里包 `handle : Int`
- SDL 真实资源仍然在 VM 外部 registry 中

## SDLResourceRegistry

推荐 VM 运行时维护独立表：

```text
SDLResourceRegistry
  handle_id -> SDLResourceEntry
```

每个条目建议包含：

- `kind`
- `void* ptr`
- `alive`
- `owner_module`
- `debug_name`

其中 `kind` 至少支持：

- `Window`
- `Renderer`
- `Texture`

### 为什么需要 registry

因为它能把三件事分开：

- MuLang 值传递
- SDL 资源 identity
- 宿主资源释放

如果没有 registry，而是把 SDL 指针直接放进 MuLang 值里，会造成：

- ABI 不稳定
- 资源校验困难
- moving GC 边界不清晰

## 生命周期管理

### v1 推荐先以显式销毁为主

也就是：

- `destroy_window`
- `destroy_renderer`
- `shutdown`

都需要由用户显式调用。

这样做的原因不是“最优雅”，而是：

- 当前 VM 还没有成熟的 finalization 体系
- SDL 资源释放顺序常常有约束
- 显式销毁更好调试

### 但 runtime 仍应兜底

即便主路径是显式销毁，模块 runtime 也应该：

- 在 `shutdown()` 时释放仍存活的 SDL 资源
- 在 VM 进程退出时统一清理

未来如果引入外部资源 registry 的 mark-sweep，可以再把“自动回收未显式销毁资源”做进去。

## 事件模型

### v1 只做轮询接口

推荐提供：

- `poll_event() : Event`

语义：

- 若当前没有事件，返回 `Event(kind = None(), ...)`
- 若有事件，返回一条规整化后的 MuLang 事件值

### 不建议直接暴露 SDL_Event 原始结构

因为 SDL 事件原始结构：

- 字段多
- 平台差异多
- 版本兼容成本高

对 MuLang 更友好的方式是：

- 先做一层规整化
- 只暴露目前真正需要的字段

### v1 推荐支持的事件种类

- `Quit()`
- `KeyDown`
- `KeyUp`
- `MouseMove`
- `MouseDown`
- `MouseUp`
- `None()`

## 渲染模型

v1 不做复杂绘图抽象，直接建立在 SDL renderer API 上。

推荐仅支持：

- `set_draw_color`
- `clear`
- `fill_rect`
- `present`

原因：

- 足以跑最小 demo
- 能快速验证窗口 / 事件 / render loop 整条链
- 以后要扩展成 `draw_line` / `draw_texture` 很自然

## 线程与主线程约束

SDL 在部分平台上对主线程有要求。

因此 v1 建议：

- 整个 MuLang VM 的 SDL 交互都发生在启动线程
- 不支持多线程图形调用
- 先不支持“后台线程发渲染命令”

如果后续做线程，SDL 模块必须明确声明：

- 哪些 API 只能在主线程调用

## 平台启动问题

SDL3 官方已经提供了“非标准启动模式”支持，例如把 SDL 作为外部模块接入宿主进程，而不是完全接管 `main`。

这对 MuLang 非常重要，因为 MuLang 当前已经有自己的 VM / CLI 入口。

设计上应假设：

- SDL 模块在首次 `init()` 时做一次初始化
- 宿主进程继续保持自己的 `main`
- 模块内部按 SDL 官方推荐方式处理 nonstandard startup

## Python backend 策略

v1 建议直接定义：

- `ui.sdl` 仅支持 VM backend

也就是说：

- Python backend 遇到 `ui.sdl` 导入时，可以先明确报错
- 或者在编译期禁止其进入 Python backend

不要为了“两个后端一致”而先做一套 Python SDL 适配层，那会让设计过早分裂。

## 实现顺序建议

推荐按下面的顺序推进：

### 第一步：打通外部 native 模块机制

最少需要：

- `extern def`
- bytecode 中 external symbol 表
- VM 运行时 external module loader
- `ExternalFunctionObj`
- 参数/返回值编组

### 第二步：实现最小 `ui.sdl` 模块

只支持：

- `init`
- `shutdown`
- `create_window`
- `create_renderer`
- `poll_event`
- `set_draw_color`
- `clear`
- `fill_rect`
- `present`
- `delay`

### 第三步：写最小 demo

例如：

- 显示窗口
- 画一个移动方块
- 支持关闭窗口退出

### 第四步：扩展资源类型

可逐步加入：

- `Texture`
- `draw_texture`
- 图像加载
- 字体渲染

## 风险与注意事项

### 1. 图形集成真正难的不是 SDL API，而是资源边界

如果资源模型不收敛，后续会立刻卡在：

- 资源泄漏
- 句柄失效
- backend 分裂
- GC 与宿主资源交叉耦合

### 2. 不要过早追求“优雅的声明式 GUI”

MuLang 当前更适合先把：

- 外部模块
- 事件循环
- 2D 渲染

这些基础设施做扎实。

### 3. 不要让 SDL 集成绑死在 `BuiltinFunctionObj`

SDL 不是 VM 内建数组迭代器那种内部 helper。

它更像一个正式平台模块，应该走 external module 边界。

## 建议结论

如果目标是“让 MuLang 尽快支持图形界面”，最稳的方案是：

1. 先在 VM backend 实现 external module 机制
2. 用 SDL3 做第一个正式平台图形模块
3. 采用 `句柄 + registry + 轮询事件 + 显式资源销毁` 设计
4. 先只支持窗口、事件、矩形绘制这条最小链路

不要一开始就做：

- 通用 FFI
- Python backend 图形
- 复杂 UI toolkit
- OpenGL / Vulkan 统一抽象

## 参考

- SDL 官方 Wiki: https://wiki.libsdl.org/
- SDL3 `SDL_RunApp`: https://wiki.libsdl.org/SDL3/SDL_RunApp
- SDL3 非标准启动说明: https://wiki.libsdl.org/SDL3/NonstandardStartup
- SDL3 `SDL_SetMainReady`: https://wiki.libsdl.org/SDL3/SDL_SetMainReady
- MuLang 外部模块方案：[external_native_module.md](/home/mtuser/hinusDocs/inner_repo/mulang/doc/external_native_module.md)
- MuLang 运行时内存方案：[runtime_memory.md](/home/mtuser/hinusDocs/inner_repo/mulang/doc/runtime_memory.md)
