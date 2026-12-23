import std.test as test;
import test_support.compiler as compiler;
import std.fs as fs;

def completed(u : Unit) : Unit {
    compiler.check_stdout("completed task", """
import std.task as task;
type C = task.Context[task.Payload, task.Payload];
type T = task.Task[task.Payload, task.Payload];

def worker(ctx : C, initial : Int) : Unit {
    val ignored = initial + 1;
}

val started = task.spawn(worker, 7);
print(task.join(started));
""", "0\n");
}

def denied_read(u : Unit) : Unit {
    compiler.check_stdout("isolated global read", """
import std.task as task;
type C = task.Context[task.Payload, task.Payload];
type T = task.Task[task.Payload, task.Payload];

val settings = 42;

def worker(ctx : C, initial : Int) : Unit {
    val ignored = settings;
}

val started = task.spawn(worker, 0);
print(task.join(started));
print(task.error(started));
""", "2\nGlobalAccessDenied: isolated task cannot read global settings\n");
}

def denied_write(u : Unit) : Unit {
    compiler.check_stdout("isolated global write", """
import std.task as task;
type C = task.Context[task.Payload, task.Payload];
type T = task.Task[task.Payload, task.Payload];

var counter = 0;

def worker(ctx : C, initial : Int) : Unit {
    counter = initial;
}

val started = task.spawn(worker, 5);
print(task.join(started));
print(task.error(started));
""", "2\nGlobalAccessDenied: isolated task cannot write global counter\n");
}

def context_query(u : Unit) : Unit {
    compiler.check_stdout("context query", """
import std.task as task;
type C = task.Context[task.Payload, task.Payload];
type T = task.Task[task.Payload, task.Payload];

def worker(ctx : C, initial : Int) : Unit {
    if (task.cancelled(ctx)) {
        print("cancelled");
    }
}

val started = task.spawn(worker, 0);
print(task.join(started));
""", "0\n");
}

def cancelled(u : Unit) : Unit {
    compiler.check_stdout("cancelled task", """
import std.task as task;
type C = task.Context[task.Payload, task.Payload];
type T = task.Task[task.Payload, task.Payload];

def spinner(ctx : C, initial : Int) : Unit {
    while (true) {
        val unused = initial + 1;
    }
}

val started = task.spawn(spinner, 0);
task.cancel(started);
print(task.join(started));
""", "1\n");
}

def function_values(u : Unit) : Unit {
    compiler.check_stdout("task function values", """
import std.task as task;
type C = task.Context[task.Payload, task.Payload];
type T = task.Task[task.Payload, task.Payload];

val settings = 42;
def worker(ctx : C, initial : Int) : Unit {
    print(initial);
}
def denied(ctx : C, initial : Int) : Unit {
    val ignored = settings;
}
def spinner(ctx : C, initial : Int) : Unit {
    while (true) { val ignored = initial + 1; }
}

val launch = task.spawn;
val wait = task.join;
val stop = task.cancel;
val message = task.error;
val completed = launch(worker, 7);
print(wait(completed));
val failed = launch(denied, 0);
print(wait(failed));
print(message(failed));
val spinning = launch(spinner, 0);
stop(spinning);
print(wait(spinning));
""", "7\n0\n2\nGlobalAccessDenied: isolated task cannot read global settings\n1\n");
}

def higher_order(u : Unit) : Unit {
    compiler.check_stdout("higher order task calls", """
import std.task as task;
type C = task.Context[task.Payload, task.Payload];
type T = task.Task[task.Payload, task.Payload];

def worker(ctx : C, initial : Int) : Unit {
    val query = task.cancelled;
    print(query(ctx));
    print(initial);
}
def start(entry : C -> Int -> Unit) : T {
    val with_entry = task.spawn(entry);
    return with_entry(9);
}
def wait_with(wait : T -> Int, started : T) : Int {
    return wait(started);
}

print(wait_with(task.join, start(worker)));
""", "false\n9\n0\n");
}

def cached_function_values(u : Unit) : Unit {
    val directory = test.temp_dir() + "/task-cache";
    fs.create_directories(directory);
    val source = directory + "/main.ms";
    fs.write_text(source,"""
import std.task as task;
import std.io as io;
type C = task.Context[task.Payload, task.Payload];
type T = task.Task[task.Payload, task.Payload];
def spinner(ctx : C, initial : Int) : Unit {
    while (true) { val ignored = initial + 1; }
}
val launch = task.spawn;
val stop = task.cancel;
val wait = task.join;
val offer = task.try_send;
val poll = task.try_recv;
val started = launch(spinner, 0);
val empty = poll(started);
print(offer(started, empty.value));
print(empty.kind);
stop(started);
print(wait(started));
""");
    # The legacy binary cache stores std.io; generic std.task declarations stay
    # in source so their intrinsic bodies and type parameters remain available.
    val env = ["MULANG_STDLIB_CACHE","1","MULANG_CACHE_DIR",directory+"/cache",
        "MULANG_NO_CACHE","","MULANG_DEBUG_TIMING","1","MULANG_VM_QUIET","1",
        "MULANG_TEST_CASE","","MULANG_TEST_REPORT",""];
    for (i in 0:2) {
        val result = compiler.run_file(source,env);
        test.check(test.int,"cached task calls: " + result.stderr,0,result.status);
        test.check(test.string,"cached task output","true\n1\n1\n",result.stdout);
        test.check_contains("cached imports with source task generics","cache use_library=true library_ok=true",result.stderr);
        var state = "miss"; if (i == 1) { state = "hit"; }
        test.check_contains("task cache state","stdlib cache "+state,result.stderr);
    }
}


def message_copy(u : Unit) : Unit {
    compiler.check_stdout("message copy", """
import std.task as task;
type C = task.Context[task.Payload, task.Payload];
type T = task.Task[task.Payload, task.Payload];

def worker(ctx : C, initial : Int) : Unit {
    val message = task.receive(ctx);
    if (message.kind == 0) {
        print(message.value.left[0]);
        message.value.left[0] = 9;
        print(message.value.right[0]);
        val emitted = task.emit(ctx, message.value);
    }
}

val inner = [1, 2, 3];
val payload = task.Payload(left = inner, right = inner);
val started = task.spawn(worker, 0);
val sent = task.send(started, payload);
inner[0] = 7;
val reply = task.recv(started);
print(reply.kind);
print(reply.value.left[0]);
print(reply.value.right[0]);
print(inner[0]);
print(task.join(started));
""", "1\n9\n0\n9\n9\n7\n0\n");
}

def try_and_close(u : Unit) : Unit {
    compiler.check_stdout("try receive and close", """
import std.task as task;
type C = task.Context[task.Payload, task.Payload];
type T = task.Task[task.Payload, task.Payload];

def worker(ctx : C, initial : Int) : Unit {
    val message = task.receive(ctx);
    if (message.kind == 2) { print("closed"); }
}

val started = task.spawn(worker, 0);
print(task.try_recv(started).kind);
task.close_input(started);
print(task.join(started));
""", "1\nclosed\n0\n");
}


def cancel_blocked_receive(u : Unit) : Unit {
    compiler.check_stdout("cancel blocked receive", """
import std.task as task;
type C = task.Context[task.Payload, task.Payload];
type T = task.Task[task.Payload, task.Payload];

def worker(ctx : C, initial : Int) : Unit {
    val message = task.receive(ctx);
    print("unreachable");
}

val started = task.spawn(worker, 0);
task.cancel(started);
val payload = task.Payload(left = [1], right = [1]);
val sent = task.send(started, payload);
print(sent);
print(task.join(started));
""", "false\n1\n");
}

def channel_intrinsics(u : Unit) : Unit {
    compiler.check_stdout("all channel intrinsics", """
import std.task as task;
type C = task.Context[task.Payload, task.Payload];
type T = task.Task[task.Payload, task.Payload];

def worker(ctx : C, initial : Int) : Unit {
    val poll = task.try_receive;
    print(poll(ctx).kind);
    val offer = task.try_emit;
    val ready = offer(ctx, task.Payload(left = [0], right = [0]));
    val first = task.receive(ctx);
    val second = task.receive(ctx);
    print(first.value.left[0]);
    print(second.value.left[0]);
    val reply = task.emit(ctx, task.Payload(left = [first.value.left[0] + second.value.left[0]], right = [0]));
}

val started = task.spawn(worker, 0);
val ready = task.recv(started);
val offer = task.try_send;
val accepted = offer(started, task.Payload(left = [10], right = [10]));
val sent = task.send(started, task.Payload(left = [20], right = [20]));
task.close_input(started);
val reply = task.recv(started);
val joined = task.join(started);
print(accepted);
print(reply.kind);
print(reply.value.left[0]);
print(joined);
print(task.try_recv(started).kind);
""", "1\n10\n20\ntrue\n0\n30\n0\n2\n");
}


def shared_initial(u : Unit) : Unit {
    compiler.check_stdout("shared initial", """
import std.task as task;
type C = task.Context[task.Payload, task.Payload];
type T = task.Task[task.Payload, task.Payload];

record Shared { value : Array[Int] }

def worker(ctx : C, shared : Shared) : Unit {
    val message = task.receive(ctx);
    print(shared.value[0]);
}

val shared = Shared([7]);
val started = task.spawn_shared(worker, shared);
val sent = task.send(started, task.Payload(left = [0], right = [0]));
print(task.join(started));
""", "7\n0\n");
}


def join_results(u : Unit) : Unit {
    compiler.check_stdout("join result", """
import std.task as task;
from std.task import TaskCompleted, TaskCancelled, TaskFailed, TaskRunning, TaskFinished;
type C = task.Context[task.Payload, task.Payload];
type T = task.Task[task.Payload, task.Payload];

def worker(ctx : C, initial : Int) : Unit { }
def bad(ctx : C, initial : Int) : Unit {
    task.fail(ctx, task.TaskError(kind = "Boom", message = "bad"));
}

val completed = task.spawn(worker, 0);
match task.join_result(completed) {
    case TaskCompleted => print("completed");
    case TaskCancelled => print("cancelled");
    case TaskFailed { error } => print("failed:" + error.kind);
}
val failed = task.spawn(bad, 0);
match task.join_result(failed) {
    case TaskCompleted => print("completed");
    case TaskCancelled => print("cancelled");
    case TaskFailed { error } => print(error.kind);
}
""", "completed\nBoom\n");
}

def try_join_result(u : Unit) : Unit {
    compiler.check_stdout("try join", """
import std.task as task;
from std.task import TaskCompleted, TaskCancelled, TaskFailed, TaskRunning, TaskFinished;
type C = task.Context[task.Payload, task.Payload];
type T = task.Task[task.Payload, task.Payload];

def spinner(ctx : C, initial : Int) : Unit {
    while (true) { val ignored = initial + 1; }
}

val started = task.spawn(spinner, 0);
match task.try_join(started) {
    case TaskRunning => print("running");
    case TaskFinished { result } => print("finished");
}
task.cancel(started);
match task.join_result(started) {
    case TaskCompleted => print("completed");
    case TaskCancelled => print("cancelled");
    case TaskFailed { error } => print("failed");
}
""", "running\ncancelled\n");
}


def channel_results(u : Unit) : Unit {
    compiler.check_stdout("channel results", """
import std.task as task;
from std.task import SendOk, SendWouldBlock, SendClosed, SendCancelled, SendFailed, TaskReceived, TaskReceiveClosed, TaskReceiveCancelled;
type C = task.Context[task.Payload, task.Payload];
type T = task.Task[task.Payload, task.Payload];

def worker(ctx : C, initial : Int) : Unit {
    match task.receive_result(ctx) {
        case TaskReceived { value } => {
            print(value.left[0]);
            match task.emit_result(ctx, task.Payload(left = [value.left[0] + 1], right = [0])) {
                case SendOk => { }
                case SendWouldBlock => { print("wouldblock"); }
                case SendClosed => { print("closed"); }
                case SendCancelled => { print("cancelled"); }
                case SendFailed { error } => { print(error.kind); }
            }
        }
        case TaskReceiveClosed => { print("receive-closed"); }
        case TaskReceiveCancelled => { print("receive-cancelled"); }
    }
}

val started = task.spawn(worker, 0);
match task.send_result(started, task.Payload(left = [7], right = [0])) {
    case SendOk => { }
    case SendWouldBlock => print("wouldblock");
    case SendClosed => print("closed");
    case SendCancelled => print("cancelled");
    case SendFailed { error } => print(error.kind);
}
match task.recv_result(started) {
    case TaskReceived { value } => print(value.left[0]);
    case TaskReceiveClosed => print("receive-closed");
    case TaskReceiveCancelled => print("receive-cancelled");
}
print(task.join(started));
""", "7\n8\n0\n");
}

def poll_results(u : Unit) : Unit {
    compiler.check_stdout("poll results", """
import std.task as task;
from std.task import TaskMessage, TaskEmpty, TaskOutputClosed, TaskPollCancelled, TaskReceived, TaskReceiveClosed, TaskReceiveCancelled;
type C = task.Context[task.Payload, task.Payload];
type T = task.Task[task.Payload, task.Payload];

def idle(ctx : C, initial : Int) : Unit {
    match task.receive_result(ctx) {
        case TaskReceived { value } => { }
        case TaskReceiveClosed => { }
        case TaskReceiveCancelled => { }
    }
}

val started = task.spawn(idle, 0);
match task.try_recv_result(started) {
    case TaskMessage { value } => print("message");
    case TaskEmpty => print("empty");
    case TaskOutputClosed => print("closed");
    case TaskPollCancelled => print("cancelled");
}
task.close_input(started);
print(task.join(started));
""", "empty\n0\n");
}


def queue_options(u : Unit) : Unit {
    compiler.check_stdout("task options", """
import std.task as task;
from std.task import SendOk, SendWouldBlock, SendClosed, SendCancelled, SendFailed;
type C = task.Context[task.Payload, task.Payload];
type T = task.Task[task.Payload, task.Payload];

def worker(ctx : C, initial : Int) : Unit {
    val message = task.receive(ctx);
}

val options = task.TaskOptions(inbox_capacity = 1, outbox_capacity = 1,
    max_message_bytes = 8, max_queued_bytes = 8);
val started = task.spawn_with(worker, 0, options);
val large = task.Payload(left = new Array[Int](100, 0), right = [0]);
match task.send_result(started, large) {
    case SendFailed { error } => print(error.kind);
    case SendOk => print("unexpected result");
    case SendWouldBlock => print("unexpected result");
    case SendClosed => print("unexpected result");
    case SendCancelled => print("unexpected result");
}
task.close_input(started);
print(task.join(started));
""", "MessageTooLarge\n0\n");
}


test.run("tasks", [test.group("runtime", [
    test.test_case("completed task", completed),
    test.test_case("isolated global read", denied_read),
    test.test_case("isolated global write", denied_write),
    test.test_case("context query", context_query),
    test.test_case("cancelled task", cancelled),
    test.test_case("function values", function_values),
    test.test_case("higher order calls", higher_order),
    test.test_case("cached function values", cached_function_values),
    test.test_case("message copy", message_copy),
    test.test_case("try receive and close", try_and_close),
    test.test_case("cancel blocked receive", cancel_blocked_receive),
    test.test_case("all channel intrinsics", channel_intrinsics),
    test.test_case("shared initial", shared_initial),
    test.test_case("join result", join_results),
    test.test_case("try join", try_join_result),
    test.test_case("channel results", channel_results),
    test.test_case("poll results", poll_results),
    test.test_case("task options", queue_options)
])]);
