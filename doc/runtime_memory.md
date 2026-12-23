# MuLang Runtime Memory Design

本文档定义 MuLang VM 的运行时内存设计，重点讨论以下问题：

- VM 是否继续使用“统一对象引用”作为值表示
- 如何支持堆外原始内存
- `RawBuffer` 应如何与 GC 交互
- 为什么堆外资源应通过 registry 管理，而不是直接依赖 VM 对象地址

本文档默认 MuLang VM 采用如下基本策略：

- VM 寄存器和普通值槽位中统一存放对象引用
- 大块原始数据可以存放在 VM heap 之外
- 外部资源的释放由 GC 标记结果驱动，但资源本身不进入 copying heap

## 设计目标

- 保持 VM 值模型简单统一
- 允许大块原始数据不进入 VM heap
- 支持未来推理引擎场景，例如模型权重加载与 GPU copy
- 避免因 moving GC 导致外部资源生命周期混乱
- 允许显式释放与 GC 自动回收并存

一句话概括：

- VM 内部传递对象引用
- 大块数据在堆外存放
- 外部资源通过单独的 mark-sweep registry 管理

## 核心结论

`RawBuffer` 有两层概念，必须分开：

1. VM heap 中的 `RawBufferObj`
2. 堆外的真实资源条目 `ExternalResourceEntry`

更准确地说：

- `RawBufferObj` 可以是普通 GC 对象
- 真正需要按 mark-sweep 生命周期管理的是“外部资源条目”

因此不建议说：

- “`RawBuffer` 对象本身必须进入独立 mark-sweep heap”

更建议说：

- “`RawBuffer` 包装对象是普通 VM 对象，但它指向的外部资源通过 registry 做标记与清扫”

## 为什么不能只靠 copying GC

如果外部资源完全依附在某个 copying GC 对象本体上，会有几个问题：

- 对象地址在 GC 后不稳定
- 死对象可能留在 from-space，之后整体丢弃，不适合在对象本体上做析构逻辑
- 外部资源释放逻辑会被 GC 内部细节强耦合
- moving GC 和资源回收的边界不清晰

真正需要判断的是：

- “这份外部资源是否仍被活的 VM 对象引用”

这个问题适合用单独的 registry 来回答，而不是依赖对象是否被复制或对象地址是否保留。

## 总体结构

推荐的关系如下：

```text
VM object graph
  RawBufferObj ----resource_id----> ExternalResourceTable[resource_id]
                                       |
                                       +--> raw host memory
                                       +--> mmap region
                                       +--> pinned host memory
                                       +--> device memory handle
```

这里有三个重要约束：

- VM 中始终只保存对象引用，不直接暴露裸地址值
- `RawBufferObj` 只保存稳定的 `resource_id`
- 外部资源条目不依赖 VM 对象地址稳定

## 值模型

本文档假设 VM 延续“统一对象引用”路线。

也就是说：

- `Int`
- `Float`
- `Double`
- `String`
- `Array`
- `Tuple`
- `Record`
- `Variant`
- `Closure`
- `RawBuffer`

都表现为 VM 对象引用。

这样做的收益是：

- 寄存器模型简单
- 调用约定简单
- GC root 扫描简单
- 不需要为每种值单独设计寄存器类和 ABI

代价是：

- 标量值也会成为对象

但这不妨碍同时支持堆外数据，因为堆外数据由 `RawBufferObj` 间接表示。

## RawBufferObj

`RawBufferObj` 是 VM heap 中的普通对象，建议至少包含：

- `resource_id`
- `view_offset`
- `view_size`
- `flags`

如果切片语义放到单独对象中，也可以让 `RawBufferObj` 只保留：

- `resource_id`

更完整的 view 信息交给上层 `ByteView` 或 `TensorStorage`。

### 为什么只保存 resource_id

这是为了把 VM 对象生命周期与外部资源生命周期解耦。

优点：

- `RawBufferObj` 可以被 moving GC 移动
- `ExternalResourceEntry` 的身份保持稳定
- GC 标记时只需从对象找到资源条目
- sweep 时不需要回头修改 VM 对象地址

## ExternalResourceTable

推荐运行时维护一张独立表：

```text
ExternalResourceTable : resource_id -> ExternalResourceEntry
```

每个 `ExternalResourceEntry` 建议包含：

- `marked`
- `data`
- `size`
- `alignment`
- `flags`
- `kind`
- `deleter`
- `deleter_ctx`

### 字段建议

#### `marked`

GC 本轮是否确认该资源仍存活。

#### `data`

堆外数据起始地址。

#### `size`

字节数。

#### `alignment`

对齐要求，便于后续做高性能 host allocation。

#### `flags`

建议至少支持：

- `Owned`
- `ReadOnly`
- `MappedFile`
- `PinnedHost`
- `External`
- `DeviceMemory`
- `Disposed`

#### `kind`

表示资源类型，例如：

- host malloc
- mmap file
- pinned host memory
- GPU device allocation

#### `deleter`

资源释放函数。

#### `deleter_ctx`

资源释放所需上下文。

## 为什么使用 registry

registry 的核心价值在于：

- 外部资源的 identity 稳定
- sweep 阶段可以统一处理释放逻辑
- moving GC 不需要理解各种外部资源实现细节

如果没有 registry，而是让 `RawBufferObj` 自己持有 `data + deleter`，那么：

- copying GC 需要考虑对象迁移后如何可靠触发资源释放
- finalization 容易和对象地址、GC 世代、from-space 细节耦合
- 资源统计与调试也更难做

registry 则天然适合做：

- mark bit
- 外部内存记账
- 统一 sweep
- 调试和泄漏排查

## GC 交互模型

### 基本原则

- VM heap 对象按普通 GC 规则管理
- 外部资源条目按 mark-sweep 规则管理

换句话说：

- copying / generational GC 可以继续管理普通对象
- 外部资源表在每次 GC 时单独做一轮标记与清扫

### 标记流程

建议流程如下：

1. 清空所有 `ExternalResourceEntry.marked`
2. 开始普通 VM 对象图标记
3. 当 GC 遇到 `RawBufferObj(resource_id)` 时：
   - 标记 `RawBufferObj` 自身
   - 将 `ExternalResourceTable[resource_id].marked = true`
4. 继续遍历其他 VM 对象

### 清扫流程

普通 VM 对象完成本轮 GC 后，再扫资源表：

1. 从头遍历 `ExternalResourceTable`
2. 对于 `marked = false` 且尚未释放的条目：
   - 调用 `deleter`
   - 释放堆外资源
   - 清空该 slot 或回收到 free list
3. 对于 `marked = true` 的条目：
   - 保留
   - 将 `marked` 重置，供下一轮 GC 使用

这正是“外部资源走 mark-sweep”的含义。

### 一个重要区分

不是 `RawBufferObj` 本身用 mark-sweep。

而是：

- `RawBufferObj` 是普通 GC 对象
- `ExternalResourceEntry` 是单独 sweep 的资源记录

这个区分很关键。

## 为什么这与 moving GC 兼容

如果 VM 以后采用 copying / compacting / generational moving GC，这套结构仍然成立，因为：

- 会移动的是 `RawBufferObj`
- 不移动的是 `ExternalResourceEntry`
- 更不移动的是 `ExternalResourceEntry.data`

GC 在对象搬迁后，只需要保证：

- 新位置上的 `RawBufferObj.resource_id` 仍然正确

不需要修改：

- 资源条目 id
- 堆外数据地址

因此 moving GC 与外部资源管理不会互相干扰。

## 为什么不建议把裸地址直接放进 VM 寄存器

不建议让 MuLang 代码直接拿到：

- 任意裸指针
- interior pointer
- `buffer + offset` 形式的地址值

原因：

- 生命周期难以追踪
- moving GC 难以建模
- 越界与别名分析复杂
- FFI 与 GPU API 容易被误用

更稳的方式是：

- VM 内一律传对象引用
- 裸地址只存在于 runtime 内部
- 需要外部访问时，通过受控 builtin / FFI API 暴露

## View 对象

`RawBuffer` 只是“拥有或引用一块外部内存”。

如果以后要做：

- 切片
- dtype 解释
- shape / strides
- tensor view

建议单独引入上层对象：

- `ByteView`
- `TensorStorage`
- `Tensor`
- `GpuBuffer`

推荐关系：

```text
RawBufferObj
  -> ExternalResourceEntry

ByteView
  -> RawBufferObj + offset + length

TensorStorage
  -> RawBufferObj + dtype + shape + strides + offset
```

这样做的好处是：

- 底层资源拥有者与逻辑 view 分离
- 多个 tensor/view 可共享一份底层数据
- GPU copy 时可以直接从底层 buffer 读取

## 释放策略

只靠 GC finalization 不够。

原因是：

- 模型权重可能很大
- GPU buffer 可能很贵
- 运行时不能总等下一次 GC 才释放

因此建议同时支持两种释放方式：

### 1. 自动释放

当 `RawBufferObj` 不再可达时：

- 本轮 GC 不会标记对应资源条目
- sweep 阶段自动调用 `deleter`

### 2. 显式释放

提供受控 API，例如：

- `raw_dispose(buf)`
- `gpu_free(buf)`

显式释放后：

- 对应 `ExternalResourceEntry` 立即进入已释放状态
- 后续再访问该对象时报 runtime error

建议条目保留 `Disposed` 标志，用于防止 double free。

## 外部内存记账

如果 VM 只看自身 heap 大小，就无法感知：

- wrapper object 很小
- 但外部资源可能已经占了数 GB

因此建议 runtime 单独维护：

- `vm_heap_bytes`
- `external_bytes`

每个 `ExternalResourceEntry` 注册与释放时都更新 `external_bytes`。

这样 GC 与资源调度策略才能看到真实内存压力。

进一步可以引入阈值，例如：

- VM heap 超阈值触发 GC
- external bytes 超阈值也触发 GC

## 支持的资源类型建议

第一版建议至少考虑以下几类：

### HostOwned

- 由 runtime 分配
- 例如 `malloc` / `aligned_alloc`
- 由 registry 负责最终释放

### MappedFile

- 通过 `mmap` 或等价机制映射文件
- 适合只读模型权重
- 避免文件加载后的额外复制

### PinnedHost

- page-locked host memory
- 方便 GPU DMA
- 更适合推理引擎场景

### DeviceMemory

- GPU 侧内存
- deleter 可能是 CUDA / ROCm / Vulkan / Metal 的释放接口

### ExternalBorrowed

- runtime 不拥有该内存
- sweep 时不做释放
- 只做生命周期跟踪和安全检查

## 推理引擎场景

这套设计适合未来用 MuLang 做推理 runtime 的原因是：

- 权重可以直接以 `mmap` 或 raw buffer 形式载入
- 不需要先复制进 VM heap
- 上层 tensor view 可直接引用底层数据
- copy 到 GPU 时直接读取 `ExternalResourceEntry.data`

典型流程可以是：

1. `raw_mmap(path)` 得到 `RawBufferObj`
2. `tensor_from_buffer(...)` 构造 `TensorStorage`
3. `gpu_copy_from_host(tensor)` 直接将底层 bytes 传到 GPU

中间不需要把权重重新编码成 VM heap 的 element-by-element 对象数组。

## 线程与并发的注意事项

如果未来 VM 支持多线程，resource table 需要考虑：

- `marked` 的并发访问
- explicit dispose 与 GC sweep 的竞争
- deleter 是否可重入

第一版若仍是单线程 VM，可以先不引入复杂同步，但建议在接口上保留：

- 资源状态检查
- 一次性释放保证

## 一个推荐的数据结构示意

```cpp
struct RawBufferObj : Obj {
  uint32_t resource_id;
};

struct ExternalResourceEntry {
  bool in_use;
  bool marked;
  uint32_t flags;
  uint32_t kind;
  void* data;
  uint64_t size;
  uint32_t alignment;
  void (*deleter)(void* ctx, void* data, uint64_t size);
  void* deleter_ctx;
};
```

其中：

- `resource_id` 是稳定句柄
- `in_use` 表示 slot 是否有效
- `marked` 是本轮 GC 标记位

## 典型 GC 伪流程

```text
collect_gc():
  clear_all_resource_marks()
  mark_vm_roots()
  trace_vm_object_graph()
  evacuate_or_sweep_vm_heap()
  sweep_external_resources()
```

其中：

```text
mark_object(obj):
  if obj is RawBufferObj(id):
    mark resource_table[id]
  trace obj fields normally
```

以及：

```text
sweep_external_resources():
  for each entry in resource_table:
    if !entry.in_use:
      continue
    if entry.marked:
      entry.marked = false
      continue
    call entry.deleter(...)
    free entry slot
```

## 非目标

本文档不试图定义：

- 完整 FFI 设计
- Tensor 算子语义
- GPU backend API
- 多线程 GC 细节

这里只定义运行时内存模型的基本边界。

## 总结

这套方案的关键原则是：

- VM 中统一使用对象引用
- 堆外大块数据不进入 VM heap
- `RawBufferObj` 只是 wrapper
- 真正的堆外资源由 `ExternalResourceTable` 管理
- 资源条目的生命周期按 mark-sweep 处理
- 这与 moving GC 并不冲突

如果后续 MuLang 要承载推理引擎、模型权重加载、GPU copy 之类的任务，这套设计会比“所有数据都进入 VM heap”稳得多，也更接近实际高性能 runtime 的做法。
