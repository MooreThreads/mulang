# 用 Mulang 识别 MNIST 手写数字

这个命令行例子支持训练、保存模型、重新加载、评估和单张预测。CSV 解析、函数式网络定义和训练流程用 Mulang 编写；自动微分、矩阵计算和 PyTorch `.pt` 权重读写由公共库及原生后端提供。训练、推理和权重读写均不依赖 Python、NumPy 或 PyTorch 运行时。

网络保留全部 784 个像素，采用 **784 → 全连接 256 → Sigmoid → 全连接 10 → Softmax**，共 203530 个可训练参数。像素除以 255 归一化到 `[0,1]`，权重使用 Xavier 均匀初始化，偏置为零；训练采用平均交叉熵和带 0.9 动量的小批量 SGD。没有池化。

## 数据

直接使用已有文件：

```text
/home/mtuser/hinusDocs/gitee/codelet/mnist/data_set/mnist_train.csv
/home/mtuser/hinusDocs/gitee/codelet/mnist/data_set/mnist_test.csv
```

通过 `--data` 指定目录。CSV 不带表头，每行恰好 785 个整数：第一项是 0–9 的标签，其后是按行排列的 28×28 像素，取值 0–255。支持 LF、CRLF 和最后一行没有换行符；不接受带引号或带空格的字段。只解析所选样本范围。

数据背景和原始格式见 [CVDF 的 MNIST 镜像说明](https://github.com/cvdfoundation/mnist)。无需下载、复制或改写已有 CSV；数据和生成的模型不纳入仓库。

## 运行

在 Mulang 仓库根目录执行，首次使用先构建工具链：

```sh
bootstrap/build.sh
```

下面的全量配置来自原手写反向版本的 98.03% 基线（自动微分版本尚未重跑全量十轮）：60000 张训练图、10000 张测试图、10 轮、学习率 0.1、批量大小 64、种子 42。F64 输入约占 419 MiB，还需要 CSV 文本和中间计算空间，因此将 GC 的 old heap 上限提高到 1 GiB：

```sh
mnist_data=/home/mtuser/hinusDocs/gitee/codelet/mnist/data_set

MULANG_GC_OLD_MAX_BYTES=1073741824 \
  bin/tau run --manifest-path examples/mnist/tau.toml -- train \
  --data "$mnist_data" --train-limit 60000 --test-limit 10000 \
  --epochs 10 --rate 0.1 --batch-size 64 --seed 42
```

程序输出训练前的测试指标、每轮训练过程中的平均损失和准确率，以及每轮结束后的测试指标。测试集不参与梯度更新。同一环境下相同种子和参数可以复现初始化和每轮洗牌。

较快的子集训练使用前 10000 张训练图和前 1000 张测试图，其余参数相同。这也是不指定样本数时的默认配置，可使用默认 GC 上限：

```sh
bin/tau run --manifest-path examples/mnist/tau.toml -- train \
  --data "$mnist_data" \
  --train-limit 10000 --test-limit 1000 --epochs 10 \
  --rate 0.1 --batch-size 64 --seed 42
```

快速试跑可使用 `--train-limit 200 --test-limit 100 --epochs 1`，但少量样本不能代表完整数据集上的准确率。其余选项见 `--help`。

模型默认保存到 `examples/mnist/build/model.pt`。Tau 运行程序时的工作目录是项目目录 `examples/mnist`，因此命令中的 `--model build/model.pt` 也指向该文件。

加载模型，单独评估：

```sh
bin/tau run --manifest-path examples/mnist/tau.toml -- evaluate \
  --data "$mnist_data" --model build/model.pt --test-limit 10000
```

显示并识别测试集中的第 0 张图：

```sh
bin/tau run --manifest-path examples/mnist/tau.toml -- predict \
  --data "$mnist_data" --model build/model.pt --index 0
```

输出 28×28 ASCII 图像、真实标签、预测类别、置信度及十个类别的概率。`--index` 从零开始；目前输入为测试 CSV 中的图像。

## 实测结果

使用上述 codelet 数据目录、学习率 0.1、批量 64 和种子 42：

| 实现 | 训练样本 | 测试样本 | 轮数 | 最后一轮测试交叉熵 | 最后一轮测试准确率 |
|---|---:|---:|---:|---:|---:|
| 原手写反向基线 | 60000 | 10000 | 10 | 0.064304 | **98.03%（9803/10000）** |
| 原手写反向基线 | 10000 | 1000 | 10 | 0.217601 | 92.5%（925/1000） |
| 自动微分试跑 | 2000 | 1000 | 3 | 0.517106 | 83.2%（832/1000） |

完整模型在独立进程中重新加载后，10000 张测试图的准确率和损失保持一致。第 0 张图的标签和预测都是 7，置信度约 99.951%。

原手写反向的全量训练约 912 秒，进程峰值 RSS 约 1.09 GiB；这次开启了 GC 日志，并同时运行工具链回归。原手写反向的子集训练约 119 秒，峰值约 425 MiB。时间包含 CSV 加载，不含工具链及示例编译；机器和并发负载会影响耗时。GC old heap 上限不等于进程总内存上限。子集结果不等同于完整测试集评测。

## 实现

| 文件 | 内容 |
|---|---|
| `src/digits/data.ms` | CSV 检查、分块取行、784 像素归一化和 ASCII 预览 |
| `src/digits/model.ms` | 两层函数式网络、自动微分训练、动量 SGD、评估和模型存取 |
| `src/digits/app.ms` | 命令行及训练流程 |
| `tests/mnist_test.ms` | 无需真实数据集的离线测试 |

输入为 `Tensor[F64, _, 784]`，两层权重分别为 `Tensor[F64, 784, 256]` 和 `Tensor[F64, 256, 10]`。训练、预测和评估共用一行前向计算：

```mulang
return inputs |> linear(classifier.input_weights,classifier.hidden_bias) |> sigmoid |> linear(classifier.output_weights,classifier.output_bias);
```

训练使用 `std.autodiff` 自动记录前向算子、计算全部参数的梯度：

```mulang
def objective(tape:ad.Tape):Tensor[F64] {
    ad.watch(tape,classifier.input_weights);
    ad.watch(tape,classifier.hidden_bias);
    ad.watch(tape,classifier.output_weights);
    ad.watch(tape,classifier.output_bias);
    logits = forward(classifier,inputs);
    return logits.cross_entropy_tensor(labels);
}
val pass = ad.record(objective);
ad.backward(pass);
classifier.input_weights.sgd_step(ad.grad(pass,classifier.input_weights),state.input_velocity,rate,0.9);
# 其余三组参数同样读取梯度并更新，然后 ad.close(pass)。
```

这里 `logits` 是批次内的局部绑定，用于回调结束后的分类统计。应用不再缓存隐藏层输出，不再手写 softmax、sigmoid、matmul 的链式法则。`pass.value.get()` 读取损失，梯度保持各参数原有的 dtype 和 shape；接口及生命周期见 [自动微分](../../doc/design/autodiff.md)。

批次维度由管道输入补齐，中间结果分别推导为 `Tensor[F64,_,256]` 和 `Tensor[F64,_,10]`，无需额外 assert_shape。`linear` 直接从 `std.tensor` 导入，计算为 `matmul(inputs,weights) + bias`，Tensor 加法自动广播偏置。单张预测使用公共函数 `argmax(logits)` 选择类别，Softmax 只负责输出概率；单张输入通过 `slice_rows(index,1).to_array()` 一次读取，避免逐像素 get。初始化使用公共库的显式随机流，示例不定义随机数算法：

```mulang
val initialization = random.generator(seed);
val first = zeros[F64, 784, 256]() |> init.xavier_uniform(initialization);
val second = zeros[F64, 256, 10]() |> init.xavier_uniform(initialization);
```

`std.tensor.init` 自动计算初始化边界并推进随机流，第二层继续使用第一层之后的序列。训练每轮使用 `std.random.randperm(shuffle, dataset.count)` 生成样本顺序；shuffle 是跨轮复用的独立生成器。初始化和洗牌均保持既有 seed 对应的数值结果。自动微分按实际执行路径保存反向所需值，每批次反向成功后释放中间图。数据布局和权重格式保持相同。

所有梯度都在更新参数前计算；最后一个不足 64 张的批次按实际样本数求均值。Sigmoid 使用分段指数公式，Softmax 和交叉熵使用最大值平移及 log-sum-exp，避免极大 logits 引起指数溢出。自动微分和训练当前使用 Host CPU。

底层通用 CPU 操作的 dtype、shape、view 和原地更新规则见 [Tensor 设计](../../doc/design/tensor.md)。批量读取使用共享行 view，洗牌后的训练批次使用独立 gather 副本，避免逐元素 get/set 进行矩阵计算。

权重使用 PyTorch `torch.save(state_dict)` 的 ZIP checkpoint 格式，保存 203530 个参数的二进制值。模型只声明参数名字及布局，通用库负责读写：

```mulang
tensor.save(model.state_dict(classifier), "build/model.pt");
model.load_state_dict(classifier, tensor.load("build/model.pt"));
```

参数键为 `fc1.weight`、`fc1.bias`、`fc2.weight`、`fc2.bias`。导出权重分别为 `[256,784]` 和 `[10,256]`，与 PyTorch `Linear` 一致；模型内部继续使用 `[784,256]`、`[256,10]`，参数绑定通过 transpose view 完成转换。加载先检查整组键、shape 和 dtype，再写回已有 Tensor，保留模型和优化器持有的参数引用。F32/F64 权重可相互转换；同 dtype 往返保持二进制值，不经过十进制舍入。

在仓库根目录，可用 PyTorch 直接读取 Mulang 保存的模型，并保存回供 Mulang 使用：

```python
from collections import OrderedDict
import torch

network = torch.nn.Sequential(OrderedDict([
    ("fc1", torch.nn.Linear(784, 256)),
    ("sigmoid", torch.nn.Sigmoid()),
    ("fc2", torch.nn.Linear(256, 10)),
])).double()
network.load_state_dict(torch.load("examples/mnist/build/model.pt",
                                   map_location="cpu", weights_only=True))
torch.save(network.state_dict(), "examples/mnist/build/pytorch.pt")
```

随后使用 `--model build/pytorch.pt` 评估或预测。文件保存参数字典，不保存网络结构、激活函数、动量和训练进度；使用方须采用相同网络。支持普通密集 F32/F64/I64/BOOL 权重字典，ZIP 格式及 pickle 协议 2–5；加载到 Host CPU，不执行任意 pickle 对象。完整 Python 模型、旧式非 ZIP pickle、稀疏/量化 Tensor 不受支持。

已有的 `MULANG-MNIST-MLP-1` 文本权重可用一次性转换工具迁移，保留原文件和已有权重，无需重新训练。该工具使用 Python PyTorch；正常 `.pt` 读写仍由原生 Tensor 库完成：

```sh
python3 examples/mnist/tools/convert_legacy.py \
  examples/mnist/build/model.txt examples/mnist/build/model.pt
```

CSV 仍用 `read_text` 整体读取，再从 256 KiB 块中取短行解析，避免每个像素的 native 调用反复复制整个文件；目前没有流式文件 I/O。

## 离线测试

测试程序包含网络、CSV、CLI 和测试框架，编译时需要高于默认 256 MiB 的 GC 上限：

```sh
MULANG_GC_OLD_MAX_BYTES=536870912 \
  bin/tau test --manifest-path examples/mnist/tau.toml
```

8 组测试覆盖像素归一化、CSV 格式与块边界、动态 shape、稳定 Softmax、两层权重和偏置的有限差分梯度、AD 与原手写实现的两次参数/动量更新对照、十类合成样本学习、初始化与洗牌复现、`.pt` 模型往返和非法输入。合成数据只用于检查算法，不计入 MNIST 准确率。安装了 Python PyTorch 时，CTest 的 `tensor-pytorch-mnist` 另外验证 PyTorch F32 → Mulang F64 → PyTorch 的权重与预测一致性；这是可选测试依赖。
