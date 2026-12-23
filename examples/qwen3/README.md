# Qwen3-0.6B 原生推理

使用 `musaInfer/qwen3/qwen3-0.6B-base.pth` 中的 Qwen3 base 权重。模型前向、28 层 Transformer 和 greedy generation 写在 [model.ms](src/qwen/model.ms)，KV cache 的追加、位置推进和重置写在 [cache.ms](src/qwen/cache.ms)，通过 `|>` 组合普通函数；没有 `tensor.nn`，不调用 Python/PyTorch 执行推理。原生 tokenizer 使用 PCRE2、ICU 和 byte-level BPE。

## 构建与运行

在仓库根目录执行。已有可运行的 bootstrap 工具链时，只需重建 VM：

```sh
# Ubuntu/Debian：需 pkg-config、libminizip-dev；tokenizer 另需以下开发库。
sudo apt-get install libpcre2-dev libicu-dev libopenblas-dev
cmake -S vm -B build/vm -DCMAKE_BUILD_TYPE=Release
cmake --build build/vm --parallel 4
```

首次构建整个 Mulang 工具链使用 `bootstrap/build.sh`。GPU 构建自动检测 `/usr/local/musa/include`（或 `$MUSA_HOME/include`）中的 muBLAS/muDNN 头文件和库，以及本地 `mcc`；运行时需可用的 MUSA 驱动、muBLAS 和 muDNN。缺少 SDK 或 mcc 时仍可构建 CPU 版本。常驻内核默认 `MULANG_MUSA_ARCH=mp_22`，对应本机 M1000 capability 2.2；其它设备需在 CMake 配置时指定兼容目标。

一次性转换本地 checkpoint 和 tokenizer。仅此步骤需要 Python、PyTorch 和 NumPy，不需要 GPU，不修改原文件：

```sh
python3 examples/qwen3/tools/import_model.py \
  /home/mtuser/hinusDocs/inner_repo/musaInfer/qwen3 build/qwen3/model
```

原始 BF16 数值无损提升为 F32，按参数保存为只读矩阵。输入 embedding 和输出头数值相同，去重后共 596,049,920 个参数、约 2.22 GiB F32 文件；转换结果和字节码均位于 Git 忽略的 `build/`，权重不随本示例提交。首次转换需同时保留原 checkpoint 和转换产物的磁盘空间。

```sh
# 自动选择可用 GPU，否则 CPU。
examples/qwen3/run.sh build/qwen3/model 'The capital of France is' 16 auto

# 强制 MUSA，设备不可用或 GPU 算子不支持时报告错误。
examples/qwen3/run.sh build/qwen3/model 'The capital of France is' 16 musa:0

# 显式 CPU。
examples/qwen3/run.sh build/qwen3/model '中国的首都是' 16 cpu
```

脚本缓存编译结果，逐 token 输出生成内容。参数依次为模型目录、prompt、最大新 token 数和设备。默认 prompt 为 `The capital of France is`、16 个新 token、`auto`。prompt 不可为空；prompt 与输出总长度最多 40960。模型是 base 补全文本模型，不自动插入聊天模板；greedy decoding 在 `<|endoftext|>` 处停止。

## 算子与资源

[std.tensor.resident](../../stdlib/std/tensor/resident.ms) 提供常驻设备的 F32 算子，网络继续通过 `|>` 组合普通函数。`Value[Tensor[F32,...]]` 只携带句柄与形状；实际数据由原生区域拥有。参数和缓存使用持久区域，一次前向的中间值使用临时区域；greedy generation 在 GPU 上 argmax 后关闭临时区域。类型与形状使用普通泛型声明统一检查。

- `std.tensor.ops.load_matrix[R,C]` 加载不可变矩阵，遵循 PyTorch `[out,in]`，同文件、形状与设备共享存储。CPU mmap，GPU 一次上传并常驻；每个 packed 句柄用 `release` 释放。
- 归一化参数、激活和每层 K/V 在 GPU 模式下全部常驻显存。每次解码只上传新 token ID、追加新 K/V 行，取回一个 argmax 整数。`auto` 在创建区域时选择 GPU 或 CPU，此路径不再对小算子使用 CPU 混合策略。
- muBLAS 执行 GEMM/GEMV；muDNN 执行归一化、激活、二元运算和 SDPA。本地 mcc 编译通用布局、embedding、RoPE、mask 和 argmax 内核。所有算子排入同一 stream，直到标量读取、显式下载或区域关闭时等待。
- 缓存容量、按层选择、追加位置、有效长度和重置全部由 Mulang 的 `qwen.cache` 决定。C++ 没有 Qwen 网络或 KV cache 管理类，只有通用存储与算子。
- 此版支持 F32、最多八个维度和前向推理；尚未实现 BF16、FlashAttention、跨 token GPU graph 或新算子的自动微分。F32 结果不能假设与原脚本 BF16 计算逐位一致。

原有 Host Tensor 卸载接口与 `std.tensor.ops` 保留。资源协议和 API 示例见 [常驻 Tensor 设计](../../doc/design/tensor_resident.md)。

## 验证

在 Linux ARM64、M1000、MUSA SDK 5.1、muDNN 3.3 环境实测。CPU/GPU 算子覆盖非连续输入、别名输出、失败原子性及资源释放；tokenizer 对照 Hugging Face `tokenizers` 覆盖 72 组英文、中文、Unicode NFC、特殊 token 和字节解码输入。

```sh
python3 tensor/tests/pytorch_transformer_test.py build/vm/tensor/libmulang_tensor.so.1
python3 tensor/tests/pytorch_transformer_test.py build/vm/tensor/libmulang_tensor.so.1 --gpu
python3 examples/qwen3/tools/verify_tokenizer.py \
  build/vm/libmulang_ext_std_tokenizer.so build/qwen3/model/tokenizer.bin \
  /home/mtuser/hinusDocs/inner_repo/musaInfer/qwen3/tokenizer-base.json
```

完整模型可选保存每步、每层输出，用原始 `reasoning_from_scratch.qwen3` 的 F32 模型独立验证（此测试另需安装该 Python 包）：

```sh
QWEN_TRACE=/tmp/qwen QWEN_TOKENS=/tmp/qwen.tokens \
  examples/qwen3/run.sh build/qwen3/model 'The capital of France is' 16 musa:0
python3 examples/qwen3/tools/verify_pytorch.py \
  /home/mtuser/hinusDocs/inner_repo/musaInfer/qwen3 /tmp/qwen /tmp/qwen.tokens
```

实测输出：

```text
The capital of France is Paris. The capital of Germany is Berlin. The capital of Italy is Rome.
```

最初版本一次无 trace 的运行（含加载、生成 16 个新 token）约 99 秒。缓冲复用、页锁定异步传输和单 token GEMV 优化后的分段结果见下节。

优化后，显式 MUSA 连续 16 个 token 与 F32 参考完全一致，逐层比较通过，最大 logits 绝对误差约 `4.49e-5`；AUTO 另通过两轮 32-token 解码与重置检查；CPU 连续 8 个 token 同样一致，最大 logits 绝对误差约 `4.92e-5`。这些误差来自 F32 算子的累加次序差异。trace 会保存较多小文件，正常运行无需设置这两个环境变量。

## 速度测量

`tools/benchmark.py` 使用主机单调时钟观察 Mulang 发出的阶段标记，分别统计初始化/加载、首 token 延迟和 KV cache 解码。Python 只计时，不参与模型计算；编译不计入耗时。同一进程复用权重连续运行两轮，第二轮反映热身后的速度。解码速度为首 token 之后的 `(token 数 - 1) / 耗时`。

```sh
python3 examples/qwen3/tools/benchmark.py build/qwen3/model --device musa:0 --tokens 16 --runs 2
python3 examples/qwen3/tools/benchmark.py build/qwen3/model --device auto --tokens 16 --runs 2
python3 examples/qwen3/tools/benchmark.py build/qwen3/model --device cpu --tokens 16 --runs 2
# 对照原始 Qwen3 Python 实现：eager + KV cache，不启用 torch.compile。
python3 examples/qwen3/tools/benchmark_pytorch.py \
  /home/mtuser/hinusDocs/inner_repo/musaInfer/qwen3 --dtype float32
python3 examples/qwen3/tools/benchmark_pytorch.py \
  /home/mtuser/hinusDocs/inner_repo/musaInfer/qwen3 --dtype bfloat16
```

本机实测：batch=1、5-token prompt `The capital of France is`、生成 16 个新 token；除特别注明外为 F32，CPU OpenBLAS 使用 4 线程。各路径依次测量，表格为第二轮热身后结果，排除加载和编译。

| 路径 | 解码 tokens/s | 首 token 延迟 | 生成 16 token 总耗时 |
|---|---:|---:|---:|
| Mulang CPU + OpenBLAS（前次基准） | 3.94 | 0.35 秒 | 4.16 秒 |
| Mulang MUSA 最初版本（前次基准） | 0.203 | 5.08 秒 | 78.80 秒 |
| Mulang MUSA：Host 卸载、缓冲/传输优化及 GEMV（前次基准） | 3.19 | 0.49 秒 | 5.20 秒 |
| Mulang AUTO：Host 混合调度（前次基准） | 3.99 | 0.43 秒 | 4.20 秒 |
| Mulang MUSA：激活与 KV 全常驻显存 | 10.75 | 0.18 秒 | 1.58 秒 |
| 原始 PyTorch/MUSA，F32 | 9.97 | 0.17 秒 | 1.67 秒 |
| 原始 PyTorch/MUSA，BF16 | 9.55 | 0.12 秒 | 1.69 秒 |

常驻显存后的 16-token 热解码实测约 10.75 tokens/s，与原版 PyTorch F32 的约 10 tokens/s 同量级。AUTO 的 32-token 热解码约 11.05 tokens/s。未更换权重或降低计算精度；这些数据反映短上下文和本次机器状态。

benchmark 同时记录实际设备、提交字节数和完成等待次数。加载完成后生成 16 个新 token，共上传 160 字节 ID、下载 128 字节 argmax，等待 16 次；两轮计数相同。32-token 时分别为 288/256 字节、32 次等待。历史 K/V 和激活不在主机/GPU 间反复传输。

显式 MUSA 的首次算子初始化仍较慢：本次首 token 约 14.9 秒，热身后约 0.18 秒；初始化/加载约 3.89 秒。原始 PyTorch 对照首轮首 token 约 24–26 秒。临时值按一次前向的区域释放，长 prefill 的峰值显存仍有进一步优化空间。

```sh
# 缓存管理的 Mulang 单测，默认 CPU；可指定 GPU。
bin/tau test --manifest-path examples/qwen3/tau.toml --test cache
MULANG_RESIDENT_TEST_DEVICE=musa:0 bin/tau test --manifest-path examples/qwen3/tau.toml --test cache
```

可开启诊断计时：

```sh
MULANG_TENSOR_PROFILE=1 python3 examples/qwen3/tools/benchmark.py \
  build/qwen3/model --device musa:0 --tokens 16 --runs 2
```

`TENSOR_PROFILE` 是每库/每线程汇总的主机墙钟时间；父子区间重叠，不能把所有行相加。异步传输的 upload/kernel launch 行只计入队时间，stream wait/download 包含等待 GPU 工作完成的时间。正常运行无需开启此开关。

## 数据与实现来源

权重和 tokenizer 来自本机 `musaInfer/qwen3`，原项目下载源为 [rasbt/qwen3-from-scratch](https://huggingface.co/rasbt/qwen3-from-scratch)，模型为 Qwen3-0.6B base。原 checkpoint SHA256：`ff38e5cc1530161ca5d68f6284f9343e58d637358b2bee9cc37e781b1c440443`。转换工具记录原文件 SHA256、每个参数的形状和 F32 SHA256。

结构和数值行为对照 Sebastian Raschka 的 [reasoning-from-scratch](https://github.com/rasbt/reasoning-from-scratch) 中 `reasoning_from_scratch/qwen3.py`，包括 split-half RoPE、Q/K RMSNorm 和 GQA；Mulang 版本采用函数组合和显式资源管理。许可证与归属见 [NOTICE](NOTICE) 及 [LICENSE.reference](LICENSE.reference)。
