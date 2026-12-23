# 设备侧实参求值（DSAE）

| 程序 | 宿主调用 | 验证目标 |
|---|---|---|
| [runtime_tile.ms](runtime_tile.ms) | `add(x / T, y / T)` | 从标准输入读取正整数 T，按 T 切分两个输入。输出长度和逐元素加法结果与 T 无关。 |
| [argument_compute.ms](argument_compute.ms) | `square(x + y)` | 实参计算加法，kernel 计算平方。设备 CIR 应有两个输入，先加再用同一个和自乘。 |
| [nested_call.ms](nested_call.ms) | `square(shift(x))` | 先加一，再平方。两个 kernel 的顺序影响结果。此例覆盖普通嵌套调用。 |
| [identity_argument.ms](identity_argument.ms) | `identity(x + 3)` | kernel 体只有 `return x;`。设备 CIR 的输出应来自张量输入与常量 3 的加法。 |

在仓库根目录运行全部用例：

```bash
python3 accelerator/examples/DSAE/run.py
```

每个程序用 CPU 标量循环生成期望值，检查结果的长度和每一个元素。测试驱动还会检查第二、四例的设备 CIR 数据流。第一例只编译一次，再分别输入 `1`、`64`、`128`、`512`，覆盖空输入、整块、尾块和 T 大于输入长度。可以单独输入 T：

```bash
printf '64\n' | bin/mlc accelerator/examples/DSAE/runtime_tile.ms
```

对第一例，使用不同 T 应得到相同数值。驱动还会生成一个调用 `add(x, y)` 的对照版本；两者的 SIR 调度完全相同时，测试报错。检查 tile 大小的来源及其与运行时 T 的绑定，可查看初始 CSIR：

```bash
build/vm/accelerator/accel-dslc accelerator/examples/DSAE/runtime_tile.ms
```
