# Immediate mode 层（gui.imgui）现状与 Dear ImGui 对照

本文梳理 `stdlib/gui/imgui.ms` 当前提供的控件与行为，对照 Dear ImGui（含其文件对话框生态的惯用做法），列出版本差距并给出补齐次序。实现依据为当前工作区的 imgui / ra_viewer 源码；本文是设计盘点，不含已实现结论之外的承诺。保留式 UI 的整体演进仍以 [ui_system.md](ui_system.md) 为准，本文只覆盖 immediate mode 工具层。

## 当前已实现清单

| 类别 | API | 备注 |
|---|---|---|
| 窗口 | `begin_window` / `begin_host_window` / `end_window` | 拖动、折叠标记、点击置顶、双轴滚轮滚动、内容高度钳制；host 变体每帧跟随宿主窗口边界 |
| 基础控件 | `button` `checkbox` `selectable` `collapsing_header` | selectable 为全宽行，选中/悬停高亮 |
| 数值控件 | `slider_int` `slider_double` `drag_int` | drag_int 带迷你滑轨外观，行内拖动 |
| 展示 | `text` `text_small` `text_color` `progress` `plot_lines` `separator` | 单色、单线图 |
| 布局 | `same_line` `push_id` / `pop_id` | 光标流式布局，ID 栈隔离同名控件 |
| 自绘 | `canvas` `draw_fill` `draw_outline` `draw_line` `draw_text` | 绝对坐标写入当前窗口命令表，受窗口裁剪 |
| 输入与查询 | `process_event` `new_frame` `render`、鼠标位置/按下/释放/滚轮双轴、`is_item_hovered` `is_window_hovered` `item_x/y/w/h` `text_width` | 一次性输入快照；无键盘控件消费 |

## 文件对话框现状对照

当前 `ra_viewer` 的 "open trace file" 对话框是普通 imgui 窗口 + selectable 列表。与 Dear ImGui 生态（核心 `BeginPopupModal` + 社区 ImGuiFileDialog 惯例）逐项对照：

| 能力 | Dear ImGui 生态 | 现状 | 差距评级 |
|---|---|---|---|
| 模态 | `OpenPopup` + `BeginPopupModal`，背景压暗，其余窗口不收输入 | **已实现**（`begin_modal`，Esc 默认关闭） | 已补 |
| 路径输入 | 文件名可编辑（InputText），支持粘贴绝对路径直达 | **已实现**（path/file 两个 `input_text`，绝对路径直达） | 已补 |
| 过滤 | 过滤器下拉 + 即时键入过滤（如 `*.json`） | 固定 `.json` 后缀 + all files 开关，无即时过滤 | 中 |
| 打开方式 | 双击目录进入、双击文件打开（`IsMouseDoubleClicked`） | 单击进入/选中 + open 按钮；无双击检测 | 中 |
| 键盘导航 | 上下键移动选择、Enter 打开、Esc 关闭 | 仅 Esc（应用级），无焦点与键盘路由 | 中 |
| 列表内容 | 名称/大小/时间列（Table）、排序、图标、书签、前进后退历史 | 单列名字，目录 `/` 后缀，无元数据与历史 | 低（工具场景） |
| 列表滚动 | `BeginChild` 独立滚动区 + 可见滚动条 + `ScrollToItem` | **已实现** child 双轴滚动 + 可拖滚动条；`ScrollToItem` 仍缺 | 中（余 ScrollToItem） |
| 按钮状态 | 无选择时 open 禁用态 | 恒可用，空选时静默无操作 | 低 |
| 错误展示 | 行内错误行 + 可关闭 | 单行红字，切换目录即消失 | 低 |
| 尺寸交互 | 右下角 resize grip，对话框可拉伸 | 固定尺寸 | 低 |

## 控件级差距总表

按 Dear ImGui 的公开控件面（`imgui.h` + Demo 窗口）逐类对照。"阶段"列的建议见下节。

| 类别 | Dear ImGui | 缺失项 | 建议 |
|---|---|---|---|
| 文本输入 | InputText / InputTextMultiline / InputScalar | **完全缺失**：无编辑、光标、选区、IME、剪贴板；文件名输入、过滤键入、数值直接键入都依赖它 | P0 |
| 弹层 | BeginPopup / BeginPopupModal / BeginTooltip / 弹层上下文 | 全缺失：无模态、无 tooltip、无右键菜单；对话框模态与 combobox 都依赖弹层系统（弹层是独立 z 层 + 自动定位 + 点击外部关闭） | P0 |
| 组合框 | BeginCombo / EndCombo（含预览、搜索型 combobox） | **已实现**（基础形态；搜索型待 InputText 组合） | 已补 |
| 子区域 | BeginChild：独立裁剪/滚动的子区，列表、侧栏的基础 | 全缺失；当前只有整窗滚动。列表框（ListBox）、表格内滚动都由 child 实现 | P0 |
| 窗口滚动条 | 双轴自动滚动条（自动隐藏、可拖动、overlay 细条） | **imgui 窗口自身无滚动条**（仅 ra_viewer 的 canvas 自绘了一套）；列表/长内容只能滚轮 | P0 |
| 双击与点击计数 | IsMouseDoubleClicked / IsItemClicked(click_count) | 缺失；影响列表打开交互与控件 reset 惯例 | P1 |
| 键盘路由 | 焦点链（Tab）、快捷键、激活（IsItemFocused/Activated）、游戏手柄 | 缺失：键盘只透传给应用；无控件级焦点 | P1 |
| 修饰键 | Ctrl/Shift/Alt（复制粘贴、多选、范围选） | 缺失：事件快照不含 modifiers | P1 |
| 树 | TreeNode：缩进层级、open-on-arrow、叶子节点、默认展开参数 | collapsing_header 仅有单级开合；无嵌套树（调试器/文件树需要） | P1 |
| 表格 | BeginTable：列宽拖动、排序、表头、跨列 selectable | 全缺失；事件表、文件列表多列都受制于流式布局 | P2 |
| 页签 | BeginTabBar / TabItem | 全缺失 | P2 |
| 菜单 | BeginMenuBar / BeginMainMenu / MenuItem | 全缺失 | P2 |
| 列表框 | ListBox（child + selectable 封装）、多选（范围/反选） | selectable 单选形态；无多选语义 | P1 |
| 单选 | RadioButton | **已实现** | 已补 |
| 数值 | InputInt ± 步进按钮、log 滑条、垂直滑条、DragFloat/DragDouble | drag 仅 Int；无 ± 步进；无 log 刻度 | P2 |
| 颜色 | ColorEdit3/4、ColorPicker | **已实现**滑条形态（拾色器面板未含） | 已补（余拾色器） |
| 图像 | Image / ImageButton、纹理坐标 | canvas 体系可画色块，但无纹理采样控件 | P2 |
| 绘制 | DrawList：贝塞尔、弧、多边形、路径、抗锯齿线、纹理 | 仅矩形/线/文本；无抗锯齿（扫描线与折线在密集时锯齿明显） | P2 |
| 布局 | BeginGroup、列（columns）、缩进/间距查询、SetItemDefaultFocus、光标直接设置 | same_line 之外无分组回退/光标编程 | P2 |
| 查询 | IsItemActivated/Deactivated/Edited、hover 延迟共享、SetScrollToItem、窗口 Appearing/Focused | 仅 is_item_hovered（无延迟）、item_x/y/w/h；无滚动定位 | P1 |
| 字体 | 多字号动态、glyph 范围、运行时重建 atlas | 加载时固定 22/18 两档；无法中途换字号或加载图标字体 | P2 |
| 样式 | Style 栈（颜色/圆角/间距逐项 Push/Pop）、主题切换 | 全局固定 Style/Palette 记录，无 Push/Pop | P2 |
| 光标 | 鼠标指针形状切换（手型/调节箭头/文本） | 缺失 | P3 |
| 停靠/视口 | Docking、多 OS 视口 | 明确不做（ui_system.md 已列"暂不追求"） | — |

另有两项行为级差距：圆角与悬停过渡（Dear ImGui 全控件圆角 + 动画缓动，我们为直角无过渡）；命令合并与顶点缓冲（我们逐命令立即调用 SDL，无批处理，控件量大时是性能边界）。

## 建议补齐次序

P0（解锁对话框与列表体验的基础设施）——**已实现**：

1. 窗口可视滚动条：双轴，thumb 可拖、track 可点，滚轮优先路由给光标下的 child，窗口在 end_window 收尾消费
2. `begin_child` / `end_child`：独立裁剪（命令级 clip 与窗口 rect 相交）、独立双轴滚动与滚动条、inner width 钩子
3. 弹层系统：`open_popup` / `begin_popup`（外点关闭）、`open_modal` / `begin_modal`（居中、背景压暗、阻断普通窗口输入、Esc 默认关闭）、`begin_tooltip`（跟随指针、离开即关）；弹层窗口无标题栏，渲染在普通窗口之上
4. `input_text`：单行、点击定位光标（UTF-8 边界感知的左右/Backspace/Delete/Home/End）、SDL 文本输入事件；依赖 ui.sdl 的 `EventTextInput`、`event_text`、`clipboard_text` 与 alpha 混合。选区与 IME 组合态仍待 P1 修饰键事件

P1（对话框直接受益）——**已实现**：combobox（`begin_combobox`/`end_combobox`/`close_combobox`，弹层+child 下拉）、双击检测（`is_mouse_double_click`/`is_item_double_clicked`，基于 ui.sdl 新增的 `ticks`）、键盘焦点链（Tab/Shift+Tab 遍历、Enter 激活、Esc 关弹层、焦点环、`is_item_focused`/`is_item_activated`）、修饰键快照（`event_mods`、`is_ctrl_down`/`is_shift_down`）、ListBox 封装（`begin_listbox`/`end_listbox`）、TreeNode（`tree_node`/`tree_pop`，缩进+id 命名空间）、`scroll_to_item`（child/窗口递延滚动；child 滚动改为按自身 id 持久化，修复与窗口滚动双重偏移）。上下键焦点移动未包含（方向键保留给滑条与文本编辑）。

P2（通用工具窗形态）——**已实现**：加权 Table（`begin_table`/`table_setup_column`/`table_next_column`/`table_end_row`/`end_table`，行高取最高单元格）、Tab 页签（`begin_tab_bar`/`tab_item`/`end_tab_bar`，按 label 哈希的跨帧稳定身份、下一帧生效切换）、菜单栏（`begin_menu_bar`/`menu_item`/`begin_menu`/`end_menu`，子菜单为锚定弹层，选中即收起；嵌套子菜单暂为占位）、InputInt 步进（`input_int`，± 区按住 400ms 后每 120ms 连发）、图像控件（纹理命令 + `image`/`image_button`，按原始尺寸布局）、`draw_bezier` 二次曲线与 `draw_line_aa` 斜线软化、`reload_fonts` 运行时改字号、`push_style`/`pop_style` 样式快照栈（深 8）。

P3（打磨）——**已实现**：`radio_button`（分段圆环 + 激活圆点，点击帧返回真）、`color_edit`（色板 + 十六进制读数 + RGBA 四滑条，经样式栈逐通道着色）、光标形状（ui.sdl 缓存系统光标；控件悬停自动手型、输入框激活自动文本型，render 每帧统一应用，`set_cursor` 手动覆盖）、圆角与缓动（`corner_radius` 样式字段 + 行带光栅化圆角填充；悬停着色按控件 id 记录起始时刻、120ms 渐变）。

## 对当前对话框的即时改进

在 P0 落地前，现有对话框可低成本改善：open 按钮在无选择时绘制禁用态；目录行与文件行用不同颜色区分目录；显示条目计数与当前过滤条件；错误行增加关闭标记。这些不引入新控件。
