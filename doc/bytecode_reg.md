# MuLang Register Bytecode Design

> 历史设计说明：Python 后端及其运行时现已退役；文中相关对照保留为设计背景，当前编译与执行使用 C++ VM。

本文档定义 MuLang 专用虚拟机的虚拟寄存器版 bytecode 设计。它与 [bytecode_stack.md](/home/mtuser/hinusDocs/inner_repo/mulang/doc/bytecode_stack.md) 描述的栈机方案并列存在，供后续实现时比较取舍。

本文档关注的问题是：

- 如果 MuLang 改用虚拟寄存器 bytecode，指令、frame 和对象模型应该怎么组织
- 这种设计对闭包、部分应用、trait object 和可变变量语义有什么要求
- 它对 GC 会带来什么影响

结论先说：

- 寄存器机完全适合 MuLang
- GC 不会因此变难，通常反而更规整
- 真正增加复杂度的是 lowering、寄存器分配和 liveness 元数据

## 设计目标

- 保持与现有 MuLang 语义兼容
- 让数据流比栈机更显式
- 减少 `PUSH` / `POP` 类指令数量
- 让 future optimization 和 precise GC root map 更容易落地

一句话概括：

- 栈机把中间值隐式放在操作数栈
- 寄存器机把中间值显式放在虚拟寄存器

## 分层边界

推荐的整体流水线不变：

```text
source .ms
  -> parse
  -> module link / import resolve
  -> typecheck
  -> lower to register IR
  -> encode bytecode image
  -> execute on C++ VM
```

### 保留在 OCaml 前端的职责

- 词法分析与语法分析
- 模块系统与名字改写
- 类型检查
- 泛型与 trait 相关实例化
- named argument 重排
- 字段顺序、构造器 tag、方法 slot 的静态确定
- 寄存器版 lowering

### 下沉到 C++ VM 的职责

- register frame 执行
- 闭包、cell、heap object
- 调用与返回
- 数组、record、variant、tuple 的运行时表示
- 方法绑定与 trait object 动态派发
- GC

### 明确不下沉到 VM 的职责

- 模块解析
- 一般类型推导
- 泛型约束求解
- trait 实现合法性检查
- object safety 检查

## 总体风格

第一版推荐使用“三地址虚拟寄存器机”。

也就是说，指令风格更接近：

```text
ADD_I r3, r1, r2
LT_I  r4, r1, r2
CALL  r5, r0, [r1, r2]
```

而不是：

```text
ADD a, b
```

也不是栈机风格：

```text
LOAD a
LOAD b
ADD
STORE c
```

### 为什么推荐三地址

- 不会隐式覆盖源寄存器
- lowering 更直接
- liveness 更容易计算
- 更适合为 GC 生成 root map
- 更接近常见编译器 IR 的数据流表达

## 程序镜像结构

一个寄存器版 bytecode 程序镜像建议包含：

```text
RegisterBytecodeImage
  header
  constant_pool
  type_table
  function_table
  global_table
  entry_function
```

结构与栈机版相似，但函数元数据会更强调寄存器与 liveness。

### Header

建议包含：

- magic: `"MLRG"`
- version: `u16`
- flags: `u16`
- constant_count: `u32`
- type_count: `u32`
- function_count: `u32`
- global_count: `u32`
- entry_function: `u32`

### Constant Pool

存放：

- `Int`
- `Float`
- `Double`
- `String`
- 调试需要的名字

### Type Table

类型表仍然只承担运行时元数据职责，不做前端类型系统重建。

建议包含：

- nominal `type_id`
- record field layout
- variant constructor tag
- field mutability
- method slot
- trait method slot 到具体实现的映射信息

### Function Table

每个函数条目建议至少包含：

- `name`
- `arity`
- `register_count`
- `capture_count`
- `code`
- `reg_kinds`
- `gc_maps`
- `debug spans`

其中：

- `register_count` 是该函数 frame 需要的虚拟寄存器数量
- `reg_kinds` 描述每个寄存器的值类别
- `gc_maps` 描述在某个 `pc` 上哪些寄存器需要被 GC 扫描

### Global Table

全局表建议仍按槽位组织。

逻辑上可以统一为：

- `global_cells[]`

顶层 `var`、`val`、`def` 都通过全局槽位暴露给 VM。

## 运行时值模型

寄存器机不意味着所有寄存器都必须存同一种东西。

推荐把 VM 里的数据分成两层：

- `Value`
- `Cell`

### Value

`Value` 逻辑上包含：

- `Int`
- `Float`
- `Double`
- `Bool`
- `String`
- `Unit`
- `HeapRef`

寄存器里存的是 `Value`。

### Cell

`Cell` 用于表示：

- 可变变量
- 不可变变量
- 尚未初始化变量
- 被闭包捕获的变量
- record / variant 中需要原地更新的字段

`Cell` 建议包含：

- mutability
- initialized flag
- current value

### 为什么寄存器里不直接存 `Cell*`

推荐规则是：

- 执行计算时，寄存器存 `Value`
- 真正的绑定位置存 `Cell*`

这样可以把“求值”和“存储位置”分开。

例如：

```text
LOAD_LOCAL  r1, slot_x
LOAD_CONST  r2, 1
ADD_I       r3, r1, r2
STORE_LOCAL slot_x, r3
```

这里：

- `slot_x` 是 cell
- `r1/r2/r3` 是 value

这种分离对 MuLang 很重要，因为它同时有：

- 可变变量
- 闭包捕获
- 方法绑定
- 部分应用

## Frame 设计

每个调用帧建议包含：

- `closure`
- `ip`
- `registers[]`
- `locals[]`

其中：

- `registers[]` 存 `Value`
- `locals[]` 存 `Cell*`

### 为什么同时保留 registers 和 locals

因为这两者职责不同：

- `locals[]` 代表词法绑定位置
- `registers[]` 代表求值过程中的中间结果

如果只保留寄存器，不保留 `locals[]`，可变捕获和未初始化检查会变得很别扭。

如果只保留 `locals[]`，又会失去寄存器机显式数据流的好处。

因此对 MuLang 最稳的方案是“双层模型”：

- 绑定位置是 `Cell`
- 计算值是 `Value`

## 堆对象模型

### Array

数组对象建议包含：

- `element_runtime_type`
- `length`
- `elements[]`

数组元素建议直接存 `Value`。如果后续需要统一写屏障或更强的调试能力，也可以改成元素 cell，但第一版没必要。

### Tuple

- `size`
- `items[]`

### Record

record 对象建议包含：

- `type_id`
- `field_cells[]`

这里字段仍建议用 cell。因为 MuLang 已支持 mutable field，字段赋值必须原地更新。

### Variant

variant 对象建议包含：

- `type_id`
- `tag`
- `payload[]`

如果将来确定 variant 字段不需要可变语义，可以直接放 `Value`；首版为了统一实现，也可以做成 cell 数组。

### Closure

闭包对象建议包含：

- `function_id`
- `captured_cells[]`
- `bound_arg_values[]`

这可以同时支持：

- 普通闭包
- 部分应用

完整调用时：

- `final_args = bound_arg_values + callsite_args`

## 调用语义

建议 `CALL` 使用显式目标寄存器。

例如：

```text
CALL r5, r0, [r1, r2]
```

表示：

- `r0` 是 callee
- `r1` / `r2` 是参数
- 返回值写入 `r5`

语义约定：

- 参数数量少于 `arity` 时，返回新的 closure
- 参数数量等于 `arity` 时，进入调用
- 参数数量大于 `arity` 时，报 runtime error

这样可以直接对齐现有 partial application 语义。

## 指令格式

第一版可以统一使用变长指令，逻辑格式按类别定义。

### 1. 常量与搬运

- `MOV rd, rs`
- `LOAD_CONST rd, const_idx`
- `LOAD_INT rd, imm`
- `LOAD_TRUE rd`
- `LOAD_FALSE rd`
- `LOAD_UNIT rd`

### 2. 绑定位置访问

- `LOAD_LOCAL rd, local_slot`
- `STORE_LOCAL local_slot, rs`
- `LOAD_GLOBAL rd, global_slot`
- `STORE_GLOBAL global_slot, rs`
- `LOAD_UPVALUE rd, upvalue_slot`
- `STORE_UPVALUE upvalue_slot, rs`

语义约定：

- `LOAD_*` 从 cell 读值到寄存器
- `STORE_*` 把寄存器值写回 cell

### 3. 闭包

- `MAKE_CLOSURE rd, function_id, capture_desc_idx, bound_arg_count`
- `PARTIAL_APPLY rd, callee_reg, arg_regs[]`

一种较稳的编码方式是：

- capture 描述单独放表里
- `MAKE_CLOSURE` 只引用该描述

这样每条指令不会太长。

### 4. 调用

- `CALL rd, callee_reg, arg_regs[]`
- `RETURN rs`

### 5. 算术与逻辑

- `ADD_I rd, ra, rb`
- `SUB_I rd, ra, rb`
- `MUL_I rd, ra, rb`
- `DIV_I rd, ra, rb`
- `MOD_I rd, ra, rb`
- `ADD_F rd, ra, rb`
- `SUB_F rd, ra, rb`
- `MUL_F rd, ra, rb`
- `DIV_F rd, ra, rb`
- `ADD_D rd, ra, rb`
- `SUB_D rd, ra, rb`
- `MUL_D rd, ra, rb`
- `DIV_D rd, ra, rb`
- `ADD_STR rd, ra, rb`
- `LT_I rd, ra, rb`
- `LT_F rd, ra, rb`
- `LT_D rd, ra, rb`
- `EQ rd, ra, rb`
- `NOT rd, rs`

### 6. 跳转

- `JMP target`
- `JMP_IF_TRUE rs, target`
- `JMP_IF_FALSE rs, target`

布尔短路仍建议由 lowering 展开，不单独引入 `AND` / `OR` 指令。

### 7. 数值转换与内建

- `CVT_INT rd, rs`
- `CVT_FLOAT rd, rs`
- `CVT_DOUBLE rd, rs`
- `PRINT rs`
- `STR_FORMAT_PERCENT rd, fmt_reg, tuple_reg`

这里单独列出 `STR_FORMAT_PERCENT`，因为当前 native evaluator 依赖 Python 子进程，这个行为不应沿用到 VM。

### 8. 数组与 tuple

- `NEW_ARRAY rd, type_id, size_reg`
- `ARRAY_GET rd, array_reg, index_reg`
- `ARRAY_SET array_reg, index_reg, value_reg`
- `MAKE_TUPLE rd, item_regs[]`
- `TUPLE_GET rd, tuple_reg, index_imm`

### 9. Record

- `MAKE_RECORD rd, type_id, field_regs[]`
- `GET_FIELD rd, obj_reg, field_index`
- `SET_FIELD obj_reg, field_index, value_reg`

### 10. Variant 与 match

- `MAKE_VARIANT rd, type_id, tag, field_regs[]`
- `GET_TAG rd, obj_reg`
- `GET_VARIANT_FIELD rd, obj_reg, field_index`
- `SWITCH_TAG tag_reg, case_table_idx, default_target`

### 11. 方法绑定与派发

- `BIND_METHOD rd, recv_reg, method_slot`

输出是一个已经绑定 `self` 的 closure。

## GC 影响

这是寄存器机设计里最容易被误解的点。

结论是：

- 寄存器式 bytecode 不会让 GC 更难
- 它主要改变 root 的枚举方式
- 对 precise GC 来说，寄存器机通常比栈机更规整

### GC 真正关心的是什么

GC 关心的是：

- 当前所有 frame 里哪些位置可能持有 heap ref
- 全局槽位里哪些位置可能持有 heap ref
- closure 的 captured cells 里哪些位置持有 heap ref
- 堆对象字段里哪些位置持有 heap ref

它并不关心你的 bytecode 是栈机还是寄存器机。

### 栈机里的 root

栈机通常要扫描：

- locals
- operand stack
- globals
- captured cells

难点在于：

- operand stack 的有效深度跟 `pc` 强相关
- 每个栈槽是不是引用，也要依赖当前指令位置

### 寄存器机里的 root

寄存器机通常要扫描：

- frame 的 `registers[]`
- frame 的 `locals[]`
- globals
- captured cells

难点变成：

- 当前 `pc` 下，哪些寄存器是 live
- 这些 live 寄存器里，哪些可能持有引用

这个问题通常可以用 `gc_maps` 很规整地表示。

### 推荐的 GC 元数据

建议按 `function_id + pc` 保存一张 root map：

- live register bitset
- ref-capable register bitset
- live local bitset，可选

如果寄存器种类已经静态固定，也可以把两张位图合并成一张“必须扫描寄存器位图”。

例如：

```text
gc_map(function=12, pc=48):
  scan_regs   = 00010110
  scan_locals = 00000111
```

这样 GC 到某个 safepoint 时：

1. 找到当前 frame 的 `function_id`
2. 读取 `pc`
3. 查 `gc_map`
4. 扫描位图标记出的寄存器和 locals

### moving GC 的要求

如果未来使用 copying / compacting / generational moving GC，则：

- 寄存器中的 `HeapRef`
- locals 中 cell 里保存的 `HeapRef`
- 闭包捕获的 cell

都必须在 GC 时可更新。

寄存器机并不会增加额外困难，因为寄存器本质上也是 frame 里的一块数组。

### conservative GC 与 precise GC

如果首版想省事，也可以先做 conservative-ish root scan：

- 扫整个 `registers[]`
- 扫整个 `locals[]`

但这会有两个问题：

- 扫描成本更高
- 对 moving GC 不够友好

因此更推荐尽早设计 precise root map，即使首版实现先简单一些。

## 寄存器分配建议

这里说的“寄存器分配”不是物理寄存器分配，而是给 bytecode 里的虚拟寄存器编号。

第一版建议：

- 先按 SSA-ish 临时值生成无限寄存器
- 再做一个简单的线性扫描复用
- 不必一开始追求最小寄存器数

目标是：

- 让 lowering 容易写
- 让 debug 时可读
- 让 liveness / gc_maps 易于计算

### 寄存器类别

建议给每个寄存器标记 kind：

- `PlainValue`
- `MaybeRef`
- `KnownRef`

或更简单地标：

- `scan_by_gc = true/false`

只要能服务于 root map 生成即可。

## lowering 约束

为了让寄存器机 VM 简单，前端 lowering 需要保证：

### 1. 所有名字都已解析

bytecode 不再处理源码级名字解析。

### 2. 所有字段都已索引化

`p.x` 在 bytecode 里应变成 `GET_FIELD ..., field_index`。

### 3. 所有方法都已 slot 化

`shape.area()` 在 bytecode 里应变成 `BIND_METHOD ..., method_slot`。

### 4. named argument 不进入 VM

构造 record / variant 时参数顺序已被前端整理。

### 5. object safety 检查已经完成

VM 只执行合法方法调用，不承担 trait object 规则验证。

## 示例

源码：

```mulang
def add(a : Int, b : Int) : Int {
    return a + b;
}

print(add(1, 2));
```

函数 `add` 可降成：

```text
LOAD_LOCAL r0, slot_a
LOAD_LOCAL r1, slot_b
ADD_I      r2, r0, r1
RETURN     r2
```

入口函数可降成：

```text
LOAD_GLOBAL r0, global_add
LOAD_INT    r1, 1
LOAD_INT    r2, 2
CALL        r3, r0, [r1, r2]
PRINT       r3
LOAD_UNIT   r4
RETURN      r4
```

再看一个可变闭包捕获示意：

```mulang
def outer() : Int -> Int {
    var x : Int = 1;
    def inc() : Int {
        x = x + 1;
        return x;
    }
    return inc;
}
```

概念上：

- `slot_x` 是一个 `Cell`
- `inc` closure 捕获 `slot_x` 对应的 `Cell*`
- `LOAD_UPVALUE` / `STORE_UPVALUE` 操作的是这个 cell

例如 `inc` 函数体可降成：

```text
LOAD_UPVALUE  r0, up_x
LOAD_INT      r1, 1
ADD_I         r2, r0, r1
STORE_UPVALUE up_x, r2
RETURN        r2
```

## 与 MuLang 当前语义的契合点

寄存器机方案与 MuLang 当前语义最契合的地方有三个：

- 闭包捕获依赖 `Cell*`，而不是值拷贝
- trait object 派发依赖 `type_id + method_slot`
- 部分应用天然可以表示为 closure 加 `bound_arg_values`

因此它不会迫使语言语义做不必要的调整。

## 实施建议

如果最终决定走寄存器机，我建议按以下顺序做：

### Phase 1

- 先在 OCaml 里定义寄存器版 IR
- 做最小 lowering：字面量、局部变量、`if`、`while`、`def`、`call`
- 同时定义 `gc_maps` 生成接口

### Phase 2

- 在 C++ VM 里实现 `Frame { registers[], locals[] }`
- 打通普通函数调用与返回
- 支持 closure 与 partial application

### Phase 3

- 补 Array / Tuple / Record / Variant
- 补 method binding 与 trait object dispatch
- 完成 `%` 格式化 runtime

### Phase 4

- 做 bytecode image 序列化
- 做 REPL 增量执行
- 视情况添加简单优化

## 总结

虚拟寄存器 bytecode 对 MuLang 是合理方案，尤其适合：

- 语义已经由前端大量整理
- 运行时需要 precise root map
- 后续可能继续做优化

它对 GC 的影响主要是：

- root 从“操作数栈槽位”变成“寄存器槽位”
- 需要更明确的 `gc_maps`

但这不是阻碍，反而往往比栈机更容易做得精确。
