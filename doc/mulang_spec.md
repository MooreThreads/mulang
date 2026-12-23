> 2026-11-18：enum 编译期常量迁移已实施，旧 EnumCase 运行时值/子类型语义取消。完整规则和格式重建要求见 [常量泛型](design/constant_generics.md)。

# Mulang Language Specification

本文定义 Mulang 的基础源码语法与语义，供语言设计、编译器实现和测试共同使用。源码文件使用 `.ms` 后缀。

文档状态为草案。已经确定的语言规则与实现状态分别记录，明确标为 **设计规定，待实现** 的能力尚未完成。历史设计对照基线为提交 `93b4668e4fb07382084502bec691f917808575d8`；当前实现采用 Mulang 编写的 lexer、parser、linker、typechecker 和 VM 代码生成器，旧 OCaml 工具链与 Python 后端已退役。第 16 节记录当前工作区的实现进度，源码及回归入口见第 18 节。

本次确定的设计是：**值的调用语法 `x(args)` 使用 `apply` 协议，函数值提供内建应用操作，具有可调用 `apply` 成员的对象也可以被调用。** 普通函数调用已实现；函数值的显式 `.apply` 和对象的自动 `apply` 调用尚待编译器补齐。第 5 节给出完整规则。

函数采用**默认柯里化，不引入默认参数**。位置实参的逗号调用 `f(a, b)` 表示逐次应用 `f(a)(b)`，不表示 tuple 输入；VM 可以优化传参，但不能改变源码语义。完整规则见第 2、4 节，其中调用分组与实现的全面对齐属于 **设计规定，待实现**。

数据类型声明采用 **type / record / data / enum**：type 只声明透明别名，record 定义名义积类型；data 定义构造器不产生子类型的名义封闭和类型，使用 `data Name[params] = Ctor | Ctor { fields };`；enum 定义带声明身份的编译期常量域，使用 `enum Name = Case1 | Case2;`，不创建运行时类型或构造器。详细规则见 [数据类型规范](design/data_types.md)。data / enum 语法已实现；联合类型基础形式及 match 类型绑定已实现，不引入 is 表达式；第 9.1、10、11 节保留摘要与入口。

本文与 [bytecode_spec.md](bytecode_spec.md) 分别约束源码和执行格式。源码语法糖可以降级为已有指令；新增语法不必直接对应新增 opcode。旧的 [spec.md](spec.md) 是历史简版，含未更新内容；本文件作为新的基础语法规范草案。

## 1. 文件、词法与分隔符

### 1.1 文件和语句

一个文件包含零条或多条声明、语句。空格、制表符和换行通常只分隔 token，缩进不参与语法。

普通声明和简单语句以 `;` 结束。带语句块的 `def`、`record`、`trait`、`implement`、`if`、`while`、`for` 和 `match` 末尾不加 `;`。`type`、`data` 和 `enum` 声明以 `;` 结束；data 即使包含构造器字段块，也仍须在声明末尾加分号。

```mulang
val answer : Int = 42;

def show(x : Int) : Unit {
    print(x);
}

if (answer > 0) {
    show(answer);
}
```

`{ ... }` 在这些位置表示语句块，不是任意位置可用的块表达式。块中最后一个表达式不会自动成为返回值。

### 1.2 标识符与关键字

标识符区分大小写，当前规则为 ASCII `[A-Za-z_][A-Za-z0-9_]*`。字符串可以包含 UTF-8 内容；这不表示标识符也支持 Unicode。

关键字及内建类型 token：

```text
var val def extern module import export from as type record data enum trait
implement operator for in new return break continue match case
and or not while if else print
Int Float Double Bool String Unit Array
true false unit
```

data 和 enum 已作为声明上下文关键字支持；在字段、参数及局部值位置仍可作为名字使用，避免破坏既有 data 标识符。其余 token 沿用现有规则。

`apply`、`Self` 和 `Tuple` 不是词法关键字；`Self` 和 `Tuple` 在特定类型位置具有专门含义。

### 1.3 注释与字面量

```mulang
# 行注释，到行尾结束
(* 块注释；当前不嵌套 *)
val text = "你好，Mulang\n";
val count = 42;
val small = 1.5f;
val large = 1.5;
val scientific = 1.0e-3;
val explicit_double = 2.0D;
val enabled = true;
val nothing = unit;
```

- Int 字面量支持十进制、十六 / 二进制及数字分隔符；负号仍是一元运算，例如 `-42` 和 `-0x2A`。见第 1.5 节。
- Float 使用带小数点的数字和 `f` / `F` 后缀。
- Double 使用带小数点的数字，可带 `d` / `D` 后缀。
- 浮点指数为 `e` / `E`，后接可选正负号及数字；当前不能省略小数点两侧的数字，例如写 `1.0e3`，不写 `1e3` 或 `.5`。
- 普通 String 字面量使用双引号，支持 `\"`、`\\`、`\n`、`\r`、`\t`，不能直接跨行。三引号原样字符串已实现，另见第 1.4 节。
- 当前无 Char、null 或 nil 字面量。十六进制和二进制 Int 字面量见第 1.5 节。

运行时 Int 是有符号 64 位值。自举 lexer 目前保留历史的整数字面量范围检查：无符号 token 的取值不得超过 4611686018427387903；负号单独解析。完整 64 位整数文本边界尚未决定，不能将现有检查当作最终 Int 范围规则。数值边界行为见第 8 节。

### 1.4 多行原样字符串

**已实现：使用三个连续双引号作为原样字符串的开始和结束分隔符。** 原样字符串的类型仍为 String，可用于所有接受字符串表达式的位置，允许跨行，也允许内容仅占一行或为空。

```mulang
val prompt = """
观察桌面上的物体。
选择目标，并返回下一步动作。
""";
```

规则如下：

- 两个分隔符之间的内容原样保存，包括空格、制表符、缩进、换行和反斜杠。
- 不解析转义；`\n` 是反斜杠与字母 n 两个字符，`\"` 中的反斜杠不转义引号。
- 不自动插值，`${name}` 等内容仅是文本。字符串插值另行讨论，不由本规则引入。
- 不删除首尾换行，不清理公共缩进；上例的值包含开始分隔符后的换行及结束分隔符前的换行。缩进清理由库函数处理。
- LF、CR 和 CRLF 按源码中的实际字符保留，不自动规范化为另一种换行形式。
- 从开始分隔符之后扫描，遇到的第一组三个连续双引号结束字符串；反斜杠不能屏蔽结束分隔符。内容中的单个或两个连续双引号按普通文本处理。
- 若内容需要三个连续双引号，使用普通字符串的转义或字符串连接表达，不增加专用的原样字符串转义规则。
- 字符串内部的注释符、分号、花括号和换行都是内容，不参与外围语句的词法或分隔规则。结束分隔符后的分号仍按普通声明 / 语句规则处理。
- 缺少结束分隔符时产生词法错误，并报告字符串开始位置。

Mulang lexer 优先识别三引号开始分隔符，产生与普通字符串相同的 EString AST；VM 后端原样保存内容。前端与执行回归覆盖空内容、单行和多行内容、首尾换行、缩进、字面反斜杠、CRLF、引号边界及未闭合字符串开始位置的诊断。

### 1.5 Int 的数字分隔符与进制写法

**已实现：Int 字面量支持数字分隔符 `_`、十六进制 0x / 0X 和二进制 0b / 0B 前缀。** 这些形式仍得到同一个 Int 类型，不引入额外数值类型或类型后缀。

```mulang
val timeout_us = 1_000_000;
val mask = 0xFF;
val flags = 0b1010_0101;
val negative = -0x2A;
```

上例分别表示 1000000、255、165 和 -42。规则如下：

- 十进制使用 0—9，十六进制使用 0—9、a—f / A—F，二进制使用 0 / 1；有进制前缀时至少须有一个该进制的数字。无前缀形式仍是十进制，前导零不引入八进制。
- `_` 只用于数字之间，分隔一个或多个连续下划线不改变取值，例如 `1__000` 与 `1_000` 均表示 1000；不能出现在数字串末尾或紧接进制前缀。位置规则参考 [Java 整数字面量](https://docs.oracle.com/javase/specs/jls/se25/html/jls-3.html#jls-3.10.1)，不引入其八进制或整数类型后缀。
- `0x`、`0b102`、`0x_FF`、`1_` 等非法写法必须报错，不能通过拆分 token 静默接受。
- 负号仍是一元运算，不属于整数字面量 token；在字面量模式中沿用负整数字面量规则。各进制和数字分隔符在表达式与 Int 字面量模式中使用相同的词法和取值检查。
- 本次只扩展 Int 字面量；不增加 Float / Double 的数字分隔符、非十进制浮点、八进制或 Rust 式数值后缀。数字中的 `_` 与模式中的忽略项 / 通配符是不同语法位置，不产生绑定或占位符含义。

新写法由 Mulang lexer 归一化为十进制 INT token，表达式、类型注解中的常量实参和表达式泛型实例化共用取值检查；字面量模式须随模式扩展另行落地。当前保留的历史整数范围检查仍是实现差距，不是新增 Int 类型规则。完整 64 位边界文本、最小负数及最高位为 1 的十六 / 二进制文本如何统一解释，继续在草稿 D18 细化；本项不预先承诺其补码重解释或截断规则。

## 2. 类型

| 类型写法 | 含义 |
|---|---|
| `Int` | 整数 |
| `Float` / `Double` | 32 / 64 位浮点数 |
| `Bool` | true 或 false |
| `String` | 字符串 |
| `Unit` | 单位类型，唯一源码值为 `unit` |
| `Array[T]` | 元素类型为 T 的数组 |
| `Tuple[T1, T2, ...]` | 有序、可异构的 tuple |
| `A -> B` | 函数类型 |
| `() -> T` | 零参数函数类型；设计规定，待实现 |
| `A \| B` | 联合类型，保持成员原类型；已实现基础形式 |
| `Name` / `Name[args]` | 用户定义类型及泛型实例 |
| `mod.Name` / `mod.Name[args]` | 模块导出的类型 |

**已实现：函数默认柯里化。** `->` 右结合，`A -> B -> C` 等于 `A -> (B -> C)`：接收一个 A，返回一个 `B -> C` 函数。源码类型不因 VM 使用几个参数寄存器或一次 CALL 传几个参数而改变。`(Int -> Int) -> Int` 的输入则是一个函数值。

`Tuple[A, B] -> C` 接收一个完整 tuple，与 `A -> B -> C` 不同，不自动打包、拆包或相互转换。位置实参的 `f(a, b)` 表示 `f(a)(b)`；传一个 tuple 必须写 `f((a, b))`。当前类型检查按连续箭头统一比较和逐层应用，直接函数、函数别名与绑定方法遵循相同规则，见第 4、16 节。

类型注解通常可省略，但不能推导时必须提供。数值类型之间无隐式转换：

```mulang
val integer : Int = 3;
val single : Float = cvtFloat(integer);
val double : Double = cvtDouble(single);
val back : Int = cvtInt(double);
```

`cvtInt`、`cvtFloat`、`cvtDouble` 是显式数值转换入口；`Int(x)` 等类型名调用不是已定义的转换语法。

**设计规定，待实现：零参数函数类型写作 `() -> T`。** `def f() : T { ... }` 的函数值具有该类型；现有零参数函数声明与调用已支持，新类型写法尚待实现。`Unit -> T` 表示接收一个 Unit 参数，与 `() -> T` 不同；二者不隐式转换，也不自动插入或丢弃 unit 参数。

空参数列表属于函数类型和调用结构，不是 Unit 值或空 tuple 值。`()` 不能单独用作表达式，Unit 值仍写 `unit`。零参数调用边界须保留：`() -> A -> B` 表示先进行零参数调用，得到 `A -> B` 函数；`A -> () -> B` 表示先提供 A，再显式进行零参数调用。类型归一化和 VM 优化不能抹掉这一边界。

### 2.1 联合类型与运行期类型测试

**已实现基础形式：类型表达式支持 `A | B` 联合。** type 仍然只声明透明别名，其右侧可以是联合，不声明数据构造器。

```mulang-design
type Num = Int | Float | Double;
val integer : Num = 1;
val decimal : Num = 1.5;
```

联合按成员无序、嵌套展开及严格相等去重归一化；成员值进入联合时不增加源码可观察包装或进行隐式数值转换。联合源整体赋值要求所有成员均被目标覆盖。容器不变性和函数严格签名规则保留；`Array[Int]` 不因 Int 可进入 Num 就能作为 `Array[Num]`。

`|` 的类型优先级高于 `->`：`Int | Float -> String` 表示 `(Int | Float) -> String`，`Int -> Float | Double` 表示 `Int -> (Float | Double)`。联合函数类型须写括号。该类型运算与 data / enum 声明中的分隔符、表达式中的位或按上下文区分。

**P1-03 已实现 match 类型绑定。** `case y : Int => ...` 成功后在当前分支创建新的不可变 Int 绑定；原 scrutinee 的类型不变。`case _ : Int` 只判别，字段和 tuple 模式可递归使用类型绑定。首版精确判别基础标量及无泛型 record/data；精确数组、泛型实例、函数签名和 trait 等不可靠目标由 checker 拒绝。

scrutinee 恰好求值一次，分支绑定保存该值或引用，允许直接匹配可变变量、字段及下标并保留本次取得的值；支持闭包捕获。覆盖及不可达检查按实际成员/结构值集合计算。只采用 match 模式，不引入 is 或任意条件类型推理。详见[模式匹配第 4.5 节](design/pattern_match.md#45-联合类型的-match-类型绑定p1-03)。

Num 不自动授予算术能力；操作前须通过类型绑定取得已有操作支持的类型，混合数值类型仍显式转换。没有期望类型时不自动将异型分支或数组元素推导成联合；有显式联合期望类型时，各值按该联合检查。

Union 也允许公共方法调用：各成员的方法将直接所属类型视为 Self 后，参数、结果及调用形式须一致。Self 同成员正常调用，不同成员的普通方法调用报运行时错误；== / != 则分别返回 false / true。方法缺失或签名不一致编译时报错，不混用自定义相等与默认身份比较；不引入隐式数值转换或任意类型判断。详见[Union 公共方法](design/union_methods.md)。

## 3. 绑定、赋值与作用域

```mulang
val fixed : Int = 1;
var count = 0;
var later : Int;

later = fixed + 1;
count += later;
print(count);
```

- `val` 创建不可重新绑定的名字，必须初始化。
- `var` 创建可重新绑定的名字；推迟初始化时必须显式标注类型。
- 初始化和赋值的值必须符合目标类型；未初始化的变量不能读取。
- `val` 限制绑定本身，数组元素或 record 的 `var` 字段仍可能被修改。
- 作用域采用词法嵌套；块内名字不向块外导出，内层绑定可遮蔽外层名字。
- 当前赋值是语句，不是返回赋值结果的表达式。

赋值目标为变量、可变字段或下标位置：

```text
name = expr;
object.field = expr;
array[index] = expr;

name += expr;
object.field += expr;
array[index] += expr;
```

`+=` 在前端保留为独立的 `SCompoundAssign` 节点，携带一次左值表达式和一次右侧表达式；VM lowering 保存目标与旧值后计算并写回。求值规则见第 3.1 节。

函数参数默认是不可重新绑定的。`var` 参数允许函数体重新绑定局部参数名，不使调用者的变量绑定变成按引用传递。

顶层普通函数、泛型函数、extern 及名义类型声明允许前向引用；复杂签名与互递归 data 采用统一预声明规则。递归函数组中每个函数须显式标注全部参数及返回类型。`val/var` 仍按源码顺序检查和初始化，函数提升不提升值；透明别名保留使用处展开与受布局保护的重定义。详细边界和初始化错误示例见 [顶层声明与互递归](design/declaration_phases.md)。

### 3.1 复合赋值的求值规则

**已实现：复合赋值的左侧只求值一次，读取、右侧计算与写回采用 Java 的明确顺序。** 当前源码复合赋值形式为 `+=`；本节不增加其他复合赋值运算符。

“左侧只求值一次”与 C / Java 的规则一致；C 对操作数求值顺序没有相同的完整保证，因此 Mulang 以 [Java 复合赋值规则](https://docs.oracle.com/javase/specs/jls/se25/html/jls-15.html#jls-15.26.2) 的顺序为准。C 的区别见 [C11 草案 N1570 第 6.5.16、6.5.16.2 节](https://www.open-std.org/jtc1/sc22/wg14/www/docs/n1570.pdf)。

对 `get_array()[next_index()] += read_delta();`，依次执行：

1. 求值数组接收者 get_array() 一次，保存所得数组引用。
2. 求值 next_index() 一次，保存所得下标。
3. 检查并读取该数组位置，保存旧值；下标越界等读取错误在右侧求值之前报告。
4. 求值 read_delta() 一次。
5. 使用保存的旧值与右侧结果执行普通加法。
6. 将结果写回先前确定的同一数组位置。

概念上等价于以下临时值展开；临时名称由编译器生成，不能与用户绑定冲突：

```mulang-design
val target = get_array();
val index = next_index();
val old_value = target[index];
val delta = read_delta();
target[index] = old_value + delta;
```

变量和可变字段遵循同一原则：先确定目标并读取旧值，再执行右侧，最后写回。字段接收者只求值一次；右侧即使重新绑定接收者变量或修改目标，也不能改变本次已确定的写回位置，或使加法重新读取目标的最新值。保存对象值时沿用引用语义，不深拷贝对象。

任一步骤发生运行时错误，后续步骤不执行；已发生的副作用不回滚。只有加法成功后才执行本次写回。运算与赋值仍遵循 Mulang 的类型规则，不引入 Java 的隐式窄化转换，也不把复合赋值改成有结果的表达式。

Mulang 前端和 VM 后端必须贯彻同一规则；复杂左值不能直接复制进读取与写回两个位置。验收至少覆盖：数组接收者、下标及字段接收者各求值一次；旧值在右侧之前保存；右侧重新绑定或修改目标；左侧读取失败时右侧不执行；右侧或运算失败时无本次写回。

### 3.2 Tuple 的 val 解构

**设计规定，待实现：val 支持固定长度 tuple 解构声明。** 用于拆开多返回值，例如：

```mulang-design
val (observation, state) = step(input);
```

右侧的静态类型必须是 tuple，元素数量必须与左侧名字数量一致；不符合时编译报错，不在运行时尝试匹配。各名字的类型由对应元素推导。右侧表达式恰好求值一次，再将其各元素绑定到新的不可变名字；不是对已有变量的赋值。作用域和遮蔽沿用普通 val，解构不会深拷贝元素，也不会使引用所指对象不可变。

本次确定的形式仅包含一层 tuple，各元素位置允许普通绑定名字或 `_` 忽略项；普通绑定名字必须互不重复。单元素形式写 `val (value,) = expr;`，其中逗号用于标识单元素 tuple；多元素绑定列表不接受尾逗号。此规则不引入空 tuple、任意可迭代对象解包、星号收集、嵌套 val 解构或 var 解构，也不自动扩展到 record / data / enum。其余解构能力继续在草稿讨论；match 的递归结构模式独立见模式匹配专题文档第 4.1.3 节。

**设计规定，待实现：tuple 解构中的 `_` 忽略对应元素，不创建名字。** 同一声明可以出现多个 `_`，它们不属于重复绑定。忽略项仍占据一个元素位置，元素数量和静态类型检查不变；右侧表达式仍完整求值一次，不因忽略某个元素而跳过构造该元素所需的计算、副作用或错误。

```mulang-design
val (_, state) = step(input);
val (_, action, _) = decide(input);
```

此处 `_` 是忽略项，不能通过它读取被忽略的值，也不生成函数；表达式中的 `_` 占位符 lambda 仍不采用。

**设计结论：暂不支持 record 的 val 解构声明。** 需要提取多个字段时，先用普通 val 保存 record 表达式的结果，再分别以 `val name = value.field;` 绑定字段。此决定不改变已有 match 中的 record 字段模式。

### 3.3 普通赋值的求值顺序

**已实现并由回归验证：普通赋值采用 Java 的目标求值与写入顺序。** 依据 [Java 普通赋值规则](https://docs.oracle.com/javase/specs/jls/se25/html/jls-15.html#jls-15.26.1)，结合 Mulang 已有左值形式：

- `name = rhs;`：求值 rhs，再写入已解析的变量绑定；不读取变量旧值。
- `receiver.field = rhs;`：先求值并保存 receiver，再求值 rhs，最后写入该对象的字段；不读取字段旧值。
- `array[index] = rhs;`：先求值并保存数组引用，再求值并保存下标，再求值 rhs，最后检查数组下标边界并写入；不读取元素旧值。

各表达式在本次赋值中只求值一次。右侧即使重新绑定数组或 receiver 变量，也不能改变已保存的写入对象。某一步骤发生运行时错误，停止后续步骤，已发生的副作用不回滚；只有右侧正常完成且写入检查通过后才执行写入。

普通数组赋值的边界检查发生在 rhs 之后；第 3.1 节的 `+=` 须先检查并保存旧值，因此边界检查发生在 rhs 之前。这一差别沿用 Java，不能以统一左值展开抹平。例如目标数组为空时，`array[0] = read_value();` 会先执行 read_value()，再报告越界；`array[0] += read_value();` 在读取旧值时即报告越界，不执行 read_value()。

自定义下标赋值仍通过已有 `__setitem__` 方法协议执行：receiver、下标和右侧按该次方法调用的顺序处理；自定义方法体中的检查时机由方法本身决定，不据此添加内建数组检查。普通赋值仍是语句，不增加 Java 的赋值表达式、隐式转换或 null 值。

VM lowering 须保存左侧接收者和下标，保持本节规定的目标、值及错误时机。验收须覆盖左右侧副作用、右侧重新绑定目标、越界与右侧失败的先后，以及普通赋值和复合赋值的差别。

## 4. 函数、lambda 与闭包

### 4.1 命名函数与返回

```mulang
def add(a : Int, b : Int) : Int {
    return a + b;
}

def hello() {
    print("hello");
}

print(add(1, 2));
hello();
```

参数必须标注类型，参数之间使用逗号。非递归函数可以从 `return` 推导返回类型；递归函数必须显式声明返回类型。无 `return` 的函数默认返回 Unit，表达式语句的结果被丢弃。

**设计结论：不增加单表达式 def 函数体。** 不采用 `def square(x : Double) : Double = x * x;` 这类声明。`def` 继续使用 `{ ... }` 函数体和既有显式 return 规则；简单表达式函数推荐使用 val 绑定 lambda，见第 4.3 节。

**设计结论：不引入默认参数。** 函数和方法的形参不能声明 `= 默认值`，调用时也不会为省略的实参自动补值。需要预设参数时，使用部分应用、显式包装函数或配置 record。默认参数不是待补齐的实现功能。

`return expr;` 用于显式返回，返回 Unit 写 `return unit;`；当前不支持裸 `return;`。可在函数内声明局部函数。

```mulang
def fact(n : Int) : Int {
    if (n <= 1) { return 1; }
    return n * fact(n - 1);
}
print(fact(5));
```

### 4.2 默认柯里化、函数值与部分应用

**本节的默认柯里化与调用等价规则已在函数调用路径实现。** 函数是第一类值，可以赋值、传参和返回。多参数声明 `def f(a : A, b : B) : R { ... }` 的源码类型为 `A -> B -> R`；先应用 a 得到等待 b 的函数，应用 b 后才执行该声明的函数体。参数数目在声明中固定，不引入运行期可变长度参数。

对已解析为函数值的 callee，非空位置实参采用以下规则：

- `f(a, b)` 等价于 `f(a)(b)`，`f(a, b, c)` 等价于 `f(a)(b)(c)`。
- 对 `f : A -> B -> C`，`f(a)` 的类型为 `B -> C`，不需要 `_` 占位符。
- 函数返回函数时继续应用返回值，不能以原声明或 VM 代码对象的参数数目拒绝类型合法的连续应用。
- 每一步都按当前函数的输入类型检查；结果已不是可调用值时，继续提供参数是编译错误。
- 直接函数、函数别名、lambda 和绑定方法值遵循同一规则；tuple 不参与隐式打包或拆包。

零参数函数的空调用规则见第 4.3 节。逐次应用不会跨过零参数调用边界：对 `factory : () -> A -> B`，先写 `factory()`，再提供 A；`factory(a)` 不会自动补空调用。

```mulang-design
def add(a : Int, b : Int) : Int {
    return a + b;
}

val sum : Int -> Int -> Int = add;
val add_one : Int -> Int = add(1);
print(add_one(2));
print(add(1)(2));
print(sum(1, 2));
print(sum(1)(2));

def make_adder(a : Int) : Int -> Int {
    return $b : Int => a + b;
}

val g : Int -> Int -> Int = make_adder;
print(g(1)(2));
print(g(1, 2));
```

上例各次 print 都输出 3。`add` 与 `make_adder` 的源码类型相同，声明形参列表和返回函数的写法不能使调用者观察到不同的分组规则。`add((1, 2))` 不合法：add 的第一个输入是 Int，不是 tuple。需要 tuple 输入时，函数类型应明确为 `Tuple[Int, Int] -> R`。

**设计结论：保留自动部分应用，不引入默认参数。** 部分应用产生等待后续输入的函数，不补默认值，也不自动执行尚未获得输入的函数体。普通函数调用仅使用位置实参，tuple 不隐式拆参。固定非前缀参数使用显式 lambda，不引入 `_` 占位符，见第 4.3 节。

逐次应用的等价关系也约束可观察的执行顺序。对于 `f(a(), b())`，先求值 callee 和 a，再完成第一层应用；只有第一层正常返回函数后才求值 b 并继续应用。如果第一层有副作用或运行时失败，不能提前执行 b 来改变程序行为。调用的通用规则见第 7.1 节，普通赋值见第 3.3 节；构造器顺序见数据类型规范第 6 节。

**VM 传参优化。** 实现可以将已知函数的连续应用合并成一次多参数 CALL，省去中间闭包或参数传递步骤；也可以在内部记录实际 arity。前提是保持类型、返回结果、可观察副作用、失败行为及部分应用的捕获时机一致。例如 `add(a, b)` 在可证明第一层仅保存 a 时可以合并传参；`make_adder(a, b)` 必须能够先执行 make_adder，再将 b 应用到返回的函数，不能无条件向单参数代码对象传两个参数。源码等价不要求所有后端实际创建相同数量的闭包。

**当前实现。** 类型比较和推导按连续箭头处理非空应用，类型检查不以声明形参数目限制返回函数的继续应用。直接函数、函数别名、泛型实例、lambda、函数值字段、数组元素和绑定方法均先保存 callee，再按逐次应用边界计算实参；仅对已知声明的物理参数组合并 CALL。零参数边界不会被展平或自动执行。新增零参数函数类型和 lambda 语法仍待实现，见第 2、4.3、16 节；泛型正文验证等独立缺口仍见类型系统审计。

对齐实现时至少验证：直接函数与别名的部分应用、返回函数的逗号 / 连续调用等价、tuple 输入的严格区分、中间应用的副作用与失败顺序，以及合并 CALL 前后的结果一致。VM 优化须满足同一源码规则。

**设计结论：不增加普通函数和方法的命名实参。** 命名函数、函数值、方法及 apply 成员的普通调用只使用位置实参；需要说明实参用途时，使用已有注释。形参名不作为调用点的参数标签，不增加参数重排或命名部分应用规则。

当前 parser 可以解析 `name = expr` 形式的实参，但普通函数类型检查会拒绝；这是设计边界，不是待补齐功能。record / variant 构造器已有的命名字段初始化属于构造语法，继续按第 9、11 节的规则使用，不因此扩展到普通函数调用。

### 4.3 Lambda

```mulang
val inc : Int -> Int = $x : Int => x + 1;
val twice : Int -> Int = $x => x * 2;
print(inc(twice(3)));
```

现有单参数 lambda 写作 `$param => expr`，函数体是表达式。参数可以写类型及 `var`；省略类型需要上下文提供足够信息。新增的零参数形式写作 `$() => expr`，设计规则见下文。

**设计结论：暂不增加多参数 lambda 简写。** 不采用 `$(x : Int, y : Int) => x + y` 这类逗号参数形式；多个输入使用嵌套单参数 lambda，直接体现默认柯里化：

```mulang
val add : Int -> Int -> Int = $x : Int => $y : Int => x + y;
```

lambda 仅保留单参数形式和已确定的零参数形式；不为多参数简写增加另一套参数绑定或类型推导规则。本结论不改变已有命名函数的逗号形参列表。

简单表达式函数推荐直接绑定为函数值：

```mulang
val square = $x : Double => x * x;
```

上例按现有规则推导为 `Double -> Double`；lambda 的表达式结果就是调用结果，无需增加 `def ... = expr;` 语法。普通语句块的末尾表达式仍不会自动成为函数返回值。

```text
$x : Int => x + 1
$var x : Int => x + 1
$x => x + 1
$x : Int => $y : Int => x + y
```

`=>` 后的表达式延伸到外围分隔符；作为更大表达式的操作数时，可以用括号明确 lambda 的范围。

**设计规定，待实现：零参数 lambda 写作 `$() => expr`。** 其类型为 `() -> T`，T 是表达式体的结果类型，可按现有规则推导或由期望类型检查。函数体仍为表达式；需要多条语句时，使用已有的命名局部函数，不因此引入 lambda 语句块。

```mulang-design
def run_once() : Unit {
    print("tick");
}

val direct : () -> Unit = run_once;
val task : () -> Unit = $() => run_once();
direct();
task();
```

引用 run_once 或创建 task 时都不执行 run_once；只有上例的两次空调用各打印一次 tick。绑定 `val task = $() => run_once();` 可推导为 `() -> Unit`。

零参数函数值遵循以下规则：

- `task` 引用函数值，`task()` 执行一次零参数调用，不自动补括号。
- 创建 `$() => expr` 时捕获词法环境但不执行 expr；每次调用都重新执行表达式体，不缓存结果。
- `f()` 要求当前 callee 接收零个参数；对 `f : A -> B`，空调用是编译错误，不表示省略全部参数的部分应用。
- 对 `u : Unit -> T`，调用必须写 `u(unit)`；`u()` 不合法。对 `z : () -> T`，`z(unit)` 不合法。
- 函数返回零参数函数时必须显式调用返回值，例如 `g(a)()`；不能通过多传一个普通实参绕过该空调用。
- 闭包捕获沿用现有规则，不增加按名参数、自动延迟求值或隐式执行机制。

实现时须保留零参数类型的完整结构，并同步 Mulang parser、AST 序列化、类型检查、方法绑定和 VM 后端。验收至少覆盖：零参数函数值的显式标注与推导、创建时不执行、多次调用、Unit 参数区分、空调用错误及返回函数时的调用边界。

**设计结论：不引入 `_` 占位符 lambda 语法。** 调用中的 `sub(_, 3)`、表达式中的 `_ + 1` 或 `_.field` 不用于自动生成函数。固定非前缀参数、调整参数顺序或组合计算时，推荐显式 lambda：

```mulang
def sub(a : Int, b : Int) : Int {
    return a - b;
}

val from_three = sub(3);                   # 3 - x：固定前缀参数
val minus_three = $x : Int => sub(x, 3);   # x - 3：显式 lambda
print(from_three(10));                    # -7
print(minus_three(10));                   # 7
```

显式 lambda 继续使用已有的参数类型检查、作用域和闭包规则，不增加占位符的范围、编号或捕获协议。本结论仅约束表达式中的占位符用法；tuple 解构中的 `_` 忽略项和 match 中的 `_` 通配模式已分别确定，见第 3.2、11 节。

### 4.4 闭包捕获

```mulang
def make_counter() : Int -> Int {
    var count = 0;
    def next(unused : Int) : Int {
        count += 1;
        return count;
    }
    return next;
}

val counter = make_counter();
print(counter(0));
print(counter(0));
```

闭包可以引用词法外层绑定。被捕获的可变局部状态是共享的，上例依次输出 1、2。绑定和对象引用的捕获不等于深拷贝对象。

### 4.5 跨任务传递与消息隔离

**普通隔离任务不共享可变状态，通过消息交换数据；任务实际执行到全局数据读取或写入时，运行时报错。** 当前 C++ 编译器与 VM 已实现父子任务消息复制、结构化启动结果、Resource[T] 的 shared/move 及 resident 资源保活；语言级 borrow 仍待讨论。 检查覆盖被调用函数的间接访问，未执行分支不因包含全局访问而报错；不要求全调用链静态安全证明。命名函数代码与全局数据绑定须区分，普通调用不解除当前任务的限制。

**不提供特权线程或主运行时全局访问模式**，普通任务不能通过启动参数、全局变量、普通 record 或整数句柄取得主运行时的数据全局、模型、设备或 UI 资源。需要共享大型权重、GPU/resident 资源或 native 句柄时，由资源 owner 显式传递 Resource capability；capability 带类型、generation、rights、owner 和线程/设备亲和性，不能伪造，也不等于普通数据。

**普通结构与复合数据跨任务传递仍统一深拷贝。** 启动参数、请求、进度、结果及错误载荷中的数组、record、enum、String 等遵循相同边界，复制覆盖可达数据，发送方保留原值，接收方取得独立副本。资源 capability 是独立的显式传递类别，引用必须携带所有权：shared 是拥有型的强制只读共享，所有持有者和别名均不能修改底层资源；可变资源通过 move 转移独占所有权，成功发送后发送方原有访问权失效。需要独立副本时显式 clone；borrow 是否提供及其生命周期契约待讨论。资源引用不走普通深拷贝；不能通过复制包装句柄或 Int 来共享底层资源。大型资源的数据放在 GC 堆外的 Storage，GC 只跟踪小句柄。该规则不改变同一任务内的赋值、普通调用和第 4.4 节的闭包捕获语义。

主线程仍负责 UI 和线程归属受限的 native 资源，但这不是可授予其他任务的全局访问权限；worker 通过 shared capability 持有只读模型，通过消息/命令请求主线程执行 UI 操作。

规则细化见 [并发隔离与消息深拷贝](design/concurrency.md)、[堆外存储与跨任务资源能力](design/off_heap_memory.md)，任务 API 与运行时缺口见[任务接口草案](design/task_api.md)。公共 API、可传类型、资源预算、内部别名与循环及 GC 协议仍需细化；不得将专题中的建议视为均已采用。

## 5. 调用语法与 apply 协议

### 5.1 设计规定

**本节是确定采用的调用设计；普通函数之外的自动 apply 调用尚待实现。**

`callee(arg1, ..., argN)` 是应用表达式。对一个已经解析为值的 callee，它使用下列规则：

1. 函数值具有内建的 `apply` 操作；`f(args)` 与 `f.apply(args)` 表示同一次函数应用。
2. 对象若具有可访问、可调用的 `apply` 成员，`obj(args)` 与 `obj.apply(args)` 等价；成员可以是方法或函数值字段。
3. 绑定方法时 receiver 自动绑定；源码调用的实参列表不包含 receiver。
4. 无可调用 apply、参数类型不匹配或实参数量非法时，在编译期报错。
5. 调用先求值并保存 callee / receiver，再按第 4.2、7.1 节的规则处理实参和逐次应用；各表达式不得因 apply 语法糖重复求值。普通方法、绑定方法和对象 apply 均须遵循同一顺序，现有不同调用路径待实现对齐。

内建函数应用是基础操作：lowering 不能把它无限展开成 `f.apply.apply...`。解析器可以继续构造通用 Call AST，在名字解析和类型检查后确定是直接函数调用还是成员应用。

```mulang-design
record Scale {
    factor : Int
}

implement Scale {
    def apply(self : Self, x : Int) : Int {
        return self.factor * x;
    }
}

val scale = Scale(3);
print(scale(4));       # 设计规定：等价于 scale.apply(4)，输出 12
val inc = $x : Int => x + 1;
print(inc.apply(4));   # 设计规定：等价于 inc(4)，输出 5
```

存在 apply 成员不自动使对象成为函数类型。例如需要 `Int -> Int` 的参数仍可显式传入绑定方法 `scale.apply`；本版没有额外规定对象到函数类型的隐式转换。

### 5.2 当前可执行的等价写法

```mulang
record Scale {
    factor : Int
}

implement Scale {
    def apply(self : Self, x : Int) : Int {
        return self.factor * x;
    }
}

val scale = Scale(3);
val f : Int -> Int = scale.apply;
print(scale.apply(4));
print(f(4));
```

当前实现支持上例的显式方法调用和绑定方法值。它尚不支持 `scale(4)`，也不支持函数值 `f.apply(4)`。普通顶层函数碰巧名为 `apply`，不改变其他值的调用规则。

### 5.3 构造、分组与下标的边界

- `Point(...)`、`Some(...)` 等构造表达式先由名字解析识别构造器。当前 record 类型名不是可随意传递的一等值；本版不因此新增 companion object 或静态 `TypeName.apply`。
- `(expr)` 是分组，不能机械解释成一次 apply。
- `()` 不是 Unit 字面量；Unit 写作 `unit`。但 `f()` 是合法的空实参调用。
- `a[index]` 是下标语法；本次 apply 设计不改变数组索引规则，也不自动增加数组的 `a(index)` 语法。
- `name[T]` 是显式泛型实例化，和 `name(args)` 的值应用不同；方括号的具体含义由被引用符号决定。

## 6. 管道与函数组合

```mulang
def inc(x : Int) : Int { return x + 1; }
def double(x : Int) : Int { return x * 2; }

val process : Int -> Int = inc >> double;
print(process(3));              # 8
print(3 |> inc |> double);      # 8
print(3 |> inc >> double);      # 8
```

| 写法 | 含义 |
|---|---|
| `x \|> f` | 把 x 作为一个参数应用给 f |
| `f >> g` | 从左到右组合函数，调用时计算 g(f(x)) |
| `a >> n`，两个 Int | 整数右移 |

典型组合类型规则为：`f : A -> B`、`g : B -> C`，则 `f >> g : A -> C`。两侧边界类型必须相容。`1 >> inc` 不表示管道调用。

组合时先求值并保存左操作数的函数值，再求值并保存右操作数的函数值；调用组合函数时再依次执行它们。当前 VM 在组合时保存操作数，见第 16 节。左到右规则见第 7.1 节。

管道 `value |> function` 先求值并保存左侧 value，再求值右侧函数值，最后执行一次应用。即使降低为函数调用，也不能按普通 `function(value)` 的源码书写顺序提前求值右侧函数表达式；二者在操作数含副作用时可能具有不同的先后行为。

当前 `|>` 和函数组合按函数类型检查；仅具有 apply 成员的对象不自动参加这两种运算，必要时显式使用其绑定方法。

## 7. 运算符和优先级

下表从高到低。同一行的普通二元运算左结合；后置条件表达式及函数类型 `->` 按右结合处理。后置条件表达式已实现。

| 层级 | 形式 |
|---:|---|
| 13 | 后缀调用 `f(...)`、下标 / 泛型 `x[...]`、成员 `x.name` |
| 12 | 一元 `-`、`~` |
| 11 | `*`、`/`、`%` |
| 10 | `+`、`-` |
| 9 | `<<`、`>>` |
| 8 | `&` |
| 7 | `^` |
| 6 | `\|` |
| 5 | `<`、`<=`、`>`、`>=`、`==`、`!=` |
| 4 | `not` |
| 3 | `and` |
| 2 | `or` |
| 1 | `\|>` |
| 0 | `value_if_true if condition else value_if_false`，右结合 |
| 表达式入口，最低 | `$param => expr` |

因此：

```text
8 >> 1 + 1      = 8 >> (1 + 1)
x |> f >> g     = x |> (f >> g)
f >> g >> h     = (f >> g) >> h
f >> g(3)       = f >> (g(3))
not x < y       = not (x < y)
```

比较运算不是 Python 式链式比较。`a < b < c` 按 `(a < b) < c` 解析，通常不能通过类型检查；写作 `a < b and b < c`。

`and` / `or` 要求 Bool 操作数并短路求值，`not` 要求 Bool。位运算使用 `&`、`|`、`^`、`~`、`<<`、`>>`，基础操作数为 Int。

### 7.1 表达式求值顺序

**设计规定：普通严格求值表达式以 Java 的左到右顺序为准；没有明确的语言语义理由，不另设顺序。** 规则以 [Java 求值顺序](https://docs.oracle.com/javase/specs/jls/se25/html/jls-15.html#jls-15.7)、[方法调用顺序](https://docs.oracle.com/javase/specs/jls/se25/html/jls-15.html#jls-15.12.4) 和 [数组初始化顺序](https://docs.oracle.com/javase/specs/jls/se25/html/jls-10.html#jls-10.6) 为参照，只规定求值顺序，不改变 Mulang 的类型、运算符或运行时错误类别。

按括号、优先级和结合性确定的语法树递归求值；“左到右”指一个严格求值节点先完整求值左操作数并保存其值，再求值右操作数，不改变表达式的分组。非短路二元运算在两个操作数正常完成后执行；右侧改变某个绑定时，不重新读取已经保存的左侧值。保存对象引用不等于深拷贝对象。

| 形式 | 求值顺序 |
|---|---|
| 普通二元运算，包括自定义二元 operator | 左操作数、右操作数、运算 / operator 调用 |
| tuple / 数组字面量 | 各元素按源码从左到右，每个元素完整求值一次 |
| 字段读取 | 先求值 receiver，再读取字段 |
| 内建数组读取 `array[index]` | 数组引用、下标、边界检查、读取元素 |
| 函数或方法调用 | 先求值并保存 callee / receiver，再按下述逐次应用规则处理实参 |
| 函数组合 `f >> g` | 组合时先求值并保存 f，再求值并保存 g；调用时执行 g(f(x)) |
| 管道 `value |> function` | value、function、函数应用 |

函数调用保留默认柯里化，这是已确定、必须明确的语义边界：`f(a(), b())` 表示 `(f(a()))(b())`。先保存 callee、求值 a 并完成第一层应用，再求值 b 并完成第二层应用。Java 普通多实参调用在实参求值完后进入一次方法调用；Mulang 不能为模仿该物理调用形式而破坏源码的逐次应用等价关系。直接函数、函数值、绑定方法、函数值字段、对象 apply 以及部分应用都遵循这项边界，空调用仍须显式执行。

```mulang-design
val observation = (read_position(), read_velocity());
val result = left() + right();
get_robot().move(read_target());
```

上例依次遵循：先读取 position 再读取 velocity；先完成 left() 再计算 right()；先取得 robot 并确定所调用的方法，再计算 target，最后应用方法。

`and` / `or` 保留短路语义；后置条件表达式先求值条件，再仅求值选中分支；match 先求值被匹配表达式，再执行首个匹配分支。这些选择求值结构不按源码中各子表达式的位置无条件全部执行。lambda 创建不执行其 body，函数组合的创建不执行被组合函数。

任一步骤发生运行时错误，停止该表达式的后续求值，已经发生的副作用不回滚。后端优化须保持值、副作用、错误先后和应用边界，不能仅凭代数恒等式重排操作。普通赋值和复合赋值的检查 / 写回阶段分别见第 3.3、3.1 节；record / data 构造见数据类型规范第 6 节。数组逐元素初始化和循环遵循各自结构，尚未明确的细节留在草稿 D15；guard 是否采用仍由模式匹配议题决定。

当前规则是 Mulang 前端与 VM 后端共同的源码契约。普通函数及方法调用已实现 callee / receiver 先求值、逐次应用和失败停止，并保留部分应用的保存时机；回归覆盖直接函数与函数值、绑定方法、函数字段 / 数组元素、泛型、管道 / 组合及空调用边界。对象 apply 协议尚未实现，不能将本节的顺序规则视为该能力已经可用。

## 8. 数值、字符串和相等性

基础数值运算要求两侧类型一致。`+` 同时支持两个 String 的连接。`%` 对两个 Int 表示余数，对 String 与 Tuple 表示格式化。

```mulang
print(7 / 2);                          # 3
print(-7 / 2);                         # -3
print(7 % 2);                          # 1
print("hello, " + "Mulang");
print("%s: %d" % ("answer", 42));
print("%d" % (42,));
```

格式化支持 `%d`（Int）、`%s`（运行时显示）和 `%%`（百分号）。tuple 元素数必须与消耗参数的占位符匹配。

**设计结论：接受固定形式的内建字符串插值，暂缓实现。** 当前继续使用上述 `%` 格式化和已有字符串连接，不将插值列为近期实现要求。接受这一能力不表示插值已可解析或执行；具体前缀、转义、嵌入表达式边界、显示转换和多行形式等尚未决定的细节继续保留在 [mulang_spec_draft.md](mulang_spec_draft.md) 的 D08。

插值的设计方向只考虑一种内建形式，不扩展为可自定义插值器协议。既定三引号原样字符串仍不自动插值；若未来支持多行插值，须另行明确显式标记与规则。

有序比较接受相同数值类型。基础 `==` / `!=` 要求相同静态类型；标量按值比较，数组、tuple、record、闭包等对象当前按引用身份比较。自定义类型可以通过 operator 实现自定义比较。**已在 VM 实现：同一无参数 record / data 构造器每次返回同一对象**，因此重复构造的基础引用比较为相等；详细规则见 [数据类型规范第 7 节](design/data_types.md#7-无参数构造器的单例身份)。

整数除法在结果可表示时向零截断；除数为 0 报错。当前 VM 的 Float / Double 除法也拒绝零除数。移位位数须在 0 到 63 内。

整数溢出、部分有符号移位、NaN / Inf / 越界浮点转 Int 的跨平台语义尚未稳定；不能从当前 C++ 运算推定为统一回绕或 trap。[字节码规范](bytecode_spec.md)记录了这些限制。

## 9. Record、数组和 tuple

### 9.1 Record

record 定义新的名义积类型，字段默认不可更新，var 字段可更新；构造须显式提供全部字段。声明、构造、求值顺序、复制更新和解构边界的正式规则已独立移入 [type / record / data / enum 规范](design/data_types.md) 第 3、6 节。

**已在 VM 实现：空 record 的无参数构造器每次返回同一个对象**，见该文档第 7 节。

### 9.2 Array

```mulang
val numbers : Array[Int] = [1, 2, 3];
val zeroes = new Array[Int](3);
val sevens = new Array[Int](3, 7);
val empty = new Array[Int](0);
numbers[0] = sevens[1];
print(numbers[0]);
print(numbers.length());
```

非空数组字面量的元素必须类型一致。当前不支持 `[]` 字面量，空数组显式写 `new Array[T](0)`。

**已实现：数组字面量允许尾逗号。** `[1, 2, 3,]` 与 `[1, 2, 3]` 等价，详见第 9.4 节。这里的方括号 list 形式仍表示内建 Array，不增加新的 List 类型。

数组下标为 Int，必须处于 `[0, length)`。无显式初始化表达式时，仅可使用具有默认值的元素类型：Int、Float、Double 为零，Bool 为 false，String 为空串，Unit 为 unit，Array 为分别创建的空数组。

`new Array[T](n, expr)` 对每个元素分别计算初始化表达式；可用于没有默认值的 record 或函数元素类型，不表示先计算一次 expr 再复制引用。

当前普通读取 `a[i]` 按数组类型检查；自定义下标赋值可通过 `__setitem__` 方法支持，但这不表示已经实现通用 `__getitem__` 读取协议。

### 9.3 Tuple

```mulang
val pair : Tuple[Int, String] = (1, "one");
val single : Tuple[Int] = (42,);
print(pair);
print(single);
```

tuple 可以异构；`(x)` 是分组，`(x,)` 才是单元素 tuple。当前无空 tuple 字面量或通用 tuple 下标读取语法。**设计规定，待实现：固定长度 tuple 的 val 解构声明**，详见第 3.2 节；当前实现尚未支持。**已实现：多元素 tuple 字面量也允许尾逗号**，例如 `(1, "one",)`，详见第 9.4 节；单元素 tuple 所需的逗号已支持。

### 9.4 字面量中的尾逗号

**已实现：尾逗号仅允许用于 tuple 与数组（方括号 list 形式）字面量。** 不要求换行，单行和多行写法遵循相同规则：

```mulang
val pair = (1, "one",);
val single = (42,);
val numbers = [1, 2, 3,];
```

尾逗号不增加元素、不创建空槽位，也不改变类型或求值顺序。`(x)` 仍是分组，`(x,)` 仍是单元素 tuple。

函数、方法、构造器及 apply 调用的实参列表不接受尾逗号；声明形参、record / variant 字段、模式字段、类型实参、泛型形参及导入列表也不接受。内层字面量可以使用尾逗号，但不能把它解释为外围调用的尾逗号：

```text
f((1, 2,))   合法形式：一个 tuple 实参
f([1, 2,])   合法形式：一个数组实参
f(1,)        非法：调用实参列表尾逗号
f((1, 2),)   非法：外围调用实参列表尾逗号
```

`(,)`、`[,]` 这类只有逗号而没有元素的形式非法；连续逗号也不表示空元素。本设计不引入空数组或空 tuple 字面量，不改变已有零参数调用和默认柯里化规则。

Mulang parser 按语法位置区分字面量元素列表与调用 / 声明列表，不全局忽略尾逗号。回归覆盖单行及多行字面量、单元素 tuple、嵌套字面量实参、非法空槽位，以及调用、下标、声明字段和类型列表中尾逗号的拒绝。

## 10. 类型别名与泛型

```mulang
type IntOp = Int -> Int;
type Endo[T] = T -> T;

record Box[T] {
    value : T
}

def identity[T](x : T) : T {
    return x;
}

val boxed : Box[Int] = Box(1);
val f : IntOp = identity[Int];
print(identity("hello"));
print(f(boxed.value));
```

别名使用 `type Name[params] = Type;`。泛型定义和显式实参都用方括号；构造器和函数调用可根据值实参推导部分类型参数。不能唯一确定时须显式给出。

type / record / data / enum 分别承担透明别名、名义积类型、无 case 子类型的名义封闭和类型，以及编译期常量域的职责。本阶段不引入 opaque / newtype，也不引入开放继承。声明与构造的详细规则已独立移入 [type / record / data / enum 规范](design/data_types.md)；本节继续规定通用泛型与编译期参数形式。

裸泛型函数名不是自动实例化的一等函数值；`identity[Int]` 是明确实例化后的函数值。类型别名也不创建额外的构造器。

支持 Int 常量泛型和 Int 参数包：

```mulang
record Matrix[T, M : Int, N : Int] {
    data : Array[T]
}

record Buffer[T, Dims : Int...] {
    data : Array[T]
}

val matrix : Matrix[Int, 2, 3] = Matrix[Int, 2, 3](new Array[Int](6));
val tensor : Buffer[Int, 2, 3, 4] = Buffer[Int, 2, 3, 4](new Array[Int](24));
print(matrix.data[0]);
print(tensor.data[0]);
```

`T` 为类型参数，`N : Int` 为一个编译期 Int 参数，`Dims : Int...` 为 Int 参数包；引用包时可以写 `Dims...`。常量参数当前需显式提供。本版不宣称支持任意常量表达式或任意种类参数包。enum case 可作为类型实参；限定泛型参数只能取某个 enum case 的约束语义已明确，但源码拼写仍待决定，不能把 `<:` 当作已经支持的 token。

内建 Tensor 的完整规则见 [Tensor 设计与实现](design/tensor.md)。`Tensor[D, Dims...]` 使用 std.tensor 的 F32/F64/I64/BOOL case 类型；维度可为非负常量或 `_`，静态维度只可放宽到动态维度，反向使用 assert_shape。元素访问仅用 get/set，view 共享 storage，clone 深拷贝。Tensor 泛型函数按具体 dtype/shape 特化并检查实例正文；这不改变其它泛型的既有边界。

## 11. Data、Enum 与模式匹配

data 声明名义封闭和类型，采用 `data Name[params] = Ctor | Ctor { fields };`，允许单构造器、无载荷或命名字段载荷；构造器本身不引入类型。enum 使用 `enum Name = Case1 | Case2;`，首版无载荷、无泛型参数，每个 case 声明独立类型并建立 `Case <: Enum`，不能由外部扩展。声明与迁移规则见 [数据类型规范](design/data_types.md) 第 4、5、9 节。

`Some(1)` 的静态类型是 `Option[Int]`；`F32()` 的静态类型则是 F32，可用于要求 DType 的位置。case 到 enum 的转换不表示类型相等，也不穿透 Array、名义泛型或函数签名；不增加字段继承、实现继承或方法重写。不新增 `Option.Some` / `DType.F32` 一类类型限定构造器语法，现有模块限定名继续保留。

**已在 VM 实现：空 record、data 无载荷构造器和 enum case 使用显式 Ctor() 调用，每次取得同一个对象。** enum case 上转为所属 enum 后身份保持。data / enum 均不隐式转换为 Int，也不自动提供 ordinal；基础比较仍要求相同静态类型。对象身份与运行时表示见该文档第 5、7、8 节。

`match expr { case Pattern => Body ... }` 当前是语句。case body 可以是一条带分号的简单语句，也可以是 `{ ... }`。pattern 支持：

```text
Ctor
Ctor { field1, field2 }
Ctor { field1 = local_name, field2 }
```

pattern 中的字段名可直接绑定同名局部变量，也可以重命名。绑定只在该 case 内可见。data 的匹配须穷尽所有 constructor，不能匹配其他 data 的 constructor；enum 不创建运行时值，不参与 match；常量参数可进行同域 ==/!= 编译期比较，运行时和类型用 data。

**设计规定，待实现：同一构造器允许多个 case，按源码顺序选择首个匹配分支。** 穷尽检查须考虑字段约束，不能因出现过构造器名就判定覆盖该构造器的全部值；被此前分支完全覆盖、确定不可达的 case 须报编译错误。正式规则见 [pattern_match.md](design/pattern_match.md) 第 7.4 节，当前每个构造器至多一个 case 的实现限制须移除。

record 也支持按其构造器和字段匹配。当前没有字面量 pattern、嵌套 pattern、`_` 通配 pattern、case guard 或 `match` 表达式结果。通配符、Int / String / Bool / Unit 字面量、嵌套 record / data / enum 与固定长度 tuple 模式，以及 match 表达式均已确定采用，待实现；正式规则按用户指定保存在 [pattern_match.md](design/pattern_match.md) 第 4.1.1—4.1.3、4.2 节。guard、顶层整值绑定等其他扩展仍为草案。

## 12. 方法、trait 与 operator

### 12.1 方法和绑定方法值

```mulang
record Counter {
    var value : Int
}

implement Counter {
    def add(self : Self, amount : Int) : Int {
        self.value += amount;
        return self.value;
    }
}

val counter = Counter(0);
val advance : Int -> Int = counter.add;
print(counter.add(2));
print(advance(3));
```

`implement Type { ... }` 为名义类型声明方法。第一个参数是 receiver，类型须与目标类型匹配，通常写 `self : Self`。`Self` 表示具体实现类型；方法使用点不再传 receiver。

`counter.add` 可以作为绑定方法值，`counter.add(2)` 是立即调用。`self` 没有写 `var` 并不禁止更新其可变字段；它限制的是 receiver 局部绑定的重新赋值。

泛型实现写 `implement Box[T] { ... }`；实现参数由头部绑定。本版没有独立的泛型方法参数列表语法。

### 12.2 Trait

```mulang
trait Measurable {
    def area(self : Self) : Double;
}

record Square {
    side : Double
}

implement Measurable for Square {
    def area(self : Self) : Double {
        return self.side * self.side;
    }
}

val shape : Measurable = Square(3.0);
print(shape.area());
```

trait 声明方法签名，`implement Trait for Type` 必须提供全部匹配实现。record 和 variant 均可作为目标，符合约束的具体值可以用于 trait 类型，调用按具体运行时类型派发。

泛型形式为 `trait Iterator[T] { ... }` 及 `implement Iterator[T] for BoxIter[T] { ... }`；impl 参数绑定由 `for` 后的目标类型引入。

trait object 上允许 receiver 位置的 Self，返回 Self 时在 trait 视角下视作对应 trait 类型。非 receiver 参数中的 Self 不满足当前 object-safety 规则，不能通过 trait-typed receiver 调用。详见 [trait.md](trait.md)。

#### 12.2.1 实现唯一性与定义归属

**P1-01 已实现源码、Core 交接、公共导入/导出及独立库合并检查。** `implement Trait for Type` 声明全程序唯一的类型实现，不是由局部作用域、导入顺序或调用位置选择的实例值。同一个 trait 与目标类型的组合不能同时采用多个实现；独立编译的库合并时，也必须检查实现冲突。

实现所在模块必须定义 trait 或目标类型中的至少一个。因此，本模块 trait 可以为外部类型提供实现，外部 trait 可以由本模块为本模块类型实现；trait 和目标类型均由外部模块定义时，本模块不能提供该实现。

定义归属以原声明的模块身份为准；导入、重导出或透明类型别名不转移定义归属。目标类型按外层名义声明确定归属，实参不会改变该声明的模块。当前 impl 头对目标全部参数生效：参数必须是与目标同种类、同顺序、同约束的新绑定。不接受具体实参特化、加强约束、blanket impl 或优先级覆盖。同一 trait 声明与目标名义声明只允许一个 impl，参数改名或 trait 实参不能绕过；不引入多实例选择。enum 常量不参与实现；编译期常量域/表达式/pack 规则见 [P1-06](design/constant_generics.md)。

对象安全是动态调用限制：receiver 可用 Self；其他参数含 Self、或返回类型嵌套 Self 时，不允许通过 trait 值调用。直接返回 Self 时将结果视为该 trait。需要确定其他参数类型时，可用 `Equal[Other]` 并经 `Equal[Point]` 等确定接口动态调用。具体类型上的调用不受 trait 值隐藏类型的限制。

### 12.3 运算符实现

```mulang
record Vec2 {
    x : Int,
    y : Int
}

implement Vec2 {
    operator + (self : Self, other : Self) : Self {
        return Vec2(self.x + other.x, self.y + other.y);
    }
}

val sum = Vec2(1, 2) + Vec2(3, 4);
print(sum.x);
```

可声明的 operator 为 `+ - * / % & | ^ << >> ~ < <= > >= == !=`。二元 operator 接收 receiver 和一个显式参数；`~` 只接收 receiver。`and`、`or`、`not`、`|>` 不在当前 operator 声明列表中。operator 不改变 token 的优先级和结合性。

## 13. 控制流与迭代

```mulang
var total = 0;
for (i in 0:5) {
    if (i == 2) { continue; }
    total += i;
}

while (total < 10) {
    total += 1;
    if (total == 10) { break; }
}

if (total == 10) {
    print(total);
} else {
    print(0);
}
```

- `if (cond) { ... } [else { ... }]` 和 `while (cond) { ... }` 的条件必须为 Bool。
- 上述 if / while 语句的条件括号、语句块花括号均不可省略。`else if` 不是当前独立语法，可在 else 块内写另一个 if。后置条件表达式另见第 13.1 节。
- `break;` / `continue;` 只能出现在循环体中，作用于最近一层循环。
- `for (i in start:stop[:step])` 使用 Int 边界，start 包含、stop 不包含，默认 step 为 1；负步长可显式写 `for (i in 5:0:-1)`。
- step 应为非零值；当前 VM 缺少明确的零步长拒绝逻辑，不应依赖零步长行为。
- for 的循环变量不可重新赋值，只在循环体作用域中可见。

```mulang
val values = [1, 2, 3];
for (value in values) {
    print(value);
}
```

`for (value in expr)` 使用 `expr.iter()` 获得 iterator，通过 `has_next()` 和 `next()` 迭代。数组提供内建实现，自定义名义类型可实现同名方法。本版没有列表推导式；列表可以通过 variant 和迭代协议实现。

### 13.1 后置条件表达式

**已实现：采用后置条件表达式。** 唯一的条件表达式写法为：

```text
value_if_true if condition else value_if_false
```

不增加前置 `if (condition) value_if_true else value_if_false` 表达式；现有带花括号的 if 语句继续保留。后置形式遵循 [Python 条件表达式](https://docs.python.org/3/reference/expressions.html#conditional-expressions) 的书写方式、选择求值规则和右结合方式，同时沿用 Mulang 的静态类型要求。

```mulang
val abs = $x : Double => -x if x < 0.0 else x;
val speed = 0.0 if obstacle else 0.3;
val label = "negative" if x < 0.0 else "zero" if x == 0.0 else "positive";
```

规则如下：

- else 必须存在；条件不要求括号，也可用括号明确分组。
- 先求值 condition，且只求值一次；条件为 true 时只求值真分支，否则只求值假分支。未选中的分支不执行，不产生副作用或运行时错误。
- condition 必须为 Bool，不采用 Python 的任意值真值转换。
- 两个分支都必须通过静态类型检查。已有期望类型时，两分支分别按该类型检查，包括合法的联合成员注入；没有期望类型时，两分支类型须一致，允许别名归一化，不自动推导新联合或公共父类型，不进行隐式数值转换。
- 两个分支都是表达式；本设计不增加任意值块、隐式块末尾返回或表达式内的 return / break / continue。
- 可以出现在绑定初始化、return 的值、实参、lambda 体等表达式位置；语句和声明的结尾分号仍按现有规则处理。

优先级低于管道、逻辑、比较和算术运算，高于 lambda。假分支可继续接条件表达式，形成右结合：

```text
a if c1 else b if c2 else c
= a if c1 else (b if c2 else c)

$x : Double => -x if x < 0.0 else x
= $x : Double => (-x if x < 0.0 else x)

x |> f if ready else fallback
= (x |> f) if ready else fallback
```

若真分支或条件本身包含条件表达式，使用括号。lambda 作为真分支或条件时也须用括号明确其范围；假分支可使用完整表达式，包括 lambda。要先选择管道目标，再传入 x，写作 `x |> (f if ready else g)`。

Mulang parser 生成 EConditional(condition, true_branch, false_branch)，AST JSON 序列化与模块名称改写保留该结构。类型检查同时检查条件与两分支，并向分支传递期望类型；VM 代码生成使用跳转，仅执行选中的分支。前端与执行回归覆盖 lambda 体、嵌套右结合、管道优先级、条件恰好求值一次、未选分支不执行、跨模块名称，以及非 Bool 条件和分支类型不一致的诊断。

## 14. 模块、导入与导出

一个 `.ms` 文件对应一个模块。可在文件开头写 `module a.b;`，一个文件最多一条，显式名称须与搜索根目录下的文件路径相容。

下列模块分别保存为 `spec/util.ms` 和 `spec/main.ms`，将其父目录加入模块搜索路径。

```mulang-module
module spec.util;

export val base : Int = 40;
export record Box[T] {
    value : T
}
export def inc(x : Int) : Int {
    return x + 1;
}
```

```mulang-module
module spec.main;

import spec.util as util;
from spec.util import inc as next;

val boxed : util.Box[Int] = util.Box(next(util.base));
print(boxed.value);
```

支持的形式为：

```text
module a.b;
import a.b;
import a.b as alias;
from a.b import name, other as local;
export val name = expr;
export def name(...) { ... }
export record Name { ... }
export type Name = Type;
export data Name[params] = Ctor1 | Ctor2 { fields };
export enum Name = Case1 | Case2;
export trait Name { ... }
export extern def name(...) : Type;
```

其中 export data 和 export enum 已实现。data 沿用现有 variant 可见性与构造器导出规则；enum 还须公开 case 类型、所属关系及完整构造器集合，导入别名不能改变声明身份。

未写别名的 `import a.b;` 默认使用末段名字 `b`。导入成员只暴露显式导出的 API；模块限定名可以出现在值和类型位置。没有 `import *` 或运行时动态 import。

名字解析和类型检查发生在编译期：导入提供符号来源及类型信息，不读取变量的运行时值。当前 linker 加载源码依赖、检查循环、改写限定名并按依赖顺序组合程序；C++ 前端也支持带公共类型 metadata 的独立库导入，外部声明引用按模块、owner、kind 和原始名称解析为会话内声明句柄，库内整数不作全局身份。普通非泛型 record 的字段类型和可变性由 schema 5 公共 metadata 提供；trait/variant 和泛型模板的完整 lowering 仍要求当前格式 compiler checkpoint。

导入图须无循环，模块 / 导入 / 导出以及 type、record、data、enum、trait、implement 等模块级声明不能放在函数或控制流块内。文件可以包含入口执行语句，不要求全部顶层内容都是声明。

## 15. 原生接口与打印

原生函数通过模块中的声明引入：

```mulang-module
module spec.native;
export extern def clock() : Double;
```

`extern def` 必须声明参数和返回类型，末尾为 `;`，没有函数体。编译器检查调用签名，运行时绑定原生模块提供的实现。本版 VM ABI 支持 Unit、Bool、Int、Double、String；extern 的 ABI 与普通函数可表达的类型范围不同。

`print(expr);` 当前是特殊语句，不是可传递的普通函数值。它输出对象的显示形式并换行。复杂对象打印格式不是稳定的数据序列化协议。

## 16. 实现状态与待对齐事项

已落地第 1.4、1.5、3.1、3.3、9.4、13.1 节，以及数据类型专题第 6 节的 record / 旧 variant 构造器初始化顺序。后续建议按以下依赖顺序继续，每批均同步 Mulang 前端、VM lowering、回归与自举种子：

1. 调用基础已对齐：函数调用的 callee、实参、逐次应用和失败顺序，以及复合赋值、普通赋值、构造器初始化均已完成；继续补齐下列调用协议。
2. 调用协议：`() -> T` / `$() => expr`、对象 apply 与函数 `.apply`；已有函数调用保留显式空调用边界。
3. 数据声明已完成 data / export data 迁移、enum / export enum 编译期常量域、VM 的 record/data 无参数构造器单例；固定 tuple 的 val 解构仍待实现。联合基础形式和 match 类型绑定已接入，不引入 is。
4. 模式匹配：通配与字面量、递归结构模式、多 case 覆盖和不可达检查、match 表达式。

以上只安排已确定的规则；草稿中的未决设计不因此成为实现要求。泛型正文验证及类型安全收紧须结合 [类型系统实现审计](design/type_system.md) 的前置约束推进。

| 能力 | 当前状态 / 本规范要求 |
|---|---|
| 函数值、lambda、闭包、部分应用 | 已实现默认柯里化、逗号 / 连续调用等价、部分应用、返回函数和绑定方法；实际 arity 只用于保留语义的传参优化 |
| 跨任务消息隔离 | 已确定普通任务禁止全局读写、无特权线程、普通数据深拷贝与显式资源能力边界；资源层与任务运行时待实现，见第 4.5 节 |
| 值调用使用 apply 协议 | 本次确定的设计；普通函数调用已实现，对象自动 apply 和函数显式 `.apply` 待实现 |
| apply 成员对应的对象到函数隐式转换 | 未规定；使用显式绑定方法 |
| 普通函数和方法的命名实参 | 设计上不采用；普通调用使用位置实参和必要的注释，构造器的命名字段初始化继续保留 |
| 默认参数 | 设计上不采用；省略剩余参数使用部分应用，不自动补默认值 |
| `_` 占位符 lambda | 设计上不采用；固定非前缀参数等操作使用显式 lambda |
| 单表达式 def 函数体 | 设计上不采用；简单表达式函数使用 val 绑定 lambda |
| 后置条件表达式 | 已实现 `a if condition else b` 的解析、期望类型检查与 VM 选择求值；前置条件表达式不采用 |
| 零参数函数类型与 lambda | `() -> T` 和 `$() => expr` 已确定，待实现；既有 `def f()` 与空实参调用已支持，完整类型与调用规则待对齐 |
| 多参数 lambda 简写 | 设计上暂不采用；使用嵌套单参数 lambda |
| 多行原样字符串 | 已实现三引号形式；原样保留内容、不解析转义或插值，lexer / AST / VM 回归覆盖字节与诊断 |
| Int 数字分隔符与进制写法 | 已实现 `_`、0x / 0X、0b / 0B，复用常量泛型；见第 1.5 节，完整整数边界解释仍在草稿 D18 |
| 固定形式的内建字符串插值 | 设计方向已接受，暂缓实现；当前使用已有 `%` 格式化，剩余语法与语义细节保留在草稿 D08 |
| Record 局部复制更新 | 设计上暂不增加；使用完整构造或显式定义的普通方法 |
| type / record / data / enum 声明 | data / enum 及其导出、封闭 case 子类型已实现；旧 type 和类型统一迁移为 data，见 [数据类型规范](design/data_types.md) 第 9 节 |
| 无参数构造器的单例身份 | VM 已实现空 record、无载荷 data 和 enum case 的重复构造返回同一对象，并将单例缓存纳入 GC 根；见 [数据类型规范](design/data_types.md) 第 7、9 节 |
| 字面量尾逗号 | 已实现 tuple 和数组字面量尾逗号；调用实参、下标及其他列表不接受 |
| Tuple 的 val 解构 | 已确定固定长度、一层普通名字或 `_` 忽略项，待实现；右侧静态检查且完整求值一次，其他扩展仍待讨论 |
| Record 的 val 解构 | 设计上暂不支持；使用普通 val 与字段访问，已有 match 字段模式保留 |
| record / variant / trait / 泛型 / 模块 | 基础形式已实现，以本规范所列范围为限 |
| `>>` 组合操作数的保存时机 | VM 在组合时保存；原 Python 后端已退役 |
| 复合赋值的求值次序 | 已实现独立复合赋值 AST，并保存目标和旧值、计算右侧、运算、写回；见第 3.1 节 |
| 构造器初始化的求值次序 | record / 旧 variant 已按调用点源码顺序从左到右，各求值一次，再按声明字段排列结果；data 迁移沿用 |
| 普通表达式及调用的求值次序 | 普通函数及方法调用已按 callee 优先、逐层求值与应用实现；保留短路 / 条件选择和显式空调用边界，见第 7.1 节；对象 apply 待实现 |
| 普通赋值的求值次序 | 已实现并验证目标、右侧和写入顺序；普通数组赋值在右侧之后检查越界，见第 3.3 节 |
| 循环与逐元素初始化的剩余求值细节 | 已定规则继续生效；剩余次数、协议与错误时机问题保留在草稿 D15 |
| 数值边界和范围 step 为零 | 部分行为未稳定；详见第 8、13 节 |
| match 表达式 | 已实现；正式规则见 [pattern_match.md](design/pattern_match.md) 第 4.2 节 |
| match 通配符 | 顶层 `case _` 和命名字段中的 `field = _` 已实现；正式规则见 [pattern_match.md](design/pattern_match.md) 第 4.1.1 节 |
| 字面量模式 | Int（含负数）、String、Bool、Unit 已实现；Float / Double 暂不支持，正式规则见 [pattern_match.md](design/pattern_match.md) 第 4.1.2 节 |
| 联合与类型测试 | 联合归一化、成员包含、注解 / 泛型实参和基础代码生成已实现；match 类型绑定与局部具体类型已实现，不引入 is，未开放联合基础相等比较，见第 2.1 节及模式匹配第 4.5 节 |
| 同构造器多 case 与不可达检查 | 已确定按源码顺序选择首个匹配，覆盖检查考虑字段约束，确定不可达的 case 为编译错误，已实现；正式规则见 [pattern_match.md](design/pattern_match.md) 第 7.4 节 |
| 递归结构模式 | 嵌套 record / data 和固定长度 tuple 模式已实现；见 [pattern_match.md](design/pattern_match.md) 第 4.1.3 节，不同步扩展 val 解构或 guard |
| 空数组字面量、空 tuple、模式 guard、let、class / object 语法 | 当前未定义或未实现 |
| 可序列化的模块类型接口 | 尚未实现，不等于现有 `.mlgb` 的运行时类型表 |

实现新 apply 协议时，至少覆盖：函数的两种调用写法等价、record 方法 / 函数值字段应用、绑定 receiver、空参数、部分应用、连续调用、错误诊断，以及 receiver 和参数不被重复求值。普通调用、构造器、索引和泛型实例化仍应分别完成名字解析与类型检查。

## 17. 核心语法摘要

以下 EBNF 是正文的摘要，`{ X }` 表示重复，`[ X ]` 表示可选；它不替代各节的类型与作用域规则，也未展开全部泛型、trait 和模块产生式。

其中 data 和 enum 声明已实现，type 仅保留透明别名产生式，右侧类型表达式允许联合。match 类型绑定已实现并加入 EBNF。旧 type 和类型源码已迁移为 data；详细规则见 [数据类型规范](design/data_types.md) 第 1—5、9 节。

```ebnf
program      ::= { statement }
block        ::= "{" { statement } "}"
statement    ::= simple ";"
               | "def" ID [ generic_params ] params [ ":" type ] block
               | "record" ID [ generic_params ] "{" [ fields ] "}"
               | "if" "(" expr ")" block [ "else" block ]
               | "while" "(" expr ")" block
               | "for" "(" ID "in" expr [ ":" expr [ ":" expr ] ] ")" block
               | "match" expr "{" case { case } "}"
               | trait_decl | implement_decl | module_decl | import_decl | export_decl

simple       ::= ("val" | "var") ID [ ":" type ] "=" expr
               | "val" tuple_binding "=" expr
               | "var" ID ":" type
               | "type" ID [ generic_params ] "=" type
               | "data" ID [ generic_params ] "=" constructors
               | "enum" ID "=" enum_cases
               | target ("=" | "+=") expr
               | "return" expr | "break" | "continue"
               | "print" "(" expr ")"
               | "extern" "def" ID params ":" type
               | expr

params       ::= "(" [ param { "," param } ] ")"
tuple_binding ::= "(" tuple_binding_item "," ")"
                | "(" tuple_binding_item "," tuple_binding_item { "," tuple_binding_item } ")"
tuple_binding_item ::= ID | "_"
param        ::= [ "var" ] ID ":" type
fields       ::= field { "," field }
field        ::= [ "var" ] ID ":" type
constructors ::= constructor { "|" constructor }
constructor  ::= ID [ "{" [ data_fields ] "}" ]
data_fields  ::= data_field { "," data_field }
data_field   ::= ID ":" type
enum_cases   ::= ID { "|" ID }
case         ::= "case" pattern "=>" (block | simple ";")
pattern      ::= ( ID | "_" ) ":" type
               | "_" | literal_pattern | pattern_name [ "{" [ pattern_fields ] "}" ]
               | "(" pattern ")"
               | "(" pattern "," [ pattern { "," pattern } ] ")"
pattern_name ::= ID { "." ID }
pattern_fields ::= pattern_field { "," pattern_field }
pattern_field ::= ID [ "=" pattern ]
literal_pattern ::= int_literal | "-" int_literal | string_literal
                  | "true" | "false" | "unit"
int_literal  ::= decimal_digits
               | ("0x" | "0X") hex_digits
               | ("0b" | "0B") binary_digits

type         ::= union_type [ "->" type ]
               | "(" ")" "->" type
union_type   ::= atomic_type { "|" atomic_type }
expr         ::= "$" lambda_params "=>" expr
               | conditional_expr
lambda_params ::= [ "var" ] ID [ ":" type ]
               | "(" ")"
conditional_expr ::= pipe_expression [ "if" pipe_expression "else" expr ]
postfix      ::= primary { call | "[" expr { "," expr } "]" | "." ID }
call         ::= "(" [ call_arg { "," call_arg } ] ")"
call_arg     ::= expr | ID "=" expr
target       ::= postfix
array_literal ::= "[" expr { "," expr } [ "," ] "]"
tuple_literal ::= "(" expr "," ")"
               | "(" expr "," expr { "," expr } [ "," ] ")"
```

`array_literal` 与多元素 `tuple_literal` 的可选尾逗号已实现；单元素 tuple 沿用所需的逗号。`primary` 中的数组 / tuple 字面量使用这些产生式。`tuple_binding` 是第 3.2 节已确定、待实现的 val 解构形式；单元素形式的逗号用于标识 tuple，多元素绑定不接受尾逗号。call、params、fields 等其他列表没有可选尾逗号，完整范围见第 9.4 节。

`pattern` 的通配、字面量、递归构造器和 tuple 形式均已确定、待实现，正式规则见模式匹配专题文档第 4.1.1—4.1.3 节。裸名字在顶层须解析为构造器，在字段或 tuple 元素位置可按该文档规则创建局部绑定；不能只凭 ID 产生式开放顶层整值绑定。多元素 tuple 模式不接受尾逗号，单元素模式的逗号用于标识 tuple。

`int_literal` 为无符号的整数字面量 token；各进制的 digits 是相应数字串，允许在数字之间插入一个或多个 `_`，完整词法及实现状态见第 1.5 节。`string_literal` 沿用第 1 节已确定的字符串形式，不包括格式化或插值匹配。

`pipe_expression` 使用第 7 节从管道到后缀调用的现有优先级；`conditional_expr` 的可选 if / else 部分已实现，完整规则见第 13.1 节。零参数函数类型和 `lambda_params` 的空参数形式也是设计规定，待实现，完整规则见第 2、4.3 节；这不增加独立的 `()` 值。`primary` 包括字面量、名字、括号分组、数组 / tuple 字面量和 `new Array`；字符串字面量包括第 1.3 节的普通形式及第 1.4 节的三引号原样形式。赋值还必须通过左值合法性检查；命名 call_arg 仅可用于已定义的构造器命名字段初始化，普通函数及方法调用不接受。`postfix` 的方括号既用于下标，也用于名字解析后的泛型实例化。

## 18. 实现与测试来源

以下同时列出当前 Mulang 实现入口与开头标注的历史对照来源。旧 OCaml 编译器与测试路径已移除，历史路径只用于追溯。

- `compiler/lexer.mll`（对照基线历史路径）：token、注释、字面量。
- `compiler/parser.mly`（对照基线历史路径）：OCaml grammar。
- [new_parser/lexer.ms](../new_parser/lexer.ms)、[new_parser/parser.ms](../new_parser/parser.ms)：Mulang 自解析实现及表达式优先级。
- `compiler/typechecker.ml`（对照基线历史路径）：基础语义的类型检查对照基线。
- [new_parser/typechecker.ms](../new_parser/typechecker.ms)、[new_compiler/codegen.ms](../new_compiler/codegen.ms)：当前类型检查、表达式类型表与 VM lowering。
- [spec_test.ms](../test/mulang/tests/spec_test.ms)、[frontend_driver.ms](../test/mulang/programs/frontend_driver.ms)：本轮已实现规则的执行、token、AST、JSON 与类型回归。
- `compiler/mulang.ml`（对照基线历史路径）、[new_parser/linker.ms](../new_parser/linker.ms)：模块解析与名称处理。
- `test/test_mulang.ml`（对照基线历史路径）、[new_parser/tests/syntax.ms](../new_parser/tests/syntax.ms)：执行 / 类型检查测试和语法样本；语法样本能解析不表示能通过类型检查。
- [type_infer.md](type_infer.md)、[trait.md](trait.md)、[module.md](module.md)：专题说明；历史设计建议须与实现状态区分。原 record.md 历史设计记录已并入 [数据类型规范](design/data_types.md)。

本文的 `mulang` 代码块用于展示当前基础语法，`mulang-design` 标记待实现的设计，`mulang-module` 标记需保存到相应模块文件并配置依赖的示例。这些标签只属于 Markdown，不属于 Mulang 语法。
