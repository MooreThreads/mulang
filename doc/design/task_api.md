# Mulang 多线程任务接口与全局变量隔离草案

建议以 `std.task` 提供多线程编程接口：用命名函数启动任务，通过有类型的输入和输出消息通信，用显式操作取消和等待任务。普通结构、数组、record 和消息载荷继续遵守[消息深拷贝规则](concurrency.md)；大型权重、GPU/resident 资源和 native 句柄通过显式的[堆外存储与资源能力](off_heap_memory.md)传递，不把普通消息悄悄变成共享。

**已确定的默认规则是：普通隔离任务实际执行到全局数据读写时，运行时报错。不提供特权线程，也不存在可授予普通任务的“主运行时全局访问模式”；普通任务不能访问主运行时的数据全局。** 需要共享模型、Region、设备缓冲或 UI 资源时，由资源 owner 显式传递 Resource capability，而不是授予宽泛权限。命名函数代码与全局数据绑定分开处理，调用 helper 本身不构成违规。

默认运行时拦截和普通消息深拷贝已确定。M2/M3 已实现默认全局访问拦截、基础任务运行时、临时 `std.task` 指令和父子任务双向通道；泛型 In/Out、Host Tensor 堆外存储、StartResult、Resource[T] 和 shared/move 已实现；保留兼容接口，最终命名仍可继续收敛。已确定规则与本草案的关系见[基础规范第 4.5 节](../mulang_spec.md#45-跨任务传递与消息隔离)。示例使用 `mulang-design` 标记，不能直接作为当前可运行程序。

## 当前实现状态（C++ 编译器 / VM）

当前实现提供泛型父子通道、结构化启动结果、拥有型资源传递和任务生命周期管理。C++ 编译器直接生成 MLBC 1.4 指令，无需自举编译器。旧 `spawn` / `spawn_with` / `join:Int` / `send:Bool` 仍保留；新程序可使用以下接口。

| 接口 | 当前行为 |
| --- | --- |
| `spawn_result(entry, initial)` | 返回 `StartResult[In, Out]`：`TaskStarted(handle)` 或 `TaskStartFailed(error)` |
| `spawn_with_result(entry, initial, options)` | 可配置队列；配置错误、初始载荷错误、活动任务上限及线程启动错误通过结果报告 |
| `spawn_shared_result(entry, initial)` | 兼容 shared initial：内部建立 Resource capability，再在子任务中投影只读值 |
| `own(value)` | 返回独占 `Resource[T]`，当前支持 Host Tensor 和 resident Value |
| `share(value)` | 返回拥有型只读 `Resource[T]`；支持 Host Tensor、resident Value 和可冻结的普通对象图，所有既有别名也变为只读 |
| `get(resource)` | 校验 Runtime、世代、所有者及关闭状态，再取得带当前访问世代的值或 Tensor view |
| `move(resource)` | 创建待发送凭证；成功发布才转移独占资源并使原 capability 和别名失效；移动 shared 引用仍只读 |
| `close_resource(resource)` | 释放此句柄；独占关闭同时撤销旧别名并释放存储预算，shared 关闭保留其他拥有者 |
| `release(task)` | 取消并等待任务，丢弃未消费输入/输出，撤销端点并触发任务回收 |

- Task / Context / Resource 由 VM 签发，源码构造和字节码伪造均被拒绝。Task 身份包含 Runtime 世代、任务、所属任务和端点角色；诊断用 `id` 不授予权限。Resource 使用独立 capability 元数据记录共享/独占、所有者、访问世代和生命周期，隐藏的载荷被 GC 的 `references()` 扫描和更新。
- 普通数据仍递归深拷贝，保留消息内部别名和环；Tensor 数值物化为独立存储。Task / Context、函数和 AD graph 不能进入普通消息。显式 Resource 只复制句柄，按资源规则传递隐藏载荷；普通 resident 包装和整数 ID 不能冒充 capability。
- 每条通道默认 8 条 / 1 MiB，普通消息最多 65536 个对象。`TaskOptions` 配置条数、单条及累计字节预算；发送先验证、预留、复制，成功后发布。超限立即返回 `SendFailed(MessageTooLarge)`，满的非阻塞发送返回 `SendWouldBlock`。复制失败、关闭、取消及 WouldBlock 都不提交 move。
- 资源另设 Runtime 预算，默认 512 MiB / 16384 个存活 capability，可通过 `MULANG_RESOURCE_BYTES` / `MULANG_RESOURCE_HANDLES` 调整。Tensor 按完整底层 buffer 计量，resident 别名按 Storage identity 去重；队列只计 capability 描述符。move 启动先准备返回对象并创建尚未运行的线程，之后才提交所有权、放行线程；启动结果失败时原所有权保留。
- `spawn_shared` 保留旧调用方式，内部也使用 Resource，不再直接发布未受管理的 initial。完整图冻结、TensorBuffer 写保护和 resident Storage 写保护覆盖发送方、接收方、既有 view 及 native mutable 参数。独立 clone 仍可修改。borrow 没有作为共享生命周期的前提。
- worker 正常完成、失败或取消时，取消并等待后代，释放本任务未转移的独占资源，再发布终态。主任务返回或失败也会等待其后代；嵌入 API 仍可在 `run_main()` 后创建新任务，`end()` 负责最终收尾。状态、错误消息、错误类别和活动任务名额在同一临界区发布。
- 默认最多 256 个活动 worker，`MULANG_TASK_LIMIT` 可设为 1–65536。完成且不再有存活端点的任务在后续执行/启动时回收；保留端点时可重复 join 和排空输出。显式 `release` 可以提前清理完成态，丢弃队列中的 owning 资源并归还预算；失效的旧端点不能操作复用的 ID。
- resident Registry 已改为进程内同步注册表，VM 用不可伪造的 NativeHandle 封装 ABI 的整数 ID，并校验 Runtime、所有者、世代及 Region/Value/RegionView 角色。跨任务传递必须通过 Resource；读取时获得受限 RegionView，不能关闭创建者的 Region。显式 Region close 在存活 pin 存在时返回 ResourceBusy；创建任务退出时请求延迟关闭，最后一个 pin 释放后才真正释放 Region。
- 当前 resident 操作在注册表锁内排序，GPU 操作完成后才返回/发布；调用期间 native 数据受到 owning pin 保护，设备和 index 由后端检查。该版本优先保证生命周期与顺序，尚未优化多 stream 并行。文件、进程、UI 和未知 native 接口仍不对 worker 开放。旧 Packed registry 仍属原线程，worker 的 resident `_linear` / `_embedding` 暂不开放；跨任务权重使用 resident Value 和 affine 等操作。
- 取消仍可在下一条 VM 指令直接终止任务，语言层不承诺取消结果之后继续执行清理代码；运行时负责结构化收尾。语言级 borrow 的规则仍待讨论。GPU 源码与插件编译已覆盖；没有设备时 GPU 任务回归显式跳过，不能据此声称实机验证通过。

### 可运行示例：独占 Tensor 往返

```mulang
import std.task as task;
from std.tensor import F32, from_array;
type R = task.Resource[Tensor[F32, 2]];
def worker(ctx:task.Context[Unit, R], input:R):Unit {
    task.get(input).set(0, 9.0f);
    val sent = task.emit_result(ctx, task.move(input));
}
val input = task.own(from_array[F32, 2]([1.0f, 2.0f]));
match task.spawn_result(worker, task.move(input)) {
    case task.TaskStarted { handle } => {
        match task.recv_result(handle) {
            case task.TaskReceived { value } => print(task.get(value).to_array());
            case _ => {}
        }
        val finished = task.join_result(handle);
        task.release(handle);
    }
    case task.TaskStartFailed { error } => print(error.message);
}
```

成功启动后不能再使用 `input`，包括它先前投影出的 Tensor/view；失败分支仍持有原所有权。下文接口表保留最终 API 的候选拼写，用于后续兼容性收敛。

## 第一版接口范围

用户使用 Task 作为独立执行单元。首版可以让一个任务运行于一个受管理的 OS 线程，并限制并发任务数量；以后改变调度方式仍须保持隔离与复制语义。任务等待消息时不能阻塞 UI 主线程，UI 使用非阻塞查询和事件唤醒。

第一版由运行时为每个父子任务建立两条有界消息通道：父任务向子任务发送 In，子任务向父任务发出 Out。Task 句柄归创建者任务，Context 归被启动任务，两者不作为普通消息传递；任务间的其他连接由显式消息路由组合，任意端点转发后置。

```text
父任务                                  子任务
Task[In, Out]                           Context[In, Out]
    send / try_send ── 深拷贝 In ──→ receive / try_receive
    recv / try_recv ←── 深拷贝 Out ─── emit / try_emit
    cancel / join                       cancelled / fail
```

这两条通道是运行时创建的通信机制，不属于“复制一个包含句柄的 record”所允许共享的数据。Task 和 Context 是受检查的运行时类型，不提供可由用户填写 ID 的普通构造器；别名在所属任务内使用，跨任务载荷中禁止包含它们。

## 类型与操作

### 任务配置

候选的 `TaskOptions` 是普通配置 record：

```mulang-design
record TaskOptions {
    inbox_capacity : Int,
    outbox_capacity : Int,
    max_message_bytes : Int,
    max_queued_bytes : Int,
    max_resource_bytes : Int,
    max_resource_handles : Int
}
```

两个 capacity 首版要求大于零，暂不提供零容量 rendezvous。字节限额分别约束单条消息和每条通道的累计编码载荷；这是普通消息预算。资源能力不把底层 Storage 字节计入队列预算，而由 `max_resource_bytes` / `max_resource_handles` 单独计量。所有选项显式提供，不引入默认参数。

### 核心接口

以下列出形参关系，多个参数仍遵循 Mulang 的默认柯里化；entry 在启动时还需通过运行时入口检查，不能仅用普通箭头类型表达其全部要求。

| 接口 | 候选签名与用途 |
|---|---|
| `spawn[C, In, Out]` | `(entry, initial : C, options : TaskOptions) : StartResult[In, Out]`；普通 initial 深拷贝，资源 capability 按显式策略传递 |
| `send[In, Out]` | `(task : Task[In, Out], value : In) : SendResult`；等待输入队列容量并发送 |
| `try_send[In, Out]` | 同上；队列满时返回 SendWouldBlock，不等待容量 |
| `receive[In, Out]` | `(ctx : Context[In, Out]) : ReceiveResult[In]`；等待一条输入 |
| `try_receive[In, Out]` | `(ctx : Context[In, Out]) : PollResult[In]`；查询一条输入 |
| `emit[In, Out]` | `(ctx : Context[In, Out], value : Out) : SendResult`；等待输出队列容量并发送 |
| `try_emit[In, Out]` | 同上；队列满时返回 SendWouldBlock，不等待容量 |
| `recv[In, Out]` | `(task : Task[In, Out]) : ReceiveResult[Out]`；调用方等待一条输出 |
| `try_recv[In, Out]` | `(task : Task[In, Out]) : PollResult[Out]`；UI 等调用方查询一条输出 |
| `close_input[In, Out]` | `(task : Task[In, Out]) : Unit`；关闭后续输入，保留已接受消息 |
| `cancel[In, Out]` | `(task : Task[In, Out]) : Unit`；请求合作取消并唤醒等待 |
| `cancelled[In, Out]` | `(ctx : Context[In, Out]) : Bool`；查询本任务取消状态 |
| `join[In, Out]` | `(task : Task[In, Out]) : JoinResult`；等待执行结束并回收线程资源 |
| `try_join[In, Out]` | `(task : Task[In, Out]) : JoinPollResult`；查询完成状态，不等待任务结束 |
| `fail[In, Out]` | `(ctx : Context[In, Out], error : TaskError) : Unit`；终止当前任务并记录失败 |

第一版入口的源码签名固定为：

```text
Context[In, Out] → C → Unit
```

最终业务结果也通过 Out 消息发送，join 只返回任务执行状态，不再引入第二套返回结果通道。任务内部可以正常调用返回其他类型的辅助函数。

`try_*`表示不等待消息、容量或任务完成，不保证整个操作恒定耗时：成功发送仍要完成深拷贝，成功接收可能需要重建对象。UI 对大结果应采用预算和分批数据消息，不能因方法带 try 就在主线程复制任意大的 Tensor。

### 返回结果

使用普通泛型 data 表达结果，不假设标准库已经确定一个内建 Result 类型。候选构造器使用不同名字，避免当前构造器命名空间的冲突：

```mulang-design
data StartResult[In, Out] =
    TaskStarted { handle : Task[In, Out] }
  | TaskStartFailed { error : TaskError };

data SendResult =
    SendOk
  | SendWouldBlock
  | SendClosed
  | SendCancelled
  | SendFailed { error : TaskError };

data ReceiveResult[T] =
    TaskReceived { value : T }
  | TaskReceiveClosed
  | TaskReceiveCancelled;

data PollResult[T] =
    TaskMessage { value : T }
  | TaskEmpty
  | TaskOutputClosed
  | TaskPollCancelled;

data JoinResult =
    TaskCompleted
  | TaskCancelled
  | TaskFailed { error : TaskError };

data JoinPollResult =
    TaskRunning
  | TaskFinished { result : JoinResult };

record TaskError {
    kind : String,
    message : String
}
```

SendWouldBlock 只由非阻塞发送返回。这里的 TaskOutputClosed 统一表示所查询通道已关闭且已排空，最终命名可在 API 评审时调整。TaskReceiveCancelled / TaskPollCancelled 表示执行当前收取操作的任务被取消；子任务取消后，父任务仍可排空已接受输出，再从 join 得知 TaskCancelled。TaskError 是普通数据，kind 使用稳定错误类别，message 可附带任务诊断，不包含 native 指针或函数对象。

复制、类型或预算错误通过 StartResult / SendResult 报告。已经接受的消息若在接收方重建时失败，则相应任务失败，并按执行上下文报告，不能把错误伪装成队列为空。fail 在源码类型上返回 Unit，运行时没有正常返回路径；第一版可将其作为已知终止操作交给控制流检查，无需引入通用异常语法或新的 Never 类型。

## 编程示例

### 显式启动参数与结果消息

```mulang-design
import std.task as task;
from std.task import SendOk, SendWouldBlock, SendClosed, SendCancelled, SendFailed;

record Input { numbers : Array[Int] }

def sum_worker(ctx : task.Context[Unit, Int], initial : Input) : Unit {
    var total = 0;
    for (i in 0:initial.numbers.length()) {
        total += initial.numbers[i];
    }
    match task.emit(ctx, total) {
        case SendOk => {}
        case SendClosed => {}
        case SendCancelled => {}
        case SendFailed { error } => task.fail(ctx, error);
        case SendWouldBlock => task.fail(ctx, task.TaskError(kind = "ProtocolError", message = "blocking emit would block"));
    }
}

val input = Input(numbers = [1, 2, 3]);
val options = task.TaskOptions(
    inbox_capacity = 8,
    outbox_capacity = 8,
    max_message_bytes = 1048576,
    max_queued_bytes = 4194304
);
val started = task.spawn[Input, Unit, Int](sum_worker, input, options);
```

该示例只展示入口与启动；调用方须匹配 TaskStarted / TaskStartFailed，再用 try_recv 或 recv 处理结果并完成 join。SendWouldBlock 分支在 blocking emit 的契约下不可发生，示例显式覆盖共享结果类型。

input 和 options 可来自主程序全局变量：它们由调用方求值，initial 的数据在任务启动前深拷贝。普通隔离 worker 执行到这些全局绑定的读取时才报错；主程序可以从全局配置构造启动参数。发送后继续修改 input.numbers 不会改变 worker 的副本。

### 长期服务

长期任务将初始配置与后续 Request 分开：

```text
worker(ctx, config):
    创建任务局部状态
    循环 receive(ctx)
        TaskReceived(request) → 更新本任务状态并 emit(reply)
        TaskReceiveClosed    → 正常结束
        TaskReceiveCancelled → 结束取消流程
```

业务 Stop 消息用于领域内的正常停止；cancel 是运行时取消请求。父任务用 try_send 发送 UI 操作，用 try_recv 处理回复。首版不将 Task 句柄塞入消息连接其他任务，父任务可按需路由它们的普通数据消息。

## 默认隔离与资源能力

### 普通任务：访问发生时检查

普通任务不需要通过全调用图的静态安全证明。类型检查器继续检查普通类型规则；VM 在全局数据读取或写入之前检查当前任务上下文。没有实际执行的分支不产生隔离错误，编译器可以给提示，但不能把这种提示变成任务启动的必要条件。

| 引用目标 | 普通隔离任务 |
|---|---|
| 参数、局部变量、本任务局部闭包 | 按既有语义使用 |
| 模块级 val / var，包括标量常量和保存的函数值 | 执行到读取或写入时失败 |
| 顶层命名 def、构造器与类型元数据 | 可以取代码并调用；函数体执行时继续检查 |
| 高阶函数、方法、trait 分派 | 允许；实际被调用代码继承当前任务上下文 |
| native 操作与资源 | 按具体接口的隔离许可检查；共享资源必须取得显式 capability |

例如，下面的 helper 可以被普通任务调用：

```mulang-design
val settings = [1, 2, 3];

def helper(use_global : Bool) : Int {
    if (use_global) {
        return settings[0];
    }
    return 7;
}
```

helper(false) 正常返回 7；helper(true) 在读取 settings 时失败。直接访问、导入别名、跨模块调用、递归、局部回调与动态分派都由同一执行上下文约束，不能通过包一层函数逃逸。局部变量与全局同名时按实际绑定判断。

违例在访问发生前终止当前任务，候选错误类别为 `GlobalAccessDenied`，诊断包含全局声明与调用栈。父任务通过 join / try_join 得到 TaskFailed；已经发出的消息与外部副作用不回滚。赋值的其他求值步骤仍遵循语言的顺序，权限检查不能导致被禁止的存储写入。

严格规则也覆盖顶层 val 标量。优化不能先把其读取折叠为字面量，从而消除本应发生的权限错误；应保留访问检查或等价的错误行为。真正写在函数内部的字面量不属于全局读取。

### 资源能力

普通任务不能通过全局变量、普通 record 或整数 ID 取得主运行时的模型、Region、设备缓冲或 UI 句柄。需要共享资源时，由资源 owner 显式传递一个 Resource capability：

- 只读权重和模型通过 share 建立拥有型共享引用，所有持有者和别名都不能修改底层资源；
- 可变 checkpoint、Tensor 或临时大缓冲通过 move 转移独占所有权，成功发送后发送方原有访问权失效；
- 需要独立可变副本时显式 clone；移动 shared 引用不会把它变成可写引用；
- capability 有 generation、rights、owner 和线程/设备亲和性，不能伪造。

capability 不是普通 record，也不经过普通深拷贝；复制包装句柄而共享底层数据不构成资源复制。资源能力、堆外存储、预算和释放规则见[堆外存储与跨任务资源能力](off_heap_memory.md)。

### 入口与消息的检查

首版建议只支持不携带捕获环境的命名函数代码，包括已实例化泛型。启动时检查实际函数对象与可信代码描述，拒绝捕获闭包、绑定接收者的方法值及不支持的入口；保存到局部 val 的命名函数别名不因拼写不同而被拒绝。部分应用只保存待启动参数，在实参完整提供后检查入口、initial 和资源能力，再真正启动。

入口仍有普通函数类型 Context[In, Out] → C → Unit，不引入静态“任务安全函数”证明。任务内部创建的局部闭包沿用现有语义；未知的调用目标不再作为隔离检查失败理由。泛型、方法及高阶函数的类型检查按类型系统继续完善，隔离机制无需等待其完整调用图分析。

initial、In 和 Out 由普通类型检查辅助验证，运行时必须递归检查实际载荷图。包含函数、Task、Context 或未支持资源时明确拒绝；不能仅依赖用户自行实现的“可发送”trait。资源 capability 必须按显式策略传递，不能把主运行时的全局对象原引用送给普通任务。

## VM 执行边界与当前缺口

### 任务上下文和全局槽分类

运行时需要不可由用户伪造的执行上下文，至少记录任务身份、隔离状态、所属 Runtime 和控制状态。所有函数调用、动态分派、native 调用和返回保持该上下文；调用主程序定义的代码不会改变任务隔离状态。普通任务只取得代码及类型元数据，不取得主运行时的全局数据引用。

当前 [codegen](../../new_compiler/codegen.ms)把命名函数、extern 与顶层变量放入同一全局表，[VM::execute](../../vm/src/vm.cpp)的 LOAD_GLOBAL / STORE_GLOBAL 没有任务策略。因此不能禁止全部 LOAD_GLOBAL，否则调用正常 helper 也会失败；也不能只看槽中是否装着 FunctionObj，顶层 val 保存的函数值依然是全局数据。

建议为全局槽保留声明类别与来源：代码、native、数据。普通任务读写数据槽前失败，代码槽在本任务中构造无跨堆捕获的函数对象，native 槽按接口策略处理。所有等价的全局访问路径都经过相同边界，低层优化不能绕过它。主线程执行自身主任务时访问主运行时全局，不把这种访问能力授予派生任务。

当前 [Binding](../../new_parser/type_support.ms)尚未记录完整声明来源，需由名称解析或 lowering 保存必要分类；这项工作服务于执行时辨认全局访问，无需建立函数 effect 摘要、递归固定点或全调用链证明。

### 共享堆上的任务数据环境

当前运行时所有任务共享同一个 Heap、MetadataSpace 和全局槽，各自拥有独立帧、根链和 TLAB，并注册为 GC mutator。任务不需要也不创建独立堆；隔离由运行时全局数据访问检查、消息深拷贝和资源能力边界保证。

普通任务不复制主任务 globals，也不拥有一套可以读取的私有模块变量；全局数据访问直接失败，配置通过参数或只读 snapshot 显式传入。编译后的只读代码和类型描述可以复用，复合字面量在本任务的数据空间建立。普通消息在同一堆内深拷贝；大型 Tensor/GPU/native 资源使用显式 capability，不通过普通消息传输。

### 资源能力与主线程

不提供特权线程，也不存在可授予普通任务的“主运行时全局访问”模式。主线程的特殊性来自它是 UI/native 资源的所属执行器，而不是一种可以传递给派生任务的权限。

- 主线程持有模型、Region、窗口和字体等资源能力；
- 搜索/推理 worker 只取得只读模型 capability 和小消息；
- 需要 UI 动作时，worker 发送命令，由主线程执行；
- 需要模块级配置时，启动时传入只读 snapshot 或参数，不让 worker 直接读全局；
- 每个 shared 引用持有共享所有权；发送方退出不会使接收方的有效引用悬空。资源关闭须遵守存活引用和设备操作完成约束；borrow 的生命周期规则留待讨论。

资源能力、Storage、传递策略和释放规则见[堆外存储与跨任务资源能力](off_heap_memory.md)。

### native 与 UI 资源

native 策略按具体函数登记：是否接触共享用户状态、是否支持普通隔离任务、资源归属、是否必须主线程、是否触碰 VM 对象及取消方式。未知 native 默认不对普通任务开放；即使未执行过该函数，装载库的初始化也可能有副作用，检查须覆盖装载、初始化和调用路径。

每个 VM 各有 ExternalModuleRegistry，不代表同一进程中动态库的 C++ 静态状态隔离。普通任务不得通过 Int 句柄或库全局资源表绕过限制；任意 C++ 插件也不是此隔离契约能防护的内存安全沙箱。

资源能力只解决所有权和生命周期，不解除 native 接口的线程/设备规则。例如 SDL 窗口和事件接口仍在 UI 主线程调用；任务持有 UI capability 也不能在任意线程直接调用，必须通过主线程命令队列。GPU capability 同样要记录 device/context/stream 亲和性，不能把某个线程的 context 直接交给另一个线程。

## 消息 取消与结束的规则

### 消息与关闭

每条通道按成功发布顺序 FIFO。发送先得到预算或容量，普通数据完成独立快照后才发布，不能公布半成品。send / emit 返回成功后普通源数据仍可修改；try_send 返回 SendWouldBlock 时没有发送。

资源 capability 不复制底层 Storage：发送时校验资源类型、generation、rights 和 owner，按拥有型 shared / move 策略发布句柄，独立副本通过 clone 创建。shared 的底层资源对发送方、接收方及别名均只读；可变资源必须通过 move 转移独占所有权。move 以消息成功发布为提交点，发布前失败、取消或 SendWouldBlock 均保留发送方所有权；发布后由队列持有，接收时交给接收方，发送方及其原所有权下的别名失效。移动 shared 引用不提升写权限；被关闭或已移动的 capability 返回明确错误。borrow 尚未确定。

单条普通消息超过该通道总字节预算时立即返回 SendFailed，不能等待永远无法满足的容量。实现可先遍历估算编码大小，再预留容量并复制；预留后失败必须归还预算。发送等待期间当前任务不能重入修改载荷，已经复制的快照及源对象引用均受 GC 根保护。资源能力只计句柄和预算，不计底层数据字节。

close_input 幂等，之后发送返回 SendClosed。已经接受的输入按序排空，子任务再得到 TaskReceiveClosed。任务终止后关闭输出并保留已接受输出，父任务排空后得到通道关闭；输出关闭本身不表示成功，最终状态由 join / try_join 区分。

普通数据深拷贝验证失败、资源校验失败、消息或队列预算超限时返回具体错误，不回退为浅拷贝。Task/Context 控制对象不作为 ordinary payload；其嵌入 record、trait 包装或数组的情况也必须拒绝。资源能力必须使用显式 capability 类型，不能伪装成普通 record/Int。

### 合作取消

cancel 是幂等请求：设置运行时取消状态、关闭后续输入并唤醒等待 receive / send / emit 的任务。本任务因取消结束等待时得到相应 Cancelled 结果；向已关闭输入发送得到 SendClosed。已发布消息不因发送方的取消请求变为“未发送”，但取消不保证其最终被处理：任务结束可释放未消费输入，已接受输出保留给父任务排空。task.cancelled 只查询本任务的控制状态，不授予访问父任务数据的能力。

建议运行时在回边、调用、分配及其他安全点响应取消，纯计算循环不能无限忽略请求。native 长调用只有在支持取消或正常返回时才能结束，不提供强制终止线程并释放其活跃栈的接口。

任务终态为 Completed、Cancelled 或 Failed，终态一旦记录不被后来 cancel 改写。fail 显式记录错误；普通 VM 执行失败也转为 TaskFailed。取消与失败竞争的先后规则需由任务控制状态的原子转换定义并测试。

### 等待与父子生命周期

join 不消费输出消息，因而有界输出队列填满、worker 阻塞于 emit 时，父任务只调用 join 可能形成死锁。程序应持续接收输出，或在无需结果时先 cancel，再 join。UI 使用 try_recv 与 try_join，完成通知由平台适配层唤醒主循环。

父任务拥有子任务注册表。句柄离开某个局部块不会自动杀死任务；父任务结束时请求取消其未结束子任务并等待收尾。第一版不提供 detached 任务。具体关闭期限与无法及时取消的 native 操作如何报告，仍需进一步确定。

join 结果可缓存并重复查询，线程资源只回收一次。输出队列在父任务仍持有有效句柄时可继续排空；跨任务上下文或已经销毁的句柄必须通过身份和 generation 检查失败，不能被复用的 ID 指向另一任务。

## 后续优化与边界

1. 在明确的兼容性迁移后收敛旧 spawn / Bool / Payload helper 与结构化接口的命名。
2. 将旧 Packed registry 纳入 capability，逐项审查更多 native/UI 服务；TaskOptions 的每任务资源限额可在 Runtime 总限额之上细化。
3. 在资源保活和设备顺序保证下优化 resident 锁粒度、stream/event 依赖及并行性能，并在有 MUSA 设备的环境执行 GPU 任务回归。
4. 单独讨论语言级 borrow 和取消后的语言层清理协议；当前接口不依赖它们。

## 验收矩阵

| 场景 | 预期 |
|---|---|
| 局部变量与全局同名 | 按实际绑定正确执行 |
| 普通任务直接读写顶层 val / var | 到达访问处才失败，访问未完成，join 返回 TaskFailed |
| helper、导入别名及跨模块间接访问 | 同样运行时失败，诊断包含调用栈 |
| 未执行分支包含全局访问 | 不因该分支启动失败；其他路径正常执行 |
| 顶层 val 常量经优化 | 保持应有的权限检查与错误行为 |
| 递归、高阶调用、局部闭包、trait 分派 | 正常调用；实际全局访问仍受同一上下文约束 |
| 捕获闭包或绑定方法作为入口 | 首版启动检查拒绝；无捕获命名函数别名可接受 |
| 普通任务尝试访问主线程数据全局 | 在访问处失败，不因任务类型或包装函数而绕过 |
| 资源 capability shared | 发送方、接收方及别名均只读，引用携带共享所有权，不复制底层数据 |
| 可变资源 move | 成功发布才转移独占所有权；失败保留原所有权，成功后发送方原有访问权失效 |
| 资源 close/move 后使用旧句柄 | generation/rights 检查失败，返回明确错误 |
| 资源 capability 嵌入普通 record/Int | 递归检查拒绝；不能伪造句柄 |
| 普通数据发送后修改源或接收副本 | 消息副本互不影响，禁止共享普通消息存储 |
| Task、Context、函数嵌入普通消息 | 递归检查，拒绝不支持载荷 |
| 资源 capability 以普通 record/Int 传递 | 拒绝；必须使用显式 capability 和 rights 校验 |
| 未获准 native、native 初始化或句柄绕过 | 在相应边界拒绝，不暴露主运行时资源 |
| worker 调用主线程限定 UI 接口 | 线程归属检查失败，改由消息请求主线程执行 |
| 运行、停放、native 及复制中触发 GC | 全部根可追踪、可更新，不出现悬空引用 |
| 队列关闭、预算超限、复制失败及取消 | 错误明确，无半条消息，源数据仍可用 |
| UI 非阻塞等待与任务失败 | 可区分空队列、关闭、取消和失败 |

本文其余部分仍为设计。默认拦截、基础任务运行时、泛型 `std.task`、父子通道、StartResult、Resource shared/move 和堆外 Host Tensor 已实现；语言级 `borrow`、TaskOptions 的 per-task 资源配额、Packed/UI capability、GPU multi-stream 和取消后的语言层清理协议仍是开放项，不能按已实现接口使用。
