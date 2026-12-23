# Mulang 自动微分

状态：已实现 Host F32/F64 Tensor 的一阶反向模式。`std.autodiff` 使用显式记录作用域，普通函数、部分应用及管道中的 Tensor 算子会按实际执行路径建图。MNIST 训练已使用这个接口，应用不再维护中间激活缓存和手写链式法则。

数值 VJP 内核位于独立的 [Tensor 后端](../../tensor/README.md)，计算图、GC 引用、版本及任务生命周期由 VM 管理。这里的自动微分作用于受支持的 Tensor 算子；不对任意标量 Mulang 源码、IO 或外部函数体求导。

## 使用方式

网络仍然是普通的函数组合，训练和推理共用前向函数：

```mulang
import std.autodiff as ad;
from std.tensor import F64, zeros, ones, linear, sigmoid;

val weights = zeros[F64,3,2]();
val bias = zeros[F64,2]();
val inputs = ones[F64,4,3]();

def forward(values:Tensor[F64,_,3]):Tensor[F64,_,2] {
    return values |> linear(weights,bias) |> sigmoid;
}
def objective(tape:ad.Tape):Tensor[F64] {
    ad.watch(tape,weights);
    ad.watch(tape,bias);
    return forward(inputs).mean();
}
val pass = ad.record(objective);
ad.backward(pass);
val dw:Tensor[F64,3,2] = ad.grad(pass,weights);
val db:Tensor[F64,2] = ad.grad(pass,bias);
print(pass.value.get());
ad.close(pass);
```

`record` 执行回调一次，在同一任务与调用栈中完成。回调返回后停止记录。没有活跃记录时，同一个 `forward` 用于推理，不产生计算图。当前语言的 lambda 是表达式形式，需要多条语句的回调使用局部 `def`。

## 类型与接口

公开接口为函数，不引入网络基类、`nn.Module` 或参数上的隐式全局梯度：

```text
record[D:F32|F64, Shape:Int...](Tape -> Tensor[D,Shape...])
    -> Recording[Tensor[D,Shape...]]
watch[D:F32|F64, Shape:Int...](Tape, Tensor[D,Shape...]) -> Unit
backward[D:F32|F64](Recording[Tensor[D]]) -> Unit
backward_with[D:F32|F64, Shape:Int...](Recording[Tensor[D,Shape...]], Tensor[D,Shape...]) -> Unit
grad[T,D:F32|F64,Shape:Int...](Recording[T], Tensor[D,Shape...]) -> Tensor[D,Shape...]
has_grad[T,D:F32|F64,Shape:Int...](Recording[T], Tensor[D,Shape...]) -> Bool
close[T](Recording[T]) -> Unit
stop_gradient[D:F32|F64,Shape:Int...](Tensor[D,Shape...]) -> Tensor[D,Shape...]
```

这些类型关系直接声明在 [std.autodiff](../../stdlib/std/autodiff.ms) 中，使用普通泛型推导、dtype 上界及 shape 检查。checker 不按自动微分函数名字合成签名；codegen 按完整的原生声明身份生成运行时指令。导入别名、函数值和部分应用共用相同的实现。

`Recording[T].value` 是回调返回的普通 Tensor。`grad` 的 dtype、rank 和 shape 来自参数 Tensor，与损失的类型独立。`backward` 只接受 rank 0 输出，默认 seed=1；`backward_with` 计算显式 seed 的 VJP，并在运行时核对动态 shape。

`Tape` 和内部 Graph 是运行时能力对象，没有可用的源码构造器。`Recording[T]` 的字段承载图及目标；VM 同时验证图身份、目标和 owner，不能通过组装同名 record 或替换目标伪造图。

## 损失与归约

- `sum()` 返回同 dtype 的 rank 0 Tensor，对空输入返回零。
- `mean()` 返回同 dtype 的 rank 0 Tensor，拒绝空输入。
- `cross_entropy_tensor(labels)` 接受 rank 2 F32/F64 logits，返回 `Tensor[F64]`，使用稳定 log-sum-exp 和 batch 平均。
- 原有 `cross_entropy(labels):Double` 保留用于评估，不改变返回类型。

F32 参数可以对 F64 交叉熵损失求导；VJP 使用 F64 seed，再按参数 dtype 写回梯度。标签、索引、shape、随机种子及 I64/BOOL Tensor 不参与求导。标签及 gather 索引在前向时复制为节点拥有的快照，后续修改 Array 不会改变已记录的计算。

记录期间，受跟踪 Tensor 的 `get`、`to_array`、Double `cross_entropy`、`correct_count`、`argmax` 和没有导数规则的数值接口会报错。元数据 `rank/size/shape/dtype` 可读。日志和分类统计应在回调返回后执行；明确断开计算时使用 `stop_gradient`。

## watch、别名与梯度

新增 watch 必须在第一个受跟踪算子之前完成；重复 watch 同一对象幂等。身份以 Tensor 对象为单位，不以变量名、数值或 storage 为单位。首版只允许 watch 覆盖完整 storage、offset=0 的连续 Tensor；两个不同 watch 对象不能共享 storage。

派生 view 应在记录作用域内创建。若一个未登记输入与已登记值共享 storage，会明确报告作用域外 view，避免漏掉别名路径。`stop_gradient` 建立共享 storage 的新 view，在当前图中登记为显式常量，不修改原值的图身份。需要独立存储时使用 `stop_gradient(value).clone()`。

在记录外调用 `stop_gradient` 只建立普通共享 view，不赋予它永久的无梯度属性。同一 storage 的原地修改规则仍然有效。

同一参数多次使用、同一矩阵同时作为 matmul 的左右输入、分支汇合，都分别累加贡献。被 watch 但未连接到目标的参数返回同 shape 的零梯度，`has_grad=false`；有计算路径而数值导数为零时，`has_grad=true`。

`grad` 只接受本次 watch 的同一 Tensor 身份，并返回独立、连续的梯度快照。修改快照不会修改图中的梯度，`close` 后快照仍可用。每次记录有自己的梯度表，不向参数上的全局状态累积，也不需要 `zero_grad`。

## 已实现的反向规则

G 为上游梯度；所有结果保持对应输入的 dtype 和逻辑 shape。

| 前向算子 | VJP |
|---|---|
| `A + B` | 按各输入实际 shape 对广播轴归约 G |
| `A.matmul(B)` | `G.matmul(B.transpose())`；`A.transpose().matmul(G)` |
| `X.add_bias(b)` | G；沿行求和 |
| `X.sigmoid()` | `G * Y * (1-Y)`，保存输出 Y |
| `X.softmax()` | 每行 `Y * (G - sum(G*Y))`，保存输出 Y |
| `X.cross_entropy_tensor(labels)` | `seed * (softmax(X)-one_hot(labels))/rows` |
| `X.sum()` / `X.mean()` | 广播 seed；mean 再除以元素数 |
| `X.sum_rows()` | 向各行复制 G |
| `X.transpose()` | 逆轴置换 |
| `reshape` / `assert_shape` / `clone` | 按逻辑顺序恢复输入 shape |
| `X.slice_rows(start,count)` | scatter 到对应行 |
| `X.gather_rows(indices)` | scatter-add，重复索引累加 |

表中的逐元素乘法、减法是数学表示，不代表额外新增源码运算符。VJP 数值实现通过后端的 `MLG_TENSOR_VJP` 调用：input 0 是求导的输入，input 1 是另一个输入或保存的输出，input 2 是上游梯度；`integers` 选择前向算子和输入边。交叉熵从保存并校验版本的 logits 和标签快照重算稳定 softmax。

梯度加法复用后端 ADD，计算图不把矩阵内核拆成逐元素节点。后端仍不依赖 VM、GC 或 Mulang 对象。

## 生命周期与原地修改

记录经历 `Recording -> Ready -> Backward -> Done`，失败进入 `Failed`，显式释放进入 `Closed`。

- 回调返回时，Tape 的 watch 能力立即失效，并解除对图的引用。
- 禁止嵌套 record、在 record 内 backward、在 record 内读取另一个 Recording 的梯度。
- backward 只允许一次。反向先标记目标可达路径，检查 watch 输入和可达 saved Tensor 的 storage version，再计算梯度。
- 反向成功后立即释放节点、常量输入、中间激活和中间梯度，仅保留目标、watch 输入及最终梯度。
- 反向失败不发布部分梯度，释放图引用，不允许在同一 Recording 重试。
- `close` 幂等，可提前放弃图，也可在成功后释放保留梯度；`value` 已是普通 Tensor，仍由 Recording 的字段持有。
- 没有引用的 Recording 及图由 GC 回收，不要求应用必须 close 才能避免泄漏。

活跃记录期间，禁止修改已经登记的 storage，包括通过普通 alias、view、stop_gradient 别名或可写 extern 写入。记录返回后允许修改，但 backward 检测到版本变化会失败。未 watch 的常量输入也可能用于计算参数梯度，其版本同样需要保存和检查。

优化器更新在 backward 成功后执行，当前复用已有 `sgd_step`。MNIST 四组梯度先由一次 backward 计算完成，再执行四次更新。单个 SGD 更新保留先验证后提交的契约，不承诺整组参数更新是一个可回滚事务。

## VM、GC 与任务边界

opcode 63 `AUTODIFF dst, mode, first, second` 的指令体为四个小端 u16，总长 9 字节。mode 为 0=record、1=watch、2=backward、3=backward_with、4=grad、5=has_grad、6=close、7=stop_gradient；单参数操作忽略 second。含该指令的镜像使用 MLBC 1.2，旧指令保持原编码，镜像缓存版本同步更新。

record 在当前 VM 调用栈上建立回调帧，续接信息随帧扫描，正常返回时生成 Recording。任务栈上的 `AdContext` 绑定到该任务的 mutator，活跃图通过 ScopedRoots 保活；没有隐式 thread-local Tape。错误、取消和栈展开都销毁记录上下文。

AdGraph、AdScope、AdValue 和 AdNode 都是 GC 对象，固定 HeapRef 槽参加移动复制、扫描和写屏障。身份查找使用稳定 identity。Tensor 数值及梯度仍在 GC 记账的 TensorStorage 中；节点索引快照的宿主容量计入对象大小，弱登记的保守开销也计入图元数据预算。

默认每图最多 100000 个节点、32 MiB 元数据，可通过 `MULANG_AD_MAX_NODES` 和 `MULANG_AD_MAX_BYTES` 收紧限制；超限明确失败。GC 的总容量规则仍然约束 Tensor 数据。任务的弱登记另有数量上限，记录开始时清理失效条目。

图只属于创建它的任务。已有任务复制入口拒绝 Tape/Recording，也拒绝仍属于活跃或待反向图的 Tensor storage。弱生命周期登记不会保活已遗弃的图；成功、关闭或 GC 回收后允许普通复制。显式断开再 clone 的独立 Tensor 可按原任务规则传输。不同任务可以各自独立建图和训练。

## 验证与后续范围

测试包括：

- 独立后端逐项以 F32/F64 中心有限差分检查 VJP，包括广播、显式 seed、转置、重复 gather、标量和空输入。
- 源码 API 的泛型 shape/dtype、函数值、部分应用、共享参数、断点、标签快照、错误状态、别名和任务隔离。
- 1/2/4 个 GC worker 下强制移动收集；反向分配失败不发布部分结果，循环图可回收，回调失败及任务取消正确清理。
- MNIST 四组参数及动量的两次更新与原手写反向实现逐项比较，并保留独立有限差分和合成数据学习检查。
- 编译器自举的两阶段字节码一致性，旧字节码加载及 Tensor/权重互操作回归。

首版不包含嵌套/持久图、高阶导数、任意标量源码变换、自定义 VJP 回调、GPU AD、分布式训练或参数树反射。后续可在现有数学规则和生命周期上增加函数式优化器、`value_and_grad`、JVP/VJP 函数变换；这些不影响当前普通函数组成的网络。
