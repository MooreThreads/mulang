# mugame 小游戏示例

这些示例由新版 Mulang 编译为 VM 字节码，通过 `mugame` 的 SDL3 原生模块运行，不再生成 Python 或依赖 pygame。先按 [mugame 构建说明](../../doc/mugame.md#构建与安装)启用 SDL3 / SDL_ttf。

在仓库根目录运行：

```sh
examples/mugame/run.sh othello
examples/mugame/run.sh snake
examples/mugame/run.sh bouncing_ball
examples/mugame/run.sh hrm
examples/mugame/run.sh tank3d
```

启动脚本缓存字节码；入口文件、对应子目录中的模块、标准库或编译器发生变化时自动重新编译。也可以使用 Tau：

```sh
MULANG_GC_OLD_MAX_BYTES=1073741824 \
  bin/tau run --manifest-path examples/mugame/tau.toml --bin othello
```

## HRM / 人力资源机器

[hrm.ms](hrm.ms) 是致敬 *Human Resource Machine*（Tomorrow Corporation）的编程解谜游戏：给办公室的小员工编写小小的汇编程序，把收件槽（INBOX）的数据加工后搬进发件槽（OUTBOX）。共 20 关，从"照搬到发件槽"一路升级到循环、加减法、条件跳转，再经过求差、绝对值、正数筛选、相等判断、八倍/四十倍放大和累计和，直到乘法车间和斐波那契；第 19 关起解锁左手/右手两个"寄存器"（对应指令可用 Shift+←→ 选择用手，两只手能同时各拿一个数），部分关卡预填地砖（如绝对值间的 0、斐波那契间的 0 和 1）。每关记录指令数与步数，并给出参考解的达标线（启动时用参考解模拟一次自动算出，同时自检参考解的正确性）。

除固定指令外还有"装备栏"工具：把当前程序（不含 CALL）一键存为 T1–T3，之后任何关卡用 `CALL Tn` 调用——工具执行完自动返回调用点的下一行（如把"乘一组数"存成工具后，主程序只需读入、CALL、发件）。右键工具按钮删除，热键 F 插入 CALL。

画面为运行时程序化生成的办公室背景（壁纸、踢脚线、木地板颗粒与暗角），收发件槽各有一条滚动的传送带：收件槽的卡片排队滑向取件点，发件的卡片被送出画面。

指令集与原作一致：`INBOX`、`OUTBOX`、`COPYFROM n`、`COPYTO n`、`ADD n`、`SUB n`、`BUMPUP n`、`BUMPDN n`、`JUMP x`、`JUMPZ x`、`JUMPN x`，随关卡逐步解锁；地砖（内存格子）初始为空，空手 `OUTBOX`、读取空地砖等错误会停下并给出老板的抱怨，输出与期望不符会立即指出第几个出错。

操作方式：

- 编辑：`↑↓` 选行，点击指令栏或按热键（`I` `O` `C` `T` `A` `S` `U` `D` `J` `Z` `M`）插入指令，`←→` 或点击 `-` / `+` 修改操作数（地砖号或跳转标签），`Backspace` 删除行，鼠标滚轮滚动程序，`x` 或 Delete 按钮删除。
- 运行：`Enter` 运行/停止，`Space` 单步，`V` 循环 1x/2x/4x/8x/极速，`R` 复位；小员工会走到收件槽、发件槽或地砖前再执行对应指令。
- 双手与工具：第 19 关起 `Shift+←→`（或点击行的 L/R）选择指令用哪只手；「存为工具」把当前程序收进装备栏，`CALL Tn`（热键 `F`）调用，右键工具按钮删除。
- 关卡：`N` / `P` 切换（每关的程序分别保存），`H` 帮助，`Esc` 退出。

界面语言跟随字体：找到 Noto Sans CJK / 文泉驿（或设置 `MULANG_GAME_FONT`）时使用中文，否则使用内置默认字体的英文界面，避免中文变豆腐块。

无头验证（内置三套自测，均以非零状态码报告失败）：

```sh
# 编辑器 API：脚本建程序跑第 4 关、标签增删修复、操作数回绕、运行中禁止编辑
SDL_VIDEODRIVER=dummy GAME_SELFTEST=1 examples/mugame/run.sh hrm

# 20 关内置参考解全部跑通，打印每关 size/steps 与达标线
SDL_VIDEODRIVER=dummy GAME_AUTOPLAY=1 examples/mugame/run.sh hrm

# 以行走动画演示某一关的参考解并截图（GAME_LEVEL 选关）
SDL_VIDEODRIVER=dummy GAME_LEVEL=5 GAME_DEMO=1 GAME_FRAMES=200 \
  GAME_SCREENSHOT=/tmp/hrm-run.png examples/mugame/run.sh hrm
```

## tank3d / SDF 光线步进坦克对战

[tank3d.ms](tank3d.ms) 是一款没有任何建模资源的 3D 坦克对战射击游戏：整个世界——地面、环形场地围墙、掩体高墙、坦克车体履带炮塔炮管、飞行炮弹和爆炸火球——都是单个 GLSL 片元着色器里的一个**带符号距离场（SDF）**，每个像素沿视线做球追踪光线步进（ray marching）渲染，附带软阴影、环境光遮蔽、雾与色调映射。着色器源码就以字符串形式写在 mulang 程序里，由 `mugl` 原生模块在离屏 EGL 上下文中编译执行（优先摩尔线程 GPU 的 EGL 设备，无 GPU 时回退 llvmpipe 软件渲染），每帧像素经 F32 Tensor 回读后通过 mugame 流式纹理上屏。

游戏逻辑全部在 mulang 中：坦克驾驶与惯性炮塔、目标提前量弹道、掩体视线遮挡、卡死脱困机动、波次刷新、伤害与溅射、追尾相机、HUD（血条、计分、小地图、准星）。GLSL 中的 `sObs()` 掩体列表与 mulang 的 `OBS` 数组逐值镜像，修改需同步两侧。

操作方式：

- `WASD` / 方向键驾驶（W/S 前进后退，A/D 车体转向），鼠标控制炮塔瞄准，左键或 `Space` 开炮，`P` 暂停，`R` 重开，`Esc` 退出。
- 消灭全部敌方坦克进入下一波（2→5 辆递增，敌人更硬），过关回血 30；玩家被击毁则 GAME OVER。

无头验证（同其它示例的环境变量，另支持 `GAME_AUTOPLAY=1` 让玩家坦克也由 AI 驾驶自动对战）：

```sh
SDL_VIDEODRIVER=dummy GAME_FRAMES=700 GAME_AUTOPLAY=1 \
  GAME_SCREENSHOT=/tmp/tank3d.png examples/mugame/run.sh tank3d
```

退出时打印 `frames/score/wave/kills/player_alive` 摘要，可用于断言对局确实推进。运行需要先按 [mugame 构建说明](../../doc/mugame.md#mugl-离屏-gl-模块)构建 `mugl` 原生模块。

## Othello / 黑白棋

### 独立可执行程序

已有 bootstrap 构建和导入权重时，可生成包含原生可执行文件、字节码、权重、字体与依赖库的独立 Linux 目录：

```sh
python3 bootstrap/package_othello.py
build/othello-standalone/othello
```

将整个 `build/othello-standalone/` 目录复制到其它位置后仍可直接运行 `./othello`；不需要安装 Mulang、Python 或 PyTorch，也不需要源码目录和重新下载权重。入口是链接 VM 运行时的原生 ELF，不是编译启动脚本。默认自动检测 MUSA/muDNN，条件满足时优先 GPU，否则使用 CPU/OpenBLAS；`OTHELLO_DEVICE=cpu ./othello` 可强制 CPU，`OTHELLO_SIMULATIONS=12 ./othello` 可调整搜索次数。包内包含模型来源、许可说明及 SHA256 校验文件。

包与构建机的 Linux CPU 架构和 glibc ABI 对应，本机构建为 ARM64，图形运行需要 X11/XWayland 桌面。包内带可选 GPU 后端插件，厂商驱动/SDK 不随包分发；缺少 GPU 或 muDNN 时默认自动选择 CPU。`--output` 可指定尚不存在的输出目录，`--weights` 可指定导入后的同架构 `.pt` 权重。

迁移自旧版 Mulang 的 `examples/graphics/othello.gs`。保留原始开局方向、8×8 棋盘、玩家执黑先行、电脑执白，电脑默认使用导入的 AlphaZero 权重和 MCTS；尚未导入权重时使用首个合法落点。

- 鼠标左键点击合法落点，浅色圆点提示可走位置，金色圆环标记上一步。
- 电脑思考期间每帧继续处理输入，至少等待一秒，搜索完成后落子。
- 任意一方无棋可下时自动跳过；双方都不能落子时按棋子数量判胜负，也支持平局和未填满棋盘的终局。
- 左键点击棋盘外、占用格、非法落点、电脑回合或已结束的棋局均不改变状态。
- `R` 开始新局，`Esc` 或关闭窗口退出。
- 窗口打开后立即由后台线程读取、解析模型权重；splash 菜单持续响应 `C` 选择 CPU、`G` 选择 GPU、`Esc` 退出。
- `Enter` 确认开局；若权重仍在加载，菜单继续重绘并允许修改设备，权重就绪后才准备所选设备并预热。未按 `Enter` 时，权重加载完成也保持在菜单。
- 后台预读的权重同时适用于 CPU 和 GPU，修改菜单选项不会重新读盘，也不会提前分配另一设备的模型。默认优先预选可用 GPU，`OTHELLO_DEVICE` 可覆盖预选项。

`othello.ms` 负责输入、帧循环、绘制和资源释放；`othello/board.ms` 使用新版 record、Array、Bool 和显式函数类型实现规则，不依赖图形模块。

单独编译与运行：

```sh
MULANG_GC_OLD_MAX_BYTES=1073741824 MULANG_CLASSPATH=examples/mugame:stdlib \
  bin/mlc --write-bytecode /tmp/othello.mlgb examples/mugame/othello.ms
build/vm/mulang-vm /tmp/othello.mlgb
```

## AlphaZero CPU 推理

仓库已包含 8×8 / 512 通道模型的[原始 checkpoint](othello/weights/8x8_100checkpoints_best.pth.tar)，来自 [suragnair/alpha-zero-general](https://github.com/suragnair/alpha-zero-general/blob/f1a78e0505c614205f8c60eaa82cd644a07a84b3/pretrained_models/othello/pytorch/8x8_100checkpoints_best.pth.tar)（版本 `f1a78e0505c614205f8c60eaa82cd644a07a84b3`，MIT 许可）。原始文件为 64,194,005 字节，未经压缩或修改；SHA256 见 [SHA256SUMS](othello/weights/SHA256SUMS)。

**摩尔线程 S5000 上已经有更优的黑白棋权重，等待开源。** 当前随仓库提供的是上述上游公开权重。

从仓库自带的原始 checkpoint 导入：

```sh
python3 examples/mugame/othello/import_weights.py \
  examples/mugame/othello/weights/8x8_100checkpoints_best.pth.tar \
  build/othello/alphazero.pt
examples/mugame/run.sh othello
```

旧 `.pth.tar` 是带 `state_dict` 外壳的 legacy pickle，需要用 Python/PyTorch **一次性**转换成标准 PyTorch ZIP state_dict。40 个 float32 张量数值不变，约 64 MB；转换后的 `.pt` 文件放在忽略目录 `build/othello/`，Git 中只保存原始 checkpoint。日常运行只使用 Mulang VM、Tensor CPU 后端和 mugame，不需要 Python。模型来源、校验值及 MIT 许可见 [NOTICE](othello/NOTICE)。

启动脚本自动使用仓库 `build/othello/alphazero.pt`；也可以用 `OTHELLO_MODEL=/absolute/model.pt` 指定其他同架构模型。默认每手 50 次模拟，`OTHELLO_SIMULATIONS=12` 可调低。标题显示实际选择的执行模式，终端打印实际落子和模拟次数。每帧执行一次模拟，期间继续处理输入。脚本默认编译堆上限 1 GiB、运行堆上限 512 MiB，`OPENBLAS_NUM_THREADS` 未设置时使用单线程；可选 OpenBLAS 加速见 [Tensor 后端](../../tensor/README.md)。

`OTHELLO_TASKS=N`（N 为 2–8）可启用 CPU 多任务 root-parallel 搜索：任务池共享只读 Host 权重（`spawn_shared`），每个 worker 负责一组根落点，主线程每帧 `try_recv` 轮询，不阻塞窗口。当前该路径使用 Host 权重做并行一层评估，不使用 GPU；GPU/MUSA 仍走原有的单线程 MCTS。默认关闭（等价于 0/1）。`OTHELLO_SIMULATIONS` 只影响原有的单线程 MCTS 路径；并行路径当前是一层根落点评估，不使用该预算。该路径是正式 Resource capability/堆外存储落地前的过渡实现，搜索质量与最终设计仍需继续完善。

### MUSA GPU 加速与设备选择

启动时在分配模型参数前探测 MUSA、muBLAS、muDNN 和兼容的常驻 GPU 后端。默认 `OTHELLO_DEVICE=auto`：可用时整个网络使用 GPU，否则使用 CPU。可显式选择：

```sh
OTHELLO_DEVICE=cpu examples/mugame/run.sh othello
OTHELLO_DEVICE=musa:0 examples/mugame/run.sh othello
```

`OTHELLO_DEVICE` 设置菜单预选项。默认 `auto` 优先预选 GPU；GPU 后端不可用时预选 CPU。后台线程只预读与设备无关的 checkpoint；主线程在确认开局、权重就绪后，才将它绑定到用户选择的设备。交互模式中显式要求的 GPU 不可用时可按 `C` 改选 CPU；无窗口推理和自动运行中，显式 GPU 不可用时会报错。窗口标题和启动日志显示实际选择的设备。每个设备模型的权重和 BatchNorm 统计量只上传一次，中间激活也保留在设备；muDNN 执行卷积、BatchNorm、ReLU、Softmax、Tanh，muBLAS 执行全连接 GEMM/GEMV。一次预测只上传 256 字节棋盘输入、取回 264 字节概率/价值。模型、规则与搜索均为 Mulang 函数组合，C++ 只提供通用算子。

首次算子准备在确认设备后通过一次推理预热完成，窗口和终端显示准备阶段。后台加载失败会在 splash 显示错误，菜单仍可退出；自动运行以非零状态退出。独立包携带可选 `libmulang_tensor_mudnn.so.1`；SDK 库或兼容 GPU 不存在时插件无法加载，AUTO 使用 CPU。构建与后端细节见 [常驻 Tensor 算子](../../doc/design/tensor_resident.md)。

无图形界面的推理入口：

```sh
examples/mugame/run.sh othello_infer build/othello/alphazero.pt 50
```

输出 JSON，包含 65 项原始策略概率、局面价值、MCTS 选择和各落点访问次数。参数依次为 `MODEL.pt [SIMULATIONS=50 [BOARD [TURN=1 [TRACE.pt]]]]`。`BOARD` 是按行排列的 64 个数字（0 空、1 黑、2 白），`TURN` 是当前行棋方。动作 0–63 是 `row*8+col`，64 是跳过，-1 表示终局。模拟数 0 可只检查网络输出。可选 `TRACE.pt` 保存各层输出，供独立对照。

[network.ms](othello/network.ms) 用普通函数和 `|>` 实现前向：

```mulang
val c1=x |> r.conv2d(model.conv1,model.bias1,1) |> r.batch_norm_eval(model.bn1,0.00001) |> r.relu;
# ... four convolution blocks ...
val flat=c4 |> r.reshape(r.shape[1,8192]([1,8192]));
val hidden=flat |> r.affine(model.fc1,model.fc_bias1) |> r.batch_norm_eval(model.fc_bn1,0.00001) |> r.relu;
val features=hidden |> r.affine(model.fc2,model.fc_bias2) |> r.batch_norm_eval(model.fc_bn2,0.00001) |> r.relu;
val policy=features |> r.affine(model.policy,model.policy_bias) |> r.softmax;
val value=features |> r.affine(model.value,model.value_bias) |> r.tanh;
```

`load_on(location,path)` 在加载时选择一个实际设备；`forward(model,boards,trace)` 在该设备执行，退出时 `release(model)` 关闭模型区域。BatchNorm 使用保存的统计量（gamma/beta/mean/variance 四行），Dropout 在推理时关闭。输入按当前玩家编码成 +1 / -1 / 0。`search.ms` 接受预测函数，实现合法策略掩码、归一化、PUCT、访问计数、价值回传和显式跳过。游戏仍自动跳过，搜索树每次跳过显式交换玩家，避免价值符号错误。访问次数相同优先选择先验更大的动作，再按行取首项；终局平局价值为 0（上游实现将平局视为 -1）。搜索缓存每手重新创建。

`load_weights(path)` 只读取主机权重；`prepare_on(location,weights)` 用同一份内存权重创建指定设备的模型，彼此独立释放。`load_on(location,path)` 保留为两步操作的便捷入口。

## 验证

### 启动与首次推理计时

```sh
python3 examples/mugame/othello/profile.py --device musa:0
# CPU 对照：
python3 examples/mugame/othello/profile.py --device cpu
```

脚本构建所需原生模块和专用字节码，再分别启动三个新进程测量：`baseline` 不启用逐层日志；`trace` 保留正常异步调度；`sync` 在每个网络块后同步，用于定位实际完成耗时。同一进程加载一次模型，对相同开局连续推理三次，比较首次和后续延迟，并检查各模式结果一致。`--iterations`、`--modes`、`--output` 可调整采样与输出；已构建时可加 `--no-build`。显式 GPU 不可用时失败并保存日志，避免把 CPU 回退当作 GPU 结果。

`build/othello/profile-*/summary.json` 保存设备、权重大小、启动阶段、每次推理、逐层与原生调用计时；相邻的 `.jsonl` / `.stderr.log` 保留原始数据。后台读取与设备检测重叠，不能简单相加；进程之间未清空操作系统或驱动缓存。异步层计时包含主机提交时间，GPU 完成时间可能落在后续下载等待中；`sync` 会改变调度，不能把它当作正常运行基准。原生父子计时也不可相加。

普通窗口程序设置 `OTHELLO_PROFILE=1 MULANG_TENSOR_PROFILE_TRACE=1` 时同样输出打点，默认关闭。`OTHELLO_PROFILE_SYNC=1` 可开启逐层同步诊断；窗口程序的 `menu_confirmed_and_checkpoint_ready` 包含用户等待，专用基准则没有菜单、绘图或 MCTS。

规则测试不需要创建窗口，也不依赖 SDL 扩展：

```sh
MULANG_GC_OLD_MAX_BYTES=536870912 bin/tau test --manifest-path examples/mugame/tau.toml
```

规则的 7 组测试覆盖原始开局、电脑策略、八方向翻子与边界、非法落子不修改状态、双方自动跳过、胜负/平局/提前终局、鼠标坐标映射和完整对局。双方都选择首个合法点时，对照结果为 60 手、黑 40 / 白 24。

新增 5 组测试覆盖函数式算子、当前玩家编码、策略掩码、价值符号、强制跳过及终局绕过模型。可选 PyTorch 独立对照逐层检查真实权重，并比较上游 MCTS 的访问次数：

```sh
python3 examples/mugame/othello/verify_pytorch.py \
  --source /home/mtuser/hinusDocs/github/alpha-zero-general \
  --model build/othello/alphazero.pt --device musa:0
```

已导入权重时，`--test othello_loading` 验证后台加载完成后移除临时 checkpoint，仍能重建 CPU 模型，并在 GPU 可用时从 GPU 切换到 CPU 推理；两条路线均复用同一份主机权重。缺少导入权重或兼容 GPU 后端时对应测试跳过。

使用 dummy 驱动验证窗口、绘制和 PNG 截图：

```sh
SDL_VIDEODRIVER=dummy GAME_FRAMES=1 GAME_SCREENSHOT=/tmp/othello-opening.png \
  examples/mugame/run.sh othello

SDL_VIDEODRIVER=dummy GAME_AUTOPLAY=1 OTHELLO_SIMULATIONS=2 \
  GAME_SCREENSHOT=/tmp/othello-final.png examples/mugame/run.sh othello
```

三个示例均识别 `GAME_FRAMES`（运行指定帧数后退出）和 `GAME_SCREENSHOT`（退出前保存 PNG）。黑白棋另提供 `GAME_AUTOPLAY=1`：黑方自动选择首个合法点，白方使用当前电脑策略，跳过思考等待，显示最终棋盘后退出，便于无头验证。`GAME_FRAMES` 为正数或启用自动对弈时跳过设备选择，直接使用 `OTHELLO_DEVICE`，仍显示加载 splash。普通交互模式不启用自动对弈。人力资源机器的 `GAME_SELFTEST` / `GAME_AUTOPLAY` / `GAME_DEMO` / `GAME_LEVEL` 见上文 HRM 一节。
