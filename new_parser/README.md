# Mulang 前端

词法分析、语法分析、AST、模块链接、名称解析和类型检查均由 Mulang 实现，供 [Mulang 编译器](../new_compiler/README.md) 直接调用。阶段间传递内存中的节点与类型 arena。旧 OCaml 实现及宿主适配器已移除；历史 parser AST、链接 AST 和类型检查结果固化在 `test/mulang/fixtures/` 中，由 `tau test` 验证。

> **2026-11-02 冻结说明**：当前阶段 [C++ 前端](../frontend/README.md) 是唯一活跃的 golden 实现，负责新类型规则、语法、负例和诊断。`new_parser/` 临时冻结，不接收新特性或类型修复，只保留现有构建、执行路径和冻结基线；语言 spec 完全成熟后再按迁移台账恢复自举。新语法在自举恢复前只保证 C++ check 语义，不保证默认 `bin/mlc` 可执行。

## Data、enum 与联合类型

已接入 `type / record / data / enum` 分工：type 始终是透明别名；旧和类型声明改用 data，内部 AST / 类型报告继续复用 SVariantDef / Variant；enum 只有无载荷、非泛型 case，每个 case 同时引入独立类型，允许单值用于所属 enum 位置。enum 的类型和构造器均支持模块导出及导入别名。data / enum 为声明上下文关键字，data 等名字仍可用于字段、参数及局部值。

```mulang
data Option[T] = None | Some { value : T };
enum DType = F32 | BF16;
type Num = Int | Float | Double;
val exact : F32 = F32();
val general : DType = exact;
val numbers : Array[Num] = [1, 2.5f, 3.0];
```

联合类型扁平化、去重、按成员集合比较；单成员归约，不增加数值转换或对象包装。显式泛型实参支持 union 和 enum case 类型；上下文 Array / Tuple 字面量逐项按声明类型检查，但既有容器值不能协变赋值。带联合或 enum 元素的 new Array 必须显式提供初值。泛型正文验证及更完整的联合约束推导仍有原有边界，不宣称已经完成类型系统专题中的全部可靠性工作。

类型测试、类型绑定模式及分支收窄语法按用户决定暂缓；未收窄的联合不开放数值运算或基础相等比较。enum / case 方法与 trait 实现也明确拒绝，待相关规则定稿。回归入口为 `bin/tau test --test types`。

## 基础词法与表达式

已实现 [语言规范](../doc/mulang_spec.md) 第 1.4、1.5、9.4、13.1 节：三引号原样字符串、Int 数字分隔符及十六 / 二进制、数组 / tuple 字面量尾逗号、后置条件表达式。

新整数写法在 lexer 中归一化为十进制 INT token，常量泛型复用同一表示；历史字面量范围检查暂时保留，完整 64 位边界尚待语言设计决定。原样字符串复用 EString，保留源码字节。条件表达式使用 EConditional(condition, true_branch, false_branch)，名称改写和 JSON 序列化保留完整子树，checker 检查 Bool 条件并向两分支传递期望类型。没有期望类型时，具体分支类型须相同，不搜索公共 trait。

前端回归直接验证 token、AST、JSON、表达式类型和诊断位置；`bin/tau test --test spec` 验证完整 CLI / VM 链路。其他规范缺口及后续顺序见基础规范第 16 节。

## 类型检查

```sh
bootstrap/build.sh
bin/mlc --check examples/fact.ms
bin/mlc --check new_parser/check_main.ms
bin/mlc new_parser/tests/generic_frontend.ms
bin/mlc new_parser/tests/const_generics.ms
bin/tau test --test frontend
bin/tau test --test modules
```

当前支持 Int/Float/Double/Bool/String/Unit、Tuple、Array、数组迭代器、`_` 类型兼容、普通类型别名、变量可变性与初始化状态、分支/循环、extern、普通函数、返回类型推断、带返回注解的递归、部分应用、闭包、lambda 上下文推断，以及内建运算符和数值转换。

类型参数化别名支持 `type Identity[T] = T;`、多参数、Array/Tuple/函数类型、嵌套别名应用、参数遮蔽和跨模块导入别名；例如 `type Values[T] = Array[Identity[T]];`。声明时检查参数重名和正文中的类型引用，使用时检查参数数量及种类并替换实际类型。普通与泛型别名均保留声明 AST，在使用处按当前上下文展开，与 golden 的别名重定义规则一致，并检测循环展开。别名也支持整数参数与 `Int...` 参数包，展开规则见下文。Tuple 类型沿用现有语法，类型参数需写为 `Tuple[(A),(B)]`。

非泛型 record 支持字段类型与重名检查、位置/命名构造参数、字段访问和可变字段赋值、名义类型区分、`implement`、`Self`、绑定方法、方法部分应用、运算符重载、`__setitem__` 及自定义迭代协议。record 不提供隐式默认值；例如 `new Array[Box](2)` 需要显式的元素初值。方法正文在链接和顶层检查完成后统一检查，未调用的方法同样会检查参数、变量和返回类型；同一实现中的方法可以互相调用。方法访问沿用原类型规则：省略返回注解时，公开签名为 Unit，绑定方法保留返回函数的嵌套类型。

类型参数化 record 支持 `record Box[T] { var value : T }`、多参数、显式 `Box[Int](42)` 及从构造字段推断的 `Box(42)`；推断遍历 Array/Tuple/函数和嵌套名义类型，并展开泛型别名，重复出现的参数必须一致。字段访问、赋值和 record 模式绑定按接收者的实际类型参数实例化，支持跨模块的限定类型与构造器导入别名。无法从字段推断的参数需显式提供，例如 `record Empty[T] {}` 只能用 `Empty[Int]()` 构造。构造及字段实例化检查参数个数；未使用字段的名义类型注解沿用 golden 的现有规则。

非泛型 variant 支持递归载荷类型、位置/命名构造参数、构造器重名检查、零字段构造器调用，以及有载荷构造器作为函数值及部分应用。直接构造必须提供全部字段，零字段构造器仍需写 `None()`。variant 可以定义 `implement` 方法及运算符重载，载荷字段通过 match 绑定后访问。match 同时支持 variant 和 record，检查构造器所属类型、重复分支、字段与绑定名、穷尽性及返回类型；支持字段重命名、省略不需要的字段、嵌套匹配和导入别名。

泛型 variant 支持递归 `List[T]`、显式构造类型参数、从载荷推断类型参数、构造器函数值和部分应用；match 绑定按 scrutinee 的实际类型参数替换载荷类型。与 golden 一致，无法从载荷推断的参数为 `_`，因此 `None()` 可赋给 `Option[Int]`，裸 `Some` 的函数签名也包含 `_`；`Some[Int]` 则提供具体签名。原有零字段构造器必须调用及直接构造字段完整性的规则继续适用。

泛型 `implement Box[U]` 和 `implement List[T]` 支持实现局部参数名、`Self`、方法签名替换、绑定方法、部分应用及现有重载协议。接收者建议写 `self : Self`；显式名义接收者沿用 golden 的结构规则，例如 `self : Box[(U)]`。方法正文在最终模块上下文中检查，泛型参数使用 `_` 占位；具体接收者实例化公开签名，不另做逐实例正文检查，因此这不是对所有实例的完整证明。

泛型函数支持 `id[Int]` 作为函数值、显式或推断的类型参数、部分应用及两遍 lambda 上下文推断。先从非上下文 lambda 的实参收集参数，再给未注解的 lambda 提供已知上下文并继续推断。声明检查参数重名、类型引用和签名，调用检查实例化后的参数类型。省略返回注解时沿用 golden 的注解式返回推断；它仅使用参数、字面量和已有表达式规则，不分析局部变量声明、函数调用或字段访问。泛型函数正文沿用 golden 的登记行为，不在这一阶段逐实例检查；这类返回值建议显式注解。

泛型函数值和部分应用现支持延迟推导：后续调用、管道输入和具体函数类型注解可以补齐未确定的实参，例如 `input |> dot(weights) |> sigmoid`。已保存的部分应用及其别名共享一个单态推导结果，绑定实参按原求值顺序捕获一次；未解参数在检查结束时报错，不退化为 Unknown。Tensor 模板在具体实例处检查正文，matmul 方法及自由函数保留两侧外维，静态内维不匹配在编译时拒绝，动态内维保留运行时检查。规则及完整例子见 [Tensor 设计](../doc/design/tensor.md)。

trait 支持普通及泛型声明、record/variant 的 trait 实现、实现方法完整性、参数可变性与类型签名一致性检查，以及名义值到 trait 类型的转换。trait 值上的方法访问检查对象安全性：显式参数不能包含 `Self`，返回值只允许直接的 `Self`，不能嵌在组合类型中。trait 方法、返回 `Self`、泛型 trait 参数及跨模块导入均由差分和执行测试覆盖。

match 的状态合并保留既有的初始化规则：外层变量不会仅因所有 case 都赋值而被判为已初始化。普通上下文中的模式变量行为由固定矩阵验证；延迟检查方法正文时，同名模式绑定和块内声明在分支内遮蔽外层值，合并时恢复外层绑定，防止最终全局环境污染方法局部作用域。

常量泛型支持 `N : Int` 与类型参数混合，整数值参与 record/variant/trait 的名义类型区分；例如 `Box[2]` 与 `Box[3]` 不兼容。构造器和泛型函数要求显式提供常量实参，沿用 golden 的行为，不从值或形状反推整数。类型别名、嵌套名义类型、字段和 match 绑定、构造器函数值、部分应用、方法及 trait 签名均保留并替换整数参数；实现局部参数可改名。整数参数不能出现在类型位置，实参会检查数量与种类。未使用字段的名义类型注解仍沿用 golden 的宽松规则，字段/方法实例化时再绑定参数。

上述常量推导限制不包含已实现的 Tensor 模板路径：它可以从 Tensor 的 dtype 和 shape 推导维度及尾包，并在部分应用期间保留未解维度；一般数值实参仍不会自动转为类型中的整数常量。

`Shape : Int...` 支持尾部参数包，接收零个或多个整数，使用 `Shape...` 在泛型实参列表中展开；例如普通 record 的别名 `type Wrapped[T,Dims : Int...] = Buffer[T,Dims...];` 和 `identity[Int,2,3](buffer)`。别名展开、函数签名和 trait 兼容性保留包中每个整数的顺序。包只能在绑定时处于最后一个参数位置，不能把包当成单个整数或类型使用。空包可写在带类型参数的应用中，如 `Buffer[Int]`；仅有包的类型别名可用 `Alias[]`，表达式语法不支持空下标列表。普通 implement 方法的尾包绑定已支持零项、一项和多项。

部分边界保留 golden 的现有行为：类型注解允许负整数字面量；表达式中的显式泛型实参目前只接受整数及 `0-N` 形式，不接受一元负号或一般常量表达式。整数参数不作为正文中的运行时变量；普通泛型函数正文仍只登记，泛型方法正文用 `_` 和整数零（包使用单个零）进行抽象检查，不逐实例检查。内建 Tensor 的维度要求非负，其泛型函数按后文所述逐实例检查。

类型错误退出 1，参数错误退出 2；尚未实现的 AST 特性仍保留独立的 `Unsupported feature` 退出 3，不自动退回 OCaml。检查成功无输出且退出 0。`--check` 不与代码输出选项组合使用。现阶段类型错误消息不保证与 golden 的措辞相同。

checker 已能检查自身完整模块图，包括 parser、linker、checker 的方法正文。Mulang VM 后端直接消费表达式类型表，可处理经泛型别名注解的 record 字段访问。既有泛型正文检查边界仍保留，上述迁移不引入逐实例检查。

固定参考数据导出时，为普通及 trait 实现的方法构造等价普通函数，类型参数以 `_` 替换，整数参数和包以零替换，用历史参考实现的函数检查逻辑验证正文。当前测试直接检查这些固定结果。

## 构建与验证

构建只需要 CMake、C++17 和 POSIX 工具：

```sh
bootstrap/build.sh
bin/mlc examples/fact.ms
MULANG_CLASSPATH=.:stdlib bin/mlc examples.fact
bin/tau test
ctest --test-dir build/vm --output-on-failure
```

`bootstrap/build.sh` 从字节码种子连续生成两轮完整编译器并比较字节，再生成 CLI 和 Tau。编译与测试不需要 Python。

需要独立 parser JSON 输出时，可以直接编译并运行 Mulang 入口：

```sh
bin/mlc --write-bytecode build/bootstrap/parser.mlgb new_parser/main.ms
build/vm/mulang-vm build/bootstrap/parser.mlgb < examples/fact.ms
```

`MULANG_VM` 覆盖 VM 路径，`MULANG_EXT_PATH` 指定 native 扩展。原始 parser 需要 `std.string` 和 `std.io`；完整前端还使用 `std.fs`。错误的行列从 1 开始，列按 UTF-8 字节计数。

## 重复构建

```sh
bootstrap/build.sh
cmp build/bootstrap/compiler-stage1.mlgb build/bootstrap/compiler.mlgb
```

完整产物验证自举固定点；选定的简单程序保留历史 MLBC 字节布局回归。parser 的 AST 和模块名称改写分别由 `frontend` 与 `modules` 测试入口验证。

## Mulang 接口

```text
import new_parser.parser as parser;

val result = parser.parse("val answer = 6 * 7;");
if (result.error == "") {
    print(parser.to_json(result));
} else {
    print(result.error);
    print(result.line);
    print(result.column);
}
```

直接使用上述模块时，把仓库根目录和 `stdlib` 加入 `MULANG_CLASSPATH`。`run.py` 运行的是已链接的字节码，不需要加载 `.ms` 模块。

Mulang 侧用 `new_parser.linker.link(mode, input, roots)` 完成链接，`mode` 为 `"file"` 或 `"module"`，`roots` 是有序的模块搜索根目录。文件入口会检查声明与路径并推导入口根目录，依赖优先搜索当前模块的根目录，再搜索配置的根目录。缓存和循环检查按模块名进行，输出按依赖先于使用者的顺序展开，保留原实现的名称改写、遮蔽和错误语义。

## 文件与 AST

- `lexer.ms`、`parser.ms`、`ast.ms`：token、递归下降 parser、位置和 AST arena。
- `linker.ms`、`link_support.ms`：模块搜索、缓存、导出、作用域、名称改写和长度帧。
- `typechecker.ms`、`type_support.ms`：类型 arena、作用域、初始化分析、泛型、match、方法及 trait 校验。
- `main.ms`、`link_main.ms`、`check_main.ms`：独立 parser、linker 和 checker 协议入口。
- `run.py`：可选 parser JSON 启动辅助程序。
- `tests/*.ms`：variant、泛型别名/record/variant/函数/trait、整数参数和参数包示例。
- `../test/mulang`：Mulang 测试、固定参考数据和前端批量测试程序。

`ParseResult` 的 `nodes` 是节点表，`root` 是根节点索引。节点包含 `tag : String`、`text : String`、`children : Array[Int]`。子节点用索引引用，后续阶段可以直接遍历，不必先序列化。节点表中可以存在不可达的中间节点，遍历应从 `root` 开始。

JSON 中每个节点表示为 `[tag, text, children]`，例如：

```json
["EInt", "42", []]
```

AST 的表达式、语句和类型标签对应 历史 AST schema，例如 `EBinOp`、`SDef`、`TFuncType`。名称和运算符放在 `text`，其他参数按原构造器顺序放在 `children`；列表和可选值分别用 `List`、`Some`、`None` 包装。参数、字段、方法等使用 `Param`、`Field`、`Method`、`MethodSig` 等辅助标签。节点标签与字段由固定 AST 样本逐节点验证。

数值字面量保留源码拼写，包括前导零和浮点后缀；差分测试只对这些拼写做数值归一化。整数字面量保留既有的有符号 63 位范围。原始 `parser.parse` 只解析单个源码字符串；`linker.link` 会加载导入文件并解析名称。独立编译入口的类型检查和 trait 实现一致性检查均由 Mulang 完成。

Mulang 侧 `typechecker.check(linked.tree)` 返回 `CheckResult`，保留输入 AST、独立的类型 arena、全局绑定和按输入节点索引记录的表达式类型。成功的 JSON 检查报告使用 `mulang-check-v1` 版本，包含 `ast` 和 `globals`；每个绑定表示为 `[名称, 类型, 可变标记, 初始化标记]`，标记为 0/1，基础及组合类型表示为 `[标签, 子类型列表]`。例如 Int 为 `["Int",[]]`，`Int -> Int` 为 `["Func",[["Int",[]],["Int",[]]]]`；record 表示为 `["Record",["限定类型名",参数类型...]]`，例如 `Box[Int]` 为 `["Record",["Box",["Int",[]]]]`；无类型参数时仍为 `["Record",["限定类型名"]]`。variant 和 trait 使用相同的类型参数布局，标签分别为 `Variant` 和 `Trait`；例如 `Option[Int]` 为 `["Variant",["Option",["Int",[]]]]`。整数名义实参使用 `["ConstInt",整数]`，例如 `Buffer[Int,2,3]` 为 `["Record",["Buffer",["Int",[]],["ConstInt",2],["ConstInt",3]]]`；包在输出前展开，不输出未绑定参数或包节点，整数标签只允许出现在名义实参位置。模块内同名名义类型由链接后的限定名区分。递归载荷结构保留在原 AST 声明中，类型报告仅引用类型名，不递归展开。表达式类型保留在 Mulang 内存中，供 Mulang 后端直接消费。错误报告使用 `kind:"type"` 或 `kind:"unsupported"` 与模块、语法错误区分。正常使用 `bin/mlc --check FILE|MODULE`；语言接口为 `typechecker.check(linked.tree)`。

AST JSON schema 沿用原始 parser 的结构，已链接 AST 移除模块指令并把依赖中的顶层声明改为限定名称。模块错误表示为 `{"kind":"module","error":"..."}`，源码语法错误继续包含 `error/line/column`。完整前端的输入配置使用 `mulang-link-v1` 长度帧：依次编码版本、入口模式、入口路径或名称、搜索根目录；每个字段为 UTF-8 字节长度、换行、原始字段内容。它允许路径本身包含换行、引号或中文，与输出 AST 的 JSON 协议独立。

当前语法覆盖既有语言语法及新增 data / enum / 联合类型的声明、泛型类型与常量参数、record、variant、trait/implement、模块、模式匹配、lambda、循环、调用、下标、字段、赋值和运算符。新增语法均按数据类型规范接入，不为迁就编译器实现另加语言能力。

## 迁移与兼容边界

旧参考实现的语义结果已固化为测试数据，包括类型与常量参数、参数包、运算符、返回类型、match、方法和 trait。新增行为应补充独立预期值并运行 `bin/tau test`，不再从当前实现自动生成预期结果。泛型正文的逐实例检查仍是独立的类型系统工作。

内建 Tensor 首版已接入，类型 arena 使用 Tensor / DynDim，dtype 是 std.tensor 的 enum case 类型。含 Tensor 签名或 intrinsic 的泛型函数按需特化、检查实例正文，CheckResult.tree 包含后端所需的具体声明，原始 linked.tree 保持不变；生成节点使用内部 TResolvedType / ETensorIntrinsic，不是新增源码语法。其它泛型正文的检查边界仍按类型系统文档记录。细节见 [Tensor 设计](../doc/design/tensor.md)。
