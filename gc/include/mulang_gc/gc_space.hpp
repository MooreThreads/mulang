#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <tuple>
#include <vector>

namespace mulang_vm {

// Transitional GC object type.  The extracted library deliberately does not
// include the VM object model; callers pass opaque object addresses and a
// destroy callback.
using GcObject = void*;
using GcDestroyFn = void (*)(void*);

constexpr std::size_t gc_alignment = alignof(std::max_align_t);
std::size_t aligned_size(std::size_t size);

class YoungSpace {
 public:
  YoungSpace(std::size_t capacity, GcDestroyFn destroy);
  ~YoungSpace();
  YoungSpace(const YoungSpace&) = delete;
  YoungSpace& operator=(const YoungSpace&) = delete;
  void* reserve(std::size_t size);
  void commit(GcObject object);
  void adopt(std::vector<GcObject>& objects);
  void clear();
  bool contains(const void* address) const;
  std::size_t used() const { return used_.load(std::memory_order_relaxed); }
  std::size_t capacity() const { return capacity_; }
  const std::vector<GcObject>& objects() const { return objects_; }
 private:
  std::unique_ptr<std::byte[]> memory_;
  std::size_t capacity_;
  std::atomic<std::size_t> used_{0};
  std::vector<GcObject> objects_;
  GcDestroyFn destroy_;
};

enum class BlockState { Free, Reserved, Initialized, Published };
struct OldBlock {
  std::size_t offset;
  std::size_t size;
  BlockState state = BlockState::Free;
  std::uint64_t identity = 0;
  std::uint64_t mark_epoch = 0;
  GcObject object = nullptr;
};
struct BlockSnapshot {
  void* start = nullptr;
  std::size_t size = 0;
  BlockState state = BlockState::Free;
  std::uint64_t identity = 0;
};

// Caller holds the owning Heap's old-space mutex for every operation. Layout
// queries return values, never pointers into mutable directory entries.
class OldSpace {
 public:
  static constexpr std::size_t card_size = 512;
  OldSpace(std::size_t page_size, std::size_t maximum, GcDestroyFn destroy);
  ~OldSpace();
  OldSpace(const OldSpace&) = delete;
  OldSpace& operator=(const OldSpace&) = delete;
  void* reserve(std::size_t size);
  void initialize(GcObject object);
  void publish(GcObject object);
  void release(void* address);
  void clear();
  BlockSnapshot locate(const void* address) const;
  OldBlock* block(GcObject object);
  std::vector<GcObject> objects(std::uint64_t limit = UINT64_MAX) const;
  void dirty(const void* slot);
  std::vector<GcObject> remembered_objects(std::size_t& cards_scanned) const;
  void clear_cards();
  std::size_t used() const { return used_; }
  std::size_t committed() const { return committed_; }
  std::size_t maximum() const { return maximum_; }
  std::size_t largest_free() const;
  std::uint64_t last_identity() const { return last_identity_; }
 private:
  struct Page {
    explicit Page(std::size_t size);
    void rebuild_bot();
    std::unique_ptr<std::byte[]> memory;
    std::size_t size;
    std::map<std::size_t, OldBlock> blocks;
    std::vector<std::size_t> bot;
    std::vector<std::uint8_t> cards;
  };
  struct FreeBlock { Page* page; std::size_t offset; };
  void remove_free(Page* page, std::size_t offset, std::size_t size);
  Page* page_for(const void* address) const;
  using FreeKey = std::tuple<std::size_t, std::uintptr_t, std::size_t>;
  std::map<FreeKey, FreeBlock> free_blocks_;
  std::map<std::uintptr_t, Page*> page_index_;
  std::vector<std::unique_ptr<Page>> pages_;
  std::size_t page_size_;
  std::size_t maximum_;
  std::size_t committed_ = 0;
  std::size_t used_ = 0;
  std::uint64_t last_identity_ = 0;
  GcDestroyFn destroy_;
};

}  // namespace mulang_vm
