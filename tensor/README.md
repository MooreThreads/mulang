# Mulang Tensor 后端

这个目录独立构建 `libmulang_tensor.so.1`，不依赖 VM、GC、编译器或 Mulang 字节码。对外入口为 [backend.h](include/mulang_tensor/backend.h) 中的版本化 C ABI `mulang_tensor_backend_v1()`；Linux 只导出这个入口，算子通过返回的函数表调用。

## 构建与使用

可以单独构建和测试：

需要 pkg-config 和 minizip 开发库（Debian/Ubuntu 对应 `pkg-config`、`libminizip-dev`），用于标准 ZIP checkpoint 读写。

```sh
cmake -S tensor -B build/tensor -DCMAKE_BUILD_TYPE=Release
cmake --build build/tensor --parallel 4
ctest --test-dir build/tensor --output-on-failure
```

VM 构建会自动构建并动态链接该库，产物位于 `build/vm/tensor/`。`bootstrap/install.sh` 将库及 SONAME 链接安装到 `<prefix>/lib/`，C ABI 头文件安装到 `<prefix>/include/mulang_tensor/`；VM 的相对 RPATH 同时支持构建目录和安装目录，不需要设置 LD_LIBRARY_PATH。

当前通过动态链接使用，Tensor 方法保留现有源码签名。通用 `extern def` ABI 支持标量、字符串，以及调用期间借用的 Host Tensor 描述符；默认只读，显式 `var` Tensor 参数允许分阶段验证后写入，成功时由 VM 递增共享 storage 的 version。不传 VM 对象，不允许保留 Tensor 指针，也不支持返回 Tensor。`libmulang_ext_std_tensor.so` 将声明式的 Tensor extern 函数转发到本库，供普通泛型函数调用规则统一检查。其它宿主也可以通过动态链接或 dlopen 使用同一个 Tensor C ABI。

## 职责边界

| 独立后端 | VM 适配层 |
|---|---|
| dtype 数值表示、shape / stride / bounds 检查 | dtype enum case 与语言标量类型的对应 |
| 初始化、读取、写入、clone 和 view 布局 | TensorObj / TensorStorageObj 与 GC 分配、扫描、移动 |
| matmul、bias、激活、归约、分类损失和 SGD | 参数装箱 / 拆箱、方法绑定、部分应用 |
| 行 view / gather / set_row | 共享 storage 的对象身份、任务复制、version 递增 |
| 错误校验与完整更新的暂存 | 后端错误转为 VmError、结果装回语言对象 |

shape()、dtype()、rank() 等语言元数据访问和打印格式也由 VM 适配。VM 不再包含矩阵、激活、交叉熵或优化器计算实现。

## C ABI 与数据生命周期

后端描述表包含 ABI 版本、结构大小、名字、能力位、layout、execute、result_info 和 release。请求是 C POD，包含算子编号、输入 descriptor、整数 / Double 参数和执行设备 hint；不传 ObjPtr、Heap、std::vector、C++ 异常或宿主回调。

MLGTensorView 只描述 **Host 内存**：dtype、rank、dims、strides、offset、完整 storage 的元素数和数据地址。stride / offset 使用元素单位。后端验证非负维度、元素 / 字节溢出、布局和访问边界；首版不支持负 stride 或广播 stride。宿主保证数据实际可访问，并负责对同一可变 storage 的并发访问同步。

输入数据和元数据只借用到 execute 返回，后端不会保存它们。VM 在无分配的 native 临界区内调用后端，计算期间不会通过后端触发 VM GC；离开临界区后只使用后端拥有的结果或重新读取根化对象。任务切换 / GC 不能留下旧的 borrowed 地址。

结果由创建它的库释放，不能由调用方直接 free / delete：

- VALUE：独立连续的数值快照和自有 shape / stride，复制进宿主管理的 storage 后调用 release。
- VIEW：自有 shape / stride / offset，data=NULL，指向请求 input 0 的存储关系。宿主用自己保活的原 storage 建立 view，不保存原来的裸指针。
- REAL / INTEGER / UNIT：标量结果，没有 Tensor 数据。

初始化和原地算子写入宿主提供的输入 buffer，返回 UNIT。zeros / ones 使用 input 0 作为目标；full / from_array 额外使用 input 1 作为规范标量 / 数组数据。构造 storage 先由 VM 分配并记账，不能绕过 GC 预算在后端建立长期对象。

set、set_row、fill_uniform、fill_normal 和 sgd_step 成功后，由 VM 恰好递增受修改 storage 的 version。SGD 保留原有语义：参数 / 梯度 / 动量 storage 独立，整组数值校验成功后才提交参数和动量；失败不更新版本或部分数据。

普通 Tensor 的 execute/apply 不持有语言可达的长期存储；外部不可变矩阵使用文末 packed 子表的显式资源与释放协议。

## 设备探测与 MUSA/muBLAS

构建时检测 MUSA SDK 头文件；存在时编译 muBLAS 卸载能力，运行时用 `dlopen` 加载 MUSA Runtime 和 muBLAS，检查驱动、设备数量及设备名称。SDK 库不成为 Tensor 动态库的硬链接依赖；运行机器没有库或 GPU 时 AUTO 使用 CPU。SDK 头文件缺失、或 `-DMULANG_TENSOR_USE_MUBLAS=OFF` 时仍能构建 CPU 版本。查询结果缓存在进程内，`gpu_status()` 给出探测说明。

```mulang
import std.tensor as tensor;
# 在创建 Tensor 前检查运行环境。
val location=tensor.best_device();
val weight=tensor.ones[tensor.F32,3,4]();
val bias=tensor.zeros[tensor.F32,4]();
val x=tensor.ones[tensor.F32,2,3]();
val y=x |> tensor.linear_on(location,weight,bias);
```

普通 `matmul` 与 `conv2d` 默认 AUTO；可加速的矩阵乘法工作量达到 1,048,576 次乘加且 GPU 可用时尝试 muBLAS，小矩阵留在 CPU。AUTO 遇到设备不支持的 muBLAS 算法可回退 CPU；执行、传输或分配错误会报告出来。`matmul_on`、`linear_on`、`conv2d_on` 通过显式 `Device` 值标记计算位置，无需新的 annotation 语法：

- `device("auto")` / `auto_device()`：自动选择。
- `device("cpu")` / `cpu()`：强制 CPU，不会执行 GPU GEMM。
- `device("musa:0")` / `gpu(0)`：显式 GPU，忽略小矩阵阈值；设备不可用或算法不支持时报错，不静默回退。
- `is_gpu_available()`、`gpu_device_count()`、`gpu_device_name(index)`、`gpu_status()`：不需要先创建 Tensor 的运行环境查询；`best_device()` 返回首个可用 GPU，否则返回 CPU。

`MLGTensorBackendV1.runtime` 提供对应的 C ABI 探测函数和成功 GPU 矩阵运算次数（含 GEMV 特化）。GPU 路径支持 F32/F64：`matmul` 对必要的非连续 view 打包，卷积在主机生成 im2col，调用 muBLAS Sgemm/Dgemm；按行存储的 `A*B` 转成按列的 `B^T*A^T`，不改变逻辑结果。使用 pedantic math，不主动使用 TF32/低精度算法。

普通 Host Tensor 使用**同步的、主机存储的 GPU 卸载**：所有公开 descriptor 的 `data` 都是 Host 指针，后端上传输入、执行、同步并取回结果。原有 GEMM/卷积路径使用临时显存；`std.tensor.ops` 的临时缓冲复用规则见下文。结果仍属于主机 Tensor；设备值是计算位置偏好，当前没有 PyTorch `.to()` 的常驻显存语义。每个执行线程/设备持有独立的 muBLAS handle 和 stream，不持有 VM 对象或宿主输入指针。显式输出写入继续完整暂存后提交，GC 借用、别名、version 与任务隔离契约保持一致。

这组接口通过 muBLAS 加速矩阵乘法和卷积的 GEMM；偏置、BatchNorm、relu、softmax 等仍在 CPU。默认 `matmul` 的自动微分继续使用现有规则；显式 `*_on` 是带可写输出的普通 extern 包装，目前仅支持前向推理。文末 Transformer 扩展另提供常驻权重与 muDNN 算子；通用中间 Tensor 常驻、异步 stream/event、GPU 反向算子留待后续扩展。

## 验证

独立 tensor-backend 测试只链接 dl / 线程库，通过 dlopen 加载 Tensor so，覆盖版本入口、布局错误、F32/F64 运算、I64 精确复制、BOOL、非连续 view、结果所有权、事务式 SGD、device hint 和并发独立调用。库使用无未解析符号的链接检查，防止意外反向依赖 VM。

VM 的 tensor-runtime / tensor-math 继续覆盖 1/2/4 个 GC worker 下的移动 GC、对象别名、四种 dtype、内核、失败路径及版本。Mulang Tensor 与 MNIST 测试验证源码、泛型 / shape、任务复制及训练行为。

初始化还支持带 seed 的均匀、正态和 rank 2 Xavier 均匀填充；正态填充先暂存并检查所有值，失败不部分更新。ADD 支持相同 dtype 的 F32/F64/I64，按尾轴广播，结果独立连续；不需要输入使用广播 stride。源码提供 `rand` / `randn` / `xavier_uniform` 构造器、可用于管道的 `uniform` / `normal`，以及 Tensor `+`，见 [Tensor 接口](../doc/design/tensor.md#62-函数式初始化与广播加法)。

ARGMAX 对任意非空 rank 的 F32/F64/I64 输入直接读取逻辑行主序元素，返回 INTEGER 结果；并列时取首个索引，浮点中有 NaN 时取首个 NaN。I64 不经过 Double 转换，非连续 view 和 offset 均保留逻辑索引语义。源码通过 `std.tensor.argmax(value)` 调用，签名为带 `D : F32 | F64 | I64` 约束的泛型 extern 声明；不增加 checker 中的方法名特判。另提供可部分应用的 `std.tensor.linear(weights,bias,inputs)` 用于函数组合。

## PyTorch checkpoint

后端描述表追加 `checkpoint` 子表，定义见 [checkpoint.h](include/mulang_tensor/checkpoint.h)。请求与结果使用版本化 C POD，临时二进制快照和 state 数据由库持有，调用方通过 `release` 释放结果。`SNAPSHOT`/`VALIDATE`/`COPY` 保留 dtype、shape、精确位值及逻辑布局；COPY 验证并暂存完整结果后才提交。F32/F64 可以相互转换，I64/BOOL 要求 dtype 相同。

`SAVE`/`LOAD` 读写可与 PyTorch 互读的 ZIP `state_dict`：支持密集 F32/F64/I64/BOOL、rank 0/空 Tensor、共享 storage 中的 offset、transpose/广播 view、大小端输入，以及 pickle 协议 2–5。输出为小端、协议 2、CPU Tensor；各权重物化为独立连续存储，不保留文件中的 storage 共享关系、requires_grad、Python 属性或模块 `_metadata`。文件只包含权重，不保存模型/优化器对象。SAVE 使用同目录临时文件和 rename，失败保留原文件。

加载器只解释白名单内的 Tensor/OrderedDict 重建结构，不执行 pickle 中的 Python 函数，不依赖 Python 或 libtorch。未知对象、稀疏/量化及未支持 dtype 会报错。限制为总数据及逻辑权重各 1 GiB、pickle 64 MiB、rank 64、参数 100000 项；输入在分配和访问前校验尺寸、stride、offset 及 ZIP checksum。

`tensor-checkpoint` 测试不依赖 Python。若安装 Python PyTorch，`tensor-pytorch-checkpoint` 会独立验证协议、dtype、view、大小端互读及非法 pickle；VM 构建还提供 `tensor-pytorch-mnist`，验证完整网络参数和推理。缺少可选 oracle 时，这两项跳过，普通构建与运行不需要 PyTorch。

## 一阶自动微分内核

新增 `SUM`、`MEAN` 和 `CROSS_ENTROPY_TENSOR`：前两者返回同 dtype 的 rank 0 Tensor，后者返回 F64 标量损失。`VJP` 为受支持前向算子的某条输入边计算反向贡献，输入为目标输入、另一个输入/保存输出及上游 seed，结果保持目标输入的 dtype 和逻辑 shape。支持广播加法、matmul、偏置、sigmoid、softmax、交叉熵、归约、view/clone 和行 scatter-add；数值实现不依赖 VM。

VM 的 `std.autodiff` 适配负责作用域、图身份、saved version、梯度累加及 GC。独立 `tensor-autodiff` 以 F32/F64 中心有限差分验证每条规则和显式 seed；`autodiff-runtime` 检查 1/2/4 workers 移动 GC、分配失败、图回收与取消。源码接口与限制见 [自动微分](../doc/design/autodiff.md)。

## CPU 推理算子

`std.tensor` 提供输入在最后的 `conv2d(weight,bias,padding,input)`、`batch_norm_eval(weight,bias,mean,variance,epsilon,input)`、`relu`、`tanh`、`flatten`、`softmax`、`log_softmax`，可通过 `|>` 组合。数值算子限定 F32/F64，签名由普通泛型声明检查，不添加算子名的 checker 分支。`empty[D,Shape...](shape)` 始终接收完整运行时形状并验证静态维度，为泛型输出分配存储；读取前必须先填充内容。`flatten` 保留首维，`conv2d` 为 NCHW/OIHW、stride=1、dilation=1、groups=1、对称零填充；BatchNorm 使用 axis=1 的保存统计量，不更新训练状态。

这些新数值核通过追加到 `MLGTensorBackendV1` 的 `apply` 函数表项访问：只读输入数组（最多五项）和调用者分配的输出描述符在调用期间借用，先完成参数、shape、dtype、bounds 检查并暂存全部结果，再写入输出。支持偏移、正 stride 的非连续 view 以及输入/输出共享存储；成功的 `var` extern 写入由 VM 增加 version。新算子目前仅用于前向推理，记录中的可微 Tensor 会触发不支持的 extern 自动微分错误。

构建时自动检测可选 `openblas` pkg-config 包（Debian/Ubuntu 为 `libopenblas-dev`），加速 CPU matmul 和 im2col 卷积；没安装时使用标量实现。可用 `-DMULANG_TENSOR_USE_BLAS=OFF` 显式关闭，交叉编译默认不探测主机 BLAS。浮点累加次序随实现不同，验证使用相应精度容差。黑白棋的小矩阵默认建议 `OPENBLAS_NUM_THREADS=1`。

原生 `tensor-inference` 测试无需 Python；安装 PyTorch 时额外执行 `tensor-pytorch-inference`，覆盖 F32/F64、非连续布局、别名写入、空 Tensor 和失败原子性。实际网络的独立对照见 [黑白棋示例](../examples/mugame/README.md)。

`tensor-mublas` 会在有 MUSA/muBLAS 设备时验证真实 GPU 的 F32/F64 GEMM、自动选择、偏移/转置和独立线程上下文；`tensor-pytorch-mublas` 对照真实 GPU 卷积与 PyTorch CPU 输出，无 GPU 时均跳过。黑白棋 `verify_pytorch.py --device cpu|auto|musa:0` 进一步比较真实权重各层及 MCTS 的结果。

## Transformer 推理与预打包矩阵

`std.tensor.ops` 为函数组合式模型提供 RMSNorm、SiLU、逐元素乘法、split-half RoPE、GQA scaled dot-product attention、缓存行复制，以及不可变的预打包线性层和 embedding。声明中的 dtype/维度约束使用普通泛型检查；没有针对这些函数名增加编译器分支。接口示例与完整模型见 [Qwen3-0.6B](../examples/qwen3/README.md)。

`apply` 追加对应的算子编号，继续只借用 Host descriptor；F32/F64 CPU 算子支持正 stride、offset、别名输出和失败原子性。SDPA 使用 `[tokens,heads,head_dim]` 和 `[capacity,kv_groups,head_dim]`，由有效 key 长度计算 causal mask 的查询起点，支持预填充和缓存解码。构建时若检测到 muDNN C++ 库，则生成可选 `libmulang_tensor_mudnn.so.1`，运行时按需加载；F32 RMSNorm、SiLU、乘法和 SDPA 调用 muDNN。显式 GPU 对不支持的实现报错，AUTO 可以回退 CPU。考虑到 Host 激活的传输/启动开销，AUTO 对元素数小于 16384 的 RMSNorm/SiLU/乘法使用 CPU；SDPA 的 `query元素数 × 有效key长度` 小于 1048576 时使用 CPU。显式 GPU 忽略这些阈值。RoPE、缓存复制保留 CPU 实现。

新增 [packed.h](include/mulang_tensor/packed.h) 子表定义独立的显式资源协议：`LOAD` 从原生端序 F32 文件建立只读矩阵，CPU 使用 mmap、GPU 一次上传并常驻；`LINEAR` 和 `GATHER` 使用该矩阵，`VECTOR` 读小型 F32 参数，`RELEASE` 释放句柄。同一线程按 canonical path/shape/device 共享加载，最后一个句柄释放映射或设备内存；文件在资源存活期间必须保持不变。句柄属于创建线程，不能跨线程使用，不受 VM GC 管理；调用者必须显式释放。路径和输入描述符不会被保留。这是独立于 Host Tensor storage 的资源，不将 GPU 地址放入 `MLGTensorView`，也不把几 GB 权重复制成 VM 字符串快照。

预打包 `linear` 遵循 PyTorch `[out,in]` 布局，F32 激活为 `[tokens,in]`，输出 `[tokens,out]`；muBLAS 直接使用常驻矩阵，单 token 使用 GEMV，多 token 使用 GEMM；GEMV 不受支持时仍在 GPU 上回退到 GEMM。激活与 KV cache 仍在 Host，算子返回前完成所有计算和传输；整图常驻、跨算子异步执行、BF16 和新算子反向尚未实现。原有 Tensor/muBLAS 路径保持兼容。

`tensor-transformer` 不依赖 Python，覆盖数值、因果缓存、别名、空输入和失败原子性；可选 `tensor-pytorch-transformer`、`tensor-pytorch-transformer-musa` 独立对照 PyTorch，包含非连续布局、资源共享、跨线程拒绝和释放后失效。`bin/tau test --test tensor-ops` 验证 Mulang 函数组合、静态声明检查及资源调用。

预打包线性层和 muDNN 插件复用各执行线程/设备的临时 GPU 缓冲与页锁定 Host 缓冲；数据先复制进自有 Host 缓冲，使用同一 stream 的异步上传、计算、下载，最后统一同步后提交 Host 结果。不保存 VM 的借用指针，也不把尚未完成的 DMA 缓冲交回缓存。muDNN workspace 使用独立的同 stream 缓存，避免与 Host DMA 混用。异常路径等待后归还缓冲，调用者输出仍保留失败原子性。

每线程/设备缓存上限：线性层 32 MiB 显存、8 MiB 页锁定内存；muDNN Tensor 32 MiB 显存、workspace 32 MiB 显存、8 MiB 页锁定内存。超过上限的分配不保留在缓存，线程上下文退出时释放所有缓存。权重的显式 `release` 生命周期不变。

`tensor-scratch-pool` 验证活跃租借隔离、复用、缓存上限、分配失败和完整释放；Transformer oracle 增加单 token GEMV、跨 batch 大小复用和 AUTO 大/小算子覆盖。设置 `MULANG_TENSOR_PROFILE=1` 可输出每库/线程的嵌套主机计时，父子区间不能相加；异步 launch 仅计入队，wait/download 包含 GPU 完成时间。实际模型与 PyTorch 的分段基准见 Qwen3 示例。

`MULANG_TENSOR_PROFILE_TRACE=1` 同时启用逐次 `TENSOR_TRACE` 输出，记录单调时钟起点和本次秒数，便于区分首次调用与稳态调用。覆盖 checkpoint ZIP 目录、成员读取、解码与状态编码，以及 resident 区域创建、GPU 上下文、显存/锁页内存申请、参数暂存上传、算子提交和同步等待。Othello 的首次/后续推理对照见 [小游戏计时说明](../examples/mugame/README.md#启动与首次推理计时)。

## 常驻设备 Tensor

`MLGTensorBackendV1.resident` 追加 [resident.h](include/mulang_tensor/resident.h) 子表，提供显式区域、F32 存储、共享 view、通用计算和传输计数。`std.tensor.resident` 是普通泛型函数与类型化资源句柄接口；Qwen 网络、greedy decoding 以及 KV cache 的追加/重置策略都留在 Mulang 中。

与原有 Host 卸载路径不同，resident GPU 区域使激活、归一化参数和 KV buffer 保持在设备。muBLAS、muDNN 与本地 mcc 编译的通用布局/RoPE/归约内核共享同一 stream，普通算子只入队；读取标量、显式下载或关闭区域时等待。GPU 地址使用独立私有 descriptor，`MLGTensorView` 继续仅描述 Host 内存，所有借用输入在返回前复制进原生拥有的存储。

此版为 F32、rank≤8、CPU/MUSA 前向推理。区域和句柄线程私有，必须显式关闭；跨区域 `retain` 的 view 保留共享存储。完整分层、资源规则、构建选项和验证见 [常驻 Tensor 设计](../doc/design/tensor_resident.md)。`tensor-resident` 无需 Python；可选 resident PyTorch oracle 覆盖 CPU/GPU。Qwen 的模型级基准验证生成期间只传输 token IDs/argmax，而非历史缓存。

常驻接口也支持 `conv2d`、`affine`、`relu`、`tanh`、`softmax`，用于[黑白棋](../examples/mugame/README.md#othello--黑白棋)的 CPU/muDNN GPU 函数组合式推理。GPU 参数和激活跨算子保留在设备上。
