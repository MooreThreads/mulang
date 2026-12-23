#include "mulang_vm/heap.hpp"

#include <iostream>
#include <stdexcept>
#include <vector>

using namespace mulang_vm;

void check(bool condition, const char* message) {
  if (!condition) { throw std::runtime_error(message); }
}

int main() {
  try {
    MetadataSpace metadata;
    Heap heap(metadata, 1024);
    std::vector<ObjPtr> live;
    for (int i = 0; i < 100; ++i) { live.push_back(heap.make_int(i)); }
    std::vector<ObjPtr*> roots;
    for (ObjPtr& value : live) { roots.push_back(&value); }
    check(heap.needs_collection(), "large live heap should trigger collection");
    heap.collect_garbage(roots);
    check(!heap.needs_collection(), "collection must leave allocation headroom above the live heap");
    for (int i = 0; i < 100; ++i) {
      check(static_cast<IntObj*>(live[i])->value == i, "collection must preserve rooted values");
    }
    for (int i = 0; i < 200; ++i) { heap.make_int(i); }
    check(heap.needs_collection(), "allocation should eventually trigger another collection");
    heap.collect_garbage({});
    check(!heap.needs_collection(), "empty collection should release the old live heap");
    for (int i = 0; i < 40; ++i) { heap.make_int(i); }
    check(heap.needs_collection(), "threshold should shrink when the live heap shrinks");
    live.clear();
    roots.clear();
    for (int i = 0; i < 100; ++i) { live.push_back(heap.make_int(i)); }
    for (ObjPtr& value : live) { roots.push_back(&value); }
    heap.collect_garbage(roots);
    heap.reset();
    check(!heap.needs_collection(), "reset should clear allocation accounting");
    for (int i = 0; i < 40; ++i) { heap.make_int(i); }
    check(heap.needs_collection(), "reset should restore the initial threshold");
    std::cout << "PASS: adaptive GC threshold and rooted values\n";
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
