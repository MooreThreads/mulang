#include "mulang_vm/heap.hpp"

#include <atomic>
#include <iostream>
#include <stdexcept>
#include <thread>
#include <vector>

using namespace mulang_vm;

namespace {
void check(bool condition, const char* message) {
  if (!condition) throw std::runtime_error(message);
}

std::int64_t integer(ObjPtr object) {
  check(object != nullptr && object->kind == ObjectKind::Int, "expected Int");
  return static_cast<IntObj*>(object)->value;
}
}  // namespace

int main() {
  try {
    MetadataSpace metadata;
    GcOptions options;
    options.workers = 2;
    options.eden_bytes = 64 * 1024;
    options.survivor_bytes = 64 * 1024;
    options.old_max_bytes = 8 * 1024 * 1024;
    options.large_object_bytes = 16 * 1024;
    options.tlab_bytes = 2 * 1024;
    options.promotion_age = 2;
    options.cms_enabled = false;
    Heap heap(metadata, options);

    constexpr int kThreads = 4;
    constexpr int kRounds = 800;
    std::atomic<int> ready{0};
    std::atomic<bool> go{false};
    std::atomic<int> failures{0};
    std::vector<std::thread> threads;
    threads.reserve(kThreads);
    for (int t = 0; t < kThreads; ++t) {
      threads.emplace_back([&, t] {
        ObjPtr root = nullptr;
        MutatorSession session(heap, [&] { return std::vector<ObjPtr*>{&root}; });
        try {
          root = heap.make_array(std::vector<ObjPtr>(64));
          ready.fetch_add(1, std::memory_order_release);
          while (!go.load(std::memory_order_acquire)) std::this_thread::yield();
          for (int round = 0; round < kRounds; ++round) {
            const auto expected = static_cast<std::int64_t>(t) * 100000 + round;
            Handle cell(heap, heap.make_cell(heap.make_int(expected)));
            heap.store(root, static_cast<ArrayObj*>(root)->items[round % 64], cell.get());
            if ((round & 15) == 0) heap.poll();
            if (t == 0 && (round % 48) == 0) heap.wait_gc(heap.request_gc());
            if ((round & 7) == 0) {
              auto* saved = static_cast<CellObj*>(static_cast<ArrayObj*>(root)->items[round % 64].load());
              check(saved != nullptr && integer(saved->value.load()) == expected, "root graph corrupted");
            }
          }
        } catch (const std::exception& error) {
          std::cerr << "worker " << t << ": " << error.what() << '\n';
          failures.fetch_add(1);
        }
        session.finish(root);
      });
    }
    while (ready.load(std::memory_order_acquire) != kThreads) std::this_thread::yield();
    go.store(true, std::memory_order_release);
    for (auto& thread : threads) thread.join();
    check(failures.load() == 0, "a worker failed");
    const auto stats = heap.stats();
    check(stats.minor_count > 0, "multi-mutator run must collect young objects");
    check(stats.safepoints > 0, "multi-mutator run must reach safepoints");
    std::cout << "PASS: multi-mutator safepoints and TLAB allocations, minors=" << stats.minor_count
              << " safepoints=" << stats.safepoints << '\n';
  } catch (const std::exception& error) {
    std::cerr << "FAIL: " << error.what() << '\n';
    return 1;
  }
  return 0;
}
