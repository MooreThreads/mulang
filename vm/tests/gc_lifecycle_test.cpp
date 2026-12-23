#include "mulang_vm/heap.hpp"

#include <atomic>
#include <chrono>
#include <iostream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

using namespace mulang_vm;
using namespace std::chrono_literals;

namespace {
void check(bool condition, const char* message) {
  if (!condition) throw std::runtime_error(message);
}
void wait_for(const std::atomic<bool>& flag) {
  while (!flag.load(std::memory_order_acquire)) std::this_thread::yield();
}
GcOptions options() {
  GcOptions result;
  result.cms_enabled = false;
  return result;
}

void request_during_lifecycle(bool attaching) {
  MetadataSpace metadata;
  Heap heap(metadata, options());
  std::atomic<int> ready{0};
  std::atomic<bool> start{false}, entering{false};
  std::thread first([&] {
    MutatorSession session(heap, [] { return std::vector<ObjPtr*>{}; });
    ready.fetch_add(1);
    wait_for(start);
    if (attaching) {
      wait_for(entering);
      // Give the new thread time to enter its blocking registration handshake.
      std::this_thread::sleep_for(100ms);
      heap.wait_gc(heap.request_gc());
    } else {
      entering.store(true, std::memory_order_release);
    }
    session.finish(nullptr);
  });
  std::thread second([&] {
    if (attaching) {
      wait_for(start);
      entering.store(true, std::memory_order_release);
      MutatorSession session(heap, [] { return std::vector<ObjPtr*>{}; });
      session.finish(nullptr);
    } else {
      MutatorSession session(heap, [] { return std::vector<ObjPtr*>{}; });
      ready.fetch_add(1);
      wait_for(entering);
      std::this_thread::sleep_for(100ms);
      heap.wait_gc(heap.request_gc());
      session.finish(nullptr);
    }
  });
  while (ready.load() != (attaching ? 1 : 2)) std::this_thread::yield();
  heap.request_gc();
  start.store(true, std::memory_order_release);
  first.join();
  second.join();
  check(heap.stats().minor_count > 0, "pending GC must finish during mutator lifecycle changes");
}

void registration_during_root_scan() {
  MetadataSpace metadata;
  Heap heap(metadata, options());
  std::atomic<bool> scanning{false};
  std::thread owner([&] {
    MutatorSession session(heap, [&] {
      scanning.store(true, std::memory_order_release);
      return std::vector<ObjPtr*>{};
    });
    // Keep root scanning busy while a new registration grows the owner table.
    std::vector<ObjPtr> slots(2000000, nullptr);
    {
      ScopedRoots roots(heap, slots);
      Handle value(heap, heap.make_int(42));
      heap.wait_gc(heap.request_gc());
      check(static_cast<IntObj*>(value.get())->value == 42, "scoped root lost while registering a mutator");
    }
    session.finish(nullptr);
  });
  wait_for(scanning);
  std::thread newcomer([&] {
    MutatorSession session(heap, [] { return std::vector<ObjPtr*>{}; });
    session.finish(nullptr);
  });
  owner.join();
  newcomer.join();
}

void concurrent_detach() {
  MetadataSpace metadata;
  Heap heap(metadata, options());
  std::atomic<int> ready{0}, leaving{0};
  std::atomic<bool> start{false};
  std::vector<std::thread> threads;
  for (int i = 0; i < 3; ++i) threads.emplace_back([&, i] {
    MutatorSession session(heap, [] { return std::vector<ObjPtr*>{}; });
    ready.fetch_add(1);
    wait_for(start);
    if (i == 2) {
      while (leaving.load() != 2) std::this_thread::yield();
      std::this_thread::sleep_for(100ms);
      heap.wait_gc(heap.request_gc());
    } else {
      leaving.fetch_add(1);
    }
    session.finish(nullptr);
  });
  while (ready.load() != 3) std::this_thread::yield();
  heap.request_gc();
  start.store(true, std::memory_order_release);
  for (auto& thread : threads) thread.join();
  // Last-detach shutdown must leave the heap reusable.
  MutatorSession again(heap, [] { return std::vector<ObjPtr*>{}; });
  heap.wait_gc(heap.request_gc());
  again.finish(nullptr);
}

void concurrent_metadata() {
  MetadataSpace metadata;
  Heap heap(metadata, options());
  constexpr int count = 8;
  std::atomic<int> ready{0};
  std::atomic<bool> go{false};
  std::vector<std::vector<ObjPtr>> values(count);
  std::vector<std::thread> threads;
  for (int i = 0; i < count; ++i) threads.emplace_back([&, i] {
    MutatorSession session(heap, [] { return std::vector<ObjPtr*>{}; });
    ready.fetch_add(1);
    wait_for(go);
    values[i] = {heap.make_unit(), heap.make_bool(true), heap.make_bool(false)};
    for (std::uint32_t id = 0; id < 64; ++id) {
      values[i].push_back(metadata.make_record_type(id, RuntimeKlassKind::Record, "Shared", {}, {}));
      check(metadata.contains(values[i].back()), "published metadata must be visible");
    }
    session.finish(nullptr);
  });
  while (ready.load() != count) std::this_thread::yield();
  go.store(true, std::memory_order_release);
  for (auto& thread : threads) thread.join();
  for (int i = 1; i < count; ++i) check(values[i] == values[0], "metadata singleton or type identity changed across threads");
}
}  // namespace

int main(int argc, char** argv) {
  try {
    const std::string mode = argc > 1 ? argv[1] : "";
    if (mode == "detach") request_during_lifecycle(false);
    else if (mode == "attach") request_during_lifecycle(true);
    else if (mode == "registration") registration_during_root_scan();
    else if (mode == "concurrent-detach") concurrent_detach();
    else if (mode == "metadata") concurrent_metadata();
    else throw std::invalid_argument("unknown GC lifecycle test");
    std::cout << "PASS: GC lifecycle " << mode << '\n';
  } catch (const std::exception& error) {
    std::cerr << "FAIL: " << error.what() << '\n';
    return 1;
  }
}
