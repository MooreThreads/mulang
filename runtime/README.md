# Mulang AOT Runtime

`runtime/` 是最小 AOT 对象运行时，复用 VM 的对象模型、`MetadataSpace` 和 `Heap`，通过 `libmulang_gc` 的分配/收集能力提供 C ABI。

## 当前接口

头文件：`runtime/include/mulang_aot/runtime.h`

- `mlrt_create/destroy`
- `mlrt_make_int`、`mlrt_make_string`
- `mlrt_print`
- `mlrt_root_push/pop`
- `mlrt_collect`（Minor/Full）
- `mlrt_last_error`

运行时会注册 mutator，并由 `mlrt_root_push` 维护根槽位；`mlrt_collect` 在收集前会 retire 当前 TLAB。当前只暴露 Int/String，record/array/closure 和 AOT statepoint lowering 尚未接入。

## 构建与验证

```sh
cmake -S vm -B build/vm -DMULANG_VM_ENABLE_SDL=OFF
cmake --build build/vm --target runtime-test -j 4
build/vm/runtime/runtime-test
ctest --test-dir build/vm -R '^runtime-objects$' --output-on-failure
```

`runtime-test` 验证 Int/String 分配、根更新、Minor/Full GC 和打印。AOT 代码生成尚未调用这些 helper；这属于后续 statepoint/oop map 集成。
