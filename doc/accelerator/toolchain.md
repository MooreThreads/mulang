# Accelerator 编译工具链

设备编译统一使用三个可独立执行的工具。每个工具读取文本或交接文件后创建内存表示，builder 和 pass 操作内存节点，printer 最后输出文本。

```text
独立编译：.ms → accel-dslc → CSIR → accel-opt → MIR → accel-llc → .mu

mlc：解析 / 链接 / 类型检查
  ├─ CPU：Core → 字节码中的普通函数和 DeviceCall
  └─ GPU：checked device AST → accel-dslc → CSIR → accel-opt → MIR
             → accel-llc → 每个 kernel 的 .mu + launch metadata
             → mcc → 每个 kernel 的 .so → 嵌入 MLBC

VM：DeviceCall → 加载 .so → 调用 bridge → H2D / launch / D2H → CPU Tensor
```

## 构建

在仓库根目录执行。构建 `mulang-frontend` 会同时构建它运行时需要的三个工具，不需要手动补构建。

```bash
cmake --build build/vm --target mulang-frontend -j 4
```

accelerator 也可以独立构建；其 DSL 前端复用已经构建的 Mulang 前端库：

```bash
cmake -S accelerator -B build/accelerator
cmake --build build/accelerator -j 4
```

## 单独查看各阶段

以下命令在仓库根目录执行。它们也支持用 `build/vm/accelerator/` 下的工具代替独立构建目录中的工具。

```bash
# .ms → CSIR（复用 Mulang parser、linker、checker）
build/accelerator/accel-dslc \
  accelerator/examples/vector_add/vector_add.ms -o /tmp/vector_add.csir

# CSIR → GIR
build/accelerator/accel-opt /tmp/vector_add.csir \
  --passes=convert-csir-to-gir --emit=gir -o /tmp/vector_add.gir

# GIR → MIR
build/accelerator/accel-opt /tmp/vector_add.gir \
  --passes=convert-gir-to-mir --emit=mir -o /tmp/vector_add.mir

# MIR → 纯 kernel MUSA
build/accelerator/accel-llc /tmp/vector_add.mir

# MIR → kernel + bridge MUSA
build/accelerator/accel-llc /tmp/vector_add.mir \
  --emit=kernel-and-bridge -o /tmp/vector_add.mu
```

也可以用管道完成整个设备编译流程：

```bash
set -o pipefail
build/accelerator/accel-dslc accelerator/examples/vector_add/vector_add.ms |
build/accelerator/accel-opt - \
  --passes=convert-csir-to-gir,convert-gir-to-mir --emit=mir |
build/accelerator/accel-llc --emit=kernel-and-bridge -
```

## mlc 中的使用

```bash
# 运行完整程序；编译设备源码后执行 VM
printf '257\n' | bin/mlc --no-cache \
  accelerator/examples/vector_add/vector_add.ms

# 只打印实际交给 mcc 的 kernel + bridge 源码，不调用 mcc 或执行 VM
bin/mlc --print-musa accelerator/examples/vector_add/vector_add.ms

# 编译 CPU 字节码和 GPU 共享产物并写入 MLBC，不执行 VM
bin/mlc --write-bytecode /tmp/vector_add.mlbc \
  accelerator/examples/vector_add/vector_add.ms
```

`mlc` 的设备回调负责运行外部进程和组装产物，不再直接调用 accelerator builder、conversion pass 或 MUSA codegen。普通 CPU 程序和检查模式不启动设备工具。缓存中的已编译 kernel 会复用已有设备产物。

依赖缓存的 producer 同时包含 `mlc` 和三个工具的指纹；更新后端工具后会重新生成缓存中的设备产物。

为了保留缓存库的类型 ID、模块资格化名称和泛型检查结果，`mlc` 使用 `accel-dslc --checked-ast FILE` 交接已有的 kernel AST 和类型表。独立 `.ms` 输入由 `accel-dslc` 调用同一个 Mulang 前端完成检查，然后进入同一个 AST→CSIR builder。交接格式是私有且带版本的，只支持当前格式；不兼容时需重新构建编译器和工具。

多个 kernel 共用一次 `accel-dslc` 和一次 `accel-opt`。随后按源函数名调用 `accel-llc --kernel NAME --metadata FILE --emit=kernel-and-bridge`，每个定义生成一个独立的源码、launch metadata 和共享产物。多处调用同一个函数复用同一个设备产物。

`--metadata` 写出 kernel 符号、block 大小、参数顺序和传输方向，供 `mlc` 填充 MLBC 的 DeviceSection。它来自后端的 launch 信息，驱动不从 MUSA 文本反向猜测 ABI。当前 ABI 继续支持 F32、同长度的一维输入张量和单个输出张量。

工具路径由构建系统配置，安装时一起复制到 `bin`。可以通过 `MULANG_ACCEL_DSLC`、`MULANG_ACCEL_OPT`、`MULANG_ACCEL_LLC` 和 `MULANG_MCC` 指定可执行文件。启动使用独立 argv，不经过 shell；失败的阶段名和工具诊断会返回给 `mlc`。

## 测试

```bash
cmake --build build/vm -j 4
ctest --test-dir build/vm \
  -R '^(frontend-|accelerator-)' --output-on-failure

ctest --test-dir build/accelerator --output-on-failure
```

旧的 `mulang-ms-to-csir`、`mulang-csir-to-gir`、`mulang-gir-to-mir`、`mulang-mir-to-musa` 和固定向量加 runner 已被上述工具及 `mlc` 替代。
