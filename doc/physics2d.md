# physics2d：Mulang 的二维刚体物理引擎

`physics2d` 是用 Mulang 实现的二维刚体物理库，目标是在不引入 C++ 物理依赖的前提下提供 Box2D 风格的能力：世界、刚体、fixture、凸多边形/圆、接触求解、关节、睡眠、查询和调试绘制。核心模块只依赖 `std.math`，可以直接在 VM 后端运行；调试绘制另依赖 `mugame`。

```mulang
import physics2d.body as body;
import physics2d.world as physics;

val world = physics.create(0.0, -10.0);
val ground = physics.add_box(world, body.static_kind(), 0.0, -0.5, 12.0, 0.5,
    physics.material(1.0, 0.7, 0.0));
val box = physics.add_box(world, body.dynamic_kind(), 0.0, 5.0, 0.5, 0.5,
    physics.material(1.0, 0.5, 0.1));

for (i in 0:180) {
    physics.step(world, 1.0 / 60.0);
}
print(physics.body_at(world, box).position.y);
```

坐标系约定与 Box2D 一致：长度单位为米，角度为弧度，X 向右、Y 向上；重力通常写成 `(0.0, -10.0)`。库本身不规定像素比例，示例用 `physics2d.debug` 的相机把米换算成像素并翻转 Y 轴。

## 快速开始

构建（只需核心库时不需要 SDL）：

```sh
bootstrap/build.sh
MULANG_CLASSPATH=stdlib bin/mlc --check test/mulang/tests/physics2d_test.ms
```

运行交互示例（需要启用 SDL 的 mugame 扩展）：

```sh
MULANG_VM_ENABLE_SDL=ON bootstrap/build.sh
examples/physics2d/run.sh
```

无头验证：

```sh
SDL_VIDEODRIVER=dummy GAME_FRAMES=180 GAME_SCREENSHOT=/tmp/physics2d.png \
    examples/physics2d/run.sh
```

录制演示视频：

```sh
# 10 秒、60 fps，脚本自动执行拖拽、落球、砸金字塔、压桥等动作
examples/physics2d/record.sh physics2d.mp4 10 60
```

`record.sh` 用 `GAME_SHOWCASE=1` 启动脚本化交互，逐帧保存 PNG，再用 ffmpeg 编码为 H.264 MP4。也可以直接控制逐帧输出：

```sh
SDL_VIDEODRIVER=dummy GAME_FRAMES=600 GAME_SHOWCASE=1 \
GAME_RECORD_DIR=/tmp/physics2d-frames GAME_RECORD_EVERY=1 \
    examples/physics2d/run.sh

ffmpeg -y -framerate 60 -i /tmp/physics2d-frames/frame_%05d.png \
    -c:v libx264 -pix_fmt yuv420p physics2d.mp4
```

`GAME_RECORD_DIR` 不为空时，demo 每 `GAME_RECORD_EVERY` 帧保存一张 `frame_00000.png`；目录会自动创建。`GAME_SHOWCASE` 模式使用固定 60 Hz、每帧一步的物理步进，因此视频时间轴与物理时间轴一致，不受 PNG 编码速度影响。

如果在桌面上录制真实鼠标操作，可以用 OBS Studio（Wayland 下选择 PipeWire 屏幕/窗口源），或 X11 下直接抓窗口：

```sh
ffmpeg -f x11grab -framerate 60 -video_size 960x640 -i :0.0+0,0 \
    -c:v libx264 -pix_fmt yuv420p physics2d-interactive.mp4
```

坐标 `+0,0` 需要替换成窗口位置；可以先用 `xwininfo -root -tree` 找到 `mulang physics2d` 窗口。

示例场景包含金字塔堆叠、可拖拽刚体、旋转跷跷板、铰接桥、直线滑轨和斜坡滚球。交互：

| 操作 | 行为 |
| --- | --- |
| 鼠标左键拖动刚体 | 创建临时 mouse joint 拖动 |
| 点击空白处 / 空格 | 在鼠标位置生成物体 |
| `r` | 重建场景 |
| `p` | 暂停/继续物理 |
| `c` | 显示/隐藏接触点 |
| `a` | 显示/隐藏 AABB |
| `esc` | 退出 |

## 模块结构

| 模块 | 作用 |
| --- | --- |
| `physics2d.math` | `Vec2`、`Rot`、`Transform`、`AABB`、向量/旋转运算、2x2 约束求解 |
| `physics2d.shape` | 圆、矩形、任意凸包、质量属性、点包含、AABB |
| `physics2d.fixture` | 形状 + 密度/摩擦/恢复系数/传感器/碰撞过滤，世界空间缓存 |
| `physics2d.body` | 刚体类型、质量/质心/转动惯量、力/冲量、变换、阻尼、睡眠 |
| `physics2d.collision` | 圆-圆、多边形-圆、多边形-多边形 manifold，射线检测 |
| `physics2d.joint` | distance / revolute / prismatic / weld / mouse joint |
| `physics2d.world` | 世界、broadphase、接触缓存、顺序冲量求解、位置修正、睡眠、查询 |
| `physics2d.debug` | 基于 mugame 的即时模式调试绘制 |

核心模块之间不存在循环依赖，可以只导入需要的部分。`physics2d.world` 和 `physics2d.debug` 之上没有全局状态；多个世界可以同时存在。

## 核心概念

### World

`World` 持有刚体、关节、当前接触和求解参数。刚体以稳定整数 id 表示，id 就是数组槽位；`destroy_body` 只把槽位标记为 disabled，已有 id 不会变成悬空指针。

```mulang
val world = physics.create(0.0, -10.0);
physics.set_iterations(world, 8, 3);         # velocity / position 迭代次数
physics.set_gravity(world, 0.0, -9.8);
physics.set_warm_starting(world, true);
physics.set_allow_sleep(world, true);

physics.step(world, 1.0 / 60.0);
```

`step` 会依次完成：速度积分、broadphase/窄相、接触与关节准备、warm start、速度迭代、位置积分、位置修正、睡眠更新、清空力。`dt` 会被限制在 0.25 秒以内；建议使用固定步长，例如 1/60 或 1/30，而不是直接把帧间隔传进去。

### Body

三种刚体类型：

```mulang
body.static_kind()       # 不动，质量视为无限
body.kinematic_kind()    # 由速度驱动，不受力/重力影响
body.dynamic_kind()      # 受力、重力、冲量
```

常用入口：

```mulang
val b = body.dynamic(0.0, 5.0);
body.add_fixture(b, fixture.make(shape.box(0.5, 0.5), 1.0, 0.5, 0.1));
val id = physics.add_body(world, b);

body.set_transform(b, 1.0, 2.0, 0.3);
body.set_linear_velocity(b, 2.0, 0.0);
body.set_angular_velocity(b, 1.0);
body.apply_force(b, 10.0, 0.0);
body.apply_force_at(b, 10.0, 0.0, 1.0, 0.0);
body.apply_impulse(b, 0.0, 5.0);
body.apply_impulse_at(b, 0.0, 5.0, 0.5, 0.0);
```

`body.apply_force*` 和 `apply_impulse*` 只对 dynamic 刚体生效。力在每次 `step` 末尾清空；冲量立即改变速度。

质量属性由 fixture 自动计算：

```mulang
val value = body.dynamic(0.0, 0.0);
body.add_fixture(value, fixture.create(shape.box(1.0, 1.0), 1.0));
body.add_fixture(value, fixture.create(shape.circle_at(3.0, 0.0, 1.0), 1.0));
# value.mass / value.inertia / value.local_center 已包含两个 fixture
```

`position` 是刚体原点，`local_center` 是质心在局部坐标中的位置；力和冲量按质心计算力矩，因此偏心 fixture 的组合体也能正确旋转。

睡眠：静止一段时间后 dynamic 刚体进入睡眠；通过接触或关节连通的 dynamic 刚体作为岛一起休眠。新接触只会唤醒被撞到的岛，不会打断无关场景；也可以显式唤醒：

```mulang
world.wake_body(world, id);          # 唤醒 id 所在的整个睡眠岛
body.wake(world.body_at(world, id)); # 只唤醒单个刚体，下一次接触会传播到同岛
world.set_sleep_thresholds(world, 0.05, 0.05, 0.5);  # 线速度、角速度、持续秒数
```

### Fixture 与 Shape

`shape` 是局部坐标中的几何体，`fixture` 把形状、材料和碰撞过滤绑到刚体上。一个刚体可以有多个 fixture，用局部偏移构造组合体。

```mulang
val circle = shape.circle(0.5);
val circle2 = shape.circle_at(1.0, 0.0, 0.5);        # 局部圆心偏移
val box = shape.box(0.5, 1.0);                       # 以原点为中心的矩形
val ramp = shape.box_at(1.0, 0.1, 0.0, 0.0, 0.3);    # 局部旋转
val poly = shape.polygon([vec2(0.0,0.0), vec2(1.0,0.0), vec2(0.5,1.0)]);

val f = fixture.make(box, 1.0, 0.6, 0.05);  # density, friction, restitution
fixture.create(box, 1.0);                    # friction/restitution 默认 0.2 / 0
fixture.make_sensor(box);                    # sensor，无碰撞响应
```

`shape.polygon` 自动做凸包、去除重复/共线点并统一为逆时针；少于三个非共线点会得到空多边形（不参与碰撞），不会抛异常。`shape.polygon_ok` 可以预检查。

fixture 过滤：

```mulang
f.category = 0x0001;
f.mask = 0xFFFE;      # 不与该位上的对象碰撞
f.group = -1;         # 同组负值永不碰撞；正值强制碰撞
f.sensor = true;      # 产生接触但不施加冲量
f.enabled = false;    # 关闭该 fixture
```

`should_collide` 的规则：同组非零时优先 group（正值碰撞、负值不碰撞）；否则要求双方 category 与对方 mask 都非零。

### 关节

关节在 `physics2d.joint` 中创建，通过 `world.add_joint` 加入世界：

```mulang
val hinge = joint.revolute(body_a, body_b, 0.0, 5.0);
joint.set_enable_motor(hinge, true, 2.0, 100.0);  # enabled, speed, max force/torque
joint.set_limits(hinge, true, -0.5, 0.5);          # rad 或 m
physics.add_joint(world, hinge);

val slider = joint.prismatic(body_a, body_b, 0.0, 3.0, 1.0, 0.0);
joint.set_limits(slider, true, -2.0, 2.0);

val spring = joint.distance(body_a, body_b, 0.0, 5.0, 2.0, 5.0);
joint.set_frequency(spring, 4.0, 0.5);             # Hz, damping ratio
joint.set_length(spring, 1.5);

val rigid = joint.weld(body_a, body_b, 0.0, 2.0);
val drag = joint.mouse(body, 5.0, 0.0);
joint.set_target(drag, 0.0, 2.0);                  # 拖动时更新
physics.add_joint(world, drag);
physics.destroy_joint(world, index);               # 用 add_joint 返回的下标
```

关节默认不产生连接体之间的碰撞；需要时：

```mulang
joint.set_collide_connected(hinge, true);
```

支持的约束：

| kind | 约束 | motor | limits | soft |
| --- | --- | --- | --- | --- |
| distance | 两个锚点距离 | - | - | 频率/阻尼 |
| revolute | 共享点 + 相对角度 | 角速度 | 角度 | - |
| prismatic | 沿轴滑动 + 锁相对角度 | 线速度 | 平移 | - |
| weld | 共享点 + 锁相对角度 | - | - | - |
| mouse | 刚体上一点拉向世界目标 | - | - | 频率/阻尼 + max force |

`max_motor_force` 对 revolute 是最大力矩，对 prismatic 是最大力。`mouse` 的 `max_force` 限制累计冲量，默认 1000。

### 接触

每次 `step` 会重建接触。当前接触可以从 world 读取，用于传感器事件、落脚点特效或调试：

```mulang
for (i in 0:physics.contact_count(world)) {
    val contact = physics.contact_at(world, i);
    if (contact.sensor) { ... }
    for (j in 0:contact.point_count) {
        val point = contact.points[j];
        # point.point_a / point.point_b / point.normal_impulse ...
    }
}
```

`contact.normal` 从 body_a 指向 body_b，`points[k].separation` 为负表示穿透。`contact.touching` 在生成接触时为 true；库不提供 Box2D 的 begin/end contact 回调，使用轮询即可。

### 查询

```mulang
val bodies = physics.point_query(world, 1.0, 2.0);
val nearby = physics.aabb_query(world, -1.0, -1.0, 1.0, 1.0);
val hit = physics.ray_cast(world, 0.0, 10.0, 0.0, -10.0);
if (hit.hit) {
    print(hit.body);
    print(hit.point.x);
    print(hit.normal.y);
    print(hit.fraction);        # 0..1
}
```

`point_query` / `aabb_query` 返回启用的刚体 id 数组，按 id 顺序。射线检测会遍历所有 fixture 并返回最近命中；从形状内部出发时 fraction 为 0。

### 调试绘制

```mulang
import mugame.display as display;
import physics2d.debug as debug;

val screen = display.set_mode(960, 640);
val camera = debug.camera(40.0, 480.0, 570.0);  # 每米像素、屏幕原点
debug.draw_world(screen, world, camera);        # 刚体 + 关节 + 接触
debug.draw_aabbs(screen, world, camera);
display.flip();
```

也可单独调用 `draw_bodies`、`draw_joints`、`draw_contacts`。相机把世界坐标 `(x, y)` 映射为 `(offset_x + x * scale, offset_y - y * scale)`。

## 求解器

- **Broadphase**：当前使用 O(n²) 的 AABB 对测试，接触 AABB 额外膨胀 `collision.contact_margin()`（3 mm），保证位置修正把物体分开后接触不会立刻丢失。
- **窄相**：圆-圆、多边形-圆、多边形-多边形。多边形碰撞使用 SAT 找参考面/入射边并裁剪，最多两个接触点。
- **接触缓存**：每步用双缓冲重建接触，并按 `(body, fixture, point id)` 复制上一步的冲量做 warm start。
- **速度求解**：顺序冲量，先法向、再切向摩擦；摩擦系数 `sqrt(fA * fB)`，恢复系数取两者较大值；低于 1 m/s 的法向速度不产生反弹。
- **位置修正**：对接触和关节使用带 `0.2` 系数的非线性 Gauss-Seidel 修正，`linear_slop` 默认 1 mm，最大修正 0.2 m。
- **睡眠**：按接触/关节连通的 dynamic 岛计算；岛内所有刚体速度低于阈值并持续足够时间后一起休眠，避免局部休眠导致接触抖动。
- **固定步长**：库不内置累加器；示例使用固定 1/30 秒步长，渲染帧率独立。

## 与 Box2D 对照

| Box2D | physics2d |
| --- | --- |
| `b2World` | `world.World` + `world.create` |
| `b2BodyDef` / `b2Body` | `body.Body` + `body.dynamic/static_body/kinematic` |
| `b2FixtureDef` / `b2Fixture` | `fixture.Fixture` + `fixture.make` |
| `b2CircleShape` | `shape.circle` / `shape.circle_at` |
| `b2PolygonShape::SetAsBox` | `shape.box` / `shape.box_at` |
| `b2PolygonShape::Set` | `shape.polygon`（自动凸包） |
| `b2World::CreateBody/CreateFixture` | `world.create_body` / `world.add_box_fixture` 等 |
| `b2World::Step` | `world.step` |
| `b2RevoluteJoint` | `joint.revolute` |
| `b2PrismaticJoint` | `joint.prismatic` |
| `b2DistanceJoint` | `joint.distance` |
| `b2WeldJoint` | `joint.weld` |
| `b2MouseJoint` | `joint.mouse` |
| `b2World::QueryAABB` | `world.aabb_query` |
| `b2World::RayCast` | `world.ray_cast` |
| `b2ContactListener` | 轮询 `world.contact_at` |
| `b2Draw` | `physics2d.debug` |
| `b2Body::ApplyForce/ApplyLinearImpulse` | `body.apply_force*` / `body.apply_impulse*` |
| `b2Body::SetTransform` | `body.set_transform` |
| `b2Body::SetFixedRotation` | `body.set_fixed_rotation` |
| `b2Fixture::SetSensor` | `fixture.sensor = true` |
| `b2Filter` | `fixture.category/mask/group` |
| `b2World::SetAllowSleeping` | `world.set_allow_sleep` |

## 性能与调参

引擎完全由 Mulang 编写，性能低于原生 Box2D。开发机上 40–60 个刚体、约 30 个接触的示例场景，一次 `step` 大约几十毫秒；具体取决于机器、接触数和迭代次数。

建议：

- 使用固定步长 1/60 或 1/30，不要把很大的帧间隔直接传入；`step` 内部虽然会 clamp 到 0.25 秒，但大 `dt` 会降低稳定性。
- 默认 `velocity_iterations = 8`、`position_iterations = 3`，适合堆叠；实时场景可以降到 5–6 / 2，代价是堆叠更容易缓慢滑动。
- 刚体数量控制在几十个；大量静态几何可以合并成少量多边形 fixture。
- 让物体进入睡眠，静态场景的后续帧几乎不花求解时间。
- 尽量使用 `shape.box` 而不是大量顶点多边形；接触 id 的 warm start 在多边形顶点数很多时更容易变化。
- 调试绘制会增加渲染开销；发布时关闭接触点/AABB。

## 当前边界

已实现的是 Box2D 的核心闭环：刚体、fixture、凸形状、接触、摩擦/恢复、关节、睡眠、查询和调试绘制。明确未实现：

- 只有圆和凸多边形；没有 edge/chain shape。地面和斜面用薄矩形或 `box_at`。
- 没有连续碰撞检测（CCD）；`body.set_bullet` 目前只是保留字段。
- 没有 contact begin/end 回调；传感器接触通过每步轮询 `world.contacts` 获取。
- 没有 pulley / gear / wheel / motor 之外的关节；weld 没有软约束。
- 没有滚动摩擦、浮力、破坏、流体。
- broadphase 是 O(n²)；大世界需要后续改成 sweep-and-prune 或动态树。
- 没有异常机制：非法多边形退化为空形状，越界 id 返回 dummy body；调用前应自行校验输入。
- 接触点 id 使用 fixture 边索引编码，多边形建议不超过 64 个顶点。

## 测试

```sh
bin/tau test --test physics2d
bin/tau test --test physics2d --filter joint
bin/tau test --test physics2d --filter collision
```

测试覆盖数学、形状凸包/质量、三类窄相、射线检测、自由落体、静止、恢复系数、摩擦、复合刚体、过滤、传感器、堆叠、确定性、五种关节和三类查询。示例的无头运行与截图见 `examples/physics2d/`。
