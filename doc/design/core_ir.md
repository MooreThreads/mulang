> 当前格式：公共类型 schema 8、私有 checkpoint v14、Core 模板 v5、cache v23；enum 常量/整数表达式/pack 见 [P1-06](constant_generics.md)。带日期的记录描述各批当时状态。

# Mulang Core IR

状态：C++ 编译主线的第一版设计与实现契约。Core 是 checker 与 VM 字节码生成之间的结构化、带类型中间表示；不改变源码类型规则，也不依赖冻结自举编译器。

## 1. 目的与编译路径

```text
source → parser/linker → C++ checker → Core lowering + verification
                                      → Core → MLBC → VM
                                                      → existing AOT HIR/LIR
```

普通函数、泛型函数、方法、闭包及模块初始化均进入 Core。所有函数经过 Core，与哪些函数的正文进入库，是两个独立决定。普通函数在生产库时生成字节码，消费者直接链接；需要新实例的模板必须能取得定义。Core 为今后的跨模块内联、特化及能力证据提供共同表示，不承诺新增一层后编译必然更快。

第一版以删除后端对源码表达式/语句的解释为目标，不同时重写 checker、closure conversion、VM ABI 和 AOT。Core lowering 不重新解析类型、查找重载或放宽 Unknown；消费 checker 已冻结的类型、调用、成员、迭代和转换事实，矛盾输入明确失败。

## 2. 表示选择

Core v1 是 structured typed IR，不是 SSA。块、条件、短路、循环、match、return/break/continue 保留结构。标量/容器操作、调用、字段与方法访问、类型应用有独立操作种类。类型注解转换为不含源码拼写的 TypeRef；显式泛型应用与运行时数组下标区分。之后可以引入规范化和 Core-to-Core pass，而不用修改 parser AST 或复制类型推导。

节点由独立的 `core::Op`、`core::Node` 和 Core arena 定义，不引用 AST `Node`/`Tag` 作为运行时操作。节点携带：

- 操作、文本载荷及有序子节点；文本只用于常量、操作符、诊断名字及既有运行时符号。
- checker 确定的表达式 TypeId、声明类型、BindingId 和 DeclId。
- 调用类别、目标、实例化签名与参数重排；字段偏移、方法 dispatch 和物理参数数；迭代及转换证据。
- 源码范围和来源节点，用于诊断与当前 checkpoint 的映射，不用于重新做语义分析。

TypeArena、DeclId/BinderId 及公共声明表沿用现有身份模型，不建立第二套类型系统。CoreId 是模块内索引，不是跨文件身份。v1 的桥接实现保留源节点索引以便与现有 checkpoint 对接；这不是永久编号契约，不得写成跨库声明身份。

主要节点约定如下；`Sequence` 保存有序列表，`Absent/Present` 表达可选操作数，不携带类型推导职责。

| 操作 | 子节点 / 事实 |
| --- | --- |
| Function / Method | 参数列表、结果类型引用、正文；声明类型为权威签名 |
| GenericFunction | 泛型参数列表、值参数列表、结果类型引用、正文；区分通用实现与 template-only |
| Lambda / ZeroLambda | 单参数及表达式正文 / 零参数表达式正文；表达式类型为函数签名 |
| Call | callee、按源码顺序排列的 Argument 列表；调用事实保存实例化签名 |
| Construct | Argument 列表；目标直接引用已解析的 record/constructor 声明，不执行源码中的构造器名字 |
| TypeApply / Index | 已实例化函数值 / 数组及下标列表；类型参数替换由 checker 完成 |
| Member | receiver；成员事实保存字段偏移或方法 dispatch |
| Let / LetTuple | 可变性、类型引用或解构绑定列表、可选 initializer |
| Update | 左值、右值；单次 receiver/index 求值和 read-modify-write |
| If / While / For / Match | 保留条件、范围/迭代器、分支和循环块的结构 |
| IntrinsicBody | 无子节点；保存确切 intrinsic 编号，替代 Task 等 ABI 占位正文 |

例如 `Box[Int](f())` 降低为带构造声明及参数排列的 `Construct`；构造器语法中的 `Box` 不要求伪造运行时表达式类型。`std.task` 的编译器保留函数由 checker/codegen 共用 allowlist 识别，Core 中存 intrinsic，不把未经普通正文检查的 ABI 占位代码当成程序发射。

## 3. 语义及执行顺序

函数以已检查的参数/结果签名定义，零参函数的空调用边界保持。普通泛型的符号参数是合法类型，不将符号泛型一概单态化。Tensor 等需实例化的模板以 template-only 函数描述，checker 已生成的具体实例则是普通 Core 函数。

调用子节点按源码求值顺序保存，构造器参数在求值后按 checker 的排列放入布局；不能提前重排带副作用的表达式。短路、条件、match 只执行选中的子树。复合赋值保留独立 read-modify-write 操作，确保 receiver/index 只求值一次。

Core 保留闭包词法语义与可变绑定；Cell 分配、实际 capture 参数和部分应用适配器由 Core→MLBC 的 closure conversion 生成。v1 不新增 ownership/effect 系统，也不把捕获优化和 dead-code elimination 当作接入前提。后续若将 capture 显式化，必须保持递归 Cell、遮蔽及求值顺序。

模式保留类型检查后的构造器、字段及嵌套结构，由后端转换为测试和投影；不重新做覆盖分析。类型注解中的源名字不参与 Core 发射。

## 4. Lowering、验证和打印

`core::lower` 只接受成功的 CheckResult，先验证 checker 交接契约，再建立独立 Core 节点和函数目录。可执行节点缺少类型、调用事实、字段/方法事实或迭代事实时失败，不从 AST 或默认 Int/Unit 补全。

`core::verify` 检查操作种类、边/根范围、节点形状、环、类型引用、调用/成员事实与函数/模板边界。合法符号参数允许存在；模板正文中仅能在具体实例化后完成的事实不能假装已经确定。验证器不重复源码约束求解，也不是公共 MLBC 指令语义 verifier。

提供确定性的 `--print-core FILE|-`，显示 Core 操作、类型、声明/绑定身份和操作证据，用于排查 lowering。Core 的文本 dump 是诊断格式，第一版不作为可执行文件输入或兼容 ABI。

### 类型结果交付审计（P0-03a）

`TypeExitAudit` 审计推导是否完成及交付状态，不证明推导规则本身正确。从实际语义根按类型 children 迭代遍历，处理共享/循环图，并给出阶段、来源与嵌套路径。不可达的分析临时类型及试探检查记录不作为交付根。未知类型、Error、InferVar、Deferred 或非法类型引用不能进入成功的可执行交付。

| 阶段/角色 | 合法符号及检查 |
| --- | --- |
| checker 成功结果 | 公共声明、全局值、可达声明类型、调用/成员/转换/迭代事实递归审计；已有源码错误保留原诊断，不再包装成内部错误。 |
| 符号 Core 模板 | recipe、声明绑定和待实例化操作不是最终 TypeId，不要求每个表达式已具体化；失败语法节点拒绝，不允许以 Error/推导变量伪造泛型参数。依赖操作在实例化时检查，结果再走可执行 Core 审计。 |
| 可执行 Core | 遍历实际可执行表达式、声明、成员/转换/迭代事实；普通擦除泛型的参数必须匹配 owner/binder/index/kind，不强制单态化。template-only、trait 签名及 device 正文保持已有独立边界。 |
| 类型参数 / trait 签名 | 泛型参数引用必须匹配其声明绑定；Self 仅允许于 trait 签名角色，具体方法实现应替换 Self。 |
| 维度 | ConstInt/ConstParam/ConstPack/DynDim 只出现在声明参数或 Tensor/名义 const 实参维度槽；尾部 pack 展开后各维度继承同一槽规则。DynDim 是合法动态维度。 |
| 公共类型 / CodeTypes | 导入导出审计声明、bound、符号、参数/结果/capture 及实际存在的逐定义/合并点事实；complete=false 可保留格式明确允许的缺失可选寄存器类型（type=0），其余已存在的嵌套失败状态仍拒绝。complete=true 的缺失也拒绝。生产覆盖另属 P0-04a，不在此伪造信息。 |

checker 已成功却违反上述规则时报 `Internal type exit error [stage]`，阻止字节码或库导出；公共导入错误要求重建。用户代码不能推导时继续使用既有源码错误。自动缓存 producer key 升为 v15，私有 checkpoint 和公共类型 schema 保持现行格式。

泛型构造器值不再以 Unknown 填槽：保留声明绑定参数，别名的每次调用按实参实例化。已求解的声明/转换/期望/迭代记录在交付前递归归一化；可调用对象生成的 apply 适配器从已检查成员签名取得函数类型，不能让缺失签名变成默认 Unit/Int。

### CodeTypes 生产覆盖（P0-04a）

每个新生成的 host 函数在 `Function::finish` 写出前，必须提供参数、返回、capture、所有值定义及已生成合并点的非空类型记录。缺失时报 `Internal CodeTypes producer error`，包括函数名及定义 pc/寄存器；不能依赖 complete=false 掩盖遗漏。嵌套失败状态由前述 TypeExitAudit 递归检查。

覆盖完整与类型具体化分开：普通具体函数通过现有 complete=true 严格校验；擦除泛型可能具有完整的 TypeParam 记录，仍按当前公共格式标为 complete=false。符号模板本身不产生 CodeTypes，具体实例通过普通生产路径。已有公共二进制中格式允许的不完整记录仍按既有导入契约处理，不能凭空补全或强行标为 complete=true。

| 生产路径 | 类型来源与记录 |
| --- | --- |
| 普通函数/方法、模块初始化 | 已检查签名、Core 表达式类型及指令自身的结果约定；Unit/Int 等只用于语义明确的指令。 |
| 擦除泛型 | 保留绑定参数，所有定义仍需类型；不以单态化或默认 Int 冒充具体类型。 |
| Core 模板具体实例 | 经代入检查的具体签名和 Core 节点；包括传递库、函数值及部分应用。 |
| 构造器值 | 构造器 callable 签名显式标注生成的闭包，避免等待 callee 元数据的生成顺序。 |
| Lambda、局部函数、捕获 Cell | 闭包函数签名与 capture ValueType；递归函数 Cell 分配时即有签名。 |
| 方法/运算符/可调用对象 | checker 成员签名；字段 callable 投影同步记录签名。 |
| 部分应用 | 从已知 callee 签名消费实参后的剩余 Func；捕获 callee 和参数保持原 ValueType。 |
| 迭代器 | 已检查 iter 方法签名、Bool has_next 契约及 iteration.element 的 next 签名。 |
| 模式/tuple 解构、复合赋值 | 已检查投影/目标类型；receiver/index 保持单次求值，读出值也记录类型。 |
| Tensor/Task/AD 合成操作 | shape 临时数组显式为 Array[Int]、dtype tag 为已检查 enum case；Task/AD 结果来自函数签名。 |
| 类型判别 | LoadTypeId 按指令契约产生 Int。 |

`frontend-type-metadata` 增加生产矩阵和缺失记录拒绝测试，逐项检查记录存在、Cell 捕获、具体函数 complete=true 以及符号泛型的 flag 区别。现有语言/Task/模板/库回归共同覆盖更多实例。此项不实现完整字节码语义 verifier、SSA 或寄存器复用；公共容器与类型 schema 不变，自动缓存 producer key 升为 v16。

### trait bounds 的函数特化（P1-02）

带显式类型参数约束的泛型函数采用特化，不增加隐藏字典/方法表参数。定义处仍检查正文：已绑定 T 的 bound 提供成员签名，静态 Self 替换为 T，不将动态 trait 值的对象安全限制施加给静态 T。泛型转发在符号检查时保留调用，在实参确定后生成具体函数；无约束擦除泛型保持原有共享实现。

定义处把 bound 所选成员冻结为 trait 声明身份和方法名，避免具体类型上同名固有方法/其他 trait 改变语义。符号 Core Member 用 declaration 引用 trait、text 保存成员名，随库声明图重定位；恢复到 checker 适配器时得到限定成员引用。模板格式升为 `mulang-core-templates-v2`，旧 v1 明确要求重建，不增加旧格式兼容支路。私有 checker checkpoint 升为 v10，自动缓存 producer key 为 v18；公共类型 schema 不变。

实例化复用现有具体签名缓存和限制：按泛型定义及具体参数生成 `@bound:` 函数，同一类型重复调用复用已有实例，递归函数在检查正文前预留定义。无源码/无私有 checkpoint 的公共 Core 模板同样可实例化，传递导出后仍能为新类型生成实例。结果推导、Self 返回/参数、成员函数值、闭包、部分应用和多参数不同约束均沿用具体检查及 CodeTypes 生产路径。

具体 receiver 的限定成员绑定直接生成指向实现代码的闭包，receiver 按既有 Cell capture 约定捕获；不执行运行时方法查找。此处“直接”指代码目标在编译期确定，MLBC 仍以已知闭包和现有 Call0 调用，不新增 CallDirect 指令。显式以 trait 值作为 T 时保留既有动态方法绑定和对象安全检查。泛型 impl 的方法本身沿用既有共享方法编译路径，本批不承诺所有方法/整个调用图完全单态化。

实现仍采用 Core→checker 依赖检查适配器，不是纯 Core-to-Core 优化器，也不引入交集约束/完整 trait solver。当前每个参数绑定一个约束；多个参数的不同 trait 身份分别保留，不靠同名成员猜测实现。源码缺方法、bound 实参不匹配或缺少唯一实现时拒绝；类型出口、coherence 和 CodeTypes 检查继续应用于具体实例。

## 5. 模块、缓存与后端边界

所有新生成的 host 字节码必须经过 Core，包括单文件、源码模块、冷缓存、缓存命中后的消费者、库生产和公共库导入后的消费者。已编译库函数继续直接链接，不恢复 Core 再编译。

私有 checker checkpoint 和 module-IR 仍可保留 AST 作为其他声明与重建输入；跨文件泛型正文以独立 CoreTemplateSection 为准。Core 模块的过渡上下文可持有原 CheckResult，供私有快照、声明来源和 device callback 使用；host 表达式/语句发射只读 Core。这一上下文不写入公共 Core 模板格式。

device 编译器当前通过 CheckResult callback 进入 CSIR，维持既有路径；Core 保留 device 声明及 host 调用。AOT 当前消费 MLBC 公共类型，再 lift 到自己的 SSA HIR；本次不改成 Core→AOT，也不把 device CSIR 或 AOT HIR 当成通用泛型模板。

Core 接入不改变公共 MLBC/schema 支持范围。缓存生产者摘要及新 cache key 使旧自动缓存失效。可重建的私有状态只维护当前版本，不新增兼容分支。

## 6. 跨模块符号 Core 模板

已实现独立的 `CoreTemplateSection`（MLBC 可选 section 15），载荷为 `mulang-core-templates-v5`，节点携带源码路径/导入来源；实例化诊断另保存活动调用点/定义点。容器公共版本及公共类型 schema 不变；旧读取器可忽略可选 section，新编译器只读取当前模板版本，版本不匹配或摘要损坏明确要求重建。普通函数仍直接链接字节码。

`core::Template` 保存所属 DeclId、独立 Core arena、根节点及源码范围。函数体、局部绑定结构、类型 recipe、常量参数和 pack 均由 Core 操作表达，不保存源文件文本或私有 checker 数据。符号模板中的类型 recipe 和 `TemplateIndex` 允许等 dtype/shape/常量实参确定后再检查；不能把它们直接当作已经完成检查的可执行 Core。

定义处的函数、构造器和名义类型引用保存 DeclId；当前没有 DeclId 的全局值保存显式 external_symbol，随公共符号表限定名字；局部绑定按词法作用域保留。链接器在声明图合并时同时重定位模板 owner、声明引用及全局符号引用，拒绝相同身份的冲突定义。消费者的同名 helper 不参与定义处引用解析。源模块摘要及编译器 producer key 沿用库依赖/缓存机制，模板载荷另有完整性摘要；模板供给时自动缓存为 v14，类型出口审计后为 v15，变化后重建，不新增旧格式兼容分支。

库生产保存普通泛型及需继续特化的 Tensor/bounds 模板；第一版尚未按内联策略裁剪正文，也未实现按需解码。公共声明导入独立恢复 GenericFunction，即使该模板没有通用字节码符号。

当前实例化路径是：

```text
CoreTemplateSection → 验证 / DeclId 重定位 → 符号 Core
  → Core→checker 适配器 → dtype / shape / const / pack 代入与依赖操作检查
  → 具体函数 → 可执行 Core → MLBC
```

适配器将符号 Core 节点转换为当前 checker 的内部节点，不调用 parser，不读取依赖源码，不恢复私有 checkpoint。参数列表继续使用公共声明构造的 binder 身份，适配器校验参数名字和数量，只补入正文。具有私有 checkpoint 的导入也从 Core section 补正文；移除私有 section 后仍可生成此前未编译的新实例。

这是通过现有 checker 完成依赖类型检查的明确过渡边界，不是纯 Core-to-Core 特化器。普通可擦除泛型保持通用实现调用；本次不新增全语言单态化、trait 能力证据、跨模块内联或 AOT Tensor 支持。既有 Tensor 实例缓存继续按具体签名复用，嵌套模板可递归请求其他模板实例。导出消费者库时保留传递模板，后续消费者仍可生成新 shape。

缺少必须的正文时沿用 `Missing template body ... rebuild` 错误；损坏、未知模板版本、未解析声明或冲突定义均明确失败。编译期类型错误仍在实例化时报告，不从签名伪造实现。

## 7. 验收与演进

本次交付：独立 Core 数据模型、lowering/验证/打印、函数目录、所有 host codegen 入口的强制接入；现有语言、求值顺序、闭包、泛型/Tensor、库与缓存回归保持。增加直接 Core 正负例，验证后端确实消费 Core，并拒绝损坏节点/类型/操作事实。

后续分别实现直接 Core 依赖检查/特化、符号能力证据、Core-to-Core 优化、显式 capture，以及按需的 Core→其他后端。每项独立验收。编译时间收益须分别测冷编译、依赖命中、新特化及峰值内存；不得由增加 IR 层数推导性能结论。

只运行 C++ `frontend-*` 与相关直接 VM/AOT 测试；不运行自举或全量 CTest。

2026-11-18 首版验证：重建 C++ CLI 与全部前端测试目标，`ctest --test-dir build/vm -R '^(frontend-|aot-scalar$)' --output-on-failure` 为 **20/20 通过**（19 项前端加直接 aot-scalar）。另外验证 `--print-core` 文件冷/暖缓存输出一致、stdin 可用、类型错误拒绝。未进行编译时间对比或自举验证。

2026-11-18 跨文件模板验证：重建 C++ CLI 和全部前端测试目标后，同一筛选命令 **21/21 通过**（20 项前端加 aot-scalar）。新增 `frontend-core-templates-cli` 覆盖无依赖源码、无私有 checkpoint、普通泛型、F32/F64、新 shape/pack/多维 shape、嵌套模板、私有 helper/全局值与调用者遮蔽、名义类型构造、双库正反链接顺序、冷暖消费者、传递导出后新实例，以及缺正文/错误版本/摘要损坏/实例类型错误。后续补充的函数值、部分应用以及替换依赖产物后的暖缓存失效专项也通过。保留原 Core/AST 分离验证。未运行自举，未测量编译时间收益。

2026-11-18 类型出口审计验证：重建 C++ CLI 和全部前端测试目标，`ctest --test-dir build/vm -R '^(frontend-|aot-scalar$)' --output-on-failure` **22/22 通过**（21 项前端加 aot-scalar）。新增 `frontend-type-exit` 验证嵌套失败状态、不可达临时类型、合法泛型/动态维度、失效 binder、循环类型图、非法 Self、原始错误保留、Core 篡改及公共类型/完整与不完整 CodeTypes。泛型构造器别名的多次异型调用另有直接 VM 回归。未运行自举。

2026-11-18 P0-04a 验证：C++ CLI 与全部前端测试目标重建后，`ctest --test-dir build/vm -R '^(frontend-|aot-scalar$)' --output-on-failure` **22/22 通过**（21 项前端加 aot-scalar）。扩展 `frontend-type-metadata` 生产矩阵，要求具体代码 complete=true、符号泛型记录非空，并检查缺失定义的生产器诊断。现有 Tensor/Task/AD、跨库实例化及缓存回归全部通过；未运行自举。

2026-11-18 bounds 函数特化验证：重建 C++ CLI 与全部前端目标后，`ctest --test-dir build/vm -R '^(frontend-|aot-scalar$)' --output-on-failure` **26/26 通过**（25 项前端加 aot-scalar）。新增字节码检查具体实例无 BindMethod/隐藏参数、同型复用且 CodeTypes complete=true，显式 trait 实例保留动态绑定；CLI 验证源码、带/不带 checkpoint 的独立库、正反链接、冷暖缓存、传递库新类型、Self/结果推导、同名成员消歧、函数值/部分应用/闭包/递归/泛型转发及错误拒绝。当前 Core 模板 v2、私有 checkpoint v10、cache v18；旧模板/私有产物需重建。未运行自举。泛型 impl 方法共享代码与全调用图单态化的边界如上。

P1-06：Core 的 EnumParameter / ConstantExpression 保存声明身份及静态表达式 recipe，实例化后折叠整数/enum 比较、展开列表 pack，再产生可执行 Core。EnumDomain/EnumValue/EnumSet 是编译元数据，禁止在运行时值类型位置使用。dtype() 与 Tensor native/AD 描述统一为 String，不保留旧 enum tag ABI；跨库格式/迁移要求见 [常量泛型](constant_generics.md)。

### P1-03 match 类型绑定

`PatternTypeBind` 的 type 保存模式输入，declared_type 保存 checker 验证后的精确目标；TypeRef 子节点同样携带该目标，Core 验证两者一致及可判别性/成员关系。结构模式从 Union 选择成员时也携带明确目标，后端只消费这些证据。运行时 TEST_TYPE 产生 Bool，新绑定通过独立具体类型的 Mov/Cell 定义保存原值；原 Union 寄存器不改类型。私有 checkpoint v12、模板 v4、缓存 v21；公共 schema 8 不变，带类型测试指令的 MLBC 使用 1.7。

### P1-04 Union 公共方法

Core 保留 CheckedUnionDispatch：公共签名、Self 参数/结果、共享派发/身份比较策略和各成员方法证据。checker 出口与 Core 入口均验证覆盖、类型、参数形式及方法引用，codegen 不重新猜测签名。绑定 wrapper 保存接收者快照，Self 耦合调用先判别再使用具体类型临时值；共享方法查找不要求恢复擦除泛型。新增 MLBC 1.8 FAIL 指令处理普通方法的 Self 不匹配；所有 wrapper 完整生成 CodeTypes。见[专项设计](union_methods.md)。
