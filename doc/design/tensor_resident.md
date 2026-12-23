# 常驻设备的函数式 Tensor 算子

实现位于 `stdlib/std/tensor/resident.ms`、独立 Tensor 后端和可选 MUSA 插件。目的是让函数组合网络的参数、激活和 KV cache 保留在选定设备上，算子之间只传递句柄和形状元数据。此版支持 F32、最多八个维度、CPU/MUSA 前向推理；原有内建 Host `Tensor` ABI、自动微分和推理接口继续使用。

Region/Value 的底层数据已经是堆外/设备分配，但当前句柄表是线程局部的，不能把主线程的 Int 句柄直接交给另一个任务。跨任务共享设备资源需要[堆外存储与资源能力](off_heap_memory.md)中的 Runtime 级 capability、ownership 和亲和性协议。

## 分层

与原始 PyTorch 示例对应：

| 原实现的职责 | Mulang 对应实现 |
|---|---|
| Python 模型前向、greedy generation | `examples/qwen3/src/qwen/model.ms` 的普通函数和 `\|>` |
| Python `KVCache` 容器、位置推进、按层选择和更新 | `examples/qwen3/src/qwen/cache.ms` |
| ATen Tensor 存储和数值算子 | 独立 `tensor/` 库中的通用 resident API |
| GPU 内核 | muBLAS、muDNN，以及本地 mcc 编译的通用布局/RoPE/归约内核 |
| Python tokenizer | 现有原生 `std.tokenizer` |

C++ 不含 Qwen 的层数、网络结构或缓存推进策略。`copy_rows` 只接收源、目标和行偏移；`attention` 接收 Q/K/V、有效 key 长度和 causal 标志。缓存何时追加、重置、提交位置均由 Mulang 代码决定。

## 类型与使用

`Value[T]` 中的 `T` 是内建 Tensor 类型，例如 `Value[Tensor[F32,_,1024]]`。它在语言层只保存原生句柄、所属 `Region` 和形状；GPU 数据地址不会暴露给 VM。dtype 和维度仍通过普通泛型声明检查，动态维度由后端检查；编译器不增加算子名特判。

```mulang
import std.tensor as tensor;
import std.tensor.resident as r;
from std.tensor import F32;

val parameters=r.persistent(tensor.device("auto"));
val frame=r.open(parameters.device);
val weight=r.upload(parameters,tensor.ones[F32,4]());
val x=r.upload(frame,tensor.ones[F32,2,4]());
val y=x |> r.rms_norm(weight,0.000001) |> r.silu;
val view=y |> r.reshape(r.shape[4,2]([4,2]));
print(r.to_host(view));
r.close(frame);
r.close(parameters);
```

`shape[...]` 返回一个零元素的 Host 形状 witness，校验静态/动态维度而不分配对应的激活存储。`reshape` 创建共享存储 view；`slice_rows` 保留偏移。`retain(destination,input)` 将共享存储的 view 保留在另一个区域中，不复制数据。

可组合算子包括 packed `linear`、`embedding`、`rms_norm`、`silu`、`multiply`、`add`、split-half `rope`、`attention`、`copy_rows` 和 `argmax`。另提供 NCHW/OIHW `conv2d`（stride/dilation=1、groups=1、对称 padding）、使用常驻 `[out,in]` 权重和偏置的 `affine`、`relu`、`tanh` 和二维按行 `softmax`。矩阵遵循 PyTorch `[out,in]`，激活通常为 `[tokens,features]`，注意力为 `[tokens,heads,head_dim]`。`add`/`multiply` 当前要求相同形状。注意力支持 GQA、有效前缀和缓存解码的 lower-right causal mask。

## 区域、所有权与异步执行

- `persistent(device)` 用于模型参数及缓存，`open(device)` 用于一次前向的临时值。关闭区域会等待该设备工作完成、使其所有句柄失效并释放所有权；被其他区域 `retain` 的 view 继续保留共享存储。
- 区域与句柄属于创建线程，不能跨线程使用。原生存储受显式区域生命周期管理，不受 VM 的移动 GC 管理。区域必须显式关闭。
- GPU 区域共享该线程/设备的 stream。muBLAS、muDNN 和通用 GPU 内核均在该 stream 入队，普通计算算子不等待。新 token 的小型上传先复制到原生拥有的页锁定缓冲，直到对应 DMA 完成才回收；不保留 VM 借用指针。
- `to_host`、`argmax`、显式 `synchronize`、`close` 是完成边界。`argmax` 在 GPU 归约，仅取回一个 Int64。Host 下载在完整完成后才提交输出；参数/形状错误在执行前校验。GPU 运行错误可能延迟到边界报告，失败的 GPU context 不继续提交工作。
- GPU view 使用独立的私有 `ResidentDeviceView`，绝不把 GPU 地址塞进只描述 Host 内存的 `MLGTensorView`。
- CPU 区域复用现有 Tensor CPU 算子和 packed 矩阵实现。`auto` 在创建区域时一次选择可用的 resident GPU 后端，否则 CPU；常驻区域内部不会再为小算子往返 CPU。旧 `std.tensor.ops` 的混合 AUTO 策略继续有效。

GPU 临时区域使用有界复用池，持久数据直接分配；临时中间值目前按一次前向区域统一释放，因此长 prefill 的峰值内存仍有进一步优化空间。设备总内存还包含 packed 权重和算子 workspace；VM GC 堆上限不等于原生/GPU 内存上限。

## MUSA 构建

需要本地 MUSA、muBLAS、muDNN 和 mcc。配置自动生成通用内核对象并链接到可选 `libmulang_tensor_mudnn.so.1`。默认 `MULANG_MUSA_ARCH=mp_22`，在 M1000 capability 2.2 验证；其它设备需用该选项指定本机编译器支持的目标。GPU 后端创建时运行一个架构 probe，缺少兼容内核时 AUTO 回退 CPU，显式 MUSA 报错。

muBLAS 负责 GEMM/GEMV；muDNN 负责卷积、ReLU/Tanh/SiLU、Softmax、RMSNorm、二元运算和 SDPA。mcc 仅编译缺少合适调用接口的通用 embedding/layout copy、GQA 打包、RoPE、mask 和 argmax，不包含模型专用前向内核。

SDK 或 mcc 不存在时仍可构建 CPU resident API。`-DMULANG_TENSOR_RESIDENT_GPU=OFF` 仅关闭常驻 GPU 后端；原有 Host Tensor 卸载接口继续可用。

## 验证与计数

`tensor-resident` 不依赖 Python，验证区域、共享 view、数值和错误路径。`tensor-pytorch-resident` 与 `tensor-pytorch-resident-musa` 对照独立 PyTorch CPU 结果，覆盖非连续 Host 上传/下载、RoPE/GQA、重叠复制、跨区域共享、跨线程拒绝、资源失效及 argmax ties/NaN。

`bin/tau test --test tensor-resident` 检查 Mulang 函数组合与声明式类型约束；`bin/tau test --manifest-path examples/qwen3/tau.toml --test cache` 检查实际 Mulang 缓存策略。

`statistics(region)` 返回 resident 后端本线程/设备的提交字节计数、同步次数和活跃/峰值逻辑存储字节。GPU 计数不包括 packed 权重的首次加载、内部 workspace 和缓存池保留空间；CPU 区域返回零。完整模型 benchmark 在加载后和生成后取差值：5 个 prompt token、生成 16 个新 token，仅上传 `(5+15)*8=160` 字节 IDs、下载 `16*8=128` 字节 argmax，发生 16 次完成等待。历史 K/V、归一化参数和激活无主机往返。开启 trace 会显式下载中间结果，不能用于速度比较。

`batch_norm_eval` 使用常驻 `[4,C]` 参数（依次 gamma、beta、running mean、running variance），支持 `[N,C,...]` 的推理归一化；CPU 复用现有 BatchNorm，GPU 调用 muDNN RunPure。黑白棋以同一个函数组合式前向覆盖 CPU 和自动选择的 muDNN GPU。
