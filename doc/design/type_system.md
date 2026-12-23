> 当前格式：公共类型 schema 8、私有 checkpoint v14、Core 模板 v5、cache v23；P1-06 enum 常量及整数/pack 规则见 [专项设计](constant_generics.md)。带日期的旧验收记录描述各批当时状态。

# Mulang 类型系统：设计、实现状态与待办

核对日期：2026-11-19；Core 基础实现基线：Core IR 接入 `9af8064`、跨文件符号 Core 模板供给 `8a4fa87`（包含此前公共库链接及 checker 审计）；`6617655` 及后续批次保留为历史证据。原始 20 项的逐项状态、剩余验收和下一步见[进度盘点](#原始-20-项目标进度盘点2026-11-19)。本文统一维护设计边界、代码证据和剩余任务；独立 TODO 文档已删除。状态以当前 C++ 源码和回归为准，未提交的 GPU 设计不作为已实现功能的依据；历史 TS/R 编号仅用于追溯。

**当前默认路径已经是 C++ checker → Core IR → C++ VM codegen → C++ VM。** `bin/mlc` 转发到 `bin/mlc-cpp`，C++ 是唯一活跃的 golden 实现。零参函数、解构、递归模式、match 表达式和 apply 已有检查与执行路径；“C++ 只做 check”“尚缺 C++→VM 接桥”已经过期。`new_parser/`、`new_compiler/` 自举源码仍冻结，只维持既有构建和基线，待 spec 成熟后安排迁移。

跨产物身份与跨图重映射、checker → codegen 操作记录消费及调用/捕获/控制流专项审计已完成；独立公共库 ABI 合并已交付；Core IR 和无源码/无私有 checkpoint 的特化模板供给也已交付；未决/错误状态递归出口审计已接入，CodeTypes 生产覆盖已补齐，coherence 也已交付，剩余 Flow 整理、完整 trait solver 和诊断恢复等。**旧 P0 的勾选表示相应复现已修复，不表示类型系统所有基础设施已经完备。** 后文按当前依赖重新编号和排序，区分已确认回归、实现缺口与待决设计，不用勾选数量估算完成百分比。

## 文档边界与已定规则

[基础规范](../mulang_spec.md)、[数据类型规范](data_types.md)、[模式匹配规范](pattern_match.md)保存已确定的源码规则；[语言设计草稿](../mulang_spec_draft.md)保存未决事项。本文负责实现与验收安排，新的优先级不自动批准新语法。

- `type` 是透明别名，`record` 是名义积类型，`data` 是没有 case 子类型的封闭和类型；enum 是带声明身份的编译期常量集合，不创建运行时值类型或 case 子类型。
- 联合类型不引入隐式数值转换、一般继承或自动公共类型搜索。P1-03 已交付 `case name : Type`，只创建分支局部绑定；不引入 is 或条件类型推理；P1-04 已交付直接 Self 对齐的 Union 公共方法和相等派发。
- 普通调用用位置实参，默认柯里化并保留部分应用；空调用与 Unit 参数调用不同，不能隐式跨过空调用边界。不增加默认参数和运行期 varargs。
- Array、Tuple、名义泛型实参和函数签名当前保持不变性；具体值到 trait、成员到 union 的转换只作用于允许的值位置。
- 不开放源码 `_` 类型孔；`val x = e;` 省略注解触发推导。Tensor 动态维度、模式通配符和解构忽略项的 `_` 保留各自语义。
- 泛型声明引入多态；普通局部 val 和保存的部分应用保持单态，不引入全局 Hindley–Milner 推导。trait 值与泛型能力约束是两种能力。
- `N : Int` 与尾部 `Shape : Int...` 已有实现，但一般常量表达式、维度包正式范围仍依赖 D16。类型上界中的单独 Int 使用 `(Int)` 与整数参数声明区分。
- 自举冻结不要求双轨同步修类型规则；C++ 新规则必须在当前 C++ 检查、lowering 和 VM 路径按范围验收，不能沿用旧的“只要求 check”口径。

## 当前实现与证据

### 编译路径和主要模块

```text
源码 / 依赖缓存 / 预编译库
  → C++ lexer / parser / linker
  → checker：AST + types + globals + 表达式类型/绑定/声明表
  → Core lowering / verification：独立 typed Core 节点与操作事实
  → C++ codegen：MLBC + 公共类型/符号/代码类型 + 可选符号 Core 模板（私有 checkpoint 不再是模板必需项）
  → VM 执行
  → 或 AOT：公共类型 → typed HIR → SSA / 表示 / ABI → AArch64
```

| 模块 | 当前职责与边界 |
| --- | --- |
| [types.hpp](../../frontend/include/mulang_frontend/types.hpp)、[types.cpp](../../frontend/src/types.cpp) | TypeArena；组合类型登记、联合扁平/去重、类型 JSON；当前 interning 仍线性搜索 |
| [checker.hpp](../../frontend/include/mulang_frontend/checker.hpp)、[checker.cpp](../../frontend/src/checker.cpp) | 名字/类型/初始化/泛型/模式检查；`CheckResult` 提供 expression_types、expression_bindings、expression_declarations 和 instantiation_chain |
| [core.hpp](../../frontend/include/mulang_frontend/core.hpp)、[core.cpp](../../frontend/src/core.cpp) | checker 契约验证、结构化 Core lowering/验证/打印；普通与泛型函数均进入；[设计](core_ir.md) |
| [core_templates.hpp](../../frontend/include/mulang_frontend/core_templates.hpp)、[core_templates.cpp](../../frontend/src/core_templates.cpp) | 符号 Core 模板保存/加载、声明与全局符号重定位；经 Core→checker 适配器检查依赖操作，具体实例再进入可执行 Core；不是纯 Core-to-Core 特化器 |
| [codegen.cpp](../../frontend/src/codegen.cpp)、[bytecode.cpp](../../frontend/src/bytecode.cpp) | C++ 到 VM 降低、闭包与适配器、公共元数据生产；消费 Core 类型/操作记录，host 发射不再遍历源码 AST |
| [cache.cpp](../../frontend/src/cache.cpp)、[interfaces.cpp](../../frontend/src/interfaces.cpp)、[library.cpp](../../frontend/src/library.cpp) | MLBC 依赖缓存/库及 MLMI/MLLIB 读写；默认库恢复 checkpoint，不重查普通依赖正文 |
| [static_type.hpp](../../vm/include/mulang_vm/static_type.hpp)、[type_metadata.hpp](../../vm/include/mulang_vm/type_metadata.hpp)、[type_metadata.cpp](../../vm/src/type_metadata.cpp) | `mulang_bytecode` 层公共类型节点、编码/解码和结构验证；不依赖 checker AST |
| [aot.cpp](../../aot/src/aot.cpp) | 消费完整公共记录的标量子集；已删除固定轮数 kind 恢复和默认 Int；不支持的类型/操作明确拒绝 |
| `new_parser/`、`new_compiler/` | 冻结自举实现；不代表当前默认编译路径的功能或安全规则 |

### 能力状态

“已实现”指本行范围；不据此宣称通用约束、全 CFG、全语言 AOT 或全部缓存格式均已完成。

| 能力 | 当前 C++ / VM 状态 | 剩余边界 |
| --- | --- | --- |
| 标量、Array/Tuple、别名、record/data/enum | 已实现；显式数值转换、联合基础形式、enum 编译期常量/有限子集；名义类型图节点已带图内 DeclId | DeclId/BinderId/成员/owner/符号跨图重定位已完成；透明别名仍按既有使用处规则展开 |
| 类型关系与名义应用 | equal/assignable 分开，组合类型不变；注解检查 arity/kind/pack/bounds | `same` 兼容入口及内部 Unknown 路径仍在；已有 TypeTag::Error，递归出口审计已接入；Flow 整理仍待后续 |
| 普通函数、lambda、递归、部分应用、apply | 已检查并可生成 VM 字节码；零参函数保留空调用边界 | 复杂签名、普通/泛型前向引用与互递归已交付；值仍按源码顺序，递归组需完整签名；函数型变未引入 |
| 零参语法、tuple val 解构、match 表达式、递归模式 | C++ 解析/检查/执行已贯通 | 自举不支持这些新语法，属于迁移台账 |
| 普通泛型函数/方法正文 | 定义处用刚性符号参数检查，包括未调用、无返回注解的定义；返回推导复用正文检查 | 参数按 BinderId/序号识别，跨图声明映射已完成；普通泛型复用通用实现，Tensor 模板通过独立符号 Core 跨文件实例化；通用 trait solver 未完成 |
| 延迟泛型推导 | 函数值、部分应用、管道和具体期望类型可继续求解；未解项报错 | 已保存值保持单态；一般 Int 常量不从数值实参推导 |
| 空载荷泛型构造器 | 内部 InferVar、递归统一、occurs check、期望类型求解、未解报错 | 源码不能显式写 `_` 类型孔 |
| 类型上界 | `D : F32 \| F64 \| I64` 等兼容上界、已声明约束转发检查已实现 | `T : Trait` 已提供定义处成员查询；P1-02a/b 已接通函数特化、Self/结果替换和函数值/部分应用/跨库执行；交集约束及完整 solver 仍未引入 |
| trait 值与实现 | 实现完整性/签名/有限对象安全、具体值到 trait 转换已实现 | trait 方法身份及同名派发已完成；P1-01 已检查归属/唯一实现/通用 impl 头并验证对象安全；enum 常量迁移已随 P1-06 交付 |
| 初始化与作用域 | BindingId、遮蔽恢复、case 局部绑定、穷尽 match 全分支初始化已实现 | 未统一 Flow/CFG，break/continue 出口及不可达语句分析未补齐 |
| 返回与循环 | 非 Unit 全路径返回、函数/lambda 重置 loop 上下文；必然 return 分支不参与后继初始化交集 | 循环仍按可能零次执行，未证明一般循环必返 |
| 覆盖与不可达模式 | 递归 pattern matrix/usefulness；字段组合、tuple、嵌套、多 case、重复字段/裸构造器消歧 | 缺失值 witness 尚缺；步数/深度超限明确拒绝 |
| 联合类型 | 解析、归一化、值注入及 match 类型绑定、嵌套覆盖、Core/VM 判别已实现 | 公共方法与相等按 Self 对齐已交付，详见 P1-04；不引入 is，裸 `case Int` 仍是构造器模式 |
| 常量与包 | Int 常量、尾包的零/一/多项绑定、类型替换、Tensor shape 推导已实现 | 无一般常量表达式；常量 N 不是正文运行时变量；D16 和整数边界待定 |
| Tensor | dtype/静态动态 shape、包、特化、matmul/广播等静态规则已实现 | 内建构造器/方法仍有 checker 专用规则；未全量签名化 |
| 自动微分 | Host F32/F64 一阶反向模式及 `std.autodiff` 普通泛型签名已实现 | 任意函数可微性证明、高阶/自定义 VJP、GPU AD 不在首版 |
| GPU / device | Host Tensor 可按 Device 运行期偏好同步卸载部分计算 | device/layout/stride 未进入静态类型；不等于已有 device code 类型检查 |
| 增量检查、缓存与预编译库 | CheckerBase/checkpoint、MLBC 缓存及无源码依赖执行已实现，含 trait/泛型等回归 | 公共声明/独立二进制合并与符号 Core 模板均不依赖私有 checkpoint；旧入口及重建诊断仍须收口；模板依赖检查暂经 checker 适配器 |
| 类型诊断 | AST span、line/column、类型错误与 unsupported 区分、内部实例化记录已实现 | 单错误接口；Error 状态收口、错误码、多错误与完整调用链展示尚缺 |

代码与测试入口详见 [C++ 前端说明](../../frontend/README.md)。自动微分和 Device 的当前状态以 [autodiff.md](autodiff.md)、[tensor.md](tensor.md) 及库签名为准；不能再将其整项标为“尚未建立”。

### 已修复问题与历史编号

以下只保留结果、规则与回归入口，旧的成功复现/运行时报错不再描述当前行为。

| 历史问题 | 当前处理 | 证据 / 剩余工作 |
| --- | --- | --- |
| TS01/R1 泛型正文漏检；TS02/R2 方法 Unknown/零占位；TS08 返回推导 | 普通泛型在声明词法环境中检查，拒绝错误返回、无约束算术/成员和未绑定名；无注解递归要求返回注解 | `check_generic_body`、`generic_definition`、`validate_methods`；[types_test.cpp](../../frontend/tests/types_test.cpp)；DeclId/BinderId 跨产物身份已完成；完整 trait 能力仍待办 |
| TS03/R3 源码 Unknown 通配 | `_` 类型孔拒绝；空载荷构造器用 InferVar | `named_type`、`fresh_infer_var`、`bind_infer_var`；内部 Unknown/ErrorType 收尾见新 P0-03 |
| TS04/R4 trait 转换穿透容器/函数 | 单值转换保留，Array/Tuple/名义参数/函数签名不变 | `equal_type`、`assignable`、`unify_components`；types 负例 |
| TS05/R5 名义应用不校验 | 注解和实现目标检查数量、种类、pack、bounds；显式实参未知名字立即拒绝 | `applied_type`、`parameter_scope`、`expression_type_argument` |
| TS06/R6 缺失返回、跨函数 break | 全路径返回与 loop 上下文隔离已修复 | `returns_on_all_paths`、`define_named`；完整 Flow 单列待办 |
| TS07/R7 遮蔽和模式绑定泄漏 | 按 BindingId 恢复/合并，case 绑定离开分支即丢弃 | `Bindings::put/find_id`、`restrict/merge`、`match_cases` |
| R8 同名声明破坏布局 | 重复名义声明/函数/构造器拒绝；别名可重定义，但不能改变已形成名义类型的字段、方法或约束 | `declare_top_level`、`preserve_nominal_layouts`；独立 DeclId 与跨图重定位已完成 |
| R9 覆盖只按构造器名；重复字段、嵌套裸构造器漏检 | 递归矩阵覆盖/可达性、字段唯一性和符号消歧已实现 | types 中 81 组 Bool 双字段真值表；[syntax_test.cpp](../../frontend/tests/syntax_test.cpp)、[codegen_test.cpp](../../frontend/tests/codegen_test.cpp) |
| R10 None 通配与常量正文半成品 | `None()` 无法求解时报错，有期望类型可解；`return N` 在检查阶段拒绝 | 一般常量表达式与包规则仍依赖 D16 |
| TS09 Tensor 尾包绑定 | 空/单/多项实现参数绑定、dtype/shape 推导和实例正文检查已实现 | [tensor_test.cpp](../../frontend/tests/tensor_test.cpp)；不等于一般常量泛型完成 |
| R11 前向引用；R12 trait 方法键 | 简单前向引用/互递归及 trait 独立派发已完成 | P1-05 已补齐复杂签名、互递归 data 及递归组注解；coherence 见 P1-01 |
| TS10/R13 后端/缓存契约 | C++ VM 降低、缓存、预编译库及公共元数据首批已实现 | codegen 补推已移除；公共字节码语义验证剩余项见 V-01；旧库入口 P0-05c 已收口；不再归为冻结自举独有问题 |

## 类型模型与分析契约

### 当前表示与目标身份

当前共享的 `TypeTag/Type` 定义在 `mulang_vm/static_type.hpp`；TypeArena 使用整数 TypeId。基础 ID 固定为 Unknown=0、Int=1、Float=2、Double=3、Bool=4、String=5、Unit=6，其余包括 Array、Tuple、Func、Record、Variant、Trait、Iterator、Union、Enum、EnumCase、Tensor、DynDim、ConstInt、ConstParam、ConstPack、Pack、TypeParam、TensorInput、Deferred、InferVar、Error、Self。

Func 使用子节点列表保存参数与结果；只有结果子节点的 Func 表示必须显式执行的空参数组。Arrow/Thunk 是其源码语义，不要求为实现目标另加同名 TypeTag。

当前身份模型保持 arena；名字用于词法解析和诊断，已检查的名义/参数相等性使用声明与 binder 身份：

```text
Nominal(DeclId, [GenericArg])
TypeParam(BinderId, ordinal)
ConstParam(BinderId, ordinal)
ConstPack(BinderId, ordinal)
InferVar(variable_id)
ErrorType

GenericArg = TypeArg(Type) | ConstArg(IntConst 或符号常量)
           | PackArg(有序整数或符号包)
```

- **DeclId**：当前编译会话内的声明句柄，关联 record/data/enum/case/trait、字段/方法等；写入文件时只是文件内声明表索引，不是全局或永久编号。别名展开仍透明，别名声明身份不产生 newtype。
- **External declaration reference（公共表的 `key` 字段）**：命名声明按模块来源、owner、声明 kind 和源码名称解析；需要重载时应增加签名，当前不凭整数推断身份。顶层声明、字段和构造器引用不包含语句/成员位置，也不使用限定名改写后的显示名字。源码变更仍使库失效重建，不承诺旧 ABI 兼容。
- **导入解析**：`TypeArena::import_graph(source, references)` 先为全部声明（含类型图外成员）解析或分配会话句柄，再改写类型边、owner、binder 和 symbol 引用。同一引用复用句柄，不同模块的相同本地编号互不相关。匿名声明只按内存图来源共享；此来源令牌不序列化，独立加载的匿名声明保持分离。
- **运行时位置**：code ID、全局槽位、构造器/record 布局编号继续单独映射；它们不属于 DeclId，也不参与声明相等。完整库的多库执行和共享依赖去重现由模块 IR 合并、统一生成完成，另有 VM 验证；公共 section 独立链接仍需 P0-05 完整契约。
- **BinderId**：泛型参数所属声明与序号；不同定义中的同名 T 不共享参数身份。当前类型/Int/包参数按 `(BinderId, ordinal)` 表示、比较和替换；名字只用于词法查找与诊断。BinderId 同样是会话句柄/文件内索引，导入时按所属声明外部引用或匿名图来源解析；类型图、成员引用和运行时位置使用不同映射。
- **BindingId**：局部值、参数、模式和函数绑定的身份，作用域与初始化合并已实现；以后收窄事实继续附着于它。

InferVar 必须求解且有 occurs check，Deferred 是局部泛型发生处的延迟推导会话，不等于通配；ErrorType 只用于已报告错误后的恢复，不能让程序通过。当前已有 Error 标签，但错误恢复出口尚未统一，`assignable` 仍有内部 Unknown 兼容分支，须按来源审计；不据此推断源码 `_` 已重新开放，也不据此宣称发现新的可利用类型漏洞。

### 类型关系

| 操作 | 契约 | 当前实现 |
| --- | --- | --- |
| `equal_type` | 严格相等、无值转换、不求解刚性参数 | 已有，委托 `equivalent` |
| `well_formed` | 名字、arity/kind、pack/bounds、递归注解合法性 | 由 annotation/named_type/applied_type/parameter_scope 等入口实现，尚非独立统一 API |
| `unify` | 只求解 InferVar，occurs check，冲突拒绝 | inference 与 `unify_components` 已有；完整独立约束层待整理 |
| `assignable` | 值转换与联合包含，组合类型保持不变性 | 已有；`same` 仍为兼容包装，转换证据尚无独立完整表 |
| `resolve_impl` | trait 实现查找/实例化与一致性检查 | 分布于赋值/方法/实现检查，尚无完整 solver 与 coherence 模型 |

联合源的每个成员都必须被目标覆盖；不能只找到一个兼容成员就接受整个联合。现有 Union 展开嵌套、按结构去重、按 arena ID 排序并将单成员归约；跨 arena 稳定身份/规范键随 DeclId/BinderId 和导入映射一起补，不能把进程内 TypeId 当跨文件类型身份。

### 泛型定义、推导与约束

普通泛型函数和方法在声明处用符号参数检查，包括未调用的定义；返回推导检查局部值、分支和调用，无返回注解的递归明确拒绝。已知结构允许 `Box[T].value : T` 和 `f : T -> U` 的调用；无约束 T 不因未来调用者可能提供某种类型而获得算术或成员能力。

当前类型兼容上界已经支持显式实例化、延迟求解及已声明约束转发；泛型 extern 保留原模块/符号。它与完整 trait bounds 不同：`T : Show` 不会自动使 `x.show()` 可用。完整 bounds 还需要约束语法、实现选择、传递/递归边界以及字典传递或特化的执行设计。在此之前可用显式 `hash : K -> Int`、`eq : K -> K -> Bool` 表达能力。

`Some(1)` 可从载荷推导，`val x : Option[Int] = None();` 可从期望类型求解；`val x = None();` 在局部约束结束仍未解时要求注解或显式实参。共享的局部值不能在不同使用点变成多个实例。

Tensor 泛型保留已有按需特化机制，实例 AST/类型不能反复覆盖定义处的符号类型。dtype 与 shape 描述符的物化由前端/降低器决定；通用 Int 参数和包不自动成为正文运行时值。Task 精确 intrinsic 名单的 stub 由 VM 实现，仍检查签名，不当作一般正文证明。

### 控制流、初始化与覆盖

已实现全路径返回、函数/lambda loop 上下文隔离、BindingId 遮蔽/作用域、穷尽 match 初始化及必返分支排除。当前 `returns_on_all_paths` 与环境合并仍是分开的语法遍历，尚未统一为：

```text
Flow = { falls_through, returns, breaks, continues, result_type }
```

目标是顺序语句只传播可达前驱的初始化事实，if/match 在继续流向后继的分支上取交集，break/continue 汇入所属循环出口；非 Unit 函数若仍可达隐式结束则报错。保留“循环默认可能零次”的保守规则，不要求证明一般循环终止，也不借 Flow 改写语言返回规则。

模式覆盖已经用递归矩阵/usefulness，而非构造器名单；支持字段组合、嵌套、tuple、Bool/Unit 及字面量，记录解析后的构造器/字段目标。步数 100000、深度 256 是当前实现的分析界限，超限报错；缺失 witness、预算诊断和规模优化仍待完成。不新增 guard 或 GADT 等式。

### 联合类型与 match 类型绑定

**P1-03 已实现。** 只采用 `case name : Type`，在成功分支创建新的具体类型绑定，原绑定类型保持不变。类型目标先验证可运行期判别，再生成带输入/目标 TypeId 的 Core `PatternTypeBind`；Core 验证证据，VM 执行种类/名义布局测试。

精确目标限基础标量和无泛型 record/data；拒绝数组、精确泛型实例、函数签名、trait、符号 T 和联合目标。字段/tuple 可嵌套类型模式；Union 中的结构模式先安全判别再投影。不可判别成员仍可通过通配处理。scrutinee 只求值一次，新绑定保存相同值/引用，支持可变源和闭包捕获，离开分支不泄漏。

不引入 is、Bool 条件传播、任意谓词或跨语句类型推理，不细化原始 Tensor 参数。Union 算术仍须通过类型绑定取得具体操作能力，相等与公共方法按直接 Self 对齐实现，见[设计](union_methods.md)。详细边界见[模式匹配第 4.5 节](pattern_match.md#45-联合类型的-match-类型绑定p1-03)。

### Checker 与 codegen 的交接

当前 CheckResult 输出最终声明/表达式类型、调用类别与目标/签名/参数顺序、成员声明/字段偏移/物理参数数/dispatch、迭代信息，以及期望类型和允许的转换。泛型替换体现在实例化 TypeId 中；延迟推断完成后冻结记录，调用/成员/变量类型之间的矛盾由 Core lowering 的 checker 契约检查拒绝；之后 host codegen 只消费已验证 Core。Core 内存接入不代表公共模板供给、bounds 执行或 V-01 已完成。详见 [Core IR](core_ir.md)。

`Generator::typ` 只读取 Core 节点类型；`annotation/field_type` 和构造器名义类型补算已删除。Core 提供正文、名字、物理参数结构和操作事实；源码 AST 仅保留在私有模板/来源及 device callback 的过渡上下文中，不供 host 发射重新遍历。擦除泛型、合成适配器和 capture 的 CodeTypes 生产覆盖已按 P0-04a 补齐并强制检查；缺失信息不允许恢复默认 Int/Unit 或 AST 类型回退。公共字节码 verifier 是独立后置 V-01，不重复源码 checker 工作。

### 公共类型契约的当前覆盖

| 层次 | 已实现 | 尚未完成 |
| --- | --- | --- |
| 公共模型/格式 | schema 8 保存声明图、常量域/表达式、impl/kind/bounds/Self 与方法代码关联；独立公共链接和 Core 模板供给已完成 | 公共字节码语义 verifier 见 V-01 |
| 符号导入 | record/data/enum 常量域/trait/impl、普通泛型及符号 Core 模板可剥离 checkpoint 导入和执行；MLLIB/MLMI 检查边界已明确 | 完整 solver 等能力按 P1-02/P2-05 排期 |
| 代码类型 | params/result、有序 captures 的 Value/Cell、逐定义和 joins；擦除泛型/合成操作/capture 生产覆盖已完成；具体函数 complete=true，符号泛型保留 flag | 独立后置 V-01，不把 complete 误当语义 verifier |
| 验证 | 类型引用、symbol/global/code 对应、参数/capture 数量、指令边界、定义覆盖、joins 位置及 complete 具体性 | 独立后置 V-01：调用/返回/Cell/字段/合并点语义验证；不作为当前 checker 主线前置 |
| AOT | Int/Bool/Unit 标量、Cell、静态直接调用；公共表驱动，无后端猜类型/default Int | 闭包/对象/Task/Tensor 等 AOT 运行时；`complete=1` 不代表 AOT 支持所有类型 |
| 独立回归 | 40 层 Bool/Unit、递归/phi、Cell、返回/共享捕获与独立闭包实例、无源码/公共导入、同名 trait 派发、检查操作记录负例 | 后置 verifier 矛盾产物矩阵 |

来源：[type_metadata_test.cpp](../../frontend/tests/type_metadata_test.cpp)、[run_aot_tests.sh](../../aot/tests/run_aot_tests.sh)、`Generator::run/read_compiled_library` 和 `validate_type_metadata`。身份 P0-02 与 CodeTypes 生产覆盖 P0-04a 已销账；旧库入口 P0-05c 已收口，公共字节码语义检查仍归独立 V-01，不再笼统标为“公共模型/导入/回归全部未完成”。

## 字节码中的公共类型与符号契约

**已确定方向；MLBC 1.5 首批已实现；当前 schema 8 保存声明身份，尚未覆盖全语言。** 类型检查和语义解析在前端完成一次，生成 MLBC 时保留结果。前端读取预编译依赖和 AOT 读取函数体时使用相同的公共模型；后端只验证既有契约、构造 SSA、选择表示和生成代码。

当前实现：共享 `TypeTag/Type` 和模块接口数据结构；MLBC 1.5 的 section 11/12/13 保存类型图、全局/导出符号及代码类型；前端导入消费公共记录，标量/函数库可不携带私有 checkpoint，带名义声明/模板的库仍核对并恢复私有状态；标量 AOT 已删除类型恢复。尚未完整覆盖的泛型擦除/合成操作标记为 `complete=0`，继续用于 VM，AOT 明确拒绝。完整 DeclId/跨图 BinderId 重映射、运行时成员关联和逐操作选择证据仍待补齐；下文模型表描述完整目标，已实现字段编码见 [字节码第 4.9 节](../bytecode_spec.md#49-公共类型符号和代码类型表15schema-1)。

现有基础继续复用：

- `CheckResult.types/expression_types`、`expression_bindings/expression_declarations` 提供已检查的类型及解析目标；调用、转换和实例化信息按上一节补齐。
- `CompilerSection` 已保存 checker 的类型 arena、模块接口及 generator 的槽位/代码映射。它是带私有版本的编译器 checkpoint，不能让 AOT 通过反序列化 checker 内部状态取得类型。
- 现有 `TypeSection` 描述运行时 record/variant constructor，`CodeObject.capture_count` 描述捕获数量；二者保留，增加显式关联。

公共类型节点和元数据读取接口放在 `mulang_bytecode` 层，不依赖 AST、checker 或 AOT。前端复用已有 `TypeArena` 的类型语义，通过统一的读写/ID 映射适配公共模型；不再维护另一套类型推导、兼容关系或泛型求解器。公共 section 已分配为 11/12/13，当前写出并只读取 schema 8；旧 schema 直接拒绝并要求重新生成 MLGB；Type 节点保存名义 DeclId、泛型参数身份、Self 标记和完整实现声明关联；下表列完整目标，具体当前编码和覆盖范围以字节码规范为准。

| 表 | 必需内容 | 主要消费者 |
| --- | --- | --- |
| `StaticTypeSection` | 类型图、声明身份、函数参数/返回类型、名义类型实参、字段/方法类型、泛型参数种类及约束 | 前端导入、验证器、AOT |
| `SymbolSection` | 模块与声明身份、名称、种类、可见性、可变性、静态类型 ID、global slot/code ID/extern 引用等关联 | 前端导入、链接、AOT、工具 |
| `CodeTypeSection` | 每个 code object 的实际调用签名、参数/capture 槽、指令定义的值类型、控制流合并类型及已解析操作关联 | 验证器、AOT |

### 类型身份与符号导入

1. **分开标识空间。** 公共 `static_type_id` 是镜像内类型图的引用，`runtime_type_id` 继续标识运行时构造器；通过显式记录关联，禁止把二者混用。前端进程内的 `TypeId` 也须经过映射，不能把其数值当作跨文件稳定身份。
2. **保留声明身份。** 模块级声明由模块身份与声明标识确定；泛型参数带所属声明和参数索引。导入别名只是本地名称，不改变类型身份；不同模块同名 record、不同声明中的 `T` 不得合并。这与前端 BinderId/DeclId 工作共用契约，不依赖改写后的显示名字猜测。
3. **按 ID 关联。** 符号引用完整函数类型、字段/方法声明和已生成代码；非导出的内部函数、lambda、绑定方法和部分应用适配器也必须有代码类型记录，不因没有公共名称而缺失签名。
4. **前端消费导入表。** 导入普通函数只需公共符号和类型，不重新解析、检查依赖的普通函数体。加载后一次性将类型/声明/代码引用映射到当前编译上下文，并由后续 codegen 沿用。读取类型和检查引用不构成重新做类型推导。
5. **与当前链接能力衔接。** 当前预编译依赖闭包保留已有 ID 前缀、在表尾追加的策略继续可用；公共元数据必须同样保留或重映射。任意多个独立库的通用合并仍需重定位支持，不能仅增加符号表就宣称已实现。

`SymbolSection` 保存可见性和别名映射所需的导出事实；同一事实不再同时由 MLMI、checker checkpoint 和公共表各自决定。迁移期可保留旧字段，但生产者要保证一致，消费者遇到矛盾必须拒绝。将来裁掉调试局部名或行号时，仍保留导入需要的公共名称/可见性，以及 AOT 需要的代码类型记录。

### 代码类型与降低结果

静态类型和机器表示分开记录：源语言的 `Bool` 不会因为使用 64 位寄存器而变成 `Int`；源语言的 `Int` 也可以暂时采用装箱引用表示。MLBC 公共元数据描述语义类型与 lowering 形成的存储形式，GPR/FPR、spill、栈偏移和 oop map 由 AOT 后续决定。

代码类型记录的逻辑结构如下，不是已实现的二进制格式：

```text
CodeTypes(code_id)
  callable_type: static_type_id
  params[]:   (reg, static_type_id, form)
  result:     (static_type_id, form)
  captures[]: (index, binding/declaration reference, static_type_id, form)
  definitions[]: (pc, dst_reg, static_type_id, form)
  joins[]:      (block_pc, reg, static_type_id, form)
  operations[]: (pc, resolved target/signature/conversion/instantiation)

form = Value | Cell
```

- `Value(T)` 表示类型为 T 的值，`Cell(T)` 表示保存 T 的共享槽位引用。这是 lowering 的内部形式，不增加源码 `Cell` 类型。`AllocCell` 的内容类型由绑定决定，不能靠遍历 `StoreCell` 推测。
- 参数、返回值、capture 使用实际代码入口的签名；零参数和 Unit 参数分别记录。绑定 self、部分应用等适配器的可见函数类型与环境捕获分开，不能直接复制原函数的参数数量。
- 指令类型按定义位置 `(code_id, pc, dst_reg)` 记录。寄存器允许重复赋值，不要求“一个寄存器永远只有一个类型”。合并点记录前端表达式/绑定的共同静态类型及已确定的转换；AOT 插入 phi 并保持这些类型，不重新搜索公共 trait、构造联合或求解类型约束。
- codegen 在发射指令时复用 checker 的表达式类型、绑定身份、字段/方法目标和泛型替换；装配器完成标签到 pc 的映射时同步定位元数据。合成临时值按 lowering 操作的已知契约标注；若缺少语义结论，回到前端接口补齐并报错，不能在 AOT 中再解析注解或猜类型。
- `Call` 的结果取自已记录的被调用函数签名；`LoadCell` 取内容类型；字段/数组访问取前端已实例化的成员类型。操作记录只引用公共类型/符号及前端已完成的选择，不复制整棵 AST。

### 闭包与跨文件调用

定义方在降低 lambda、绑定方法和部分应用时，保存实际生成的 capture 顺序、绑定身份、类型与 `Value/Cell` 形式。复用现有前端捕获结果，不要求 AOT 再扫描自由变量。当前降低器可能捕获多于实际使用的局部绑定；精简捕获集合可作为后续前端优化，不能由 AOT 擅自改变共享语义。

- 每段闭包代码有静态描述符：code ID、入口、调用 ABI、签名和捕获布局；每个闭包实例保存该描述符关联及具体环境值。沿用现有 `FunctionObj(code_id, captures[])` 时，可经代码注册表查描述符。
- import 方通过函数类型检查调用，通常不必知道返回的函数值具体捕获了什么。同为 `Int -> Int` 的两个闭包可有不同环境；间接调用按统一约定传闭包对象/环境作为隐藏参数。
- 直接调用已知 code object 时也不能省略它所需的环境。只有目标身份、实际 ABI 和环境来源均确定时，才能消除间接分派；函数类型或 `capture_count == 0` 本身不证明目标唯一。
- 可变绑定通过共享 Cell 捕获；创建函数返回后环境仍须有效，逃逸的 Cell 不能映射到已失效栈槽。GC 扫描基于实际环境布局和选定表示，不能把所有静态 Int 捕获都当成非引用。
- 模块全局读取与局部 capture 分开描述。无捕获函数可优化为单例，但必须保持既有函数对象身份/相等性语义。

### 泛型、验证与兼容

公共类型图允许定义处的刚性泛型参数和约束；`InferVar`、未求解的 `Deferred`、分析失败产生的 `Unknown` 不得进入可执行代码签名。泛型定义与具体实例使用独立映射，不能反复改写共享 AST 节点的类型。已有擦除执行路径可以保留符号类型及显式 erased ABI；需要特化时由前端执行替换并产出对应代码和完整类型记录，后端不从调用点重新求解实参。

模板正文和恢复编译所需私有状态仍可保存在 `CompilerSection`。新入口的类型检查，以及必要的泛型实例化检查仍由前端负责；普通依赖函数不再检查。公共记录覆盖每个可执行实例/适配器，AOT 不依赖私有模板或 checkpoint。

验证器检查类型/符号引用、声明身份、数量和 pc 边界，以及调用、返回、capture、Cell、字段和合并点与已记录契约的一致性。允许源类型要求的运行期检查，例如动态 Tensor shape；这不授权后端自行决定源语言接受条件。类型缺失、记录矛盾或后端尚不支持某种已知类型时明确拒绝，禁止默认成 Int、Unit 或任意可调用签名。

验证器复用公共类型节点和前端确定的目标/转换记录，核对结构一致性与指令类型契约；不另建 trait 实现搜索、泛型约束求解或分支共同类型推导。后端可执行的数据流分析用于 SSA、活跃性和机器表示，不用于重新决定源语言语义。

公共元数据同时由普通 `.mlgb`、预编译库和缓存产物生成，普通镜像可以裁掉私有 checkpoint，不能裁掉其 AOT 类型契约。格式版本、每个新 section 的版本和覆盖范围须显式标识；新增格式与缓存 key 一起升级，未知版本或不完整记录拒绝用于 AOT。保留旧 VM 字节码的加载路径；缺少公共元数据的旧镜像和冻结自举产物先继续用于 VM，需 AOT 时由新版前端重新生成。将来若另做全装箱兼容后端，必须显式选择并单独验收，不能用它掩盖当前去箱化后端的类型缺失。

### 迁移顺序与验收

以下是完整目标的依赖顺序，首批状态见前文“公共类型契约的当前覆盖”；已完成的标量读写与 AOT 消费不重复列为待办。

1. 在 `mulang_bytecode` 定义公共类型/符号模型、版本化读写和验证；前端复用 arena/绑定信息生成，补 ID 映射和确定性 round-trip 测试。
2. 贯通符号、函数签名和 code ID；普通代码、缓存及预编译库均保留参数/返回值类型，前端导入读取同一模型。
3. 补齐每个定义和合并点、Cell、capture、适配器及泛型实例的类型记录，验证元数据覆盖全部可执行代码。步骤 2 尚未覆盖的代码明确拒绝用于新 AOT 路径。
4. AOT 按记录构造 typed HIR，删除 `propagate_call_kinds` 和 `finalize_kinds` 的源类型恢复/default-to-Int 路径；保留 SSA、表示选择、活跃性、逃逸分析和机器 ABI lowering。
5. 公共表通过读写/验证测试、当前支持的语言子集通过执行差分后，切换相应的默认生产/消费路径，并记录冻结自举格式的迁移台账。

完整目标的元数据验收必须覆盖：超过 16 层及递归/SCC 的 Bool/Unit 转发；跨文件和预编译库调用且不依赖源码重检查；同名类型与导入别名的身份；两个同型闭包的不同环境、共享可变捕获、返回闭包及部分应用；重复寄存器定义与真实 phi 合并；泛型定义/多个实例和缓存命中后的类型保持；缺失、截断、越界和矛盾元数据的明确拒绝，并确认剥离私有 checkpoint/调试信息后公共契约仍可用。当前标量子集先做 VM/AOT 的 stdout、stderr 和退出码差分；闭包/对象等先验证前端输出、公共表及 verifier，在相应 AOT 运行时语义接入后补执行差分，不以其尚未支持为理由保留猜类型路径。

## Tensor、自动微分、GPU 与 UI 的边界

| 方向 | 已有基础 | 后续类型系统工作 | 仍属于库/运行时 |
| --- | --- | --- | --- |
| Tensor | dtype case、静态/动态 shape、包、特化、静态到动态放宽与 assert_shape | 将更多构造器/算子专用规则迁到签名和可复用约束；必要时补受限常量表达式 | 元素数、动态 shape、stride/view、存储和边界检查 |
| 自动微分 | `std.autodiff` 的 Tape/Recording、F32/F64 bounds、rank 0 backward、显式 seed 与梯度 shape 签名 | 新可微能力/自定义 VJP/函数变换按需设计；不重复实现已有首版签名 | 建图、版本、梯度累加、GC、任务归属与禁止原地修改 |
| GPU | Device 运行期偏好；Host-backed Tensor 的部分同步卸载 | device code 的 dtype/shape/host 边界检查；device/layout 是否入类型单独决策 | 设备资源、迁移、队列/同步与异步存储持有 |
| UI | 普通泛型 record/data、闭包/回调和应用执行已有使用 | 跨 trait 同名方法、bounds、对象安全/回调适配的新增规则与负例 | 事件循环、布局、绘制和任务调度 |

AD/GPU/并发首版不以完整 effect/ownership 系统为前提；能力与生命周期由显式接口和运行时校验承担。高级类型能力须有实际使用场景、规则及独立验收，不把现有应用能运行当作通用证明。专题范围见 [Tensor](tensor.md)、[自动微分](autodiff.md)、[GPU](gpu.md)、[UI](ui_system.md)。

## 剩余待办与优先级

本节是唯一的当前任务清单。以下统计包含直接二进制链接、Core IR 及 `8a4fa87` 的跨文件模板供给，保留原始 20 项编号；后面的历史批次记录只作证据，不再用其中的旧版本号或“仍需完成”描述判断当前状态。文档刷新本身不计为一个类型系统功能完成。

### 原始 20 项目标进度盘点（2026-11-19）

**已完成 7 项，部分完成 5 项，尚未进入专项实现 7 项，等待前置条件 1 项，共 20 项；尚有 13 项未完成整体验收。** 原始第 1、4、5、7、8、9、10 项已销账，第 3 项仍保留独立 V-01；enum 常量迁移归常量泛型批次，不重复计入第 5 项。各项大小不同，不换算为工时或代码完成率。

统计边界如下：

- 第 1 项负责 TypeId/DeclId/BinderId 的身份、owner 和跨图重映射；这些已完成。无 module IR 的独立库代码/槽位/布局合并属于第 4 项的 P0-05a，本批也已完成；P0-05b 的模板供给也已完成，第 4 项的 P0-05c 旧入口范围与重建诊断也已收口，不重复阻塞第 1 项。
- 第 3 项中的 checker → codegen 操作记录消费已完成；CodeTypes 生产覆盖也已交付，独立 verifier 仍后置记录。按原始范围，第 3 项仍是部分完成，不通过移出 verifier 把整个大项改成已完成。
- checker 的调用、返回、部分应用、闭包捕获、可变绑定与初始化、控制流合并已有实现及专项审计，不再重列为“尚未实现”。第 2 项已完成递归出口审计，剩余 Flow 工程整理。
- 字节码 verifier 独立为 V-01，当前不执行，不作为 checker 主线或公共库合并的前置条件；它映射原始第 3 项，不新增第 21 项。
- 自举保持冻结；GPU/mugame 的无关工作区修改不作为本表实现证据。

| 原始序号 | 目标 / 详细条目 | 当前状态 | 已交付与剩余边界 |
| --- | --- | --- | --- |
| 1 | 跨产物声明身份完整化 / P0-02 | 已完成 | 类型/声明/成员/owner/binder/symbol 跨图映射、来源引用、导入别名、声明重排、泛型参数改名、trait/inherent impl 拆分身份已验证；库运行时 ABI 合并归第 4 项且本批已完成。 |
| 2 | 统一 Flow 与错误状态 / P0-03 | 部分完成 | 返回/捕获/初始化/分支与循环规则已审计并修复活动函数身份；P0-03a 递归状态出口审计已交付；剩余 P0-03b 的 Flow 整理。 |
| 3 | checker → codegen → CodeTypes / P0-04 | 部分完成 | checker 操作记录、后端消费和矛盾记录拒绝已完成；P0-04a 合成/擦除代码记录覆盖已补齐；剩余独立后置 V-01。对象/闭包 AOT 运行时不在此销账。 |
| 4 | 公共声明表和库导入 / P0-05 | 已完成 | schema 8 公共声明可恢复 record/data/enum 常量域/trait/impl、泛型签名并执行；无 module IR 的独立公共库二进制合并及无 checkpoint 的 Core 模板供给均已完成；P0-05c 已明确 MLLIB/MLMI 检查入口、当前 MLBC 执行入口及内部旧格式重建诊断。 |
| 5 | trait 方法身份和 coherence / P1-01 | 已完成 | trait/owner/method 身份、同名派发、模块归属、通用 impl 唯一性与头/约束检查已交付；对象安全正反例已验证。enum 编译期常量不参与 trait，旧 dtype 表示迁移已随 P1-06 完成。 |
| 6 | 通用 trait bounds / P1-02 | 部分完成 | 成员查询与按具体参数的函数特化、Self 替换、转发/函数值/闭包/部分应用/跨库执行已交付；泛型 impl 方法全单态化、交集约束与完整 solver 仍保留。 |
| 7 | Union 类型测试与收窄 / P1-03 | 已完成 | match 类型绑定贯通 parser/linker/checker、嵌套覆盖、快照/捕获、Core、VM 与无源码公共库；不引入 is 或条件类型推理，见模式匹配第 4.5 节。 |
| 8 | Union 相等与成员派发 / P1-04 | 已完成 | 公共方法按直接 Self 对齐，缺少/不一致报错；相等跨成员 false/true，普通 Self 不匹配运行时报错；Core/VM、捕获和公共库已贯通，见[设计](union_methods.md)。 |
| 9 | 顶层预声明与互递归 / P1-05 | 已完成 | 名义声明头/复杂签名统一预注册，普通/泛型递归组完整注解，非递归返回推导、值源码顺序、互递归 data 与公共库执行；见[设计](declaration_phases.md)。 |
| 10 | 常量泛型与尾包 / P1-06 | 已完成 | enum 常量/有限子集、整数表达式、尾包/空包/列表展开、DynDim 边界及无源码跨库实例化；不执行任意 constexpr 或形状方程求解。 |
| 11 | 诊断与 witness / P1-07 | 部分完成 | P1-07a 已交付错误类别码、类型关系 expected/found 与源码/导入/实例化来源；P1-07b 已交付独立顶层语句的多诊断收集与 JSON diagnostics 数组，嵌套正文仍 fail-fast；P1-07c 已交付覆盖 witness 与预算超限诊断。 |
| 12 | Tensor 签名化 / P2-01 | 尚未进入专项实现 | 既有 Tensor 首版不重做；盘点硬编码规则，迁移可表达签名，验证新增算子的静态/动态边界。 |
| 13 | device/layout/stride 与 device code / P2-02 | 尚未进入专项实现 | 先定静态/运行时边界，再交付 host/device 调用、存储及直接编译/运行测试。 |
| 14 | 高阶 AD、自定义 VJP、GPU AD / P2-03 | 尚未进入专项实现 | 三种新增能力分别定契约、实现及数值/生命周期验证；不以一阶 AD 代替。 |
| 15 | UI 泛型和回调规则 / P2-04 | 尚未进入专项实现 | 以 Model/Msg/回调案例定义能力约束与适配，并验收检查、闭包执行和负例。 |
| 16 | 高级 trait 能力 / P2-05 | 尚未进入专项实现 | supertrait/associated type/default method 等逐项决议、实现和验收；不重新开放源码 `_` 类型孔。 |
| 17 | 类型系统性能 / P2-06 | 部分完成 | 已交付 `mulang-type-benchmark`：4000 层 Array interning、Union 轮转 interning、250 声明 checker 基线；hash-consing/关系缓存/作用域持久化仍按测量后推进。 |
| 18 | fuzz、性质测试和 LSP / P2-07 | 部分完成 | P2-07a 已交付确定性类型性质测试（Union 排列/嵌套/去重、组合不变性、无残留公共状态）；剩余 fuzz、metadata 损坏矩阵、JSON schema、身份驱动 hover/definition。 |
| 19 | 自举解冻与规则迁移 / M-01 | 等待前置条件 | 用户明确要求且 C++/spec 稳定后再排；当前不运行自举。保留在原始 20 项内。 |
| 20 | 文档与迁移矩阵 / M-02 | 部分完成 | 主表、优先级和近期实现记录已刷新；`type_infer.md`、专题和迁移矩阵的全面核对尚未完成。 |

### 已完成的子项与证据

子项用于说明已交付范围，不另算入原始 20 项分母，也不重新进入执行队列。

| 子项 | 对应原始项 | 提交 / 证据 | 已完成范围 |
| --- | --- | --- | --- |
| P0-02 | 1 | `f56d2a6`、`e437c7f`、`d061464`；`frontend-base`、`frontend-types` | 会话/文件内/外部声明引用分层，图搬迁、成员与 binder 身份、泛型/inherent impl 身份。 |
| P0-05-已交付 | 4 | `1f44a66`、`d061464`；`frontend-multilibrary`、`frontend-multilibrary-cli`、`frontend-type-metadata` | module-IR 多库合并与共享依赖去重；剥离 checkpoint 的公共声明导入和 VM 执行。 |
| P0-05a | 4 | `a31e161`；`frontend-multilibrary`、`frontend-multilibrary-cli`、`frontend-type-metadata` | 无私有 IR 的直接二进制合并、完整重定位、依赖去重/初始化及共享布局的方法合并；复用指令的逐字节验证。 |
| Core IR | 2/3/4 的共同基础 | `9af8064`；`frontend-core` | 所有 host 函数进入独立 typed Core；验证/打印、构造与 intrinsic lowering；清空源码 AST/操作表后仍可执行。 |
| P0-05b | 4 | `8a4fa87`；`frontend-core-templates-cli` | 符号 Core section、DeclId/全局符号重定位；无源码/无私有 checkpoint 的 dtype/shape/pack 新实例、嵌套调用、函数值/部分应用、传递导出和依赖替换失效。 |
| P0-04-已交付 | 3 | `948cb9c`；`frontend-codegen-contract`、`frontend-codegen` | 最终声明/表达式、调用目标/签名/参数顺序、成员/字段/迭代/转换记录；删除 AST 类型补算；缺失/矛盾事实拒绝。 |
| P0-03-已审计 | 2 | `56b0d84`；`frontend-checker-contract`、`frontend-checker`、`frontend-types` | 调用/部分应用/闭包返回、捕获类型与初始化、分支循环事实；修复 return 归属、块退出函数恢复及活动返回状态合并。 |

P1-05 最新验证：C++ CLI 与全部前端目标构建通过，**27 项 `frontend-*` + `aot-scalar`，28/28 通过**。新增声明专项覆盖复杂签名、普通/泛型互递归、按需返回推导、值顺序、局部遮蔽和负例；删除库源码、剥离私有 checker section 后仍可执行并实例化泛型。补充的双库加载顺序/导入顺序与互递归 record 用例通过专项复验。未运行自举或全量 CTest。

P1-04 最新验证：C++ CLI、VM、bcdump 与所有相关目标构建通过；**32 项 frontend-* 加 aot-scalar、vm-gc-helpers、vm-tasks、tensor-runtime、accelerator-device-compiler，37/37 通过**。公共方法的 Self 签名、标量/自定义/默认身份相等、跨成员与副作用顺序、方法值/部分应用/返回函数、data、迭代协议和擦除实例公共方法均有执行覆盖；Core 证据破坏、CodeTypes、无源码公共库/新实例化及布局/FAIL 字符串重定位均通过。未运行自举、全量 CTest 或设备硬件测试。

P1-03 最新验证：重建 C++ CLI、全部前端测试、VM、bcdump 与直接 VM 测试；**29 项 frontend-*、aot-scalar、vm-gc-helpers、vm-tasks、tensor-runtime，33/33 通过**。专项覆盖六种标量、record/data、字段/tuple 嵌套、值身份/快照/闭包、覆盖/不可达、不可判别目标拒绝、源 AST 擦除后的 Core 执行、Core 证据破坏、TEST_TYPE 格式与 Bool CodeTypes。无源码/无私有 checkpoint 的泛型模板、双库正反加载和同名布局重定位均通过；bcdump 正确输出 TEST_TYPE。未运行自举、全量 CTest 或设备硬件测试。

历史实现 `8a4fa87` 的 C++ CLI 和全部前端目标构建通过，**20 项 `frontend-*` + `aot-scalar`，21/21 通过**；新增模板专项还覆盖函数值/部分应用、定义处私有 helper/全局值和局部遮蔽、双库正反链接、传递导出及替换依赖后的暖缓存失效。`9af8064` 及更早的测试记录只描述各自当时的范围。未测量编译时间收益。

P0-05a/P0-05b 完成后，原始第 4 项仍有 P0-05c 的独立验收，该批统计为 1/9/9/1；P1-01/P1-06 交付后统计为 3/7/9/1，P1-05 交付后为 4/6/9/1，P1-03 后为 5/6/8/1，P1-04 后为 6/5/8/1，P1-07a/P0-05c 后为 7/5/7/1。当前公共类型 schema 8、私有 checkpoint v14、cache v23、符号 Core 模板 v5；旧公共类型 schema 拒绝并要求重建，模板版本/摘要错误同样拒绝，不新增旧内部格式兼容。Core 模板使用可选 section 15；P1-03 的 TEST_TYPE 使用 MLBC 1.7，P1-04 的 FAIL 使用 1.8，继续加载公共 1.0—1.7。

### 下一批执行顺序

优先级按可独立验收的子项排列；原始编号只负责追踪目标，不强制按 1–20 串行。已完成能力不重复实现，纯工程整理不阻塞已经可用的功能。

| 顺序 | 下一步 | 依赖 | 本批结束时应得到什么 |
| --- | --- | --- | --- |
| 已交付 | P0-03a 未决/错误状态出口审计 | checker 成功结果、符号模板、可执行 Core 和公共类型/CodeTypes 边界 | 递归语义根审计、owner/binder/kind 检查、合法动态维度/尾 pack、失败阻断及正负例；详见 [Core 交付规则](core_ir.md)。 |
| 已交付 | P0-04a CodeTypes 生产覆盖核对 | Core 操作记录、模板实例化及直接链接 | 普通/泛型/构造器/闭包/部分应用/方法/模式/Tensor/Task/AD 路径补齐；新函数写出时禁止缺少签名、capture、定义和已记录合并点类型。具体函数严格 complete=true，符号泛型保留现行 flag。 |
| 已交付 | P1-01a/b coherence 规则与实现 | 共享声明图检查器，源码/Core/公共导入导出/链接一致 | 原模块归属、唯一实例、通用 impl 头及约束；对象安全正反例。enum 常量迁移已由 P1-06 单独交付。 |
| 已交付 | P1-02a/b bounds 函数特化 | Core 模板/实例缓存及 coherence | 定义处成员身份、Self 替换、转发/函数值/部分应用/闭包和跨库新实例；具体函数静态选实现，trait 值保持动态派发。通用 solver 等后续边界仍单列。 |
| 已交付 | P1-05 预声明与互递归 | 顶层函数/名义声明前向可见，值源码顺序，递归组完整注解 | 复杂签名、互递归 data、别名保护与源码/公共库执行，见[设计](declaration_phases.md)。 |
| 已交付 | P1-03 match 类型绑定 | 仅 case name : Type，分支创建新绑定 | 基础/名义判别、嵌套、覆盖、快照/捕获、Core/VM 和公共库执行。 |
| 已交付 | P1-04 Union 相等与成员派发 | 公共签名对齐直接 Self，同成员调用、不同成员相等 false/true | 普通 Self 不匹配报错，方法值/部分应用、共享派发、Core/VM 与公共库，见[设计](union_methods.md)。 |
| 已交付 | P1-07a 诊断与错误来源 | checker / 导入 / 实例化均已有明确边界 | 统一错误码、expected/found 与来源链，保持单错误模型，见[诊断契约](diagnostics.md)。 |
| 并行维护 | M-02 | 随上述改动进行 | 旧库入口与重建诊断、错误来源及规则/格式/迁移文档同步。 |
| 后续工程 | 直接 Core 依赖检查/特化、模板按需加载与正文裁剪 | 当前 Core→checker 适配器；先有编译时间/内存基准 | 不重复模板供给；以测量决定适配器替换与加载优化，不把新增 IR 或序列化视为已经获得性能收益。 |
| 后续/按需 | P0-03b、P2-01…07 | 见详细条目 | Flow 整理与专题能力各自独立验收，不一次横向展开。 |
| 独立后置 | V-01；M-01 冻结 | verifier 单独开发；自举需用户明确要求 | 不加入当前 checker/库主线验收门槛。 |

**P1-07a、P1-07b（顶层恢复）、P1-07c 与 P0-05c 已交付。下一步可推进嵌套正文恢复/完整诊断链，或按需求选择 P2 专题；P1-07 仍未整项销账。** 保留原始 20 项编号及全部详细验收；文档整理不等于新增类型功能。

最新 P0-03a 验证：C++ CLI 与全部前端测试目标重建后，**21 项 `frontend-*` + `aot-scalar`，22/22 通过**。修复递归交付记录、泛型构造器别名占位及 apply 适配器签名；`frontend-type-exit` 覆盖嵌套失败/绑定/动态维度/循环图/错误传播/公共导入和 CodeTypes 边界。当前 cache 为 v15；未运行自举或全量 CTest。

### P0-03a 交付范围与后续边界

本项已按下述规则交付，未重写 Flow、求解器或公共字节码 verifier。已有 `TypeTag::Error`、Core 的 `valid_type` 和交接契约检查是基础，不再把它们记为“尚未建立”；在此基础上增加 TypeExitAudit，递归检查实际语义根；不可达 arena 类型和试探检查表项不一律拒绝。

**“未确定”的三种含义必须区分：**

| 情况 | 符号 Core 模板 | 可执行 Core / 公开生产结果 |
| --- | --- | --- |
| 已绑定的 T、D、N、Shape...，如 `Tensor[D,Shape...]` | 允许保存类型 recipe、符号参数和依赖操作；表达式暂时没有最终 TypeId 不代表类型检查失败 | 普通擦除泛型可以保留绑定明确的参数；具体特化必须完成本次所需代入，不能一概禁止 TypeParam/ConstParam/ConstPack。 |
| 语言明确允许的动态信息，如 DynDim | 允许 | 在语言约定位置允许，不能当作分析失败。 |
| 推导/分析残留，如 `InferVar#7`、失败 Unknown、未完成 Deferred、Error | 不能把分析失败标记当作合法模板变量或 recipe；Error 始终不合法 | 必须求解、在规定边界拒绝或使结果失败；`Array[InferVar#7]` 也不能通过只检查最外层 Array 而漏出。 |

符号模板保存的是明确的参数、类型 recipe 和待检查操作，不是把任意失败状态标为“以后再说”。例如 `Array[T]` 在绑定明确的泛型上下文中合法，`Array[InferVar#7]` 则表示推导未完成。不要扫描整个 TypeArena 一律拒绝：不可达的分析临时节点与实际导出的语义根不同。

本批完成以下四步：

1. **阶段/角色规则表**：列出 checker 成功结果、符号模板、擦除泛型入口、具体 Core 实例、公共类型/CodeTypes 各允许哪些类型和绑定；与现有 DynDim/Self/参数规则对齐。
2. **可复用递归审计**：从实际语义根遍历函数参数/结果、capture、成员、转换、调用签名、容器和名义实参；处理共享/递归类型图，验证参数的 owner/binder，不通过默认 Int/Unit 填洞。
3. **边界接入**：核对 checker→Core、符号 Core→checker→具体 Core、公共导入/导出与 CodeTypes 生产；执行图不能依靠模板的宽松边界跳过残留，符号模板也不能要求所有表达式已有具体 TypeId。
4. **验收矩阵**：合法擦除泛型、符号模板、动态 shape 保持通过；嵌套 Array/Tuple/Func/名义类型内的未解状态、错误状态和失效 binder 有直接负例；跨库、函数值和部分应用沿用当前回归。

本批已运行针对上述出口的 C++ 直接测试，再运行 `ctest --test-dir build/vm -R '^frontend-' --output-on-failure` 及受影响的直接 VM/AOT 测试。P0-03a 完成不等同于整个 Flow 或类型系统完成；P0-04a 已补齐新生成代码的记录生产覆盖；普通符号泛型的 concrete flag 与覆盖完整仍分开。P0-03b 另行整理 Flow。自举继续冻结。

### P0：剩余实现与销账条件

- [x] **P0-02 跨产物身份完整化**：当前范围已完成。保持来源引用/owner/binder/图搬迁回归；源码或依赖变化仍使旧 MLGB 失效重建，不承诺旧二进制兼容。新库 ABI 的运行时搬迁归 P0-05a。

- [~] **P0-03 Flow 与未决/错误状态**
  - **P0-03a：出口审计（已交付）**。按上文阶段规则表与四步验收完成。逐处分类 Unknown/InferVar/Deferred/Error 的产生、传播与消费；区分可保留的符号模板和应具备具体类型的可执行代码。覆盖泛型递归/失败实例化、缺失调用事实、分支后状态、缓存与公共导入；错误必须明确失败，不能靠默认 Int/Unit 或推迟到 VM。
  - **P0-03b：Flow 整理**。在现有 Scope 可达性、return/break/continue 与 BindingId 事实之上统一语句结果接口；只迁移表示，不重写已经审计的语言规则。保留遮蔽、活动函数快照、零次循环、不可达语句和嵌套控制流回归；不是 P0-05a 的前置。
  - **销账**：a/b 都完成，成功/失败和合法符号状态有清楚边界。不能把“调用/返回规则已经检查过”当作 Flow 接口整理也已交付。

- [~] **P0-04 checker → codegen → CodeTypes**
  - **已完成**：checker 操作记录、Core lowering/验证、Core→MLBC 消费及输入契约验证；不再有 `annotation/field_type/typ` 的 AST 类型补推。调用/返回/部分应用/捕获的源码规则已审计。
  - **P0-04a：producer 覆盖（已交付）**。普通/泛型擦除函数、绑定方法/部分应用适配器、返回闭包/共享 Cell、模式/迭代/Tensor/Task/AD 合成代码逐类补齐 params/result/capture/定义/join。`Function::finish` 强制所有新生成记录非空；符号泛型记录完整仍保持 `complete=0`，具体函数通过 complete=true 校验；已有公共二进制的不完整记录沿用现有格式契约，不能伪造补齐。覆盖矩阵与缺失记录拒绝测试见 `frontend-type-metadata`，模板/库/缓存路径沿用现有回归。
  - **独立边界**：V-01 是公共字节码 verifier，不再排入本轮 checker 工作。原始大项只有 producer 覆盖和 V-01 都验收后才整体销账；对象/闭包 AOT 运行时另行验收，不混同记录完整性。

- [x] **P0-05 公共声明导入与库契约**
  - **已完成**：schema 7 声明/成员/impl/kind/bounds/Self/方法代码关联及公共导入；module-IR 多库执行、重复输入和菱形依赖去重；无私有 checkpoint 的普通泛型调用。不要再把这些列成未实现。
  - **P0-05a：独立公共库 ABI（已完成）**。schema 7 的公共 LinkUnit 表记录模块名称/源码摘要、代码/全局槽位/布局归属及初始化入口。链接器规范化来源名、复用既有 DeclId/BinderId 引用，搬迁函数指令、常量/字符串、外部函数、全局初值、布局/方法表、CodeTypes 与 symbol；入口只调度初始化，库函数不经 source/IR 再检查或 codegen。
  - **a 验收**：输入全部剥离 CompilerSection、移走源码后，重复/交换顺序/合并后再导入、菱形依赖、状态与闭包、空库、同名 record/trait、共享 record 的跨库 trait 方法均通过。指令去除重定位字段后与输入逐字节相同；共享依赖只初始化一次。摘要冲突、共享声明契约矛盾、非法归属/入口拒绝。若搬迁使 16 位指令字段溢出则明确拒绝。
  - **P0-05b：特化模板定义供给（已完成，`8a4fa87`）**。独立符号 Core section、声明/全局符号重定位和依赖检查适配器已接通；区分复用通用代码的普通泛型与必须继续特化的 Tensor 等模板；版本、依赖摘要及重建规则已落地。缺失定义、版本/摘要错误明确拒绝，不从签名伪造实现，不为旧私有产物增加兼容支路。
  - **b 验收已通过**：移走源码并移除私有 section 后，dtype/新 shape/pack、多维 shape、嵌套模板、函数值/部分应用、私有 helper/全局值和遮蔽均执行；传递导出保留新实例能力，缺正文/错误版本/摘要损坏/实例类型错误拒绝，更换依赖产物使暖缓存失效。
  - **P0-05c：入口与文档收口（已交付）**。MLLIB descriptor / MLMI 仅供检查，执行与构建使用当前 MLBC 公共库；无源码/私有 checkpoint 的 Core 模板供给保持。格式文档、CLI 执行拒绝、缓存 v23 和旧内部产物重建诊断已核对，a/b/c 完成。

### P1：规则、执行与使用体验

- [x] **P1-01 trait 身份与 coherence**
  - **规则已确定并实施**：全程序唯一实现；trait 或目标类型至少一个属于实现所在模块。归属按原模块与外层名义声明判断，实参/导入/重导出/别名不转移归属。通用 impl 必须绑定全部目标参数并保持种类/顺序/约束；不支持特化、约束加强、blanket impl 或优先级。同一 trait/目标名义声明只能有一个 impl。
  - **对象安全**：非 receiver 参数含 Self、嵌套 Self 返回值不能经 trait 值调用；直接 Self 结果作为 trait 值；`Equal[Other]` 经确定 Other 的接口调用。沿用当前限制并补正反例，不新增泛型方法动态派发。
  - **enum 决议**：enum 为编译期常量集合，不开放 enum/case trait 实现。P1-06 已单独把 Tensor dtype/EnumCase 表示迁移为编译期常量，coherence 与迁移不重复计数。
  - **b 实现**：规则贯通 checker、公共导入和 VM，明确重复/重叠/歧义诊断。
  - **验收**：已有三及更多 trait 同名方法派发保持；新增规则各有源码/跨库执行和拒绝用例。已实现的 trait/owner/method 键、dispatch 及 Self 对象安全限制不重做。

- [~] **P1-02 通用 bounds 执行**
  - **a/b 函数特化已交付**：带 bounds 的泛型函数按具体参数特化，不增加隐藏字典。定义处保留所选 trait 成员身份，静态 Self 替换为 T，实例化后绑定具体实现；显式 trait 值保持动态派发与对象安全限制。无约束擦除泛型保持共享。
  - 复用现有实例缓存、递归预留及实例数限制，接通结果推导、转发、函数值、闭包、部分应用、多参数不同约束与跨库新实例。成员绑定已知方法代码并按 Cell 捕获 receiver；MLBC 使用既有闭包/Call0，不新增 CallDirect 指令。
  - **验收**：具体实例没有 BindMethod/隐藏参数且同型复用，CodeTypes complete=true；显式 trait 实例保留 BindMethod。CLI 覆盖源码、带/不带 checkpoint 的跨库实例、链接顺序、冷暖缓存、传递导出后新类型、同名方法消歧、Self/约束实参错误及未调用定义的成员错误。
  - **格式**：Core 模板 v2、私有 checkpoint v10、cache v18；旧模板/私有格式要求重建，公共 schema 不变。仍使用 Core→checker 适配器。
  - **后续边界**：泛型 impl 方法自身沿用共享代码，不承诺整个调用图完全单态化；单参数交集约束、完整 trait solver 和纯 Core-to-Core 特化另行推进，不以 a/b 完成提前销账原始第 6 大项。

- [x] **P1-03 Union 测试与收窄**：只采用 `case name : Type`，不引入 is 或条件类型推理；贯通 parser/linker/checker/递归覆盖/capture/Core/codegen/VM。新增具体绑定保留值身份，支持单次求值与可变源本次值、闭包、错误目标拒绝；Core 证据/指令格式/CodeTypes 和无源码公共库、双库布局重定位由 frontend-match-type-bindings(-cli) 验收。
- [x] **P1-04 Union 相等与成员派发**：公共方法按直接 Self 对齐签名，缺少/不一致报错；Self 同成员调用原实现，跨成员相等 false/true，普通方法不匹配报错。单次求值、方法值/部分应用、共享派发、Core/CodeTypes、无源码公共库与重定位由 frontend-union-methods(-cli) 验收，见[设计](union_methods.md)。
- [x] **P1-05 预声明与互递归**：顶层函数与名义声明头允许前向引用；值按源码顺序，递归组须完整参数/返回注解。统一注册复杂签名与 binder，支持互递归 data/泛型 data 和按需返回推导；保留透明别名使用处展开及布局保护。源码、冷暖缓存、无源码/无私有 checkpoint 公共库和 VM 由 frontend-declaration-phases-cli 验收；详见[专项设计](declaration_phases.md)。
- [x] **P1-06 常量泛型与尾包**
  - **D16 已实施**：类型、整数、enum 常量及整数尾包分开。enum 为编译期常量集合，不创建值类型/构造器/子类型；D:DType 与同域有限子集约束，dtype() 返回 String。运行时和类型用 data。
  - **整数**：有符号 64 位十进制参数/常量、括号、负号、+ - * / %；代入后折叠，除零/溢出/非静态输入拒绝。具体参数可物化为 Int；DynDim 仅用于动态 shape，不参与静态算术或物化。不执行用户 constexpr 或求解任意形状方程。
  - **pack**：单个末尾整数包，允许空包；类型/shape/数组/调用实参列表展开保持顺序，运行时物化只接受静态整数；局部值遮蔽遵循词法作用域。
  - **Core/库**：EnumParameter、EnumSet、ConstExpr 及具体实例缓存/依赖检查适配器；公共声明恢复种类/集合 bound/表达式，无源码/私有 checkpoint 可实例化及传递导出。schema 8、checkpoint v11、Core 模板 v3、cache v19，旧产物重建，不增加兼容分支。
  - **验收**：见 [P1-06](constant_generics.md) 和 frontend-constant-generics-cli；直接 Tensor/AD 验证 String dtype ABI。旧冻结 enum fixtures 保留，迁移后的源码诊断按新约定核对；新常量语义用独立正负例，自举冻结。

- [~] **P1-07 诊断**：a 已交付稳定类别码、类型关系 expected/found 与源码/导入/活动实例化来源链，保持首错单错误接口；见[诊断契约](diagnostics.md)及 frontend-diagnostics-cli。b 已交付独立顶层语句的多诊断收集：CheckResult.diagnostics 与多错误 JSON diagnostics 数组，嵌套正文仍 fail-fast，完整恢复和全调用链待后续。c 已交付非穷尽覆盖的具体 witness（构造器/字段/Bool 值）与预算超限诊断。

### P2：按需拆分的后续能力

以下各项仍在原始 20 项范围内；“按需”只决定排期，不等于删除目标或豁免验收。

| 条目 | 先交付的子项 | 后续实现与销账验收 |
| --- | --- | --- |
| P2-01 Tensor 签名化 | 依赖 P1-02/P1-06 必要子集，列出硬编码构造/方法与可表达签名 | 迁移 dtype/shape/广播/matmul/view；新增可表达算子只改库签名，静态拒绝和动态检查保持。 |
| P2-02 device/layout/stride | 决议静态/运行时分界，结合 GPU 专题区分 host/device 调用和存储 | 编译检查及直接运行正负例；现有 Device 偏好/Host 卸载不算 device code 完成。 |
| P2-03 后续 AD | 高阶 AD、自定义 VJP、GPU AD 分别写前后向签名与执行契约 | 每种能力独立实现、数值/生命周期验证；保持已有一阶 AD 回归。 |
| P2-04 UI 泛型/回调 | 以具体 Model/Msg/回调案例确定约束、对象安全与适配 | checker/闭包/负例与应用一起验收，不顺带放宽函数不变性。 |
| P2-05 高级 trait | supertrait、associated type、default method 等逐项决议 | 每项实现与源码/跨库/执行测试；源码 `_` 类型孔不重新开放。 |
| P2-06 性能 | a 已交付 `mulang-type-benchmark`（interning/Union/checker 基线） | 继续补关系比较、作用域复制、覆盖矩阵测量；仅按测量选择 hash-consing/缓存/delta，记录前后结果、预算、确定性和正确性。 |
| P2-07 fuzz/工具 | a 已交付确定性类型/Union 性质测试（`frontend-type-properties`）；parser/checker fuzz 仍待 | b metadata 损坏矩阵；c 稳定类型 JSON schema；d DeclId/BindingId 驱动 LSP hover/definition；定向负例继续随功能交付。 |

### 独立 verifier 与迁移收尾

- [ ] **V-01 字节码 verifier（独立后置，映射原始第 3 项）**：将来单独核对调用/部分应用/返回、Cell/capture、成员与 CFG 合并的指令语义契约；加入引用合法但语义矛盾的产物负例。保留现有结构/引用校验，本轮不扩展。它不重新实现源码泛型推导或重载选择，也不阻塞 P0-05a。
- [ ] **M-01 自举解冻（门控，原始第 19 项）**：待 C++ 核心/spec 稳定且用户明确要求后再规划规则迁移、构建及一致性验证。当前不运行 `bootstrap/build.sh`、冻结编译器或两轮自举。
- [~] **M-02 文档与迁移矩阵（原始第 20 项）**：a 已刷新本表与统计；b 核对 `type_infer.md`、规范和专题的旧实现描述；c 最后核对 C++/冻结自举/格式/运行时能力矩阵与链接。每个功能批次更新证据，不另建并行 TODO。

## 历史批次证据（非当前待办）

以下为各批次当时的实现与版本记录。**当前版本以代码为准：公共 schema 8、checker checkpoint v14、Core 模板 v5、cache v23；历史“待完成”若与上面的清单不同，以上面的状态为准。**

### 声明身份分层修订（2026-11-17）

本批按 Scala/GHC 风格区分会话句柄、文件内引用、外部声明引用和运行时位置，撤销“把整数或源码位置当成跨编译稳定身份”的暗示。公共 schema 升为 5，布局沿用 schema 4 的字段类型/可变性记录，但外部引用契约改变；checkpoint/cache 升为 v6，旧库与旧缓存直接失效重建。

新增验证覆盖：两个独立生成并读取的库的同名 record/字段、本地编号碰撞、同库重新编译读取后的引用复用、插入声明/调整构造器顺序后来源引用不变、导入别名/模块前缀变化，以及匿名图的分离和内存副本复用。该身份批次之后，多库运行时代码/槽位合并和共享依赖去重已完成（见下一节）；trait/impl 的完整公共来源引用仍待 P0-05。本批改变身份解析方式，不创建旧二进制 ABI 兼容机制。

### 多库执行与共享依赖去重（2026-11-17）

当前 C++ 工具链接受重复 `--library`，也支持使用已有库构建另一个库。私有 `CompilerSection` 升为 `mulang-cpp-library-v2-module-ir`，额外保存特化前 AST、外部声明引用及顶层语句所属模块；缓存 key 升为 `v9-impl-contracts`。公共 schema 保持 5、checker checkpoint 保持 v6，旧私有库直接重建。

选择模块 IR 链接：按依赖模块名核对内容摘要、公共接口及 IR，去重后重跑 checker/codegen，统一生成初始化入口、代码 ID、全局槽位、闭包/Cell 和 record 布局。依赖源码移走后仍可执行；输出库继续保留 IR，可再次链接。同名但不同模块的 record 不合并；同模块内容不一致明确拒绝。无依赖模块按库输入次序初始化，共享依赖只初始化一次。这不是独立 VM 指令流的二进制拼接，也不增加旧 ABI 兼容。

[多库 VM 回归](../../frontend/tests/multilibrary_test.cpp) 覆盖菱形依赖、共享初始化/可变状态/闭包捕获状态、泛型调用、两独立模块同名 record、字段读写、重复库、交换库顺序、合并库重新链接、缺失依赖源码及摘要/接口冲突；[CLI 回归](../../frontend/tests/multilibrary_cli_test.py) 覆盖重复 `--library`、源码移走后的执行、使用已有库构建新库及再次导入。

全量聚合暴露已完成函数在各作用域和分支合并时反复复制的问题，函数记录达到 2,769,485，超过私有 checkpoint 上限。现已只复制活跃函数的可变返回事实，完成的函数与未变化的合并结果复用；保留原集合上限，增加 100 个含分支函数的 checkpoint 大小和往返回归。

重建入口为 [`frontend/rebuild_libraries.py`](../../frontend/rebuild_libraries.py)：当前全部 60 个标准库模块独立构建，再从这 60 个库生成去重后的 `build/vm/libraries/stdlib.mlgb`；`--refresh-cache` 清除旧 C++ 库缓存，并预热 60 个模块导入闭包。`build/vm/libraries/manifest.json` 保存编译器、源码和产物 SHA-256。全部标准库编译、聚合与读取校验已完成；不改写应用可执行物/冻结 fixtures，不运行自举或原生扩展初始化。本批完成完整当前格式库的多库运行时合并与共享依赖去重，原始 20 项其他未完成契约保持原范围。 验证：C++ 构建通过，`frontend-*` 16/16、`aot-scalar` 1/1 通过；60 个模块、聚合库和缓存重建后，编译器、60 份源码及 61 个产物哈希均与 manifest 一致。

### 非泛型 trait impl 成员身份与 enum 构造修复（2026-11-17）

继续 P0-02：非泛型 trait impl 现在按实现模块、trait 来源模块/源码名称、目标类型来源模块/源码名称建立外部声明引用，方法及参数引用沿所属 impl 派生。不采用导入前缀、AST 位置或本地整数；入口/依赖切换、消费者导入别名、impl 块重排和插入无关声明后可复用会话 DeclId。泛型 trait 应用仍需完整实参契约，允许拆分的 inherent impl 仍保持图内身份，本批不据此销账完整 P0-02。

新增多库执行回归发现并修复：enum case 构造检查原先先建立同一 enum 声明下的错误 `Variant` 类型，再返回精确 case 类型；错误节点残留在 arena，导致生成库时被公共类型验证拒绝。现在以 `Enum` 检查构造参数，再返回原有 `EnumCase` 类型，保持封闭 case 上转规则。

验证入口：`frontend-base` 检查两目标同名方法、库往返、导入、声明重排及完整声明图重定位，并确认泛型 impl 不发布不完整引用；`frontend-multilibrary` 在移走依赖源码后执行两个独立库的同名 trait/方法和 enum/case，覆盖重复输入、交换库顺序及聚合库重新链接，另拒绝跨模块 record/enum/trait 误赋值。仍依赖现有私有 checkpoint/module IR，不代表无私有 section 的 trait/enum 导入已完成。 本批 C++ 构建通过，`ctest --test-dir build/vm -R '^frontend-' --output-on-failure` 为 16/16 通过；未运行自举或全量 CTest。

### Checker 操作记录与 codegen 消费（2026-11-17）

本批完成 P0-04 中的检查结果消费路径：`CheckResult` 公开最终声明/表达式 TypeId、调用类别与构造器目标、已实例化调用签名和参数顺序、成员目标/字段偏移/物理参数数/dispatch、迭代器及元素类型，以及期望类型和 checker 允许的转换边。泛型替换已经体现在签名 TypeId 中。延迟推断和特化全部完成后冻结记录，避免同一个 AST 节点的早期推断结果泄漏到后端。

codegen 删除 `annotation()`、表达式 `typ()` 的 AST 推导回退、`field_type()` 和构造器名义类型重建；函数/extern/闭包签名来自检查结果，字段访问、隐式 apply/运算符/迭代协议消费对应操作记录。AST 仍提供正文结构、参数名称、可变标记和物理存储布局，不承担类型检查或重载选择。值表示不变的子类型转换保留 checker 证据；数值转换由明确的调用类别降低。

生成前验证调用与表达式/实参的一致性、构造器声明与结果、字段声明与偏移、方法声明/dispatch/参数数、迭代元素和转换证据。缺失或矛盾记录返回 codegen 错误，不补猜 Int/Unit。`frontend-codegen-contract` 验证记录缺失、合法引用指向错误构造器/方法、错误字段偏移/dispatch/参数顺序/调用结果及缺失转换被拒绝；把已检查 AST 的类型注解改为不存在的类型仍可生成，证明后端不再解析注解。

这些记录是当前检查会话内的输出，不改变公共 schema 6 或私有 checker v8。公共导入/缓存路径通过现有检查流程重建所需记录；自动缓存 key 升为 `v10-checked-codegen`，旧缓存失效重建。P0-04 的公共字节码返回/Cell/join 等语义验证仍单列待办，本批不据此销账整个 P0-04，也不扩大 AOT 运行时支持范围。 本批 C++ 构建通过，17 项 `frontend-*` 与直接 C++ `aot-scalar` 共 18/18 通过；未运行自举或全量 CTest。

### Checker 调用、捕获和控制流审计（2026-11-17）

按当前 C++ 路线核查：调用与部分应用逐实参检查、函数签名不变性、返回闭包、捕获绑定的类型/可变性/初始化、if/match 的继续执行路径与 BindingId 合并、循环零次执行保守性均已有实现；本批新增 `frontend-checker-contract` 正负例逐项锁定，不重复实现已有规则。源语言中的可变绑定由 checker 检查，VM Cell 的物理实现及独立字节码 verifier 不属于本批。

发现并修复函数身份缺口：此前 `return` 从当前函数名查询词法函数表，内层同名函数会误接收外层的返回检查，使合法的外层 Int 返回被拒绝、错误 Bool 返回反而通过。词法嵌套遮蔽符合 `mulang_spec.md` 的作用域规则，本批不禁止遮蔽，而是让 `Scope::function_id` 始终追踪当前分支的活动函数快照。块退出按 BindingId 恢复外层函数绑定；if/match/循环同时合并活动返回状态；普通函数及符号泛型函数消费合并后的活动快照，不按同名绑定或旧函数索引取结果。

专项回归覆盖部分应用、返回闭包、捕获初始化/不可变性/类型不变性、嵌套函数的循环上下文隔离、分支/循环初始化、遮蔽下显式与推断返回类型、match/循环返回和块退出后的函数恢复；直接 VM 用例验证合法遮蔽、共享可变捕获及不同闭包实例各自的 Cell。私有 checkpoint 当前为 v9、自动 cache 为 v11，旧的返回事实快照要求重建；公共 schema 6 不变。字节码 verifier 单列后续开发，不作为 checker 功能补齐的前置任务。 本批 C++ 构建通过；18 项 `frontend-*` 与直接 C++ `aot-scalar` 共 19/19 通过，未运行自举或全量 CTest。

### 泛型/inherent impl 与公共导入关联（2026-11-17）

P0-02/P0-05 本批继续完成：泛型参数按所属声明内 kind/ordinal 建立稳定引用；trait impl 记录 trait 应用参数、目标类型和实现方法；inherent impl 按目标类型、参数契约和方法派生身份。公共 schema 6 保存实现 target/trait/bound、区分 Self 的方法签名、运行时 code_id、参数可变性，导入器可在移除私有 checkpoint 后恢复 record/data/enum/trait/alias、泛型参数、impl 和方法调用。

`Generator` 现在为 trait 方法建立独立 dispatch 名称，验证 method code 与 runtime method table 的关联；公共导入再次生成时保留完整类型图和声明关系。无效 target、trait、bound、方法签名、code 关联均由 loader 拒绝。验证覆盖泛型参数改名、inherent impl 拆分/重排、trait 转换、绑定方法值、enum/data、公共库二次导入和损坏元数据。 普通泛型调用复用库内代码；需要源码特化的 Tensor 模板仍须独立模板定义，缺失时明确报错，不从签名伪造实现。 本批 C++ 构建通过；16 项 `frontend-*` 与直接 C++ `aot-scalar` 共 17/17 通过，未运行自举或全量 CTest。

## 设计决定与依赖门槛

| 事项 | 当前状态 | 对应任务 |
| --- | --- | --- |
| `_` 类型孔（旧 D1） | 已决定不开放；省略注解推导，内部 InferVar 与 Tensor/模式 `_` 分开 | P0-03 保持边界，P2 不重新开放 |
| 型变（旧 D2） | 当前组合类型与函数签名不变；进一步型变需要显式适配规则 | P1-01/P2-04 不顺带放宽 |
| trait bounds/实现选择（旧 D3） | P1-01 已实现全局唯一/模块归属/通用 impl 头并验证对象安全；P1-02a/b 函数特化已交付，不增加隐藏字典；完整 solver 等边界仍保留 | P1-01/P1-02 |
| Int 包/常量范围（旧 D4；草稿 D16） | P1-06 已定范围并实施；规则见常量泛型专项设计 | P1-06 |
| Union 判别与公共方法（旧 D5；草稿 D20） | match 类型绑定和直接 Self 对齐的公共方法已交付；不引入 is 或 Bool 条件类型传播 | P1-03/P1-04 已完成 |
| 覆盖与 guard（旧 D6） | 无 guard 的递归覆盖已实现；不由本轮新增 guard | P1-07c 已补 witness/预算诊断；guard 不在本轮 |
| 声明顺序（旧 D7） | 标量、record、闭合 alias、简单 enum/trait bound 和部分泛型已两遍预声明；复杂 SCC/签名仍待正式规范确认 | P1-05 |
| C++ golden/自举冻结（旧 D8） | 当前有效；不做双轨新规则同步 | M-01 |
| 缓存/接口 ABI（旧 D9） | MLBC 公共格式/私有 checkpoint 与缓存指纹已落地；声明身份与公共关联已完成，独立公共库 ABI、Core 模板供给及旧入口/重建诊断收口已完成 | P0-05c |
| AD/GPU/并发能力（旧 D10） | 显式接口和运行时生命周期校验为首版；无完整 effect/ownership | P2-02/P2-03 |
| C++ 执行路径（旧 D11） | 旧“只 check/无接桥”决定已被 C++ 默认 checker/codegen/VM 实现取代 | 从当前 backlog 删除，仅保留迁移说明 |

本次合并和重排不决定 D16/D20、trait bounds 拼写、enum trait/coherence 或前向引用的新语义；这些决议写入规范后再按相应验收实现。

## 自举迁移状态矩阵

| 能力 | C++ 检查 / VM 执行 | 冻结自举 | 后续处理 |
| --- | --- | --- | --- |
| 标量、record/data/enum、union 基础、泛型签名/部分应用、Tensor 首版 | 已有 | 有冻结基础实现，但不能用其旧行为覆盖 C++ 新安全规则 | M-01 按语义回归迁移 |
| 泛型正文、Unknown 收紧、绑定身份/全路径返回、递归覆盖等安全修复 | 已有独立正反例和执行回归 | 未同步本轮 C++ 类型修复 | 解冻后迁移，保留原始 fixtures 与显式期望修订 |
| `() -> T` / `$() => e`、tuple val 解构、字面量/tuple/递归模式、match 表达式、apply | 已贯通 | 不完整/未解析 | 解冻后同步 parser→checker→codegen→VM |
| AST span 与类型错误位置 | 已有 | 类型错误位置尚缺 | M-01 迁移 source map |
| MLBC 1.5 公共类型/符号/CodeTypes 生产 | 首批已贯通 | 冻结镜像不保证新公共契约，仍用于 VM | 迁移写出版本与缓存 key；AOT 要求新版 complete 记录 |
| 公共声明表与 trait/impl 关联 | C++ schema 6 已完成并有无 checkpoint 导入/执行回归 | 未迁移 | M-01 解冻后迁移当前格式，不补旧私有兼容 |
| 联合测试/收窄、完整 trait bounds 执行 | 待办 | 无 | 先完成 C++ 规则与验收，再纳入解冻台账 |

## 验证记录与验收策略

2026-11-09 文档合并核对覆盖 C++ checker/codegen、公共模型/验证器、缓存/库、AOT 和 std.autodiff 签名。文档更新阶段运行：

```sh
ctest --test-dir build/vm -R '^(frontend-|aot-scalar$)' --output-on-failure
```

结果为 **15/15 通过**（14 项 frontend + aot-scalar）。另用 stdin 检查 8 个最小负例，确认泛型错误返回、源码类型孔、裸泛型注解、联合相等、前向引用、trait bound 成员能力、常量运行时名字、未解空载荷构造器均按当前边界拒绝。

同日审查的 `bin/tau test --test types` 为 5/5；均不等于全语言类型安全证明或全量回归通过。此前全量 CTest 在 AD future-version 诊断处观察到失败，后续全量运行未完成，不能报告 85/85 或沿用历史 77 通过/4 跳过/0 失败。

随后 P0-01 实现修复了上述版本测试，完成以下构建和定向回归：

```sh
cmake --build build/vm -j 2
ctest --test-dir build/vm -R '^(frontend-type-metadata|aot-scalar|mulang-unit-autodiff)$' --output-on-failure
ctest --test-dir build/vm -R '^frontend-' -E '^frontend-type-metadata$' --output-on-failure
```

构建成功，两组 CTest 分别 3/3、13/13，通过的独立项目合计 **16/16**。完整 AD 套件通过，旧 future-version 失败已修复；旧自举 1.2 和 C++ 1.5 的 AD moving GC 与预算检查均执行成功。当时 P0-02 至 P0-05 尚未实现；P0-01 批次没有修改类型规则、loader 接受范围或冻结自举编译器，未重跑自举构建与全量 85 项。

P0-02 参数身份批次随后补充了上述生产/消费路径及独立测试；类型图 schema/checkpoint/cache 版本按前文升级，冻结自举种子不变。构建成功，先完成定向身份/库/元数据回归，再执行：

```sh
ctest --test-dir build/vm -j 4 --output-on-failure
```

BinderId 基线的全量注册 85 项曾为：**81 项通过、4 项跳过、0 失败**，总耗时约 437 秒。跳过项为 `tensor-mublas`、`tensor-pytorch-resident-musa`、`tensor-pytorch-transformer-musa`、`tensor-pytorch-mublas`，不计为设备验证通过。DeclId 接入后重新运行全量时，首轮暴露了名义类型构造路径和旧 checkpoint 兼容问题；这些问题已由定向前端/库/元数据回归覆盖，但本轮全量命令随后中断，不能把旧的 81/85 结果冒充 DeclId 最终回归。当前定向 6 项（frontend-codegen、frontend-type-metadata、frontend-types、frontend-base、frontend-library、aot-scalar）为 **6/6 通过**；三层同名泛型参数转发仍编译并在 VM 执行得到预期 `7` / `hello`。独立 DeclId 与跨独立图重定位仍待实现，P0-02 不勾选完成。

| 维度 | 当前独立回归入口 | 新任务的补充验收 |
| --- | --- | --- |
| 类型关系/泛型/身份/初始化 | `frontend-types`、`frontend-checker`、`frontend-base` | 同名不同 binder、未调用错误定义、声明映射、Flow 可达前驱 |
| 语法/模式/覆盖 | `frontend-parser(-edge)`、`frontend-syntax`、types 的真值表 | 联合类型模式的判别证据、收窄/快照、witness |
| 模块/库/缓存 | `frontend-modules`、`frontend-library`、`frontend-interfaces`、`frontend-codegen` | 公共名义声明、剥离 checkpoint、旧 descriptor 明确边界 |
| VM lowering / 闭包 / Task / Tensor | `frontend-codegen`、`frontend-tasks`、`frontend-tensor` | 适配器/实例的完整类型、求值顺序、缓存命中不漂移 |
| 公共元数据与 AOT | `frontend-type-metadata`、`aot-scalar` | 全语言操作契约、语义矛盾记录、同型不同环境闭包与独立库重定位 |
| AD / 格式兼容 | `mulang-unit-autodiff`、metadata 的旧镜像负例 | P0-01 已完整通过；继续保持支持版本、未知版本与损坏公共表的独立断言 |

原始 frozen frames 不从当前实现重新生成；已经确认的旧不安全行为由测试侧逐例断言新错误/精确全局状态。新增规则必须带独立正例、负例及所涉执行/导入/缓存验证。checker 接受、VM 执行、公共元数据 complete、AOT 支持和硬件执行是各自独立的证据，不能互相替代。

修改编译器/类型表示时按影响范围完成构建及上述直接 C++/VM 回归。当前自举暂不在验证范围内：除非用户明确要求，不运行自举示例、`bootstrap/build.sh`、两轮字节码一致或依赖自举产物的 Tau 套件；不要直接运行包含这些项目的全量 CTest。优先使用 `ctest --test-dir build/vm -R '^frontend-' --output-on-failure`，并按影响范围补直接 VM/库测试。此约定见仓库 [AGENTS.md](../../AGENTS.md)。纯文档更新检查链接、状态一致性和 diff 即可。

2026-11-18 P0-04a 验证：C++ CLI 与全部前端测试目标重建后，`ctest --test-dir build/vm -R '^(frontend-|aot-scalar$)' --output-on-failure` **22/22 通过**（21 项前端加 aot-scalar）。扩展 `frontend-type-metadata` 生产矩阵，要求具体代码 complete=true、符号泛型记录非空，并检查缺失定义的生产器诊断。现有 Tensor/Task/AD、跨库实例化及缓存回归全部通过；未运行自举。

2026-11-18 P1-01 验证：重建 C++ CLI 与全部前端测试目标，`ctest --test-dir build/vm -R '^(frontend-|aot-scalar$)' --output-on-failure` **24/24 通过**（23 项前端加 aot-scalar）。新增 `frontend-coherence` / `frontend-coherence-cli` 覆盖模块归属、合法本地 trait/目标、公共导入孤儿/重叠/特化契约负例、无源码/私有 checkpoint 的双库正反合并、冷暖消费者、data 派发、通用 impl/约束保持/依赖参数约束、常量实参不同的 bound 拒绝、Equal[Other] 与对象安全，以及 enum 目标拒绝。公共类型 schema 和私有 checkpoint 格式不变，cache v17；未运行自举。enum 编译期常量及 Tensor dtype 迁移未在本批实现。

2026-11-18 bounds 函数特化验证：重建 C++ CLI 与全部前端目标后，`ctest --test-dir build/vm -R '^(frontend-|aot-scalar$)' --output-on-failure` **26/26 通过**（25 项前端加 aot-scalar）。新增字节码检查具体实例无 BindMethod/隐藏参数、同型复用且 CodeTypes complete=true，显式 trait 实例保留动态绑定；CLI 验证源码、带/不带 checkpoint 的独立库、正反链接、冷暖缓存、传递库新类型、Self/结果推导、同名成员消歧、函数值/部分应用/闭包/递归/泛型转发及错误拒绝。当前 Core 模板 v2、私有 checkpoint v10、cache v18；旧模板/私有产物需重建。未运行自举。泛型 impl 方法共享代码与全调用图单态化的边界如上。

2026-11-19 P1-06 验证：重建 C++ CLI、全部前端和相关直接 Tensor/AD 目标；明确筛选的 **38/38 通过**（26 项 frontend-*、aot-scalar 和 11 项直接 VM/Tensor/AD）。直接测试：tensor-runtime、tensor-math、autodiff-runtime、tensor-external、tensor-backend、tensor-checkpoint、tensor-autodiff、tensor-inference、tensor-resident、tensor-scratch-pool、tensor-transformer。新增常量专项覆盖整数算术/溢出/除零、enum 域/有限子集、空/尾包和列表展开、局部遮蔽、原声明 dtype 身份、String dtype ABI、无源码/无私有 section 的库及传递导出新实例。当前 schema 8 / checkpoint v11 / Core 模板 v3 / cache v19，旧产物需重建。

验证范围纠正：早期过宽筛选误运行 tensor-pytorch-mnist-fc（依赖冻结自举产物），因旧 dtype tag ABI 失败；未重建自举产物或添加旧 ABI 兼容。该路径已从最终验收排除，之后只运行上述明确列出的 C++/VM/AOT 测试。


2026-11-19 P1-07a / P0-05c 验证：C++ CLI、VM 与全部前端测试目标重建通过；
`ctest --test-dir build/vm -R '^(frontend-|aot-scalar$)' --output-on-failure`
最终 **34/34 通过**（33 项 frontend-* 加 aot-scalar，68.37 秒）。
新增诊断专项覆盖首错保持、expected/found、两层导入及解析/缺失错误、冷暖缓存和源码变更失效、
嵌套实例化、无源码且带/不带私有 section 的库、旧内部格式重建，以及 MLLIB/MLMI 检查与执行边界。
完整回归曾发现模板字节比较把不同导入来源视作定义冲突，已改为忽略诊断位置、保留正文与引用比较；
定向 4/4 和上述最终整组均通过，正文变更仍有拒绝测试。
当前 schema 8 / MLBC 1.8 不变，checkpoint v14 / Core 模板 v5 / 私有库 v3 / cache v23；
旧内部产物要求重建。未运行自举或全量 CTest，未将 P1-07b/c 或整个 M-02 提前销账。

2026-11-21 本批验证（P1-07b 顶层恢复、P1-07c witness、P2-07a 性质测试、P2-06 基准）：
重建 C++ 前端后，`ctest --test-dir build/vm -R '^frontend-' --output-on-failure`
**34/34 通过**（含新增 `frontend-type-properties`，63.69 秒）。P1-07b 在独立顶层语句之间恢复，
`CheckResult.diagnostics` 与多错误 JSON `diagnostics` 数组覆盖两个绑定错误，首错接口保持不变；
P1-07c 对字段约束/单个 Bool 字段输出具体 witness 与预算超限诊断；P2-07a 用 200 组确定性 Union
排列/嵌套/去重和 Array/名义泛型不变性负例检查归一化及无 Unknown/InferVar/Deferred/Error 残留。
P2-06 交付 `mulang-type-benchmark`，本机基线：4000 层 Array interning 6815 ns/op、2000 次 Union
轮转 10509 ns/op、250 声明 checker 104301 ns/op。未运行自举或全量 CTest；P1-07 的嵌套正文恢复、
P2-06 的实际优化和 P2-01…05 仍未销账。当前格式版本未变。
