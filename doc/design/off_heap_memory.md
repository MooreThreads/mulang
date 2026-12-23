# 堆外存储与跨任务资源能力

本文描述大型 Tensor、权重文件、设备内存和 native 资源的堆外存储，以及这些资源跨任务共享时使用的句柄和能力模型。它是[并发隔离](concurrency.md)、[任务接口](task_api.md)和[Tensor](tensor.md)设计的补充。引用携带所有权、shared 强制只读、可变所有权通过 move 转移的规则已确定；Host Tensor 堆外数据、显式 Resource[T]、shared/move 传递与 resident owning pin 已实现。`borrow` 是否提供及其契约待讨论。

## 已确定的引用传递规则

- 跨任务发送资源引用时同时传递或建立受检查的所有权，接收方取得有效的拥有型句柄。shared 的生命周期由存活的共享引用维护，不依赖“发送方必须一直存活”的借用约定。
- shared 是对底层资源的强制只读约束。发送方、接收方及同一资源的其他别名、Tensor view、native/GPU 访问路径均不能保留写权限；不能只把接收句柄标为只读而让发送方继续写。建立 shared 前必须确保可写别名已被排除或失效。
- 可变资源跨任务传递必须使用 move 转移独占所有权。同一时刻只有一个拥有写权限的所有者，发送成功后发送方及其原所有权下的别名失效。
- move 一个 shared 引用仍然只读，不能因此重新取得写权限。需要独立可变数据时，显式 clone 为新资源，再按独占所有权使用或 move。
- borrow 不属于当前已确定接口；不以 borrow 为首版共享或生命周期管理的前提。

## 目标

- 大型权重、checkpoint、训练缓冲和 GPU/resident 资源不进入 GC 堆，不参与 GC 扫描、搬动或按对象深拷贝。
- 跨任务共享资源使用不可伪造的句柄和能力，而不是裸指针、普通 Int 或共享可变对象引用。
- 普通结构、数组、record 和消息载荷仍保持现有的深拷贝隔离规则；资源能力是独立的、显式的传递方式，不把普通消息悄悄变成共享。
- 明确资源的所有权、释放、预算和线程/设备亲和性，避免 use-after-free、数据竞争和泄漏。

## 非目标

- 不用一套新的通用 GC 堆替代现有 Heap。GC 仍管理小的控制对象、类型元数据和资源句柄。
- 不把所有资源都变成自动深拷贝。GPU 显存、常驻区和窗口句柄不可复制，也不应复制。
- 不取消普通任务的全局访问检查和消息深拷贝。
- 不通过资源句柄恢复“特权线程”。普通任务仍不能直接读写主运行时的数据全局；共享资源必须作为显式能力传入。

## 现状

- Host Tensor 使用堆外 TensorBuffer。`Resource[T]` 保留 GC 可跟踪的隐藏载荷，另有 ResourceState 记录 Runtime、generation、owner、shared/closed、预算和 native pin。TensorBuffer 维护访问状态，Tensor descriptor 记录访问世代，因此往返 move 也不会恢复旧别名权限。
- `task.own` 支持 Host Tensor 与 resident Value；`task.share` 还支持可冻结的普通对象图。`task.get` 投影经过校验的值，`task.move` 创建待提交凭证，`task.close_resource` 释放拥有型句柄。shared 的所有存活引用维持存储；独占关闭、任务退出和队列丢弃释放资源及预算。普通数据的消息深拷贝没有改变。
- resident Registry 已由 thread_local 改为受锁保护的进程注册表。VM 以 NativeHandle 封装 native ABI 的 ID，检查所属 Runtime、任务、generation 和端点角色，裸 Int 不能获得访问权。resource pin 持有来源 Region；同一 Storage 在多个 Region 的资源引用分别建立 pin。显式 close 遇到有效 pin 返回 ResourceBusy；任务退出请求延迟关闭，pin 排空后释放。
- shared resident Storage 在后端也被标记为只读，覆盖 retain/reshape/slice 等别名。GPU 操作在受保护的上下文中排序并在返回前同步，pin 保证执行期间存储和 context 存活；设备/index 不匹配时拒绝执行。当前实现采用保守的串行顺序，多 stream 优化后置。
- Runtime 默认独立资源预算为 512 MiB / 16384 个 capability，通过 MULANG_RESOURCE_BYTES / MULANG_RESOURCE_HANDLES 配置。native Storage identity 去重计量，完成态任务、未消费 owning 消息和失效句柄均有释放路径。
- 旧 `spawn_shared` 已迁到内部 Resource 路径。语言级 borrow、旧 Packed registry 的跨任务传递以及 UI capability 尚未开放；具体 API 与测试边界见[任务接口](task_api.md)。

## 分层模型

### Storage

`Storage` 表示一块堆外数据，由独立资源分配器管理：

```text
Storage
  data          malloc / aligned_alloc / mmap / pinned / device pointer
  bytes         数据字节数
  kind          Host / Mapped / Pinned / Device
  refcount      共享计数
  immutable     只读资源为 true
  owner         Runtime / Region / Device context
  affinity      允许访问的线程、设备或执行器
```

要求：

- Storage 不包含可移动的 GC 指针；数值、字符串字节和资源描述均不在 GC 堆内。
- 只读权重使用 `mmap` 或只读 host Storage，可被多个任务共享，不复制。
- 可变 Tensor 使用独占 Storage；需要独立副本时显式 `clone`，不能靠消息默认复制。
- GPU/resident 资源沿用设备的 `Region`/`Value` 分配，但纳入统一 Storage 和句柄表。
- Storage 的字节数独立计量，不进入 GC 预算；资源预算按 Runtime 和任务分别统计。

### ResourceHandle

GC 堆内只保留一个小的句柄对象或句柄描述：

```text
ResourceHandleObj
  storage       指向 Storage 的受控引用
  kind          HostTensor / Region / DeviceBuffer / UIHandle
  generation    防止旧句柄复用
  rights        Read / Write / Move / Close
  ownership     Unique / SharedReadOnly
  owner         独占所有者，或当前共享引用的持有者
  affinity      设备、线程或主线程限制
```

capability 的身份、owner 和预算归 Runtime 管理；当前 native Storage 表在进程内同步共享，访问必须经过 VM 的 Runtime 世代与权限检查，不能直接暴露其整数 ID，也不再使用 `thread_local`：

- `id -> ResourceHandleObj/Storage`
- 句柄 id 只作为查找键，不作为裸指针；用户不能通过构造 record/Int 伪造有效能力。
- `close` 释放当前句柄持有的所有权并使该句柄失效；其他有效的 shared 所有权继续维持存储。资源实例最终释放或句柄槽复用时更新 generation，旧句柄访问返回 `ResourceClosed` 类错误。
- 句柄可以作为消息载荷的显式能力传递；GC 只扫描句柄，不扫描数据。

### 传递策略

资源能力必须显式选择传递语义；以下名字描述语义，最终 API 拼写另行确定：

| 策略 | 语义 | 适用 |
| --- | --- | --- |
| `share` | 建立拥有型 shared 引用；所有持有者只能读，存活引用共同维护生命周期 | 权重、只读模型、checkpoint 视图 |
| `move` | 转移引用携带的所有权，发送方及原所有权下的别名失效；可变资源必须独占，shared 引用转交后仍只读 | 可变 Tensor、独占 checkpoint、临时大缓冲 |
| `clone` | 显式复制数据，生成独立 Storage | 小对象或确实需要独立可变副本 |

- `share` 要求底层 Storage 不可变，不能通过锁、native 写入或隐藏的可写别名绕过 shared 只读约束。
- `move` 转移所有权并保留权限约束，不能把 shared 提升为可写；发送方原所有权下的后续访问返回 `ResourceMoved`。
- 所有权转移以消息成功发布为提交点：失败、取消或 `SendWouldBlock` 发生在发布前时，发送方仍持有原所有权。成功发布后由队列持有待交付资源，接收时交给接收方；未被接收的消息在关闭或清理时释放所持资源。
- `borrow` 是否开放、借用期限与退出规则均待讨论，不能作为已实现或已确定的传递策略使用。
- 普通标量、String、Array、Tuple、record 仍按深拷贝规则处理；资源句柄不经过普通深拷贝器，避免“复制句柄、共享数据”的伪深拷贝。

## GC 与生命周期

- GC 扫描 ResourceHandleObj，不扫描 Storage 数据；数据不会因 GC 搬动而改变地址。
- ResourceHandleObj 可以持有 Storage 的引用计数；句柄不可达时通过延迟释放队列减少计数。
- 不能在 GC 线程中直接做阻塞的 GPU 同步、文件关闭或 native 回调；释放动作排队到安全点或专用资源线程。
- 提供确定性 `close`/`release`；finalizer 只作为兜底，不承担业务顺序。
- 独占 owner 任务结束时回收仍持有的资源；已 move 的资源由新 owner 管理。shared 持有者结束时释放自己的引用，底层数据在最后一个有效共享引用释放后才可回收。
- 需要泄漏诊断：按 kind/owner/bytes 统计未释放资源，测试环境可报告泄漏。

## 线程、设备和 UI 亲和性

资源句柄不等于线程安全。必须记录并检查：

- 只读 host/mapped Storage 可由多个任务并发读。
- 可变 host Storage 由独占所有者访问，跨任务写权限通过 move 转移；shared 的只读约束不因存在锁而改变。
- GPU 资源绑定设备、context 和 stream；跨任务共享必须遵守后端线程/流规则，不能把一个线程的 context 直接给另一个线程使用。
- Region 关闭须遵守存活的 shared 所有权和设备操作完成约束，不能释放仍被有效 shared 引用持有的底层存储；拒绝关闭还是延迟释放的具体接口待定。
- UI/display/font 句柄仍受主线程限制；资源句柄只解决生命周期，不解除 SDL 的线程归属要求。后台任务通过消息请求主线程执行 UI 操作。
- native 资源句柄不能仅凭 Int 编号绕过隔离；需要 Runtime 级句柄校验和访问权限检查。

## 预算与错误

资源预算与消息预算分开：

- `ResourceBudget` 记录单任务/单 Runtime 的堆外字节数、设备字节数和句柄数。
- 队列预算只计算消息头、普通数据和句柄描述，不把底层大 Storage 字节重复计入每条消息。
- 资源分配失败返回明确错误：`ResourceOutOfMemory`、`ResourceClosed`、`ResourceMoved`、`ResourceBusy`、`ResourceWrongDevice`、`ResourceAccessDenied` 等。
- `TaskOptions` 可包含资源预算；需要传入的资源能力通过 initial 或显式 capability 消息提供，默认值保守，不允许无限分配。

## 与任务 API 的关系

- 任务消息的普通 `In`/`Out` 数据仍深拷贝；资源能力作为单独的 `Resource`/`Capability` 类型进入消息或 initial。
- `spawn`/`spawn_value` 可以接收资源能力；`TaskOptions` 指定资源预算；传递策略由 initial 或消息显式选择。
- 过渡实现 `spawn_shared` 直接传递 initial 引用，不校验 rights/owner，也不强制只读；正式 shared 需要拥有型句柄和对所有写路径的检查，不能沿用调用方自行保证只读的约定。
- `Task`/`Context` 的句柄不能伪装成普通 record；资源句柄也不能伪装成普通 Int。
- 不提供特权线程，也不允许普通任务直接访问主运行时的数据全局。需要共享只读模型时，由主线程显式 share；需要转交可变资源时使用 move；需要 UI 时通过主线程命令队列。
- 资源层是任务 API 的前置能力：没有资源能力，`In`/`Out` 只能复制普通数据；有了资源能力，大型模型和 GPU 资源才有安全的跨任务路径。

## 与 Othello 的关系

Othello 的默认 checkpoint 约 61 MiB，Host 权重和 `Model` 中的 GPU/resident `Value` 远大于消息预算。目标形态：

- checkpoint 走 `mmap`/只读 Storage 或 native 后台加载，不复制进 GC 堆；
- Host 权重放在堆外 Storage，上传 GPU 后可释放 host 副本；
- 主线程持有 `Region` 和模型能力；
- 搜索 worker 持有 shared 只读模型能力，只传棋盘和小结果；
- UI 仍在主线程，通过命令/消息更新；
- 退出时先结束 worker、释放各自的 shared 引用，再按资源生命周期协议关闭 Region。

当前 Othello 使用 `tensor.load_bg` 的 native 线程完成后台加载，这是 resource layer 落地前的合理过渡；它不经过 `std.task`，也不验证任务 API。

## 实施顺序

1. **Host Tensor Storage 堆外化（已完成第一版）**
   - `TensorStorageObj` 的数值区已移到共享 `TensorBuffer`；
   - GC 只保留 `TensorObj`/Storage 描述符，搬动时共享 buffer；
   - `clone` 显式复制，普通视图共享 buffer；
   - 仍待补资源预算、owner/rights 和延迟释放统计。

2. **Runtime 资源句柄表**
   - 句柄、generation、rights、owner、refcount；
   - GC 句柄对象和延迟释放；
   - 统一 resident 的 thread-local registry，使 Region/Value 可以跨任务显式传递。

3. **任务能力传递**
   - `In`/`Out` 增加 Resource 能力；
   - `TaskOptions` 资源预算；
   - 普通消息仍深拷贝，资源消息显式 share 或 move，独立副本使用 clone；
   - shared 强制只读，move 以成功发布为所有权提交点；borrow 留待后续讨论；
   - 父子生命周期、join、取消和资源释放协调。

4. **GPU/UI 与 Othello 集成**
   - 设备/context/stream 亲和性；
   - 主线程命令队列；
   - 用 Othello 的后台加载、搜索 worker 和 CPU/GPU 推理验证；
   - 保持 native 加载路径作为 fallback。

5. **安全与运维**
   - 句柄伪造/旧句柄/关闭后访问测试；
   - 资源预算和泄漏统计；
   - 并发读写与 GC 压力测试。

## 待定问题

- checkpoint 解析器能否直接写入 mmap/Storage，避免中间 host 副本。
- 是否提供 borrow；若提供，如何约束借用期限、owner 退出、取消及资源关闭。
- `Region` 的 context/stream 能否在 capability 检查后跨任务使用，还是必须由所属执行器串行提交。
- 从独占资源建立 shared 时，类型系统与运行时如何排除全部可写别名；shared 不因 COW 或引用计数变化自动变回可写。
- 存活 shared 引用下的 Region 关闭策略：拒绝关闭还是延迟释放。
- 句柄循环引用、owner 任务退出和延迟释放的边界。
- 资源预算默认值及是否允许任务申请新的设备内存。
- UI 命令队列与主线程任务调度的统一接口。
