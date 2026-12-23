#include "mulang_vm/heap.hpp"
#include <algorithm>
#include <chrono>
#include <iostream>
#include <string>
#include <sys/resource.h>
using namespace mulang_vm;
using Clock = std::chrono::steady_clock;
int main(int argc, char** argv) {
  try {
    const auto workers = argc > 1 ? std::stoul(argv[1]) : 1;
    const std::string workload = argc > 2 ? argv[2] : "short";
    const bool full = argc > 3 && std::string(argv[3]) == "full";
    GcOptions options; options.workers = workers; options.eden_bytes = 2 * 1024 * 1024;
    options.survivor_bytes = 2 * 1024 * 1024; options.old_max_bytes = 32 * 1024 * 1024;
    options.cms_trigger = 0.15; options.cms_enabled = !full;
    MetadataSpace metadata; Heap heap(metadata, options);
    ObjPtr root = heap.make_array(std::vector<ObjPtr>(10000));
    MutatorSession session(heap, [&] { return std::vector<ObjPtr*>{&root}; });
    std::vector<double> pauses;
    const auto begin = Clock::now();
    for (int cycle = 0; cycle < 30; ++cycle) {
      for (int i = 0; i < 10000; ++i) {
        ObjPtr value = workload == "strings" ? heap.make_string(std::string(128, 'a' + i % 26))
            : workload == "graph" ? heap.make_cell(static_cast<ArrayObj*>(root)->items[i]) : heap.make_int(i + cycle);
        if (workload != "short" || i < 100) {
          const auto index = workload == "rewrite" ? (i * 97 + cycle) % 10000 : i;
          heap.store(root, static_cast<ArrayObj*>(root)->items[index], value);
        }
      }
      const auto pause = Clock::now();
      heap.wait_gc(heap.request_gc(full ? GcOperation::Full : GcOperation::Minor));
      pauses.push_back(std::chrono::duration<double,std::milli>(Clock::now() - pause).count());
    }
    session.finish(root);
    const auto elapsed = std::chrono::duration<double>(Clock::now() - begin).count();
    std::sort(pauses.begin(), pauses.end());
    const auto stats = heap.stats();
    rusage usage{}; getrusage(RUSAGE_SELF,&usage);
    const double cpu = usage.ru_utime.tv_sec + usage.ru_utime.tv_usec / 1e6 + usage.ru_stime.tv_sec + usage.ru_stime.tv_usec / 1e6;
    std::cout << workload << ',' << (full ? "full" : "minor+cms") << ',' << workers << ',' << elapsed << ','
              << 300000 / elapsed << ',' << pauses[15] << ',' << pauses[28] << ',' << pauses.back() << ','
              << usage.ru_maxrss << ',' << cpu << ',' << heap.young_used() + heap.old_used() << ','
              << stats.minor_count << ',' << stats.cms_count << ',' << stats.pressure_recoveries << '\n';
  } catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
}
