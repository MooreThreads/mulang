#include "mulang_tensor/backend.h"
#include "mulang_vm/autodiff.hpp"
#include "mulang_vm/vm.hpp"
#include <chrono>
#include <cmath>
#include <iostream>
#include <thread>
using namespace mulang_vm;
namespace {
void check(bool value, const char *message) {
  if (!value)
    throw std::runtime_error(message);
}
ObjPtr call(Heap &heap, MetadataSpace &metadata, ObjPtr self,
            const std::string &name, std::vector<ObjPtr> args = {}) {
  static const BytecodeImage image = [] {
    BytecodeImage result;
    for (const auto &method : tensor_numeric_methods())
      result.strings.push_back(method.name);
    return result;
  }();
  Handle receiver(heap, self);
  ScopedRoots roots(heap, args);
  auto *type = static_cast<TypeObj *>(make_tensor_type(metadata, image));
  for (const auto &entry : type->method_table)
    if (image.strings[entry.name_sid] == name)
      return entry.native_fn(heap, metadata, image, receiver.get(), args);
  throw std::runtime_error("missing Tensor method");
}
ObjPtr pass(Heap &heap, MetadataSpace &metadata, ObjPtr x) {
  Handle input(heap, x), scope(heap, ad_begin(heap));
  ad_dispatch(heap, 1, scope.get(), input.get());
  Handle product(heap,
                 call(heap, metadata, input.get(), "matmul", {input.get()}));
  Handle sum(heap, call(heap, metadata, product.get(), "sum"));
  Handle graph(heap, ad_finish(heap, scope.get(), sum.get()));
  auto type = metadata.make_record_type(100, RuntimeKlassKind::Record,
                                        "__mod_std__autodiff__Recording",
                                        {"graph", "value"}, {});
  return heap.make_record(type, {graph.get(), sum.get()});
}
void runtime(size_t workers) {
  MetadataSpace metadata;
  GcOptions options;
  options.workers = workers;
  options.stress_allocations = true;
  options.eden_bytes = 65536;
  options.survivor_bytes = 65536;
  options.old_max_bytes = 4 * 1024 * 1024;
  Heap heap(metadata, options);
  MutatorSession mutator(heap, [] { return std::vector<ObjPtr *>{}; });
  Handle tag(heap, heap.make_string("F64"));
  Handle x(heap, tensor_construct(heap, tag.get(), {2, 2}, nullptr, 1));
  AdContext context(heap, 42);
  for (auto fail_after : {0, 1, 2, 4, 8, 12, 24, 50}) {
    Handle p(heap, pass(heap, metadata, x.get()));
    heap.fail_allocation_after(fail_after);
    bool failed = false;
    try {
      ad_dispatch(heap, 2, p.get(), nullptr);
    } catch (const GcOutOfMemory &) {
      failed = true;
    }
    heap.fail_allocation_after(-1);
    auto *g = static_cast<AdGraphObj *>(
        static_cast<RecordObj *>(p.get())->fields[0].load());
    if (failed) {
      check(g->state == AdState::Failed,
            "backward allocation failure must fail the Recording");
      for (auto &ref : g->refs)
        check(!ref.load(), "failed backward retained partial gradients");
    } else {
      check(g->state == AdState::Done, "successful backward state");
      Handle gradient(heap, ad_dispatch(heap, 4, p.get(), x.get()));
      const auto view = tensor_borrow(gradient.get());
      const auto *values = static_cast<const double *>(view.data);
      for (size_t i = 0; i < 4; ++i)
        check(values[i] == 4.0, "runtime gradient mismatch");
    }
    check(!context.active, "backward leaked recording context");
    const auto view = tensor_borrow(x.get());
    const auto *values = static_cast<const double *>(view.data);
    for (size_t i = 0; i < 4; ++i)
      check(values[i] == 1.0, "backward failure modified a parameter");
    ad_dispatch(heap, 6, p.get(), nullptr);
  }
  // Stable identities and weak graph memberships must survive relocation and
  // disappear when abandoned recordings become unreachable.
  {
    Handle p(heap, pass(heap, metadata, x.get()));
    bool refused = false;
    try {
      ad_check_transfer(heap, x.get());
    } catch (const VmError &) {
      refused = true;
    }
    check(refused, "pending graph allowed cross-task transfer");
    heap.wait_gc(heap.request_gc(GcOperation::Full));
    ad_dispatch(heap, 2, p.get(), nullptr);
    ad_check_transfer(heap, x.get());
  }
  { Handle abandoned(heap, pass(heap, metadata, x.get())); }
  heap.wait_gc(heap.request_gc(GcOperation::Full));
  context.prune();
  ad_check_transfer(heap, x.get());
  const auto baseline = heap.old_used() + heap.young_used();
  for (size_t i = 0; i < 120; ++i) {
    Handle p(heap, pass(heap, metadata, x.get()));
    ad_dispatch(heap, 2, p.get(), nullptr);
    if (i % 2)
      ad_dispatch(heap, 6, p.get(), nullptr);
  }
  heap.wait_gc(heap.request_gc(GcOperation::Full));
  context.prune();
  check(heap.old_used() + heap.young_used() <= baseline + 4096,
        "autodiff graph memory grows across batches");
  check(heap.stats().minor_count > 0, "autodiff test did not move objects");
}
void u16(std::vector<uint8_t> &bytes, uint16_t value) {
  bytes.push_back(value & 255);
  bytes.push_back(value >> 8);
}
void u32(std::vector<uint8_t> &bytes, uint32_t value) {
  u16(bytes, value & 65535);
  u16(bytes, value >> 16);
}
void op(std::vector<uint8_t> &bytes, Opcode value) {
  bytes.push_back(static_cast<uint8_t>(value));
}
BytecodeImage cancellation_program() {
  BytecodeImage image;
  image.strings = {"main", "worker", "callback", "bad"};
  CodeObject main{};
  main.code_id = 0;
  main.register_count = 1;
  op(main.instructions, Opcode::LoadUnit);
  u16(main.instructions, 0);
  op(main.instructions, Opcode::Return);
  u16(main.instructions, 0);
  CodeObject worker{};
  worker.code_id = 1;
  worker.param_count = 2;
  worker.register_count = 4;
  op(worker.instructions, Opcode::MakeClosure);
  u16(worker.instructions, 2);
  u32(worker.instructions, 2);
  u16(worker.instructions, 0);
  op(worker.instructions, Opcode::Autodiff);
  for (auto value : {3, 0, 2, 2})
    u16(worker.instructions, value);
  op(worker.instructions, Opcode::Return);
  u16(worker.instructions, 3);
  CodeObject callback{};
  callback.code_id = 2;
  callback.param_count = 1;
  callback.register_count = 1;
  op(callback.instructions, Opcode::Jmp);
  u32(callback.instructions, static_cast<uint32_t>(-5));
  CodeObject bad = worker;
  bad.code_id = 3;
  bad.instructions[3] = 4; // closure code id at offset 3
  CodeObject fail{};
  fail.code_id = 4;
  fail.param_count = 1;
  fail.register_count = 1;
  op(fail.instructions, Opcode::LoadUnit);
  u16(fail.instructions, 0);
  op(fail.instructions, Opcode::Return);
  u16(fail.instructions, 0);
  image.codes = {main, worker, callback, bad, fail};
  image.entry.entry_code_id = 0;
  return image;
}
void cancellation() {
  auto image = cancellation_program();
  VM vm;
  vm.begin(image);
  vm.run_main();
  const auto worker = vm.spawn(1);
  std::this_thread::sleep_for(std::chrono::milliseconds(25));
  vm.cancel(worker);
  check(vm.join(worker).status == VM::TaskStatus::Cancelled,
        "AD callback cancellation failed");
  const auto bad = vm.spawn(3);
  const auto failed = vm.join(bad);
  check(failed.status == VM::TaskStatus::Failed &&
            failed.error.find("expects a Tensor") != std::string::npos,
        "AD callback failure was not reported");
  const auto again = vm.spawn(1);
  std::this_thread::sleep_for(std::chrono::milliseconds(25));
  vm.cancel(again);
  check(vm.join(again).status == VM::TaskStatus::Cancelled,
        "failed callback polluted another task");
  vm.end();
  vm.execute(image); // VM remains reusable after cancelled/failed recordings.
}
} // namespace
int main() {
  try {
    for (auto workers : {1, 2, 4})
      runtime(workers);
    cancellation();
    std::cout << "PASS autodiff allocation failures, graph reclamation, task "
                 "cancellation and moving GC (1/2/4 workers)\n";
    return 0;
  } catch (const std::exception &error) {
    std::cerr << error.what() << "\n";
    return 1;
  }
}
