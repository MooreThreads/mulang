# MuLang Stack Bytecode Design

> 历史设计说明：Python 后端及其运行时现已退役；文中相关对照保留为设计背景，当前编译与执行使用 C++ VM。

本文档定义 MuLang 专用虚拟机的栈机版 bytecode 设计。目标不是把旧版 `eval.ml` 逐行翻译成 C++，而是把现有 OCaml 前端与未来 C++ VM 之间的边界、IR 结构和运行时语义先固定下来。

本文档描述的是设计目标与推荐实现，不等同于“当前已经实现”的行为。语言语义仍以现有前端与测试为准。

## 设计目标

- VM 只负责执行，不负责解析、模块加载和类型检查
- 避免在 C++ 里复制一份 `typechecker.ml`
- 支持现有语言语义：闭包、部分应用、record、variant、trait object、方法绑定、数组、控制流
- 让后续 JIT、AOT 或字节码缓存成为可能
- 首版优先支持文件执行；REPL 增量执行在设计上预留，但不作为第一阶段阻塞项

一句话概括：

- OCaml 前端负责“看懂 MuLang”
- C++ VM 负责“执行已经整理好的程序”

## 分层边界

推荐的执行流水线如下：

```text
source .ms
  -> parse
  -> module link / import resolve
  -> typecheck
  -> lower to VM IR
  -> encode bytecode image
  -> execute on C++ VM
```

### 保留在 OCaml 前端的职责

- 词法分析与语法分析
- 模块查找、`import` / `export` 解析、名字改写
- 类型检查
- type alias 展开
- 泛型函数、泛型 record、泛型 variant、trait 方法签名实例化
- named argument 重排
- `match` 的构造器名解析与 tag 决定
- 对 bytecode 所需的 layout 信息做静态整理

### 下沉到 C++ VM 的职责

- 栈帧管理
- 调用与返回
- 闭包与 upvalue
- 局部变量、全局变量、可变 cell
- 数组、tuple、record、variant 的运行时对象
- 算术与布尔运算
- 控制流跳转
- 方法绑定和 trait object 动态派发
- `print`、数值转换等内建运行时行为

### 明确不放进 VM 的能力

- 模块系统
- 名字解析
- 一般性的类型推导
- 泛型约束求解
- trait 实现合法性检查

这几点很重要。如果 VM 直接吃 AST，就会把大量前端逻辑重新搬进 C++，工程上不值得。

## Bytecode 的总体风格

第一版推荐使用“栈机 + typed-enough opcode”的设计。

### 为什么不是直接解释 AST

- AST 太贴近语法，C++ 端需要理解过多语言细节
- 旧版 `eval.ml` 混合了运行时与类型辅助逻辑，不适合直接迁移
- AST 解释器会让后续优化和缓存都变得很难做

### 为什么不是完全无类型 opcode

如果所有数值运算都统一成一条 `ADD`，运行时每次都要做动态分派。对 MuLang 当前这种静态类型很强的语言来说，没有必要。

因此推荐：

- `ADD_I`
- `ADD_F`
- `ADD_D`
- `LT_I`
- `LT_F`
- `LT_D`

也就是说：

- “程序整体”仍然是动态对象执行
- “热点的基础运算”则尽量在 lowering 阶段就选定具体 opcode

这样能明显简化 VM 实现。

## 程序镜像结构

一个 bytecode 程序镜像可以表示为：

```text
BytecodeImage
  header
  constant_pool
  type_table
  function_table
  global_table
  entry_function
```

### Header

建议包含：

- magic: `"MLBC"`
- version: `u16`
- flags: `u16`
- constant_count: `u32`
- type_count: `u32`
- function_count: `u32`
- global_count: `u32`
- entry_function: `u32`

第一版即使先只做内存内结构，也建议按“可序列化”的方式组织字段，避免以后重构。

### Constant Pool

常量池存放：

- `Int`
- `Float`
- `Double`
- `String`
- 运行时需要引用的符号名

不建议把复杂对象直接预建进常量池。数组、record、variant、closure 都应在运行时构造。

### Type Table

类型表不是为了再次做类型检查，而是为了给 VM 提供对象 layout 和动态派发信息。

建议至少包含：

- record type 定义
- variant type 定义
- constructor tag 信息
- field 顺序
- field mutability
- method slot
- trait method slot 映射

它更像是“运行时元数据表”，不是前端的完整类型系统副本。

### Function Table

每个函数条目建议包含：

- `name`
- `arity`
- `local_count`
- `temp_stack_max`
- `capture_count`
- `constants`
- `code`
- `debug spans`，可选

其中：

- `arity` 是函数完整应用需要的参数数量
- `capture_count` 是闭包需要捕获的 cell 数量
- `temp_stack_max` 用于预分配解释器求值栈

### Global Table

全局表保存顶层名字与全局槽位的映射。

建议区分两类全局：

- 值槽位
- 函数槽位

但在 VM 执行层可以统一成“全局 cell 数组”。这样顶层 `var`、`val`、顶层 `def` 都能用统一机制处理。

## 运行时值模型

第一版运行时值建议使用 tagged union。

逻辑上包含：

- `Int`
- `Float`
- `Double`
- `Bool`
- `String`
- `Unit`
- `HeapRef`

其中 `HeapRef` 指向以下堆对象：

- Array
- Tuple
- Record
- Variant
- Closure
- BoundMethod，可选

### 为什么顶层和局部变量都应走 cell

当前 MuLang 支持可变变量和闭包捕获，并且测试要求闭包能观察到被捕获变量的后续修改。

因此推荐：

- 变量槽位里放的不是“裸值”
- 而是 `Cell*`

`Cell` 逻辑上包含：

- mutability
- initialized flag
- current value

这样：

- 普通局部读取是读 cell 的值
- 赋值是改 cell 的值
- 闭包捕获时直接抓 `Cell*`

这能自然支持：

- mutable capture
- uninitialized variable check
- bound method 中 `self` 的预绑定

## 堆对象模型

### Array

数组对象：

- `element_runtime_type`
- `length`
- `elements[]`

是否保留 `element_runtime_type` 有两个用途：

- 数组赋值时做运行时一致性断言
- 打印和调试时保留更多信息

如果 lowering 已经保证数组元素类型稳定，运行时也可以只在 debug 模式保留这类信息。

### Tuple

tuple 是定长不可变对象：

- `size`
- `items[]`

### Record

record 对象建议包含：

- `type_id`
- `field_cells[]`

这里字段仍建议是 `Cell`，而不是裸值。原因是 record 字段本身有可变 / 不可变之分，且字段赋值需要原地更新。

字段顺序由 type table 决定，不再在 VM 里按名字查布局。

### Variant

variant 对象建议包含：

- `type_id`
- `tag`
- `payload[]`

如果构造器字段里允许可变字段，则 payload 也应保存为 cell；如果未来确认 variant 字段永远只读，也可以直接放值。首版为了统一实现，建议仍使用 cell 数组。

### Closure

闭包对象建议包含：

- `function_id`
- `captured_cells[]`
- `bound_arg_values[]`

这里的 `bound_arg_values` 用于支持部分应用。

推荐不要单独为“部分应用后的函数”设计另一套对象，而是让 closure 同时持有：

- 捕获的环境 cell
- 已经绑定的实参值

这样完整调用时：

- `final_args = bound_arg_values + callsite_args`

## 调用模型

调用帧建议包含：

- `closure`
- `ip`
- `locals[]`
- `operand_stack[]`

### locals 的内容

推荐 `locals[]` 存的是 `Cell*`。

这样：

- 参数槽位天然可写
- `var` / `val` 一致处理
- `LOAD_LOCAL` / `STORE_LOCAL` 的行为稳定

### 返回语义

建议所有函数都显式以 `RETURN` 结束。

对于没有显式 `return` 的 Mulang 函数，lowering 阶段自动补：

```text
PUSH_UNIT
RETURN
```

## Trait Object 与方法派发

MuLang 当前 trait object 的关键语义是：

- trait-typed 值在运行时仍然是具体 nominal value
- 不引入额外 wrapper
- 动态派发按“实际名义类型”查方法实现

因此 VM 不需要单独的 trait object object model。

推荐做法：

- record / variant 对象都带 `type_id`
- `type_table` 中保存该 nominal type 的 method table
- `BIND_METHOD` 通过对象的 `type_id` 与 method name / slot 找到目标函数

这样：

- `a.m()` 与 `var f = a.m; f()` 可以共享一套语义
- trait object 调用只是 method lookup 的另一种入口

## 指令设计

第一版建议按类别组织 opcode。

### 1. 常量与栈

- `PUSH_CONST idx`
- `PUSH_INT value`
- `PUSH_TRUE`
- `PUSH_FALSE`
- `PUSH_UNIT`
- `POP`
- `DUP`

### 2. 局部、全局、捕获变量

- `LOAD_LOCAL slot`
- `STORE_LOCAL slot`
- `LOAD_GLOBAL slot`
- `STORE_GLOBAL slot`
- `LOAD_UPVALUE slot`
- `STORE_UPVALUE slot`
- `INIT_LOCAL slot`
- `INIT_GLOBAL slot`

语义约定：

- `LOAD_*` 读取 cell 的当前值
- `STORE_*` 写回 cell
- `INIT_*` 用于把一个尚未初始化的 cell 放入当前作用域

### 3. Cell 与闭包

- `MAKE_CELL mutability`
- `MAKE_CLOSURE function_id capture_count bound_arg_count`
- `CAPTURE_LOCAL slot`
- `CAPTURE_UPVALUE slot`
- `PARTIAL_APPLY arg_count`

一种更容易实现的办法是：

- `CAPTURE_*` 不作为独立 opcode
- 而是直接把 capture 描述编码进 `MAKE_CLOSURE`

两种都可以。首版如果追求简单，实现时建议采用后者。

### 4. 调用

- `CALL arg_count`
- `RETURN`

`CALL` 的基本约定：

- callee 在栈顶下方
- 参数按从左到右压栈
- 若实参不足 `arity`，返回新的 closure
- 若实参超出 `arity`，直接报 runtime error

这样可直接对齐当前解释器的部分应用语义。

### 5. 算术与逻辑

- `ADD_I` `SUB_I` `MUL_I` `DIV_I` `MOD_I`
- `ADD_F` `SUB_F` `MUL_F` `DIV_F`
- `ADD_D` `SUB_D` `MUL_D` `DIV_D`
- `ADD_STR`
- `LT_I` `LT_F` `LT_D`
- `EQ`
- `NOT`

布尔短路不建议做成 `AND` / `OR` 指令，而由 lowering 直接展开成跳转：

```text
eval lhs
JMP_IF_FALSE label_false
eval rhs
...
```

这样 VM 更小，语义更直接。

### 6. 数值转换与内建

- `CVT_INT`
- `CVT_FLOAT`
- `CVT_DOUBLE`
- `PRINT`

当前 native evaluator 中的字符串 `%` 格式化依赖 Python 子进程，这不适合保留到 VM。

建议：

- 第一版把 `%` 的字符串格式化下沉为 VM 内建 `STR_FORMAT_PERCENT`
- 或者在前端暂时禁止该形式走 VM backend

推荐前者，因为现有测试已经覆盖这类行为。

### 7. 跳转与控制流

- `JMP target`
- `JMP_IF_TRUE target`
- `JMP_IF_FALSE target`

`if`、`while`、`for`、短路布尔都统一降到这些跳转上。

### 8. 数组与 tuple

- `NEW_ARRAY type_id`
- `ARRAY_GET`
- `ARRAY_SET`
- `ARRAY_LEN`，可选
- `MAKE_TUPLE item_count`
- `TUPLE_GET index`

`NEW_ARRAY` 约定：

- 栈顶提供长度
- 默认值由 lowering 时附带的 element type 决定

### 9. Record

- `MAKE_RECORD type_id field_count`
- `GET_FIELD field_index`
- `SET_FIELD field_index`

named argument 在 lowering 阶段已重排，因此 VM 只认字段下标，不认字段名。

### 10. Variant 与 match

- `MAKE_VARIANT type_id tag field_count`
- `GET_TAG`
- `GET_VARIANT_FIELD field_index`
- `SWITCH_TAG case_count default_target`

`match` 建议在 lowering 阶段转成：

1. 求值 scrutinee
2. 读取 tag
3. `SWITCH_TAG`
4. 各 case 内按字段顺序解包

### 11. 方法与动态派发

- `BIND_METHOD method_slot`

`BIND_METHOD` 输入：

- 栈顶是 receiver

输出：

- 一个 closure

该 closure 已经把 `self` 绑定到第一个参数，与当前 MuLang 语义保持一致。

## Bytecode 与前端 lowering 的约束

为了让 VM 足够简单，lowering 应承担更多“整理”工作。

### 1. 所有类型名都已解析

bytecode 中不应再出现源码层名字解析。

例如：

- 不再保留 `Vec3[T]`
- 而是使用具体 `type_id`

### 2. 所有字段访问都已转成索引

例如：

- `p.x` 不再携带字符串 `"x"`
- 而是 `GET_FIELD 0`

### 3. 所有方法调用都已转成 slot

例如：

- `shape.area()` 在 bytecode 中不再按字符串找 `"area"`
- 而是 `BIND_METHOD area_slot`

### 4. named argument 不进入 VM

record / variant 构造时：

- 参数顺序在 lowering 阶段已经整理成布局顺序

### 5. object-safety 检查不进入 VM

trait object 上是否允许调用某方法，必须在前端完成验证。VM 只执行已经合法的调用。

## 局部变量与 slot 分配

建议 lowering 为每个函数预先计算：

- 参数 slot
- 局部变量 slot
- 临时变量最大栈深

局部变量建议采用词法作用域复用 slot，但不要过早做复杂优化。第一版只要保证：

- 正确
- 稳定
- 易于调试

即可。

## 错误模型

VM 侧需要抛出的 runtime error 至少包括：

- 除零
- 数组越界
- 读取未初始化变量
- 给不可变变量赋值
- 给不可变字段赋值
- 调用非函数值
- 参数个数过多
- 非法的数值转换
- 非法的 trait method dispatch
- `match` 漏分支

错误信息不要求完全复制现有 OCaml evaluator，但建议保持同类错误的可辨识性。

## 调试信息

第一版即使不实现完整调试器，也建议在 bytecode 里预留 source span：

- `function_id -> source file`
- `instruction offset -> line/column`

这样未来至少可以在 runtime error 时打印更稳定的位置。

## 一个简单 lowering 示例

源码：

```mulang
def add(a : Int, b : Int) : Int {
    return a + b;
}

print(add(1, 2));
```

可降成概念上的两段代码。

函数 `add`：

```text
LOAD_LOCAL 0
LOAD_LOCAL 1
ADD_I
RETURN
```

入口函数：

```text
LOAD_GLOBAL add
PUSH_INT 1
PUSH_INT 2
CALL 2
PRINT
PUSH_UNIT
RETURN
```

## 首版实施范围

建议按以下顺序实现：

### Phase 1

- `Int` / `Bool` / `String` / `Unit`
- 局部变量与全局变量
- `if` / `while`
- 普通函数调用
- 闭包与部分应用
- `print`

### Phase 2

- Array
- Tuple
- Record
- Field access / assignment

### Phase 3

- Variant
- `match`
- Methods
- Trait object dispatch

### Phase 4

- 完善 REPL 增量执行
- 序列化 bytecode image
- 更好的 debug info

## 与当前代码库对接时的注意事项

### 1. 不要把 `Runtime_env.env` 当成 VM 前端接口

当前 REPL 和后端切换逻辑仍然依赖 `Runtime_env.env`。如果继续演进 VM backend，建议逐步引入独立的“前端会话状态”：

- 已知类型定义
- 已知函数签名
- 已知全局槽位
- 已编译的 bytecode 片段

否则 VM backend 会被迫兼容太多 OCaml evaluator 的内部表示。

### 2. `%` 字符串格式化必须重写

当前 native evaluator 通过 Python 子进程做 `%` 格式化。这对独立 VM 不可接受。

因此实现 VM 时必须二选一：

- 在 VM runtime 中原生实现 `%` 格式化
- 暂时禁止该功能进入 VM backend

第一版更合理的路线是直接在 VM 里实现它。

### 3. 模块相关语句必须在 lowering 前消失

VM 永远不应该看到：

- `SModuleDecl`
- `SImport`
- `SExport`

它只处理 link 之后的平面 program。

## 非目标

以下内容不属于第一版 bytecode 设计目标：

- JIT
- SSA 优化
- 并发执行
- 跨版本字节码兼容保证
- 可重定位动态链接

## 总结

这套设计的核心原则是：

- bytecode 必须比 AST 更接近执行
- VM 必须比旧版 `eval.ml` 更少依赖前端类型细节
- lowering 必须主动把“名字、字段、方法、类型参数”整理成索引和 slot

只要这三个约束守住，后续把 MuLang 执行迁移到 `vm/` 的 C++ 实现，工程风险会小很多。
