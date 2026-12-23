#include "mulang_vm/heap.hpp"
#include <atomic>
#include <chrono>
#include <iostream>
#include <stdexcept>
#include <thread>
using namespace mulang_vm;
void require(bool value, const char* message) { if (!value) throw std::runtime_error(message); }
int main() {
  try {
    MetadataSpace metadata;
    Heap heap(metadata, 1024);
    ObjPtr root = heap.make_cell(heap.make_int(42));
    Handle temporary(heap, heap.make_string("temporary"));
    ObjPtr previous = root;
    MutatorSession session(heap, [&] { return std::vector<ObjPtr*>{&root}; });
    std::atomic<bool> done{false};
    std::thread requester([&] {
      // Request before the mutator starts waiting, then consecutive epochs.
      for (int i = 0; i < 32; ++i) {
        const auto epoch = heap.request_gc();
        // The mutator owns wait_gc; request completion is observed through
        // another atomic handshake in the test below.
        (void)epoch;
        std::this_thread::yield();
      }
      done.store(true);
    });
    while (!done.load()) heap.poll();  // deliberately performs no allocation
    requester.join();
    for (int i = 0; i < 32; ++i) heap.wait_gc(heap.request_gc());
    require(root != previous, "coordinator must move root");
    require(static_cast<IntObj*>(static_cast<CellObj*>(root)->value.load())->value == 42, "root graph corrupted");
    require(static_cast<StringObj*>(temporary.get())->value == "temporary", "scoped root was lost");

    const auto collections = heap.stats().minor_count;
    NativeScope native(heap);
    std::atomic<bool> requested{false};
    std::thread during_native([&] {
      require(heap.mutator_state() == MutatorState::NativeUnsafe, "native state must be observable");
      heap.request_gc();
      requested.store(true);
    });
    while (!requested.load()) std::this_thread::yield();
    during_native.join();
    require(heap.stats().minor_count == collections, "native borrow must delay collection until safe return");
    native.finish();
    require(heap.stats().minor_count > collections, "native return must poll pending request");
    require(session.finish(root) == root, "finish result lost");
    // A new execution can register on the same heap after orderly shutdown.
    MutatorSession again(heap, [&] { return std::vector<ObjPtr*>{&root}; });
    heap.wait_gc(heap.request_gc());
    again.finish(root);
    std::cout << "PASS: epoch polling, scoped roots and shutdown\n";
  } catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
}
