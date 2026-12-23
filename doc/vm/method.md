# MuLang VM Method Design Notes

本文记录 MuLang VM 中 `method` 的运行时表示方向，以及 `implement` 在多编译单元、未来 overload 场景下的推荐模型。

## 当前实现

当前 `implement` 中的方法，会被编译器降级为全局函数。

大致过程如下：

- 每个方法会生成一个 mangled 的全局名字
- 方法本体按普通函数编译为 `code_id`
- 访问 `obj.method` 时，不直接返回“方法定义”
- 编译器会生成一个 closure，捕获：
  - 真实 callee
  - `self`

因此，当前 VM 里并没有单独的“方法对象”种类。运行时看到的仍然只是普通 `FunctionObj`。

这个方案的优点是简单：

- `CALL` 只需要处理函数对象
- 方法调用可以复用现有 closure 机制
- 编译器容易落地

但它也有明显缺点：

- 方法和类型定义没有直接关联，而是依赖全局 name mangling
- 类型元数据里看不到该类型拥有哪些方法
- 多个 `implement` 片段不容易在加载阶段合并
- 后续若要做反射、方法枚举、方法缓存，会比较别扭
- trait dispatch 和普通方法访问不够统一

## 设计目标

建议把 `method` 视为“类型元数据上的可扩展行为”，而不是全局命名空间里的普通函数别名。

这个设计有几个前提：

- `record` 的字段布局是静态的，天然适合放在 `TypeObject`
- `implement` 可以在类型定义处之外增加方法
- 一个类型的方法命名空间应当属于该类型自己
- 不同类型上的同名方法彼此独立
- 未来要支持 overload，也就是 ad hoc polymorphism

因此，更合理的方向是：

- 字段定义放在 `TypeObject`
- 方法定义也放在 `TypeObject`
- 方法查找从 `receiver.type_obj` 出发
- 后续性能优化交给 inline cache，而不是依赖全局 method slot

## 核心方案

建议给 `TypeObj` 增加类型私有的方法表，而不是全局共享的 `method_id -> slot` 数组。

示意结构如下：

```text
TypeObj
  - type_id
  - type_name
  - field_names
  - method_table
```

其中：

- `field_names` 继续描述静态字段布局
- `method_table` 描述该类型上已安装的方法定义

第一版不要求 `method_table` 是哈希表。

如果单个类型的方法数量较少，运行时完全可以使用自主管理内存的动态数组：

```text
method_table : MethodEntry[]
```

按顺序线性查找即可。后续性能问题由 inline cache 解决。

## Method Entry 与 Overload

如果未来要支持函数重载，那么“方法身份”就不能只靠名字判断。

也就是说：

- `Circle.area` 和 `Rect.area` 不冲突，因为它们属于不同 `TypeObject`
- `T.foo(Int)` 和 `T.foo(String)` 也不冲突，因为它们属于同一个类型上的不同 overload
- 真正需要禁止的是“同一个类型上，同一个 overload key 被重复定义”

因此，建议把方法表里的逻辑键定义为：

```text
MethodKey
  - name_symbol
  - overload_key
```

其中：

- `name_symbol` 表示方法名
- `overload_key` 表示该方法在 overload 语义下的判定键

`overload_key` 的最终编码可以后定，但应满足：

- 同一个类型上可区分不同签名的重载
- 加载阶段可用于重复定义检查
- 调用阶段可用于查找具体实现

第一版可以先把它理解为“规范化后的签名键”。

例如：

```text
foo(Int)    -> overload_key_A
foo(String) -> overload_key_B
```

因此，`MethodEntry` 建议至少包含：

```text
MethodEntry
  - name_symbol
  - overload_key
  - code_id
```

后续若需要，可再扩展：

- 调试名
- 签名信息
- 所属 trait
- flags
- thunk / lazy target

## 方法安装

建议编译器把 `implement` 视为“方法安装片段”，而不是直接把最终结果固化为全局唯一方法槽。

也就是说，一个编译单元可以产出：

```text
ImplementFragment
  - target_type
  - method_entries[]
```

VM 或 loader 在加载镜像时，把这些片段真正安装到 `TypeObject.method_table`。

安装规则应为：

1. 找到目标 `TypeObject`
2. 对每个 `MethodEntry`，检查该类型上是否已有相同 `(name_symbol, overload_key)`
3. 若已存在，则报重复定义错误
4. 若不存在，则追加到该类型的方法表

这个模型适合多个编译单元分别产出 `implement`，并在 VM 加载阶段统一合并。

## 重复定义检查

重复定义检查建议分两层：

### 1. 编译期局部检查

编译器只检查同一个 `implement` 语句块内部的重复定义。

例如：

```text
implement T {
  def area() { ... }
  def area() { ... }
}
```

这类错误应直接在编译期报出。

如果未来支持 overload，那么这里的“重复”也应按 `(name_symbol, overload_key)` 判断，而不是只按名字判断。

### 2. 加载期全局合并检查

跨多个 `implement` 语句、多个文件、多个编译单元的重复定义，在单文件编译阶段通常无法完整发现。

因此，更合理的做法是在 VM / loader 真正把方法安装进 `TypeObject` 时检查：

- 若同一类型上已存在同一个 `(name_symbol, overload_key)`，则加载失败
- 不同类型上的同名方法合法
- 同一类型上的不同 overload 合法

这个错误更准确地说应是“加载期错误”，最好在程序入口执行前就暴露，而不是拖到第一次方法调用时才失败。

## 方法访问

在这个方案下，`obj.method` 的基本流程是：

1. 取出 `obj.type_obj`
2. 用方法名或 intern 后的 symbol 查 `type_obj.method_table`
3. 若未来支持 overload，再结合 `overload_key` 解析到具体 `MethodEntry`
4. 取出其中的 `code_id`
5. 构造一个绑定了 `self` 的 callable

也就是说：

- “方法定义”属于 `TypeObject`
- “绑定了 receiver 的可调用值”属于运行时临时对象

第一版不必引入新的调用约定，仍然可以复用现有 closure 机制：

- 方法表中保存 `code_id`
- 取方法时创建 bound closure
- closure 捕获 `self`

这样可以最大限度复用现有 `CALL` 和 `FunctionObj` 机制。

## Overload Resolution 边界

引入 overload 后，`obj.foo(...)` 与裸 `obj.foo` 的问题需要区分。

对于调用表达式：

- 编译器通常能根据参数个数、参数类型、上下文类型推导出目标 overload
- 因此更适合在编译期把调用点解析为 `(name_symbol, overload_key)`

对于裸方法值：

- `obj.foo` 可能对应一个唯一方法
- 也可能对应一个 overload set

这时可以有几种后续方向：

- 第一版限制：只有唯一候选时才能取方法值
- 返回一个专门的 `MethodGroupObj`
- 返回一个延迟解析的 thunk

本文档暂不要求现在就解决这个问题，但运行时结构应为将来的 overload 预留空间，因此不应把“方法身份”硬编码为纯名字，也不应硬编码为全局唯一 slot。

## 为什么不急着优化 closure 分配

`obj.method` 现造 closure 的开销主要体现在热点循环中。

但对于只执行一次或不在热点路径上的代码，这个分配通常是可接受的，因此当前阶段不应为了消除这点开销而把运行时模型做复杂。

更合理的演进顺序是：

1. 先把方法并入 `TypeObject`
2. 先让语义与对象模型变干净
3. 后续再对热点访问做 inline cache

## Inline Cache 方向

后续可以在“取方法”的字节码或 IR 节点上增加 inline cache。

由于方法查找是从 `TypeObject` 出发的，因此 cache key 也应围绕类型元数据组织。

第一版 cache 可以很简单，只缓存：

- `last_type_obj` 或 `last_type_id`
- `last_name_symbol`
- 若有 overload，则再加 `last_overload_key`
- `resolved code_id`

命中后，就可以跳过 `method_table` 查找。

如果仍然需要进一步优化，再考虑：

- 缓存已绑定的 callable
- 为方法表增加更快的桶结构
- 引入专门的 `BoundMethodObj`

这些都可以作为后续优化，而不是第一阶段设计的前提。

## Trait 方法

建议 trait 方法也统一纳入类型元数据，而不是单独走另一套全局分发表。

也就是说：

- trait implementation 最终仍然安装到 `TypeObject`
- trait dispatch 与普通方法访问共享“从类型元数据查方法”的思路
- trait 相关信息可以体现在 `MethodEntry.flags`、`owner_trait` 或额外 metadata 中

如果未来 overload 与 trait 共存，那么同样应按 `(name_symbol, overload_key)` 作为核心判定键，而不是只按名字判断。

## 边界

本文档讨论的是“运行时表示”与“方法查找路径”。

它暂时不覆盖以下问题：

- `overload_key` 的最终编码格式
- 是否引入专门的 `MethodGroupObj`
- 是否引入专门的 `BoundMethodObj`
- 方法表是否在镜像加载后冻结
- 字节码层面是新增 `LOAD_METHOD` / `BIND_METHOD`，还是复用现有指令
- loader 如何表示“延迟安装的 thunk”

这些都可以在实现阶段进一步细化。

## 当前建议

下一步建议按如下顺序推进：

1. 在 `TypeObj` 中增加类型私有的 `method_table`
2. 定义最小版 `MethodEntry`
3. 编译器输出 `implement` 方法片段，而不是全局唯一 method slot
4. 编译器先检查同一个 `implement` 语句块内的重复定义
5. loader / VM 在安装方法到 `TypeObject` 时检查跨文件、跨片段的重复定义
6. 保持 `CALL` 机制不变，先继续返回绑定 `self` 的 closure
7. 后续再对方法查找增加 inline cache

一句话概括：

- 字段是类型的静态布局
- 方法是类型的可扩展行为表
- 方法身份最终应由 `(name_symbol, overload_key)` 决定
- 运行时调用值仍可先复用 closure 表示
