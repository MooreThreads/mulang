# DSAE 综合示例的各级表示

输入程序是上一级目录中的 [dsae_showcase.ms](../dsae_showcase.ms)。它在一次源程序中覆盖四种设备侧实参情况。

| 源程序调用 | 设备侧语义 | 主要表示 |
| --- | --- | --- |
| `add(x / T, y / T)` | `T` 参与 tile 分块，不能变成数值除法 | SIR 中的 split / tile 属性 |
| `square(x + y)` | 先在设备端做加法，再进入 square | DSAE 专用 CSIR 中的 `cir.add`、`cir.mul` |
| `identity(x + 3)` | 设备端标量广播 | DSAE 专用 CSIR 中的 `cir.constant`、`cir.add` |
| `square(shift(x))` | 两个普通设备调用 | 两个独立 graph，保持两个 launch |

## 文件

- `dsae_showcase.csir` 是 checked AST 经过 `accel-dslc` 生成的初始 CSIR。
- `dsae_showcase.opfusion.csir` 是执行 `OpFusion` 后的 CSIR。
- `dsae_showcase.scheduled.csir` 是执行调度相关 pass 后的 CSIR。
- `dsae_showcase.gir` 是 CSIR 转换后的 GIR。
- `dsae_showcase.mir` 是 GIR 转换后的 MUSA MIR。
- `dsae_showcase.mu` 是 `accel-llc` 访问 MIR 后打印的完整 MUSA，包含 kernel 和 bridge。

## 重新生成

在 Mulang 仓库根目录执行：

```bash
EXAMPLE=accelerator/examples/DSAE/dsae_showcase.ms
IR=accelerator/examples/DSAE/irs
DSLC=build/vm/accelerator/accel-dslc
OPT=build/vm/accelerator/accel-opt
LLC=build/vm/accelerator/accel-llc

"$DSLC" "$EXAMPLE" > "$IR/dsae_showcase.csir"

"$OPT" --input-kind=csir \
  --passes=OpFusion \
  --emit=csir "$IR/dsae_showcase.csir" \
  -o "$IR/dsae_showcase.opfusion.csir"

"$OPT" --input-kind=csir \
  --passes=OpFusion,SelectLaunchConfig,MapExecution,PlanStorage \
  --emit=csir "$IR/dsae_showcase.csir" \
  -o "$IR/dsae_showcase.scheduled.csir"

"$OPT" --input-kind=csir \
  --passes=OpFusion,SelectLaunchConfig,MapExecution,PlanStorage,convert-csir-to-gir \
  --emit=gir "$IR/dsae_showcase.csir" \
  -o "$IR/dsae_showcase.gir"

"$OPT" --input-kind=csir \
  --passes=OpFusion,SelectLaunchConfig,MapExecution,PlanStorage,convert-csir-to-gir,convert-gir-to-mir \
  --emit=mir "$IR/dsae_showcase.csir" \
  -o "$IR/dsae_showcase.mir"

"$LLC" "$IR/dsae_showcase.mir" \
  --emit=kernel-and-bridge \
  -o "$IR/dsae_showcase.mu"
```
