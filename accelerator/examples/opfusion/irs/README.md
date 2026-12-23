# 阅读 OpFusion 的各级 IR

三个子目录分别对应 `sin_relu.ms`、`affine_square.ms`、`square_log1p.ms`。每个目录都从同一份源程序生成，编号从小到大读取。每一步的输出就是下一步的输入。

| 文件 | 生成步骤 | 观察点 |
|---|---|---|
| `00_initial.csir` | `accel-dslc` | 生产者、消费者、手工融合图和源程序中的 `sir.fusion` 请求 |
| `01_after_opfusion.csir` | `OpFusion` | 新增 `cir.graph @fused_…`，消费者直接引用生产者的 SSA 结果 |
| `02_after_select_launch_config.csir` | `SelectLaunchConfig` | 各个图的启动配置 |
| `03_after_map_execution.csir` | `MapExecution` | tile、线程和尾块映射 |
| `04_after_plan_storage.csir` | `PlanStorage` | 输入、输出的存储计划 |
| `05_gir.gir` | `convert-csir-to-gir` | GPU kernel 的索引、数据访问和计算 |
| `06_mir.mir` | `convert-gir-to-mir` | 自动融合 kernel 只有一次输入加载和一次输出写回，中间值留在 kernel 内 |
| `07_all_kernels.cpp` | `accel-llc --emit=kernel` | 对照独立的生产者、消费者、手工和自动融合四个 MUSA kernel |
| `07_musa.cpp` | `accel-llc --emit=kernel-and-bridge --kernel fused_…` | 单独查看自动融合的 kernel，以及启动它的 host bridge |

在 Mulang 仓库根目录执行以下命令可复现全部快照和结构检查。去掉 `--output` 可在临时目录运行检查。

```bash
python3 accelerator/examples/opfusion/run.py \
  --tools build/vm/accelerator --output accelerator/examples/opfusion/irs
diff -u accelerator/examples/opfusion/irs/sin_relu/{00_initial,01_after_opfusion}.csir
```

以 `sin_relu` 为例，前后两份 CSIR 的差异给出新增融合图。其中 `cir.sinf` 产生的值进入比较与 `cir.if`，分支结果作为唯一输出。对照最终 MUSA，可以看到相同输入元素的正弦计算和 ReLU 都在同一次 launch 内完成。
