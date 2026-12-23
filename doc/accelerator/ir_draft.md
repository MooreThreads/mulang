# Mulang 加速器 IR 设计草案

状态：设计草案。

文中的 IR 片段使用 Mulang 的示意语法：MCSIR 计算操作使用 `mc.*`，调度操作使用 `ms.*`，MGIR 和 MMIR 操作分别使用 `mg.*` 和 `mm.*`。这些示例不是最终语法，也不依赖 MLIR 方言名称。

为便于阅读，本文的 MSIR 示例使用展开式配置块。配置块中的 `axis` 表示要切分的逻辑轴，`tile_size` 表示每个 Tile 的大小，`tail_policy = predicate` 表示用谓词保护不能填满一个 Tile 的尾部元素。实际 parser 可以把这种写法规范化为等价的属性列表；示例优先展示每个参数的含义。

本文定义 Mulang GPU Compute 编译路径的 IR 分层。首个具体后端是 MUSA；后续可增加 PTX、CUDA、ROCm 或 NPU 后端。

本文聚焦计算型 GPU kernel，不涉及图形管线、shader stage、Vulkan 或 SPIR-V。

## 1. 目标与总体流程

Mulang 加速器 IR 的目标是：

- 让计算语义、GPU 执行模型和具体目标逐层分离；
- 让计算定义与调度计划可以独立变换和重放；
- `mc.*` 计算定义不引用调度计划；`ms.*` 通过显式句柄选择并变换计算对象；
- 让 IR 能承载验证、分析、代码生成和调优所需的信息；
- 允许扩展操作、Pass 和目标，同时保持共享核心稳定。

GPU 编译路径：

```text
Mulang AST
    ↓
MCSIR（.mcsir 文件：mc.* 计算 + ms.* 调度）
    ↓ GPU 后端选择
MGIR（GPU device kernel）
    ├── MUSA → MMIR → MUSA device codegen
    └── PTX/其他 GPU → direct codegen 或可选 target IR

KernelLaunchDescriptor → Mulang 主机端运行时
符合条件的高层子图 → target library/runtime call
NPU backend ← MCSIR
```

![alt text](images/arch.png)

## 2. 三层 IR

正式名称如下：

```text
第一层：MCSIR（Mulang Compute Schedule IR）
第二层：MGIR（Mulang GPU IR）
第三层：MMIR（Mulang MUSA IR）
```

这里的三层表示 MUSA GPU 编译路径。MMIR 专指 MUSA target IR；PTX、CUDA 等后端可以从 MGIR 直接生成代码，或按需定义自己的 target IR。NPU 后端从 MCSIR 分流，不经过 GPU 专用的 MGIR。

第一层 MCSIR 内含两类具有独立语义和作用域的表示：`mc.*` 定义计算，`ms.*` 定义编译时应用的设备无关调度程序。本文将 `ms.*` 这一部分称为 MSIR。计算定义可以独立验证和选择默认 lowering，不依赖某份调度程序；调度程序通过计算符号建立单向引用。二者定义在同一 MCSIR 模块中，并统一保存在同一个 `.mcsir` 文件中。计算与调度的分离通过职责、作用域和引用关系体现。

```text
MCSIR
├── mc.*   计算定义
└── ms.*   设备无关的调度计划（本文简称 MSIR）
```

IR 文本文件的后缀统一使用对应 IR 正式名称的小写形式：

| IR | 文件后缀 | 示例文件名 |
| --- | --- | --- |
| MCSIR | `.mcsir` | `vadd.mcsir`、`matmul.mcsir` |
| MGIR | `.mgir` | `vadd.mgir`、`matmul.mgir` |
| MMIR | `.mmir` | `vadd.mmir`、`matmul.mmir` |

`mc.*` 和 `ms.*` 是 MCSIR 文件内部的两类定义，共用 `.mcsir` 后缀。MSIR 在本文中仅指调度部分，不对应独立的 IR 文件格式。后续新增独立 IR 时，同样采用其正式名称的小写形式作为文件后缀。

### 2.1 第一层：MCSIR（Mulang Compute Schedule IR）

MCSIR 是设备无关的第一层，定义计算及其迭代组织。它回答：

> 要计算什么？迭代和数据访问如何组织？

MCSIR 可供 GPU、NPU、CPU 等后端共用，因此不包含 GPU 专属概念。`mc.*` 对象定义计算，`ms.*` 对象描述迭代变换计划。调度只改变执行组织，并必须符合计算操作声明的数值语义。

MCSIR 可以表达：

- 标量和向量类型；
- 张量形状；
- 动态维度；
- 逐元素计算；
- 归约；
- broadcast；
- transpose；
- matmul、卷积等结构化计算；
- 可供调度查询的迭代轴、轴类型、索引映射和读写区域；
- 与设备无关的调度变换，例如分块、循环重排和融合。

它不应直接表达：

- `threadIdx`、`blockIdx`；
- warp 或 wavefront；
- shared memory；
- MUSA/PTX intrinsic；
- 具体 kernel launch ABI；
- GPU block/thread 绑定和 GPU 专属内存层级。

#### 完整示例：向量加

此处的“向量加”指两个一维逻辑张量的逐元素加法。完整的 `vadd.mcsir` 文件同时包含计算定义和调度程序：

```text
mc.func @vadd(
    %A : tensor<?xf32>,
    %B : tensor<?xf32>
) -> tensor<?xf32> {
    %nA = mc.shape.dim %A, 0 : index
    %nB = mc.shape.dim %B, 0 : index
    mc.shape.assert_equal %nA, %nB

    %C = mc.elementwise_add %A, %B
        : (tensor<?xf32>, tensor<?xf32>) -> tensor<?xf32>
    mc.return %C : tensor<?xf32>
}

ms.schedule @vadd_tile for @vadd {
    %add = ms.result_producer @vadd, 0
        expect(mc.elementwise_add) : !ms.op
    %i = ms.axis %add, 0 : !ms.axis

    %tiled, %outer, %inner = ms.tile %add {
        axis = %i
        tile_size = 256
        tail_policy = predicate
    }
}
```

逐句解释：

- `mc.func @vadd(`：定义名为 `@vadd` 的 MCSIR 计算函数。
- `%A : tensor<?xf32>`：第一个参数是长度动态、元素为 `f32` 的一维逻辑 Tensor。
- `%B : tensor<?xf32>`：第二个参数具有相同的 Tensor 类型。
- `) -> tensor<?xf32>`：函数返回一个同样类型的逻辑 Tensor。
- `%nA = mc.shape.dim %A, 0 : index`：读取 `%A` 第 0 维的运行时长度。
- `%nB = mc.shape.dim %B, 0 : index`：读取 `%B` 第 0 维的运行时长度。
- `mc.shape.assert_equal %nA, %nB`：要求两个输入长度相等。
- `%C = mc.elementwise_add %A, %B`：定义逐元素加法，逻辑语义是 `C[i] = A[i] + B[i]`。
- 类型标注：说明两个输入和结果都是一维动态 `f32` Tensor。
- `mc.return %C`：返回逻辑结果 `%C`。
- `ms.schedule @vadd_tile for @vadd`：为 `@vadd` 创建名为 `@vadd_tile` 的编译时调度计划。
- `%add = ms.result_producer @vadd, 0`：找到第 0 个返回值的生产者，也就是 `mc.elementwise_add`。
- `expect(mc.elementwise_add) : !ms.op`：验证选择到的操作种类正确，并把它保存为调度句柄 `%add`。
- `%i = ms.axis %add, 0 : !ms.axis`：取得向量的第 0 个逻辑迭代轴，并保存为 `%i`。
- `%tiled, %outer, %inner = ms.tile %add`：把 `%add` 的迭代区域分块，返回新的操作句柄和外层、内层轴句柄。
- `axis = %i`：指定切分向量元素轴 `%i`。
- `tile_size = 256`：指定每个 Tile 最多包含 256 个元素。
- `tail_policy = predicate`：指定尾部 Tile 使用谓词保护越界元素。

`ms.schedule` 物化后的结构化循环可以写成下面的伪代码。它展示调度结果的循环结构，不表示最终的 GPU 线程代码：

```text
for outer in [0, ceildiv(N, 256)) {
    for inner in [0, 256) {
        i = outer * 256 + inner
        if i < N {
            C[i] = A[i] + B[i]
        }
    }
}
```

这里 `%outer` 对应第一个循环，`%inner` 对应第二个循环，`tail_policy = predicate` 对应 `if i < N`。因此，`ms.tile` 的作用就是把原来的逻辑轴 `i` 展开成“Tile 编号 + Tile 内位置”两层循环。伪代码中的 `C[i] = A[i] + B[i]` 是计算结果的逻辑产生和后续物化，不是当前 MSIR 中单独的写回指令；在后续 tensor 到 buffer 的 lowering 中，它才会变成具体的 `mg.store`。

这里的 `mc.func` 是计算定义：`tensor<?xf32>` 表示元素类型为 `f32`、长度在编译期未知的一维张量；`mc.shape.dim` 读取运行时长度；`mc.shape.assert_equal` 要求两个输入长度相等；`mc.elementwise_add` 表示逐元素计算 `C[i] = A[i] + B[i]`。这一层只描述计算含义，不指定物理缓冲区或线程布局。

下面的 `ms.schedule` 是计算定义的调度计划。`ms.result_producer` 找到返回值 `%C` 的生产者 `%add`；`ms.axis` 找到向量元素轴 `%i`。`%add` 和 `%i` 都是编译时调度句柄，不是运行时 Tensor 或整数。

```text
%tiled, %outer, %inner = ms.tile %add {
    axis = %i
    tile_size = 256
    tail_policy = predicate
}
```

这段 `ms.tile` 的逐项含义是：

- `axis = %i`：切分向量的元素轴；
- `tile_size = 256`：每个 Tile 最多处理 256 个元素；
- `%outer`：Tile 编号，例如第 0 个、第 1 个 Tile；
- `%inner`：Tile 内的元素位置，范围通常是 `0..255`；
- `tail_policy = predicate`：最后一个 Tile 不完整时，只计算合法元素。

因此它表达的索引关系是：

```text
i = outer * 256 + inner
valid = (i < N)
C[i] = A[i] + B[i]    if valid
```

`%tiled` 是分块后的计算区域，后续调度变换应继续使用它。调度器可以把 `tile_size` 改成 128 或 512，而 `mc.elementwise_add` 的计算定义不需要改变。

`mc.elementwise_add` 通过 `IterationInterface` 提供以下结构查询结果。接口使用相对操作数/结果编号，不依赖计算函数中的 SSA 名字：

```text
axes: [{id: 0, name: i, extent: dim(operand0, 0), kind: parallel}]
input_accesses: [
  {operand: 0, indexing_map: (i) -> (i)},
  {operand: 1, indexing_map: (i) -> (i)}
]
result_domains: [{result: 0, shape: (dim(operand0, 0))}]
result_accesses: [{result: 0, indexing_map: (i) -> (i)}]
shape_constraints: [dim(operand0, 0) == dim(operand1, 0)]
reductions: []
```

这段 `IterationInterface` 元数据的含义是：

- `axes`：该算子有一个逻辑轴 `i`，范围是第 0 个输入的长度；`parallel` 表示不同 `i` 之间没有归约依赖，可以被分块或并行化；
- `input_accesses`：读取第 0 个输入时使用 `A[i]`，读取第 1 个输入时使用 `B[i]`；
- `result_domains`：第 0 个结果的逻辑形状是输入长度 `N`；
- `result_accesses`：结果元素 `C[i]` 对应逻辑轴 `i`；
- `shape_constraints`：两个输入的第 0 维必须相等；
- `reductions`：为空，说明向量加没有归约轴。

这些信息让通用调度器能够理解算子的循环和访问关系，而不需要为 `mc.elementwise_add` 编写专门的分块逻辑。接口中的 `i` 是用于说明访问映射的逻辑轴名；同一文件内的 `ms.schedule` 通过 `%add` 和轴编号显式取得它的句柄。`tile_size = 256` 是调度程序选择的块大小。应用调度后的迭代组织满足 `i = outer * 256 + inner`，并在尾块保护 `i < dim(A, 0)`。它不指定 GPU block/thread 映射。修改块大小只需修改 `ms.schedule`，计算定义保持可复用。

#### 完整示例：矩阵乘

完整的 `matmul.mcsir` 文件：

```text
mc.func @matmul(
    %A : tensor<?x?xf32>,
    %B : tensor<?x?xf32>
) -> tensor<?x?xf32> {
    %M  = mc.shape.dim %A, 0 : index
    %KA = mc.shape.dim %A, 1 : index
    %KB = mc.shape.dim %B, 0 : index
    %N  = mc.shape.dim %B, 1 : index
    mc.shape.assert_equal %KA, %KB

    %C = mc.matmul %A, %B
        : (tensor<?x?xf32>, tensor<?x?xf32>) -> tensor<?x?xf32>
    mc.return %C : tensor<?x?xf32>
}

ms.schedule @matmul_tile for @matmul {
    %mm = ms.result_producer @matmul, 0
        expect(mc.matmul) : !ms.op
    %i = ms.axis %mm, 0 : !ms.axis
    %j = ms.axis %mm, 1 : !ms.axis
    %k = ms.axis %mm, 2 : !ms.axis

    %tiled, %io, %jo, %ko, %ii, %ji, %ki = ms.tile %mm {
        tile_axis %i {
            tile_size = 32
            outer = %io
            inner = %ii
        }
        tile_axis %j {
            tile_size = 32
            outer = %jo
            inner = %ji
        }
        tile_axis %k {
            tile_size = 16
            outer = %ko
            inner = %ki
        }
        tail_policy = predicate
    }

    %ordered = ms.reorder %tiled {
        loop_order = [%io, %jo, %ko, %ii, %ji, %ki]
    }
}
```

逐句解释：

- `mc.func @matmul(`：定义矩阵乘法计算函数。
- `%A : tensor<?x?xf32>`：输入 `%A` 是动态形状的二维 `f32` Tensor，逻辑形状为 `M×K`。
- `%B : tensor<?x?xf32>`：输入 `%B` 的逻辑形状为 `K×N`。
- `) -> tensor<?x?xf32>`：结果 `%C` 的逻辑形状为 `M×N`。
- `%M`、`%KA`、`%KB`、`%N`：分别读取 M、A 的 K、B 的 K 和 N 四个运行时维度。
- `mc.shape.assert_equal %KA, %KB`：检查矩阵乘法的归约维度相等。
- `%C = mc.matmul %A, %B`：定义矩阵乘法 `C[i,j] = Σk A[i,k] * B[k,j]`。
- `mc.return %C`：返回逻辑矩阵结果。
- `ms.schedule @matmul_tile for @matmul`：为矩阵乘法创建调度计划。
- `%mm = ms.result_producer @matmul, 0`：找到返回值 `%C` 的 `mc.matmul` 生产者。
- `expect(mc.matmul) : !ms.op`：验证选择到的操作是矩阵乘法，并产生 `%mm` 句柄。
- `%i = ms.axis %mm, 0`：取得输出行轴，对应 M 维。
- `%j = ms.axis %mm, 1`：取得输出列轴，对应 N 维。
- `%k = ms.axis %mm, 2`：取得归约轴，对应 K 维。
- `%tiled = ms.tile %mm`：对三个逻辑轴执行分块。
- `tile_axis %i`：把 M 维按 32 分块，`%io` 是块编号，`%ii` 是块内行号。
- `tile_axis %j`：把 N 维按 32 分块，`%jo` 是块编号，`%ji` 是块内列号。
- `tile_axis %k`：把 K 维按 16 分块，`%ko` 是归约块编号，`%ki` 是块内归约位置。
- `tail_policy = predicate`：保护 M、N、K 不能整除 Tile 大小时的尾部访问。
- `%ordered = ms.reorder %tiled`：对分块后的循环区域重新排序。
- `loop_order = [...]`：指定外层 M、N、K Tile 和内层 M、N、K 轴的嵌套顺序。

`ms.schedule` 物化后的结构化循环可以写成下面的伪代码：

```text
for io in [0, ceildiv(M, 32)) {
    for jo in [0, ceildiv(N, 32)) {
        acc[32, 32] = 0

        for ko in [0, ceildiv(K, 16)) {
            for ii in [0, 32) {
                for ji in [0, 32) {
                    for ki in [0, 16) {
                        i = io * 32 + ii
                        j = jo * 32 + ji
                        k = ko * 16 + ki

                        if i < M and j < N and k < K {
                            acc[ii, ji] += A[i, k] * B[k, j]
                        }
                    }
                }
            }
        }

        for ii in [0, 32) {
            for ji in [0, 32) {
                i = io * 32 + ii
                j = jo * 32 + ji
                if i < M and j < N {
                    C[i, j] = acc[ii, ji]
                }
            }
        }
    }
}
```

这段循环与 `ms.tile` 和 `ms.reorder` 一一对应：`io`、`jo`、`ko` 是三个外层 Tile 循环，`ii`、`ji`、`ki` 是三个 Tile 内循环；`acc[32,32]` 在 K Tile 之间携带部分和；三个 `if` 条件体现 `tail_policy = predicate` 对 M、N、K 尾部的保护。最后的 `C[i,j] = acc[ii,ji]` 也没有作为单独的 MSIR 指令出现，它来自 `mc.matmul` 的结果域和结果访问关系，是调度后结果物化时补出的写回循环。后续 MGIR lowering 才会决定这些循环如何映射到 GPU block、thread 或其他执行单元。

这里的 `mc.func` 描述矩阵乘法的数学含义：`A` 的形状是 `M×K`，`B` 的形状是 `K×N`，结果 `C` 的形状是 `M×N`。`mc.shape.assert_equal` 检查两个 `K` 维相等，`mc.matmul` 表示：

```text
C[i, j] = sum over k of A[i, k] * B[k, j]
```

调度部分先找到 `%mm`，然后取得三个逻辑迭代轴：

```text
%i：输出行轴，对应 M
%j：输出列轴，对应 N
%k：归约轴，对应 K
```

`ms.tile` 中的三个 `tile_axis` 分别表示：

- `tile_axis %i`：把 M 维切成大小为 32 的块；`%io` 是 M 块编号，`%ii` 是块内行号；
- `tile_axis %j`：把 N 维切成大小为 32 的块；`%jo` 是 N 块编号，`%ji` 是块内列号；
- `tile_axis %k`：把 K 维切成大小为 16 的归约块；`%ko` 是 K 块编号，`%ki` 是块内归约位置。

因此，一个 Tile 负责一个 `32×32` 的输出块，每次沿 K 维处理 16 个乘加元素。`tail_policy = predicate` 会保护 M、N、K 不能整除 Tile 大小时的边界访问。

`ms.reorder` 通过 `loop_order` 指定循环嵌套顺序。这里的顺序是：先遍历 M 块，再遍历 N 块，再遍历 K 块，最后遍历各个 Tile 内部的行、列和归约位置。它只改变执行组织，不改变矩阵乘法的数学结果；`%ordered` 是重排后的新计算区域。

`mc.matmul` 的结果逻辑形状为 `(%M, %N)`。它按 `K` 维执行乘加归约，语义等价于：

```text
for i in [0, M):
  for j in [0, N):
    C[i, j] = 0
    for k in [0, K):
      C[i, j] = C[i, j] + A[i, k] * B[k, j]
```

`mc.matmul` 暴露给调度器的 `IterationInterface` 信息为：

```text
axes: [
  {id: 0, name: i, extent: dim(operand0, 0), kind: parallel},
  {id: 1, name: j, extent: dim(operand1, 1), kind: parallel},
  {id: 2, name: k, extent: dim(operand0, 1), kind: reduction}
]
input_accesses: [
  {operand: 0, indexing_map: (i, j, k) -> (i, k)},
  {operand: 1, indexing_map: (i, j, k) -> (k, j)}
]
result_domains: [{result: 0, shape: (dim(operand0, 0), dim(operand1, 1))}]
result_accesses: [{result: 0, indexing_map: (i, j, k) -> (i, j)}]
initialization: [{result: 0, domain: result_domain(0), value: 0.0}]
shape_constraints: [dim(operand0, 1) == dim(operand1, 0)]
reductions: [{axis: 2, operator: add, reorder_policy: preserve_k_order}]
```

结果域与归约迭代域分别描述：即使 `K = 0`，仍需产生形状为 `(M, N)` 的零张量，不能因乘加域为空而省略结果初始化。上面的计划保持每个输出元素的 `k` 累加次序：K 分块物化时需通过循环携带值传递上一块的累加器，并继续逐项累加。每个 K 块分别执行零初始化矩阵乘、再相加部分结果的做法会改变浮点结合顺序，需要显式的重结合许可。GPU 映射由后续 MCSIR 到 MGIR 的转换完成。

#### MCSIR 迭代接口（`IterationInterface`）

`IterationInterface` 是本设计拟定义的结构查询接口。原始操作的迭代轴、访问映射、结果域和归约性质属于计算语义，选择调度不修改原始定义。变换后新建的派生操作则根据自身结构提供新的查询结果。接口向变换实现暴露这些结构，避免每项变换都按具体操作名重新解析语义。

可实现为如下接口约定：

```text
IterationInterface {
    axes: [{id, name, extent, kind}]
    input_accesses: [{operand, indexing_map}]
    result_domains: [{result, shape}]
    result_accesses: [{result, indexing_map}]
    initialization: [{result, domain, value}]
    shape_constraints: [...]
    reductions: [{axis, operator, reorder_policy}]
}
```

逐句解释：

- `axes`：声明算子的逻辑迭代轴、轴范围，以及轴是并行轴、归约轴还是顺序轴。
- `input_accesses`：描述每个输入如何由逻辑轴计算出逻辑索引。
- `result_domains`：描述每个结果的逻辑形状和有效结果范围。
- `result_accesses`：描述结果如何由逻辑轴计算出逻辑索引。
- `initialization`：描述归约结果或输出结果的初始值。
- `shape_constraints`：描述输入和输出形状必须满足的关系。
- `reductions`：描述归约轴、归约操作以及是否允许改变归约顺序。

轴编号在操作的接口版本内具有确定含义，`name` 仅用于显示。`indexing_map` 将迭代轴映射为输入或结果的逻辑下标；访问集合（footprint）可以由迭代域和映射派生，为可选分析结果，不要求操作重复存储。`kind` 至少区分 `parallel`、`reduction` 和 `sequential`。具名操作由定义提供接口；通用操作需显式提供相应结构。

该接口提供分析所需的信息，但不独立证明变换合法。分块仍需要操作支持生成子计算、切片和结果组合的物化接口或专用实现；融合和重排还需检查数据依赖、副作用、别名及数值规则。接口不完整、无法证明前置条件或缺少物化实现时，变换应报告不支持，而不能假设安全。上述接口记录属于查询结果示意，不要求用户在 `ms.schedule` 中重复手写计算定义。

`mc.*` 计算与 `ms.*` 调度共同定义在同一 MCSIR 模块中，并统一保存为 `.mcsir` 文件。MSIR 的调度语义、轨迹和重放规则见第 3 节。

### 2.2 第二层：MGIR（Mulang GPU IR）

MGIR 是所有 GPU 后端共用的执行模型层。它回答：

> 这个计算如何组织成 GPU kernel？

它表达：

- kernel 入口；
- grid、block、thread 及其索引；
- 全局、工作组共享和线程私有内存；
- buffer 读写；
- barrier 和 atomic；
- vector 操作；
- 结构化循环和条件；
- device kernel 定义。

MGIR 使用 Mulang 自己的 `mg.*` 操作名表达通用 GPU 语义，不借用 MLIR 方言名，也不使用 MUSA 或 PTX 专属指令名：

MGIR 操作定义跨 GPU 一致的语义，不假设所有设备具有相同的 subgroup 宽度、workgroup 上限、shared memory 容量或异步能力。每个 target 提供 `TargetInfo/Capabilities`，描述资源上限和可选特性；kernel 声明所需特性后，由 verifier 和 legalizer 检查、降级或拒绝。

MGIR 默认不包含 host function 或 launch operation。每个 kernel 的启动配置和参数绑定单独记录为 `KernelLaunchDescriptor`，交给 runtime 或 host backend。完整程序集成时，可把 descriptor 降成现有 host IR 中的 launch call。descriptor 必须明确 grid/block、参数绑定和完成语义；异步形式还需显式 token/dependency，不能依赖未声明的 stream 行为。

```text
mg.thread_id.x
mg.block_id.x
mg.workgroup_alloc
mg.barrier
```

逐句解释：

- `mg.thread_id.x`：读取当前线程在 X 方向的编号。
- `mg.block_id.x`：读取当前工作组在 X 方向的编号。
- `mg.workgroup_alloc`：申请工作组范围内共享的存储。
- `mg.barrier`：在工作组内建立同步点。

#### MGIR 示例：向量加

应用调度并完成 GPU 映射后，device kernel 可表示为：

```text
mg.kernel @vadd_kernel(
    %A : buffer<global, ?xf32, contiguous>,
    %B : buffer<global, ?xf32, contiguous>,
    %C : buffer<global, ?xf32, contiguous>,
    %N : index
) {
    %bx = mg.block_id.x
    %tx = mg.thread_id.x
    %i = mg.index.mul_add %bx, 256, %tx

    %in_range = mg.index.less_than %i, %N
    mg.if %in_range {
        %a = mg.load %A[%i] : f32
        %b = mg.load %B[%i] : f32
        %c = mg.float.add %a, %b : f32
        mg.store %c, %C[%i] : f32
    }

    mg.return
}

```

这段 MGIR 已经把设备无关的向量加转换成 GPU 执行模型：`mg.block_id.x` 选择工作组，`mg.thread_id.x` 选择线程，`mul_add` 计算全局元素下标，`mg.if` 处理尾部边界，`mg.load`、`mg.float.add` 和 `mg.store` 完成一次元素计算。它仍然使用通用 GPU 操作名，没有使用 MUSA 专属 intrinsic。

逐句解释：

- `mg.kernel @vadd_kernel(...)`：定义一个 GPU kernel 入口。
- `%A : buffer<global, ?xf32, contiguous>`：声明全局地址空间中的连续 F32 输入 Buffer `%A`。
- `%B ...`：声明第二个全局连续 F32 输入 Buffer。
- `%C ...`：声明全局连续 F32 输出 Buffer。
- `%N : index`：传入向量的运行时长度。
- `%bx = mg.block_id.x`：读取当前 GPU 工作组在 X 方向的编号。
- `%tx = mg.thread_id.x`：读取当前线程在 X 方向的编号。
- `%i = mg.index.mul_add %bx, 256, %tx`：计算全局元素下标 `i = bx * 256 + tx`。
- `%in_range = mg.index.less_than %i, %N`：判断当前线程是否对应有效元素。
- `mg.if %in_range`：只让有效线程执行读、加、写。
- `%a = mg.load %A[%i] : f32`：从 `%A[i]` 读取 F32。
- `%b = mg.load %B[%i] : f32`：从 `%B[i]` 读取 F32。
- `%c = mg.float.add %a, %b : f32`：计算加法结果。
- `mg.store %c, %C[%i] : f32`：把结果写入 `%C[i]`。
- `mg.return`：结束 GPU kernel。

独立的启动描述符（不是 host function，也不是 device kernel IR）：

```text
KernelLaunchDescriptor {
    kernel = @vadd_kernel
    grid = (ceildiv(%N, 256), 1, 1)
    block = (256, 1, 1)
    args = (%A, %B, %C, %N)
    completion = synchronous
}
```

逐句解释：

- `kernel = @vadd_kernel`：指定要启动的 MGIR kernel。
- `grid = (ceildiv(%N, 256), 1, 1)`：X 方向使用足够多的工作组覆盖全部元素。
- `block = (256, 1, 1)`：每个工作组包含 256 个线程。
- `args = (%A, %B, %C, %N)`：按照顺序绑定 kernel 参数。
- `completion = synchronous`：主机侧等待该 kernel 完成后再继续。

MGIR kernel 已明确规定：

- 使用多少线程；
- 每个线程负责哪个元素；
- 使用哪种 GPU 地址空间；
- 需要边界判断。

MGIR kernel 本身不包含 launch 配置。同一个 kernel 可以配多个启动描述符，但每份配置都必须通过 verifier 和 target 检查。MGIR 仍不规定 block/thread 索引在 MUSA 或 PTX 中的具体写法。

#### MGIR 示例：矩阵乘

```text
mg.kernel @matmul(
    %A : buffer<global, ?x?xf32, contiguous>,
    %B : buffer<global, ?x?xf32, contiguous>,
    %C : buffer<global, ?x?xf32, contiguous>,
    %M : index,
    %N : index,
    %K : index
) {
    %bx = mg.block_id.x
    %by = mg.block_id.y
    %tx = mg.thread_id.x
    %ty = mg.thread_id.y

    %row = mg.index.mul_add %by, 16, %ty
    %col = mg.index.mul_add %bx, 16, %tx
    %row_valid = mg.index.less_than %row, %M
    %col_valid = mg.index.less_than %col, %N
    %valid = mg.bool.and %row_valid, %col_valid

    mg.if %valid {
        %zero = mg.float.constant 0.0 : f32
        %sum = mg.for %k = 0 to %K step 1
            carry(%acc = %zero) -> f32 {
            %a = mg.load %A[%row, %k] : f32
            %b = mg.load %B[%k, %col] : f32
            %next = mg.float.mul_add %a, %b, %acc : f32
            mg.yield %next : f32
        }
        mg.store %sum, %C[%row, %col] : f32
    }

    mg.return
}

```

这段 MGIR 让一个线程计算一个 `C[row, col]`。`block_id` 和 `thread_id` 共同得到输出坐标；`row_valid`、`col_valid` 保护 M、N 尾部；`mg.for` 使用 `%acc` 携带 K 维累加值，并通过 `mg.float.mul_add` 完成 `A[row,k] * B[k,col] + acc`。

逐句解释：

- `mg.kernel @matmul(...)`：定义矩阵乘法 GPU kernel。
- `%A`、`%B`、`%C`：声明全局连续的 A、B、C 矩阵 Buffer。
- `%M`、`%N`、`%K`：传入矩阵的 M、N、K 三个运行时维度。
- `%bx`、`%by`：读取 X、Y 方向的工作组编号。
- `%tx`、`%ty`：读取 X、Y 方向的线程编号。
- `%row = ...`：计算当前线程负责的输出行。
- `%col = ...`：计算当前线程负责的输出列。
- `%row_valid`、`%col_valid`：分别检查行、列是否在有效范围内。
- `%valid = mg.bool.and ...`：要求行和列同时有效。
- `mg.if %valid`：只对有效输出元素执行计算。
- `%zero = mg.float.constant 0.0 : f32`：创建归约累加器的初始值。
- `%sum = mg.for %k = 0 to %K step 1`：沿 K 维执行归约循环。
- `carry(%acc = %zero) -> f32`：声明循环携带的累加值 `%acc`。
- `%a = mg.load %A[%row, %k] : f32`：读取 `A[row,k]`。
- `%b = mg.load %B[%k, %col] : f32`：读取 `B[k,col]`。
- `%next = mg.float.mul_add ...`：计算一次乘加并生成下一轮累加值。
- `mg.yield %next : f32`：把累加值传递给下一次循环迭代。
- `mg.store %sum, %C[%row, %col] : f32`：写回矩阵乘结果。
- `mg.return`：结束 kernel。

对应的独立启动描述符：

```text
KernelLaunchDescriptor {
    kernel = @matmul
    grid = (ceildiv(%N, 16), ceildiv(%M, 16), 1)
    block = (16, 16, 1)
    args = (%A, %B, %C, %M, %N, %K)
    completion = synchronous
}
```

逐句解释：

- `kernel = @matmul`：指定矩阵乘法 kernel。
- `grid = (ceildiv(%N, 16), ceildiv(%M, 16), 1)`：X 方向覆盖 N，Y 方向覆盖 M。
- `block = (16, 16, 1)`：每个工作组使用二维的 16×16 线程布局。
- `args = (%A, %B, %C, %M, %N, %K)`：绑定矩阵和三个维度参数。
- `completion = synchronous`：启动调用等待 kernel 完成。

该示例让每个线程计算一个输出元素，完整遍历 K 维，并处理 M、N 不是 16 的倍数的边界。同一个 kernel 可以使用不同的启动配置。高性能实现通常还会使用更大的输出 tile、workgroup memory、向量化和专用矩阵指令；此例只展示 IR 分层。

### 2.3 第三层：MMIR（Mulang MUSA IR）

MMIR 是 MUSA device codegen 选择的 target-specific IR。它回答：

> 如何利用某个具体后端的指令、地址空间和 ABI？

MMIR 可以包含：

- MUSA 的线程和 block intrinsic；
- MUSA address space；
- MUSA global/shared/private load/store；
- MUSA barrier 和 atomic；
- MUSA vector/matrix intrinsic；
- kernel qualifier；
- MUSA kernel 参数 ABI；
- mcc 需要的编译属性。

MMIR 仅属于 MUSA backend。未来若 PTX backend 需要独立 IR，它是 PTX target IR，不是 MMIR 的变体。PTX IR 可以表达例如：

- PTX register；
- PTX predicate；
- PTX address space；
- PTX load/store instruction；
- PTX synchronization instruction；
- PTX kernel metadata。

target-specific IR 不应反向影响 MGIR。新增 PTX target 时，不应修改通用 MGIR 中的 `mg.thread_id` 或 `mg.barrier` 语义；若 MGIR 可直接满足目标需求，PTX backend 可以跳过独立 IR。

MMIR 只保留 MUSA device codegen 和 ABI 阶段需要的 MUSA-specific 信息，不复制整套 MGIR 语义。MUSA host launch wrapper 由 host backend/runtime lowering 生成，不放入 MMIR。

#### MMIR 示例

MGIR 中：

```text
%bx = mg.block_id.x
%tx = mg.thread_id.x
%i = mg.index.mul_add %bx, 256, %tx
%a = mg.load %A[%i] : f32
mg.store %c, %C[%i] : f32
```

这段 MGIR 只保留向量加所需的通用 GPU 语义：读取 block/thread 索引、计算元素下标、加载数据和存储结果。它没有规定这些操作在 MUSA 上对应哪一个具体指令。

逐句解释：

- `%bx = mg.block_id.x`：读取 GPU 工作组的 X 方向编号。
- `%tx = mg.thread_id.x`：读取工作组内线程的 X 方向编号。
- `%i = mg.index.mul_add ...`：组合工作组编号和线程编号，得到全局元素下标。
- `%a = mg.load %A[%i] : f32`：从全局 Buffer `%A` 读取一个 F32。
- `mg.store %c, %C[%i] : f32`：把计算结果 `%c` 写入输出 Buffer `%C`。

可以降低为 MMIR：

```text
mm.kernel @vadd(...) {
    %bx = mm.block_index.x : i32
    %tx = mm.thread_index.x : i32
    %i = mm.index_mul_add %bx, 256, %tx : i32

    %a = mm.global_load_f32 %A[%i]
    %b = mm.global_load_f32 %B[%i]
    %c = mm.float_add_f32 %a, %b
    mm.global_store_f32 %C[%i], %c

    mm.return
}
```

这段 MMIR 已经选择了 MUSA 目标：`mm.block_index.x` 和 `mm.thread_index.x` 对应 MUSA 的 block/thread 索引，`mm.global_load_f32` 和 `mm.global_store_f32` 明确使用 MUSA 全局内存，`mm.float_add_f32` 明确使用 F32 加法。它仍然是中间表示，后续由 MUSA emitter 生成设备代码。

逐句解释：

- `mm.kernel @vadd(...)`：定义 MUSA 目标 kernel。
- `%bx = mm.block_index.x : i32`：读取 MUSA block X 编号，并表示为 32 位整数。
- `%tx = mm.thread_index.x : i32`：读取 MUSA thread X 编号。
- `%i = mm.index_mul_add ...`：计算全局元素下标。
- `%a = mm.global_load_f32 %A[%i]`：执行 MUSA 全局内存 F32 加载。
- `%b = mm.global_load_f32 %B[%i]`：执行第二次全局内存 F32 加载。
- `%c = mm.float_add_f32 %a, %b`：执行目标相关的 F32 加法。
- `mm.global_store_f32 %C[%i], %c`：执行全局内存 F32 写回。
- `mm.return`：结束 MMIR kernel。

之后由 MUSA device emitter 生成：

```cpp
extern "C" __global__
void vadd(const float* A, const float* B, float* C, int N) {
    int i = blockIdx.x * 256 + threadIdx.x;
    if (i < N) {
        C[i] = A[i] + B[i];
    }
}
```

C/C++ 源码不是 MMIR，而是 MMIR 的设备代码生成结果。主机侧启动由 Mulang 现有的 host backend/runtime lowering 处理，不属于 MMIR。

## 3. MSIR：MCSIR 内的设备无关调度子 IR

MSIR 用 `ms.*` 表示作用于计算对象的编译时调度程序。它包含显式的对象选择、结构查询和变换操作；应用顺序是程序语义的一部分。分块与重排的完整示例见第 2.1 节。MSIR 是与计算表示配套的控制表示，不增加第四个设备代码 lowering 层。

### 3.1 调度程序、策略与执行器

以下职责分别定义：

| 对象 | 职责 | 是否属于 IR |
| --- | --- | --- |
| `mc.*` 计算定义 | 描述输入、结果、计算规则及形状/数值约束 | 是 |
| `ms.*` 调度程序 | 选择计算对象并指定分块、重排等变换 | 是 |
| 调度策略生成器 | 依据目标、代价模型或测量结果选择参数并生成 MSIR | 否 |
| 调度执行器 | 解释 MSIR，检查前置条件，调用变换实现并更新句柄 | 否 |
| `IterationInterface` | 供分析和变换查询计算结构 | 否；由计算操作实现的编译器查询接口 |

人工、Agent 和自动调优器都可以生成同一格式的 MSIR。`tile_size = 256` 是计划中的显式选择，执行器负责应用这个选择。当前核心覆盖分块、拆分、重排和融合；不要求预先实现自动调优器或通用搜索语言。

### 3.2 显式选择与句柄语义

MSIR 使用独立的编译时 SSA 值：`!ms.op` 引用计算操作，`!ms.axis` 引用计算对象暴露的逻辑轴。它们不承载 kernel 运行时数据，也不能作为 `mc.*` 的 tensor/index 操作数。

- `ms.result_producer @function, n`：选择函数第 `n` 个返回值的直接定义操作。该选择器只接受唯一的直接定义；多出口定义不唯一、返回参数或操作种类不匹配时失败。
- `ms.axis %operation, n`：通过迭代接口选择指定操作的第 `n` 个逻辑轴，并检查编号有效。
- `ms.tile`：检查 `tile_axis` 的轴归属、`tile_size` 和变换支持情况，产生新的结构化计算区域，并返回根操作句柄及每个轴对应的外层/内层轴句柄。
- `ms.reorder`：读取 `loop_order` 中的轴句柄，在给定区域内按显式顺序重排，检查依赖和数值约束，并返回新区域的根操作句柄。

派生区域同时提供显式循环和子计算逻辑轴的结构查询。展开式 `tile_axis` 明确绑定每个轴的 `outer` 和 `inner` 结果；规范化表示仍按输入轴顺序保存每对外层/内层轴，并可以按“先全部外层、再全部内层”的顺序序列化结果。`ms.axis` 对派生区域按当前嵌套顺序从外到内编号，重排后重新编号，不沿用原始操作的轴编号。

每种变换必须声明它读取和消费的句柄。`ms.tile`、`ms.reorder` 消费被替换区域的操作句柄及相关轴句柄；引用该区域旧对象的别名句柄也随之失效。执行器通过句柄状态表检查失效使用，并返回新句柄供后续步骤引用。MSIR 的 SSA 唯一定义规则不能替代句柄有效性检查。

计划中的选择应使用符号、受校验的数据流路径、操作种类和接口版本等稳定条件。`%add` 等仅是当前调度程序内的 SSA 名，不引用 `mc.func` 作用域内的临时 SSA 编号。更复杂的匹配器可以作为扩展引入，但必须声明匹配数量与失败语义。

### 3.3 应用调度后的产物与设备边界

每次应用调度时，以原始计算模块的独立副本为输入，按序物化变换。输出是包含结构化循环、张量切片、子计算和结果组合的派生计算 IR。它仍使用 `mc.*` 的计算语义，不包含 `ms.*` 调度指令；原始定义继续供其他调度和后端复用。调度后的派生 IR 体现执行组织，不要求它与原始计算文本相同，也不新增独立 IR 层。

```text
同一个 .mcsir 文件（mc 计算定义 + ms 调度程序）
    ↓ 解析为 MCSIR 模块
调度执行器在 mc 副本上应用模块内的 ms 程序
    ↓
派生 mc 计算 ──> GPU 映射 ──> MGIR（.mgir）
```

分块只规定逻辑块和块内迭代，不自动等价于 GPU block/thread。第一层 MSIR 核心保持设备无关；GPU 映射策略在 MCSIR 到 MGIR 的转换中生效。需要显式控制线程绑定、共享内存或异步流水线时，应在 GPU 目录下提供调度扩展或独立的 GPU 映射计划，明确其适用阶段、输入对象和输出 MGIR 语义。此类扩展由 GPU 构建配置引入，不使设备无关的 `mc.*` 或 MSIR 核心依赖 GPU。

同一个 `mc.func` 可以关联多份 MSIR 程序。块大小可以依据 target profile 选择；这说明策略选择可能面向目标，不意味着通用分块操作具有 GPU 专属语义。

### 3.4 调度轨迹与重放

MSIR 的有序操作序列作为 `.mcsir` 文件的一部分序列化，并可记录为调度轨迹（schedule trace）。每条轨迹至少记录：

- 格式版本、计算符号、计算结构哈希和所依赖的接口版本；
- 显式对象选择条件、轴编号和每一步的结果句柄关系；
- 变换参数和尾块处理等合法化决策；
- 适用阶段及可选的 target profile 标识。

重放时重新选择对象、建立当前编译进程中的句柄，并逐步检查前置条件。选择不唯一、句柄失效、接口不兼容、变换不合法或物化失败时，应报告步骤和原因，不提交该副本的编译结果。默认执行模式不静默跳过失败步骤；调优器可以在独立副本上显式尝试另一份计划。

调优数据库另存工作负载结构哈希、target 指纹、编译器版本和测量结果；同一条轨迹不保证在不同硬件上具有相同性能。

### 3.5 调度合法性

各变换实现依据迭代接口、数据依赖、内存效果、别名关系及数值规则检查合法性。结构验证器不能替代这些语义检查，也不能把所有语义等价性证明简化为检查几个接口字段。

对于不能被块大小整除的维度，`tail_policy = predicate` 要求保留逻辑有效范围。物化可以使用受保护的元素访问或截短切片，但都必须避免越界并覆盖全部有效结果。归约分块还需保持初始化位置、空归约行为和第 5.9 节规定的数值顺序。

### 3.6 与 MLIR Transform 方言的关系

MLIR Transform 将被变换的计算称为 payload IR，将控制变换的程序称为 transform IR；变换通过句柄选择对象，并可把前一步的结果交给后一步。这与本设计中 `mc.*` 与 `ms.*` 的关系采用相同的基本模型。[MLIR Transform 官方文档](https://mlir.llvm.org/docs/Dialects/Transform/#overview)

本设计拟将 MSIR 核心限制在 Mulang 结构化张量计算的调度需求，并使用 Mulang 自有对象模型、变换实现和后端契约。MLIR Transform 则提供可扩展的通用变换控制基础设施。二者主要区别在适用范围和实现基础设施，不能仅凭 `mc`/`ms` 两个名称主张新的分离机制。对象选择、变换结果句柄和消费规则可参考其实现经验。[MLIR Transform 教程](https://mlir.llvm.org/docs/Tutorials/transform/Ch1/)

## 4. 控制流

MCSIR 和 MGIR 仅定义结构化控制流，不包含任意 CFG 跳转。

支持的结构：

```text
MCSIR: mc.if, mc.for, mc.while, mc.yield, mc.reduce
MGIR:  mg.if, mg.for, mg.while, mg.yield
Function/kernel exits: mc.return, mg.return, mm.return
```

当前设计不支持：

```text
任意 goto/branch
跨 block 的非结构化跳转
不可约控制流图
```

### 4.1 结构化 if

```text
mc.if %cond -> f32 {
    %x = mc.float.constant 1.0 : f32
    mc.yield %x : f32
} else {
    %y = mc.float.constant 0.0 : f32
    mc.yield %y : f32
}
```

`mc.if` 根据 `%cond` 选择两个分支，并返回一个 `f32` 结果。每个分支都通过 `mc.yield` 把值交给 `mc.if`；因此这个结构化条件可以被后续 lowering 转换为主机或 GPU 上的条件选择，而不需要引入无结构的跳转。

逐句解释：

- `mc.if %cond -> f32`：根据布尔条件 `%cond` 执行两个分支，并声明结果类型为 `f32`。
- `%x = mc.float.constant 1.0 : f32`：在 then 分支生成 F32 常量 `1.0`。
- `mc.yield %x : f32`：把 then 分支的结果交给 `mc.if`。
- `else`：开始条件不成立时执行的分支。
- `%y = mc.float.constant 0.0 : f32`：在 else 分支生成 F32 常量 `0.0`。
- `mc.yield %y : f32`：把 else 分支的结果交给 `mc.if`。

### 4.2 结构化 for 和循环携带值

```text
%sum = mc.for %i = 0 to %N step 1
    carry(%acc = %zero) -> f32 {
    %x = mc.tensor.read %A[%i] : f32
    %next = mc.float.add %acc, %x : f32
    mc.yield %next : f32
}
```

逐句解释：

- `%sum = mc.for %i = 0 to %N step 1`：执行从 `0` 到 `%N` 的结构化循环，步长为 `1`，最终结果保存到 `%sum`。
- `carry(%acc = %zero) -> f32`：声明循环携带值 `%acc`，初始值为 `%zero`，类型为 `f32`。
- `%x = mc.tensor.read %A[%i] : f32`：读取输入 Tensor `%A` 的第 `%i` 个元素。
- `%next = mc.float.add %acc, %x : f32`：把当前元素加到累加器中。
- `mc.yield %next : f32`：把本轮结果传给下一轮，循环结束后作为 `%sum`。

循环携带值通过 `carry` 参数和 `mc.yield` 传递，不单独定义 PHI 节点式的值合并操作。

### 4.3 采用结构化控制流的原因

结构化控制流直接表达循环、分支和归约，便于：

- 循环分析；
- 循环展开；
- 循环分块；
- 并行化；
- 规约识别；
- GPU kernel 验证；
- 生成 MUSA C/C++ 的 `for`、`if` 和 `while`。

后端若需要更低层的 CFG，可在 target lowering 阶段引入；高层 IR 不因此增加任意跳转语义。

## 5. IR 对象与执行语义

### 5.1 模块与符号

模块可包含：

- `mc.*` 计算函数和 `ms.*` 调度计划；
- `mg.*` GPU kernel；
- target 专用函数和全局属性；
- target 元数据。

模块结构示例：

```text
Module
├── mc.func @matmul
├── ms.schedule @matmul_tile for @matmul
├── mg.kernel @matmul
└── mm.kernel @matmul  // MUSA target build 中才出现
```

逐句解释：

- `Module`：表示一个完整的 Mulang 加速器 IR 模块。
- `mc.func @matmul`：保存设备无关的矩阵乘法计算定义。
- `ms.schedule @matmul_tile for @matmul`：保存作用于该计算的调度计划。
- `mg.kernel @matmul`：保存 GPU 通用执行模型中的 kernel。
- `mm.kernel @matmul`：保存 MUSA 目标相关的 kernel；只有选择 MUSA 后端时才生成。

### 5.2 函数与调度计划

运行时计算函数包括 MCSIR 的 `mc.ComputeFunction`、MGIR 的 `mg.GPUKernel`，以及 MUSA lowering 后的 `mm.MUSAKernel`。`ms.SchedulePlan` 是可命名、可序列化并由编译器解释的调度程序，其内部按序执行变换；它不进入设备运行时。主机函数属于现有 host IR；launch descriptor 由 runtime 或 host backend 消费。

函数类对象通常包含：

- 符号名、参数和返回类型；
- 函数体 region；
- 属性和源码位置。

### 5.3 操作

每个操作（operation）包含：

- 操作名；
- 操作数（operands）和结果（results）；
- 属性；
- 嵌套 region；
- 源码位置。

通过注册表扩展操作定义，不把全部操作固定编码在不可扩展的 enum 中。

### 5.4 区域与块

结构化控制流通过嵌套的 region 和 block 表示：

```text
Operation
└── Region
    └── Block
        └── Operation
```

区域输入和循环携带值通过 block arguments 表示，不另设 PHI 节点式的值合并操作。

### 5.5 SSA 与值传递

**可执行计算使用 SSA。** MCSIR 的 `mc.*`、MGIR 的 `mg.*` 和 MMIR 的 `mm.*` 操作，其每个结果只定义一次，后续通过 SSA operand 使用。SSA 值包括标量、张量、索引和计算结果。

结构化控制流通过区域参数和结果传递值：

- `mc.if`、`mg.if` 的分支通过对应的 `yield` 返回结果；
- `mc.for`、`mg.for` 的循环携带值通过 `carry` 参数进入下一次迭代，并通过 `yield` 返回；
- 不引入独立的 PHI 或任意跳转指令。

内存写入是显式副作用，不要求每次写入都产生新的内存 SSA 值。buffer 句柄仍作为 SSA 值传递；`mg.store`、`mm.global_store` 等操作修改其指向的存储内容，别名和读写效果通过 verifier 与分析接口描述。

`ms.*` 的操作/轴句柄同样采用 SSA，但属于独立的编译时值流。其类型为 `!ms.op`、`!ms.axis` 等调度类型，不能与运行时 tensor/index SSA 值混用。句柄消费和失效由调度执行器另行检查。

因此，设计原则是：**计算数据和调度句柄分别使用 SSA，各有独立的作用域与类型规则。** 模块、函数符号、类型、属性和调优记录等容器或元数据本身不要求表示为 SSA 值。

### 5.6 函数返回与区域终止符

`return` 和 `yield` 的职责不同：

- `mc.return` 返回 MCSIR 函数的结果，例如 `mc.return %C`；
- `mg.return` 结束 GPU kernel。kernel 通常通过输出 buffer 写结果，因此它不返回 `%C` 这样的值；
- `mm.return` 结束 MMIR target function/kernel；
- `mc.yield`、`mg.yield` 把值从结构化区域交还给外层操作，例如 `if` 的结果或循环的下一轮携带值。

规范化后的可执行 IR 中，每个函数/kernel 出口都有显式 terminator；有结果的结构化区域必须显式 `yield`。文本语法可省略无结果区域的 `yield`，由 parser/builder 插入。device kernel 使用 `mg.return` 结束；host function 使用现有 host IR 的 terminator，不属于 MGIR。

`ms.schedule` 是编译时按序解释的调度程序，其外层列表结束表示计划完成，无运行时返回值。规范化后的计划可由 parser/builder 插入隐式的结束标记；文本示例不要求额外的 `return` 或 `yield`。后续若增加带结果的调度控制流，需要另行规定区域结果和终止符。

### 5.7 类型与动态形状

初始类型系统至少支持：

```text
IndexType
BoolType
IntegerType(bits)
FloatType(bits)
VectorType(shape, element_type)
TensorType(shape, element_type)
BufferType(shape, element_type, address_space, layout)
```

逐句解释：

- `IndexType`：表示维度、下标和循环边界。
- `BoolType`：表示条件值。
- `IntegerType(bits)`：表示指定位宽的整数。
- `FloatType(bits)`：表示指定位宽的浮点数，例如 `f32`。
- `VectorType(shape, element_type)`：表示编译期形状明确的向量值。
- `TensorType(shape, element_type)`：表示逻辑 Tensor 值，形状可以包含动态维度。
- `BufferType(shape, element_type, address_space, layout)`：表示带有地址空间和布局信息的物理存储视图。

类型记录静态已知的维度；编译期未知的维度统一用 `?` 表示：

```text
tensor<4x?xf32>       // 第一维静态为 4，第二维运行时确定
tensor<?x?xf32>        // 两个维度都在运行时确定
buffer<global, ?x?xf32>
```

逐句解释：

- `tensor<4x?xf32>`：二维 Tensor，第一维是静态 `4`，第二维运行时确定，元素类型为 `f32`。
- `tensor<?x?xf32>`：二维 Tensor 的两个维度都在运行时确定。
- `buffer<global, ?x?xf32>`：位于全局地址空间的动态二维 F32 Buffer。

类型中不嵌入 SSA 值或符号，例如不写 `tensor<%Nxf32>` 或 `tensor<MxKxf32>`。运行时维度作为独立的 `index` SSA 值传入，或通过 `mc.shape.dim`、`mg.dim` 等形状操作查询：

```text
mc.func @vadd(%A : tensor<?xf32>, %B : tensor<?xf32>) -> tensor<?xf32> {
    %N = mc.shape.dim %A, 0 : index
    %NB = mc.shape.dim %B, 0 : index
    mc.shape.assert_equal %N, %NB
    %result = mc.elementwise_add %A, %B
        : (tensor<?xf32>, tensor<?xf32>) -> tensor<?xf32>
    mc.return %result : tensor<?xf32>
}
```

逐句解释：

- `mc.func @vadd(...) -> tensor<?xf32>`：定义输入和输出都是动态长度的一维 F32 Tensor。
- `%N = mc.shape.dim %A, 0 : index`：读取 `%A` 的长度。
- `%NB = mc.shape.dim %B, 0 : index`：读取 `%B` 的长度。
- `mc.shape.assert_equal %N, %NB`：验证两个长度相等。
- `%result = mc.elementwise_add %A, %B`：生成逐元素相加的逻辑结果。
- `mc.return %result`：返回该逻辑 Tensor。

这样类型保持不可变，不随运行时尺寸或 SSA 值替换而改变。形状关系（例如矩阵乘的 K 维匹配）由 shape constraint、verifier 或运行时检查表达，不嵌入类型。

地址空间只在 MGIR 及后续层使用：

```text
global
workgroup
private
constant
```

MMIR 再把这些抽象地址空间映射为 MUSA 的具体修饰和访问方式。

### 5.8 Tensor、buffer 与内存效果

MCSIR 中的 tensor 是逻辑、不可变的 SSA 值。tensor 计算返回新的逻辑值，不指定物理存储位置。若具名计算需要更新既有输出，应显式声明 destination，以便后续判断能否安全复用存储。

从 tensor 到 buffer 的物化发生在 MCSIR 到 MGIR 的 lowering 边界。该阶段需要明确：

- 函数输入/输出 tensor 如何映射到 kernel buffer 参数和 host 侧结果；
- 中间结果何时分配、能否复用 destination，以及何时需要 copy；
- host allocation 的所有权与释放，以及 workgroup/private allocation 的作用域和生命周期；
- buffer 是否可能别名，哪些 no-alias 条件是调用者提供的契约；
- 每个 buffer 的 rank、element type、address space、offset、strides，以及可选的 alignment。

buffer 布局示例：

```text
buffer<global, ?x?xf32, layout=strided(offset=?, strides=[?, ?])>
buffer<workgroup, 32x32xf32, layout=contiguous, alignment=16>
```

不能默认所有 buffer 都是 `contiguous`。若当前实现仅支持连续布局，类型和 verifier 必须明确这一限制；动态 stride、subview 和布局转换可在后续扩展。

`mc.*` tensor 操作默认是纯 SSA 计算；迭代/访问接口描述逻辑输入和结果区域。`mg.*` buffer 操作通过 memory-effect/alias interface 声明 `read`、`write`、`allocate`、`free`、`atomic` 等实际内存效果，以及 operand/result 间可能的别名关系。默认不假设两个 buffer 互不别名；no-alias 必须是显式且可验证的契约。

### 5.9 数值与并行语义

调度合法性取决于操作语义，尤其是归约和浮点运算。本设计采用以下约定：

- 整数类型只编码位宽；普通加/乘按固定宽度模运算定义，比较、除法和扩展操作显式说明 signed/unsigned 解释；
- 浮点默认使用声明类型的严格语义，不允许隐式重结合或收缩；重结合、融合乘加、NaN/Inf 假设等放宽必须由显式属性授权；
- reduction 默认保留规定的顺序；只有操作语义或显式的 reassociation/associativity 属性允许时，才能重排浮点归约；
- atomic 的作用范围和 memory order；
- barrier 的同步范围、内存可见性和控制流收敛要求。

如果 target 不支持某种 MGIR 语义，lowering 必须证明等价实现、采用合法 fallback，或报告 target 不支持，不能静默改变语义。

## 6. Pass 与逐级转换

### 6.1 MCSIR Pass

```text
VerifyMCSIR
CanonicalizeCompute
VerifySchedulePlan
CanonicalizeSchedule
InferShape
InferDependencies
CheckIterationInterfaces
NormalizeReduction
```

### 6.2 MCSIR 到 MGIR

在生成 kernel 前，后端选择器可将满足形状、布局、数据类型和语义约束的高层操作或子图交给设备库/外部 compiler；其余部分走 MCSIR→MGIR 的自定义 kernel 路径。外部实现必须声明调用 ABI、读写效果、别名约束和同步语义，并提供可验证的 fallback。这是可选的后端能力，不是新增的 IR 层。

```text
CloneComputeForSchedule
ExecuteScheduleProgram
VerifyScheduledCompute
MaterializeTensorDestinations
LowerTensorValuesToBuffers
LegalizeBufferLayouts
MapIterationSpaceToGPU
OutlineDeviceKernels
EmitKernelLaunchDescriptors
```

`EmitKernelLaunchDescriptors` 输出 kernel 符号、参数映射、grid/block 表达式和完成语义，交给现有 runtime 或主机后端。若 Mulang 后续集成完整 host IR，可由 host pipeline 把 descriptor 降成主机侧 launch operation；host function 仍不属于 MGIR。

`ExecuteScheduleProgram` 调用第 3 节的执行器，在计算副本上输出派生 `mc.*` IR；之后才进行缓冲区物化和 GPU 映射。未提供 MSIR 时，driver 选择并记录默认调度或直接采用保守的语义 lowering。每份计划的选择依据和派生结果都应可追踪。

### 6.3 MGIR Pass

```text
VerifyMGIRKernel
CanonicalizeMGIR
LowerMGIndex
LowerMGBarrier
LowerMGAtomic
LowerMGVector
```

MGIR verifier 检查 kernel 语义；launch descriptor verifier 检查 grid/block、参数与 kernel signature 是否匹配，以及是否满足 target 资源限制。

### 6.4 MUSA 后端：MGIR 到 MMIR

MMIR 是 MUSA 后端选择的 target-specific IR。其他后端可从 MGIR 直接生成代码，或按需定义自己的 target IR，不必经过 MMIR。

```text
LowerThreadIdToMMIR
LowerBlockIdToMMIR
LowerMemoryToMMIR
LowerBarrierToMMIR
LowerAtomicToMMIR
LowerVectorToMMIR
LowerKernelABIToMMIR
VerifyMMIR
```

### 6.5 MUSA 设备代码生成与主机侧启动器

```text
KernelLaunchDescriptor
    ↓ Mulang host backend/runtime consumes it
主机侧启动器

MMIR device kernel
    ↓ MUSA device codegen
MUSA C/C++ device source
    ↓ mcc
MUSA device binary
```

最终代码生成阶段应尽量轻量。复杂调度、合法化和大部分优化应在进入 emitter 前完成；target codegen 只接收已通过目标合法性检查的 IR。

### 6.6 Lowering 边界契约

每个 lowering boundary（MCSIR→MGIR、MGIR→MMIR、target IR→codegen）都要声明：

- 输入层允许保留和必须转换的操作、类型；
- 输出层合法操作集合及对应的 target capability 条件；
- tensor、buffer、function 和 region 参数的类型映射；
- 明确允许保留到下一阶段的操作白名单。

完整 lowering 成功时，所有标记为非法的输入操作都必须消失。若采用 partial conversion，未转换内容必须属于显式白名单，并由后续 Pass 或外部 backend 负责；未知操作不能默认视为合法。若缺少转换 pattern、类型无法映射或 target 不支持某操作，应报告失败位置、相关类型和未满足的 capability。

每个 Pass 遵守 `verify(input) → transform → verify(output)`。这些规则允许 Agent/插件独立增加转换 pattern，也让编译 driver 能确认 lowering 是否完成。

## 7. 验证器设计

每一层都需要结构和语义 verifier；绑定具体 target 后，还需检查对应能力（capability）。

### MCSIR 验证器

检查：

- shape 和类型匹配；
- 动态形状约束在静态可知时成立；无法静态验证的约束保留为运行时检查；
- 数值语义属性满足 operation 约束；
- reduction 轴合法；
- 输入输出数量正确；
- SSA 定义支配使用，循环携带值满足结构化区域约束；
- schedulable operation 暴露的 axes、indexing maps、read/write regions 与其计算语义一致；
- operation 的 operand 类型、memory effects 和 alias contracts 正确。

### MSIR 验证与执行检查

检查调度程序的句柄 SSA 类型、计算作用域、符号和接口版本匹配。执行时检查选择数量、轴归属、句柄有效性以及各变换的前置条件；变换后再验证派生计算 IR。结构检查通过并不代表任意调度组合均保持语义。

### MGIR 验证器

检查：

- device kernel 的函数签名、region 和 terminator 合法；
- thread/block id 仅在合法 GPU execution context 中使用；
- 地址空间访问合法；
- barrier 的 scope、memory ordering 和控制流收敛要求满足 MGIR 语义；
- atomic 的类型、scope 和 ordering 合法；
- buffer 的 rank、layout、offset/stride 和访问范围合法；
- 循环携带值和 `mg.yield` 类型匹配。

### Launch descriptor 验证器

launch descriptor 独立于 host function 和 device kernel，由对应 verifier/target interface 检查：

- kernel symbol 可解析；
- grid/block、launch 参数与 device kernel signature 匹配；
- launch 模式和完成/异步依赖语义明确；
- 目标资源约束满足。

### MMIR 验证器

检查：

- MUSA intrinsic 参数正确；
- MUSA 类型和地址空间合法；
- kernel ABI 参数顺序一致；
- mcc 所需属性完整；
- 不存在未降低的 MGIR operation；
- 每个 MMIR operation 都有定义好的 MUSA codegen 规则。

## 8. 目录映射

建议的 C++ 源码目录：

```text
accelerator/
├── ir/                       # 各层共享的通用 IR 基础设施
│   ├── core/                 # Module、Operation、Region、Block、Value、Type、Attribute
│   ├── extension/            # operation/type 注册与扩展接口
│   ├── text/                 # 通用解析器、打印器和语法扩展点
│   ├── verify/               # 通用结构验证框架
│   ├── rewrite/              # walker、pattern rewrite 和 IR mutation 工具
│   ├── pass/                 # pass manager 和 pass 注册
│   ├── analysis/             # analysis manager 和通用分析接口
│   └── diagnostics/          # source location 与诊断信息
├── mcsir/                    # 第一层：计算定义和设备无关调度
│   ├── compute/              # 计算操作、类型约束和结构查询接口
│   ├── schedule/
│   │   ├── ir/               # MSIR 操作、句柄类型和文本格式
│   │   ├── executor/         # 解释执行、句柄映射和失败诊断
│   │   └── transforms/       # 分块、重排等变换实现
│   └── passes/
└── gpu/
    ├── target/               # 所有 GPU target 共用的 TargetInfo/Capabilities API
    ├── mgir/                 # 第二层：所有 GPU 共享的 IR
    │   ├── ir/
    │   ├── schedule/         # GPU 映射策略与可选调度扩展
    │   ├── passes/
    │   └── lowering/         # MCSIR -> MGIR
    └── targets/              # 每个 GPU target 独立封装
        ├── musa/
        │   ├── mmir/         # 第三层：MUSA target IR
        │   ├── lowering/     # MGIR -> MMIR
        │   ├── codegen/
        │   └── runtime/
        └── ptx/
            ├── ir/           # 可选 PTX target IR；可以省略
            ├── lowering/     # 仅使用 PTX target IR 时需要
            ├── codegen/
            └── runtime/
```

### 8.1 共享 IR 基础设施的边界

MCSIR、MGIR 和 target IR 复用同一个通用 IR 引擎，避免重复实现 parser、SSA use-def 链和 Pass Manager。共享的是基础机制，不是各层的操作语义。

共享基础设施包括：

- IR 容器和对象模型：context、module、symbol、operation、region、block；
- SSA 值机制：value、operand、result、use-def 链，以及结构化控制流的 region 参数；
- 通用 type/attribute 基类、存储和注册机制；具体类型定义由对应层扩展；
- extensible operation/type registry，支持 target 或外部模块注册新定义；
- parser/printer 扩展接口、source location 和 diagnostics；
- 通用 verifier 框架、IR walker、rewriter、pass manager 和 analysis manager；
- 通用的内存效果、并行语义等接口；具体操作的效果和约束由所属层提供；
- target-independent 的 target description 接口；具体 GPU 的 limits/capabilities 由 `gpu/targets/<target>` 提供。

不应放进共享核心的内容包括：

- `mc.*` 的计算语义和 `ms.*` 的调度语义；
- `mg.*` 的 GPU 执行、地址空间和同步语义；
- MUSA/PTX 的 intrinsic、专用类型、ABI、target verifier 和 codegen；
- 只对某个后端成立的调度启发式、资源限制和 runtime 实现。

共享核心应保持小而稳定，并支持扩展。新增操作不应要求修改核心 IR 的固定 enum，也不应强迫所有现有 pass 重编译一个大型 visitor。若未来有 accelerator 之外的 IR 用户，可将 `accelerator/ir/` 提升为编译器级共享目录，不改变 MCSIR/MGIR/MMIR 的依赖方向。

每个 target 应可独立注册和构建。MUSA 操作或 codegen 的扩展不应要求修改 PTX 目录。共享 GPU target API 只定义注册、能力查询及 codegen/runtime 接口，不包含任何 target 的专属实现。

### 8.2 仓库外扩展边界（后续阶段）

当前的 operation/type registry 只定义了扩展方向，还不是稳定的插件 ABI。若要让 Agent 或外部 DSL 在主仓库之外新增操作、Pass 或 backend，后续还需定义：

- operation/type/interface schema 的版本与兼容规则；
- 插件注册入口、依赖声明、加载生命周期和错误隔离；
- IR 文本及二进制序列化的版本策略；
- C++ API 与 Python/Rust 等语言之间的稳定 FFI 边界；
- 插件未加载时，IR 的 parse/print/round-trip 和验证行为。

当前扩展机制仅提供进程内显式注册的 C++ 接口。在 IR 对象模型和 interface 稳定前，不承诺跨版本二进制 ABI；跨语言绑定和仓库外 ABI 留待后续阶段，避免过早冻结核心设计。

命名空间建议：

```cpp
namespace mulang::mcsir {}
namespace mulang::mc {}
namespace mulang::ms {}
namespace mulang::mgir {}
namespace mulang::gpu::target {}
namespace mulang::gpu::musa::mmir {}
namespace mulang::gpu::ptx {}
```

GPU 后端的 lowering 关系不是强制所有 target 经过同一个第三层：

```text
MCSIR → MGIR ──┬── MUSA → MMIR → MUSA codegen
               └── PTX → direct codegen 或可选 PTX IR → PTX codegen
MCSIR ─────────── NPU target IR/codegen
```

MCSIR 不能依赖 GPU；MGIR 不能依赖 MUSA。

## 9. 实现范围与验收标准

本文定义的实现范围包括以下端到端能力：

- **MCSIR：** 标量、`?` 动态维度、逐元素加乘、矩阵乘、结构化归约，以及包含迭代轴和访问映射的 `IterationInterface`；MSIR 支持分块和重排。
- **MGIR：** device kernel、launch descriptor、grid/block/thread、全局/工作组/线程私有内存、显式 buffer 布局、结构化 if/for，以及语义明确的 barrier 和 atomic。
- **MUSA MMIR：** MUSA 专用 intrinsic、地址空间、kernel ABI 和设备代码生成。

第一个端到端例子：

```text
C[i] = A[i] + B[i]
```

第二个例子：

```text
C[i, j] = reduce_add(k, A[i, k] * B[k, j])
```

按以下顺序验收：

1. MCSIR 语义正确；
2. 命名计算操作提供有效的 `IterationInterface`；
3. MSIR 对象选择唯一、句柄有效、轨迹可重放，且每步变换通过合法性检查；
4. lowering 正确物化 buffer，并生成 MGIR kernel 和 launch descriptor；
5. MUSA lowering 生成合法 MMIR，device emitter 输出合法 MUSA C/C++；
6. `mcc` 和 runtime 能执行 kernel，结果与参考实现一致。

自动调度 cost model、跨语言稳定插件 ABI、完整 host 程序 IR 和 PTX target 放到后续阶段；先稳定 IR 对象模型和 lowering 契约。
