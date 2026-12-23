# Mulang Tile DSL 设计汇报稿

## 1. 设计目标

Mulang 的 GEMM DSL 需要同时表达三件事：

```text
计算关系       计算什么
存储层级       数据放在哪里
Layout         逻辑坐标如何映射到物理地址
```

设计参考 CuTe 的 `Layout<Shape, Stride>`，采用三条核心规则：

```text
1. gtensor 显式携带存储层级和 Layout
2. Shape + Stride 表达坐标映射，并支持递归结构
3. 跨存储层级的数据搬运使用普通赋值表达
```

源程序保持简洁，GIR 和 MIR 再补充地址计算、线程分工、同步和硬件指令。

### 1.1 渐进式控制

DSL 采用两层编程方式：

```text
基础层    用 gtensor、切片、赋值、for 和 g.mma 表达正确计算
    优化层    用普通 for、stage、slots 和依赖关系控制 Pipeline 执行细节
```

基础层应当能够直接表达朴素 GEMM。编译器根据赋值方向生成合法的存储访问和同步，
用户可以先获得正确实现，再根据性能需要引入 shared memory、双缓冲或多缓冲 Pipeline。

优化层只增加必要的控制信息。用户可以指定 stage 边界、普通 `for` 的迭代范围、槽位
数量、Layout 和存储层级，编译器根据这些信息生成预取、等待和槽位复用依赖。普通循环
和 stage 使用相同的计算语义，因此可以逐步优化同一个 kernel，而不需要改写计算本身。

Pipeline 只在 `@target=musa` kernel 内部形成。用户直接在普通 `for` 的循环体中手写
一个或多个 stage。`stage` 不携带 `for`，也不由编译器自动创建。普通 `for` 负责重复
实例化这些 stage，循环中的 stage 实例共同形成 Pipeline。展开后的 IR 保留用户指定的
stage 边界、存储访问和执行依赖。

## 2. gtensor 的统一表示

设备张量的源程序表示为：

```text
gtensor = dtype + memory_space + (Shape : Stride)
```

示例：

```mulang
A : gtensor[F16, global, [M, K] : [K, 1]];
val a : gtensor[F16, shared, [BM, BK] : [BK, 1]];
val c : gtensor[F32, register, [BM, BN] : [BN, 1]];
```

字段含义如下：

| 字段 | 含义 |
| --- | --- |
| `F16`、`F32` | 元素类型 |
| `global`、`shared`、`register` | 存储层级 |
| `[M, K]` | Shape，逻辑坐标范围 |
| `[K, 1]` | Stride，坐标到物理偏移的步长 |
| `:` | Shape 与 Stride 的配对符号 |

源程序中使用统一的 `gtensor` 类型。编译器内部仍然拆成：

```text
gir.storage    基地址、dtype、存储层级、容量和生命周期
gir.layout     Shape、Stride 和坐标映射
gir.view       storage 与 layout 的组合
```

动态长度和尾块信息作为附加属性保存：

```text
Bounds         运行时有效范围
AccessMode     read、write 或 readwrite
```

## 3. Layout 的含义

CuTe Layout 是一个坐标映射函数：

```text
L : logical_coordinate -> physical_offset
```

Mulang 使用简洁的 Shape 与 Stride 形式：

```mulang
val layout = g.layout([M, K] : [K, 1]);
```

例如：

```text
Shape  = [4, 6]
Stride = [6, 1]
L(i, k) = i * 6 + k
```

访问 `A[i][k]` 时：

```text
[i, k]
  -> Layout([4, 6] : [6, 1])
  -> offset = i * 6 + k
  -> A.base[offset]
  -> load
```

因此 Layout 只负责地址映射，不负责分配存储和数据搬运。

## 4. 递归 Shape 与 Stride

Shape 和 Stride 具有相同的递归结构，可以同时表达 tile 坐标和 tile 内坐标：

```mulang
val A_layout = g.layout(
    [[ceildiv(M, BM), BM], [ceildiv(K, BK), BK]]
    :
    [[BM * K, K], [BK, 1]]
);
```

坐标结构为：

```text
[block_m, inner_m][block_k, inner_k]
```

地址为：

```text
block_m * BM * K
+ inner_m * K
+ block_k * BK
+ inner_k
```

这同时表达了：

```text
block_m、block_k     选择 tile
inner_m、inner_k     选择 tile 内元素
Stride               计算物理地址
```

后续还可以用相同的递归结构表达 warp、lane 和 register 的元素分布。

## 5. Tile、视图与搬运

### 5.1 切片只创建视图

```mulang
val A_tile = A[row0:row0+BM][k0:k0+BK];
```

它表示：

```text
origin = A.layout(row0, k0)
shape  = [BM, BK]
```

`A_tile` 与 `A` 共享同一份数据。创建它不会分配新存储，也不会搬运数据。

### 5.2 赋值触发跨层搬运

```mulang
val a : gtensor[F16, shared, [BM, BK] : [BK, 1]];
val A_tile = A[row0:row0+BM][k0:k0+BK];

a = A_tile;
```

由于 `A_tile` 位于 global memory，`a` 位于 shared memory，编译器自动生成：

```text
global memory load
        ↓
shared memory store
```

写回使用相同语义：

```mulang
C[row0:row0+BM][col0:col0+BN] = c;
```

这表示把 `c` 中的数据写入 `C` 的 global memory 区域。

语义可以概括为：

```text
val tile = A[...];   创建 view，不搬运
shared_tile = tile;  跨层赋值，自动搬运
```

编译器根据两侧的存储层级、Shape、dtype 和 Bounds 生成 load、store、线程分工和边界处理。

## 6. Tile 级矩阵计算

```mulang
g.mma(c, a, b) using g.wmma[16, 16, 16];
```

它表示：

```text
c += a × b
```

其中：

```text
c                 输出累加器
 a                左输入 tile
 b                右输入 tile
[16, 16, 16]      M、N、K 计算形状
```

也就是：

```text
C[16×16] += A[16×16] × B[16×16]
```

`using g.wmma[...]` 指定 tile 计算使用的 WMMA 形状。MIR 或 MUSA 后端可以把它映射到目标硬件的 WMMA/MMA 指令。该语句只描述计算，不负责申请存储和数据搬运。

## 7. GEMM 示例

### 7.1 朴素版本

一个线程负责一个输出元素，输入和输出都直接访问 global memory：

```mulang
@target=musa
def matmul_naive(
    A : gtensor[F16, global, [M, K] : [K, 1]],
    B : gtensor[F16, global, [K, N] : [N, 1]],
) : Tensor[F32, M, N] {
    val C = g.zeros[F32, M, N]();
    val row = g.program_id(0) * g.block_size() + g.thread_id(0);
    val col = g.program_id(1) * g.block_size() + g.thread_id(1);

    if (row < M && col < N) {
        var acc : F32 = 0.0;
        for (k in 0:K) {
            acc = acc + g.cast[F32](A[row][k])
                      * g.cast[F32](B[k][col]);
        }
        C[row][col] = acc;
    }
    return C;
}
```

### 7.2 Tiling 版本

一个 block 负责一个输出 tile，输入 tile 先搬运到 shared memory，累加器位于 register 或 fragment：

```mulang
@target=musa
def matmul_tiled(
    A : gtensor[F16, global, [M, K] : [K, 1]],
    B : gtensor[F16, global, [K, N] : [N, 1]],
) : Tensor[F32, M, N] {
    val C = g.zeros[F32, M, N]();
    val BM = 128;
    val BN = 128;
    val BK = 32;

    val block_m = g.program_id(0);
    val block_n = g.program_id(1);
    val row0 = block_m * BM;
    val col0 = block_n * BN;

    val a : gtensor[F16, shared, [BM, BK] : [BK, 1]];
    val b : gtensor[F16, shared, [BK, BN] : [BN, 1]];
    val c : gtensor[F32, register, [BM, BN] : [BN, 1]];

    g.fill(c, 0.0);
    for (kb in 0:g.ceildiv(K, BK)) {
        val k0 = kb * BK;
        a = A[row0:row0+BM][k0:k0+BK];
        b = B[k0:k0+BK][col0:col0+BN];
        g.mma(c, a, b) using g.wmma[16, 16, 16];
    }

    return C;
}
```

数据流为：

```text
A、B    global memory
 a、b    shared memory
 c       register 或 fragment

A[...] -> a       global 到 shared 的搬运
B[...] -> b       global 到 shared 的搬运
g.mma(c, a, b)    tile 级矩阵乘加
c -> C[...]       写回 global memory
```





### 7.3 普通 for 与 stage

Pipeline 不需要单独的关键字。用户用普通 for 写出迭代空间，再在循环体中放置若干
stage。stage 不携带 for：

~~~text
for (<index> in <range>) {
    stage <name> {
        <operations>
    }

    stage <name> {
        <operations>
    }
}
~~~

普通 for 负责重复执行逻辑迭代，stage 负责给出并行执行建议。一个 stage 内的全部
语句属于同一个并行建议组，编译器优先尝试让这些语句重叠执行。编译器不会从普通语句
猜测 stage，也不会自动拆分、合并或重新划分 stage。

每个 stage 内可以放置完整的操作组：

~~~text
加载       global -> shared
计算       shared -> register 或 fragment
写回       register、fragment -> shared 或 global
~~~

彼此独立的语句属于同一个并行建议组。编译器结合数据依赖、存储冲突、硬件资源和
目标能力做检查。

### 7.4 GEMM 的 Pipeline

一个 stage 表达一组针对不同数据版本的并行建议。最小形式就是：

~~~text
for (i in 0:tiles) {
    stage step {
        g.mma(c, a, b) using g.wmma[16, 16, 16];
        a = A[i + 1];
        b = B[i + 1];
    }
}
~~~

三条语句的对象关系是：

~~~text
aᵢ、bᵢ -> cᵢ             计算当前数据版本
A[i + 1] -> aᵢ₊₁         准备下一数据版本
B[i + 1] -> bᵢ₊₁         准备下一数据版本
~~~

`g.mma(c, a, b)` 读取当前迭代绑定的 `aᵢ`、`bᵢ` 并更新累加器 `c`，后两条赋值生成
`aᵢ₊₁`、`bᵢ₊₁`。
源程序使用连续赋值保持简洁，编译器在内部按迭代生成版本化值。当前计算和下一版本的
加载访问不同对象，因此编译器可以把它们重叠。`i` 是 Pipeline 的逻辑时钟，stage 的
边界、当前版本和下一版本由用户写出。

### 7.5 双缓冲 GEMM

双缓冲使用两个 shared memory 槽位。循环开始前加载第一个 tile，每个 stage 计算当前
槽位，并向另一个槽位加载下一个 tile：

~~~mulang
@target=musa
def matmul_2slot[
    M : Int,
    N : Int,
    K : Int,
](
    A : gtensor[F16, global, [M, K] : [K, 1]],
    B : gtensor[F16, global, [K, N] : [N, 1]],
) : Tensor[F32, M, N] {
    val BM = 128;
    val BN = 128;
    val BK = 32;
    val SLOTS = 2;
    val k_tiles = g.ceildiv(K, BK);
    # 这个示例假设 M、N、K 分别是 BM、BN、BK 的整数倍。

    val C = g.zeros[F32, M, N]();

    val block_m = g.program_id(0);
    val block_n = g.program_id(1);
    val row0 = block_m * BM;
    val col0 = block_n * BN;

    val a : gtensor[
        F16, shared,
        [SLOTS, BM, BK] : [BM * BK, BK, 1]
    ];

    val b : gtensor[
        F16, shared,
        [SLOTS, BK, BN] : [BK * BN, BN, 1]
    ];

    val c : gtensor[
        F32, register,
        [BM, BN] : [BN, 1]
    ];

    g.fill(c, 0.0);

    a[0] = A[row0:row0+BM][0:BK];
    b[0] = B[0:BK][col0:col0+BN];

    for (i in 1:(k_tiles + 1)) {
        stage gemm_step {
            val current = (i - 1) % SLOTS;
            val next = i % SLOTS;
            val next_k = i * BK;

            g.mma(c, a[current], b[current])
                using g.wmma[16, 16, 16];

            if (i < k_tiles) {
                a[next] = A[row0:row0+BM][next_k:next_k+BK];
                b[next] = B[next_k:next_k+BK][col0:col0+BN];
            }

            if (i == k_tiles) {
                C[row0:row0+BM][col0:col0+BN] = c;
            }
        }
    }

    return C;
}
~~~

执行关系为：

~~~text
预加载       tile 0 -> slot 0
i = 1        mma(slot 0) || load(tile 1, slot 1)
i = 2        mma(slot 1) || load(tile 2, slot 0)
i = 3        mma(slot 0) || load(tile 3, slot 1)
...
最后         mma(最后一个 tile) -> C
~~~

### 7.6 三缓冲 GEMM

三缓冲使用三个 shared memory 槽位。循环开始前加载两个 tile。每次 stage 计算当前
槽位，同时向两个位置之后的槽位加载下一个 tile：

~~~mulang
@target=musa
def matmul_3slot[
    M : Int,
    N : Int,
    K : Int,
](
    A : gtensor[F16, global, [M, K] : [K, 1]],
    B : gtensor[F16, global, [K, N] : [N, 1]],
) : Tensor[F32, M, N] {
    val BM = 128;
    val BN = 128;
    val BK = 32;
    val SLOTS = 3;
    val k_tiles = g.ceildiv(K, BK);
    # 这个示例假设 M、N、K 分别是 BM、BN、BK 的整数倍。

    val C = g.zeros[F32, M, N]();

    val block_m = g.program_id(0);
    val block_n = g.program_id(1);
    val row0 = block_m * BM;
    val col0 = block_n * BN;

    val a : gtensor[
        F16, shared,
        [SLOTS, BM, BK] : [BM * BK, BK, 1]
    ];

    val b : gtensor[
        F16, shared,
        [SLOTS, BK, BN] : [BK * BN, BN, 1]
    ];

    val c : gtensor[
        F32, register,
        [BM, BN] : [BN, 1]
    ];

    g.fill(c, 0.0);

    a[0] = A[row0:row0+BM][0:BK];
    b[0] = B[0:BK][col0:col0+BN];

    if (k_tiles > 1) {
        a[1] = A[row0:row0+BM][BK:BK+BK];
        b[1] = B[BK:BK+BK][col0:col0+BN];
    }

    for (i in 1:(k_tiles + 1)) {
        stage gemm_step {
            val current = (i - 1) % SLOTS;
            val next = (i + 1) % SLOTS;
            val next_k = (i + 1) * BK;

            g.mma(c, a[current], b[current])
                using g.wmma[16, 16, 16];

            if (i + 1 < k_tiles) {
                a[next] = A[row0:row0+BM][next_k:next_k+BK];
                b[next] = B[next_k:next_k+BK][col0:col0+BN];
            }

            if (i == k_tiles) {
                C[row0:row0+BM][col0:col0+BN] = c;
            }
        }
    }

    return C;
}
~~~

执行关系为：

~~~text
预加载       tile 0 -> slot 0，tile 1 -> slot 1
i = 1        mma(slot 0) || load(tile 2, slot 2)
i = 2        mma(slot 1) || load(tile 3, slot 0)
i = 3        mma(slot 2) || load(tile 4, slot 1)
i = 4        mma(slot 0) || load(tile 5, slot 2)
...
最后         mma(最后一个 tile) -> C
~~~

两个版本都由 `for + stage` 形成 Pipeline。循环从 1 开始，是因为 tile 0 已经在循环前
预加载。`i` 表示当前正在完成的 tile 数量，当前 tile 的逻辑编号是 `i - 1`。`SLOTS`
表示 shared memory 缓冲槽位数量，`stage gemm_step` 表示用户手写的并行建议组。双缓冲
在当前计算时加载下一个 tile，三缓冲在当前计算时加载两个位置之后的 tile。槽位再次使用
前，编译器需要确认前一个 MMA 已经完成读取。

### 7.7 stage 的并行规则

一个 stage 内的语句属于同一个并行建议组。用户通过数据版本表达流水关系：当前
版本被计算时，下一版本可以装入不同对象。编译器根据依赖、槽位和硬件资源检查：

~~~text
当前版本：a[i]、b[i] -> c
下一版本：A[i + 1]、B[i + 1] -> a[i + 1]、b[i + 1]
并行建议：g.mma(c, a[i], b[i]) || load(a[i + 1], b[i + 1])
~~~

编译器需要满足以下依赖：

~~~text
A[i]、B[i] -> a[i]、b[i] -> g.mma(c, a[i], b[i]) -> c
~~~

`a[i + 1]` 和 `b[i + 1]` 的写入必须等待对应物理槽位释放。用户提供版本关系，
编译器负责把版本关系转换成等待和同步。

### 7.8 多个 stage 的写法

一个普通 `for` 中可以放置多个用户明确指定的 stage。每个 stage 都必须由用户写出，
每个 stage 内的语句共同构成一个完整的并行建议组。多个 stage 只有在 kernel 中确实
存在多条独立数据流时才需要。每条数据流都使用 Mulang
已有的赋值和 `g.mma` 语句。下面假设 `A0`、`B0`、`A1`、`B1` 以及对应的 shared
缓冲区和累加器已经按 7.5 节声明：

~~~mulang
for (i in 0:k_tiles) {
    stage gemm_ab {
        val current = i % STAGES;
        val next = (i + 1) % STAGES;
        val next_k = (i + 1) * BK;

        g.mma(c0, a0[current], b0[current])
            using g.wmma[16, 16, 16];

        if (i + 1 < k_tiles) {
            a0[next] = A0[row0:row0+BM][next_k:next_k+BK];
            b0[next] = B0[next_k:next_k+BK][col0:col0+BN];
        }

        if (i + 1 == k_tiles) {
            C0[row0:row0+BM][col0:col0+BN] = c0;
        }
    }

    stage gemm_xy {
        val current = i % STAGES;
        val next = (i + 1) % STAGES;
        val next_k = (i + 1) * BK;

        g.mma(c1, a1[current], b1[current])
            using g.wmma[16, 16, 16];

        if (i + 1 < k_tiles) {
            a1[next] = A1[row0:row0+BM][next_k:next_k+BK];
            b1[next] = B1[next_k:next_k+BK][col0:col0+BN];
        }

        if (i + 1 == k_tiles) {
            C1[row0:row0+BM][col0:col0+BN] = c1;
        }
    }
}
~~~

`gemm_ab` 和 `gemm_xy` 是用户明确写出的两个并行建议组。编译器依据两组数据流的
读写依赖安排它们的重叠，保留用户写出的 stage 边界。一个普通 GEMM kernel 只需要
7.5 节的 `gemm_step`。

编译器不会因为存在多个 stage 而自动改变用户指定的阶段边界。它只检查：

~~~text
stage 名称是否唯一
stage 内部操作的 dtype、Shape 和 Stride 是否匹配
global、shared、register 之间的赋值是否合法
槽位是否在上一次读取完成后复用
循环边界和尾块访问是否安全
归约累加器是否保持正确依赖
~~~

用户决定 for 的范围、stage 数量、每个 stage 的内容、stage 的排列、Layout 和存储~
层级。编译器负责将这些显式声明转换为 Pipeline IR、MIR 和最终的 MUSA 执行序列。

## 8. 编译器中的分层

```text
Mulang AST
    ↓ 复用前端完成解析和类型检查
CSIR
    保存算子计算关系
    ↓ conversion pass
GIR
    加入 Storage、Layout、View、赋值搬运和 tile 计算
    ↓ conversion pass
MIR
    加入具体地址计算、线程映射、MMA 和同步
    ↓ accel-llc
MUSA kernel
```
