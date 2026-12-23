# MuLang Bytecode File Format

本文档定义 MuLang bytecode 的文件格式，也就是磁盘上的 `.mlgb` 镜像应如何组织。

它回答的问题是：

- 文件头怎么设计
- 各个 section 怎么排布
- `CodeObject`、`ClassDefinition`、`ConstValue` 应包含哪些字段
- 各 section 之间如何通过 index / offset 相互引用

本文档描述的是推荐的第一版 on-disk format，服务于未来的 C++ VM 与 OCaml lowering。它与 [bytecode_reg.md](/home/mtuser/hinusDocs/inner_repo/mulang/doc/bytecode_reg.md) 侧重执行模型不同，这里只关注“文件里怎么存”。

## 设计目标

- 文件格式稳定、易解析
- 与执行时对象模型解耦
- 支持版本演进
- 支持 section 跳过与延迟加载
- 支持 debug 信息可选存在
- 支持未来增加新类型、新 opcode、新 metadata，而不破坏旧 reader

一句话概括：

- 磁盘格式用 section-based image
- VM 加载后再把 section 解码成运行时表

## 基本原则

### 1. 统一使用 little-endian

所有多字节整数和浮点数都按 little-endian 存储。

原因：

- 与主流桌面和服务器平台一致
- C++ loader 更简单
- 避免额外字节序分支

### 2. 文件只保存索引与原始数据，不保存进程内指针

bytecode 文件里不应出现：

- 内存地址
- vtable 指针
- 运行时对象句柄

只允许出现：

- index
- section offset
- 长度
- tag

### 3. 文件格式与运行时 heap object 分离

比如：

- 文件里有 `ConstValue`
- 运行时可能把它 materialize 成 VM object

又比如：

- 文件里有 `ClassDefinition`
- 运行时可能把它加载成 `TypeInfo`

不要把磁盘结构强行设计成运行时结构的内存镜像。

### 4. section 可以独立读取

loader 应能做到：

- 先读 header
- 再读 section table
- 按需加载 `const` / `code` / `type` / `debug`

这对未来做：

- lazy load
- mmap
- inspect tool
- dump tool

都更有利。

## 建议文件扩展名

建议使用：

```text
.mlgb
```

含义：

- MuLang ByteCode

## 顶层结构

建议文件结构如下：

```text
+-------------------+
| FileHeader        |
+-------------------+
| SectionTable[]    |
+-------------------+
| StringPool        |
+-------------------+
| ConstSection      |
+-------------------+
| TypeSection       |
+-------------------+
| CodeSection       |
+-------------------+
| GlobalSection     |
+-------------------+
| EntrySection      |
+-------------------+
| DebugSection?     |
+-------------------+
```

其中：

- `FileHeader` 固定大小
- `SectionTable` 固定项数组
- 各 section 按 offset 定位
- 某些 section 可选

## 文件头

建议定义：

```text
FileHeader
  magic             : u32
  major_version     : u16
  minor_version     : u16
  format_flags      : u32
  section_count     : u16
  reserved0         : u16
  string_pool_off   : u32
  string_pool_size  : u32
  section_table_off : u32
  file_size         : u64
  checksum          : u64
```

### 字段说明

#### `magic`

建议值：

```text
'M' 'L' 'B' 'C'
```

即：

```text
0x43424c4d
```

也可以按 reader 实现选择另一种字节序常量，只要文档和实现一致。

#### `major_version` / `minor_version`

当前 C++ 编译器/VM 支持 MLBC 1.4。1.4 为结构化启动与资源操作新增指令 118–126：SPAWN_RESULT、SPAWN_WITH_RESULT、SPAWN_SHARED_RESULT、RESOURCE_OWN、RESOURCE_SHARE、RESOURCE_MOVE、RESOURCE_GET、RESOURCE_CLOSE、TASK_RELEASE。前三条沿用 SPAWN / SPAWN_WITH 的寄存器布局，其余使用 `dst:u16, value:u16`。新功能字节码必须标记 minor >= 4，使旧 VM 明确拒绝不支持的版本。

建议规则：

- `major` 变化表示不兼容变更
- `minor` 变化表示兼容新增

#### `format_flags`

建议预留位：

- bit 0: debug section present
- bit 1: file compressed
- bit 2: file signed
- bit 3: checksum valid

第一版通常只需要 bit 0 和 bit 3。

#### `section_count`

section 数量。

#### `string_pool_off` / `string_pool_size`

字符串池的位置和大小。

#### `section_table_off`

section table 起始位置。

#### `file_size`

完整文件大小，便于完整性检查。

#### `checksum`

建议第一版先用：

- `xxhash64` 或 `crc64`

不要求是安全签名，只用于损坏检测。

## Section Table

建议每个 section table entry 定义为：

```text
SectionEntry
  kind        : u16
  flags       : u16
  offset      : u32
  size        : u32
  count       : u32
  align       : u32
```

### `kind` 建议枚举

- `1 = StringPool`
- `2 = ConstSection`
- `3 = TypeSection`
- `4 = CodeSection`
- `5 = GlobalSection`
- `6 = EntrySection`
- `7 = DebugSection`
- `8 = ResourceSection`

`ResourceSection` 不是第一版必须，但为未来堆外静态资源预留。

### `flags`

建议预留：

- bit 0: required
- bit 1: compressed
- bit 2: mmap-friendly

## String Pool

建议所有名字字符串统一进入字符串池，其他 section 只保存 `StringId`。

### 好处

- 去重
- 减小文件体积
- 方便 debug / symbol dump

### 建议表示

字符串池本身由两部分组成：

```text
StringPoolHeader
  string_count : u32
  bytes_size   : u32

StringEntry[string_count]
  offset       : u32
  length       : u32

StringBytes[bytes_size]
```

其中：

- `offset` 是相对于 `StringBytes` 起点的偏移
- 字符串不强制 `\0` 结尾

### `StringId`

建议定义为 `u32`，按 `StringEntry` 下标索引。

## Const Section

Const Section 保存：

- 编译期可直接序列化的值
- 名字引用
- 类型引用中的常量参数
- 可能被多个函数共享的字面量

不建议在 const section 中直接放：

- closure
- record instance
- variant instance

这些更适合在运行时构造。

### 顶层结构

```text
ConstSectionHeader
  const_count : u32

ConstValue[const_count]
```

## ConstValue

建议 `ConstValue` 使用 tagged record 编码：

```text
ConstValue
  tag         : u8
  flags       : u8
  reserved0   : u16
  payload_len : u32
  payload     : bytes[payload_len]
```

### 为什么用 `payload_len`

因为：

- loader 可以跳过未知 tag
- 以后加新常量类型更容易
- 不需要把所有常量变体塞成同一个固定大小 struct

### `tag` 建议枚举

- `1 = Nil`
- `2 = Unit`
- `3 = Bool`
- `4 = Int32`
- `5 = Int64`
- `6 = Float32`
- `7 = Float64`
- `8 = String`
- `9 = Symbol`
- `10 = TypeRef`
- `11 = Bytes`

第一版最常用的是：

- `Unit`
- `Bool`
- `Int64`
- `Float32`
- `Float64`
- `String`

### 各常量 payload 建议

#### `Bool`

```text
BoolPayload
  value : u8
```

#### `Int32`

```text
i32
```

#### `Int64`

```text
i64
```

#### `Float32`

```text
f32
```

#### `Float64`

```text
f64
```

#### `String`

```text
StringPayload
  string_id : u32
```

#### `Symbol`

与 `String` 类似，但语义上用于名字而非普通字符串字面量：

```text
SymbolPayload
  string_id : u32
```

#### `TypeRef`

```text
TypeRefPayload
  type_id : u32
```

#### `Bytes`

这类常量可用于小体积嵌入式 blob，不适合大模型权重：

```text
BytesPayload
  size : u32
  raw  : u8[size]
```

如果将来支持大静态二进制资源，更建议单独放进 `ResourceSection`。

## Type Section

Type Section 保存运行时需要的名义类型元数据。

为了兼容你前面提到的“Class Definition”这个概念，这里建议把所有可实例化的 nominal type 都统一存成：

- `ClassDefinition`

即使源语言里是：

- record
- variant
- builtin container

也可以在 bytecode format 层统一称为 class definition。

## TypeSection 顶层结构

```text
TypeSectionHeader
  class_count       : u32
  method_slot_count : u32

ClassDefinition[class_count]
```

## ClassDefinition

建议定义：

```text
ClassDefinition
  class_id             : u32
  name_sid             : u32
  kind                 : u16
  flags                : u16
  field_count          : u16
  method_count         : u16
  ctor_count           : u16
  reserved0            : u16
  field_list_off       : u32
  method_list_off      : u32
  ctor_list_off        : u32
  extra_off            : u32
```

### `kind` 建议枚举

- `1 = BuiltinScalar`
- `2 = BuiltinContainer`
- `3 = Record`
- `4 = Variant`
- `5 = TraitObjectShape`

第一版至少需要：

- `Record`
- `Variant`

### `flags`

建议预留：

- bit 0: instantiable
- bit 1: has_mutable_fields
- bit 2: has_methods
- bit 3: builtin

## FieldDefinition

```text
FieldDefinition
  name_sid          : u32
  type_id           : u32
  flags             : u16
  slot_index        : u16
  default_const_id  : u32
```

### `flags`

- bit 0: mutable
- bit 1: has_default

### `slot_index`

运行时字段槽位索引。

## MethodDefinition

```text
MethodDefinition
  name_sid          : u32
  slot_index        : u16
  flags             : u16
  code_id           : u32
```

这里的 `slot_index` 用于动态派发。

## ConstructorDefinition

对 variant 来说需要构造器表：

```text
ConstructorDefinition
  name_sid          : u32
  tag               : u16
  field_count       : u16
  field_list_off    : u32
```

对 record 来说通常不需要单独 ctor 表；如果未来支持多个构造入口，也可统一使用。

## Code Section

Code Section 保存所有 `CodeObject`。

建议：

- 顶层入口也表示为一个 `CodeObject`
- 普通函数、方法、lambda 都各自对应一个 `CodeObject`

### 顶层结构

```text
CodeSectionHeader
  code_count : u32

CodeObject[code_count]
```

## CodeObject

建议定义：

```text
CodeObject
  code_id             : u32
  name_sid            : u32
  qualname_sid        : u32
  flags               : u32
  register_count      : u16
  param_count         : u16
  capture_count       : u16
  local_count         : u16
  max_call_args       : u16
  reserved0           : u16
  const_ref_count     : u32
  inst_bytes          : u32
  const_ref_off       : u32
  capture_desc_off    : u32
  gc_map_off          : u32
  debug_map_off       : u32
  inst_off            : u32
```

### 字段说明

#### `flags`

建议预留：

- bit 0: is_entry
- bit 1: is_lambda
- bit 2: is_method
- bit 3: can_partial_apply
- bit 4: has_gc_map
- bit 5: has_debug_map

#### `register_count`

该函数 frame 需要的寄存器数。

#### `param_count`

完整应用所需参数数。

#### `capture_count`

闭包捕获数。

#### `local_count`

词法绑定槽位数。

#### `const_ref_count`

该 `CodeObject` 引用的常量数。可以做局部常量表，以减少 opcode immediate 宽度。

#### `inst_bytes`

指令流长度，以字节计。

## ConstRef Table

建议每个 `CodeObject` 自带局部常量引用表：

```text
CodeConstRef[const_ref_count]
  const_id : u32
```

这样 opcode 可只引用：

- `local_const_index`

而不必直接引用全局常量池。

## Capture Descriptor

闭包捕获描述建议单独存放：

```text
CaptureDesc[capture_count]
  source_kind : u8
  flags       : u8
  reserved0   : u16
  source_idx  : u32
```

### `source_kind`

- `1 = LocalCell`
- `2 = UpvalueCell`
- `3 = GlobalCell`

这使 `MAKE_CLOSURE` 不必内嵌很长的 capture metadata。

## Instruction Stream

指令流建议存为原始 bytes，具体编码由 opcode 规范决定。

第一版建议：

- opcode 为 `u8`
- 常用寄存器编号为 `u16`
- index / offset 为 `u32`

原因：

- `u8 opcode` 足够
- `u16 register` 给函数内寄存器数留足空间
- `u32` 对 section index 和 code offset 足够稳定

当前 VM 的 opcode 编号分区如下，编译器编码与 VM / 反汇编器解码必须保持一致：

| 编号 | 用途 |
| --- | --- |
| `1–61` | 现有基础指令及任务生命周期指令 |
| `62–95` | Tensor 专用区段，保留 master 的 `NEW_TENSOR = 62` |
| `96–104` | M3 任务通道指令 |
| `105` | 临时 `SPAWN_SHARED` 共享 initial 指令 |
| `106–108` | 临时 `TASK_JOIN_RESULT` / `TASK_TRY_JOIN` / `TASK_FAIL` 指令 |
| `109–116` | 临时结构化 `TASK_SEND_RESULT` / `TASK_RECEIVE_RESULT` / `TASK_POLL_RESULT` 指令 |
| `117` | 临时 `SPAWN_WITH` / `TaskOptions` 启动指令 |

Tensor 区段内尚未使用的编号不得分配给其他指令。M3 通道指令原先的 `62–70` 编号不再使用，旧通道字节码须重新编译。`SPAWN_SHARED` 是资源 capability 落地前的过渡指令，最终由显式资源传递替代。

### 指令编码建议

寄存器机的指令格式可分几类：

```text
ABC   : opcode:u8, a:u16, b:u16, c:u16
ABx   : opcode:u8, a:u16, bx:u32
AsBx  : opcode:u8, a:u16, sbx:i32
AList : opcode:u8, a:u16, count:u16, data[count]
```

例如：

- `ADD_I rd, ra, rb` 用 `ABC`
- `LOAD_CONST rd, idx` 用 `ABx`
- `JMP target` 用 `AsBx` 或纯 `u32 offset`
- `CALL rd, callee, arg_list` 用 `AList`

## GC Map

如果文件直接带上 GC map，建议每个 `CodeObject` 附一张 pc -> live refs 位图表。

```text
GCMapHeader
  point_count : u32
  bitmap_words: u16
  reserved0   : u16

GCPoint[point_count]
  pc_offset   : u32
  bitmap_off  : u32
```

位图本体紧随其后。

第一版也可以不直接把 GC map 落盘，而在加载时从 lowering metadata 生成。但如果希望 loader 简单，建议直接序列化。

## Global Section

Global Section 保存顶层全局槽位定义。

```text
GlobalSectionHeader
  global_count : u32

GlobalDefinition[global_count]
```

## GlobalDefinition

```text
GlobalDefinition
  name_sid           : u32
  flags              : u16
  init_kind          : u16
  init_ref           : u32
```

### `flags`

- bit 0: mutable
- bit 1: exported
- bit 2: function_like

### `init_kind`

- `0 = Uninitialized`
- `1 = Const`
- `2 = CodeObject`

### `init_ref`

按 `init_kind` 解释：

- 指向 `const_id`
- 或指向 `code_id`

## Entry Section

建议单独保存入口信息，而不是只靠某个 `CodeObject.flags`。

```text
EntrySection
  entry_code_id   : u32
  module_name_sid : u32
```

这样对：

- REPL 片段
- 普通程序
- 未来多入口镜像

都更容易扩展。

## Debug Section

Debug Section 可选。

建议包含：

- source file table
- line / column map
- 可选符号名

### 顶层结构

```text
DebugSectionHeader
  file_count     : u32
  line_map_count : u32
```

### FileDefinition

```text
FileDefinition
  path_sid : u32
```

### LineMapEntry

```text
LineMapEntry
  code_id      : u32
  pc_offset    : u32
  file_id      : u32
  line         : u32
  column       : u32
```

## Resource Section

第一版可以先不实现，但建议预留。

它的目标是支持：

- 小型内嵌二进制 blob
- 静态资源描述
- 外部文件引用

例如：

```text
ResourceDefinition
  name_sid      : u32
  kind          : u16
  flags         : u16
  data_off      : u32
  data_size     : u32
```

### 为什么需要预留

未来如果 MuLang 程序需要随 bytecode 打包：

- tokenizer vocab
- 小模型参数片段
- kernel metadata

单独 section 会比塞进 const pool 更稳。

但大型模型权重仍不建议直接内嵌进 `.mlgb`。

## 索引类型约定

建议统一：

- `StringId = u32`
- `ConstId = u32`
- `ClassId = u32`
- `CodeId = u32`
- `GlobalId = u32`

并约定：

- `0xffffffff` 表示 invalid / none

这样 loader 逻辑更统一。

## 对齐约定

建议：

- `FileHeader` 按 8 字节对齐
- 每个 section 起始按 8 字节对齐
- section 内部结构按自然对齐或 4 字节对齐

对齐带来的好处：

- loader 更容易直接 `memcpy`
- mmap 时访问更整齐

## 最小文件示例

假设程序：

```mulang
def add(a : Int, b : Int) : Int {
    return a + b;
}

print(add(1, 2));
```

概念上文件至少会包含：

- `StringPool`
  - `"add"`
  - `"<entry>"`
- `ConstSection`
  - `1`
  - `2`
- `TypeSection`
  - builtin scalar / builtin print 所需的最小元数据，视实现而定
- `CodeSection`
  - `CodeObject(add)`
  - `CodeObject(entry)`
- `GlobalSection`
  - `add`
- `EntrySection`
  - `entry_code_id = entry`

## Loader 建议流程

建议 loader 按以下顺序：

1. 读 `FileHeader`
2. 校验 `magic` / `version` / `checksum`
3. 读 `SectionTable`
4. 读 `StringPool`
5. 读 `ConstSection`
6. 读 `TypeSection`
7. 读 `CodeSection`
8. 读 `GlobalSection`
9. 读 `EntrySection`
10. 可选读 `DebugSection`

这样加载后的运行时表大致可形成：

- string table
- const table
- class/type info table
- code object table
- global metadata table
- entry descriptor

## 版本演进建议

为了让格式以后能扩展，建议遵守：

- 新 section 尽量通过新增 `kind` 引入
- 新字段尽量追加在结构尾部
- 未知 section 若 `required = 0`，旧 loader 可跳过
- 未知 const tag 若 `payload_len` 可读，旧 loader 可跳过但不能执行引用它的代码

## 非目标

本文档不试图定义：

- opcode 的完整语义
- VM heap object 内存布局
- GC 算法
- FFI ABI

这里只定义 bytecode 文件镜像本身。

## 总结

推荐的 MuLang bytecode 文件格式是：

- 固定文件头
- section table
- string pool
- const / type / code / global / entry / debug 等分段

核心对象是：

- `FileHeader`
- `SectionEntry`
- `ConstValue`
- `ClassDefinition`
- `CodeObject`
- `GlobalDefinition`

这种设计的优点是：

- 对 loader 友好
- 对 future extension 友好
- 与运行时对象模型解耦
- 可以同时支持寄存器机 VM、debug 信息和未来资源打包
