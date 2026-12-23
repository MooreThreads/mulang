# mugame：pygame 风格的 SDL3 小游戏接口

`mugame` 是 Mulang 的 2D 小游戏层，目标是把 SDL3 包装成类似 Python `pygame` 的即时模式 API：初始化、打开窗口、每帧轮询输入、绘制、`flip`、按固定帧率等待，然后退出。它不要求用户直接操作 SDL 指针，也不把窗口、纹理和字体塞进 GC 堆。

本文面向使用者，说明模块划分、常用 API、与 `pygame` 的对应关系、构建方式和当前边界。实现细节在 [vm/ext/mugame_sdl.cpp](../vm/ext/mugame_sdl.cpp)；低层句柄接口在 [stdlib/mugame/sdl.ms](../stdlib/mugame/sdl.ms)。

## 与 ui.sdl / gui 的关系

仓库里已有两套图形能力：

- `ui.sdl` + `gui.*`：面向工具窗口、控件树、布局和保留式 UI。
- `mugame.sdl` + `mugame.*`：面向逐帧绘制的小游戏。

`mugame` 使用独立的 native 模块 `mugame.sdl`（`libmulang_ext_mugame_sdl.so`），因此不会改变 `ui.sdl` 的既有接口，也不会影响现有 UI 测试的固定 AST 数据。一个程序应只使用其中一套：两套模块各自初始化 SDL 并管理自己的资源表，混用会在 `shutdown` 时互相影响。

## 快速开始

```mulang
import mugame.display as display;
import mugame.draw as draw;
import mugame.event as event;
import mugame.key as key;
import mugame.time as time;
from mugame.color import rgb, WHITE;

display.init();
val screen = display.set_mode(640, 480);
display.set_caption("hello mugame");
val clock = time.clock(60);

var running = true;
while (running) {
    val events = event.get();
    for (i in 0:events.length()) {
        val ev = events[i];
        if (event.is_quit(ev) or event.is_key(ev, key.K_ESCAPE)) {
            running = false;
        }
    }

    draw.fill(screen, rgb(18, 24, 38));
    draw.circle(screen, WHITE, 320, 240, 40, 0);
    display.flip();
    clock.tick();
}

display.quit();
```

`event.get()` 每帧只应调用一次；上面的循环已经把结果保存在 `events` 中。

运行：

```sh
MULANG_CLASSPATH=stdlib bin/mlc --write-bytecode /tmp/demo.mlgb demo.ms
build/vm/mulang-vm /tmp/demo.mlgb
```

## 模块划分

| 模块 | 作用 |
| --- | --- |
| `mugame.sdl` | native 绑定：窗口、renderer、surface、绘制、字体、事件、计时 |
| `mugl` | native 绑定：离屏 EGL/GLES 上下文、GLSL 编译、uniform、逐帧像素回读 |
| `mugame.gl` | mugl 渲染结果上屏的流式纹理桥（`frame_surface` / `upload_frame`） |
| `mugame.display` | 当前窗口与屏幕、`set_mode`、`flip`、全屏、标题、图标 |
| `mugame.surface` | `Surface` 记录与方法：`fill`、`blit`、`get_at`、`set_clip` 等 |
| `mugame.draw` | 矩形、线、点、圆、椭圆、多边形 |
| `mugame.event` | 事件队列、`get` / `poll` / `wait`、分类判断 |
| `mugame.key` | 常用 keycode 常量、按键按住状态 |
| `mugame.mouse` | 鼠标位置、按键、可见性、相对模式、warp |
| `mugame.image` | 加载 PNG/BMP、创建离屏 surface、保存 PNG |
| `mugame.font` | TrueType 字体加载、测量、渲染、绘制 |
| `mugame.time` | `Clock`、`tick`、毫秒/纳秒计时、`delay` |
| `mugame.transform` | 缩放、翻转、旋转 surface |
| `mugame.color` | `Color`、`rgb` / `rgba` / `hex`、常用颜色常量 |
| `mugame.rect` | `Point`、`Rect`、碰撞、包含、并集、交集 |

推荐的导入方式与 `pygame` 的子模块习惯一致：

```mulang
import mugame.display as display;
import mugame.draw as draw;
import mugame.event as event;
import mugame.font as font;
import mugame.image as image;
import mugame.key as key;
import mugame.mouse as mouse;
import mugame.time as time;
from mugame.color import rgb, rgba, WHITE;
from mugame.surface import Surface;
```

## display

```mulang
display.init();                                  # 初始化 SDL video + TTF
display.init_with_driver("dummy");               # 指定 SDL video driver，测试用
display.quit();                                  # 释放全部 SDL 资源

val screen = display.set_mode(640, 480);         # 可缩放窗口，逻辑分辨率 640x480
val screen = display.set_mode_vsync(640, 480, true);
val screen = display.set_mode_scaled(320, 240, 3);  # 窗口 960x720，整数倍缩放
val screen = display.set_mode_ex(320, 240, 3, true);

display.set_caption("snake");
display.set_icon("icon.png");
display.flip();                                  # 把 backbuffer 提交到窗口
display.update();                                # flip 的别名

val size = display.get_size();                   # 逻辑尺寸 Point
val window_size = display.get_window_size();     # 实际窗口尺寸
display.set_fullscreen(true);
display.toggle_fullscreen();
display.set_resizable(true);
display.maximize();

display.start_text_input();      # 接收 event.TextInput（用于输入框）
display.stop_text_input();
```

`set_mode` 默认使用 SDL 的 letterbox 逻辑呈现：窗口被拉伸时，绘制坐标仍然是设定的逻辑分辨率，多出来的区域留黑边；鼠标事件坐标也会转换回逻辑坐标。`set_mode_scaled` 使用整数倍缩放，适合像素画。需要自己处理缩放时，可以用 `mugame.sdl.set_logical_size`。

`display.get_surface()` / `display.screen()` 返回当前屏幕 surface，`display.renderer()` 和 `display.window()` 供高级代码或 `image` / `font` 内部使用。

## Surface

`Surface` 是绘制目标。屏幕 surface 的 native 句柄为 0，实际指向 renderer backbuffer；其余 surface 是 `SDL_TEXTUREACCESS_TARGET` 纹理。所有 surface 使用 RGBA8888 和 alpha 混合。

```mulang
val off = image.create(128, 64);      # 离屏 surface
off.fill(rgba(0, 0, 0, 0));            # 清成透明
off.fill_rect(WHITE, 8, 8, 32, 16);
off.set_alpha(180);
off.set_color_mod(rgb(255, 200, 200));
off.set_blend(1);                     # 0 none, 1 blend, 2 add, 3 mod, 4 mul

screen.blit(off, 20, 20);
screen.blit_scaled(off, 20, 90, 64, 32);
screen.blit_rect(off, 8, 8, 16, 16, 120, 20);
screen.blit_rotated(off, 45.0, 20, 120, 64, 64, 0);

off.set_clip(0, 0, 32, 32);
off.clear_clip();
off.save("/tmp/off.png");

val pixel = off.get_at(4, 4);         # Color；读取 render target，较慢
off.destroy();
```

| 方法 | 说明 |
| --- | --- |
| `get_width()` / `get_height()` / `get_size()` / `get_rect()` | 尺寸与矩形 |
| `fill(color)` | 清空整个 surface；忽略 clip |
| `fill_rect(color, x, y, w, h)` | 填充矩形，遵守 clip |
| `draw_rect(color, x, y, w, h, stroke)` | 描边矩形，`stroke <= 0` 填充 |
| `line(color, x1, y1, x2, y2, width)` | 线 |
| `blit(source, x, y)` | 复制整个 source |
| `blit_rect(source, sx, sy, sw, sh, x, y)` | 复制 source 的一部分 |
| `blit_scaled(source, x, y, w, h)` | 缩放复制 |
| `blit_rotated(source, angle, x, y, w, h, flip)` | 旋转/翻转复制；角度单位为度，`flip` 0/1/2 |
| `set_alpha` / `set_color_mod` / `set_blend` | 纹理 alpha、tint、混合模式 |
| `set_clip` / `clear_clip` | 该 surface 的裁剪矩形 |
| `get_at(x, y)` | 读取像素 `Color` |
| `save(path)` | 保存 PNG |
| `copy()` / `subsurface(x, y, w, h)` | 复制 surface |
| `destroy()` | 释放离屏 surface；屏幕 surface 无操作 |

屏幕 surface 的 `set_alpha` / `set_color_mod` / `set_blend` 是空操作；不要把屏幕 surface 当作 `blit` 的 source。`fill` 用 `SDL_RenderClear`，所以不受 clip 影响；需要裁剪填充时用 `fill_rect`。

## draw

所有函数都接受目标 `Surface` 和 `Color`：

```mulang
draw.fill(screen, rgb(18, 24, 38));
draw.fill_rect(screen, WHITE, 10, 10, 100, 40);
draw.rect(screen, WHITE, 10, 60, 100, 40, 2);
draw.line(screen, WHITE, 0, 0, 639, 479, 1);
draw.point(screen, WHITE, 100, 100, 3);
draw.circle(screen, YELLOW, 320, 240, 24, 0);     # stroke 0 = 实心
draw.circle(screen, WHITE, 320, 240, 24, 2);      # 2px 圆环
draw.ellipse(screen, RED, 200, 120, 40, 20, 0);
draw.polygon(screen, BLUE, points, 0);            # points : Array[Point]
draw.lines(screen, WHITE, points, 2, true);       # 折线，closed 控制闭合
draw.triangle(screen, RED, a, b, c, 0);
draw.box(screen, WHITE, Rect(10, 10, 80, 40), 1);
```

多边形使用 `Array[Point]`，内部会打包成 little-endian Int64 坐标对传给 native。实心多边形使用扫描线填充，支持凹多边形；描边使用带宽度的线段。

## event

事件是普通 record，字段固定，便于模式匹配和日志：

```mulang
record Event {
    kind : EventKind,
    key : Int, scancode : Int, mod : Int, repeat : Bool,
    x : Int, y : Int, dx : Int, dy : Int,
    button : Int, wheel_x : Int, wheel_y : Int,
    text : String, window_width : Int, window_height : Int
}
```

常用入口：

```mulang
val events = event.get();          # 一次取完当前队列，Array[Event]
val ev = event.poll();             # 取一条，没有则 kind == NoEvent
val ev = event.wait(100);          # 最多等 100ms；-1 表示无限等待
event.pump();                      # 只泵事件，不取

if (event.is_quit(ev)) { ... }              # Quit 或 WindowClose
if (event.is_key(ev, key.K_ESCAPE)) { ... }
if (event.is_key_down(ev)) { ... }
if (event.is_key_up(ev)) { ... }
if (event.is_text_input(ev)) { print(ev.text); }
if (event.is_mouse_move(ev)) { ... }
if (event.is_mouse_down(ev)) { ... }
if (event.is_mouse_up(ev)) { ... }
if (event.is_mouse_wheel(ev)) { print(ev.wheel_y); }
if (event.is_window_resize(ev)) { ... }
if (event.is_mouse_button(ev, 1)) { ... }   # 1 左键，2 中键，3 右键
```

`event.is_key` 同时比较 SDL keycode 和 scancode，因此字母大小写或键盘布局变化不会影响方向键/WASD 判断。`ev.repeat` 表示按键自动重复；切换暂停之类的动作应加 `and not ev.repeat`。

事件坐标已经转换为 `display.set_mode` 的逻辑坐标。`dx` / `dy` 是相邻鼠标事件的逻辑坐标差，不是窗口像素差。`mod` 是 SDL 修饰键掩码；也可以用 `event.has_shift` / `has_ctrl` / `has_alt` / `has_gui`。

## key / mouse

```mulang
if (key.pressed(key.K_LEFT)) { ... }     # 当前是否按住
if (key.is_pressed(key.K_SPACE)) { ... } # 别名
val name = key.name(key.K_LEFT);         # "Left"
val code = key.scancode(key.K_A);        # keycode -> scancode

val pos = mouse.get_pos();               # Point
val x = mouse.get_x();
val buttons = mouse.get_pressed();       # Buttons { left, middle, right }
mouse.set_visible(false);
mouse.set_relative(true);                # 需要已有 display
mouse.warp(320, 240);
```

`mugame.key` 提供 `K_A`..`K_Z`、`K_0`..`K_9`、方向键、Home/End/PageUp/PageDown、Shift/Ctrl/Alt 左右键、F1..F12、Backspace/Tab/Return/Escape/Space/Delete，以及 `MOD_SHIFT` / `MOD_CTRL` / `MOD_ALT` / `MOD_GUI`。

## image / font

```mulang
val hero = image.load("assets/hero.png");        # PNG 或 BMP
val hero = image.load_colorkey("hero.bmp", rgb(255, 0, 255));
val blank = image.create(64, 64);
image.save(screen, "/tmp/frame.png");

if (font.available()) { ... }                       # 构建时是否包含 SDL_ttf
val face = font.load("assets/DejaVuSans.ttf", 24);
val face = font.default_font(24);                # path 为空时查找常见系统字体；
                                                  # 也可用 MULANG_GAME_FONT 指定默认路径
val measured = font.size(face, "score: 10");      # Point
val label = font.render(face, "score: 10", WHITE);
screen.blit(label, 10, 10);
label.destroy();
font.draw(screen, face, "score: 10", WHITE, 10, 10);
font.draw_centered(screen, face, "PAUSED", WHITE, 320, 240);
font.destroy(face);
```

`image.load` 通过 `SDL_LoadSurface` 读取，因此支持 SDL3 自带的 PNG 和 BMP；当前不提供 JPG/GIF。加载失败、字体找不到等 native 错误会终止 VM 程序，没有异常捕获语法；需要容错时先用 `std.fs.exists` 检查路径，或提供 fallback 字体路径。

`font.render` 每次都会创建一张纹理；频繁绘制的分数/标题应缓存 surface，只在文本变化时重新 render。空字符串会得到 1x1 的透明 surface。

## time

```mulang
val clock = time.clock(60);
val dt = clock.tick();          # 距上次 tick 的毫秒数；第一次为 0
val dt = clock.tick_at(30);     # 临时改目标帧率
val fps = clock.get_fps();
val elapsed = clock.get_time();
clock.reset();

time.delay(10);
val ms = time.get_ticks();
val ns = time.get_ticks_ns();
```

`Clock.tick` 会按 `1000 / fps` 睡到下一帧，返回的是睡眠前的实际间隔。第一帧不睡眠，适合直接进入循环。长时间卡顿后 `dt` 可能很大；游戏逻辑应自己限制（例如最多按 250ms 更新），避免一次补太多步。

## transform

```mulang
val big = transform.scale(tile, 96, 96);
val smooth = transform.smoothscale(tile, 96, 96);   # 当前同 scale
val mirrored = transform.flip(tile, true, false);
val rotated = transform.rotate(tile, 45.0);         # 返回能容纳旋转结果的 surface
big.destroy();
```

`rotate` 按角度计算外接矩形并创建新 surface；旋转后的内容会保留透明边缘。`flip` 返回新 surface，原 surface 不变。

## mugl：离屏 GL 模块

`mugl`（`libmulang_ext_mugl.so`，实现于 [vm/ext/mugl.cpp](../vm/ext/mugl.cpp)）为 shader 类渲染提供无窗口的 GLES 3 上下文。它通过 EGL 设备平台优先选择硬件 EGL 设备（例如摩尔线程集显的 `libEGL_mtgpu`），找不到时回退软件设备或默认显示，因此同一份字节码可以在服务器上无头验证。shader 源码就是 mulang 程序里的普通字符串：

```mulang
import mugl;
import std.tensor as tensor;
from std.tensor import F32;
import mugame.gl as gl;

mugl.init(800, 450);                       # 打开离屏上下文
val prog = mugl.build_program(vs_src, fs_src);
mugl.use_program(prog);
mugl.uniform_f2("uRes", 800.0, 450.0);

var pixels = tensor.empty[F32, 1440000]([1440000]);
mugl.render(pixels);                       # 全屏三角形 + RGBA/255 写入 Tensor

# mugame 侧用流式纹理上屏
val frame = gl.frame_surface(screen.renderer, 800, 450);
gl.upload_frame(frame, 800, 450, pixels);
screen.blit(frame, 0, 0);
```

要点：

- `build_program(vertex, fragment)` 编译 GLSL ES 3.00 着色器，失败时通过 `External call failed` 抛出完整的编译日志。
- uniform 接口为 `uniform_f` / `uniform_f2` / `uniform_f3` / `uniform_f4`（F64 标量直传）与 `uniform_f4v(name, tensor)`（F32 Tensor 一次性上传 `vec4 name[N]` 数组）。被着色器优化掉的 uniform 静默忽略。
- `render(var target)` 要求连续一维 F32 Tensor 且不少于 `宽*高*4` 个元素；写入发生在回读成功之后（staged write）。行序翻转为顶行在前。
- mulang 数值类型不隐式转换：打包 uniform 数组时用 `cvtFloat` 显式从 Double 转成 Float；[tank3d](../examples/mugame/tank3d.ms) 的 `pack_scene` 是完整示例。
- `mugame.sdl` 相应新增 `create_streaming_texture` 与 `update_texture_rgba_f32`（像素以 0..1 的 RGBA 连续 F32 Tensor 表示，上传到 SDL 流式纹理）。

构建（依赖系统 EGL / GLESv2，通过 pkg-config 发现；缺失时跳过该模块并告警）：

```sh
cmake -S vm -B build/vm-mugame -DMULANG_VM_ENABLE_SDL=ON
cmake --build build/vm-mugame --target mulang_ext_mugl mulang_ext_mugame_sdl -j 8
cp build/vm-mugame/libmulang_ext_mugl.so build/vm-mugame/libmulang_ext_mugame_sdl.so build/vm/
```

`build/vm` 日常以 `MULANG_VM_ENABLE_SDL=OFF` 配置时没有这两个目标；在独立目录构建后把产物复制到 `mulang-vm` 旁边即可被 `MULANG_EXT_PATH` / 可执行文件目录搜索发现。

## color / rect

```mulang
val sky = rgb(30, 144, 255);
val translucent_sky = rgba(30, 144, 255, 180);
val blue = hex(0x1e90ff);
val grey = gray(128);
val softer = with_alpha(sky, 100);
val mixed = mix(RED, BLUE, 128);

val p = point(10, 20);
val r = rect(10, 10, 100, 40);
if (collide(r, other)) { ... }
if (collidepoint(r, x, y)) { ... }
val clipped = intersection(r, other);
val bounds = union(r, other);
```

`Color` 的通道会自动 clamp 到 0..255；`mix` 的 `amount` 是 0..255。

## 与 pygame 的对应

| pygame | mugame |
| --- | --- |
| `pygame.init()` | `display.init()` |
| `pygame.quit()` | `display.quit()` |
| `pygame.display.set_mode((w, h))` | `display.set_mode(w, h)` |
| `screen.fill(color)` | `screen.fill(color)` |
| `pygame.draw.rect(screen, color, rect, width)` | `draw.rect(screen, color, x, y, w, h, width)` |
| `screen.blit(image, (x, y))` | `screen.blit(image, x, y)` |
| `pygame.image.load(path)` | `image.load(path)` |
| `pygame.font.Font(path, size)` | `font.load(path, size)` |
| `font.render(text, True, color)` | `font.render(font_handle, text, color)` |
| `pygame.event.get()` | `event.get()` |
| `pygame.key.get_pressed()` | `key.pressed(key.K_*)` |
| `pygame.mouse.get_pos()` | `mouse.get_pos()` |
| `pygame.time.Clock().tick(60)` | `time.clock(60)` + `clock.tick()` |
| `pygame.transform.rotate(surface, angle)` | `transform.rotate(surface, angle)` |
| `pygame.mixer` | 暂未提供 |

## 构建与安装

`mugame` 需要 SDL3 和 SDL_ttf submodule，并且 VM 以 `MULANG_VM_ENABLE_SDL=ON` 配置：

```sh
git submodule update --init --recursive
MULANG_VM_ENABLE_SDL=ON bootstrap/build.sh
```

构建后应存在：

```text
build/vm/libmulang_ext_mugame_sdl.so
```

如果不使用 bootstrap，也可以直接配置：

```sh
cmake -S vm -B build/vm -DMULANG_VM_ENABLE_SDL=ON
cmake --build build/vm -j 4
```

`bootstrap/build.sh` 会保留 `build/vm/CMakeCache.txt` 中已有的 `MULANG_VM_ENABLE_SDL` 值；也可以用环境变量覆盖。安装脚本会自动复制 `libmulang_ext_mugame_sdl.so` 和 `stdlib/mugame`。扩展仍然依赖 SDL3 / SDL_ttf 共享库；如果目标机器没有系统安装对应库，需要把 `build/vm/third_party/SDL` 和 `build/vm/third_party/SDL_ttf` 加入 `LD_LIBRARY_PATH`：

```sh
bootstrap/install.sh /path/to/prefix
```

在源码树中运行示例。`run.sh` 会把字节码缓存到 `build/mugame/`，源码没变时跳过编译：

```sh
examples/mugame/run.sh snake
examples/mugame/run.sh bouncing_ball
examples/mugame/run.sh othello
```

也可以手动编译一次再运行：

```sh
MULANG_CLASSPATH=stdlib bin/mlc --write-bytecode /tmp/ball.mlgb examples/mugame/bouncing_ball.ms
build/vm/mulang-vm /tmp/ball.mlgb
```

无头验证（CI / Xvfb / dummy）：

```sh
SDL_VIDEODRIVER=dummy GAME_FRAMES=120 GAME_SCREENSHOT=/tmp/ball.png \
    build/vm/mulang-vm /tmp/ball.mlgb
```

`bouncing_ball.ms`、`snake.ms` 和 `othello.ms` 都识别 `GAME_FRAMES`（跑多少帧后退出）和 `GAME_SCREENSHOT`（退出前保存 PNG）。`othello.ms` 是从旧版 pygame 编译路径迁移的人机黑白棋，支持合法落点提示、自动跳过和终局计分；还可设置 `GAME_AUTOPLAY=1` 运行完整自动对弈。玩法、独立规则测试及截图命令见 [小游戏示例](../examples/mugame/README.md)。测试还可以调用 `display.init_with_driver("dummy")` 显式选择 dummy 驱动。

## 运行与迭代

`bin/mlc FILE` 每次都会重新做链接、类型检查和代码生成，然后才启动 VM。当前自举类型检查器对“导入标准库的完整程序”仍然较慢，开发机上一次 `snake.ms` 的 `mlc --write-bytecode` 约 9 秒（其中 `--check` 约 3.7 秒），而字节码本身启动只要约 0.2–0.3 秒。因此迭代时建议先输出字节码，之后只重跑 VM：

```sh
# 第一次或源码变化后
MULANG_CLASSPATH=stdlib bin/mlc --write-bytecode /tmp/snake.mlgb examples/mugame/snake.ms

# 之后反复运行
build/vm/mulang-vm /tmp/snake.mlgb
```

`--check` 只做解析、链接和类型检查，适合验证语法/类型错误，不会运行游戏。

## 调试打点

`std.debug` 提供环境变量控制的计时打点，输出到 stderr，默认完全不打印：

```sh
# 只看编译器各阶段
MULANG_DEBUG_TIMING=1 bin/mlc --check examples/mugame/snake.ms

# 同时看 mugame 启动和资源加载
MULANG_DEBUG_TIMING=1 build/vm/mulang-vm /tmp/snake.mlgb
```

编译路径会打印 `mlc: link / check / codegen / write / run` 的增量耗时；运行时会在 `mugame.display.init`、`set_mode`、`image.load`、`font.load` 等位置打印 `+Nms (total Nms)`。这对区分“编译慢”“SDL 初始化慢”和“资源解码慢”很有用。

用户代码也可以直接使用同一套打点：

```mulang
import std.debug as debug;

val watch = debug.stopwatch("my-game");
watch.mark("config loaded");
val level = image.load("level.png");
watch.mark("level decoded");
watch.finish();                 # 打印 total
```

`std.debug.mark("label")` 可以输出单条标记。需要每帧计时时，用 `mugame.time.get_ticks_ns()` 自己计算差值，避免每帧调用 wall-clock 打点。

## 当前边界

`mugame` 是第一阶段的小游戏层，明确不包含：

- 音频与 mixer（`SDL_AUDIO` 仍关闭）。
- 手柄、摇杆、触屏手势。
- 多窗口与多 renderer 的完整管理；公共 `display.*` 面向单个当前窗口。
- 剪贴板、输入法候选、系统文件对话框。
- 异常捕获与“加载失败返回 None”的 API；native 失败会终止程序。
- 真正的软件 surface 像素编辑；`get_at` 读取的是 render target，成本较高。
- JPG/GIF/WEBP 图片。

已经具备的是小游戏最常用的闭环：窗口、逻辑缩放、输入、离屏 surface、图片、字体、基础图元、旋转缩放、固定帧率、截图和无头测试。后续如果加入音频/手柄，应继续放在 `mugame.*` 命名空间下，并保持 `ui.sdl` 与 `mugame.sdl` 的边界。
