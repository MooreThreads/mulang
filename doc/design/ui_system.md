# Mulang UI 系统架构设计草案

Mulang UI 建议沿现有 SDL 后端发展为一套以组合为基础的保留式框架：应用用 `Model / Msg / update / view`描述界面，运行时保存有稳定身份的节点，统一负责布局、交互、绘制、缓存和资源释放。近期目标是让工具窗口、表单、列表和计算可视化程序具有一致的开发方式。

本文以 2026-10-16 当前工作区的 UI 源码为实现依据，并参考 Flutter、Swing、Qt 的官方资料。下文的 UI 模块、接口和实施阶段均为设计建议；示意接口尚未实现。跨任务隔离与深拷贝采用[基础规范第 4.5 节](../mulang_spec.md#45-跨任务传递与消息隔离)已确定、待实现的规则。本文合并并取代早期的 UI 概要草案（`doc/ui_design.md`，已删除，历史内容见 Git 记录），是 UI 演进的唯一入口。

## 背景与目标

现有 UI 的起点接近 immediate drawing：应用每帧主动调用控件绘制函数，控件各自处理事件，这种方式适合小游戏和早期 demo。控件数量增加后，成本与耦合会同时暴露：

- 每帧全量重绘，文本、复杂 Panel 和滚动区域重复生成；
- 事件命中、焦点、拖拽和滚动状态散落在各控件内部；
- 布局与绘制互相耦合，复杂容器难以加入；
- 应用既要维护业务状态，又要手工维护节点数组和事件转发。

演进方向是保留式（retained）运行时：应用描述“有什么控件”，运行时保存节点树，并通过脏标记决定何时布局、重绘与合成。第一阶段不追求完整复刻 Flutter、JavaFX 或 Swing，而应达到以下可验收的目标：

- 控件可组合，组件以普通函数和值描述；
- 布局可预测，窗口缩放和嵌套容器有明确规则；
- 事件分发统一，业务状态更新只有一个入口；
- 空闲时不空转重绘，无输入时阻塞等待；
- 常见文本与 Panel 不重复生成，缓存失效规则可解释；
- 架构可持续演进，后续能替换绘制后端或增加平台能力。

实施次序遵循“先正确语义，再局部优化”：节点级 layout 失效 → 节点级 paint 失效 → repaint boundary / layer 缓存 → dirty rect、clip 与遮挡剔除。跳过前两级直接做 layer 缓存，会让失效规则碎片化，后期难以统一。

## 当前实现与主要缺口

现有 UI 已经具备保留式框架的一部分基础，不能再按“只有逐帧绘制”来规划。

| 当前模块 | 已有能力 | 尚缺的框架职责 |
|---|---|---|
| [ui.sdl](../../stdlib/ui/sdl.ms)及[native 扩展](../../vm/ext/ui_sdl.cpp) | 窗口、renderer、字体、纹理、等待及轮询事件，稳定整数句柄 | 完整事件载荷、带超时等待、唤醒、尺寸与 DPI、文本输入、裁剪等接口 |
| [gui.controls](../../stdlib/gui/controls.ms) | Label、Button、ScrollBar、Panel，hbox / vbox / grid / stack / border 几何函数 | 统一配置类型、内容测量、约束布局、控件生命周期 |
| [gui.render](../../stdlib/gui/render.ms) | 数组形式的节点树、逆序子节点命中、hover / focus / capture / pressed、布局与绘制脏标记 | 节点创建与更新协调、删除与复用、坐标转换、焦点导航、统一布局和绘制遍历 |
| [gui.app](../../stdlib/gui/app.ms) | 控件动作、泛型消息批次、消息折叠、是否需要呈现的判断 | 应用主循环、view 协调、定时器、任务完成通知、帧调度 |
| [gui.layer](../../stdlib/gui/layer.ms) | 离屏纹理、子树缓存、脏标记同步 | 嵌套图层依赖、尺寸变化重建、渲染状态恢复、缓存预算 |
| [gui.text_cache](../../stdlib/gui/text_cache.ms) | 按 renderer、font、文本、颜色缓存文本纹理，显式销毁 | 有界淘汰、布局与字形信息、换行与缩放失效规则 |
| [gui.textbox](../../stdlib/gui/textbox.ms) | 带背景和边框的文本显示与测量 | 光标、选区、编辑、剪贴板与输入法；当前不是可编辑输入框 |
| [gui.time](../../stdlib/gui/time.ms) | delay 与固定时间等待 | 单调时钟、截止时间调度、动画及定时器取消 |

[消息示例](../../examples/gfx/ui_msg_update_demo.ms)仍由应用同时维护 Screen、控件对象、节点数组、事件路由和消息转换。重建 view 不会自动更新节点树，节点树也不会自动调用所有控件的测量与绘制。这是应用开发显得粗糙的主要原因。

源码中还存在需要优先澄清或修正的行为：

- `add_child`在容量不足时直接返回原节点，树结构变化可能静默丢失。
- 节点索引被用作事件身份，没有删除、槽位复用和失效检查的完整协议。
- 鼠标移动在 capture 时将 hover 也改为捕获节点；实际命中与事件接收者没有分开。
- MouseUp 的 target 重新命中，未保证路由到捕获节点；滚动条目前通过自己的 dragging 状态及应用手动转发结束拖动。
- 鼠标按下会给任意命中角色设置 focus / capture，键盘事件只标记重绘，没有统一激活与焦点导航。
- 所有节点使用传入的 Bounds 命中，父子之间没有明确的局部坐标转换和裁剪协议。
- layout 脏标记会向所有祖先传播，paint 脏标记在 repaint boundary 停止，但边界与最终合成之间尚无统一调度者。
- `app.presented`会清除整棵数组的脏标记；框架需要保证只有成功处理的工作才能被确认完成。
- `TextTextureCache.create(capacity)`传给 HashMap 的是初始容量，不是缓存条目或字节上限。

这些是静态源码盘点结果。交互、DPI、输入法和图形资源行为需要在初始化 SDL submodule 后进行运行验证，不能仅据源码宣布正确。

## 成熟框架的参考结论

### Flutter 的声明与运行时分层

Flutter 将可重建的 Widget 配置与持续存在的 Element、负责几何和绘制的 RenderObject 分开。这样，重新描述界面不必丢掉交互状态或重新创建所有绘制对象。Mulang 适合借鉴这项职责划分，并以普通数据和函数组合实现。[Flutter 架构概览](https://docs.flutter.dev/resources/architectural-overview)

Flutter 的更新在父节点的子列表内协调，key 与控件种类参与匹配；不能把它描述为任意全树最小编辑距离算法。Mulang 首版同样采用局部身份匹配，明确列表插入和重排时状态如何保存。[Inside Flutter](https://docs.flutter.dev/resources/inside-flutter)、[Widget.canUpdate](https://api.flutter.dev/flutter/widgets/Widget/canUpdate.html)

### Swing 的事件线程与失效调度

Swing 要求事件分发线程上的任务尽快结束，把长任务交给 worker，再回到事件线程更新界面。布局管理器决定容器内的尺寸和位置，RepaintManager 收集失效与重绘请求。Mulang 可以借鉴“统一入口、串行 UI 状态、合并待处理工作”，无需引入 Java 的类继承或 listener 对象体系。[事件分发线程](https://docs.oracle.com/javase/tutorial/uiswing/concurrency/dispatch.html)、[SwingWorker](https://docs.oracle.com/javase/tutorial/uiswing/concurrency/worker.html)、[布局管理器](https://docs.oracle.com/javase/tutorial/uiswing/layout/using.html)、[RepaintManager](https://docs.oracle.com/javase/8/docs/api/javax/swing/RepaintManager.html)

### Qt 的布局策略与数据视图

Qt Widgets 通过 size hint、minimum size、size policy 和 stretch 分配空间；列表、表格和树采用 model / view / delegate 分工。Mulang 应借鉴内容测量、尺寸策略和按需建立列表项，避免业务数据与全部可见控件混为一体。[Qt 布局管理](https://doc.qt.io/qt-6/layout.html)、[Qt Model/View](https://doc.qt.io/qt-6/model-view-programming.html)

Qt Quick 的保留场景图是另一条绘制架构，与 Qt Widgets 的 QWidget / QPainter 路径需要区分。Mulang 可以借鉴绘制命令与后端分离；批处理或独立渲染线程要在自己的运行时边界成熟后再引入。[Qt Quick 场景图](https://doc.qt.io/qt-6/qtquick-visualcanvas-scenegraph.html)

### Mulang 的组合方案

| 设计方面 | Mulang 建议 | 采用原因 |
|---|---|---|
| 应用 API | 声明式 view 与显式 Msg | 延续现有 gui.app，使业务更新易于测试 |
| 运行时 | 持久节点及受控局部状态 | 重建描述时保留焦点、选区、滚动位置与缓存 |
| 布局 | 约束传递，加有限的内容尺寸与伸展策略 | 兼顾可预测布局和桌面表单需求 |
| 调度 | 主线程串行更新，集中安排帧 | 避免输入处理直接触发重复布局与重绘 |
| 大数据 | ItemModel 与可见项构造器 | 列表和日志不为每条数据永久创建控件 |
| 绘制 | 自绘控件、绘制命令、可选缓存图层 | 复用 SDL 能力，并保留将来替换绘制后端的空间 |
| 扩展 | 组合函数与有限自定义控件协议 | 符合 Mulang 无继承体系的设计 |

这是基于参考资料和现有代码作出的方案选择，不是三套框架的统一原始架构。首版针对桌面自绘 UI；系统原生菜单、平台输入与辅助功能仍需平台接口，不能因使用 SDL 就声称已经具备原生控件体验。

## 总体分层

```mermaid
flowchart TD
    A[应用 Model Msg update view] --> B[View 描述与主题]
    B --> C[节点协调与生命周期]
    C --> D[持久节点与交互状态]
    D --> E[约束布局]
    E --> F[绘制命令与图层]
    F --> G[SDL 绘制后端]
    H[平台事件与任务通知] --> I[事件路由与消息队列]
    I --> A
    J[帧调度器] --> C
    J --> E
    J --> F
    D --> K[语义信息与检查工具]
```

早期草案使用的 Control、ControlNode、RenderNode 与 Layer 概念继续保留，但第一版不按 Flutter 的完整三棵树逐层实现：

| 概念 | 职责 | 第一版实现 |
|---|---|---|
| Control / Widget | 用户可见的控件配置，即 view 描述 | View 记录与构造函数 |
| ControlNode / Element | 运行时的持久节点，保存父子关系、配置、交互状态与身份 | NodeStore 中的节点槽位 |
| RenderNode | 布局、命中测试与绘制所需的数据 | 与 ControlNode 合并存储，逻辑职责仍分开 |
| Layer | 可选的离屏纹理缓存与最终合成单位 | 仅 repaint boundary 使用 |

第一版把持久节点与 RenderNode 放在同一 NodeStore 中即可，但保留配置、交互状态、几何结果与资源的职责边界。暂不复制 Flutter 完整的三棵树；未来只有在组合节点明显多于渲染节点、或性能数据证明需要时才物理拆分。

### View 描述

View 是一次构建得到的只读配置，包含控件种类、key、属性、子节点和消息映射。它不拥有窗口、纹理和字体的销毁权；构建期间不执行文件读取、训练、平台调用或资源分配。

Mulang 的 record 和 Array 不自动构成深不可变结构。首版约定 view 交给运行时后不再修改，并在挂载时复制需要持久保存的配置；运行时也不得改写应用传入的子数组。

### 持久节点

节点保存 NodeId、父子关系、当前配置、局部状态、布局结果、绘制缓存引用和 dirty 状态。NodeId 建议使用 `(slot, generation)`：槽位复用时递增 generation，旧事件、任务和焦点引用不能作用于新节点。

框架每次创建和删除子节点都检查父子一致性与环；容量不足必须扩容或明确失败。第一版可使用数组 arena 和按控件种类分开的状态表，不依赖 Any、反射、继承或未实现的异构泛型容器。

### 应用状态与交互状态

| 状态 | 所有者 | 更新入口 |
|---|---|---|
| 表单值、业务选择、训练参数和结果 | 应用 Model | update(model, msg) |
| hover、pressed、pointer capture、focus | 窗口级交互管理器 | 事件分发与节点生命周期 |
| 光标、选区、输入法组合状态、局部滚动偏移 | 控件实例状态 | 控件协议，必要时产生业务 Msg |
| 缓存、布局结果、动画实例、平台资源 | 框架运行时 | 帧管线与资源管理器 |

输入框可采用受控值：文本来自 Model，编辑发出 TextChanged。模型回传相同文本时保留光标和选区；外部替换文本时按明确规则调整位置。输入法组合文本独立于已提交文本，不能每次 view 重建都清空。

## 节点协调与生命周期

### 身份匹配

每个父节点独立协调子列表。带 key 的节点以同级 key 与控件种类匹配；未带 key 的节点以同级位置和种类匹配。key 在兄弟范围内唯一，重复时报诊断。动态列表使用业务 ItemId，而不是排序后的位置作为 key。

同级有 key 的重排保留 NodeId、编辑和滚动状态；改变控件种类会销毁旧实例。首版跨父节点移动视为卸载后重新挂载，不支持全局 key 搬移状态。混合列表中，无 key 节点仍遵守位置身份，不能接收被移除的有 key 节点状态。

协调不比较闭包引用来判断配置完全相同。即使视觉属性没有变化，消息映射也要更新，避免按钮继续调用捕获了旧 Model 的回调。绘制和布局失效由属性类别判断，业务状态是否变化由 update 结果明确报告，不依赖 record 的引用相等性。

### 生命周期顺序

```text
mount → 安装配置与状态 → layout → paint → 可交互
update → 更新消息路由与属性 → 标记必要工作
unmount → 取消交互与任务 → 脱离树 → 释放私有资源 → 回收槽位
```

卸载前处理 PointerCancel、focus 转移、文本输入会话结束、定时器及订阅取消。节点隐藏、禁用、窗口失焦时也必须清理相应交互状态。取消通知产生的业务消息进入队列，不能在事件分发中递归改树。

事件路由使用本次分发开始时的路径快照；生命周期变化在该次分发及消息处理完成后的事务边界提交。延迟消息携带窗口或节点 generation，过期结果丢弃，不能写入已销毁控件。

## 应用接口与组件组合

以下是候选接口关系，不是目前已提供的标准库声明：

```text
view    : Model → View[Msg]
update  : Model → Msg → Update[Model, Msg]
Update  = next_model + view_changed + commands
Command = 显式的任务 定时器或平台请求
```

`view_changed`只控制业务视图重建；hover、动画和光标仍可由运行时独立触发绘制。业务 update 返回后才执行 Command，view 保持无副作用；Command 的取消、完成或失败都通过消息回传。

推荐的用户代码形态如下。`gui.*`构造函数、View 与 Update 均是待实现 API；函数和方法使用位置实参，构造器字段初始化可用命名形式。

```mulang-design
data Msg = Increment | NameChanged { text : String };
record Model { count : Int, name : String }

def view(model : Model) : gui.View[Msg] {
    return gui.column[Msg]([
        gui.label[Msg]("count: %d" % (model.count,)),
        gui.button[Msg]("Add", Increment()),
        gui.text_field[Msg](model.name, $text : String => NameChanged(text = text))
    ]);
}
```

默认的复用单元是返回 View 的普通函数。子组件产生自己的 ChildMsg 时，用 `map_messages`映射到父 Msg；不要求把全应用消息列表塞入每个组件，也不要求组件捕获全局可变对象。

控件不直接修改外部变量，也不持有可变 listener 列表，只保存“交互发生时产生什么消息”的配置，例如 `Msg` 或 `Int -> Msg` 这样的函数。这样事件响应是可记录、可回放的数据，而不是散落在控件内部的对象回调；需要时可以在运行时内部用表实现消息路由，但对应用暴露的仍是 Msg 与 update。

自定义 Canvas 只获得只读状态、布局结果和受限 PaintContext，不直接获得 SDL renderer 所有权。自定义有交互的控件通过测量、事件到动作和绘制协议扩展；首版可以采用函数表和专门状态存储，等 trait / 泛型正文检查完善后再扩大开放范围。

## 布局系统

### 统一几何与约束

采用逻辑坐标，初版用 Float 表示位置和尺寸；后端转换为物理像素。布局协议为父传约束、子返回尺寸、父确定局部位置。尺寸与位置分开，使移动节点不必重新测量内容。这一方向参考 Flutter 的约束模型。[Understanding constraints](https://docs.flutter.dev/ui/layout/constraints)

```text
Constraints = min_width max_width min_height max_height
Geometry    = size local_offset baseline paint_bounds
layout(node, constraints) → Geometry
```

约束必须满足非负且 min ≤ max；结果尺寸有限并满足约束。无界上限使用显式 Unbounded 表示，不能靠极大整数模拟。紧约束要求固定尺寸；松约束允许内容选择尺寸。相同约束且节点及其尺寸依赖未失效时可以复用结果。

首版使用有限布局种类和 SizePolicy，避免引入通用线性约束求解器。内容测量允许文本在给定宽度下换行，返回高度和 baseline；不将 Swing、Qt 的多种尺寸提示全部机械叠加到每个节点上。

### 第一批布局容器

| 容器 | 建议语义 |
|---|---|
| Padding 与 Align | 收紧子约束、增加外部尺寸或确定局部偏移 |
| Row 与 Column | 内容项先测量，剩余有限空间按显式 flex 权重分配，支持 start / center / end / stretch |
| Stack | 按绘制顺序覆盖，定位规则由显式属性决定 |
| Border | top / bottom / left / right / center，适用于桌面工具窗口 |
| ScrollView | 有限 viewport，滚动轴可接受无界内容；保存内容 extent 与偏移 |
| Grid | 首版固定列数和明确的列尺寸策略，后续再支持复杂跨度 |

Row / Column 在主轴无界时拒绝填满剩余空间的 flex，提示增加约束；内容超出有限空间时报告 overflow，不以负尺寸或无限重试处理。伸展、最小尺寸和内容测量的分工参考 Qt 的布局策略。[Qt Layout Management](https://doc.qt.io/qt-6/layout.html)

布局失效先保守传播到根，确保正确；之后只在父布局依赖子尺寸时传播到父节点，建立 relayout boundary。边界不是任意布尔开关，必须有已验证的尺寸依赖契约。暂不承诺所有复杂容器都一次访问每个子节点。

### 坐标与裁剪

节点几何保存在父局部坐标中，窗口、局部、滚动内容和物理像素之间使用明确转换。绘制与命中共用这套转换及 clip 链：屏幕上被裁掉的内容不能继续接收点击。

viewport 边界、内容 offset 和可绘制溢出范围分别记录。ScrollView 通过裁剪与内容平移呈现；滚动条值、内容偏移及最大 extent 共用同一 ScrollState。窗口 resize 或 DPI 变化更新约束、文本测量、图层像素尺寸和输入法候选框位置。后端区分窗口坐标与 drawable 像素尺寸。[SDL_GetWindowSizeInPixels](https://wiki.libsdl.org/SDL3/SDL_GetWindowSizeInPixels)

## 事件路由与输入

### 平台事件快照

把 ui.sdl 的原始事件转换为独立的 gui 输入事件。每个事件保存窗口、时间、指针、逻辑坐标、按键、修饰键、repeat、滚轮或文本载荷；与控件无关的层不依赖 SDL 的事件枚举。

现有 native 模块先更新全局 last event，再通过多个 getter 取字段。首版可保留标量 ABI，但必须在读取下一事件前复制完整载荷；新增序号或事件句柄防止字段跨事件混用。后台唤醒不能并发改写这个快照，文本指针需要复制成拥有生命周期的字符串。

优先补齐：resize、expose、窗口焦点与指针离开、wheel、modifier、TextInput、TextEditing、唤醒和设备缩放变化。关闭请求送入应用生命周期消息，应用可确认或取消关闭，普通控件不能截断这条请求。

### 指针与键盘

hit test 以绘制顺序的逆序访问可命中子节点，考虑 visible、enabled、clip、局部变换和命中策略。装饰节点可选择忽略命中或让事件透过；Panel 不因覆盖区域大就自动获取键盘焦点。

实际命中决定 hover；捕获节点决定后续指针 move / up 的投递目标。按钮只有在符合激活按钮、按下身份和释放位置规则时发出 Click。拖动离开窗口、窗口失焦、控件删除或禁用时发出 Cancel 并释放状态。逻辑捕获与平台鼠标捕获分别处理，测试 SDL 的自动捕获及平台支持差异。[SDL_CaptureMouse](https://wiki.libsdl.org/SDL3/SDL_CaptureMouse)

首版按目标节点处理，未消费的滚动与快捷动作可沿祖先传播。EventResult 明确区分 handled、focus 请求、capture 请求、dirty 变化与消息，避免一个“已处理”标记混合所有结果。完整 DOM 风格捕获阶段和多点手势竞争可以后置。

FocusManager 管理 focusable 节点、Tab / Shift+Tab 顺序和窗口失焦。Button 支持 Enter / Space 激活，ScrollBar 支持方向键，文本控件区分编辑快捷键与应用 Action；焦点环是基本视觉状态。键盘与鼠标激活必须走同一业务消息入口。

### 文本输入与编辑

新增真正的 TextField，保留现有 TextBox 作为历史显示控件或兼容别名。文本输入使用平台提交事件，键盘事件负责导航和快捷键，不能用 keycode 拼字符串。

编辑状态包含已提交文本、选区、光标和 composition。初版支持单行编辑、选择、复制粘贴、撤销的明确边界，以及中文输入法组合与提交；多行富文本后置。字体测量、换行、光标命中和选区绘制使用同一 TextLayout 结果。

字符串的 UTF-8 字节偏移、Unicode 码点、用户可见字素簇和平台组合区间之间必须显式转换。内部可保存合法 UTF-8 边界的 byte offset，但左右移动与删除按字素边界进行；选择所需 Unicode / 文本排版实现后才能声称完整支持。平台 composition 区间不可直接当 byte offset 使用。[SDL_StartTextInput](https://wiki.libsdl.org/SDL3/SDL_StartTextInput)、[SDL_TextEditingEvent](https://wiki.libsdl.org/SDL3/SDL_TextEditingEvent)

## 绘制与失效协议

### 绘制命令与后端

绘制遍历生成与 SDL 无关的命令，例如 FillRect、StrokeRect、Text、Image、PushClip、PopClip、Translate 和 DrawLayer。首版由 SDL 后端顺序执行；在没有性能数据前，不强制保存每个节点的 display list，也不对透明重叠图元任意排序。

PaintContext 保存目标、clip 和变换栈。进入缓存图层与退出时恢复原 target、clip、颜色等状态；不能像现有辅助函数那样默认所有嵌套绘制结束后都回到窗口。后端裁剪遵循当前 target 的坐标体系。[SDL_SetRenderClipRect](https://wiki.libsdl.org/SDL3/SDL_SetRenderClipRect)

### 区分失效原因

| 变化 | 必要工作 |
|---|---|
| 业务状态影响 view | build 与节点协调，进一步按属性变化失效 |
| 文本、字体、padding、布局策略变化 | layout；几何或视觉改变时 paint / composite / semantics |
| hover、颜色或边框颜色变化 | paint；颜色不是尺寸依赖 |
| 子图层平移且内容不变 | composite；视情况更新 hit test 和语义几何 |
| 节点插入、删除、隐藏或改变尺寸 | 相应 layout、旧区域与新区域呈现、焦点和语义更新 |
| 无 dirty 的窗口 expose | 重新合成并 present |
| DPI 或 renderer 重建 | 更新尺寸与资源版本，失效相关文本和图层 |

mark 操作幂等，放入去重工作队列，由调度器安排一帧。重复写属性不会立即重复绘制；Flutter 的 markNeedsPaint 和 Swing 的 RepaintManager 都体现了这项调度思路。[Flutter markNeedsPaint](https://api.flutter.dev/flutter/rendering/RenderObject/markNeedsPaint.html)、[Swing RepaintManager](https://docs.oracle.com/javase/8/docs/api/javax/swing/RepaintManager.html)

框架只保留三个失效入口，避免各控件自行解释 dirty 语义：

```text
mark_needs_layout(node)        尺寸或位置可能变化
mark_needs_paint(node)         仅视觉变化
mark_subtree_needs_paint(node) 整个子树失效，用于主题切换等场景
```

约定如下：layout 失效隐含 paint 失效；子节点尺寸变化可能要求父节点重新布局；hover、按下、颜色变化等只触发 paint；repaint boundary 可以截断 paint 向祖先的传播，但“窗口需要重新呈现”必须继续上报。第一版采用保守策略：节点失效则重绘所在图层，正确性优先，精确到矩形的优化后置。

### 图层依赖与缓存

默认节点直接绘制，只有复杂静态面板、滚动区域或测量证明有收益的子树才建立 repaint boundary。每个控件一张纹理会增加内存与合成开销，不能作为默认布局结构。

内容 paint 失效可在图层边界停止，但“需要呈现”必须传到窗口。若父缓存纹理已经包含子图层像素，子图层更新也必须使父缓存重画；只有父合成结构独立引用子图层时，才可仅重新合成。第一版优先采用保守的缓存依赖传播，并测试嵌套 boundary。

文本布局缓存与栅格纹理缓存分开：前者按字体版本、文本、宽度、方向等索引，后者还考虑 renderer generation、像素缩放和绘制方式。缓存记录条目数和估计字节数，使用有界淘汰；当帧使用中的资源必须被持有，淘汰不使待提交命令出现悬空句柄。

图层尺寸或 scale 变化重新分配像素存储；纯逻辑移动可复用内容。缓存失败时退回直接绘制，纹理不支持某种操作时给出明确的后端能力边界。

### 呈现成功与清理脏标记

SDL 的窗口 backbuffer 在 present 后应视为失效，不能假定上次像素仍在。首版每个需要显示的帧都重新准备完整窗口画面，可以复用未变化的缓存纹理；“局部重画缓存”和“只画窗口脏矩形”不是同一件事。[SDL_RenderPresent](https://wiki.libsdl.org/SDL3/SDL_RenderPresent)

工作队列记录节点及 revision。只有相应布局或缓存更新成功才能确认该 revision；窗口待呈现状态在 present 成功后确认。失败或执行期间产生的新失效继续保留，不全局无条件清空 dirty。移动与删除节点必须覆盖旧位置，不能留下残影。

## 主循环与计算任务

UI 逻辑、布局、SDL 窗口操作和资源释放在主线程串行执行。Qt Widgets 也要求 GUI 在主线程，后台工作通过排队通知返回；Mulang 采用同样清晰的所有权边界。[Qt Threads and QObjects](https://doc.qt.io/qt-6/threads-qobject.html)

```text
等待到最近截止时间或平台事件
  → 获取独立事件快照
  → 路由事件并产生消息
  → 按 FIFO 更新 Model 并记录 Command
  → 提交节点变化与生命周期操作
  → 在需要时更新布局
  → 更新脏缓存与语义
  → 合成完整窗口并 present
  → 执行取消与延迟释放
```

先处理已到期定时器、任务完成和已有工作，再决定是否等待。窗口初次显示必须主动安排一帧。无工作、无动画时无限等待；有截止时间时带超时等待，不用 delay 轮询全部控件。[SDL_WaitEventTimeout](https://wiki.libsdl.org/SDL3/SDL_WaitEventTimeout)

按帧预算处理输入与消息，防止大量 mouse move 或日志饿死绘制。可合并连续移动和只关心最新值的进度，不能跨越 down / up / text 事件打乱顺序。消息驱动结构或布局改变后，在处理下一个依赖几何的事件前提交并更新布局，避免命中已删除节点或使用旧 Bounds。

Timer 使用单调时钟和绝对截止时间，动画按实际经过时间推进。每个 timer / task 有取消 token，完成结果携带请求版本；旧请求即使晚到也不能覆盖新模型。最小化或不可见时暂停无必要的动画与呈现。

现有 VM 没有由 UI 模块可直接使用的通用后台 Mulang 执行机制，不能在任意 C++ 线程中直接调用 Mulang 闭包或读写其 GC 对象。首版 TaskProvider 可由非阻塞进程任务或明确持有数据的 native 任务实现；启动、结果收集和消息唤醒都需新增接口。CPU / GPU 训练在这条边界后执行，UI 仅消费进度与结果快照。

普通跨任务启动参数及消息载荷中的结构与复合数据统一深拷贝，UI 与普通隔离计算任务各自保留独立数据。大型 Tensor、模型和窗口等资源不进入普通消息，而通过显式的 Resource capability 传递：只读模型可 share/borrow，独占缓冲可 move，不能仅复制包装句柄或 Int 来共享底层资源。普通 UI 任务内部的 Msg / update / view 调用继续沿用既有值语义。复制范围、资源句柄与待定细节见 [并发设计](concurrency.md)和[堆外存储](off_heap_memory.md)。

[任务接口草案](task_api.md)建议由 UI 持有 Task 句柄，以 try_send、try_recv 和 try_join 避免等待队列或任务完成；成功的非阻塞收发仍可能承担深拷贝成本。普通隔离任务在实际执行到全局数据读写时由 VM 报错，间接调用沿用相同上下文；入口不能携带 UI Model 或窗口的捕获引用。

不提供特权任务。本 UI 设计仍采用主线程管理 Model、节点树和窗口，后台通过消息/命令请求更新；worker 即使持有只读模型 capability，也不能绕过 SDL 的主线程要求。资源能力只解决堆外数据的所有权和生命周期，不解除 native/GPU/UI 的线程归属。

后台结果先进入受保护队列，再发布唤醒通知；通知本身不携带裸 GC 指针。SDL_PushEvent 可由其他线程调用，但可能失败。有活跃任务时，调度器设置最长等待上限，并在超时后检查待处理队列；唤醒失败记录状态并重试，不能因结果已入队就永久睡眠。[SDL_PushEvent](https://wiki.libsdl.org/SDL3/SDL_PushEvent)

## 资源生命周期与平台能力

保留 native 扩展管理真实 SDL 指针、Mulang 保存稳定句柄的边界。所有权顺序为 AppRuntime 拥有窗口会话，WindowContext 拥有 renderer、节点树和缓存，资源管理器管理共享字体、纹理与引用。

Qt 的对象树将父子关系用于资源所有权，提供了可借鉴的确定释放思路；Mulang 的共享缓存与业务节点不必一一采用相同父子关系。[Qt Object Trees and Ownership](https://doc.qt.io/qt-6/objecttrees.html)

节点卸载释放私有状态和资源引用，不销毁仍由其他节点使用的共享纹理。关闭窗口先停止输入会话和任务回传，移除节点与缓存，再销毁 renderer 和 window；native 层仍检查句柄种类及存活状态。释放在所属 UI 线程执行，moving GC 的 finalizer 不能直接跨线程调用 SDL。

资源句柄应包含版本或具有不复用的身份，renderer 重建使旧资源引用失效。确定关闭是常规释放路径，GC 只能作为遗漏引用的后备；外部内存预算与后续[运行时资源设计](../runtime_memory.md)衔接，不重复建立两套无关的长期资源系统。

首版保留单窗口公共 API，内部事件和资源携带 WindowId，为将来多窗口留出边界。平台接口通过能力表说明文本输入、剪贴板、鼠标捕获、光标、字体和辅助功能支持，缺失时给出可见降级或错误。

## 主题 可访问性与大数据控件

主题集中保存颜色、字体、间距、圆角、边框、焦点环和控件状态样式，提供浅色及深色基础主题。ThemeContext 从祖先传递；初版主题版本变化可保守失效相关子树，不要求先实现依赖追踪或 CSS 选择器。

控件配置可以覆盖样式。文本字号或字体变化触发布局，纯颜色变化仅影响绘制；同一份主题作用于 Button、TextField、ScrollBar 和错误提示，避免每个示例各自设计尺寸与状态。

从首版节点记录 role、label、value、enabled、focus 和可执行 action，建立独立语义输出。Flutter 的 SemanticsNode 展示了绘制之外提供辅助技术信息的架构。[Flutter SemanticsNode](https://api.flutter.dev/flutter/semantics/SemanticsNode-class.html)

内部语义树和键盘可用性先进入验收，操作系统屏幕阅读器桥接另设里程碑；不能把“有语义字段”视为已完成可访问性。屏幕阅读器支持对外承诺前须通过目标平台验证。

列表第一版先支持固定项高的虚拟化：ItemModel 提供数量、稳定 ItemId、数据版本及按需 item view，只挂载可见项和少量预取项。selection 以 ItemId 保存，排序和过滤不绑定于行号。编辑或有焦点项在回收前必须明确提交、取消或暂时保留。

表格和树随后复用数据与展示分离的思路，delegate 负责单元格展示或编辑。应用 Model 表示业务状态，ItemModel 表示可查询的数据集合，两者不是同一个概念。[Qt Model/View Programming](https://doc.qt.io/qt-6/model-view-programming.html)

## 模块与兼容迁移

| 模块 | 建议职责 |
|---|---|
| gui.geometry | 纯几何、约束与坐标，不依赖 SDL |
| gui.view | View 配置、key、组合函数与消息映射 |
| gui.runtime | NodeStore、身份协调、生命周期与工作队列 |
| gui.layout | 测量、容器布局、尺寸依赖 |
| gui.input | 平台中立事件、命中、focus、capture 与动作路由 |
| gui.text | TextLayout、TextField 与文本输入会话 |
| gui.paint 与 gui.layer | 绘制命令、合成及缓存依赖 |
| gui.theme 与 gui.semantics | 主题和语义输出 |
| gui.app | Model / Msg、主循环、Command、Timer 与 TaskProvider |
| gui.platform 与 ui.sdl | 可注入的平台服务及 SDL 实现 |

模块分工可逐步落实，不要求一次搬迁全部文件。现有 gui.controls 的绘制函数保留为兼容入口，逐步由新控件实现调用；旧的绝对 Bounds 与整数 node ID 通过适配器接入。

每个子树在一帧内只有一个所有者：由新 runtime 管理的节点不再允许应用直接写 Bounds 或 dirty；LegacyCanvas 区域可继续调用旧绘制函数，但以整体节点参加新布局与事件管理。旧图层绘制嵌入 PaintContext 时必须恢复渲染状态。

以[类型系统设计](type_system.md)中记录的泛型与作用域缺口为约束，核心 UI 先用显式注解、封闭控件类型与专门状态表实现。框架 API 的运行与负例测试仍然必须建立，不能因为泛型正文暂未完整检查就宣称消息类型已经可靠。

## 实施阶段与验收

| 阶段 | 交付 | 验收标准 |
|---|---|---|
| M0 运行时契约 | NodeId、树操作、事件快照、取消与资源所有权 | 子节点不静默丢失；过期 ID 无效；删除或失焦不残留 pressed / capture |
| M1 布局与平台输入 | geometry、约束布局、resize / DPI、clip、键盘焦点 | 窗口缩放和嵌套滚动正确；点击位置与绘制一致；全键盘可操作基本控件 |
| M2 声明式应用闭环 | View、局部协调、Model / Msg 主循环和基础主题 | 计数器与表单无需手写节点数组；重排保留有 key 的状态；回调更新不使用旧 Model |
| M3 文本与桌面基础 | TextField、IME、剪贴板、选区、ScrollView | 中文组合与提交正确；文本变化后的光标策略稳定；焦点可见且可导航 |
| M4 调度与资源可靠性 | Timer、TaskProvider、唤醒、缓存预算及失效依赖 | 无输入时不空转；长任务期间可交互；嵌套缓存不显示旧图像；反复开关不持续增资源 |
| M5 大数据与平台完善 | 虚拟列表、数据视图、语义及平台桥接 | 大列表节点数随可见区增长；排序保留选择；平台辅助功能按承诺范围通过验证 |

缓存的原型已经存在，M1—M3 可先采用保守重画，不以复杂合成优化阻塞可用 UI。M4 收紧预算和可靠性时必须同时检查所有早期缓存路径，不能只优化新增控件。

第一个综合验收程序建议是“可调整窗口大小的任务面板”：工具栏、左右分栏、中文输入框、滚动日志和后台任务进度。运行时先接模拟任务，再接真实 Tensor / 自动微分任务；取消后旧进度不能恢复已停止任务，窗口拖动、编辑和绘制始终可响应。

## 测试与验证计划

纯几何、协调、事件路由及消息测试使用 fake platform、可控时钟和绘制命令记录，不依赖显示服务器。图形测试覆盖 native 资源、裁剪、缓存、窗口事件及字体；IME、DPI、窗口外拖动和辅助功能需有真实平台交互验收。

| 测试组 | 关键用例 |
|---|---|
| 身份与生命周期 | key 重排、无 key 位置语义、重复 key、种类变化、槽位复用、卸载中的延迟消息 |
| 布局 | min / max、零尺寸、overflow、无界 flex、文字换行、嵌套滚动、DPI 与 resize |
| 事件 | 遮挡、clip、捕获期间 hover、窗口外释放、失焦取消、删除焦点节点、键盘激活 |
| 文本 | UTF-8 与字素边界、选区、撤销范围、中文 composition、外部模型替换和剪贴板 |
| 绘制 | 嵌套 boundary、旧位置擦除、target / clip 恢复、expose、纹理失效与失败后重试 |
| 调度 | 初次显示、无输入无 present、timer 截止时间、消息风暴、任务取消及唤醒失败 |
| 资源 | cache 淘汰、共享引用、节点及窗口关闭、renderer 重建、非法或过期句柄 |
| 性能 | build / layout / paint 次数、帧耗时、缓存条目及字节、可见节点数和资源总量 |

性能目标先记录场景和设备，再确定预算；不在没有测量时承诺固定帧率。重点观察一次按钮点击是否触发无关布局、空闲时是否持续 present、连续变化的文本缓存是否无界增长。

运行现有图形测试前，先按主仓库记录的版本初始化 SDL 与 SDL_ttf submodule，再构建扩展：

```sh
git submodule update --init --recursive -- vm/third_party/SDL vm/third_party/SDL_ttf
cmake -S vm -B build/vm -DMULANG_VM_ENABLE_SDL=ON
cmake --build build/vm -j 4
bin/tau test --test modules
ctest --test-dir build/vm --output-on-failure
```

现有 modules 测试会在找不到 SDL native 库时跳过 UI 用例，报告必须区分“通过”与“跳过”。字体依赖和显示环境也需要单独满足；headless 图形后端不能验证全部输入法与窗口系统行为。本文完成源码与官方资料核对，本次文档工作没有执行上述图形测试。

## 暂不追求

以下目标明确不在第一阶段范围内，避免实现被过早拉宽：

- 完整复刻 Flutter / JavaFX / Swing 的类层次、属性系统或 CSS；
- CSS 级样式系统与选择器；
- 通用约束求解器和任意嵌套的复杂布局算法；
- 复杂 GPU compositor、独立渲染线程与多窗口 docking；
- 高级动画框架、转场与富文本编辑；
- 精确到像素的 dirty rect 与遮挡剔除；
- 用系统原生控件替换自绘控件。

这些是阶段性的取舍，不是永久否定。是否引入取决于后续测量结果与真实应用需求；在此之前，优先保证失效语义、输入正确性和资源生命周期可靠。

## 待决定事项与首批任务

后续需要逐项决定：公共 View 的最终数据形式、自定义有状态控件协议、受控与非受控输入的范围、Unicode 排版与字素处理依赖、TaskProvider 的首个实现，以及首批支持的平台和辅助功能承诺。

首批实现可以独立推进：把纯几何从 SDL 依赖中拆出，建立 NodeId 与树生命周期协议，补齐事件快照、resize、失焦取消及带超时等待接口。随后用 Button、Label、Row / Column 完成第一个声明式主循环，验证配置、状态、布局与绘制的职责确实贯通，再增加控件种类。
