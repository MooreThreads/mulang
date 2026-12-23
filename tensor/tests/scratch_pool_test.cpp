#include "scratch_pool.hpp"
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <new>
#include <random>
#include <stdexcept>
#include <unordered_set>
#include <vector>
namespace {
std::unordered_set<void *> live;
size_t allocations = 0, frees = 0;
bool fail_next = false;
void check(bool yes, const char *message) {
  if (!yes)
    throw std::runtime_error(message);
}
void *allocate(size_t n) {
  if (fail_next) {
    fail_next = false;
    throw std::bad_alloc();
  }
  void *p = std::malloc(n);
  if (!p)
    throw std::bad_alloc();
  check(live.insert(p).second, "duplicate active allocation");
  ++allocations;
  return p;
}
void release(void *p) {
  if (live.erase(p) != 1)
    std::abort();
  ++frees;
  std::free(p);
}
} // namespace
int main() {
  try {
    using Pool = mulang_tensor::ScratchPool;
    {
      Pool pool(allocate, release, 1024);
      const auto count = allocations;
      auto zero = pool.take(0);
      check(!zero.pointer && allocations == count,
            "empty lease allocates nothing");
      auto a = pool.take(200), b = pool.take(200);
      check(a.pointer != b.pointer, "active leases never alias");
      std::memset(a.pointer, 7, 200);
      std::memset(b.pointer, 9, 200);
      pool.give(a);
      auto reused = pool.take(128);
      check(reused.pointer == a.pointer, "released storage is reused");
      check(static_cast<unsigned char *>(b.pointer)[199] == 9,
            "reuse preserves other active leases");
      pool.give(reused);
      pool.give(b);
      auto outstanding = live.size();
      fail_next = true;
      bool failed = false;
      try {
        pool.take(800);
      } catch (const std::bad_alloc &) {
        failed = true;
      }
      check(failed && live.size() == outstanding,
            "failed acquire preserves cache");
      auto over = pool.take(800);
      const auto before = frees;
      pool.give(over);
      check(frees == before + 1, "cache cap releases transient allocation");
      pool.clear();
      check(live.empty(), "clear releases cached buffers");
      auto again = pool.take(1);
      pool.give(again);
    }
    check(live.empty(), "destructor releases cache");
    {
      Pool pool(allocate, release, 4096);
      std::mt19937 random(197);
      struct Active {
        Pool::Lease lease;
        size_t size;
        unsigned char value;
      };
      std::vector<Active> held;
      for (int i = 0; i < 1000; ++i) {
        if (held.size() > 8 || (!held.empty() && random() % 2)) {
          size_t index = random() % held.size();
          auto item = held[index];
          const auto *bytes =
              static_cast<const unsigned char *>(item.lease.pointer);
          for (size_t j = 0; j < item.size; ++j)
            check(bytes[j] == item.value, "leased payload corrupted");
          pool.give(item.lease);
          held.erase(held.begin() + index);
        } else {
          size_t n = 1 + random() % 10000;
          auto lease = pool.take(n);
          unsigned char value = random();
          std::memset(lease.pointer, value, n);
          held.push_back({lease, n, value});
        }
      }
      for (const auto &item : held)
        pool.give(item.lease);
    }
    check(live.empty() && allocations == frees,
          "all allocations released exactly once");
    std::cout << "PASS scratch pool ownership, reuse, cap, allocation failure "
                 "and isolation\n";
  } catch (const std::exception &error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
