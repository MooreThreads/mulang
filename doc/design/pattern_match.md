# Mulang Pattern Matching Design

本文定义 Mulang 模式匹配的扩展方案，作为解析器、类型检查器、公共 IR 和后端重构的依据。

- 状态：第 4.1.1—4.1.3 节的通配、字面量、嵌套构造器和 tuple 模式，第 4.2 节的 match 表达式，以及第 7.4 节的同构造器多 case、字段覆盖与确定不可达时报编译错误的规则已确定，待实现；保留现有 match 语句的结论也已确定。guard、顶层整值绑定、其他模式扩展及其分析方案仍为设计草案，不能因本文列出就视为已采用。
- P1-03 已交付 `case name : Type` 类型绑定及分支具体操作，见第 4.5 节；不引入 is 或条件类型推理。无约束的裸名字整值绑定、GADT 及完整泛型反射不随之开放。
- 历史对照基线：`5bb4bf3`；当前匹配实现以 Mulang 的 parser / typechecker / codegen 为准，旧 OCaml 工具链与 Python 后端已退役。
- 本文由 AI 辅助编写，并对照现有实现检查。
- 基础语法见 [mulang_spec.md](../mulang_spec.md)，执行格式见 [bytecode_spec.md](../bytecode_spec.md)。本文不修改已经发布或生成的字节码格式。
- 声明语法与构造规则见 [type / record / data / enum 规范](data_types.md)：和类型写作 `data Name[params] = Ctor | ...;`，构造器不引入子类型；enum 是编译期常量域，不创建值类型或子类型。data 构造器匹配、递归模式及 match 表达式已实现。本文当前实现示例使用 data；旧 type 和类型的迁移入口见数据类型规范第 9 节。

## 1. 目标与范围

目标是让模式匹配能够直接表达函数式的数据分类、解构和结果计算，并为 VM 和可能的后续执行后端提供一致语义。

后续实施规划如下；第 2 项、第 1 项中的通配、字面量、递归命名字段构造器和 tuple 模式，以及第 3 项中的同构造器多 case 与第 7.4 节的覆盖和不可达规则已确定，其余扩展的采用范围仍需逐项审议：

1. 递归 Pattern：通配、绑定、字面量、命名字段构造器和 tuple。
2. 有结果类型的 match 表达式，同时兼容已有 match 语句。
3. 穷尽性和不可达分支分析，支持同一构造器的多个 case。
4. Bool guard、确定的分支尝试顺序和作用域。
5. 独立匹配决策 IR，再降低为通用控制流。

联合类型所需的受限类型测试模式独立见第 4.5 节。第一版不实现自定义 `unapply`、序列模式、GADT、pattern alternative、别名模式、let 解构或任意值块表达式。这些能力不应成为基础匹配实现的前置条件。

## 2. 当前实现及限制

当前 AST 只包含：

```text
Pattern = Constructor(name, [{ field_name, binding_name }])
MatchCase = { pattern, body: statements }
Statement = ... | SMatch(scrutinee, cases)
```

因此目前支持：

```mulang-current
data Option[T] = None | Some { value : T };

def read(value : Option[Int]) : Int {
    match value {
        case None => return 0;
        case Some { value = x } => return x;
    }
}

print(read(Some(42)));
```

当前能力与目标差距：

| 项目 | 当前实现 |
|---|---|
| scrutinee 类型 | record / variant |
| 字段 pattern | 只能绑定变量或重命名，不能嵌套 |
| case 范围 | 一个构造器最多出现一次 |
| 覆盖检查 | 检查构造器名单是否齐全，非穷尽为类型错误 |
| 返回结果 | match 本身是语句，分支需显式 return 或更新外部变量 |
| VM lowering | scrutinee 求值一次，读取 type_id，生成比较、字段读取和跳转 |
| 最后分支 | VM 不再测试构造器，依赖前端已经证明穷尽 |
| Python 后端 | 已退役，不属于当前执行与验收路径 |
| 自举类型检查器 | 已支持 SMatch 的 record / variant 检查、字段绑定与构造器穷尽检查；扩展模式及 match 表达式仍待实现 |

当前来源为 [parser.ms](../../new_parser/parser.ms)、[typechecker.ms](../../new_parser/typechecker.ms) 和 [codegen.ms](../../new_compiler/codegen.ms)。旧 ast.ml / typechecker.ml / vm_backend.ml / python_backend.ml 仅为对照基线历史路径。

不能仅放宽 parser 就宣布支持新模式。类型检查、覆盖分析、作用域、AST 桥接、捕获分析和所有执行后端必须共同更新。

## 3. 与 Scala 的关系

参考 Scala 的三项核心设计：

- match 是有结果类型的表达式。
- Pattern 是可以递归组合的结构。
- 覆盖分析和匹配计划独立于最终代码生成。

Mulang 保留自己的命名字段形式 `Ctor { field = pattern }`，以及封闭 variant 非穷尽时直接报错的策略。无需为匹配先引入 Scala 的 class/object 层次、完整子类型系统或提取器返回值协议。

参考资料：

- [Scala pattern matching](https://docs.scala-lang.org/tour/pattern-matching.html)：表达式、guard 和基础模式。
- [Scala 3 extractors](https://docs.scala-lang.org/scala3/reference/changed-features/pattern-matching.html)：后续 unapply 设计参考。
- [Scala PatternMatcher](https://github.com/scala/scala3/blob/main/compiler/src/dotty/tools/dotc/transform/PatternMatcher.scala)：Match → Plan → 优化 → Tree。
- [Scala Space](https://github.com/scala/scala3/blob/main/compiler/src/dotty/tools/dotc/transform/patmat/Space.scala)：覆盖空间分析。

## 4. 目标源码语法

### 4.1 Pattern

本节列出已确定的结构模式摘要，具体规则见第 4.1.1—4.1.3 节。裸名字在不同模式位置的含义受下述名字解析规则约束；顶层整值绑定仍待决定。

```ebnf
pattern ::= "_"
          | literal
          | "-" int_literal
          | qualified_name [ "{" [ pattern_fields ] "}" ]
          | "(" pattern ")"
          | "(" pattern "," [ pattern { "," pattern } ] ")"

qualified_name ::= ID { "." ID }
pattern_fields ::= pattern_field { "," pattern_field }
pattern_field  ::= ID [ "=" pattern ]
```

`literal` 初版包括 Int、String、Bool 和 Unit。Float / Double 字面量模式暂缓，避免在 NaN、正负零和跨后端浮点语义尚未稳定时增加覆盖规则。数值负号只用于字面量，不在 pattern 中执行任意表达式。

| 形式 | 含义 |
|---|---|
| `_` | 匹配任意值，不绑定名字 |
| `x` | 在字段或 tuple 元素位置绑定该分量；顶层 `case x` 整值绑定仍待决定 |
| `0`、`"ok"`、`true`、`unit` | 内建字面量匹配 |
| `None` | 已解析的零字段构造器模式 |
| `Some { value = x }` | 匹配构造器并递归匹配字段 |
| `Some { value }` | 上一形式的同名绑定简写 |
| `Some { value = _ }` | 忽略指定字段的值 |
| `Point { x = 0 }` | 只约束 x，省略的字段视为通配 |
| `(x, _)` | 固定 arity 的 tuple 模式 |
| `(x,)` | 单元素 tuple 模式；`(x)` 仍是分组 |

字段 pattern 不要求列全字段，但字段名不能重复，包括重复字段绑定到不同变量的情况。一个 pattern 内绑定名字必须唯一，初版不支持通过重复变量名表达相等约束。

构造器通过符号解析识别，不依赖首字母大小写。字段模式右侧或 tuple 元素位置的裸名字若解析为构造器，按构造器模式处理；否则创建新的局部绑定，可以遮蔽外层名字。顶层裸名字目前须解析为构造器，新增顶层整值绑定仍待决定。字段简写中的名字始终是字段名和新绑定名。不通过模式名字读取同名外部变量进行常量比较；guard 尚未采用。

带字段块或模块限定前缀的名字必须解析为构造器，不能创建带点号的变量绑定。

非零字段构造器的裸模式沿用当前语义，表示忽略全部字段。限定构造器名如 `option.Some { value = x }` 需解析为导出构造器符号；不得按运行时对象成员读取处理。

### 4.1.1 通配符 `_`

**已确定的语言规则，待实现。** match 语句与 match 表达式均支持以下两种通配形式：

```mulang-design
data Option[T] = None | Some { value : T };

val present = $option : Option[Int] => match option {
    case Some { value = _ } => true;
    case _ => false;
};
```

- 顶层 `case _` 接受被匹配表达式静态类型中的任意值，不创建绑定；按源码顺序选择首个匹配分支，因此它接住此前分支尚未覆盖的值。
- 字段模式中的 `field = _` 忽略对应字段的值，不创建绑定、不增加该字段的值约束；外层仍须匹配指定 record / data 构造器，字段名仍须存在且不能重复。例如 `Some { value = _ }` 不能匹配 None。
- `_` 不创建可读取的名字，同一模式可以出现多个 `_`，不构成绑定重名，也不要求被忽略的值相等。
- 被匹配表达式仍恰好完整求值一次；忽略值不跳过构造该值所需的计算、副作用或错误。未选中分支的 body / 结果表达式不执行。
- 顶层 `_` 覆盖该静态类型的所有值；构造器字段中的 `_` 不缩小该构造器的覆盖范围，因此可以与其他构造器分支共同满足已有的穷尽要求。

顶层 `_` 与命名字段中的 `field = _` 已确定；第 4.1.3 节进一步允许在 tuple 元素和嵌套结构位置使用 `_`。字面量模式由第 4.1.2 节规定；通配分支之后确定不可达的 case 按第 7.4 节报编译错误。这些规则不引入 guard 或表达式占位符 lambda。

仅含通配符扩展的模式语法为（含字面量的完整已定范围见第 4.1.2 节）：

```ebnf
pattern ::= "_" | ID [ "{" [ pattern_fields ] "}" ]
pattern_fields ::= pattern_field { "," pattern_field }
pattern_field ::= ID [ "=" (ID | "_") ]
```

### 4.1.2 字面量模式

**已确定的语言规则，待实现。** match 语句与 match 表达式支持 Int、String、Bool、Unit 字面量模式，包括负整数字面量；暂不支持 Float / Double 字面量模式。

```mulang-design
val description = match status {
    case 0 => "idle";
    case 1 => "running";
    case _ => "unknown";
};
```

- 字面量可直接作为 case 模式，也可用于命名字段、tuple 元素及嵌套结构；各位置按其静态类型检查，外层仍须满足第 4.1.3 节的结构约束。
- 字面量类型必须与所匹配值的静态类型一致，允许现有透明别名归一化，不做隐式数值转换或字符串转换。Int / Bool 按值比较，String 按内容比较，`unit` 匹配 Unit 唯一的值；比较不调用自定义方法。
- 负整数字面量写作 `-42` 等形式；负号只用于整数字面量，不在模式位置执行任意表达式。整数文本范围与普通表达式沿用相同约束，不另行扩大可接受范围。
- String 字面量沿用基础规范的字符串词法及转义规则，按解析后的内容匹配，不提供格式化、正则或插值匹配。
- 按源码顺序选择首个匹配分支。被匹配表达式仍恰好求值一次，只有选中分支执行，表达式分支结果类型仍遵循第 4.2 节。
- 匹配必须穷尽：Bool 的 true / false 两个分支、Unit 的 unit 分支可以覆盖完整类型；Int / String 的有限字面量分支须增加 `_` 兜底。构造器字段的字面量约束只覆盖该字段的相应值，不能把覆盖部分字段值误判为覆盖整个构造器。
- `case name` 不表示读取同名外部变量后按其值比较；现有构造器名称与字段绑定规则保留，新增整值绑定仍待决定。本次不增加常量名模式、guard 或任意表达式模式。

仅含通配和字面量扩展的模式子集摘要如下；递归结构模式见第 4.1.3 节：

```ebnf
pattern ::= "_" | literal_pattern | ID [ "{" [ pattern_fields ] "}" ]
pattern_fields ::= pattern_field { "," pattern_field }
pattern_field ::= ID [ "=" (ID | "_" | literal_pattern) ]
literal_pattern ::= int_literal | "-" int_literal | string_literal
                  | "true" | "false" | "unit"
```

这里的 `int_literal` 为无符号的整数字面量 token，`string_literal` 使用基础规范已确定的字符串形式。确定不可达的 case 按第 7.4 节报编译错误；扩展覆盖分析的具体实现方案继续单独讨论。

### 4.1.3 嵌套构造器与 Tuple 模式

**已确定的语言规则，待实现。** match 语句和 match 表达式支持递归组合的 record / data 命名字段模式及固定长度 tuple 模式。例如：

```mulang-design
data Option[T] = None | Some { value : T };

val describe = $observation : Option[Tuple[Double, Double]] => match observation {
    case Some { value = (position, velocity) } => "ready";
    case None => "missing";
};
```

record / data 构造器可以出现在字段子模式中，tuple 模式也可以递归包含构造器或其他 tuple：

```mulang-design
record Observation { position : Double, velocity : Double }

val position_or_zero = $input : Option[Observation] => match input {
    case Some { value = Observation { position, velocity = _ } } => position;
    case None => 0.0;
};
```

确定的规则为：

- 每个子模式按当前位置的静态类型检查；record 必须是该名义 record 类型，data 构造器必须属于该 data。泛型字段类型由被匹配值的具体类型实参确定；此规则本身不产生运行期泛型类型测试或 GADT 等式。联合位置的成员选择与受限类型测试另见第 4.5 节。
- tuple 模式要求该位置的静态类型是 Tuple，元素数量必须完全一致；类型或数量不符为编译错误，不进行可迭代对象解包或运行时长度试探。`(x,)` 是单元素 tuple 模式，`(pattern)` 是分组；没有空 tuple 模式，多元素模式不接受尾逗号。
- 字段或 tuple 元素位置可以使用构造器子模式、tuple 子模式、已采用的字面量、`_`，或局部绑定名字。绑定接收该分量的值 / 引用，按其静态类型推导，不做深拷贝。单个完整模式中的普通绑定名字须互不重复；多个 `_` 合法。
- 命名字段仍可省略或重命名，未知字段和重复字段为编译错误；字段简写创建同名局部绑定，不执行字段 getter、用户提取器或自定义比较。
- 被匹配表达式恰好完整求值一次。每次尝试一个 case 时，先确认构造器再读取字段；命名字段按源码列出顺序递归匹配，tuple 按元素顺序递归匹配。任何子模式失败即跳到后续 case，不继续该 case 的剩余子模式，也不执行其 body / 结果表达式。
- 按源码顺序选择首个完整匹配的 case。全部递归绑定只在选中分支内可见；未选中分支不执行，匹配到的共享可变对象不进行隐式快照。
- 穷尽与不可达检查必须递归考虑字段和 tuple 分量的约束，多个分支的覆盖集合可以联合计算；不能只凭外层构造器名或 tuple 数量判定穷尽。沿用第 7.4 节的非穷尽及确定不可达编译错误规则。

递归语法沿用第 4.1 节，裸名字须按模式位置及构造器符号解析；不能因语法上允许 ID 就自动开放顶层 `case name` 整值绑定。本次不增加 guard、自定义 unapply、序列 / rest 模式或模式中的任意表达式。

此决定仅扩展 match 中的模式，不扩展 val / var 声明：一层 tuple 的 val 解构继续按基础规范第 3.2 节执行，嵌套 val 解构、record 的 val 解构及 data 的 val 解构不随本项采用。tuple 模式需要前端与所有后端补齐元素投影能力；这属于实现要求，不是再次决定是否采用的前提。

### 4.2 Match 表达式

**已确定的语言规则，待实现。** match 可以作为表达式产生结果，直接用于 lambda 体、绑定初始化、return 的值和实参等表达式位置。模式使用第 4.1.1—4.1.3 节已确定的通配、字面量、递归构造器与 tuple 形式，不以 guard 或扩展解构声明采用为前提。

```mulang-design
data Option[T] = None | Some { value : T };

val get_or_zero = $x : Option[Int] => match x {
    case None => 0;
    case Some { value } => value;
};
```

确定的边界为：

- 每个分支只写一个结果表达式，后接分号；选择该分支后，以表达式的值作为整个 match 的结果。
- 有明确期望类型 R 时，各分支分别按 R 检查；R 为联合时允许相应成员值。没有期望类型时，各分支结果类型须一致，允许别名归一化，不自动推导新联合、Any 或公共父类型，也不隐式转换数值类型。
- 匹配必须覆盖被匹配静态类型的所有可能值，非穷尽为编译错误；构造器、通配符、字面量及递归结构的覆盖规则见第 4.1.1—4.1.3、7.4 节。
- scrutinee 沿用恰好求值一次的规则，选中分支的结果表达式求值一次，未选中分支不执行。
- 保留已有 match 语句；表达式分支不增加任意语句块、隐式块末尾返回、yield 或局部 return 语义。
- match 表达式及递归结构模式不要求同时实现 guard 或 val 解构。tuple 的一层 val 解构已由基础规范第 3.2 节另行确定，其他解构扩展仍按各自草案审议。

已确定的最小表达式语法为：

```ebnf
match_expr ::= "match" expr "{" expr_case { expr_case } "}"
expr_case  ::= "case" pattern "=>" expr ";"
```

这里的 pattern 使用第 4.1 节已确定的结构模式。实现可以分阶段推进，但不能因增加表达式位置而将 guard 等未决定的形式隐式放行。

### 4.2.1 含扩展模式与 Guard 的候选形式

**本小节的 guard 仍为草案。** 第 4.1 节的结构模式已按各子节确定；若以后采用 guard，可进一步写成：

```mulang-design
val description : String = match value {
    case None => "missing";
    case Some { value = 0 } => "zero";
    case Some { value = n } if (n > 0) => "positive";
    case Some { value = _ } => "negative";
};
```

候选的 guard 分支语法如下；单表达式结果规则仍遵循第 4.2 节：

```ebnf
guarded_expr_case ::= "case" pattern [ "if" "(" expr ")" ] "=>" expr ";"
```

这不为普通 `{ ... }` 增加隐式末尾值规则，也不引入新的 `yield` 或局部 return 语义。多语句的值块作为单独语言设计延期处理。

### 4.3 保留 Match 语句

**已确定：保留现有 match 语句及其控制流含义。** 不将旧语句的 return 自动解释为 match 表达式的结果。

```mulang-design
match value {
    case None => print("missing");
    case Some { value = x } => {
        print(x);
        return x;
    }
}
```

已有语句保持兼容：case body 是一个简单语句或语句块，match 末尾不加分号。分支中的 return 返回外围函数，break / continue 作用于外围最近循环，不能解释成退出 match。

语句位置从 `match` 开始时优先采用语句形式；表达式上下文采用表达式形式。解析器使用明确的上下文入口，不根据某个分支是否含 return 事后猜测整个 match 的类别。嵌套 match 表达式的外部分支仍有自己的结尾分号。

### 4.4 Enum 常量与运行时模式

P1-06 已将 enum 改为带声明身份的编译期常量域。enum 域与成员不再是运行时值类型，因此不能用 `val x:DType` 或 `case x:DType` 做运行时匹配。需要运行时封闭分类时使用 data 及其构造器模式。旧 enum case 子类型设计已撤销。

### 4.5 联合类型的 match 类型绑定（P1-03）

**已实现：只采用 `case name : Type`，不增加 `is` 表达式。** `type Num = Int | Float | Double;` 不创建构造器。通过 match 类型模式判别实际成员，并在选中分支中创建具有具体类型的不可变绑定：

```mulang
def read(x : Int | String) : Int {
    match x {
        case y : Int => return y + 1;
        case y : String => return 0;
    }
}
```

#### 4.5.1 语法、作用域与值身份

- `case y : Type` 的冒号左侧是新的局部名字，右侧使用已有类型语法和类型名字解析规则；支持别名及限定名。`case _ : Type` 只判别，不创建绑定。
- 绑定只在当前分支可见，允许遮蔽外层名字；同一模式中的绑定名必须唯一。字段和 tuple 内可以递归使用类型模式，例如 `case Box { value = n : Int }`、`case (n : Int, true)`。
- 原 scrutinee 的声明类型不变。不传播 if 条件、普通布尔表达式、任意谓词或跨语句类型事实，也不新增 intersection、Never、GADT 或类型级条件求值。
- match scrutinee 恰好求值一次。新绑定保存本次取得的值或引用，不转换、不深拷贝、不重建对象；允许闭包捕获并在分支结束后继续使用该值。
- 直接匹配可变变量、字段或下标是合法的。成功绑定后的 `y` 不会因原位置被重新赋值而改变；若引用对象的可变字段被修改，仍沿用普通引用语义。其他分支和 match 外均不能使用此绑定。

#### 4.5.2 可判别范围

首版精确目标是 Int、Float、Double、Bool、String、Unit，以及**无泛型参数的 record 和 data**。data 类型模式接受该声明的全部构造器；data 构造器名本身不是类型，仍通过构造器模式分解载荷。别名先展开，再检查是否可判别。目标须是 scrutinee 的完整静态成员（或其本身），不做任意子类型/结构搜索。

数组元素类型、tuple 的精确类型、泛型名义实例（包括空 const pack）、函数签名、trait 实现、符号 T、联合类型目标和编译期 enum 域都不能作为精确测试目标；即使后面有通配，也在 checker 拒绝。不能扫描数组元素、忽略泛型实参或调用用户方法猜测类型。不可判别的类型仍可作为 Union 成员保存、传递并由通配分支处理，例如 `Int | Array[String]`。

联合位置的已有字面量、构造器与 tuple 结构模式会先选择唯一适用的成员，建立安全判别后再读取结构。不能通过构造器标签区分同一泛型声明的不同实例；不能从多个 tuple 实例中猜测一个精确类型。名义类型与不透明 trait 成员可能重叠时，首版拒绝这种名义判别；可改用独立 data 标签或通配处理。

#### 4.5.3 覆盖与执行

分支按源码顺序选择第一个匹配。整成员类型模式覆盖该成员的全部值；字面量或字段约束只覆盖其子集。`Int | String` 中只覆盖一个 Int 字面量及整个 String 仍然非穷尽。重复类型模式、被前面的整成员模式包含的字面量、通配之后的分支均不可达，编译时报错。Bool、Unit、data 构造器及嵌套字段仍沿用递归模式矩阵分析，不以类型名字数量代替值集合。

checker 保存模式输入类型与已选目标；Core 用 `PatternTypeBind` 及明确的输入/目标类型携带证据，并在进入 codegen 前验证。VM 的 `TEST_TYPE` 只检查值种类或 record/data 构造器的布局身份，成功后才能读取字段或使用具体类型的操作。分支新绑定具有独立的 typed definition，原 Union 寄存器类型保持不变。

MLBC 新增 **1.7** 和 opcode 128 `TEST_TYPE`，原有 1.0—1.6 的读取范围保留；没有本批指令的产物不因本批强制升级。公共类型 schema 保持 8，私有 checkpoint 升为 v12、Core 模板 v4、自动缓存 v21；旧内部格式要求重建，不增加兼容分支。本批贯通 C++ checker/Core/codegen/VM，不扩展标量 AOT 对对象或 Union 的支持。

专项测试为 `frontend-match-type-bindings` 和 `frontend-match-type-bindings-cli`：基础与名义类型、嵌套、覆盖/不可达、快照/闭包、错误目标、Core 证据破坏、指令格式和 CodeTypes，以及无源码/无私有 checkpoint 的特化模板和双库顺序/布局重定位。

2026-11-19 P1-03 验证：C++ CLI、VM/bcdump 与相关 C++ 目标构建通过；29 项 frontend-* 加 aot-scalar、vm-gc-helpers、vm-tasks、tensor-runtime，**33/33 通过**。未运行自举或全量 CTest。

## 5. AST、名字解析与类型检查

### 5.1 递归 AST

建议保留未类型化源码形式，再产生带符号和类型的 typed pattern：

```text
Pattern =
    Wildcard
  | Bind(name)
  | Literal(value)
  | Constructor(name, [(field_name, Pattern)])
  | Tuple([Pattern])
  | TypeBind(name, target_type)

ExprCase = { pattern, guard: Option[Expr], result: Expr }
StmtCase = { pattern, guard: Option[Expr], body: Statements }

Expr = ... | EMatch(scrutinee, [ExprCase])
Stmt = ... | SMatch(scrutinee, [StmtCase])
```

字段简写在解析阶段展开为 Bind。typed pattern 中用构造器符号、字段索引、绑定符号、预期类型替换源码名字；不要让每个后端重新查构造器或推导字段类型。

### 5.2 Pattern 类型规则

检查入口为 `checkPattern(pattern, expectedType) -> (typedPattern, bindings)`：

1. Wildcard 接受预期类型，无新绑定。
2. Bind 创建该预期类型的不可重新绑定的 case 局部变量。
3. Literal 要求与预期类型相容，不做隐式数值转换。
4. Constructor 必须属于被匹配的 data，或等于被匹配的 record 类型。根据 scrutinee 的泛型实参实例化字段类型，再递归检查字段模式。enum 常量不属于运行时模式。
5. Tuple 要求 tuple 类型及 arity 一致，然后逐元素检查。
6. TypeBind 先检查目标可运行期判别，再计算可匹配的成员集合并创建稳定局部绑定；联合位置的其他模式也须先验证其适用成员及测试证据，见第 4.5 节。

data 沿用名义类型和普通泛型替换，按 scrutinee 的静态类型确定构造器及字段覆盖范围。联合及类型绑定模式的规则见第 4.5 节；它们不增加分支内 GADT 等式求解或通过匹配 dtype 值来细化另一个 Tensor 的类型实参。构造器不属于 scrutinee 类型、字段未知、绑定重名及字面量类型错误，都在类型检查阶段报告。

case 的新绑定对 guard 和对应 body 可见，不能泄漏到其他 case 或 match 外。允许遮蔽外层名字，但每个绑定必须获得独立符号身份，不能用字符串替换模拟作用域。

### 5.3 结果类型（已定）与 Guard（草案）

guard 的下述规则仍为候选：guard 必须为 Bool。结构模式成功后建立绑定，再计算 guard；false 时继续尝试后续 case，guard 抛出运行时错误时直接传播，不视为匹配失败。

已确定的表达式结果规则见第 4.2 节：若已有期望类型 R，各分支结果按 R 检查，包括合法的联合成员注入；没有期望类型时，第一版要求分支结果类型一致，允许别名归一化，不自动推导新联合、Any 或公共父类型。需要统一到联合或某个已支持的 trait 类型时，可显式标注整个结果；这些转换不穿透泛型容器。

语句 match 丢弃正常结束分支的表达式结果，不要求所有分支结果类型相同；函数 return 类型和变量确定初始化仍由相应控制流检查负责。初版不允许 EMatch 分支混入任意语句块。

## 6. 执行顺序与可变状态

1. scrutinee 表达式恰好求值一次，保存到临时值。
2. 按源码顺序尝试 case，选择第一个结构模式及 guard 都成功的分支。
3. 在确认构造器后才能读取其字段；tuple 访问也必须基于正确结构。
4. 同一 case 的字段按源码列出顺序检查，tuple 按元素顺序检查；结构失败后不执行该 case 的 guard 或 body。
5. 模式绑定复制当前匹配到的值 / 引用，不深拷贝对象；body 仍能观察共享可变对象。
6. guard 可以调用函数。其副作用在 guard 为 false 后保留，没有回滚。

第一版采用按 case 尝试时读取结构的语义，不对整个对象图进行隐式快照。前一个失败 guard 可能修改可变字段，后一个 case 必须读取相应的新状态。

因此，guard 是匹配优化的潜在副作用屏障：不能跨越它复用可能已变化的字段值、重排测试，或合并 / 重复 guard 调用。scrutinee 本身的已保存值和不可变的构造器身份可以继续使用。

覆盖分析也必须考虑这件事，不能把“假设字段不变时的穷尽”直接当作运行时失败路径不可达的证明。

## 7. 覆盖与不可达分析

### 7.1 基本策略

match 表达式必须穷尽，第 4.1.3 节的递归结构覆盖，以及第 7.4 节的同构造器多 case、字段覆盖和确定不可达时报编译错误的规则均已确定。具体覆盖算法、guard 分析和分析受限处理仍属候选方案；表格不表示采用顶层整值绑定等未决模式。

对第一版支持的类型要求穷尽匹配，非穷尽为编译错误。不可达 case 也作为编译错误报告。不能继续采用“每个构造器恰好一个 case”的检查。

覆盖范围的基本分解：

| 类型 | 覆盖域 |
|---|---|
| variant | 有限构造器集合；每个构造器递归分析字段 |
| Union | 按成员类型分解，再递归分析成员内结构；类型模式覆盖整个成员 |
| 联合 | 合并成员值集合；类型模式、字面量及结构约束按实际重叠计算，见第 4.5 节 |
| record | 单个乘积结构；递归分析参与匹配的字段 |
| tuple | 固定 arity 的乘积结构 |
| Bool | true、false |
| Unit | unit |
| Int / String | 字面量可覆盖部分值；需要通配 / 绑定覆盖其余值 |
| 其他可绑定类型 | 可用通配 / 绑定；是否可作精确类型测试目标由第 4.5.2 节单独检查 |

例如 Some(0) 与 None 并未覆盖全部 Option[Int]；Some(true)、Some(false)、None 则可覆盖 Option[Bool]。这里的括号仅是分析记法，源码继续使用命名字段模式。

### 7.2 模式矩阵

本小节是候选实现方案；语言要求由第 4、7.4 节规定，不要求采用某一种分析算法。

优先采用递归模式矩阵 / usefulness 算法：

- 行对应已经覆盖的 pattern，列对应匹配值及递归展开的结构分量。
- 按构造器、字面量或乘积形状 specialize 矩阵。
- 检查当前行是否仍匹配某个未覆盖值，决定其是否可达。
- 对通配目标执行相同分析，判断是否存在未覆盖值。
- 生成至少一个缺失模式 witness，用于诊断。

不同 case 省略或重排字段时，覆盖分析按声明字段顺序归一化，省略字段填 Wildcard。该归一化仅用于分析，不能擅自改变执行测试顺序。

递归类型按实际 pattern 深度 specialize，不展开无限的 List / Tree。实现需要 memoization 和复杂度限制；达到限制时报告“无法证明穷尽，请增加兜底分支”，不能悄悄判为穷尽，也不能把未知结果当作已证明不可达。

### 7.3 Guard 的保守处理

guard 尚未采用，本小节仍为候选规则。

一般 guard 不贡献对后续 case 的覆盖，不尝试证明 `x > 0` 与 `x <= 0` 的逻辑互补。第一版不为 `if (true)` 提供特殊覆盖优化；无 guard 的同等模式可以明确表达完整覆盖。

不可达检查可以使用前面无 guard、有效的覆盖事实。若它们已覆盖某个 guard case，该 case 仍然不可达。

当 guard 可能修改匹配结构时，不能保留依赖可变字段的先前覆盖事实。第一版保守假设任意 guard 可能产生副作用，在继续检查后续 case 前，丢弃依赖可变字段投影的覆盖行；只保留由稳定 scrutinee、构造器身份和不可变投影支撑的覆盖事实。稳定性须沿嵌套路径递归判断。

这可能拒绝一些实际安全的程序，但不会依赖未实现的纯度证明。可在末尾增加 `_` 或不依赖字段取值的构造器兜底 case。以后可以通过效果分析或明确的纯 guard 减少保守拒绝，不能直接假设用户函数无副作用。

### 7.4 同构造器多个 case

**已确定的语言规则，待实现。** match 语句和 match 表达式允许同一构造器出现多个 case；按源码顺序尝试模式，并且只执行第一个匹配成功的分支。例如：

```mulang-design
val description = match result {
    case Some { value = 0 } => "zero";
    case Some { value = n } => "nonzero";
    case None => "missing";
};
```

确定的规则为：

- 被匹配表达式仍恰好求值一次。前一个模式失败后才尝试后一个；前一个模式成功后，不执行后续 case 的 body / 结果表达式，也不继续尝试后续模式。
- 每个 case 的绑定只在该分支内可见；不同分支可以使用同名绑定。变量名不同不改变模式覆盖集合，字段绑定覆盖该字段的任意值。
- 穷尽检查必须考虑字段约束，不能只统计出现过哪些构造器。`Some { value = 0 }` 只覆盖值为 0 的 Some，不能单独覆盖所有 `Option[Int]` 中的 Some；配合 `None` 仍不穷尽。
- 多个分支可以共同覆盖某个构造器的全部字段取值。例如对 `Option[Bool]`，`Some { value = true }`、`Some { value = false }` 和 `None` 共同构成穷尽匹配。
- 若某个 case 能匹配的全部值已经被此前分支覆盖，则该 case 确定不可达，必须报编译错误，不降为警告。覆盖可以来自一个分支或多个分支的并集；不能仅因构造器重复而报错，也不能将分析未知误判为已证明不可达。
- 第 4.1.1、4.1.2 节的构造器、通配和字面量覆盖规则继续适用。不可达检查也适用于重复的顶层字面量以及 `_` 之后的分支，不仅限于重复构造器。

下例第二个 case 确定不可达，须编译报错：

```mulang-design
match result {
    case Some { value = _ } => print("present");
    case Some { value = 0 } => print("zero");
    case None => print("missing");
}
```

本节不引入 guard 或新增顶层整值绑定；嵌套构造器与 tuple 模式已另由第 4.1.3 节确定，并须遵循本节的覆盖与不可达要求。分析复杂度限制、无法完成证明时的处理及未决扩展模式的算法仍保留在草稿。

## 8. 公共匹配 IR 与 lowering

建议在两个后端之前建立公共阶段：

```text
Parse
  -> Name Resolution
  -> Typed Match / Typed Pattern
  -> Coverage and Reachability Check
  -> Match Decision Graph
  -> Generic Control-flow IR
  -> VM / Python / AOT
```

决策图至少包含下列逻辑操作，具体实现可使用基本块或显式 Plan：

```text
EvaluateScrutinee(expr)
TestConstructor(value, constructor, onSuccess, onFailure)
TestLiteral(value, literal, onSuccess, onFailure)
TestType(value, checkedTypeEvidence, onSuccess, onFailure)
ProjectField(value, fieldIndex, temporary)
ProjectTuple(value, elementIndex, temporary)
Bind(symbol, temporary)
TestGuard(expr, onSuccess, onFailure)
AcceptExpr(result, join)
AcceptStmt(body, continuation)
Fail(matchSourcePosition)
```

构造器检查失败与 guard 为 false 均连接到下一条适用 case；嵌套模式必须有显式失败后继。branch 中的 return / break / continue 连接到原来的函数或循环目标。

表达式 match 的正常成功路径写入统一结果槽位并跳到 join；若使用 SSA，则 join 接收相应块参数 / phi。每条到达 join 的边必须提供 R 类型的值。第一版无需为了 EMatch 先把整个编译器改成 SSA。

语句 match 的正常成功路径跳到同一个 continuation。所有分支尝试失败时进入 Fail，不能默认返回 Unit 或无条件执行最后一个 case。

### 8.1 优化约束

初版先按顺序生成正确决策链，再逐步增加：

- 同一稳定 scrutinee 的构造器测试共享。
- 没有副作用屏障时的重复结构读取消除。
- 已证明不可达块的删除。
- 后端具备相应能力后的 tag / 常量 switch。

最后分支只有在覆盖检查和状态稳定性共同证明其必定命中时，才能删除测试；不能沿用当前“最后一个 case 一律直接执行”的规则。

字面量模式使用内建值比较，不调用用户定义的 operator `==`，避免匹配本身执行任意用户代码并破坏覆盖推理。自定义提取器另走未来协议。

### 8.2 VM、Python 与字节码

构造器测试、字段投影、字面量测试、guard 和跳转可复用已有通用指令。第一版不增加覆盖全部语言模式的巨型 MATCH opcode。

Tuple 已有构造指令，但当前字节码没有通用 tuple 元素读取指令；引入 tuple pattern 时必须补齐公共 IR 和 VM 投影能力，不能把现有仅处理 Array 的 ARRAY_GET 直接当作 tuple 读取使用。

Fail 需要明确运行时入口。现有 VM 没有标准 match failure 指令，因此对应实现阶段需决定复用新的通用 trap 机制或运行时错误调用；若扩充 opcode，必须同步更新字节码规范、编码器、loader / verifier、执行器和 bcdump，并决定版本兼容规则。

Python 后端消费相同的决策语义，不使用 Python 自带 match 作为 Mulang 类型系统的替代。先消除当前 record 匹配的后端差异，再宣布两个后端支持同一能力集。

## 9. 运行时失败与诊断

静态检查不能成为任意字节码输入合法性的证明。初版保留显式失败路径，即使正常的封闭类型源码应已通过覆盖检查。

运行时失败报告 match 的源码位置及简明类型信息，不执行任何后续 case body。错误从当前运行时错误机制向宿主传播；本文不因此引入源码 try/catch。

诊断应区分：

| 类别 | 示例信息 |
|---|---|
| 解析错误 | pattern 字段位置需要模式，不能写任意表达式 |
| 名字 / 类型错误 | 构造器不属于 Option[Int]；未知字段；重复绑定 |
| guard 类型错误 | 需要 Bool，实际为 Int |
| 结果类型错误 | 某个分支与 match 的期望类型不一致 |
| 非穷尽 | 给出缺失 witness，例如遗漏 Some 的其他整数时提示 Some { value = 1 } |
| 不可达 | 指出被前面哪些无 guard 模式覆盖 |
| 分析受限 | 明确说明无法证明，建议增加兜底模式 |
| 运行时失败 | 附 match 位置，不能静默落空 |

源码位置须从 parser 保留至 typed pattern 和决策 IR，不只保存整个 match 的位置。

## 10. 自定义 unapply 与延期能力

apply 负责值应用，unapply 可作为未来的检查与拆解协议；二者不要求互为逆函数。

record / variant 的结构模式直接使用编译器掌握的元数据，不强制每次构造一个 Option，也不要求先生成公开的 unapply 方法。未来的自定义提取器可以先限定为 `unapply(A) -> Option[Payload]` 一种结果协议，再讨论名字绑定和源码形式。

提取器可能失败或产生副作用，不能默认贡献完整覆盖，也不能随意重复、合并或重排调用。Scala 的 Boolean / Product / isEmpty-get / unapplySeq 等完整协议不是首版目标。

下列事项需另立设计或后续扩展：

- `x @ pattern`：完整值与拆解结果同时绑定。
- `P1 | P2`：需定义两侧绑定集合和类型一致性。
- GADT、完整泛型运行期反射及超出第 4.5 节可判别边界的类型模式；受限类型测试与收窄已确定，不再整体延期。
- 序列模式：需要长度、尾部和失败协议。
- 表达式分支的多语句值块：需要统一的块结果与控制流规则。
- 效果分析或结构快照：可改善含 guard 与可变字段时的保守覆盖策略，不能在优化时隐式改变语义。

## 11. 实现阶段与验收

### 阶段 A：基础语义和后端对齐

抽出 typed pattern / 字段解析结果，覆盖当前 VM 的 record / variant 行为。同步 Mulang AST JSON 序列化、名称改写、作用域和自由变量分析。自举类型检查器可继续明确拒绝尚未支持的功能，不能无声放行。

### 阶段 B：递归 Pattern 与覆盖检查

通配、基础字面量、同构造器多 case 以及第 7.4 节已确定的覆盖和不可达检查可以先独立实现；递归构造器和 tuple 模式也已确定采用，按第 4.1.3 节补齐实现，不以 guard 采用为前提。

增加通配、绑定、Int / String / Bool / Unit 字面量、嵌套命名字段、构造器多 case 和 pattern matrix。先在 record / variant 和基础标量上完成；tuple pattern 在 tuple 投影能力齐备后启用。

### 阶段 C：Match 表达式与 Guard

match 表达式的语言规则已确定，不以 guard 采用为前提；本阶段可先完成不含 guard 的表达式实现，再按后续决议增加 guard。

新增 EMatch、分支结果检查、join 值和 guard 的成功 / 失败边。实现保守副作用屏障和覆盖事实失效规则，保留旧 SMatch 的 return / break / continue 语义。

### 阶段 D：公共 IR、运行时失败与优化

让所有执行后端使用公共决策 IR，补齐 tuple 投影和 Fail，完善 verifier / 字节码文档，再进行共享测试和 switch 等优化。自定义提取器不阻塞以上阶段。

每个阶段都必须具备可运行的纵向切片；阶段 B / C 可先采用公共决策链的最小实现，不能等到阶段 D 才首次验证新增模式的执行语义。

P1-03 已通过 match 类型模式贯通解析、Union 成员判别、局部绑定、覆盖分析、Core 证据及 VM 执行，见第 4.5 节。它不引入 is、guard、自定义提取器或完整泛型反射。

验收测试至少包含：

| 范围 | 必测场景 |
|---|---|
| 兼容性 | 原有 variant / record、字段省略与重命名、泛型字段类型 |
| 基础模式 | `_`、完整值绑定、负整数字面量、Bool / Unit、嵌套构造器、tuple arity |
| 类型错误 | 非本类型构造器、字段或绑定重复、错误字面量类型、guard 非 Bool |
| 联合与类型测试 | Num 成员精确区分、联合注入不转换数值、乱序 / 重复 / 嵌套成员、类型模式覆盖与重叠不可达、不可判别的泛型 / Array / 函数测试拒绝 |
| 分支收窄 | 真 / 假剩余集合、分支作用域、遮蔽及合并、可变读取的显式快照、原表达式仅求值一次、不得细化无关变量或 Tensor 泛型 |
| 覆盖 | 同构造器细分、遗漏字段取值、递归类型、兜底与不可达分支 |
| guard | false 后继续、按源码顺序、恰好调用一次、副作用不回滚 |
| 可变结构 | guard 改变字段后后续 case 读取新值，不能跨屏障共享旧投影 |
| 作用域 | case 绑定不泄漏、内外遮蔽、闭包捕获正确绑定符号 |
| 表达式（已定范围） | lambda 体 / val / return / 实参位置、结果类型一致或符合期望类型、穷尽检查、各成功路径写 join 值、未选分支不执行 |
| 控制流 | SMatch 中 return / break / continue 仍作用于外围目标 |
| 安全降级 | 错误结构不读取字段，落空进入 Fail，不能无条件接受最后 case |
| 后端一致 | VM 与 Python 对同一源码的结果、错误和 guard 求值行为一致 |
| 工具链 | 两套 parser、AST 桥接、链接器、捕获分析、bcdump 与 verifier 同步 |
