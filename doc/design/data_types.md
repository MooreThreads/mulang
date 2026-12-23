> 2026-11-18：P1-06 已将 enum 迁移为编译期常量集合，Tensor dtype 查询返回 String。详见 [常量泛型](constant_generics.md)。运行时和类型使用 data。

# Mulang Type / Record / Data / Enum Specification

本文独立规定 Mulang 的 type / record / data / enum 声明、构造和值语义，承载已经确定的语言设计结论，与 [基础规范](../mulang_spec.md) 共同构成源码规范。详细规则以本文为准，基础规范保留摘要和入口；模式匹配的详细规则仍由 [pattern_match.md](pattern_match.md) 规定。

实现状态必须与设计结论区分：record、透明别名和旧 variant 的基础形式已有实现；构造器初始化顺序已在 record 和旧 variant 路径落地。data / enum 声明、封闭 enum case 子类型、联合类型的基础检查与代码生成，以及 VM 无参数构造器单例均已实现。类型测试 / 分支收窄仍为 **设计规定，待实现**，其源码拼写按用户决定暂缓；泛型正文验证和更完整推导沿用类型系统专题的待办边界。其余仍标为待实现或待定的能力，不因已完成上述基础路径而视为完成。

## 1. 四种声明的职责

**已实现：采用 type / record / data / enum 四种声明。**

| 声明 | 含义 | 创建的类型 |
|---|---|---|
| `type Name = Type;` | 透明别名，右侧允许联合类型表达式 | 不创建新的名义类型 |
| `record Name[params] { fields }` | 名义积类型 | record 类型 |
| `data Name[params] = Ctor1 \| Ctor2 { fields };` | 名义封闭和类型 | data 类型；构造器不引入子类型 |
| `enum Name = Case1 \| Case2;` | 编译期常量集合 | 常量域与成员身份，不创建值类型 |

```mulang-design
type Distance = Double;
type Num = Int | Float | Double;
record Point { x : Double, y : Double }
data Option[T] = None | Some { value : T };
enum DType = F32 | BF16 | I64;
```

type 的右侧只能是类型表达式，不声明构造器。data 即使只有一个无载荷构造器，也明确创建新类型；不根据右侧名字是否已存在或是否出现竖线来猜测声明类别。

**设计结论：本阶段不引入 opaque / newtype。** 需要名义区分的封装使用 record 或 data，均不承诺零开销表示。newtype 不用于多构造器和类型；将来若需要独立类型身份且保证复用底层表示，再单独设计。

四种声明均位于模块顶层。导出 type/record/data/enum 保留原声明身份。data 构造器沿用模块级名字解析；enum 成员仅在常量实参和编译期比较位置使用。导入/重导出不会创建新的常量或类型身份。


不引入开放继承体系。enum 不建立子类型，联合类型的成员包含关系不创建可扩展的名义父类型。

## 2. Type：透明别名

```mulang
type Distance = Double;
type IntOp = Int -> Int;
type Endo[T] = T -> T;
```

type 只为已有类型提供另一个名字，不创建新的名义类型、包装对象或构造器。Distance 与 Double 类型等价；需要防止米和弧度混用时，使用单字段 record。

```mulang-design
type A = B;          # B 必须解析为已有类型
data Marker = Mark;  # 声明 Marker 类型及无载荷构造器 Mark
```

泛型别名使用 `type Name[params] = Type;`。通用泛型实参推导、显式实例化及编译期 Int 维度参数见 [基础规范第 10 节](../mulang_spec.md#10-类型别名与泛型)；维度参数包的未决范围仍保存在草稿 D16。

### 2.1 联合类型与 data 的区别

**已实现基础形式：`A | B` 是类型表达式，表示值可以属于 A 或 B。** type 始终只声明透明别名，不因右侧出现 `|` 就声明构造器或创建名义类型。

```mulang-design
type Num = Int | Float | Double;
type Either[A, B] = A | B;

val integer : Num = 1;
val decimal : Num = 1.5;     # 保留字面量原有的浮点类型，不转成 Int

data Number = Integer { value : Int } | Floating { value : Double };
val wrapped : Number = Integer(1);
```

Num 不产生 Num()、Integer 或其他构造器。成员值进入联合时不增加源码可观察的包装对象、不改变原始数值类型；Number 则必须通过其数据构造器取得值。需要区分两个含义不同的 Int 分支时使用 data：`Int | Int` 只有一个成员，不能区分业务含义。

联合是可组合的类型表达式，允许用于注解、字段和类型实参，例如 `Array[Int | String]`，不限于 type 右侧。`|` 的优先级高于 `->`，因此 `Int | Float -> String` 表示 `(Int | Float) -> String`，`Int -> Float | Double` 表示 `Int -> (Float | Double)`；联合函数类型须显式写成 `(Int -> Int) | (String -> String)`。

### 2.2 相等、包含与操作边界

- 联合按成员集合归一化：不考虑顺序，展开嵌套联合，消除归一化后严格相等的重复成员；只剩一个成员时归约为该类型。沿用透明别名规则，不允许通过递归别名构造无限展开。
- 严格相等与值可赋值关系分开：Int 不等于 `Int | Float`，但 Int 值可用于该联合位置。联合源中的每一个成员都必须被目标覆盖，才允许联合整体赋值；不能只检查“至少一个成员兼容”。单个 enum case 可通过已定的 case 到所属 enum 规则被目标成员覆盖。
- 联合不引入数值提升，不把 Int 和 Float 合并成一种数值类型，不把 enum 自动等同于其 case 的联合。enum case / 根类型等重叠成员的覆盖须按实际可取值集合处理，不能仅按不同名字判为互斥。
- 名义泛型、可变 Array 和函数签名继续遵守既有不变 / 严格签名边界；`Array[Int]` 不能作为 `Array[Int | Float]`。`Array[Int | Float]` 表示每个元素可以不同，`Array[Int] | Array[Float]` 表示整个数组属于其中一种类型。
- 首版不为注入联合搜索 trait 转换或改写成员表示；需要 trait 值时先按已有规则转换成明确的 trait 类型，再作为联合成员使用。不能因引入联合就重新允许 TS04 的组合类型转换。
- 没有期望类型时，不自动把异型分支或异型数组元素推导成新联合；提供联合注解时，各值分别按该期望类型检查。
- Num 不是数值运算约束。`x : Num` 与 `y : Num` 不能直接凭成员都是数值类型就执行 `x + y`；首版算术和有序比较须先收窄到既有操作支持的具体类型，混合数值类型仍须显式转换。联合不授予任意成员访问、调用或动态运算能力。
- 联合不增加结构相等或自定义派发规则。当前对未归约为具体类型的联合拒绝基础 `==` / `!=`；成员派发语义留在 D20，不借 Unknown 或动态指令无检查放行。

### 2.3 match 类型绑定与可判别边界

**P1-03 已实现 `case name : Type`。** match 在运行时判别，成功后在该分支创建新的具体类型绑定，原 scrutinee 的声明类型保持不变；不引入 is 表达式或一般条件类型推理。

首版精确判别 Int、Float、Double、Bool、String、Unit 和无泛型 record/data，别名展开后检查。数组/精确泛型实例/函数/trait/符号 T 等目标必须拒绝；它们仍能作为联合静态成员保存、传递，未判别部分可由通配处理。enum 为编译期常量域，不是运行时测试目标。

匹配对象恰好求值一次；新绑定保存相同值或引用，支持可变源的本次值与闭包捕获。类型模式、既有结构模式在 Union 中的判别边界、穷尽性、不可达及执行格式详见[模式匹配第 4.5 节](pattern_match.md#45-联合类型的-match-类型绑定p1-03)。

## 3. Record：积类型

```mulang
record Point {
    var x : Int,
    y : Int
}

val p = Point(x = 1, y = 2);
val q : Point = Point(3, 4);
p.x = 5;
print(p.x + q.y);
```

字段以逗号分隔，默认不可更新，`var` 字段可更新。构造时须提供所有字段，可使用全部位置参数或全部命名参数；不允许缺失、重复、未知字段或混用两种参数形式，也不提供隐式默认值或隐式 `nil` 字段。类型声明以模块顶层为界，不在函数内创建新的 record 类型。

泛型 record 使用 `record Name[params] { fields }` 声明，构造时按下节规则显式实例化类型实参，或由期望类型推导：

```mulang
record Box[T] { value : T }

val b : Box[Int] = Box[Int](value = 1);
```

record 名只出现在类型位置，不是第一类值；record 构造器只用于构造表达式和 match 模式。不允许把类型名或构造器当作普通函数值传递、赋值或存入容器，该边界同样适用于第 4、5 节的 data 构造器和 enum case。

**设计结论：暂不增加 record 局部复制更新能力。** 不自动生成 copy 方法，也不增加省略其余字段的专用更新语法。需要保留原对象并替换少数字段时，使用现有构造器显式填写全部字段，或自行定义 with_position 等普通方法；这些方法按既有位置实参规则调用。

**设计结论：暂不支持 record 的 val 解构声明。** 用普通 val 保存 record 表达式的结果，再通过字段访问逐项绑定；已有 match 中的 record 字段模式保留。tuple 的 val 解构独立遵循基础规范第 3.2 节。

## 4. Data：封闭和类型

**已实现：旧 variant 的源码声明改用 data。** data 声明一个名义封闭和类型，数据构造器不各自声明类型，也不建立子类型关系。

```mulang-design
data Option[T] = None | Some { value : T };
data Result[T, E] = Ok { value : T } | Err { error : E };

def read_or_zero(option : Option[Int]) : Int {
    match option {
        case None => return 0;
        case Some { value = found } => return found;
    }
}

val missing : Option[Int] = None[Int]();
val present = Some(42);                 # Option[Int]
print(read_or_zero(missing));
print(read_or_zero(present));
```

声明格式为 `data Name[params] = Ctor1 | Ctor2 { fields };`，泛型参数可省略。

- 至少有一个构造器，同一 data 内的构造器名须唯一。
- 构造器可以无字段，或具有命名字段块；字段须有类型注解，以逗号分隔，不接受尾逗号；字段不可更新。
- 支持单构造器及全部构造器均无载荷的形式，不要求必须出现 `|` 或字段块。
- 无字段构造器使用 `Ctor()`，有字段构造器沿用位置或命名初始化，如 `Some(42)`、`Some(value = 42)`；不增加 tuple 载荷声明形式。
- `Some(42)` 的类型是 `Option[Int]`，不存在 Some 类型；`None[Int]()` 的类型也是 `Option[Int]`。构造器名字不能用作类型实参或类型注解。
- 载荷通过 match 解构；单构造器 data 不自动取得 record 的字段访问、可变字段或零开销表示保证。
- data 可通过现有 implement / trait 机制定义行为，不引入 case 子类型、继承或 GADT。

```mulang-design
data Marker = Mark;
data Wrapped = Wrap { value : Double };
data Color = Red | Green | Blue;
```

以上三种形式都创建名义 data 类型。`Red()` 的静态类型是 Color；Red 是构造器，不是类型；无载荷也不改变 data 的语义。enum 仅用于编译期常量。

**递归和类型。** data 可以直接表达链表、树等递归结构：无字段分支在声明里直接写名字，有载荷分支使用命名字段块，字段类型可以引用正在声明的类型本身。

```mulang-design
data List[T] = Nil | Cons { head : T, tail : List[T] };

val xs : List[Int] = Cons(head = 1, tail = Cons(head = 2, tail = Nil()));
```

构造值沿用同一风格：无字段分支写成 `Ctor()`，有字段分支使用 `Ctor(field = value, ...)` 或位置实参，所有字段必须显式提供。链表的终止分支由 `Nil()` 这样的无载荷构造器表达，不依赖空指针或隐式 `nil`。递归构造器的匹配解构规则见 [模式匹配](pattern_match.md)：

```mulang-design
def length(xs : List[Int]) : Int {
    match xs {
        case Nil => return 0;
        case Cons { head = h, tail = t } => return 1 + length(t);
    }
}
```

Option / Result 等可恢复结果类型使用普通泛型 data，在标准库通过 match 和显式 return 处理。具体库位置和错误类型另行设计；不自动把运行时错误转换成 Err，也不引入后缀 `?`。

语言不引入隐式 `nil`，引用类型不默认可空：每个字段、参数和局部位置要么持有明确类型的值，要么用显式声明的和类型表示其他可能。需要"可能缺失"的单值语义时，显式使用 Option[T]，而不是让某个类型默认可空。

构造泛型参数的局部推导须保持一致：没有载荷提供信息的参数不能用兼容任意类型的 Unknown 代替。期望类型参与推导及无法求解时的具体诊断属于 [类型系统方案](type_system.md) 的实现任务，不因关键字迁移就视为已完成。

## 5. Enum：编译期常量集合

```mulang
enum DType = F32 | F64 | I64 | BOOL;
def make[D:DType,Shape:Int...]():Tensor[D,Shape...] { ... }
```

DType 是常量参数取值域，成员是带声明身份的编译期常量，不是运行时值或值类型，不建立 Case <: Enum。F32()、val x:DType、Array[DType]、enum match/trait 实现不属于当前语言。运行时和类型用 data；enum 不是无载荷 data 的简写。

D:F32|F64 表示同域常量子集，不是运行时 Union。集合与成员随跨库声明图重定位；具体实例按常量身份折叠 ==/!=，不创建 enum 运行时对象。完整参数/表达式/pack/ABI 规则见 [P1-06](constant_generics.md)。

## 6. 构造器初始化的求值顺序

**已在 record 和旧 variant 构造器实现；data 迁移沿用此规则：构造器的初始化表达式按调用点源码顺序从左到右求值，各求值一次。** 命名字段可以按已有规则调整书写顺序；求值所得结果再按字段名填入对应位置，字段声明顺序和运行时布局不能改变表达式的执行顺序。位置实参同样从左到右求值。

```mulang-design
record Point { x : Int, y : Int }
def read_x() : Int { print("x"); return 1; }
def read_y() : Int { print("y"); return 2; }

val p = Point(y = read_y(), x = read_x());
```

上例依次打印 y、x，最终 p.x 为 1、p.y 为 2。实现可以先把结果保存到临时值，再按字段声明顺序排列这些已求得的值；不能先重排表达式再执行，也不能因填入字段而重新求值。任一初始化表达式发生运行时错误，后续初始化表达式不执行，已经发生的副作用不回滚。

该规则属于构造语义，不引入普通函数的命名实参或新的柯里化规则。Mulang 类型检查和 VM 代码生成先按源码顺序处理实参，再按字段声明排列结果。回归覆盖反序命名初始化、位置初始化、各表达式恰好执行一次、前序失败后的停止，以及 record / 旧 variant 和泛型构造。Python 后端已退休。

## 7. 无参数构造器的单例身份

**已在 VM 实现：同一无参数构造器的每次调用都返回同一个对象。** 这是可观察的语言语义，不只是允许编译器采用的优化。

本节的无参数构造器指 record / data 声明中没有字段的构造器，以及全部 enum case，包括空 record 和泛型 data 的无载荷分支。是否无参数由声明确定；普通零参数函数不因签名中出现 `()` 而自动成为单例工厂。

```mulang-design
data Weekday = Monday | Tuesday | Wednesday;
record Marker {}

val first = Monday();
val second = Monday();
print(first == second);           # true：同一对象
print(Monday() == Tuesday());     # false：不同构造器
print(Marker() == Marker());      # true：空 record 也属于无参数构造器
```

规则如下：

- 在同一程序运行实例中，同一构造器声明的同一类型实例化在各次调用、各个调用点及不同函数中都必须取得同一对象；经不同模块导入路径访问同一声明时，不能各自创建单例。非泛型构造器只有一个这样的实例化。
- 不同构造器声明不共享同一对象。名称相同但符号来源不同也不能混为一个构造器。
- 泛型构造器也须满足重复构造的身份保证，例如 `None[Int]() == None[Int]()` 为 true。透明别名归一化后的同一类型实例遵循同一保证；不同泛型实参的值仍保持各自静态类型，不能隐式混用。本规范不要求不同类型实例之间共享或不共享物理存储。
- 单例仍需通过显式 `Ctor()` 取得；不增加裸构造器名自动求值、省略括号或对象到 Int 的隐式转换。构造器名称用于 match 模式时，仍按模式规则解释，不需要写调用括号。
- 基础 `==` / `!=` 的对象引用身份规则保留。因此重复取得同一无参数构造器值时，`==` 必须为 true、`!=` 必须为 false；无需为此引入结构相等或自动派生。
- enum case 值转换为所属 enum 后仍是同一个对象，不能通过重新包装破坏身份。
- 有字段构造器不适用此单例规则，即使各次传入的字段值相等，也不由本规则共享对象；已有字段初始化求值、对象身份和自定义比较规则保留。
- 普通零参数函数仍在每次调用时执行函数体。它可以显式返回一个单例，也可以执行其他计算；不能因为没有实参就跳过函数体或缓存函数结果。

这里的“同一个对象”约束对象身份，不固定内存地址。GC 移动对象、初始化策略或后端表示选择必须保持这项身份保证。

## 8. 静态类型与运行时表示

静态类型身份与运行时标签分开处理：

- data 静态类型标识所属声明及泛型实参，运行时标签区分数据构造器；标签不产生 case 子类型。
- enum 同时登记 enum 声明和 case 声明的静态身份；运行时对象可用标签区分单例。
- 内部整数 tag 不等于源码 Int，不是稳定 ordinal、FFI 编码或序列化协议。

现有 VM 用 record 对象承载旧 variant，以构造器对应的 type_id 区分选项，见 [字节码规范](../bytecode_spec.md)。data 已复用该机制；enum case 静态类型、向 enum 的转换和单例缓存已接入。本文不固定布局，也不承诺零开销表示。

data 借鉴 Haskell 的类型与数据构造器分工：构造器不引入 case 类型。Mulang 保留显式无参数调用与对象身份语义，不照搬 Haskell 的值语法或求值规则。Haskell 的 newtype 限定为单构造器、单字段且不改变底层表示，因此不作为这里多构造器声明的关键字。参考 [Haskell 2010 类型声明](https://www.haskell.org/onlinereport/haskell2010/haskellch4.html#sect4.2)。

`|` 在 data 声明右侧分隔构造器，在 enum 声明右侧分隔 case，在类型表达式中表示联合。三者通过声明关键字和解析上下文区分，不要求迁移声明分隔符。源码不引入 `A & B` intersection 类型；收窄所需的集合计算由 checker 内部处理。

## 9. 当前实现与常量泛型

C++ 主线已实施编译期 enum 模型。内部 EnumDomain/EnumValue/EnumSet 是泛型域及常量信息，不是运行时类型。旧 enum case 子类型、运行时单例和 dtype tag ABI 已取消；旧公共 schema/私有 checkpoint/Core 模板要求重建。

类型参数 T 与 N:Int、D:DType、Shape:Int... 分开。const 实参可出现在 Tensor 或名义实例的常量槽，不能作为普通函数参数类型或 Array 元素类型。有限常量子集、整数表达式、pack 和静动态边界见 [常量泛型设计](constant_generics.md)。
