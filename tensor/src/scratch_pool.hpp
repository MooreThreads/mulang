#pragma once
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <vector>

namespace mulang_tensor {
// Thread/context-owned temporary storage. Leases never contain VM pointers.
// Return a lease only after its stream has completed, or when all later users
// are ordered on that same stream (workspace-only pool). clear requires no
// leases.
class ScratchPool {
public:
  using Allocate = void *(*)(size_t);
  using Free = void (*)(void *);
  struct Lease {
    void *pointer = nullptr;
    size_t slot = SIZE_MAX;
  };

private:
  struct Slot {
    void *pointer;
    size_t bytes;
    bool busy;
  };
  Allocate allocate_;
  Free free_;
  size_t limit_, cached_ = 0;
  std::vector<Slot> slots_;

public:
  ScratchPool(Allocate allocate, Free release, size_t limit)
      : allocate_(allocate), free_(release), limit_(limit) {}
  ScratchPool(const ScratchPool &) = delete;
  ScratchPool &operator=(const ScratchPool &) = delete;
  ~ScratchPool() { clear(); }
  Lease take(size_t bytes) {
    if (!bytes)
      return {};
    size_t bucket = 256;
    while (bucket < bytes && bucket <= SIZE_MAX / 2)
      bucket *= 2;
    for (size_t i = 0; i < slots_.size(); ++i)
      if (!slots_[i].busy && slots_[i].bytes == bucket) {
        slots_[i].busy = true;
        return {slots_[i].pointer, i};
      }
    if (bucket < bytes || bucket > limit_ || bucket > limit_ - cached_)
      return {allocate_(bytes), SIZE_MAX};
    void *pointer = allocate_(bucket);
    try {
      slots_.push_back({pointer, bucket, true});
    } catch (...) {
      free_(pointer);
      throw;
    }
    cached_ += bucket;
    return {pointer, slots_.size() - 1};
  }
  void give(Lease value) noexcept {
    if (!value.pointer)
      return;
    if (value.slot == SIZE_MAX)
      free_(value.pointer);
    else {
      assert(value.slot < slots_.size() && slots_[value.slot].busy &&
             slots_[value.slot].pointer == value.pointer);
      slots_[value.slot].busy = false;
    }
  }
  void clear() noexcept {
    for (const auto &slot : slots_) {
      assert(!slot.busy);
      free_(slot.pointer);
    }
    slots_.clear();
    cached_ = 0;
  }
};
} // namespace mulang_tensor
