# MuLang VM Implementation Schedule

本文档不替代现有设计文档，只负责回答一个更实际的问题：

- 第一版 VM 到底先做什么
- 哪些设计先落地，哪些先延后
- bytecode 文件格式里哪些字段是第一版必须实现的最小子集

目标是尽快得到一个：

- 目录结构稳定
- CMake 可构建
- 能加载 bytecode 镜像
- 能执行最小程序

的 VM 基础版本。

## 总原则

- 不回头修改现有设计文档，先按“最小可实现子集”落地
- 第一版优先支持文件执行，不做完整 REPL
- 第一版优先支持寄存器机 VM
- 第一版统一使用对象引用值模型
- 第一版允许 bytecode format 中保留未来字段，但 loader / runtime 只实现最小必要集

## 第一版最小目标

第一版 VM 只要求支持：

- 读取 `.mlgb` 文件头和 section table
- 读取 string pool
- 读取 const section
- 读取 code section
- 读取 global section
- 读取 entry section
- 构造最小运行时镜像
- 执行一个最小入口函数

第一版语言能力只要求覆盖：

- `Int`
- `Bool`
- `String`
- `Unit`
- 常量加载
- 全局函数调用
- `print`
- `if`
- `while`
- 基本算术与比较

## 第一版明确延期

以下能力不阻塞第一版 VM 落地：

- modules / imports 的 VM 级支持
- 完整 debug section
- gc map 落盘
- record / variant / trait object
- methods / dynamic dispatch
- closures / partial application
- off-heap `RawBuffer`
- resource section
- mmap / GPU 相关运行时
- REPL 增量编译执行

这些不是不要做，而是不要在第一轮一起实现。

## Bytecode File Format 最小子集

完整格式见 `doc/bytecode_format.md`。第一版实际实现时，只需要支持以下 section：

- `StringPool`
- `ConstSection`
- `CodeSection`
- `GlobalSection`
- `EntrySection`

第一版不要求实现：

- `TypeSection`
- `DebugSection`
- `ResourceSection`

如果文件包含未实现但非 required 的 section，loader 可以跳过。

### FileHeader 最小必需字段

第一版 loader 只严格依赖：

- `magic`
- `major_version`
- `minor_version`
- `section_count`
- `section_table_off`
- `file_size`

这些字段足够完成：

- 基本合法性检查
- section 导航

### SectionEntry 最小必需字段

- `kind`
- `flags`
- `offset`
- `size`
- `count`

`align` 字段可以保留，但第一版 loader 可只做弱检查。

### ConstValue 第一版最小 tag 集

第一版只要求支持：

- `Unit`
- `Bool`
- `Int64`
- `String`

可以预留但暂不实现：

- `Float32`
- `Float64`
- `TypeRef`
- `Bytes`

### CodeObject 第一版最小字段

第一版 `CodeObject` 只要求真正使用：

- `code_id`
- `name_sid`
- `flags`
- `register_count`
- `param_count`
- `const_ref_count`
- `const_ref_off`
- `inst_bytes`
- `inst_off`

先不要求实现：

- `capture_count`
- `local_count`
- `capture_desc_off`
- `gc_map_off`
- `debug_map_off`

这些字段可以保留在结构里，但第一版可不消费。

### GlobalDefinition 第一版最小字段

- `name_sid`
- `flags`
- `init_kind`
- `init_ref`

第一版只支持两种初始化形式：

- `Const`
- `CodeObject`

## 第一版 Opcode 最小子集

第一版执行器只需要实现：

- `LOAD_CONST`
- `LOAD_GLOBAL`
- `STORE_GLOBAL`
- `MOV`
- `ADD_I`
- `SUB_I`
- `MUL_I`
- `DIV_I`
- `LT_I`
- `EQ`
- `JMP`
- `JMP_IF_FALSE`
- `CALL`
- `RETURN`
- `PRINT`
- `LOAD_TRUE`
- `LOAD_FALSE`
- `LOAD_UNIT`

先不做：

- closures
- upvalues
- arrays
- records
- variants
- methods
- conversions
- string percent formatting

## 运行时最小对象集

第一版 runtime 只要求先有：

- `Obj`
- `IntObj`
- `BoolObj`
- `StringObj`
- `UnitObj`
- `FunctionObj`
- `BuiltinFunctionObj`

后面再加：

- `ClosureObj`
- `ArrayObj`
- `RecordObj`
- `VariantObj`
- `RawBufferObj`

## 最小运行时 ABI

第一版调用约定：

- 寄存器里统一放 `Obj*`
- `CALL dst, callee, arg_list`
- 用户函数和 builtin 函数都返回 `Obj*`

先不做：

- 变长参数
- partial apply
- method bind
- trait dispatch

## 实施阶段

### Phase 0: 文档冻结

- 固定 `schedule.md`
- 不再为第一版目标继续膨胀 scope

### Phase 1: VM 工程骨架

- 创建 `vm/`
- 写 `CMakeLists.txt`
- 建立 `include/` 与 `src/`
- 做一个可执行文件 `mulang-vm`
- 做一个静态库 `mulang_vm`

完成标准：

- `cmake -S vm -B build/vm`
- `cmake --build build/vm`

可以通过。

### Phase 2: 文件加载器

- 实现 `FileHeader`
- 实现 `SectionEntry`
- 实现 string pool reader
- 实现 const section reader
- 实现 code section reader
- 实现 global section reader
- 实现 entry section reader

完成标准：

- 能成功加载一个最小 `.mlgb`
- 能输出结构化 dump

### Phase 3: 最小执行器

- 实现 `Obj*` 基础对象体系
- 实现寄存器 frame
- 实现 const/global/code image 装载
- 实现最小 opcode dispatch
- 实现 builtin `print`

完成标准：

- 能运行一个 “print(1 + 2)” 风格的程序

### Phase 4: 控制流与函数

- 实现 `if`
- 实现 `while`
- 实现全局函数调用
- 实现参数传递与返回

完成标准：

- 能运行简单算法例子，例如计数循环和基础递归之外的直线函数

### Phase 5: 语言扩展

按顺序逐步补：

- closures / partial apply
- arrays
- record
- variant / match
- methods
- trait object
- raw buffer / external resource registry

## 推荐的近期代码顺序

下一步直接动手实现时，建议严格按下面顺序：

1. `vm/include/mulang_vm/format.hpp`
2. `vm/include/mulang_vm/object.hpp`
3. `vm/include/mulang_vm/image.hpp`
4. `vm/include/mulang_vm/loader.hpp`
5. `vm/include/mulang_vm/vm.hpp`
6. `vm/src/loader.cpp`
7. `vm/src/object.cpp`
8. `vm/src/vm.cpp`
9. `vm/src/main.cpp`

## 第一版验收标准

满足以下条件即可认为 VM 第一阶段落地成功：

- `vm/` 可独立 CMake 构建
- 存在稳定的 bytecode image 结构定义
- loader 能校验并加载最小 `.mlgb`
- VM 能执行最小入口 `CodeObject`
- builtin `print` 可工作

## 第二版入口

第一版完成后，优先推进：

1. closure 与 partial application
2. arrays
3. record / variant
4. raw buffer 与 external resource registry

这样可以保证：

- 先把语言执行核心跑通
- 再补复杂对象模型
- 最后再接高性能堆外内存能力
