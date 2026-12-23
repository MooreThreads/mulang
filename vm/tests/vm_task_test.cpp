#include "mulang_vm/vm.hpp"

#include <chrono>
#include <cstdlib>
#include <iostream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

using namespace mulang_vm;

namespace {
void check(bool value, const char* message) {
  if (!value) throw std::runtime_error(message);
}
void u16(std::vector<std::uint8_t>& bytes, std::uint16_t value) {
  bytes.push_back(static_cast<std::uint8_t>(value & 255));
  bytes.push_back(static_cast<std::uint8_t>(value >> 8));
}
void u32(std::vector<std::uint8_t>& bytes, std::uint32_t value) {
  u16(bytes, static_cast<std::uint16_t>(value & 65535));
  u16(bytes, static_cast<std::uint16_t>(value >> 16));
}
void i32(std::vector<std::uint8_t>& bytes, std::int32_t value) {
  u32(bytes, static_cast<std::uint32_t>(value));
}
void op(std::vector<std::uint8_t>& bytes, Opcode opcode) {
  bytes.push_back(static_cast<std::uint8_t>(opcode));
}
void ret(std::vector<std::uint8_t>& bytes, std::uint16_t src) {
  op(bytes, Opcode::Return);
  u16(bytes, src);
}

BytecodeImage program() {
  BytecodeImage image;
  image.strings = {"main", "data"};
  image.consts = {{ConstTag::Int64, 0, std::int64_t{0}}, {ConstTag::Int64, 0, std::int64_t{1}}};
  image.globals = {{1, 0, GlobalInitKind::Uninitialized, 0}};

  CodeObject main{};
  main.code_id = 0;
  main.register_count = 1;
  op(main.instructions, Opcode::LoadUnit);
  u16(main.instructions, 0);
  ret(main.instructions, 0);

  CodeObject complete{};
  complete.code_id = 1;
  complete.register_count = 2;
  complete.param_count = 2;
  ret(complete.instructions, 0);

  CodeObject read_global{};
  read_global.code_id = 2;
  read_global.register_count = 2;
  read_global.param_count = 2;
  op(read_global.instructions, Opcode::LoadGlobal);
  u16(read_global.instructions, 0);
  u16(read_global.instructions, 0);
  ret(read_global.instructions, 0);

  CodeObject write_global{};
  write_global.code_id = 3;
  write_global.register_count = 2;
  write_global.param_count = 2;
  op(write_global.instructions, Opcode::StoreGlobal);
  u16(write_global.instructions, 0);
  u16(write_global.instructions, 1);
  ret(write_global.instructions, 0);

  CodeObject spin{};
  spin.code_id = 4;
  spin.register_count = 2;
  spin.param_count = 2;
  op(spin.instructions, Opcode::Jmp);
  i32(spin.instructions, -5);  // back to the first instruction

  CodeObject churn{};
  churn.code_id = 5;
  churn.register_count = 2;
  churn.param_count = 2;
  churn.const_refs = {0};
  for (int i = 0; i < 4000; ++i) {
    op(churn.instructions, Opcode::LoadConst);
    u16(churn.instructions, 0);
    u16(churn.instructions, 0);
  }
  ret(churn.instructions, 0);

  CodeObject waiter{};
  waiter.code_id = 6;
  waiter.register_count = 2;
  waiter.param_count = 2;
  waiter.const_refs = {1};
  op(waiter.instructions, Opcode::LoadConst);
  u16(waiter.instructions, 1);
  u16(waiter.instructions, 0);
  op(waiter.instructions, Opcode::TaskJoin);
  u16(waiter.instructions, 0);
  u16(waiter.instructions, 1);
  ret(waiter.instructions, 0);

  image.codes = {main, complete, read_global, write_global, spin, churn, waiter};
  image.entry.entry_code_id = 0;
  return image;
}

bool is_unit(ObjPtr value) { return value != nullptr && value->kind == ObjectKind::Unit; }

// Each bytecode task controls only endpoints issued to it. A waiting parent
// creates its own child rather than fabricating an integer task ID.
BytecodeImage waiting_parent(bool channel = false, bool sending = false) {
  auto image = program();
  image.globals.push_back({0, 0, GlobalInitKind::CodeObject, 4});
  auto& parent = image.codes[6];
  parent.register_count = 5;
  auto& code = parent.instructions; code.clear();
  op(code, Opcode::LoadGlobal); u16(code, 2); u16(code, 1);
  op(code, Opcode::Spawn); u16(code, 3); u16(code, 2); u16(code, 1);
  // Signal that the parent reached its wait, without exporting a child handle.
  op(code, Opcode::TaskEmit); u16(code, 4); u16(code, 0); u16(code, 1);
  if (channel && sending) {
    for (int i = 0; i < 9; ++i) {
      op(code, Opcode::TaskSend); u16(code, 4); u16(code, 3); u16(code, 1);
    }
  } else {
    op(code, channel ? Opcode::TaskRecv : Opcode::TaskJoin);
    u16(code, 4); u16(code, 3);
  }
  ret(code, 4);
  return image;
}

void cancel_join(const GcOptions& options) {
  const auto image = waiting_parent();
  VM vm(options); vm.begin(image); vm.run_main();
  const auto parent = vm.spawn(6);
  check(vm.recv(parent).kind == VM::MessageResult::Kind::Message, "parent must start");
  vm.cancel(parent);
  check(vm.join(parent).status == VM::TaskStatus::Cancelled, "join must respond to caller cancellation");
  vm.end();
}

void concurrent_join(const GcOptions& options) {
  const auto image = program();
  VM vm(options); vm.begin(image); vm.run_main();
  const auto target = vm.spawn(4);
  VM::TaskResult other;
  // The embedding API is trusted to join a handle from host threads. Language
  // siblings cannot acquire one another's control endpoints.
  std::thread waiter([&] { other = vm.join(target); });
  const auto churn = vm.spawn(5);
  std::thread canceller([&] {
    std::this_thread::sleep_for(std::chrono::milliseconds(50)); vm.cancel(target);
  });
  const auto result = vm.join(target);
  canceller.join(); waiter.join();
  check(result.status == VM::TaskStatus::Cancelled && other.status == result.status,
        "concurrent joins must complete during GC");
  check(vm.join(churn).status == VM::TaskStatus::Completed, "GC-producing task must complete");
  check(vm.join(target).status == VM::TaskStatus::Cancelled, "repeated join must preserve the result");
  vm.end();
}

void execute_return(GcOptions options) {
  auto image = program();
  image.strings.push_back("expected return value");
  image.strings.push_back("std.task.Task");
  image.strings.push_back("id");
  image.consts.push_back({ConstTag::String, 0, std::uint32_t{2}});
  image.globals.push_back({0, 0, GlobalInitKind::CodeObject, 5});
  image.record_types.push_back({100, 3, KlassKind::Record, {4}, {}});
  auto& main = image.codes[0];
  main.register_count = 4;
  main.const_refs = {0, 2};
  main.instructions.clear();
  op(main.instructions, Opcode::LoadGlobal); u16(main.instructions, 0); u16(main.instructions, 1);
  op(main.instructions, Opcode::LoadConst); u16(main.instructions, 1); u16(main.instructions, 0);
  op(main.instructions, Opcode::Spawn); u16(main.instructions, 2); u16(main.instructions, 0); u16(main.instructions, 1);
  op(main.instructions, Opcode::LoadConst); u16(main.instructions, 3); u16(main.instructions, 1);
  ret(main.instructions, 3);
  options.stress_allocations = true;
  options.promotion_age = 255;
  VM vm(options);
  for (int i = 0; i < 20; ++i) {
    ObjPtr result = vm.execute(image);
    check(result && mark_word::is_normal(result->mark.load()), "execute returned a forwarded object");
    const auto* text = dynamic_cast<StringObj*>(result);
    check(text && text->value == "expected return value", "execute result lost during shutdown GC");
  }
}

void cancel_channel(const GcOptions& options, bool sending) {
  const auto image = waiting_parent(true, sending);
  VM vm(options); vm.begin(image); vm.run_main();
  const auto parent = vm.spawn(6);
  check(vm.recv(parent).kind == VM::MessageResult::Kind::Message, "parent must start");
  std::this_thread::sleep_for(std::chrono::milliseconds(20));
  vm.cancel(parent);
  check(vm.join(parent).status == VM::TaskStatus::Cancelled, "channel wait must respond to caller cancellation");
  vm.end();
}

void channel_gc(GcOptions options) {
  options.stress_allocations = true;
  options.promotion_age = 255;
  for (int kind : {0, 1, 2}) {
    auto image = program();
    image.strings.insert(image.strings.end(), {
        "std.task.Payload", "left", "right", "std.task.Message", "value", "kind"});
    image.record_types = {{100, 2, KlassKind::Record, {3, 4}, {}},
                          {101, 5, KlassKind::Record, {6, 7}, {}}};
    auto& main = image.codes[0];
    image.globals.push_back({0, 0, GlobalInitKind::CodeObject, kind == 1 ? 4u : 1u});
    main.register_count = 4;
    main.instructions.clear();
    op(main.instructions, Opcode::LoadGlobal); u16(main.instructions, 2); u16(main.instructions, 1);
    op(main.instructions, Opcode::LoadUnit); u16(main.instructions, 3);
    op(main.instructions, Opcode::Spawn); u16(main.instructions, 0); u16(main.instructions, 2); u16(main.instructions, 3);
    if (kind != 1) {
      op(main.instructions, Opcode::TaskJoin); u16(main.instructions, 1); u16(main.instructions, 0);
    }
    op(main.instructions, Opcode::TaskTryRecv); u16(main.instructions, 1); u16(main.instructions, 0);
    ret(main.instructions, 1);
    if (kind == 0) {
      auto& emitter = image.codes[1];
      emitter.register_count = 5;
      emitter.const_refs = {1};
      emitter.instructions.clear();
      op(emitter.instructions, Opcode::LoadConst);
      u16(emitter.instructions, 1); u16(emitter.instructions, 0);
      op(emitter.instructions, Opcode::MakeArray);
      u16(emitter.instructions, 2); u16(emitter.instructions, 2);
      u16(emitter.instructions, 1); u16(emitter.instructions, 1);
      op(emitter.instructions, Opcode::MakeRecord);
      u16(emitter.instructions, 3); u32(emitter.instructions, 100); u16(emitter.instructions, 2);
      u16(emitter.instructions, 2); u16(emitter.instructions, 2);
      op(emitter.instructions, Opcode::TaskEmit);
      u16(emitter.instructions, 4); u16(emitter.instructions, 0); u16(emitter.instructions, 3);
      ret(emitter.instructions, 4);
    }
    VM vm(options);
    vm.begin(image);
    ObjPtr result = vm.run_main();
    check(result && result->kind == ObjectKind::Record, "expected Message record");
    const auto& fields = static_cast<RecordObj*>(result)->fields;
    check(fields[1] && fields[1]->kind == ObjectKind::Int
              && static_cast<IntObj*>(fields[1].load())->value == kind, "message kind must survive GC");
    ObjPtr payload = fields[0];
    check(payload && mark_word::is_normal(payload->mark.load()), "message payload must not be forwarded");
    check(payload->kind == ObjectKind::Record, "payload must survive GC");
    const auto& arrays = static_cast<RecordObj*>(payload)->fields;
    for (std::size_t i = 0; i < 2; ++i) {
      check(arrays[i] && arrays[i]->kind == ObjectKind::Array, "payload arrays must survive GC");
      const auto& items = static_cast<ArrayObj*>(arrays[i].load())->items;
      check(items.size() == (kind == 0 ? 2 : 0), "payload array length must survive GC");
      if (kind == 0) {
        check(items[0] && items[0]->kind == ObjectKind::Int
                  && static_cast<IntObj*>(items[0].load())->value == 1, "queued scalar must survive GC");
        check(items[0].load() == items[1].load(), "shared scalar identity must survive GC");
      }
    }
    if (kind == 0) check(arrays[0].load() == arrays[1].load(), "message aliasing must survive GC");
    vm.end();
  }
}

BytecodeImage array_program(std::size_t count, DefaultValueKind kind) {
  auto image = program();
  image.consts.push_back({ConstTag::Int64, 0, static_cast<std::int64_t>(count)});
  auto& main = image.codes[0];
  main.register_count = 2;
  main.const_refs = {2};
  auto& code = main.instructions;
  code.clear();
  op(code, Opcode::LoadConst); u16(code, 0); u16(code, 0);
  // Int defaults are distinct heap objects; Bool defaults share one singleton.
  op(code, Opcode::NewArray); u16(code, 1); u16(code, 0);
  code.push_back(static_cast<std::uint8_t>(kind)); code.push_back(0);
  op(code, Opcode::StoreGlobal); u16(code, 0); u16(code, 1);
  ret(code, 1);
  return image;
}

void channel_budget(GcOptions options) {
  options.eden_bytes = 16 * 1024 * 1024;
  options.survivor_bytes = 16 * 1024 * 1024;
  for (std::size_t count : {20000u, 70000u}) {
    const auto image = array_program(count, DefaultValueKind::Int);
    VM vm(options);
    vm.begin(image);
    const auto target = vm.spawn(4);
    ObjPtr array = vm.run_main();
    bool rejected = false;
    try {
      vm.send(target, array, false);
    } catch (const VmError& error) {
      rejected = std::string(error.what()).find("MessageTooLarge:") == 0;
    }
    check(rejected, "shared scalar nodes must count against the message budget");
    check(vm.receive(target, false).kind == VM::MessageResult::Kind::Empty, "failed send must not publish a message");
    vm.end();
  }
  {
    // About 30% of the queue per graph: three fit, four do not. Derive
    // the count from the actual object layout rather than a fixed header size.
    constexpr auto count = (1024 * 1024 - sizeof(ArrayObj)) * 3 /
        (10 * (sizeof(IntObj) + sizeof(HeapRef)));
    const auto image = array_program(count, DefaultValueKind::Int);
    VM vm(options);
    vm.begin(image);
    const auto target = vm.spawn(4);
    ObjPtr array = vm.run_main();
    for (int i = 0; i < 3; ++i) check(vm.send(target, array, false), "message within queue budget");
    check(!vm.send(target, array, false), "scalar bytes must count against the cumulative queue budget");
    check(vm.receive(target, false).kind == VM::MessageResult::Kind::Message, "dequeue must release budget");
    check(vm.send(target, array, false), "released byte budget must be reusable");
    vm.end();
  }
  {
    const auto image = array_program(70000, DefaultValueKind::Bool);
    VM vm(options);
    vm.begin(image);
    const auto target = vm.spawn(4);
    ObjPtr array = vm.run_main();
    check(vm.send(target, array, false), "repeated references to one scalar must only count once");
    vm.end();
  }
}
void stale_handles(const GcOptions& options) {
  const auto image = program();
  VM vm(options); vm.begin(image); vm.run_main();
  const auto old = vm.spawn(1); vm.join(old); vm.end();
  vm.begin(image); vm.run_main();
  const auto current = vm.spawn(4);
  check(old.id == current.id, "test requires reused numeric task ID");
  bool rejected = false;
  try { vm.cancel(old); } catch (const VmError&) { rejected = true; }
  check(rejected && !vm.cancelled(current), "old Runtime handle must not cancel a new task");
  auto forged = current; forged.id += 1;
  rejected = false;
  try { vm.cancel(forged); } catch (const VmError&) { rejected = true; }
  check(rejected, "handle ID must match its VM-issued identity");
  const auto bad = vm.spawn(6); // Legacy raw integer TASK_JOIN is now rejected.
  const auto result = vm.join(bad);
  check(result.status == VM::TaskStatus::Failed && result.error.find("InvalidTaskHandle:") == 0,
        "raw integer bytecode must not act as an endpoint");
  vm.cancel(current); vm.join(current); vm.end();
}

void lifecycle(const GcOptions& options) {
  struct Environment {
    std::string old;
    bool existed;
    Environment() : existed(std::getenv("MULANG_TASK_LIMIT") != nullptr) {
      if (existed) old = std::getenv("MULANG_TASK_LIMIT");
      setenv("MULANG_TASK_LIMIT", "2", 1);
    }
    ~Environment() {
      if (existed) setenv("MULANG_TASK_LIMIT", old.c_str(), 1);
      else unsetenv("MULANG_TASK_LIMIT");
    }
  } environment;
  for (bool fail : {false, true}) {
    auto image = waiting_parent();
    auto& code = image.codes[6].instructions;
    // Drop TASK_JOIN and return immediately after emitting the startup signal.
    code.resize(code.size() - 8);
    if (fail) {
      op(code, Opcode::LoadGlobal); u16(code, 4); u16(code, 0); // denied data global
    }
    ret(code, 4);
    VM vm(options); vm.begin(image); vm.run_main();
    const auto parent = vm.spawn(6);
    check(vm.join(parent).status == (fail ? VM::TaskStatus::Failed : VM::TaskStatus::Completed),
          "parent must preserve its own completion status");
    // With a limit of two, both slots are reusable only if the descendant has
    // already been cancelled, joined and detached before the parent completes.
    const auto first = vm.spawn(4), second = vm.spawn(4);
    bool rejected = false;
    try { vm.spawn(1); } catch (const VmError& error) {
      rejected = std::string(error.what()).find("TaskLimitExceeded:") == 0;
    }
    check(rejected, "active task admission limit must be enforced");
    vm.cancel(first); vm.join(first); vm.cancel(second); vm.join(second);
    const auto next = vm.spawn(1);
    check(vm.join(next).status == VM::TaskStatus::Completed, "completed tasks release admission slots");
    vm.end();
  }
}

void completed_retention(const GcOptions& options) {
  auto image = program();
  image.consts.push_back({ConstTag::Int64, 0, std::int64_t{4000}});
  auto& emitter = image.codes[1];
  emitter.register_count = 4; emitter.const_refs = {2};
  auto& code = emitter.instructions; code.clear();
  op(code, Opcode::LoadConst); u16(code, 1); u16(code, 0);
  op(code, Opcode::NewArray); u16(code, 2); u16(code, 1);
  code.push_back(static_cast<std::uint8_t>(DefaultValueKind::Int)); code.push_back(0);
  op(code, Opcode::TaskEmit); u16(code, 3); u16(code, 0); u16(code, 2);
  ret(code, 3);
  VM vm(options); vm.begin(image); vm.run_main();
  for (int i = 0; i < 80; ++i) {
    const auto task = vm.spawn(1);
    check(vm.join(task).status == VM::TaskStatus::Completed, "unobserved completed output must be reclaimable");
    // No recv: once this host handle dies, its queued output must stop being a
    // GC root. Retaining every task would exceed this test's 8 MiB old heap.
  }
  vm.end();
}

}  // namespace

int main(int argc, char** argv) {
  try {
    const auto image = program();
    GcOptions options;
    options.eden_bytes = 64 * 1024;
    options.survivor_bytes = 64 * 1024;
    options.old_max_bytes = 8 * 1024 * 1024;
    options.workers = 2;
    options.cms_enabled = false;
    if (argc > 1) {
      const std::string scenario = argv[1];
      if (scenario == "cancel-join") cancel_join(options);
      else if (scenario == "concurrent-join") concurrent_join(options);
      else if (scenario == "execute-return") execute_return(options);
      else if (scenario == "cancel-send") cancel_channel(options, true);
      else if (scenario == "cancel-recv") cancel_channel(options, false);
      else if (scenario == "channel-gc") channel_gc(options);
      else if (scenario == "channel-budget") channel_budget(options);
      else if (scenario == "stale-handles") stale_handles(options);
      else if (scenario == "lifecycle") lifecycle(options);
      else if (scenario == "completed-retention") completed_retention(options);
      else throw std::invalid_argument("unknown task test");
      std::cout << "PASS: task " << scenario << '\n';
      return 0;
    }
    VM vm(options);

    bool rejected = false;
    try {
      vm.spawn(1);
    } catch (const std::logic_error&) {
      rejected = true;
    }
    check(rejected, "spawn outside an execution must be rejected");

    check(is_unit(vm.execute(image)), "main entry must return Unit");

    vm.begin(image);
    check(is_unit(vm.run_main()), "run_main must return the entry value");
    bool main_twice = false;
    try {
      vm.run_main();
    } catch (const std::logic_error&) {
      main_twice = true;
    }
    check(main_twice, "run_main must not run twice");

    const auto churn = vm.spawn(5);
    auto result = vm.join(churn);
    check(result.status == VM::TaskStatus::Completed, "allocation-heavy task must complete");

    const auto completed = vm.spawn(1);
    result = vm.join(completed);
    check(result.status == VM::TaskStatus::Completed, "task must complete");
    check(result.error.empty(), "completed task must have no error");

    const auto read = vm.spawn(2);
    result = vm.join(read);
    check(result.status == VM::TaskStatus::Failed, "global read must fail the task");
    check(result.error.find("GlobalAccessDenied") != std::string::npos, "global read error kind");

    const auto write = vm.spawn(3);
    result = vm.join(write);
    check(result.status == VM::TaskStatus::Failed, "global write must fail the task");
    check(result.error.find("GlobalAccessDenied") != std::string::npos, "global write error kind");

    const auto spin = vm.spawn(4);
    check(!vm.cancelled(spin), "new task is not cancelled");
    vm.cancel(spin);
    check(vm.cancelled(spin), "cancel must be visible");
    result = vm.join(spin);
    check(result.status == VM::TaskStatus::Cancelled, "spin task must be cancelled");

    bool bad_entry = false;
    try {
      vm.spawn(0);
    } catch (const VmError&) {
      bad_entry = true;
    }
    check(bad_entry, "entry with the wrong arity must be rejected");

    bool unknown = false;
    try {
      vm.join(VM::TaskHandle{999});
    } catch (const VmError&) {
      unknown = true;
    }
    check(unknown, "unknown task handle must be rejected");
    vm.end();

    // end() must cancel and join a running task without an explicit join.
    vm.begin(image);
    vm.run_main();
    (void)vm.spawn(4);
    vm.end();

    // A task may be started after main has finished.
    vm.begin(image);
    vm.run_main();
    const auto late = vm.spawn(1);
    check(vm.join(late).status == VM::TaskStatus::Completed, "late task must complete");
    vm.end();

    std::cout << "PASS: task spawn/join/cancel, global isolation and shutdown\n";
  } catch (const std::exception& error) {
    std::cerr << "FAIL: " << error.what() << '\n';
    return 1;
  }
  return 0;
}
