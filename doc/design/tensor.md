> P1-06 已迁移为编译期 enum 常量；旧 enum case 类型/运行时 tag 不再适用。dtype() 返回 String，格式/ABI 变化需重建。

# MuLang 内建 Tensor：首版设计与实现

Tensor 是语言内建的、有 dtype 和固定 rank 的可变数值对象。它不是用 `Array` 包装出来的 record。本文确定首版 Host Tensor 的源码接口、类型规则、存储、view、泛型物化和运行时边界；低精度和常驻显存后续扩展；Host 一阶自动微分见 [自动微分](autodiff.md)。

## 1. 首版范围

首版实现 F32、F64、I64、BOOL；支持静态和动态维度、rank 0、空张量、连续无装箱存储、显式 get/set、Array 复制转换、transpose/reshape view、clone、GC 和任务复制。为 MNIST 全连接网络补充的 CPU 数值及行操作见第 6.1 节；初始化与广播加法见第 6.2 节；PyTorch 权重字典见第 6.3 节。Host F32/F64 还支持可微 sum/mean、rank 0 交叉熵损失及显式记录作用域的一阶反向微分。其它算术、一般切片、低精度编码、设备内存和任意对象序列化仍后置。

Tensor 的布局、初始化和数值内核现已拆入独立的 libmulang_tensor.so，通过版本化 C ABI 动态链接；VM 保留 GC 对象、标量装箱、方法与任务适配。独立构建、ABI、内存借用及后续 GPU device hint 的边界见 [Tensor 后端](../../tensor/README.md)。当前存储仍为 Host Tensor，矩阵乘法和卷积 GEMM 可通过 MUSA/muBLAS 同步卸载到 GPU。

```mulang
from std.tensor import F32, zeros, reshape;

val a : Tensor[F32, 2, 3] = zeros[F32, 2, 3]();
a.set(1, 2, 42.0f);
print(a.get(1, 2));
val b : Tensor[F32, 3, 2] = a.transpose();
val c : Tensor[F32, 6] = reshape[F32, 6](a);
```

Tensor 是保留的内建类型名，不能用 type、record、data、enum 或 trait 重新声明，不能 `implement Tensor`，不能按字段访问或 match，也不提供下标语法。record 字段、Array 元素和函数签名可以持有 Tensor。

## 2. dtype 与标量

`std.tensor` 声明编译期常量 enum，成员身份遵循 [data_types.md](data_types.md) 的 enum 规则：

```mulang
enum DType = F32 | F64 | I64 | BOOL;
```

| dtype 常量 | 存储 | get 返回 / set 接受 | 初始零值 |
|---|---|---|---|
| F32 | 32 bit 浮点 | Float | 0.0f |
| F64 | 64 bit 浮点 | Double | 0.0 |
| I64 | 64 bit 有符号整数 | Int | 0 |
| BOOL | 每元素 1 字节，0 或 1 | Bool | false |

DType 域本身、语言标量或其它 enum 的成员不能指定 Tensor 存储格式。常量位置写 F32；F32()、Tensor[F32(),2]、Tensor[DType,2] 均非法。

`t.dtype()` 返回规范 String（如 "F32"）。checker 通过常量所属域及声明身份确认 dtype，运行时通过当前 String 描述 ABI 选择 DTypeInfo，不创建 enum 对象；旧 Record dtype tag 拒绝并要求重建。

set 和 full 要求规范标量类型完全相同；F32 不接受 Double 或 Int 的隐式转换：

```mulang
a.set(0, 0, 1.5f);
a.set(0, 0, cvtFloat(1.5));
# a.set(0, 0, 1.5);  # 编译错误
```

当前存储是进程内表示，不是持久化或外部 ABI。首版不暴露原始数据指针，也不把 Tensor 编组到 external native module。


泛型 dtype 参数显式写作 D:DType，有限范围写 D:F32|F64；后者是常量集合约束，不是运行时 Union。不能把 dtype 常量用作值类型、构造器或语言标量别名。dtype() 返回规范 String（如 "F32"），详见 [常量泛型](constant_generics.md)。

## 3. shape 与类型兼容

`Tensor[D, Dims...]` 的第一项是 dtype 常量，其余项是非负 Int 常量或 `_`。rank 是维度项数，因此 `Tensor[F32]` 是有一个元素的 rank 0 Tensor；`Tensor[F32, 0, 3]` 的元素数是零。

`_` 在 Tensor 维度位置表示独立的 DynDim，不是 Unknown type ID，也不是可匹配任意类型的类型孔。维度常量、实际元素总数、字节数、stride 都必须能在相应的 Int / size_t 表示中容纳；溢出报错。构造时始终检查负维度和乘法溢出。

兼容关系有方向：

- dtype 必须相同，rank 必须相同。
- 静态相等维度可赋值；静态维度可放宽为目标的 `_`。
- 动态维度不能隐式当作静态维度；需要 assert_shape。
- 不同静态维度不兼容。
- 放宽只作用于直接的 Tensor 值，不穿透 Array、record 泛型参数或函数类型；这些组合继续不变。

```mulang
from std.tensor import F32, zeros, assert_shape;
val fixed = zeros[F32, 2, 3]();
val dynamic : Tensor[F32, _, _] = fixed;
val checked : Tensor[F32, 2, 3] = assert_shape[F32, 2, 3](dynamic);
```

这替代早期草案中“任一维为 `_` 都兼容”的对称规则。对称规则会使动态 shape 绕过检查进入静态 shape 接口。

## 4. 构造及 shape 检查

从 std.tensor 导入的下列函数是编译器 intrinsic。checker 按类型实参生成签名，不以源码占位声明的参数列表作为最终签名。它们仍遵循模块导入、别名、函数值和普通调用规则。

| 调用 | 结果 / 行为 |
|---|---|
| zeros[D, Dims...]() | 全零 Tensor |
| ones[D, Dims...]() | 全一 Tensor，BOOL 为 true |
| full[D, Dims...](value) | 用规范标量填充 |
| from_array[D, Dims...](values) | 从规范标量的 Array 复制；长度必须等于元素数 |
| reshape[D, Dims...](tensor) | 同 dtype、元素数相同、连续时建立共享 view |
| assert_shape[D, Dims...](tensor) | 核对实际 shape 后建立共享 view；不要求连续 |

目标包含任何 `_` 时，必须增加**最后一个位置实参**，类型为 `Array[Int]`，给出完整的目标 shape；数组长度必须等于 rank，而且已指定的静态维度也必须一致：

```mulang
from std.tensor import F32, I64, zeros, full, from_array, reshape;
val a = zeros[F32, _, 3]([2, 3]);
val b = full[I64, _, 2](7, [3, 2]);
val c = from_array[I64, _]([1, 2, 3], [3]);
val d = reshape[F32, _, 2](a, [3, 2]);
```

静态目标不接受额外的运行时 shape 实参。rank 0 使用空调用；动态 rank 不提供。负维度、runtime shape 长度错误、固定维度不符、Array 长度不符、reshape 元素数错误和非连续 reshape 都产生运行时错误。

构造器可以作为函数值：`val make = zeros[F32, 2, 3]; val a = make();`。full 等带参数的构造器也保留普通部分应用语义。

## 5. 泛型、维度包与物化

dtype 参数必须显式声明 D:DType 或 D:F32|F64 等有限子集。实例必须为 std.tensor.DType 的成员，不能从任意类型参数或运行时字符串推断 dtype。

```mulang
from std.tensor import F32, zeros;
def make[D:DType, Shape : Int...]() : Tensor[D, Shape...] {
    return zeros[D, Shape...]();
}
def copy[D, Shape : Int...](value : Tensor[D, Shape...]) : Tensor[D, Shape...] {
    return value.clone();
}
val a = make[F32, 2, 3]();
val b = copy(a);
```

含有 Tensor 签名或 Tensor intrinsic 的泛型函数按需特化：

1. 显式实参或 Tensor 输入推导出 dtype、整数维度和尾部维度包。
2. 在声明处的词法环境中复制正文，替换类型注解及显式泛型实参；维度包可以展开为零项或多项。
3. 对具体实例重新检查正文和返回类型，复用相同类型实参的实例。
4. codegen 从具体 Tensor 类型物化 dtype 单例和 shape 描述，不依赖擦除后不可见的类型参数。

构造本身没有可供推导的 Tensor 输入时，需显式提供类型实参。Tensor 泛型函数必须显式声明返回类型；这不承诺补齐其它泛型函数已有的正文检查和返回推导缺口。特化有 256 个实例的编译期上限，防止无界多态递归耗尽编译器。

含动态维度的 Tensor 函数也可转发 `_`。动态构造的形状仍须显式传入，例如 `make[F32, _]([3])` 的正文调用 `zeros[D, N](shape)`。`_` 不因此成为一般 record 的 Int 常量实参。

Int 常量参数在具体实例正文中物化为 Int；支持有界、无副作用的整数表达式及除零/溢出检查，不执行任意用户函数。普通名义 record 的尾部 Int 包方法绑定已修正：空包、单项和多项使用同一 parameter_scope 规则。

### 5.1 泛型部分应用的延迟推导

泛型函数值及部分应用可以暂时保留尚未确定的类型、维度或尾部维度包，由后续调用实参、管道输入或具体的函数类型注解继续推导。普通类型泛型和 Tensor 模板共用该过程。例如：

```mulang
from std.tensor import F32, ones, sigmoid;
def dot[D,M:Int,N:Int,K:Int](a:Tensor[D,M,K],b:Tensor[D,K,N]):Tensor[D,M,N] {
    return a.matmul(b);
}
val weights=ones[F32,2,3]();
val input=ones[F32,3,1]();
val output:Tensor[F32,2,1]=input |> dot(weights) |> sigmoid;
val layer=dot(weights);
val second:Tensor[F32,2,1]=layer(input);
```

`dot(weights)` 先确定 D、M、K，保留 N；后续 input 补出 N=1。每个泛型函数出现位置拥有独立的推导会话，保存的部分应用及其别名共享该会话。已绑定的实参仍按原 AST 求值、保存，保持原来的求值顺序和一次捕获语义，不在每次使用时重新计算。

保存的函数值是单态的：同一 layer 的所有调用须满足同一最终函数类型，不自动产生 let 多态或高阶多态。若希望一个已绑定的 matmul 接受不同列数，可以显式声明动态列维度，例如 `val layer:Tensor[F32,3,_]->Tensor[F32,2,_]=weights.matmul;`；此时结果列维度也保持动态。

checker 用独立的 Deferred 槽表示待解类型，不能当作 Unknown 放过检查。完成方法正文验证后统一求解剩余约束；仍无法确定的实参报错。Tensor 模板只在实参确定后物化并检查正文，进入 codegen 前必须消除所有待解槽。互相矛盾的 dtype、rank、静态维度和函数类型均拒绝。这个过程不增加 VM 指令或运行期泛型描述。

求解后的表达式和绑定归一到规范类型 ID，保留返回函数的物理调用边界，比较函数类型时按柯里化语义判断等价，避免影响基础数值运算、名义泛型和 trait 转换。

zeros 等 Tensor intrinsic 构造器仍须显式写类型实参；不根据普通数值参数自动产生静态维度，也不改变动态构造需要完整 shape 数组的规则。

## 6. 方法与 view

| 方法 | 签名 / 结果 |
|---|---|
| get(i, j, ...) | rank 个 Int 索引，返回规范标量 |
| set(i, j, ..., value) | rank 个 Int 索引和规范标量，返回 Unit |
| rank() / size() | Int，分别为 rank 和逻辑元素数 |
| shape() | Array[Int]，复制实际维度 |
| dtype() | DType case 单例 |
| transpose() | 反转所有轴顺序的共享 view；结果静态维度同步反转 |
| clone() | 保持 dtype 和 shape，按逻辑次序生成独立、连续副本 |
| to_array() | 按逻辑行主序复制为规范标量的 Array |

get/set 的签名由 dtype 与 rank 生成；过多参数或索引/值类型错误在编译时拒绝。它们和其它函数一样允许部分应用，因此少传参数得到剩余函数；需要标量或 Unit 的位置会检查最终结果类型。rank 0 调用 `get()` / `set(value)`。

索引必须非负且逐轴小于实际维度。越界错误包含 dtype、实际 shape、越界索引及轴；不进行静默截断。

布局采用逻辑行主序，strides 以元素为单位。transpose 反转 dims/strides，reshape 要求连续且元素数不变；两者共享 storage。对非连续 view，可先 clone 再 reshape。不提供负 stride、广播 stride、一般 slice 或隐式部分索引；有限的 rank 2 行接口如下。

Tensor 使用引用语义；赋值产生别名。`==` / `!=` 比较 Tensor view 对象身份，不比较元素或 storage 身份。不同 view 可以共享 storage 而比较不等。shape()/to_array() 返回独立 Array。打印显示 dtype、shape 及最多八个逻辑元素。

### 6.1 CPU 数值及行操作

以下接口作为普通 Tensor native 方法调用，保留函数值和部分应用语义。`std.tensor` 另外导出泛型函数 `matmul(left, right)` 和 `sigmoid(value)`，转发到相应方法；`linear(weights,bias,inputs)` 提供输入在最后的全连接函数，便于管道组合。`argmax(value)` 是具有完整类型声明的泛型 extern 函数，不通过 Tensor 方法特判生成签名。嵌套泛型调用及重复检查已物化调用时，checker 可按编译器生成的私有名称找到同一特化签名。

矩阵、激活、损失和初始化仅接受相同 dtype 的 F32 / F64，不隐式提升。内部使用 Double 累加并按目标 dtype 写回；学习率、动量、均匀分布边界及交叉熵结果使用 Double，F32 输入也一样。Tensor 输出为独立、连续存储，仅下表明确说明的接口会修改或共享已有 storage。输入可以是 transpose、行 view 等非连续布局。

| 方法 | 输入 / 结果及检查 |
|---|---|
| matmul(other) | rank 2 矩阵乘法；`Tensor[D,M,K1]` 与 `Tensor[D,K2,N]` 返回 `Tensor[D,M,N]`；已知静态内维不相等时编译报错，动态内维由运行时检查 |
| add_bias(bias) | rank 2 加 rank 1，向每行加同一列偏置；实际列数等于 bias 长度，保持接收者类型 |
| sigmoid() | 任意 rank，逐元素稳定 Sigmoid，保持类型 |
| sigmoid_backward(upstream) | 接收者为 Sigmoid 输出；返回 `upstream * self * (1-self)`，实际 shape 相等 |
| sum_rows() | rank 2 沿行求和；`Tensor[D,M,N]` 返回 `Tensor[D,N]` |
| softmax() | rank 2 逐行最大值平移，保持类型；类别数大于零，logits 必须有限 |
| cross_entropy(labels) | rank 2 logits 和 `Array[Int]`，返回批次平均交叉熵；使用 log-sum-exp |
| softmax_gradient(labels) | 返回平均交叉熵对 logits 的梯度 `(softmax - one_hot) / rows`，保持类型 |
| correct_count(labels) | 返回 Int，按每行最大 logit 分类；相同最大值选择首个类别 |
| sgd_step(gradient, velocity, rate, momentum) | 原地修改参数接收者和 velocity；`v = momentum*v + gradient; w -= rate*v`，返回 Unit |
| fill_uniform(seed, low, high) | 任意 rank，原地均匀填充，返回 Unit；Park–Miller 48271 / 2147483647，seed 为 1..2147483646，Double 边界有限且 low ≤ high |
| fill_normal(seed, mean, deviation) | 任意 rank，原地正态填充，返回 Unit；mean / deviation 为有限 Double，deviation ≥ 0；Box–Muller 变换，失败不部分写入 |
| slice_rows(start, count) | 四种 dtype，rank 2，共享 storage 的连续行范围 view；返回 `Tensor[D,_,N]`，支持合法的零行范围 |
| gather_rows(indices) | 四种 dtype，rank 2，按 `Array[Int]` 的顺序复制行；允许重复和空索引，返回独立的 `Tensor[D,_,N]` |
| set_row(row, values) | 四种 dtype，rank 2，用规范标量 Array 写一整行，返回 Unit；长度必须等于实际列数 |

matmul 的方法值和泛型函数都通过延迟推导保留两侧的外维，transpose、sigmoid 等继续传递已有 shape。某个外维原本为 `_`，结果的对应维度也为 `_`；不能从期望结果类型反推一个未经检查的静态维度。内维任一侧为动态时保留运行时检查；静态到动态的放宽规则不变。偏置宽度、逐元素梯度 shape 和 SGD buffer shape 继续在运行时检查，不在本轮扩展成一般 shape 算术或依赖类型。

带 labels 的接口要求非空批次、非空类别，每行恰好一个合法标签；softmax 允许零行但不允许零类别。SGD 的三个 buffer 必须有相同实际 shape 和各自独立的 storage，即使是不重叠的共享 view 也拒绝。rate 必须有限且大于零，momentum 有限且在 `[0,1)`；先在临时缓冲区验证完整更新的有限性和 F32 可表示性，再提交两个 buffer，避免错误造成部分修改。set_row 也在写入前验证整行。

fill_uniform、fill_normal、set_row 和 sgd_step 每次成功分别递增所修改 storage 的 version；slice_rows 不修改 version，别名看到相同数据。随机填充重复使用相同 seed 会生成相同序列，调用之间不维护全局随机状态。浮点计算遵循相应格式的舍入；均匀值写回 F32 时可能舍入到边界。

独立后端在计算期间按逻辑顺序读取输入，在需要时建立 Host 快照，返回自有的连续结果。VM 通过 Handle 保活接收者，计算期间遵循 native 临界区和 GC 协议；调用返回后不保存 borrowed 数据地址，再把结果复制到 GC 管理的 storage。不新增算子 opcode；数值实现使用独立 Tensor C ABI，extern 桥接同步借用描述符，区分只读参数与显式可写参数。

`linear(weights,bias,inputs)` 使用权重 `[I,O]`、偏置 `[O]` 和输入 `[B,I]`，返回 `[B,O]`，计算为 `matmul(inputs,weights) + bias`，保留精确静态维度和部分应用。它是普通函数，网络可继续写成 `inputs |> linear(w1,b1) |> sigmoid |> linear(w2,b2)`。

`argmax` 在 `std.tensor` 中声明为：

```mulang
export extern def argmax[D : F32 | F64 | I64, Shape : Int...](value : Tensor[D, Shape...]) : Int;
```

dtype 上界、Tensor 参数、shape 包和 Int 返回类型由通用声明规则检查，checker / codegen 不按 argmax 的名字分支。泛型 extern 在类型实参确定后物化成具体外部函数声明；普通调用、导入别名、函数值及管道共用同一检查过程。argmax 通过 `std.tensor` 原生模块转发到独立后端，经通用 extern ABI 在调用期间借用只读 Host Tensor 描述符，不传 VM 对象或允许保留指针。

extern ABI 保留原有 Unit/Bool/Int/Double/String 的值布局，参数 tag 6 `MLG_EXT_TENSOR` 只读，tag 7 `MLG_EXT_MUT_TENSOR` 对应声明中显式的 `var` Tensor 参数，二者载荷均为借用的 `MLGTensorView*`。Tensor 参数在 NativeScope 内使用，描述符、shape、stride 和数据指针都不能保留到返回之后；当前不支持 Tensor 返回值。可写原生函数必须在写入前完成验证和暂存，失败不修改数据；成功后 VM 对每个不同的可写 storage 恰好增加一次 version。新增原生模块和独立后端通过同一描述符衔接，不把 ObjPtr 暴露给外部库。

`argmax(value)` 支持任意非空 rank，可直接用于管道，例如 `logits |> argmax`，返回沿逻辑行主序的全局索引。比较遵循 [PyTorch 全局 argmax](https://docs.pytorch.org/docs/stable/generated/torch.argmax.html) 的首个最大值规则；Mulang 返回语言 Int，rank 0 返回 0，当前不提供 dim / keepdim 参数。I64 直接做整数比较，不先转换为 Double。浮点中出现 NaN 时选择第一个 NaN，与 [PyTorch 的归约比较器](https://github.com/pytorch/pytorch/blob/main/aten/src/ATen/native/SharedReduceOps.h) 一致；无穷值按通常大小比较。该操作直接读取底层存储，不装箱复制整个输入，不修改数据或 version。BOOL 由声明中的上界在编译期拒绝，空 Tensor 由内核在运行期拒绝。单张分类直接对 logits 求 argmax，避免 Softmax 舍入把略有差别的分数变成相同概率。

### 6.2 函数式初始化与广播加法

初始化保持普通函数接口，网络继续使用 `|>` / `>>` 组合。参考 PyTorch 的 [randn](https://docs.pytorch.org/docs/stable/generated/torch.randn.html)、[Xavier 初始化](https://docs.pytorch.org/docs/stable/nn.init.html)及 [add](https://docs.pytorch.org/docs/stable/generated/torch.add.html) 的数值定义；Mulang 显式传递 seed，不引入全局 RNG 或 dtype 自动提升。

```mulang
from std.tensor import F64, zeros, rand, randn, xavier_uniform, normal;
val weights = xavier_uniform[F64, 784, 256](42);
val bias = zeros[F64, 256]();
val noise = randn[F64, _, 256](42, [64, 256]);
val uniform_values = rand[F64, 2, 3](42);
val initialized = zeros[F64, 2, 3]() |> normal(42, 0.0, 0.1);
val shifted : Tensor[F64, 64, 256] = zeros[F64, 64, 784]().matmul(weights) + bias;
```

`rand[D,Shape...](seed)` 和 `randn[D,Shape...](seed)` 创建独立连续 Tensor，分别为均匀分布和标准正态分布。均匀分布在舍入前位于 `(0,1)`，F32 写回可能舍入到 1。`xavier_uniform[D,I,O](seed)` 为 rank 2 权重自动计算 `sqrt(6/(I+O))` 上下界，两个实际维度必须大于零。三种构造器只接受 F32/F64，seed 范围为 1..2147483646；动态维度时，完整 shape 数组放在最后，与 zeros 相同。构造结果的初始 version 为 0；重复 seed 得到数值相同、storage 独立的结果，不承诺与 PyTorch 的 RNG 序列相同。

`uniform(seed,low,high,value)` / `normal(seed,mean,deviation,value)` 原地填充 value 并返回同一个 Tensor，保留完整静态类型，可部分应用后用于管道。直接使用 `fill_uniform` / `fill_normal` 则返回 Unit。正态填充先生成并验证完整结果，溢出或非法参数不会修改数据或 version；空张量也校验参数。

多次初始化可通过 `std.random` 和 `std.tensor.init` 共享显式随机流，无需在调用方计算后续 seed：

```mulang
import std.random as random;
import std.tensor.init as init;
from std.tensor import F64, zeros;
val stream = random.generator(42);
val first = zeros[F64, 784, 256]() |> init.xavier_uniform(stream);
val second = zeros[F64, 256, 10]() |> init.xavier_uniform(stream);
val order = random.randperm(random.generator(42), 100);
```

`std.tensor.init.uniform(stream,low,high,value)`、`normal(stream,mean,deviation,value)`、`xavier_uniform(stream,value)` 保留 value 的完整类型并返回同一 Tensor，成功填充后自动推进流；空 Tensor 不消耗随机数，正态分布每对元素消耗两个随机数，奇数个元素也消耗完整一对。Xavier 仅支持实际维度均大于零的 rank 2 Tensor。所有参数和 storage 检查继续由填充接口负责。

`std.random.generator(seed)` 校验 seed 并创建独立流，`advance(stream,count)` 以对数复杂度跳过非负次数，`below(stream,bound)` 消耗一次递推并按正整数 bound 取模；`shuffle(stream,array)` 原地 Fisher–Yates 洗牌，`randperm(stream,count)` 返回独立的 `0..count-1` 排列。后两者消耗 `max(count-1,0)` 次递推。模选取规则保持 MNIST 原有训练顺序，不承诺对任意 bound 精确无偏。生成器状态显式传递，不维护全局随机状态；跨轮复用同一流即可复现连续洗牌。

`a + b` 对同 dtype 的 F32、F64、I64 Tensor 返回独立连续 Tensor。BOOL、普通标量混加及 dtype 混合在编译时拒绝。广播从尾轴对齐：缺失轴视为 1，每对维度须相等或其中一个为 1，结果取非 1 的维度；因此 0 与 1 广播得到 0。rank 0、空张量和非连续输入都受支持。已知维度冲突在编译时拒绝，动态维度由后端验证；输出保留可证明的静态维度，其余为 `_`。I64 全精度相加，溢出按二进制补码回绕。

`var a = ...; a += b;` 等价于重新绑定 `a = a + b`，不会修改旧 a 的 storage 或其别名。加法沿用 native 方法调用，无新增 opcode。其它 Tensor 算术暂未提供。

### 6.3 PyTorch 权重字典

接口遵循 PyTorch 的 [state_dict 保存与加载流程](https://docs.pytorch.org/tutorials/beginner/saving_loading_models.html)，保留 Mulang 的函数组合方式：

```mulang
import std.tensor as tensor;
val parameters = [tensor.parameter("layer.weight", weights), tensor.parameter("layer.bias", bias)];
val state = tensor.state_dict(parameters);
tensor.save(state, "weights.pt");
tensor.load_state_dict(parameters, tensor.load("weights.pt"));
```

`parameter(name,value)` 接受任意 rank 和四种 dtype，保活 Tensor 及非连续 view。`state_dict` 是浅引用：保存之前对参数的更新会反映在输出中。`load` 读取标准 PyTorch ZIP checkpoint，返回具名权重字典；`save` 输出可由 `torch.load(...,weights_only=True)` 直接读取的文件，不依赖 Python 运行时。加载态的数据由普通 GC 对象持有，无原生长期句柄；读取函数和 Tensor 引用遵循正常闭包/GC 规则。

`load_state_dict` 默认严格匹配名字与 shape，拒绝重复、缺失或额外键，先验证整组参数再写入。F32/F64 之间可以转换；I64/BOOL 要求相同 dtype。写回保留已有 Tensor、storage 和别名，适合模型及优化器持有的参数引用。实现经通用 `extern def` 声明接入，复制函数显式标记可写 Tensor；checker 不按保存、加载或复制函数名分支。

`load_bg(path)` 在原生工作线程读取并解析同格式 checkpoint，立即返回当前线程拥有的任务句柄。`load_poll(job)` 非阻塞返回 0 加载中、1 就绪、2 失败；`load_error(job)` 提供失败信息。就绪后用 `load_result(job)` 领取相同的 `StateDict` 并消费句柄，或用幂等的 `load_release(job)` 放弃任务，释放调用不等待文件 I/O。工作线程只持有路径和原生字节，不访问 VM 堆或设备句柄；领取结果、参数绑定和设备上传仍在调用线程执行。未完成的废弃任务在完成后回收，线程退出时等待剩余工作线程结束，以避免模块卸载后继续执行。

支持 pickle 协议 2–5 中的普通密集 Tensor/OrderedDict 权重字典，保留 dtype、shape 和同 dtype 的精确位值；文件中的 offset、stride、广播 view 与大小端存储在读取时物化。保存各条目为 CPU 上的独立连续 Tensor，不保留 storage 共享、requires_grad、Python 属性、模块 `_metadata`、模型或优化器对象。未知 pickle 全局函数、稀疏/量化和其它 dtype 会报错，不执行 Python 代码。限制及 C ABI 见 [Tensor 后端](../../tensor/README.md#pytorch-checkpoint)。

MNIST 的模型层只定义 `fc1.weight` / `fc1.bias` / `fc2.weight` / `fc2.bias` 及转置绑定，文件格式完全由公共库处理；PyTorch `Linear` 的 `[O,I]` 文件布局通过 view 对接模型内部的 `[I,O]`。

## 7. 对象、GC 与任务

对象分为两层：

- TensorObj：一个 storage 引用、dims、strides 和元素 offset。
- TensorStorageObj：dtype、dtype case 单例引用、元素数、version，以及紧随对象的无装箱数值字节。

Host Tensor 的数值区现在由堆外 `TensorBuffer` 管理；`TensorStorageObj` 只是小描述符，持有 dtype、元素个数、版本和共享 buffer。GC 扫描 storage 和 dtype 单例槽，搬动时复制描述符并共享 buffer，不再复制或搬动数值字节；`heap_size()` 只计算描述符，数据不进入 GC 预算。

`clone` 仍通过 Tensor 后端显式复制数据；普通 view 共享 buffer。大型权重、checkpoint 和 GPU/resident 资源按[堆外存储与跨任务资源能力](off_heap_memory.md)继续迁移到独立资源预算、owner/rights 和同步协议；当前还没有正式的 ResourceHandle/finalizer 记账。设备内存/外部 buffer 仍需要 ExternalResourceTable 和同步协议。

set 只改数值字节并递增共享 storage 的 version；所有 view 看到同一版本。clone 建立新 storage。数值区无需对象写屏障，GC 引用槽遵循现有 Heap 的分配与屏障规则。原生方法在分配前复制必要的标量/元数据，并通过 Handle / ScopedRoots 保活移动对象。

任务初始值复制遇到普通 Tensor 时物化连续副本，复制数据而不共享 storage。现有 `std.task.spawn` 保留 Int 接口；`spawn_value[T](entry, initial)` 暴露同一任务指令的类型化入口，目前运行时支持标量和 Host Tensor 初始值，其它聚合值继续拒绝。大型模型/权重和 GPU/resident 资源不走这条深拷贝路径，而使用[资源能力](off_heap_memory.md)；任务结果、channel、自动微分图和设备内存传输不在本版范围。

## 8. 指令、方法分派与自举

增加 opcode 62 `NEW_TENSOR`，操作数为六个 u16：

```text
NEW_TENSOR dst, dtype_reg, shape_reg, expected_shape_reg, input_reg, mode
```

- dtype_reg 是具体 dtype case 单例，运行时验证其模块和描述身份。
- shape_reg 是实际 Array[Int]；expected_shape_reg 是静态描述，-1 表示该维动态。
- input_reg 是 full 的标量、from_array 的数组、reshape/assert_shape 的源 Tensor，或者 Unit。
- mode 分别为 0=zeros、1=ones、2=full、3=from_array、4=reshape、5=assert_shape、6=rand、7=randn、8=xavier_uniform；后三种的 input_reg 为 Int seed。
- 运行时先核对实际 shape 与静态描述，然后检查元素数、字节数和源对象约束。

get/set 和元数据方法走合成 Tensor TypeObj 的 native 方法表与 BIND_METHOD；不为每个方法添加新指令。Tensor native 方法保留部分应用所需的已绑定参数。

当前 binary-library stub 不保存泛型正文及私有词法依赖；导入 Tensor 模板时，stdlib cache 自动回退到源码编译，避免发布不完整的库。普通不含 Tensor 模板的缓存路径不变。

含 NEW_TENSOR 的镜像写为 MLBC 1.1；未使用新指令的程序和自举编译器继续写 1.0。当前 VM 支持两者，旧指令编码不变。loader 拒绝高于已支持版本的镜像；image cache 保存 minor 版本并提升自己的缓存版本，避免重新导出时丢失版本信息。

编译器源码不依赖运行期 Tensor，因此现有种子可以编译新的 parser/checker/codegen。更换种子前须完成编译器重复构建一致性、语言回归及 VM GC/任务测试。

## 9. 验收

语言测试独立注册为 Tau 的 tensor 组，覆盖：

- 四种规范标量、rank 0、空 Tensor、构造器函数值与部分应用。
- dtype、shape、rank、容器不变性、非法 dtype 和错误标量转换的负例。
- 动态 shape 描述检查、assert_shape、符号 dtype/维度包转发、实例正文检查。
- view 共享、clone 独立、逻辑行主序复制、非连续 reshape 拒绝。
- 边界/溢出错误，以及跨任务复制隔离。
- CPU 矩阵计算、激活及平均梯度、行 view / gather 副本、优化器部分应用，以及嵌套泛型算子调用。

C++ tensor-runtime 测试对 1/2/4 个 GC worker 使用分配压力，检查 storage/view/dtype 槽在移动 GC 后仍正确、所有存储位宽、错误路径和 clone 的连续物化。

C++ tensor-math 测试在相同 GC worker 配置下覆盖 F32/F64 内核、非连续输入、稳定激活和损失、平均梯度、优化器版本及错误路径。MNIST 示例另外对两层权重和偏置做有限差分验证，并检查合成数据学习及 `.pt` 权重往返；可选 PyTorch 测试验证真实文件双向互读、布局、dtype 转换和完整网络预测。

## 10. 后续扩展边界

- **低精度**：下一步加入 F16/BF16，再定义 FP8、FP6、FP4 的准确编码、舍入、NaN/Inf、饱和及 bit 顺序。TF32 是否作为存储格式另行决定。
- **块缩放**：MX 的 scale 格式、block 大小、独立缓冲区、单元素 set 和整块量化规则需随实现定版；不能沿用普通元素寻址而忽略 block 分组。
- **算子**：第 6.1 节的 CPU 接口已支持全连接网络，第 6.2 节补充广播加法；其它逐元素算术、更多归约及卷积继续扩展。不同 dtype 不隐式提升，显式转换 API 随对应格式增加。VM 不为每个算子新增 opcode。
- **GPU**：device 不进入静态类型；C ABI 支持 AUTO/CPU/GPU 执行 hint，并提供运行时环境探测。当前矩阵乘法和卷积 GEMM 通过 MUSA/muBLAS 同步卸载，descriptor 和结果仍为 Host 存储。常驻显存的 storage 资源表、记账、复制及异步 ABI 仍单独设计，不能把设备指针当成当前 Host descriptor。
- **自动微分**：已实现 Host F32/F64 一阶反向模式。TensorObj 不内嵌 grad/tape；任务内显式记录对象管理节点、版本检查及梯度，共享 view 按逻辑布局反传。可微损失、算子 VJP、GC 和任务边界见 [自动微分](autodiff.md)。

这些阶段不改变本版编译期 dtype 常量、shape 方向性、显式 get/set、view/clone 和任务隔离契约。并发、内存、GPU 的其它规则分别见 [concurrency.md](concurrency.md)、[runtime_memory.md](../runtime_memory.md)、[gpu.md](gpu.md)。

## 函数式 CPU 推理

黑白棋 AlphaZero 示例补充了 `conv2d`、`batch_norm_eval`、`relu`、`tanh`、`flatten`、`softmax`、`log_softmax`。它们是普通的 `std.tensor` 泛型函数，最后一个参数为输入 Tensor，可通过 `|>` 组合；不引入 `tensor.nn` 或新的 checker 名称特判。shape/dtype 约束来自函数声明，运行时继续验证动态维度。卷积返回动态空间维度，`flatten` 返回动态特征维度，需要固定形状时显式 `assert_shape`。

新增数值内核支持 F32/F64，卷积 GEMM 可卸载到 MUSA GPU，保留原 Tensor 与 view/version 规则；当前为前向推理接口，没有添加这些算子的 VJP，不能在记录作用域中对它们求导。具体布局、限制、独立 ABI 及 BLAS 可选加速见 [Tensor 后端](../../tensor/README.md#cpu-推理算子)，完整函数式网络、权重导入与 MCTS 见 [黑白棋](../../examples/mugame/README.md#alphazero-cpu-推理)。

运行环境可在创建 Tensor 前通过 `std.tensor.best_device()` / `gpu_device_count()` 探测。`Device` 是计算位置偏好，普通算子默认 AUTO，`matmul_on`、`linear_on`、`conv2d_on` 用输入在最后的函数接口显式指定 CPU 或 MUSA GPU。签名约束仍由普通泛型声明检查。设备动态探测、回退和主机存储边界见 [后端设备说明](../../tensor/README.md#设备探测与-musamublas)。

`empty[D,Shape...](shape)` 是通用运行时形状分配入口：总是接收完整形状，检查 rank 与所有静态维度，允许动态批次，并保留声明中的 dtype/shape；内容在填充前不作保证。它沿用 Tensor 构造指令和 VM 既有 shape 检查，以普通主机分配实现，不引入设备地址或 GPU 专用类型检查规则。
