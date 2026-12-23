module std.task;

# Task/Context are generic endpoint types. The compiler lowers the task entry
# and all intrinsic bodies to VM instructions; the generic parameters exist for
# source-level checking and are erased in the bytecode. Endpoints can only be
# issued by the VM; constructing Task/Context records in user code is rejected.
export record Task[In, Out] {
    id : Int
}

export record Context[In, Out] {
    id : Int
}

# Message payload used by the legacy channel helpers until all callers migrate
# to generic In/Out values.
export record Payload {
    left : Array[Int],
    right : Array[Int]
}

export record TaskError {
    kind : String,
    message : String
}

export record TaskOptions {
    inbox_capacity : Int,
    outbox_capacity : Int,
    max_message_bytes : Int,
    max_queued_bytes : Int
}

export def default_options() : TaskOptions {
    return TaskOptions(8, 8, 1048576, 1048576);
}

# Opaque owning capability. Only VM intrinsics can construct one.
export record Resource[T] {}
export data StartResult[In, Out] =
    TaskStarted { handle : Task[In, Out] }
  | TaskStartFailed { error : TaskError };

export def own[T](value:T):Resource[T] { return Resource[T](); }
export def share[T](value:T):Resource[T] { return Resource[T](); }
export def move[T](value:Resource[T]):Resource[T] { return value; }
export def get[T](value:Resource[T]):T {}
export def close_resource[T](value:Resource[T]):Unit { return unit; }

export def spawn_result[C, In, Out](entry:Context[In, Out]->C->Unit, initial:C):StartResult[In, Out] {
    return TaskStartFailed(TaskError("StartError","intrinsic"));
}
export def spawn_with_result[C, In, Out](entry:Context[In, Out]->C->Unit, initial:C, options:TaskOptions):StartResult[In, Out] {
    return TaskStartFailed(TaskError("StartError","intrinsic"));
}
export def spawn_shared_result[C, In, Out](entry:Context[In, Out]->C->Unit, initial:C):StartResult[In, Out] {
    return TaskStartFailed(TaskError("StartError","intrinsic"));
}
# Release a task endpoint, cancelling/joining it and discarding queued output.
export def release[In, Out](value:Task[In, Out]):Unit { return unit; }

export data JoinResult =
    TaskCompleted
  | TaskCancelled
  | TaskFailed { error : TaskError };

export data JoinPollResult =
    TaskRunning
  | TaskFinished { result : JoinResult };

export data SendResult =
    SendOk
  | SendWouldBlock
  | SendClosed
  | SendCancelled
  | SendFailed { error : TaskError };

export data ReceiveResult[T] =
    TaskReceived { value : T }
  | TaskReceiveClosed
  | TaskReceiveCancelled;

export data PollResult[T] =
    TaskMessage { value : T }
  | TaskEmpty
  | TaskOutputClosed
  | TaskPollCancelled;

# Legacy concrete result used by send/receive while tests migrate.
export record Message {
    value : Payload,
    kind : Int
}

def empty_message() : Message {
    return Message(value = Payload(left = new Array[Int](0, 0), right = new Array[Int](0, 0)), kind = 1);
}

export def spawn[C, In, Out](entry : Context[In, Out] -> C -> Unit, initial : C) : Task[In, Out] {
    return Task[In, Out](id = 0);
}

export def spawn_with[C, In, Out](entry : Context[In, Out] -> C -> Unit, initial : C, options : TaskOptions) : Task[In, Out] {
    return Task[In, Out](id = 0);
}

# Compatibility shared initial: internally wraps an owning Resource, then
# projects the readonly value in the worker. Prefer share + spawn_result for
# explicit capabilities. Both tasks and every alias become readonly.
export def spawn_shared[C, In, Out](entry : Context[In, Out] -> C -> Unit, initial : C) : Task[In, Out] {
    return Task[In, Out](id = 0);
}

# 0 = completed, 1 = cancelled, 2 = failed.
export def join[In, Out](task : Task[In, Out]) : Int {
    return 0;
}

export def join_result[In, Out](task : Task[In, Out]) : JoinResult {
    return TaskCancelled();
}

export def try_join[In, Out](task : Task[In, Out]) : JoinPollResult {
    return TaskRunning();
}

export def cancel[In, Out](task : Task[In, Out]) : Unit {
    return unit;
}

export def cancelled[In, Out](ctx : Context[In, Out]) : Bool {
    return false;
}

export def error[In, Out](task : Task[In, Out]) : String {
    return "";
}

export def fail[In, Out](ctx : Context[In, Out], error : TaskError) : Unit {
    return unit;
}

export def send_result[In, Out](task : Task[In, Out], value : In) : SendResult {
    return SendClosed();
}

export def try_send_result[In, Out](task : Task[In, Out], value : In) : SendResult {
    return SendClosed();
}

export def receive_result[In, Out](ctx : Context[In, Out]) : ReceiveResult[In] {
    return TaskReceiveClosed();
}

export def try_receive_result[In, Out](ctx : Context[In, Out]) : PollResult[In] {
    return TaskEmpty();
}

export def emit_result[In, Out](ctx : Context[In, Out], value : Out) : SendResult {
    return SendClosed();
}

export def try_emit_result[In, Out](ctx : Context[In, Out], value : Out) : SendResult {
    return SendClosed();
}

export def recv_result[In, Out](task : Task[In, Out]) : ReceiveResult[Out] {
    return TaskReceiveClosed();
}

export def try_recv_result[In, Out](task : Task[In, Out]) : PollResult[Out] {
    return TaskEmpty();
}

export def close_input[In, Out](task : Task[In, Out]) : Unit {
    return unit;
}

# Legacy Payload channel helpers. They remain until the Othello/task tests have
# migrated to send_result/receive_result with generic messages.
export def send(task : Task[Payload, Payload], value : Payload) : Bool {
    return false;
}

export def try_send(task : Task[Payload, Payload], value : Payload) : Bool {
    return false;
}

export def receive(ctx : Context[Payload, Payload]) : Message {
    return empty_message();
}

export def try_receive(ctx : Context[Payload, Payload]) : Message {
    return empty_message();
}

export def emit(ctx : Context[Payload, Payload], value : Payload) : Bool {
    return false;
}

export def try_emit(ctx : Context[Payload, Payload], value : Payload) : Bool {
    return false;
}

export def recv(task : Task[Payload, Payload]) : Message {
    return empty_message();
}

export def try_recv(task : Task[Payload, Payload]) : Message {
    return empty_message();
}
