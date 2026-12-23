# OpFusion 正确性与性能测试

每个用例用同一个输入运行三条路径：先后调用生产者和消费者、手写一个融合 kernel、调用 `val fused = producer >> consumer` 生成的 kernel。

| 程序 | CPU 参考公式 | 覆盖点 |
|---|---|---|
| `sin_relu.ms` | `max(sin(x), 0)` | 生产者结果同时进入分支条件与真分支 |
| `affine_square.ms` | `(1.5*x - 0.25)²` | 算术常量和中间值复用，平方的两个操作数都来自生产者 |
| `square_log1p.ms` | `log1p(x²)` | 算术生产者接数学内建消费者 |

`fusion_bench.ms` 生成包含正数、负数和零的 F32 输入。每条路径对照独立的 Double CPU 参考值逐元素检查，绝对误差上限为 `1e-5`。长度为 1、127、128、129、4096、262145，覆盖单元素、128 元素 tile 边界和多 tile 尾块。尺寸、数值或 NaN 检查失败时程序以非零状态退出。

在 Mulang 仓库根目录运行：

```bash
cmake --build build/vm --target mulang-frontend accelerator-opfusion-test -j 4
ctest --test-dir build/vm -R '^accelerator-opfusion' --output-on-failure
./bin/mlc accelerator/examples/opfusion/sin_relu.ms
./bin/mlc accelerator/examples/opfusion/affine_square.ms
./bin/mlc accelerator/examples/opfusion/square_log1p.ms
```

CTest 检查 pass 和 IR 结构。三个 `mlc` 命令在 MUSA 设备上执行数值测试和基准。每个较大尺寸先运行三条路径做校验与预热，再轮换三条路径的计时顺序，各测 12 次，报告每次调用的平均毫秒数。计时从宿主调用前开始，到结果 Tensor 返回时结束，包含 VM 调用、设备缓冲分配、H2D、kernel launch、同步和 D2H。CPU 参考与首次编译在计时区间之外。加速比定义为分开调用的平均耗时除以自动融合的平均耗时。性能随设备负载和输入规模变化，因此运行时仅对正确性设置通过条件。

## 本机实测

MTT S4000 上一次完整运行的平均端到端耗时（ms）。所有 18 组用例与长度组合均通过三条路径的数值校验。

| 用例 | n | 分开调用 | 手工融合 | 自动融合 | 分开 / 自动 |
|---|---:|---:|---:|---:|---:|
| sin_relu | 4096 | 1.270 | 0.993 | 0.494 | 2.57× |
| sin_relu | 262145 | 7.965 | 3.455 | 3.492 | 2.28× |
| affine_square | 4096 | 1.173 | 0.512 | 0.566 | 2.07× |
| affine_square | 262145 | 7.348 | 3.410 | 4.032 | 1.82× |
| square_log1p | 4096 | 1.677 | 0.488 | 0.483 | 3.47× |
| square_log1p | 262145 | 10.775 | 4.273 | 3.716 | 2.90× |

分开调用会将生产者的输出传回宿主，再传给消费者。融合后两步使用同一个 kernel，中间结果留在设备寄存器中，省去一次 launch 和中间张量的往返搬运。

各级 IR 的文件索引与重新生成命令见 [irs/README.md](irs/README.md)。
