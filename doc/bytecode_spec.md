> 当前公共类型 schema 为 8，CoreTemplateSection 载荷为 mulang-core-templates-v5。enum 常量和整数 ConstExpr/EnumParameter 的规则见 [P1-06](design/constant_generics.md)。当前 MLBC 1.8，继续读取公共 1.0—1.7；私有库 v3 / checkpoint v14 / cache v23，旧内部模板/checkpoint 要求重建。

# Mulang Bytecode Specification

本文描述当前 Mulang 编译器生成、C++ VM 加载和执行的 `.mlgb` 字节码格式，作为后续重构的实现基线。

- 文档状态：实现快照草案，文件版本 `1.0`–`1.8`；尚未宣布冻结或跨版本兼容承诺。
- 初始源码基线：提交 `1ad94fe234f2daba0f4790d14776bf3e4384d4d5`；后续扩展以当前源码为准。
- 本文由 AI 辅助整理；字段、指令编码和执行规则依据下列源码核对。
- 本文的“良构要求”约束生产者应生成的镜像，不表示当前加载器已经验证了每项要求。已知差距集中列在第 11 节。

主要实现来源：

| 来源 | 职责 |
|---|---|
| [frontend/src/codegen.cpp](../frontend/src/codegen.cpp)、[frontend/src/bytecode.cpp](../frontend/src/bytecode.cpp) | 默认 C++ Visitor lowering、指令编码、section 布局与文件输出 |
| [new_compiler/codegen.ms](../new_compiler/codegen.ms)、[new_compiler/bytecode.ms](../new_compiler/bytecode.ms) | lowering、指令编码、section 布局与文件输出；原参考实现保存在上述历史提交中 |
| [vm/include/mulang_vm/format.hpp](../vm/include/mulang_vm/format.hpp) | 数字编号和二进制记录定义 |
| [vm/src/loader.cpp](../vm/src/loader.cpp) | 文件解码与加载检查 |
| [vm/src/vm.cpp](../vm/src/vm.cpp) | 指令执行、调用约定和运行时错误 |
| [vm/include/mulang_vm/object.hpp](../vm/include/mulang_vm/object.hpp) | 当前运行时值与闭包表示 |
| [vm/src/bcdump.cpp](../vm/src/bcdump.cpp) | 字节码反汇编 |
| [vm/include/mulang_vm/external_abi.h](../vm/include/mulang_vm/external_abi.h) | 原生扩展 ABI |

现有 [bytecode_format.md](bytecode_format.md)、[bytecode_reg.md](bytecode_reg.md) 和 [bytecode_stack.md](bytecode_stack.md) 包含设计建议。本文记录当前实现；其中未实现的设计不能据此视为字节码能力。

2026-11-06 公共类型元数据首批实现：C++ 前端生成 MLBC 1.5 的静态类型、符号及代码类型映射，前端导入和标量 AOT 共用（见第 4.9 节）。完整目标见 [类型系统设计](design/type_system.md#字节码中的公共类型与符号契约)，AOT 消费与兼容见 [AOT 第 12 节](design/aot.md#12-mlbc-公共类型契约与兼容)。首批覆盖与后续声明身份/泛型完善分开记录，不能把完整设计全部视为已实现。

2026-11-17 模块链接 IR 批次：当时公共 schema 保持 5、checker checkpoint 保持 v6；私有库容器升级为 `mulang-cpp-library-v2-module-ir`，自动缓存 key 升为 `mulang-cpp-cache-v7-module-ir`。在 generator snapshot 后追加特化前链接 AST、root、外部声明引用和顶层语句模块归属表，读取时验证节点、子节点及表引用；旧 v1 库直接拒绝并要求重建。多库导入核对依赖摘要、公共接口和模块 IR，去重后重新检查/生成唯一字节码，不需要依赖源码。合并库继续保存 IR，以支持再次链接。这是当批边界；当前独立公共库链接已交付，见第 4.8 节。

2026-11-17 身份分层批次：公共 schema 升为 5，明确区分文件内索引、会话句柄和外部声明引用；checkpoint/cache 升为 v6，旧格式直接重建。

2026-11-17 字段契约批次：文件版本保持 MLBC 1.5，公共元数据升级 schema 4，声明记录增加字段 TypeId 和可变标记。当时的旧 schema 1/2/3 要求重建库；checker checkpoint 与自动缓存 key 同步升级为 v5。

2026-11-09 参数身份批次：文件版本保持 MLBC 1.5，公共元数据写出 schema 3，在名义类型节点增加图内 DeclId、在参数节点增加 BinderId/参数序号，并发布声明表，旧 schema 直接拒绝并要求重新生成 MLGB；checkpoint 与缓存 key 同步升级。独立声明稳定键和跨独立图的重定位仍未完成。

2026-11-19 P1-03：MLBC **1.7** 新增 `TEST_TYPE`（opcode 128），旧 1.0—1.6 的加载范围保留。格式为 opcode:u8、dst:u16、src:u16、kind:u8、layout:u32，共 10 字节。kind 固定为 Int=1、Float=2、Double=3、Bool=4、String=5、Unit=6、Record=7、Tuple=8；仅 Record 使用 layout，其余 layout 必须为 0。类型测试不调用用户代码，不转换或复制值；Record 先确认对象种类，再比较运行时布局 ID。data 类型模式编译为其各构造器布局测试。Tuple 选择器仅用于已有 tuple 结构模式的安全入口，不提供精确 tuple 泛型反射。二进制链接重定位 Record 测试的 layout 字段，src 始终是寄存器号。`CodeTypes` 记录测试结果为 Bool，并为分支新绑定保存具体类型。公共类型 schema 8 不变；checker checkpoint v12、Core 模板 v4、自动缓存 v21，内部旧格式重建。

2026-11-19 P1-04：MLBC **1.8** 新增 opcode 129 `FAIL message_sid:u32`，共 5 字节，无输入/输出寄存器定义；消息取当前模块字符串池，VM 抛出该错误。链接器重定位 message_sid，bcdump 显示 FAIL。继续加载公共 1.0—1.7。公共 schema 8 / Core 模板 v4 保持不变，私有 checkpoint v13、缓存 v22 要求内部旧产物重建。Union 的可共享方法复用 BindMethod，Self 耦合调用复用 TEST_TYPE，具体执行规则见 [Union 公共方法](design/union_methods.md)。

## 1. 范围与执行模型

当前链路为：

```text
.ms 源码
  -> 解析、模块解析与类型检查
  -> VM lowering
  -> .mlgb 镜像
  -> Loader / BytecodeImage
  -> C++ 寄存器 VM
```

字节码是变长、三地址风格的寄存器指令集。每个函数拥有独立的寄存器帧，寄存器编号是帧内槽位，和物理 CPU 寄存器无关。

模块解析、泛型实例化、构造器字段整理、类型检查和源码层运算符重载选择由前端完成。最终可执行镜像是已组合的程序。C++ 编译器另可在 `CompilerSection` 保存预编译依赖闭包的导出接口、类型和编译状态；链接时保留该库的 ID 前缀并追加新代码，尚无任意多个独立库的通用重定位表。`ExternSection` 描述原生函数依赖，不承担 Mulang 模块链接。普通函数的 named call arguments 当前不被类型检查接受。

当前除解释器外，已有独立的 AArch64 标量 AOT/SSA 切片，支持范围见 [aot/README.md](../aot/README.md)。公共类型表已有结构/引用/覆盖验证，标量 AOT 验证其指令类型契约；完整语言的指令类型验证仍待完善。JIT 和 GPU kernel 指令不属于本版能力。

## 2. 二进制记法与标识空间

### 2.1 基本编码

| 记法 | 字节数 | 编码 |
|---|---:|---|
| `u8` | 1 | 无符号整数 |
| `u16` | 2 | little-endian 无符号整数 |
| `u32` | 4 | little-endian 无符号整数 |
| `i32` | 4 | little-endian 二进制补码整数 |
| `u64` / `i64` | 8 | little-endian 无符号 / 二进制补码整数 |
| `f32` / `f64` | 4 / 8 | binary32 / binary64 位模式，按 little-endian 存放 |
| `T[n]` | `sizeof(T) * n` | 连续排列的元素 |

表中字段按列出的顺序紧密编码，不插入 C++ 结构体尾部 padding。特别是文件头长度是 **44 字节**，不能使用 `sizeof(FileHeader)` 代替。

当前编码器明确按 little-endian 写出。加载器和 VM 对部分记录使用 `memcpy` 到 C++ 结构体，因此当前可运行平台还依赖宿主 little-endian、预期的结构体布局以及浮点表示；尚未实现跨所有宿主 ABI 的可移植解码。

除字符串条目的 `offset` 和指令跳转位移外，本文所有 `*_off` 都是从文件开头计算的绝对字节偏移。指令流中的 `pc` 从本函数的第一条指令开始计算。

### 2.2 标识空间

| 名称 | 含义 |
|---|---|
| `sid` | 全局字符串池的零基索引 |
| `const_id` | 全局常量表的零基索引 |
| `k` | 当前函数 `const_refs` 表的零基索引 |
| `global_index` | 全局槽位表的零基索引 |
| `extern_index` | 原生函数引用表的零基索引 |
| `code_id` | 代码对象的显式标识，不是其在代码表中的位置 |
| `type_id` | 运行时类型的显式标识，不是其在类型表中的位置 |
| `rN` | 当前帧内第 `N` 个寄存器 |

良构镜像中的 `code_id` 和 `type_id` 分别唯一。当前 VM 构建映射时未检测重复 ID；不能依赖覆盖行为。

寄存器编号、常量局部索引和全局访问操作数编码为 `u16`；代码与类型标识编码为 `u32`。表的数量字段可能更宽，不能因此假定所有表项都能由某条指令寻址。生产者必须检查编码范围，避免当前编码辅助函数的低位截断。

`format.hpp` 定义的 `k_invalid_index = 0xffffffff` 没有赋予每个索引字段统一的“缺失值”语义。不要用它替代本文规定的零偏移或数量字段。

## 3. 文件头与 section 目录

### 3.1 FileHeader

| 偏移 | 字段 | 类型 | 当前编码器写入值 / 含义 |
|---:|---|---|---|
| 0 | `magic` | `u32` | `0x43424c4d`；文件字节为 `4d 4c 42 43`，即 `MLBC` |
| 4 | `major_version` | `u16` | `1` |
| 6 | `minor_version` | `u16` | 旧生产者从 `0` 起按功能提升；NEW_TENSOR 至少为 `1`，AUTODIFF 至少为 `2`，tuple 字段投影为 `3`，新 Task ABI 为 `4`；当前 C++ 输出公共类型契约时为 `5` |
| 8 | `format_flags` | `u32` | `0` |
| 12 | `section_count` | `u16` | 目录项数 |
| 14 | `reserved0` | `u16` | `0` |
| 16 | `string_pool_off` | `u32` | 字符串池的文件偏移 |
| 20 | `string_pool_size` | `u32` | 字符串池总字节数 |
| 24 | `section_table_off` | `u32` | 当前为 `44` |
| 28 | `file_size` | `u64` | 包括 padding 在内的完整文件长度 |
| 36 | `checksum` | `u64` | `0`；未实现校验和算法 |

loader 接受版本 1.0–1.5；feature flag 和 checksum 尚未完整验证。当前行为见第 11 节。

### 3.2 SectionEntry

从 `section_table_off` 开始连续存放 `section_count` 个目录项，每项 **20 字节**：

| 偏移 | 字段 | 类型 | 含义 |
|---:|---|---|---|
| 0 | `kind` | `u16` | section 种类 |
| 2 | `flags` | `u16` | 当前编码器写 `1`；加载器未解释 |
| 4 | `offset` | `u32` | section 的文件偏移 |
| 8 | `size` | `u32` | section 的总字节数，不含其前方的 padding |
| 12 | `count` | `u32` | 逻辑条目数；Entry 为 `1` |
| 16 | `align` | `u32` | 当前编码器写 `8` |

不要把当前 `flags = 1` 解读成已经实现的“必需 section”机制。加载器是否要求某个 section，由它的加载逻辑决定。

| `kind` | 名称 | 当前状态 |
|---:|---|---|
| 1 | `StringPool` | 编码器生成；加载器通过文件头定位池，不要求目录中存在该项 |
| 2 | `ConstSection` | 必需，可以是空表 |
| 3 | `TypeSection` | 有 record / variant constructor 时生成；加载器允许缺省 |
| 4 | `CodeSection` | 必需 |
| 5 | `GlobalSection` | 必需，可以是空表 |
| 6 | `EntrySection` | 必需 |
| 7 | `DebugSection` | 仅预留编号，无已实现的内容格式 |
| 8 | `ResourceSection` | 仅预留编号，无已实现的内容格式 |
| 9 | `ExternSection` | 有原生函数引用时生成；加载器允许缺省 |
| 10 | `CompilerSection` | 可选；C++ 预编译库的类型、接口、模板与生成器状态，VM 不执行其中的元数据 |
| 11 | `StaticTypeSection` | MLBC 1.5 必需；公共前端类型图 |
| 12 | `SymbolSection` | MLBC 1.5 必需；带类型的全局符号及模块接口/导出信息 |
| 13 | `CodeTypeSection` | MLBC 1.5 必需；参数、返回、capture、逐定义和合并点类型 |
| 14 | `DeviceSection` | 可选；device kernel blob 与入口描述 |
| 15 | `CoreTemplateSection` | 可选；版本化符号 Core 泛型定义 |

当前编码器的顺序为：Header、SectionTable、StringPool、Const、可选 Type、Code、Global、可选 Extern、Entry、可选 Compiler、1.5 的 StaticType/Symbol/CodeType。每个 section 起点按 8 字节对齐，间隙填零。section 内的条目、常量 payload 和指令不要求 8 字节对齐。

良构镜像的目录项与 section 内部数量一致，非空数据范围不越过文件或所属 section，不覆盖文件头、目录或其他 section。当前加载器未完整验证这些约束。

## 4. 数据 section

### 4.1 StringPool

```text
u32 string_count
u32 bytes_size
StringEntry[string_count]
u8 bytes[bytes_size]

StringEntry = { offset: u32, length: u32 }  # 8 字节
```

`StringEntry.offset` 相对于最后的 `bytes` 区起点，不是文件偏移。字符串按字节长度切分，不带结尾 NUL；池也保存模块名、函数名、字段名等。实现不验证 UTF-8，因此格式层把内容视为字节串。

### 4.2 ConstSection

```text
u32 const_count
重复 const_count 次：
  u8  tag
  u8  flags          # 编码器写 0
  u16 reserved0      # 编码器写 0
  u32 payload_len
  u8  payload[payload_len]
```

每条常量的头长 8 字节；条目之间不插入对齐 padding。

| tag | 名称 | payload | 编码器生成 | VM 可 materialize |
|---:|---|---|---|---|
| 1 | `Nil` | 空；良构形式长度为 0 | 否 | 是，映射为 Unit |
| 2 | `Unit` | 空，长度为 0 | 是 | 是 |
| 3 | `Bool` | `u8`，编码器写 0 或 1 | 是 | 是；读取时非零视为 true |
| 4 | `Int32` | `i32` | 否 | 是，提升为运行时 Int |
| 5 | `Int64` | `i64` | 是 | 是 |
| 6 | `Float32` | `f32` | 是 | 是 |
| 7 | `Float64` | `f64` | 是 | 是 |
| 8 | `String` | `u32 sid` | 是 | 是 |
| 9 | `Symbol` | `u32` 索引载荷；语义未实现 | 否 | 否 |
| 10 | `TypeRef` | `u32` 索引载荷；语义未实现 | 否 | 否 |
| 11 | `Bytes` | 原始字节串 | 否 | 否 |

后三种 tag 可以被 loader 解码，但执行到 materialize 时会报错。`Nil` 不是源码层已经增加了独立的 null 值。

每个代码对象还有一张 `u32 const_refs[]`：`LOAD_CONST dst, k` 先查本函数的 `const_refs[k]`，再查全局常量表。指令中的 `k` 不是全局 `const_id`。

### 4.3 TypeSection

```text
u32 type_count
RecordTypeHeader[type_count]    # 每项 24 字节
字段名表和方法表数据
```

| 偏移 | RecordTypeHeader 字段 | 类型 |
|---:|---|---|
| 0 | `type_id` | `u32` |
| 4 | `name_sid` | `u32` |
| 8 | `field_count` | `u16` |
| 10 | `method_count` | `u16` |
| 12 | `field_names_off` | `u32` |
| 16 | `method_list_off` | `u32` |
| 20 | `klass_kind` | `u16`：1 = Record，2 = VariantConstructor |
| 22 | `reserved0` | `u16`，当前为 0 |

`field_names_off` 指向 `u32 sid[field_count]`。字段的数组位置就是 `LOAD_FIELD` / `STORE_FIELD` 使用的零基字段索引。

`method_list_off` 指向以下 12 字节记录组成的数组：

```text
MethodDefinition = {
  name_sid: u32,
  overload_key: u32,
  code_id: u32
}
```

同一类型中的 `(name_sid, overload_key)` 必须唯一；loader 已检查该约束。当前编译器声明的方法使用 `overload_key = 0`。

类型表保存运行时布局和方法绑定信息，不保存完整源码类型、字段可变性、泛型约束或 trait 类型系统。variant constructor 也用 record 对象承载，通过 constructor 对应的 `type_id` 区分。

源码已确定空 record、data 无载荷构造器和 enum case 的重复调用须返回同一对象，详见 [数据类型规范第 7 节](design/data_types.md#7-无参数构造器的单例身份)。当前 VM 已在运行实例初始化时缓存零字段构造器对象，MAKE_RECORD 零字段路径取得该单例，缓存纳入 GC 根；有字段路径仍常规分配。本文件的指令格式不因此改变。

数组的运行时内建类型 ID 为 `0xfffffff0`，生产者不应将其分配给自定义类型。数组 `iter` / `length` 和 `__builtin_ArrayIter` 的 `has_next` / `next` 存在 C++ 运行时内建方法支持；这些实现不是新的字节码 opcode。

### 4.4 CodeSection

```text
u32 code_count
CodeObjectHeader[code_count]    # 每项 56 字节
各函数的 const_refs 和 instructions 数据
```

| 偏移 | CodeObjectHeader 字段 | 类型 | 含义 / 当前值 |
|---:|---|---|---|
| 0 | `code_id` | `u32` | 显式代码标识 |
| 4 | `name_sid` | `u32` | 函数显示名 |
| 8 | `qualname_sid` | `u32` | 限定名；当前通常与 name 相同 |
| 12 | `flags` | `u32` | 入口代码为 1，普通函数为 0；VM 未据此选择入口 |
| 16 | `register_count` | `u16` | 帧寄存器总数；编码器至少分配 1 个 |
| 18 | `param_count` | `u16` | 显式调用参数数目 |
| 20 | `capture_count` | `u16` | 闭包环境槽位数 |
| 22 | `local_count` | `u16` | 当前写 0，未参与帧分配 |
| 24 | `max_call_args` | `u16` | lowering 记录的最大调用参数数；VM 未使用 |
| 26 | `reserved0` | `u16` | 0 |
| 28 | `const_ref_count` | `u32` | 本函数常量引用数 |
| 32 | `inst_bytes` | `u32` | 指令流字节数 |
| 36 | `const_ref_off` | `u32` | `u32 const_refs[const_ref_count]` 的文件偏移 |
| 40 | `capture_desc_off` | `u32` | 当前 0，无已实现格式 |
| 44 | `gc_map_off` | `u32` | 当前 0，无已实现格式 |
| 48 | `debug_map_off` | `u32` | 当前 0，无已实现格式 |
| 52 | `inst_off` | `u32` | 指令流文件偏移 |

当前 encoder 将每个函数的常量引用表与指令流相邻存放，再存放下一个函数的数据；各函数数据不额外对齐。

本版没有参数类型表、返回类型、逐寄存器类型、捕获描述或 precise GC map。静态类型语言的前端检查不等于已实现 typed bytecode verifier。

### 4.5 GlobalSection

```text
u32 global_count
GlobalDefinition[global_count]   # 每项 12 字节

GlobalDefinition = {
  name_sid: u32,
  flags: u16,
  init_kind: u16,
  init_ref: u32
}
```

`flags` 当前以 bit 0 表示源码绑定可变；VM 不在 `STORE_GLOBAL` 中实施只读限制。

| init_kind | 名称 | init_ref |
|---:|---|---|
| 0 | `Uninitialized` | 编码器写 0；初始槽位为空 |
| 1 | `Const` | 全局常量表索引；VM 支持，当前 encoder 不生成 |
| 2 | `CodeObject` | code_id，创建无捕获的函数对象 |
| 3 | `ExternalFunction` | ExternSection 零基条目索引 |

VM 先按表顺序初始化全部全局槽位，再执行入口代码。普通顶层值的初始化表达式由入口代码执行 `STORE_GLOBAL` 完成。`LOAD_GLOBAL` 读取尚未初始化的槽位会报错。

### 4.6 EntrySection

固定 8 字节：

```text
u32 entry_code_id
u32 module_name_sid
```

当前编码器将入口代码命名为 `<entry>`，参数数和捕获数都为 0。从源码整程序生成时 `entry_code_id = 0`；链接预编译库时，旧入口保留作为库初始化函数，新入口使用追加的代码 ID，并在用户正文前调用库初始化。reader 必须以 EntrySection 引用选择代码。VM 不使用 `module_name_sid` 执行模块查找。

### 4.7 ExternSection

```text
u32 extern_count
ExternalFunction[extern_count]   # 每项 16 字节
各引用的参数 tag 字节数组
```

| 偏移 | 字段 | 类型 |
|---:|---|---|
| 0 | `module_name_sid` | `u32` |
| 4 | `symbol_name_sid` | `u32` |
| 8 | `return_tag` | `u8` |
| 9 | `param_count` | `u8` |
| 10 | `reserved0` | `u16`，0 |
| 12 | `param_tags_off` | `u32` |

`param_tags_off` 指向 `u8 param_tags[param_count]`。tag 为：1 = Unit，2 = Bool，3 = Int64，4 = Float64，5 = String。因此每条原生函数引用最多编码 255 个参数；本版 ABI 没有 Float32、record、array 或通用对象引用 tag。

原生扩展 ABI 版本独立于字节码版本，当前为 `MLG_EXT_ABI_VERSION = 1`，入口符号为 `mulang_ext_init_v1`。加载时检查模块名、ABI 版本和函数参数 / 返回类型声明。

当前运行时把模块名中的 `.` 替换为 `_`，生成 `mulang_ext_<module>` 的库名；Linux 形式为 `libmulang_ext_<module>.so`。搜索顺序是 `MULANG_EXT_PATH`、可执行文件所在目录、当前目录。库文件名和搜索策略是当前运行时集成行为，不是 section 内的编码字段。

调用通过 `MLGExtValue` 封送值。输入 String 是本次调用内借用的 `(data, length)`；外部函数不能假定指针在后续 GC 或调用之后仍有效。返回 String 在调用返回后由 VM 复制，其数据必须至少在复制完成前有效。

### 4.8 CompilerSection（当前 C++ 私有库 v3）

此 section 的前 8 字节为 ASCII `MLCPLIB1`，随后是 64 字节小写十六进制 SHA-256。计算摘要时，将这 64 个字节替换为 ASCII `0`，再对整个 `.mlgb` 文件计算哈希，因此同时覆盖代码和编译元数据。该摘要独立于文件头中仍为 0 的 `checksum`。

后面的私有编译元数据使用小端 i32 数量/ID，以及 i32 字节长度前缀的字符串，依次保存格式标记 `mulang-cpp-library-v3-diagnostics`、checker checkpoint、MLMI 接口、generator checkpoint 和输入文件清单。清单保存模块名、实际解析路径、搜索根及源码 SHA-256。随后保存特化前链接 AST、root、声明键及顶层语句模块归属。checkpoint 当前为 v14，节点位置包含源码路径和导入来源帧；格式校验长度、数量及引用范围。内部版本不匹配或损坏明确要求重建，不维护旧格式兼容。

checker checkpoint 保存完整的静态类型 arena；其中 TypeId 是该表的索引，包含函数、数组、tuple、泛型、trait、Tensor 等类型。`TypeSection` 的 `type_id` 则是运行时 record/variant constructor 的标识，两者不是同一标识空间。generator checkpoint 保存这些信息与全局槽位、构造器、方法、代码 ID 的对应关系。已检查的声明和模板也保存在文件中，供新使用方实例化泛型，而不重新检查普通依赖函数。

共用结论已抽成第 4.9 节的公共表。前端读取库时使用公共类型图、全局类型与模块导出。当前公共 schema 8 可恢复 record/data/trait/impl/常量域及泛型声明，无私有 checkpoint 的独立库可以直接链接执行。需要新特化时读取独立 CoreTemplateSection（section 15，载荷 v5），缺少正文或版本/摘要错误提示重建。普通库函数直接复用二进制，不从签名伪造模板。私有状态用于加速恢复已检查声明及 generator，不作为 AOT 类型信息入口。公共类型 ID 与现有运行时 `TypeSection` 的 ID 继续分开。

加载时保留库的代码、运行时类型、常量和全局槽位编号；新入口只在各表尾追加内容，库函数的指令流保持不变。最终可执行文件通常不再携带 CompilerSection。VM 的执行语义不依赖此 section，现有 MLBC 1.0–1.3 镜像仍可加载。

普通 C++ 输出、预编译库和缓存同时保留公共类型契约，即使裁掉私有 CompilerSection 也不影响标量 AOT 取得类型。旧镜像仍可在 VM 中执行；缺少公共契约的镜像在 AOT 中明确拒绝，并提示用新版前端重新生成。

<a id="49-公共类型符号和代码类型表15schema-1"></a>

2026-11-17 实现关联批次：公共 schema 6 增加 target/trait/bound 类型引用、方法 code ID 和值参数可变性；私有 checker v8、cache v9。读取器拒绝旧 schema 1–5 并要求重建。inherent impl 的逻辑身份按目标、参数 kind/ordinal 和方法确定；泛型 trait impl 按完整应用确定。公共导入直接恢复声明表，保留方法运行时布局。trait 方法派发采用独立名称 `@trait:<trait-name>::<method>`，避免不同 trait 同名方法覆盖。

当前库入口（P0-05c）：`--inspect-library` 可检查历史 MLLIB v1 描述符和当前 MLBC 编译库；
`--library` 下的 MLLIB 只提供 checker 描述信息，不包含可执行代码、当前 DeclId/BinderId 或 Core 模板。
MLMI `--interfaces` 同样仅供模块接口检查。执行、AOT、字节码生成和库构建要求当前 MLBC 编译库，
可用 `--build-library OUT INPUT` 重建。重复 `--library` 仅支持当前编译库。
公共 MLBC 容器的历史加载范围与公共类型元数据/私有内部格式的当前版本要求分别维护。
源码或记录的依赖输入变化使自动 MLGB 缓存失效；key 当前为 v23，生产者指纹、搜索根和请求模块共同参与，
随后验证实际解析路径和源码摘要，不承诺依赖变更后的旧二进制兼容。
诊断字段与来源规则见[单错误诊断契约](design/diagnostics.md)。

### 4.9 公共类型、符号和代码类型表（1.5，当前 schema 8）

当前三个 section 均以 `u32 schema_version = 8`、`u32 count` 开头；读取器只接受当前 schema 8；schema 1/2/3/4/5/6/7 直接拒绝并要求重新生成 MLGB，同一镜像的三张表必须使用一致 schema。表头中的 `count` 与目录项一致。所有整数按 little-endian 编码，不使用宿主结构体 padding。`text` 为 `u32 byte_length` 后接对应字节；`list(T)` 为 `u32 count` 后接连续 T。schema 3 在 StaticTypeSection 末尾加入声明表与 Binder 所属关系，在 Symbol 末尾加入 DeclId 引用。CodeType 与 ModuleInterface 布局不变，文件版本仍为 1.5。schema 4 在声明记录中增加字段 TypeId 和可变标记；CodeType 与 ModuleInterface 的字段布局不变。后续字段变化必须显式升级版本。

```text
StaticTypeSection:
  Type[count] = {
    tag: u32, text, children: list(u32 static_type_id),
    binder_id: u32, parameter_index: u32, declaration_id: u32
        # schema >= 2；非参数/缺失身份为 0xffffffff
  }

  # 以下为 schema >= 3：
  declarations: list(Declaration) = {
    id: u32, owner: u32, kind: u32, name: text, key: text,
    parameter_index: u32, type_id: u32, mutable_field: u32,
    target_type_id: u32, trait_type_id: u32, bound_type_id: u32,
    method_code_id: u32, mutable_parameter: u32
        # schema 6；缺失引用为 0xffffffff，可变标记为 0/1
  }
  binders: list(BinderDeclaration) = {binder_id: u32, owner: u32}

SymbolSection:
  Symbol[count] = {
    name_sid: u32, static_type_id: u32, global_slot: u32,
    code_id: u32, flags: u32,
    declaration_id: u32  # 仅 schema >= 3；缺失时 0xffffffff
  }
  modules: list(ModuleInterface)
  # schema 7：ModuleInterface 表之后追加链接归属表
  link_unit_count: u32
  LinkUnit[link_unit_count] = {
    module_name: text, source_digest: text, initializer_code_id: u32
    code_count: u32, code_ids: u32[code_count]
    global_count: u32, global_slots: u32[global_count]
    layout_count: u32, layout_ids: u32[layout_count]
  }
  # unit 顺序为初始化顺序；数组顺序为归属内重定位顺序
  # image entry 为调度器，不属于任何 unit


ModuleInterface = {
  name: text,
  exprs, types, ctors, expr_exports, type_exports, ctor_exports,
  subscriptables: list(text), exported_subscriptables: list(text)
}
# 每张命名表为 list({key: text, value: text})；沿用现有 MLMI 的名称映射。

ValueType = { static_type_id: u32, form: u32 }  # Value=0, Cell=1
TypedDefinition = { pc: u32, reg: u32, value: ValueType }

CodeTypeSection:
  CodeTypes[count] = {
    code_id: u32, complete: u32,  # 只能为 0 或 1
    params: list(ValueType), result: ValueType, captures: list(ValueType),
    definitions: list(TypedDefinition), joins: list(TypedDefinition)
  }
```

schema 3 的声明 kind 是独立的公开枚举，不采用前端 AST Tag 数值：0 Record、1 Data、2 Enum、3 Trait、4 Field、5 Constructor、6 Method、7 MethodSignature、8 Function、9 GenericFunction、10 ExternFunction、11 DeviceFunction、12 TypeAlias、13 TypeParameter、14 ConstParameter、15 ConstPackParameter、16 Parameter、17 Implementation、18 TraitImplementation、19 Lambda、20 SyntheticScope。`owner`/缺失身份和非参数的 `parameter_index` 用 `0xffffffff`。`parameter_index` 是所属声明内泛型参数或值参数各自的源码序号，不是寄存器编号或 CodeType 的 ABI 槽位。 `type_id` 是 checker 解析后的字段类型，未覆盖的声明使用 `0xffffffff`；泛型字段可以引用其 binder 内的参数。`mutable_field` 取 `0`/`1`，非 field 声明必须为 `0`，用于恢复 `val`/`var` 字段规则。

schema 6 的声明整数是文件内索引，加载后由前端解析为当前会话的 `DeclId`；不得跨文件直接比较。`stable_key` 字段保留编码名称，但含义为外部声明引用：模块来源、owner、声明 kind 与原始名称，当前无需重载签名。顶层/成员来源不含源码语句或构造器序号，别名和限定名改写不改变来源。泛型参数的 `parameter_index` 仍按所属声明内参数序号解释。匿名引用按会话内图来源解析，该令牌不写入文件；代码、全局槽位和运行时布局另行映射。源码/依赖变化仍要求重建库，来源引用不作为旧二进制兼容契约。

声明表不含 NodeId 或函数正文。模块稳定键为不透明字节串；非空键唯一，裸源码、lambda、合成节点和尚未定型的实现身份可以留空。未关联源码声明的名义节点和编译器 Binder scope 由写出端补齐图内声明；`SyntheticScope` 没有跨产物稳定键。EnumCase 的父 enum 由 Constructor 声明的 `owner` 表达，静态类型节点保持零子节点。

loader 校验 DeclId 唯一性、owner 引用/无环性、成员所属 kind、参数序号与 kind、Binder 归属、名义类型与声明的名字/kind，以及全局符号的声明引用。C++ 库读取器在 checkpoint 存在时，还核对整个公开声明表、Binder 关系和符号目标，不能用重新计算校验和绕过公共/私有一致性。公开元数据导入会预留全部声明号，并在追加代码时保留既有声明。这是身份描述基础；字段类型和可变性由 schema 4 公开，普通非泛型 record 库可不含私有状态；完整方法/trait 应用已公开；schema 7 支持无私有状态的独立库直接二进制合并，需源码特化的模板供给仍单列推进。

类型节点与前端共享 `static_type.hpp` 中的 `TypeTag`/`Type`，不复制 checker 的规则。基础 ID 固定为 Unknown=0、Int=1、Float=2、Double=3、Bool=4、String=5、Unit=6；组合节点按镜像内索引引用。当前库导入对类型/声明/binder 进行重定位，schema 6 在名义 Type 节点上保存图内 DeclId，在 TypeParam/ConstParam/ConstPack 上保存图内 BinderId 和参数序号，显示名字不参与它们的严格相等。三个身份字段缺省为 0xffffffff，有效值小于 INT_MAX；BinderId 与参数序号必须同时有效或同时缺省，同一身份不得表示不同参数种类，非名义节点不得携带 DeclId，参数节点不得携带 children。旧 schema 不读取、不转换、不重建身份；源码或编译依赖变化后由缓存失效并重新生成当前 schema 的 MLGB。身份匹配使用模块稳定声明键；实现/方法/泛型参数契约已公开，独立公共库二进制合并已交付，源码特化模板供给仍单列推进。

符号与 GlobalSection 逐槽关联，保留名称、静态类型、可变标志及直接 code ID；非 CodeObject 全局的 code ID 为 `0xffffffff`。模块接口共用前端原有的数据结构，保存别名、可见性与导出映射。私有 checkpoint 中重复保存的类型和接口必须与公共表一致；checker checkpoint 只读写当前 `mulang-cpp-checker-v9-return-identity`，保存 BinderId、参数序号、DeclId、参数节点映射、词法 bounds、显式声明表（DeclId、owner、NodeId、kind、名称、模块稳定键、字段 TypeId 和可变标记）和 Binder 所属声明。它是可重建的私有编译产物，不维护非当前版本的读取兼容；显式导入旧库提示重新编译，自动依赖缓存失效后重建。内部声明表和模块声明键已持久化，AST 搬迁保留身份；声明表自 schema 5 起写入公共表，跨独立库的类型、声明和 binder 支持按稳定键重定位，声明表已包含实现 target/trait 应用、泛型 bounds、完整方法签名和代码关联。自动缓存 key 当前为 `mulang-cpp-cache-v12-binary-link`；旧 key 失效重建。冻结 MLLIB v1 不含身份字段，writer 拒绝带 BinderId 或 DeclId 的图，当前前端应使用 MLBC 库。

参数顺序对应寄存器 `0..param_count-1`，capture 顺序对应之后的输入寄存器；Cell 记录内容类型及共享槽位形式，不能仅看寄存器宽度判断 Bool/Int。`definitions` 覆盖每个定义寄存器的指令，pc 必须是该指令起点、reg 必须与目标操作数一致；`joins` 记录标签位置的重复定义寄存器类型。AOT 的 SSA 重命名保留这些类型，按合并记录建 phi。

`complete=1` 表示参数/结果/capture/定义/合并记录均为具体已解析类型。当前泛型擦除、部分合成操作或前端未补齐类型的代码可显式记录 `complete=0`，仍可由 VM 执行，但 AOT 明确拒绝；禁止在后端把缺失类型默认为 Int。标量、普通 lambda capture 和部分应用等路径已开始记录，完整语言的类型覆盖仍需逐项补齐。

Loader 拒绝重复/部分 section、未知或混用 schema、参数身份不合法、数量不符、越界类型/符号/代码引用、参数/capture 数量矛盾、缺失或错误位置的定义、无效合并位置及 complete 代码中的未解析类型。标量 AOT 另检查操作、Cell、调用、返回与 phi 的类型一致性。机器表示、栈槽和 oop map 不在这些前端类型表中，由后端生成。`bcdump` 输出 section 名称、每段代码的类型完整性、签名及 capture 类型。


## 5. 运行时值与寄存器

本节描述可观察行为；具体 C++ 对象布局不写入镜像，也不作为未来 AOT 的固定 ABI。

| 值种类 | 当前内容 |
|---|---|
| Int | 有符号 64 位整数 |
| Float / Double | 32 / 64 位浮点数 |
| Bool / Unit | 布尔值 / 单位值 |
| String | 字节串 |
| Cell | 一个可以更新的值槽位 |
| Array / Tuple | 有序对象引用序列 |
| Record | 类型元数据引用和有序字段值 |
| Function | code_id 和有序 captures |
| Type | 运行时类型元数据 |
| BuiltinFunction / ExternalFunction | C++ 内建函数 / 原生扩展函数绑定 |

当前寄存器与全局槽位存放对象引用。帧创建时寄存器初始为空引用；这与 Unit 不同，也不是源码层可使用的字面量。

`MOV`、参数传递、字段读取、数组读取和捕获复制引用，不深拷贝对象。数组、record 和 cell 更新会被持有同一引用的代码观察到。

VM 在指令之间检查 GC 阈值，遍历全部全局槽位、全部活动帧寄存器及对象内部引用作为 roots。当前采用可移动对象的收集实现，不读取 `gc_map_off`。堆指针、对象头和 GC 算法不属于文件格式。

## 6. 调用、闭包与方法

### 6.1 帧布局

对参数数 `P`、捕获数 `C` 的函数：

```text
r0 ... r(P-1)          显式参数，按 CALL 列表顺序
rP ... r(P+C-1)        captures，按 MAKE_CLOSURE 列表顺序
r(P+C) ...            lowering 分配的局部与临时槽位
```

良构代码满足 `register_count >= P + C`，所有指令寄存器均小于 `register_count`。当前 VM 未在建帧前完整验证此约束。

`CALL` 保存其后继 pc，建立 callee frame；`RETURN` 将结果写入调用者的目标寄存器并恢复执行。入口帧的 `RETURN` 结束程序。`CALL` 的参数数必须和字节码 callee 的 `param_count` 完全相同，闭包 captures 数必须和 `capture_count` 相同。

`CALL` 也接受 BuiltinFunction 和 ExternalFunction，由相应运行时接口执行；非可调用对象会报错。没有隐式附加的 receiver 参数。

### 6.2 捕获与部分应用

`MAKE_CLOSURE` 按顺序保存指定寄存器中的引用。它本身不要求每个捕获都是 Cell；当前前端为被捕获的局部绑定生成 Cell，并在闭包体中使用 `LOAD_CELL` / `STORE_CELL`，实现共享可变状态。全局绑定通常直接通过全局索引访问。

`ALLOC_CELL` 创建内容为空的 Cell。当前 `LOAD_CELL` 返回其中的引用，包括尚未初始化时的空引用；它没有与 `LOAD_GLOBAL` 相同的初始化检查。源码良构程序不应依赖这种空值传播。

本版没有 `PARTIAL_APPLY`、`COMPOSE` 或 `PIPE` opcode：

- 部分应用由前端生成包装函数和闭包，补齐参数后执行完整 `CALL`。
- `f >> g` 的函数组合保存两个函数值，生成调用 `g(f(x))` 的闭包。
- `x |> f` 降级为普通函数调用。
- 整数 `>>` 降级为 `SHR_I`。

VM 的 `CALL` 不会自动接受少传参数或自动完成柯里化。本版也没有专门的尾调用 opcode 或尾递归空间保证。

### 6.3 方法绑定

`BIND_METHOD` 根据 receiver 的运行时类型和 `(method_name_sid, overload_key)` 查找方法，返回一个可调用对象。

字节码方法绑定把 receiver 放进一个 Cell，并作为唯一捕获值；显式参数仍占据帧的前 `P` 个槽位。C++ 内建方法使用 BuiltinFunction 保存 receiver。当前动态 receiver 支持 record 与 array，未找到方法会报错。

## 7. 指令编码全集

每条指令以 `u8 opcode` 开始，之后按下表顺序编码操作数；表中长度包含 opcode。无指令对齐填充。

记法：`r`、`dst`、`src`、`lhs`、`rhs`、`callee` 等寄存器操作数均为 `u16`；`n` 为 `u16`，尾随的寄存器数组恰有 `n` 项。`k`、`global`、`field` 为 `u16` 索引；`code`、`type`、`sid`、`key` 为 `u32`；`rel` 为 `i32`；特殊 `kind` 为 `u8`。

| opcode（十进制） | 助记符 | 操作数顺序 | 长度 | 操作 |
|---:|---|---|---|---|
| 1 | `LOAD_CONST` | dst, k | 5 | materialize 当前函数引用的常量 |
| 2 | `LOAD_GLOBAL` | dst, global | 5 | 读取全局槽位 |
| 3 | `STORE_GLOBAL` | global, src | 5 | 更新全局槽位 |
| 4 | `MOV` | dst, src | 5 | 复制引用 |
| 5 | `ADD_I` | dst, lhs, rhs | 7 | Int 加法 |
| 6 | `SUB_I` | dst, lhs, rhs | 7 | Int 减法 |
| 7 | `MUL_I` | dst, lhs, rhs | 7 | Int 乘法 |
| 8 | `DIV_I` | dst, lhs, rhs | 7 | Int 除法 |
| 9 | `CMP` | kind:u8, dst, lhs, rhs | 8 | 比较，写 Bool |
| 11 | `JMP` | rel:i32 | 5 | 相对跳转 |
| 12 | `JMP_IF_FALSE` | cond, rel:i32 | 7 | 条件为假时跳转 |
| 13 | `CALL` | dst, callee, n, args:u16[n] | 7 + 2n | 调用可调用对象 |
| 14 | `RETURN` | src | 3 | 返回结果 |
| 15 | `PRINT` | src | 3 | 输出值的字符串表示及换行 |
| 16 | `LOAD_TRUE` | dst | 3 | 写 true |
| 17 | `LOAD_FALSE` | dst | 3 | 写 false |
| 18 | `LOAD_UNIT` | dst | 3 | 写 Unit |
| 19 | `ALLOC_CELL` | dst | 3 | 分配空 Cell |
| 20 | `LOAD_CELL` | dst, cell | 5 | 读取 Cell 内容 |
| 21 | `STORE_CELL` | cell, src | 5 | 更新 Cell 内容 |
| 22 | `MAKE_CLOSURE` | dst, code:u32, n, captures:u16[n] | 9 + 2n | 创建函数对象 |
| 23 | `MAKE_RECORD` | dst, type:u32, n, fields:u16[n] | 9 + 2n | 按类型布局创建 record / constructor |
| 24 | `LOAD_FIELD` | dst, object, field | 7 | 读取 record 字段；1.3 起也可读取 tuple 元素，field 是零基立即数索引 |
| 25 | `NEW_ARRAY` | dst, size, kind:u8, reserved:u8 | 7 | 按长度及默认值种类创建数组 |
| 26 | `ARRAY_GET` | dst, array, index | 7 | 按 Int 下标读取数组 |
| 27 | `ARRAY_SET` | array, index, src | 7 | 更新数组元素 |
| 28 | `MAKE_ARRAY` | dst, n, items:u16[n] | 5 + 2n | 根据列表创建数组 |
| 29 | `MOD_I` | dst, lhs, rhs | 7 | Int 取余 |
| 30 | `ADD_F` | dst, lhs, rhs | 7 | Float 加法 |
| 31 | `SUB_F` | dst, lhs, rhs | 7 | Float 减法 |
| 32 | `MUL_F` | dst, lhs, rhs | 7 | Float 乘法 |
| 33 | `DIV_F` | dst, lhs, rhs | 7 | Float 除法 |
| 35 | `ADD_D` | dst, lhs, rhs | 7 | Double 加法 |
| 36 | `SUB_D` | dst, lhs, rhs | 7 | Double 减法 |
| 37 | `MUL_D` | dst, lhs, rhs | 7 | Double 乘法 |
| 38 | `DIV_D` | dst, lhs, rhs | 7 | Double 除法 |
| 40 | `ADD_S` | dst, lhs, rhs | 7 | String 连接 |
| 41 | `FORMAT_STRING` | dst, format, args | 7 | String 与 Tuple 的百分号格式化 |
| 42 | `CVT_INT` | dst, src | 5 | 显式数值转换为 Int |
| 43 | `CVT_FLOAT` | dst, src | 5 | 显式数值转换为 Float |
| 44 | `CVT_DOUBLE` | dst, src | 5 | 显式数值转换为 Double |
| 45 | `MAKE_TUPLE` | dst, n, items:u16[n] | 5 + 2n | 根据列表创建 tuple |
| 46 | `ADD_ANY` | dst, lhs, rhs | 7 | 按相同运行时类型执行加法 |
| 47 | `STORE_FIELD` | record, field, src | 7 | 更新字段 |
| 48 | `MUL_ANY` | dst, lhs, rhs | 7 | 按相同运行时类型执行乘法 |
| 49 | `LOAD_TYPE_ID` | dst, record | 5 | 将 record 的 type_id 写为 Int |
| 128 | `TEST_TYPE` | dst:u16, src:u16, kind:u8, layout:u32 | 10 | MLBC 1.7；检查值种类/名义布局身份，结果为 Bool |
| 129 | `FAIL` | message_sid:u32 | 5 | MLBC 1.8；抛出消息对应的 VM 错误，无寄存器定义 |
| 50 | `BIND_METHOD` | dst, recv, sid:u32, key:u32 | 13 | 查找并绑定方法 |
| 51 | `BIT_AND_I` | dst, lhs, rhs | 7 | Int 位与 |
| 52 | `BIT_OR_I` | dst, lhs, rhs | 7 | Int 位或 |
| 53 | `BIT_XOR_I` | dst, lhs, rhs | 7 | Int 位异或 |
| 54 | `SHL_I` | dst, lhs, rhs | 7 | Int 左移 |
| 55 | `SHR_I` | dst, lhs, rhs | 7 | Int 右移 |
| 56 | `BIT_NOT_I` | dst, src | 5 | Int 位取反 |

编号 0、10、34、39 未分配。未知 opcode 不属于良构指令流，不能跳过后继续执行；当前 VM 的实际缺口见第 11 节。

## 8. 指令语义细则

### 8.1 运算、转换与数值边界

`*_I` 只接受 Int；`*_F` 只接受 Float；`*_D` 只接受 Double。混合类型不发生隐式转换。

- `DIV_I` 在结果可表示时向零截断；`MOD_I` 使用对应的 C++ 整数余数规则。除数为 0 分别报 Division / Modulo by zero。
- `DIV_F` 和 `DIV_D` 也显式拒绝正零或负零除数，并非完整采用 IEEE 浮点除零产生 Inf / NaN 的规则。
- `SHL_I` / `SHR_I` 的位数必须在 `[0, 63]`，否则报错；右操作数不会自动按 64 取模。
- `ADD_S` 只连接两个 String。`ADD_ANY` 支持两个相同种类的 Int、Float、Double 或 String；`MUL_ANY` 支持两个相同种类的 Int、Float 或 Double。它们不执行源码层自定义运算符查找。
- `CVT_*` 只接受 Int、Float 或 Double；相同类型转换可以直接返回原引用。有限、可表示范围内的浮点转 Int 向零截断。

当前实现直接使用 C++ 有符号整数算术和移位，**没有规定整数溢出的跨平台结果**。`INT64_MIN / -1`、对应取余、负数左移、左移溢出、负数右移，以及 NaN / Inf / 越界浮点转 Int 等边界不能据此承诺 wraparound 或一致 trap。稳定版本必须另行决定并实现这些语义。

### 8.2 CMP

`kind` 编号：1 = LT，2 = LE，3 = GT，4 = GE，5 = EQ，6 = NE。其他值执行时报错。

有序比较要求两侧都是相同种类的 Int、Float 或 Double。浮点比较使用宿主浮点比较，包括 NaN 的比较行为。

EQ / NE 的当前规则是：

- 同种类标量按数值或字节串内容比较；所有 Unit 相等。
- 不同运行时种类不相等，例如 Int 与 Double 不进行数值提升。
- Cell、Array、Tuple、Record、Function、Type 和原生可调用对象按引用身份比较，不递归比较内容。
- 两个空引用相等；空引用与非空引用不相等。这是实现行为，不增加源码 null 特性。

### 8.3 控制流

`rel` 相对于**完整指令之后**的 pc：

```text
target = instruction_start + instruction_length + sign_extend(rel)
```

例如 `JMP` 起点为 10、长度为 5、位移为 -15，则目标为 0。不是相对于 opcode 起点，也不是相对于位移字段起点。

良构跳转必须落在本函数的指令起点；所有可达路径通过 `RETURN` 返回。当前 VM 只检查目标在 `[0, inst_bytes]` 内，没有验证指令边界。若 pc 到达指令流末端，当前实现直接结束整个 `execute` 并返回 Unit，即使当前帧不是入口帧；不要用越界结束或落空代替函数返回。

`JMP_IF_FALSE` 使用运行时 truthiness：空引用、Unit 和 Bool false 为假，其余值为真，**Int 0 也为真**。当前前端的条件类型检查更严格；源码中的 Bool 约束并非 opcode 的完整行为。

### 8.4 对象、数组与输出

`MAKE_RECORD` 的字段数必须和类型表一致。字段读取和写入使用字段位置，不使用 sid。`STORE_FIELD` 不检查源码字段的可变性；该限制由前端实施。

`NEW_ARRAY` 的 size 寄存器必须是非负 Int。`reserved` 当前写 0。默认值 kind：

| kind | 默认元素 |
|---:|---|
| 1 | Int 0 |
| 2 | Bool false |
| 3 | String 空串 |
| 4 | Unit |
| 5 | 空数组；每个元素分别创建 |
| 6 | Float 0.0 |
| 7 | Double 0.0 |

`ARRAY_GET` / `ARRAY_SET` 的 index 是装有 Int 的寄存器，不是立即数字段索引。下标必须满足 `0 <= index < length`。`MAKE_ARRAY` / `MAKE_TUPLE` 按列表顺序保存元素引用，不检查元素静态类型一致性。

`FORMAT_STRING` 要求 format 为 String、args 为 Tuple。支持 `%d`（Int）、`%s`（运行时对象显示）和 `%%`（不消耗参数）；占位符与 tuple 参数必须恰好匹配。其他格式说明符或孤立的 `%` 报错。

`PRINT` 调用当前运行时的 `object_to_string` 并写出换行。复杂对象显示和浮点打印精度尚未定义为跨运行时的稳定序列化格式。

## 9. 错误模型与良构性

当前错误从 C++ `LoadError`、`VmError` 或原生扩展错误向宿主传播，没有字节码层的 try/catch、异常处理表或稳定错误码。

标准命令行 `mulang-vm FILE` 成功时返回进程状态 0，并在 stderr 输出 `Program result: ...`；捕获到异常时在 stderr 输出诊断并返回 2。该进程包装行为不属于 `RETURN` 的值语义。

良构生产者应满足：

1. 字段可编码；所有范围、长度、偏移运算不溢出；引用的数据在正确的 section 中。
2. 字符串、常量、全局与原生引用索引有效，代码与类型标识存在且唯一。
3. 每条指令都完整解码，opcode、tag、kind 均有效，变长列表长度匹配。
4. 寄存器有效，在读取前初始化；参数与捕获能放进 callee frame。
5. 闭包捕获数、调用参数数、record 字段数与目标定义一致。
6. 跳转落在指令边界，函数路径显式返回。
7. 运行时操作数类别满足指令要求；Cell / array / record 的更新遵守前端语言规则。

这些是文档对有效程序的要求。当前 reader 不保证拒绝所有违反要求的输入，不能将其视为已完成的沙箱验证器。

## 10. 编码示例

### 10.1 打印整数

等价源码：

```text
print(42);
```

一个合法入口代码对象可以使用 2 个寄存器，`param_count = capture_count = 0`，其 `const_refs = [0]`，全局常量 0 为 Int64 42。

| pc | 指令 | 十六进制字节 |
|---:|---|---|
| 0 | `LOAD_CONST r0, k0` | `01 00 00 00 00` |
| 5 | `PRINT r0` | `0f 00 00` |
| 8 | `LOAD_UNIT r1` | `12 01 00` |
| 11 | `RETURN r1` | `0e 01 00` |

指令流长度为 14 字节。下面给出这份最小镜像的完整布局，便于独立实现 writer 和 reader；它不是对现有 lowering 寄存器分配方式的要求。

| 文件范围 | 内容 |
|---|---|
| `[0, 44)` | 文件头：版本 1.0，5 个 section，目录偏移 44，池偏移 144，池长度 37，文件长度 304 |
| `[44, 144)` | 5 个目录项：StringPool、Const、Code、Global、Entry |
| `[144, 181)` | 字符串池：sid 0 = `<main>`，sid 1 = `<entry>`；2 个条目，13 字节字符串数据 |
| `[181, 184)` | 零 padding |
| `[184, 204)` | ConstSection：数量 1；tag 5，payload_len 8，i64 42 |
| `[204, 208)` | 零 padding |
| `[208, 286)` | CodeSection：数量 1；56 字节代码头；4 字节常量引用；14 字节指令流 |
| `[286, 288)` | 零 padding |
| `[288, 292)` | GlobalSection：数量 0 |
| `[292, 296)` | 零 padding |
| `[296, 304)` | EntrySection：entry_code_id 0，module_name_sid 0 |

本示例的代码对象 `code_id = 0`，`name_sid = qualname_sid = 1`，`flags = 1`，`register_count = 2`，`const_ref_count = 1`，`inst_bytes = 14`，`const_ref_off = 268`，`inst_off = 272`。未列出的头字段写 0。所有目录项的 `flags = 1`、`align = 8`；count 依次为 2、1、1、0、1。文件头的 flags、reserved 和 checksum 写 0。

### 10.2 共享捕获

下列伪汇编只表示代码对象和寄存器约定；`k0` 对应 Int64 1：

```text
entry:                       # P=0, C=0
  ALLOC_CELL   r0
  LOAD_CONST   r1, k0
  STORE_CELL   r0, r1
  MAKE_CLOSURE r2, code=1, [r0]
  CALL         r3, r2, []
  PRINT        r3
  LOAD_UNIT    r4
  RETURN       r4

code 1:                      # P=0, C=1，因此捕获位于 r0
  LOAD_CELL    r1, r0
  LOAD_CONST   r2, k0
  ADD_I        r3, r1, r2
  STORE_CELL   r0, r3
  RETURN       r3
```

这次调用输出 2；再次调用同一闭包输出 3。`MAKE_CLOSURE` 捕获的是共享 Cell 引用，而不是 Cell 内容的快照。

## 11. 当前实现限制与稳定化前待决项

本节记录快照中的事实，并不暗示本文已经修改了运行时。

| 项目 | 当前实现 | 稳定化需要决定或补齐 |
|---|---|---|
| 版本 | 默认写 1.0，Tensor 构造至少 1.1、自动微分至少 1.2、tuple 投影 1.3；loader 接受 1.0–1.3 | 新能力继续显式提升版本 |
| flags / checksum | 大多未解释，checksum 写 0 | feature 协商和校验算法；不能提前承诺 |
| 解码可移植性 | 部分字段直接读取宿主 C++ POD | 逐字段解码及布局测试 |
| section 验证 | 检查部分文件范围；未完整检查 section 内边界、重叠、重复、数量一致性 | 统一 verifier |
| 指令验证 | 执行时检查许多索引和种类 | 加载时解码、控制流与初始化验证 |
| 反汇编覆盖 | 曾缺少 ADD_S、FORMAT_STRING、CVT_INT、CVT_FLOAT、CVT_DOUBLE、MAKE_TUPLE、ADD_ANY、STORE_FIELD、MUL_ANY 解码 | 已补齐，并支持 AUTODIFF；未知 opcode 明确报错 |
| 未知 opcode | VM switch 没有统一 default 拒绝；反汇编器有自己的处理 | 执行前明确拒绝，不能依赖当前推进 pc 的行为 |
| ID 与帧布局 | 重复 ID 和 `P+C > register_count` 未完整验证 | 唯一性和帧约束检查 |
| 数值语义 | 部分边界直接落到 C++ 未定义 / 实现相关行为 | 明确溢出、移位、转换规则并测试 |
| 函数落空 | pc 到末端会直接结束整个 VM execute | 要求显式返回或定义独立 fallthrough 语义 |
| 类型与只读限制 | 前端检查，镜像没有完整类型或字段只读元数据 | 明确字节码的信任边界 |
| GC / debug 元数据 | 偏移字段预留，未读写具体内容 | 定义可选元数据协议，避免绑定 GC 实现 |
| 分离编译 | C++ 预编译依赖闭包保存类型/接口/代码，追加入口后合成一个镜像 | 多个独立库的 ID 重定位与稳定编译元数据 ABI |
| AOT / JIT / GPU | 无相应执行协议 | 使用专门 IR / 后端并保持通用运行语义 |

后续若发布稳定版本，建议承诺“新版 reader 读取其声明支持的旧版镜像”，而不是要求旧 reader 运行所有新版指令。改变现有 opcode 的含义、字段布局或可观察语义应作为显式不兼容变更；新增必需能力也必须能被旧 reader 明确拒绝。

## 12. 核对与工具

使用 C++ 编译器生成镜像：

```bash
cmake -S vm -B build/vm -DMULANG_VM_ENABLE_SDL=OFF
cmake --build build/vm -j 4
bin/mlc --write-bytecode /tmp/example.mlgb examples/closure.ms
```

可在独立构建目录构建 loader、反汇编器和 VM：

```bash
cmake -S vm -B /tmp/mulang-vm-spec-build \
  -DMULANG_VM_ENABLE_SDL=OFF
cmake --build /tmp/mulang-vm-spec-build --target mulang-vm bcdump
/tmp/mulang-vm-spec-build/bcdump --raw /tmp/example.mlgb
/tmp/mulang-vm-spec-build/mulang-vm /tmp/example.mlgb
```

核对重点包括：文件头偏移、函数局部常量索引、全部 opcode 与长度、相对于指令末端的分支、参数先于捕获的帧布局，以及共享 Cell 的可观察更新。

当前 `bcdump` 的指令覆盖限制见第 11 节。查看涉及这些指令的镜像时，不能只根据其退出状态判断编码正确。

### Tensor 指令扩展（1.1）

opcode 62 为 `NEW_TENSOR`，指令字节后是六个小端 u16：dst、dtype_reg、shape_reg、expected_shape_reg、input_reg、mode，总长 13 字节。dtype_reg 是 std.tensor 的具体 DType case 单例；两个 shape 寄存器都是 Array[Int]，静态描述中的 -1 表示动态维度。mode 为 0=zeros、1=ones、2=full、3=from_array、4=reshape、5=assert_shape。VM 核对 rank、固定维度及构造约束后建立 Tensor 或 view。get/set 等方法继续走 BIND_METHOD 与 CALL。完整语义见 [Tensor 设计](design/tensor.md)。

### 自动微分运行时指令（MLBC 1.2）

opcode 63 为 `AUTODIFF dst, mode, first, second`，指令字节之后为四个小端 u16，总长 9 字节。mode 为 0=record、1=watch、2=backward、3=backward_with、4=grad、5=has_grad、6=close、7=stop_gradient。单参数操作忽略 second；record 的 first 是回调寄存器，VM 在同一任务和调用栈建立记录作用域及返回续接。指令按 `std.autodiff` 的完整原生声明身份生成，dtype/shape 仍由泛型声明统一检查，不以 opcode 推断类型。生命周期及 GC 契约见 [自动微分](design/autodiff.md)。旧指令编码保持不变，当前 loader 接受 MLBC 1.0–1.3。

### Tuple 字段投影（MLBC 1.3）

`LOAD_FIELD dst, object, field` 保持原来的 7 字节编码，并允许 object 为 Tuple。此时 field 是 tuple 元素的零基立即数索引，越界产生 VM 错误；读取不分配新对象。record 的字段读取行为不变，`STORE_FIELD` 仍只适用于 record。C++ 编译器用此扩展实现 tuple val 解构和 tuple 模式，并将镜像的 minor_version 设为 3，避免旧 VM 接受后才遇到不支持的对象种类。

公共类型标签 `Self` 为 trait 签名专用名义标记，其 declaration 指向所属 trait；它与显式 trait 类型不同。导入器将其恢复为 `Self` 注解，保持对象安全检查；它不得标为具体的执行寄存器类型。

2026-11-17 checker/codegen 契约批次不改变公共 schema 6 和私有 checker v8。当前检查会话显式输出声明/表达式类型、调用/成员/迭代及转换操作记录，生成器删除 AST 类型补算并在生成前拒绝缺失或矛盾记录。操作记录在检查时重建，不增设旧记录读取分支。自动缓存 key 更新为 `mulang-cpp-cache-v10-checked-codegen`。这不等于公共字节码返回/Cell/join 的全部语义验证已完成。

2026-11-17 checker 函数身份审计：私有 checkpoint 更新为 `mulang-cpp-checker-v9-return-identity`，自动缓存 key 更新为 `mulang-cpp-cache-v11-return-identity`。活动函数快照不再从同名词法绑定查找，旧 checkpoint/cache 的返回类型事实要求重建。公共 schema 6 不变；本批不增加字节码 verifier 功能。

2026-11-17 公共二进制链接批次：当前公共 schema 7 在 TypeSymbols 末尾增加 LinkUnit 归属表；schema 1–6 明确拒绝并要求重建 MLGB，MLBC 容器版本不变。跨库链接直接搬迁指令、常量/字符串、extern、global 初值、运行时布局/方法表及类型记录，只新建初始化调度器，不使用 CompilerSection/module IR 重编译库函数。相同模块/摘要去重，不同摘要、矛盾声明契约、非法归属或索引溢出明确失败。方法表保留 trait 限定派发，多个 trait 同名裸别名按已有歧义规则移除；字符串常量不做名称改写。源码要求 import 位于模块正文之前，初始化遵循既有模块顺序。

当前 checker checkpoint 仍为 v9，自动 cache 升为 `mulang-cpp-cache-v12-binary-link`。经公共声明导入生成的库保持公共产物，不伪造缺少导入函数正文的私有 checker 快照；需正文的特化模板归 P0-05b。本批只增加新链接记录的结构/引用校验，不扩展独立指令语义 verifier。

### CoreTemplateSection（C++ compiler）

可选 kind 15，count=1，保存 `mulang-core-templates-v3`、载荷摘要和符号 Core 模板。每个模板包含 owner DeclId、Core 操作图、类型 recipe、词法绑定结构、外部声明引用和源码范围；声明图链接时同步重定位。普通 VM 执行可忽略内容；编译器在公共声明导入后验证并供后续实例化使用，不依赖 CompilerSection 或源文件。未知版本、摘要错误、重复 owner、非法边或未解析声明拒绝并要求重建；无历史模板版本兼容。它不改变容器版本或公共类型 schema。详见 [Core IR](design/core_ir.md)。

Core 模板 v2 的限定 Member 通过 declaration 引用定义处 trait、text 保存成员名，声明图重定位后用于 bounds 函数特化；旧 v1 要求重建。此变更不增加隐藏字典参数或改变公共 MLBC/schema。

Schema 8 保持原字段编码，新增声明参数种类 EnumParameter 与静态节点 EnumDomain/EnumValue/EnumSet/ConstExpr；这些常量信息只允许于泛型参数、bound 及 dtype/const 实参槽，不是可执行值类型。ConstExpr 保存二元操作及绑定参数，具体实例中折叠。旧 schema 要求重建。
