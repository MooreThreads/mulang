#include "mulang_gc/gc_space.hpp"
#include <algorithm>
#include <cassert>
#include <limits>
#include <stdexcept>

namespace mulang_vm {
std::size_t aligned_size(std::size_t size) {
  if (size > std::numeric_limits<std::size_t>::max() - gc_alignment) throw std::bad_alloc();
  return (size + gc_alignment - 1) / gc_alignment * gc_alignment;
}
YoungSpace::YoungSpace(std::size_t capacity, GcDestroyFn destroy)
    : memory_(new std::byte[aligned_size(capacity)]), capacity_(aligned_size(capacity)),
      destroy_(destroy) {
  objects_.reserve(capacity_ / 64 + 1);
}
YoungSpace::~YoungSpace() { clear(); }
void* YoungSpace::reserve(std::size_t size) {
  size = aligned_size(size);
  const auto used = used_.load(std::memory_order_relaxed);
  if (size > capacity_ - used) return nullptr;
  void* result = memory_.get() + used;
  used_.store(used + size, std::memory_order_relaxed);
  return result;
}
void YoungSpace::commit(GcObject object) {
  assert(objects_.size() < objects_.capacity());
  objects_.push_back(object);
}
void YoungSpace::adopt(std::vector<GcObject>& objects) {
  assert(objects_.size() + objects.size() <= objects_.capacity());
  objects_.insert(objects_.end(), objects.begin(), objects.end());
  objects.clear();
}
void YoungSpace::clear() {
  for (auto* object : objects_) {
    if (object && destroy_) destroy_(object);
  }
  objects_.clear();
  used_.store(0, std::memory_order_relaxed);
}
bool YoungSpace::contains(const void* address) const {
  const auto value = reinterpret_cast<std::uintptr_t>(address);
  const auto start = reinterpret_cast<std::uintptr_t>(memory_.get());
  return value >= start && value - start < used_.load(std::memory_order_relaxed);
}
OldSpace::Page::Page(std::size_t capacity)
    : memory(new std::byte[capacity]), size(capacity), bot(capacity / card_size), cards(capacity / card_size, 0) {
  blocks.emplace(0, OldBlock{0, capacity});
}
void OldSpace::Page::rebuild_bot() {
  auto block = blocks.begin();
  for (std::size_t i = 0; i < bot.size(); ++i) {
    while (std::next(block) != blocks.end() && std::next(block)->first <= i * card_size) ++block;
    bot[i] = block->first;
  }
}
OldSpace::OldSpace(std::size_t page_size, std::size_t maximum, GcDestroyFn destroy)
    : page_size_(std::max(card_size, aligned_size(page_size))), maximum_(maximum),
      destroy_(destroy) {
  page_size_ = (page_size_ + card_size - 1) / card_size * card_size;
}
OldSpace::~OldSpace() { clear(); }
OldSpace::Page* OldSpace::page_for(const void* address) const {
  const auto value = reinterpret_cast<std::uintptr_t>(address);
  auto it = page_index_.upper_bound(value);
  if (it == page_index_.begin()) return nullptr;
  --it;
  return value - it->first < it->second->size ? it->second : nullptr;
}
void OldSpace::remove_free(Page* page, std::size_t offset, std::size_t size) {
  const auto key = FreeKey{size, reinterpret_cast<std::uintptr_t>(page), offset};
  if (free_blocks_.erase(key) != 1) throw std::logic_error("Free block missing from allocation index");
}
void* OldSpace::reserve(std::size_t size) {
  size = aligned_size(size);
  auto free = free_blocks_.lower_bound(FreeKey{size, 0, 0});
  if (free == free_blocks_.end()) {
    if (size > std::numeric_limits<std::size_t>::max() - card_size) return nullptr;
    const auto available = (maximum_ - committed_) / card_size * card_size;
    const auto capacity = std::max(std::min(page_size_, available), (size + card_size - 1) / card_size * card_size);
    if (capacity > maximum_ - committed_) return nullptr;
    auto page = std::make_unique<Page>(capacity);
    // Install directory indexes transactionally before committing a page.
    pages_.reserve(pages_.size() + 1);
    const auto base = reinterpret_cast<std::uintptr_t>(page->memory.get());
    auto index = page_index_.emplace(base, page.get()).first;
    try { free = free_blocks_.emplace(FreeKey{capacity, reinterpret_cast<std::uintptr_t>(page.get()), 0}, FreeBlock{page.get(), 0}).first; }
    catch (...) { page_index_.erase(index); throw; }
    pages_.push_back(std::move(page));
    committed_ += capacity;
  }
  auto* page = free->second.page;
  auto& block = page->blocks.at(free->second.offset);
  if (block.size > size) {
    const auto remainder = block.size - size;
    const auto offset = block.offset + size;
    auto tail = page->blocks.emplace(offset, OldBlock{offset, remainder}).first;
    try { free_blocks_.emplace(FreeKey{remainder, reinterpret_cast<std::uintptr_t>(page), offset}, FreeBlock{page, offset}); }
    catch (...) { page->blocks.erase(tail); throw; }
  }
  free_blocks_.erase(free);
  const auto original_end = block.offset + block.size;
  block.size = size; block.state = BlockState::Reserved;
  block.identity = ++last_identity_; block.mark_epoch = 0;
  used_ += size;
  // Only boundaries in the split block can have changed. Earlier cards and
  // unrelated allocated blocks keep their existing table entries.
  for (auto card = (block.offset + card_size - 1) / card_size; card * card_size < original_end; ++card)
    page->bot[card] = card * card_size < block.offset + size ? block.offset : block.offset + size;
  return page->memory.get() + block.offset;
}
BlockSnapshot OldSpace::locate(const void* address) const {
  auto* page = page_for(address);
  if (!page) return {};
  const auto offset = reinterpret_cast<std::uintptr_t>(address) - reinterpret_cast<std::uintptr_t>(page->memory.get());
  auto it = page->blocks.find(page->bot[offset / card_size]);
  // A card may contain multiple small blocks. Advance by directory boundaries.
  while (it != page->blocks.end() && offset >= it->first + it->second.size) ++it;
  if (it == page->blocks.end()) throw std::logic_error("Invalid BOT entry");
  const auto& block = it->second;
  return {page->memory.get() + block.offset, block.size, block.state, block.identity};
}
OldBlock* OldSpace::block(GcObject object) {
  auto* page = page_for(object);
  if (!page) return nullptr;
  auto offset = reinterpret_cast<std::uintptr_t>(object) - reinterpret_cast<std::uintptr_t>(page->memory.get());
  auto it = page->blocks.find(offset);
  return it == page->blocks.end() ? nullptr : &it->second;
}
void OldSpace::initialize(GcObject object) {
  auto* entry = block(object);
  if (!entry || entry->state != BlockState::Reserved) throw std::logic_error("Invalid old object initialization");
  entry->object = object;
  entry->state = BlockState::Initialized;
}
void OldSpace::publish(GcObject object) {
  auto* entry = block(object);
  if (!entry || entry->state != BlockState::Initialized) throw std::logic_error("Invalid old object publication");
  entry->state = BlockState::Published;
}
void OldSpace::release(void* address) {
  auto* page = page_for(address);
  if (!page) throw std::logic_error("Release outside old generation");
  auto offset = reinterpret_cast<std::uintptr_t>(address) - reinterpret_cast<std::uintptr_t>(page->memory.get());
  auto it = page->blocks.find(offset);
  if (it == page->blocks.end() || it->second.state == BlockState::Free) throw std::logic_error("Invalid old block release");
  auto previous = it == page->blocks.begin() ? page->blocks.end() : std::prev(it);
  auto next = std::next(it);
  const bool merge_previous = previous != page->blocks.end() && previous->second.state == BlockState::Free;
  const bool merge_next = next != page->blocks.end() && next->second.state == BlockState::Free;
  const auto merged_offset = merge_previous ? previous->first : it->first;
  const auto merged_size = it->second.size + (merge_previous ? previous->second.size : 0) + (merge_next ? next->second.size : 0);
  // Allocate the free index node before destroying the object. Later changes
  // erase existing nodes only, so host failure cannot leave a half-free block.
  free_blocks_.emplace(FreeKey{merged_size, reinterpret_cast<std::uintptr_t>(page), merged_offset}, FreeBlock{page, merged_offset});
  if (merge_previous) remove_free(page, previous->first, previous->second.size);
  if (merge_next) remove_free(page, next->first, next->second.size);
  if (it->second.object && destroy_) destroy_(it->second.object);
  used_ -= it->second.size;
  if (merge_next) page->blocks.erase(next);
  if (merge_previous) { page->blocks.erase(it); it = previous; }
  it->second = OldBlock{merged_offset, merged_size};
  for (auto card = (merged_offset + card_size - 1) / card_size; card * card_size < merged_offset + merged_size; ++card)
    page->bot[card] = merged_offset;
}
void OldSpace::clear() {
  for (auto& page : pages_) {
    for (auto& item : page->blocks) {
      if (item.second.object && destroy_) destroy_(item.second.object);
    }
  }
  free_blocks_.clear(); page_index_.clear(); pages_.clear(); committed_ = used_ = 0; last_identity_ = 0;
}
std::vector<GcObject> OldSpace::objects(std::uint64_t limit) const {
  std::vector<GcObject> result;
  for (auto& page : pages_) for (auto& item : page->blocks) {
    const auto& block = item.second;
    if (block.state == BlockState::Published && block.identity <= limit) result.push_back(block.object);
  }
  return result;
}
void OldSpace::dirty(const void* slot) {
  auto* page = page_for(slot);
  if (!page) throw std::logic_error("Card slot outside old generation");
  const auto offset = reinterpret_cast<std::uintptr_t>(slot) - reinterpret_cast<std::uintptr_t>(page->memory.get());
  page->cards[offset / card_size] = 1;
}
std::vector<GcObject> OldSpace::remembered_objects(std::size_t& scanned) const {
  std::vector<GcObject> result;
  for (auto& page : pages_) {
    for (std::size_t card = 0; card < page->cards.size(); ++card) {
      if (!page->cards[card]) continue;
      ++scanned;
      auto it = page->blocks.find(page->bot[card]);
      const auto end = (card + 1) * card_size;
      while (it != page->blocks.end() && it->first < end) {
        if (it->second.state == BlockState::Published) result.push_back(it->second.object);
        ++it;
      }
    }
  }
  std::sort(result.begin(), result.end(), std::less<GcObject>{});
  result.erase(std::unique(result.begin(), result.end()), result.end());
  return result;
}
void OldSpace::clear_cards() { for (auto& page : pages_) std::fill(page->cards.begin(), page->cards.end(), 0); }
std::size_t OldSpace::largest_free() const {
  std::size_t result = 0;
  for (auto& page : pages_) for (auto& item : page->blocks)
    if (item.second.state == BlockState::Free) result = std::max(result, item.second.size);
  return result;
}
}  // namespace mulang_vm
