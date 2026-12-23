# Mulang GC 共享库

`gc/` 把与 VM 对象模型无关的 GC 组件从 `vm/` 抽到独立的 `libmulang_gc` 共享库。当前已完成两个阶段：

## 已抽取

- `YoungSpace`：连续 Eden/Survivor bump 分配；
- `OldSpace`：页、块目录、BOT、卡表、空闲块合并；
- `GcWorkers`：Parallel Copy 的常驻 worker 池；
- `GcRuntime`：协调线程、CMS 线程、epoch/暂停握手、请求合并与关闭；
- `Mutator`、`Tlab`、`GcScopedRoots`：线程注册、TLAB、临时根槽位；
- `GcCore`：持有 Eden/Survivor/Old、worker 池、TLAB 分配、`reserve/publish`、Minor/Full/CMS 编排、`needs_collection` 和 `GcLayout` 表；
- `GcHost`：GC 库对宿主的抽象，负责 `retire_tlab`、Minor/Full/CMS 入口和 `cms_*` 状态；
- `GcObject = void*`、`GcDestroyFn`：GC 库不包含 `object.hpp`，对象析构由调用方回调；
- `GcLayout`：每个 `ObjectKind` 的 kind/mark/generation/size/plan offset 与 scan/clone/destroy 回调。

VM 的 `Heap` 现在继承 `GcCore`，只负责对象构造、`make_*`、`store` 入口、`identity` 和 Layout 注册；GC 空间与收集器编排都在 `GcCore`。`vm/include/mulang_vm/{gc_space,gc_workers,gc_runtime,gc_core}.hpp` 是兼容转发头。

## 稳定 C ABI

`gc/include/mulang_gc/gc.h` 提供版本化 C ABI：

- `ml_gc_create/destroy`、`ml_gc_attach/detach`
- `ml_gc_poll`、`ml_gc_alloc/publish`
- `ml_gc_write_barrier`、`ml_gc_load_ref`
- `ml_gc_collect`（Minor/Full）
- `MlGcLayout`：offsets 与 scan/ref_count/clone_at/after_clone/destroy 回调
- `MlGcRootsFn`：枚举根槽位

`gc/tests/gc_abi_test.cpp` 用自定义 `FakeObject` 验证分配、发布、写屏障、Minor/Full 搬迁和根更新。该 ABI 已是 AOT 可链接的稳定入口；对象构造和 `mlrt_*` helper 仍属于 runtime 层。

## 构建与验证

```sh
cmake -S vm -B build/vm -DMULANG_VM_ENABLE_SDL=OFF
cmake --build build/vm -j 4
ctest --test-dir build/vm -R '^(gc|heap|vm-gc)' --output-on-failure
build/vm/gc/gc-abi-test
ldd build/vm/mulang-vm | grep mulang_gc
build/vm/gc-bench 1 graph minor
```

构建树 RUNPATH 包含 `$ORIGIN/gc`，安装树由 `bootstrap/install.sh` 安装 `libmulang_gc.so*` 到 `lib/`。

## AOT runtime

`runtime/` 提供最小 `libmulang_runtime`：复用 VM 对象模型和 `Heap`，通过 `mlrt_create/attach/root/collect` 暴露 Int/String 构造与 GC 根管理；`runtime-test` 覆盖 Minor/Full。AOT 代码生成尚未使用这些 helper，statepoint/oop map 集成是下一步。

当前 `GcHost`/`GcRuntime` 仍是同版本构建的 C++ ABI，不是最终稳定 C ABI；AOT 侧尚未使用 GC。
