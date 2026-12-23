#include "mulang_vm/heap.hpp"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <iostream>
#include <random>
#include <stdexcept>
#include <string>
#include <thread>
#include <unordered_map>
#include <sstream>

using namespace mulang_vm;
namespace {
void check(bool condition, const char* message) { if (!condition) throw std::runtime_error(message); }
GcOptions configuration(std::size_t workers) {
  GcOptions options;
  options.workers = workers;
  options.eden_bytes = 4 * 1024 * 1024;
  options.survivor_bytes = 4 * 1024 * 1024;
  options.old_max_bytes = 32 * 1024 * 1024;
  options.large_object_bytes = 1024 * 1024;
  options.cms_enabled = false;
  return options;
}
ObjPtr dummy_native(Heap&, MetadataSpace&, const BytecodeImage&, ObjPtr receiver, const std::vector<ObjPtr>&) { return receiver; }
void noop_destroy(void*) {}
std::int64_t integer(ObjPtr object) {
  check(object && object->kind == ObjectKind::Int, "expected Int");
  return static_cast<IntObj*>(object)->value;
}
void block_offsets() {
  OldSpace space(2048, 16384, noop_destroy);
  std::vector<void*> allocated;
  for (auto size : {48u, 80u, 576u, 32u, 64u, 768u}) allocated.push_back(space.reserve(size));
  for (auto* start : allocated) {
    auto snapshot = space.locate(start);
    check(snapshot.start == start && snapshot.state == BlockState::Reserved, "BOT block start");
    for (std::size_t i = 0; i < snapshot.size; ++i) {
      auto inside = space.locate(static_cast<std::byte*>(start) + i);
      check(inside.start == start && inside.size == snapshot.size, "BOT interior or card boundary");
    }
  }
  auto* large = space.reserve(4096);
  check(large != nullptr, "large page commit");
  check(space.locate(static_cast<std::byte*>(large) + 2048).start == large, "large object middle");
  int uncommitted;
  check(space.locate(&uncommitted).start == nullptr, "uncommitted address must be rejected");
  const auto old_identity = space.locate(allocated[1]).identity;
  space.release(allocated[1]);
  auto* reused = space.reserve(64);
  check(reused == allocated[1], "split free block reuse");
  check(space.locate(reused).identity > old_identity, "reused allocation must have new identity");
  space.release(reused);
  space.release(allocated[0]);
  check(space.locate(allocated[1]).start == allocated[0], "coalesced BOT must forget disappeared block");
  for (std::size_t i = 2; i < allocated.size(); ++i) space.release(allocated[i]);
  space.release(large);
  check(space.used() == 0 && space.largest_free() >= 4096, "all free blocks must coalesce");
  // Random splits/merges and all-byte lookup across each allocated interval.
  std::mt19937 random(20261015);
  for (int round = 0; round < 150; ++round) {
    auto* pointer = space.reserve(16 * (1 + random() % 40));
    if (pointer) allocated.push_back(pointer);
    if (round == 0) allocated.erase(allocated.begin(), allocated.begin() + 6);
    if (!allocated.empty() && random() % 2) {
      auto index = random() % allocated.size(); space.release(allocated[index]); allocated.erase(allocated.begin() + index);
    }
    for (auto* pointer : allocated) {
      auto snapshot = space.locate(pointer);
      check(snapshot.start == pointer, "random BOT start");
      for (std::size_t i = 0; i < snapshot.size; ++i)
        check(space.locate(static_cast<std::byte*>(pointer) + i).start == pointer, "random BOT interior");
    }
  }
}

std::string snapshot(const std::vector<ObjPtr>& roots) {
  std::unordered_map<ObjPtr,std::size_t> ids;
  std::vector<ObjPtr> objects;
  auto id = [&](ObjPtr object) {
    if (!object) return std::size_t{0};
    auto entry = ids.emplace(object, ids.size() + 1);
    if (entry.second) objects.push_back(object);
    return entry.first->second;
  };
  std::ostringstream out;
  for (auto* root : roots) out << id(root) << ',';
  for (std::size_t i = 0; i < objects.size(); ++i) {
    auto* object = objects[i];
    out << ';' << static_cast<unsigned>(object->kind) << ':';
    if (object->kind == ObjectKind::Int) out << integer(object);
    auto refs = object->references();
    for (std::size_t j = 0; j < refs.size; ++j) out << ',' << id(refs.data[j].load());
  }
  return out.str();
}
void differential(std::size_t workers) {
  MetadataSpace left_metadata, right_metadata;
  Heap baseline(left_metadata, configuration(1)), parallel(right_metadata, configuration(workers));
  std::vector<ObjPtr> left(12), right(12);
  std::vector<ObjPtr*> left_roots, right_roots;
  for (std::size_t i = 0; i < left.size(); ++i) { left_roots.push_back(&left[i]); right_roots.push_back(&right[i]); }
  for (int step = 0; step < 120; ++step) {
    auto mutate = [&](Heap& heap, std::vector<ObjPtr>& roots) {
      auto slot = static_cast<std::size_t>(step % 12);
      auto target = static_cast<std::size_t>((step * 7 + 3) % 12);
      roots[slot] = heap.make_array({roots[target], heap.make_int(step), roots[slot]});
      if (roots[target] && step % 3 == 0) heap.store(roots[target], static_cast<ArrayObj*>(roots[target])->items[0], roots[slot]);
    };
    mutate(baseline,left); mutate(parallel,right);
    baseline.collect_garbage(left_roots); // fresh, exact STW full trace
    parallel.collect_minor(right_roots);
    check(snapshot(left) == snapshot(right), "worker/full-trace reachable graph differential");
  }
}
void copying_graphs(std::size_t workers) {
  MetadataSpace metadata;
  Heap heap(metadata, configuration(workers));
  ObjPtr type = metadata.make_record_type(1, RuntimeKlassKind::Record, "Node", {"edge"}, {});
  ObjPtr node = heap.make_cell();
  heap.store(node, static_cast<CellObj*>(node)->value, node);
  ObjPtr pair = heap.make_cell(node);
  heap.store(node, static_cast<CellObj*>(node)->value, pair);
  std::vector<ObjPtr> values = {
    heap.make_int(17), heap.make_float(1.25f), heap.make_double(2.5), heap.make_string(std::string(1024, 'x')),
    heap.make_bool(true), heap.make_unit(), type, node,
    heap.make_tuple({node, pair}), heap.make_record(type, {node}),
    heap.make_function(123, {node}), heap.make_builtin_function(dummy_native, {node}),
    heap.make_external_function(7, 9, "external")
  };
  ObjPtr graph = heap.make_array(values);
  std::vector<ObjPtr> aliases(1024, node);
  std::vector<ObjPtr*> roots{&graph};
  for (auto& alias : aliases) roots.push_back(&alias);
  roots.push_back(&graph); roots.push_back(nullptr); // duplicate and optional roots
  for (int round = 0; round < 5; ++round) {
    heap.collect_minor(roots);
    auto& array = static_cast<ArrayObj*>(graph)->items;
    auto* moved_node = static_cast<CellObj*>(array[7].load());
    auto* moved_pair = static_cast<CellObj*>(moved_node->value.load());
    check(moved_pair->value.load() == moved_node, "two-object cycle lost");
    for (auto alias : aliases) check(alias == moved_node, "parallel alias must have one final copy");
    check(integer(array[0]) == 17, "Int copy");
    check(static_cast<FloatObj*>(array[1].load())->value == 1.25f, "Float copy");
    check(static_cast<DoubleObj*>(array[2].load())->value == 2.5, "Double copy");
    check(static_cast<StringObj*>(array[3].load())->value == std::string(1024, 'x'), "String copy/destruction");
    check(array[4].load() == metadata.make_bool(true) && array[5].load() == metadata.make_unit(), "stable metadata values");
    check(array[6].load() == type, "stable type metadata");
    check(static_cast<TupleObj*>(array[8].load())->items[0].load() == moved_node, "Tuple copy");
    check(static_cast<RecordObj*>(array[9].load())->fields[0].load() == moved_node, "Record copy");
    check(static_cast<FunctionObj*>(array[10].load())->captures[0].load() == moved_node, "Function copy");
    check(static_cast<BuiltinFunctionObj*>(array[11].load())->bound_args[0].load() == moved_node, "Builtin copy");
    auto* external = static_cast<ExternalFunctionObj*>(array[12].load());
    check(external->module_runtime_id == 7 && external->function_index == 9 && external->display_name == "external", "External copy");
  }
  ObjPtr chain = heap.make_int(99);
  for (int i = 0; i < 20000; ++i) chain = heap.make_cell(chain);
  ObjPtr wide = heap.make_array(std::vector<ObjPtr>(10000, chain));
  heap.collect_minor({&wide});
  auto* walked = static_cast<ArrayObj*>(wide)->items[0].load();
  for (int i = 0; i < 20000; ++i) walked = static_cast<CellObj*>(walked)->value.load();
  check(integer(walked) == 99, "deep graph must not recurse in C++");
  for (std::size_t i = 0; i < 10000; ++i)
    check(static_cast<ArrayObj*>(wide)->items[i].load() == static_cast<ArrayObj*>(wide)->items[0].load(), "wide graph alias");
  ObjPtr self = heap.make_cell(); heap.store(self, static_cast<CellObj*>(self)->value, self);
  heap.collect_minor({&self});
  check(static_cast<CellObj*>(self)->value.load() == self, "self cycle publication order");
  heap.collect_garbage({});
  check(heap.old_used() == 0 && heap.young_used() == 0, "full trace must collect unreachable cycles");
}
void remembered_set(std::size_t workers) {
  MetadataSpace metadata;
  auto options = configuration(workers); options.promotion_age = 10; options.large_object_bytes = 2048;
  Heap heap(metadata, options);
  ObjPtr type = metadata.make_record_type(2, RuntimeKlassKind::Record, "Old", {"x", "y"}, {});
  ObjPtr cell = heap.make_cell();
  ObjPtr record = heap.make_record(type, {nullptr, nullptr});
  ObjPtr array = heap.make_array(std::vector<ObjPtr>(2000));
  for (int i = 0; i < 10; ++i) heap.collect_minor({&cell, &record, &array});
  check(cell->generation == Obj::Generation::Old && record->generation == Obj::Generation::Old, "age promotion");
  auto* original_cell = cell;
  ObjPtr value = heap.make_string("remembered");
  heap.store(cell, static_cast<CellObj*>(cell)->value, value);
  heap.store(record, static_cast<RecordObj*>(record)->fields[1], value);
  // Dirty a distant element whose card does not contain the array header.
  heap.store(array, static_cast<ArrayObj*>(array)->items[1555], value);
  value = nullptr;
  for (int round = 0; round < 4; ++round) {
    auto* previous = static_cast<CellObj*>(cell)->value.load();
    heap.collect_minor({&cell, &record, &array});
    auto* current = static_cast<CellObj*>(cell)->value.load();
    check(current != previous, "young survivor should move each round");
    check(current == static_cast<RecordObj*>(record)->fields[1].load(), "record remembered edge");
    check(current == static_cast<ArrayObj*>(array)->items[1555].load(), "array slot-address card");
    check(static_cast<StringObj*>(current)->value == "remembered", "remembered target alive");
    check(cell == original_cell, "old generation must not move");
  }
  check(heap.stats().cards_scanned >= 8, "cards with surviving young edges must remain dirty");
  // Promotion can install old->young edges even with no mutator store in old.
  ObjPtr young = heap.make_int(71);
  ObjPtr parent = heap.make_cell(young);
  for (int i = 0; i < 9; ++i) heap.collect_minor({&parent});
  young = heap.make_int(72);
  heap.store(parent, static_cast<CellObj*>(parent)->value, young);
  heap.collect_minor({&parent}); // parent promotes, child stays young
  auto* child = static_cast<CellObj*>(parent)->value.load();
  heap.collect_minor({&parent});
  check(static_cast<CellObj*>(parent)->value.load() != child && integer(static_cast<CellObj*>(parent)->value) == 72, "promotion remembered edge");
}
void allocation_and_failure(std::size_t workers) {
  MetadataSpace metadata;
  auto options = configuration(workers); options.eden_bytes = 1024; options.survivor_bytes = 1024; options.stress_allocations = true;
  Heap heap(metadata, options);
  ObjPtr receiver = nullptr;
  MutatorSession session(heap, [&] { return std::vector<ObjPtr*>{&receiver}; });
  receiver = heap.make_cell(heap.make_int(1));
  Handle original_value(heap, static_cast<CellObj*>(receiver)->value);
  heap.fail_allocation_after(0);
  ObjPtr next = heap.make_int(2); // first attempt fails, GC, then succeeds
  heap.store(receiver, static_cast<CellObj*>(receiver)->value, next);
  check(integer(static_cast<CellObj*>(receiver)->value) == 2 && integer(original_value.get()) == 1, "allocation retry roots");
  std::vector<ObjPtr> items(2000);
  { ScopedRoots roots(heap, items);
    for (std::size_t i = 0; i < items.size(); ++i) items[i] = heap.make_int(i);
    receiver = heap.make_array(items);
  }
  for (std::size_t i = 0; i < items.size(); ++i)
    check(integer(static_cast<ArrayObj*>(receiver)->items[i]) == static_cast<std::int64_t>(i), "temporary collection root");
  session.finish(receiver);

  auto tiny = configuration(workers); tiny.eden_bytes = 4096; tiny.survivor_bytes = aligned_size(sizeof(CellObj));
  tiny.old_page_bytes = 512; tiny.old_max_bytes = 512; tiny.promotion_age = 1;
  Heap pressure(metadata, tiny);
  ObjPtr graph = nullptr;
  for (int i = 0; i < 20; ++i) graph = pressure.make_cell(graph);
  const auto before = graph;
  bool oom = false;
  try { pressure.collect_minor({&graph}); } catch (const GcOutOfMemory&) { oom = true; }
  check(oom && graph == before && !pressure.poisoned(), "promotion OOM must precede relocation");
  check(pressure.old_used() == 0, "failed reservation must release all old blocks");
  auto* cursor = graph;
  for (int i = 0; i < 20; ++i) { check(!mark_word::is_forwarded(cursor->mark.load()), "OOM left forwarding"); cursor = static_cast<CellObj*>(cursor)->value; }
  pressure.collect_minor({}); // exact pressure tracing discards all dead young
  check(pressure.young_used() == 0, "valid heap must recover after pre-move OOM");

  {
    Heap small(metadata, tiny);
    ObjPtr owner = nullptr;
    MutatorSession execution(small, [&] { return std::vector<ObjPtr*>{&owner}; });
    owner = small.make_cell(small.make_int(19));
    Handle unchanged(small, static_cast<CellObj*>(owner)->value);
    bool failed_assignment = false;
    try {
      ObjPtr replacement = small.make_array(std::vector<ObjPtr>(4096));
      small.store(owner, static_cast<CellObj*>(owner)->value, replacement);
    } catch (const GcOutOfMemory&) { failed_assignment = true; }
    check(failed_assignment && !small.poisoned(), "final allocation OOM must preserve valid heap");
    check(static_cast<CellObj*>(owner)->value.load() == unchanged.get(), "OOM must not perform subsequent field assignment");
    execution.finish(owner);
  }

  Heap fatal(metadata, configuration(workers));
  ObjPtr root = fatal.make_array(std::vector<ObjPtr>(1000, fatal.make_int(3)));
  fatal.fail_copy_after(1);
  bool failed = false;
  try { fatal.collect_minor({&root}); } catch (const std::runtime_error&) { failed = true; }
  check(failed && fatal.poisoned(), "worker failure must poison heap");
  failed = false;
  try { fatal.reset(); } catch (const std::runtime_error&) { failed = true; }
  check(failed, "fatal heap must reject reset/re-execution");

  Heap threaded_fatal(metadata, configuration(workers));
  ObjPtr fatal_root = threaded_fatal.make_array(std::vector<ObjPtr>(2000, threaded_fatal.make_int(5)));
  {
    MutatorSession execution(threaded_fatal, [&] { return std::vector<ObjPtr*>{&fatal_root}; });
    threaded_fatal.fail_copy_after(1);
    failed = false;
    try { threaded_fatal.wait_gc(threaded_fatal.request_gc()); } catch (const std::runtime_error&) { failed = true; }
    check(failed && threaded_fatal.poisoned(), "coordinator must propagate worker fatal without hanging");
  }
  failed = false;
  try { threaded_fatal.attach_mutator([] { return std::vector<ObjPtr*>{}; }); } catch (const std::runtime_error&) { failed = true; }
  check(failed, "fatal runtime must reject next execution");
}
void cms_correctness(std::size_t workers) {
  MetadataSpace metadata;
  auto options = configuration(workers); options.cms_enabled = true; options.large_object_bytes = 1;
  Heap heap(metadata, options);
  ObjPtr a = heap.make_cell(); ObjPtr b = heap.make_cell(heap.make_int(41));
  heap.cms_initial_mark({&a});
  heap.cms_step(); // scan A while B is still undiscovered
  heap.store(a, static_cast<CellObj*>(a)->value, b); // incremental update
  b = nullptr;
  while (heap.cms_has_work()) { if (heap.cms_step()) break; }
  heap.cms_remark({&a});
  while (heap.cms_active()) heap.cms_step();
  check(integer(static_cast<CellObj*>(static_cast<CellObj*>(a)->value.load())->value) == 41, "insertion barrier lost white target");
  heap.cms_initial_mark({&a});
  ObjPtr newborn = heap.make_cell(static_cast<CellObj*>(a)->value);
  // New object protection plus initial outgoing old targets.
  heap.store(a, static_cast<CellObj*>(a)->value, newborn);
  while (heap.cms_has_work()) { if (heap.cms_step()) break; }
  heap.cms_remark({&a});
  while (heap.cms_active()) heap.cms_step();
  check(static_cast<CellObj*>(a)->value.load() == newborn, "new old allocation swept");
  auto identity = heap.locate_old(newborn).identity;
  heap.cms_initial_mark({});
  while (heap.cms_has_work()) { if (heap.cms_step()) break; }
  heap.cms_remark({});
  ObjPtr during_sweep = heap.make_int(77);
  while (heap.cms_active()) heap.cms_step();
  check(integer(during_sweep) == 77, "allocation during sweep must be protected");
  ObjPtr reused = heap.make_cell();
  check(heap.locate_old(reused).identity > identity, "CMS reused block identity");
  // Overflow forces fresh full tracing; incomplete marks must never sweep.
  heap.limit_cms_queue_for_test(0);
  heap.cms_initial_mark({&during_sweep});
  while (heap.cms_has_work()) { if (heap.cms_step()) break; }
  heap.cms_remark({&during_sweep});
  check(!heap.cms_active() && integer(during_sweep) == 77 && heap.stats().pressure_recoveries > 0, "CMS queue overflow full recovery");
}
void cms_minor_interaction(std::size_t workers) {
  MetadataSpace metadata;
  auto options = configuration(workers); options.cms_enabled = true; options.promotion_age = 2;
  Heap heap(metadata, options);
  ObjPtr a = heap.make_cell(); ObjPtr b = heap.make_cell(heap.make_int(33));
  heap.collect_minor({&a, &b}); heap.collect_minor({&a, &b});
  heap.cms_initial_mark({&a}); heap.cms_step();
  ObjPtr promoted = heap.make_cell(b);
  ObjPtr young = heap.make_cell(promoted);
  heap.store(a, static_cast<CellObj*>(a)->value, young);
  heap.collect_minor({&a}); // CMS logically paused between batches
  heap.collect_minor({&a}); // promotion records the initially white B edge
  while (heap.cms_has_work()) { if (heap.cms_step()) break; }
  heap.cms_remark({&a});
  while (heap.cms_active()) heap.cms_step();
  auto* child = static_cast<CellObj*>(a)->value.load();
  child = static_cast<CellObj*>(child)->value.load();
  child = static_cast<CellObj*>(child)->value.load();
  check(integer(static_cast<CellObj*>(child)->value) == 33, "promotion/CMS initial old edges");
}
void concurrent_runtime(std::size_t workers) {
  MetadataSpace metadata;
  auto options = configuration(workers); options.eden_bytes = 8192; options.survivor_bytes = 8192;
  options.old_max_bytes = 4 * 1024 * 1024; options.cms_enabled = true; options.promotion_age = 2;
  Heap heap(metadata, options);
  ObjPtr root = heap.make_array(std::vector<ObjPtr>(5000));
  MutatorSession session(heap, [&] { return std::vector<ObjPtr*>{&root}; });
  for (int round = 0; round < 12; ++round) {
    heap.wait_gc(heap.request_gc(GcOperation::InitialMark));
    for (int i = 0; i < 1500; ++i) {
      ObjPtr value = heap.make_int(round * 1500 + i);
      heap.store(root, static_cast<ArrayObj*>(root)->items[i], value);
      if (i % 100 == 0) heap.wait_gc(heap.request_gc());
      else heap.poll();
    }
    // Poll without allocating until the background cycle completes its remark.
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (heap.cms_active() && std::chrono::steady_clock::now() < deadline) heap.poll();
    check(!heap.cms_active(), "no-allocation loop did not complete CMS remark");
  }
  for (int i = 0; i < 1500; ++i) check(integer(static_cast<ArrayObj*>(root)->items[i]) == 11 * 1500 + i, "concurrent graph corruption");
  session.finish(root);
  check(heap.stats().cms_count > 0, "background CMS did not sweep");
}
void mark_word_identity(std::size_t workers) {
  // Packing and tag round-trips.
  const auto packed = mark_word::with_age(mark_word::with_identity(0, 42), 7);
  check(mark_word::is_normal(packed), "packed mark must be normal");
  check(mark_word::identity(packed) == 42, "identity round-trip");
  check(mark_word::age(packed) == 7, "age round-trip");
  const ObjPtr fake = reinterpret_cast<ObjPtr>(std::uintptr_t{0x1000});
  const auto forwarded = mark_word::forwarded(fake);
  check(mark_word::is_forwarded(forwarded), "forwarded tag");
  check(mark_word::forwardee(forwarded) == fake, "forwardee round-trip");
  check(mark_word::is_copying(mark_word::kCopying), "copying tag");

  // Identity is lazy, unique and survives movement and promotion.
  MetadataSpace metadata;
  auto options = configuration(workers); options.promotion_age = 2;
  Heap heap(metadata, options);
  ObjPtr root = heap.make_cell(heap.make_int(7));
  check(mark_word::identity(root->mark.load()) == 0, "new object has no identity");
  const auto root_id = heap.identity(root);
  const auto child_id = heap.identity(static_cast<CellObj*>(root)->value.load());
  check(root_id != 0 && child_id != 0 && root_id != child_id, "identities must be unique");
  for (int i = 0; i < 3; ++i) {
    heap.collect_minor({&root});
    const auto expected_age = static_cast<std::uint8_t>(std::min(2, i + 1));
    check(mark_word::age(root->mark.load()) == expected_age, "age must advance until promotion");
    check(heap.identity(root) == root_id, "identity must survive collection");
    check(heap.identity(static_cast<CellObj*>(root)->value.load()) == child_id, "child identity must survive collection");
  }
  check(root->generation == Obj::Generation::Old, "promotion after configured age");
  check(heap.identity(root) == root_id, "identity must survive promotion");
  std::uint64_t last = 0;
  for (int i = 0; i < 1000; ++i) {
    const auto id = heap.identity(heap.make_int(i));
    check(id != 0 && id != last, "identities must keep advancing");
    last = id;
  }
}
}
int main(int argc, char** argv) {
  try {
    const std::size_t workers = argc > 1 ? std::stoul(argv[1]) : 1;
    block_offsets(); differential(workers); copying_graphs(workers); remembered_set(workers); allocation_and_failure(workers);
    cms_correctness(workers); cms_minor_interaction(workers); concurrent_runtime(workers); mark_word_identity(workers);
    std::cout << "PASS: GC layout, graphs, cards, OOM, fatal cancellation, CMS and mark word; workers=" << workers << '\n';
  } catch (const std::exception& error) { std::cerr << "FAIL: " << error.what() << '\n'; return 1; }
}
