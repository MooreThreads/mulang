#pragma once
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <string>

namespace mulang_tensor {
// Opt-in host wall-time aggregation. Scopes can nest; parent and child totals
// must not be added together. No borrowed Tensor data is retained.
class ProfileScope {
  using Clock = std::chrono::steady_clock;
  struct Entry {
    uint64_t calls = 0;
    double seconds = 0;
  };
  struct Stats {
    std::map<std::string, Entry> entries;
    ~Stats() {
      for (const auto &item : entries)
        std::fprintf(stderr, "TENSOR_PROFILE %s calls=%llu seconds=%.9f\n",
                     item.first.c_str(),
                     static_cast<unsigned long long>(item.second.calls),
                     item.second.seconds);
    }
  };
  static bool enabled() {
    static const bool value = [] {
      const char *p = std::getenv("MULANG_TENSOR_PROFILE");
      const char *trace = std::getenv("MULANG_TENSOR_PROFILE_TRACE");
      return (p && std::string(p) == "1") || (trace && std::string(trace) == "1");
    }();
    return value;
  }
  static bool trace_enabled() {
    static const bool value = [] {
      const char *p = std::getenv("MULANG_TENSOR_PROFILE_TRACE");
      return p && std::string(p) == "1";
    }();
    return value;
  }
  const char *label_;
  Clock::time_point start_;

public:
  explicit ProfileScope(const char *label)
      : label_(enabled() ? label : nullptr) {
    if (label_)
      start_ = Clock::now();
  }
  ~ProfileScope() noexcept {
    if (!label_)
      return;
    try {
      thread_local Stats stats;
      auto &entry = stats.entries[label_];
      ++entry.calls;
      const double elapsed = std::chrono::duration<double>(Clock::now() - start_).count();
      entry.seconds += elapsed;
      if (trace_enabled())
        std::fprintf(stderr, "TENSOR_TRACE %s start_ns=%lld seconds=%.9f\n", label_,
                     static_cast<long long>(std::chrono::duration_cast<std::chrono::nanoseconds>(start_.time_since_epoch()).count()), elapsed);
    } catch (...) { /* Profiling must not change operator success/failure. */
    }
  }
};
} // namespace mulang_tensor
