# MuLang Trait Design Notes

本文记录当前 `trait` 的已实现语义、约束和语法约定。

## 当前语义

当前 `trait` 更接近 Java 的 `interface`：

- 允许动态派发
- 可以把具体 `record` / `variant` 值赋给 trait 类型变量
- 可以把 trait 作为函数参数类型和返回类型

但 MuLang 仍然没有引入“名义继承体系”：

- `record` 不会因为实现了 trait 而获得子类型
- `variant` 也不会因为实现了 trait 而获得子类型
- 唯一允许的“向上看”转换，是具体名义类型到 trait 类型

例如：

```mulang
trait Measurable {
    def area(self : Self) : Double;
}

record Circle {
    r : Double
}

implement Measurable for Circle {
    def area(self : Self) : Double {
        return self.r * self.r;
    }
}

var shape : Measurable = Circle(2.0);
print(shape.area());
```

## 实现一致性规则（P1-01）

`implement Trait for Type` 是全程序唯一的类型实现，不按局部作用域或导入顺序选择实例。实现所在模块必须定义 trait 或目标类型中的至少一个；两者均为外部定义时禁止实现。原声明的模块身份决定归属，导入、重导出和透明别名不改变归属。

源码、Core 交接、公共导入/导出和独立库合并现在采用相同检查。目标归属按外层名义声明判断，实参不改变归属。impl 必须绑定目标全部参数并保持种类/顺序/约束；不接受具体特化、约束加强、blanket impl 或优先级。参数改名和 trait 实参不能为同一 trait/目标名义声明建立第二个实例。enum 已确定为编译期常量集合，集合/成员均不参与 trait 实现，旧 dtype 表示另行迁移。正式规定见 [基础规范 12.2.1](mulang_spec.md#1221-实现唯一性与定义归属)，实施进度见 [类型系统 TODO](design/type_system.md)。

## Trait Object

当前已经支持 trait object。

也就是说，下面这些都是合法的：

- `var x : Measurable = Circle(2.0);`
- `def areaOf(x : Measurable) : Double { ... }`
- `def make() : Measurable { ... }`

trait object 的运行时表示仍然是具体值本身：

- record 值仍然是 record
- variant 值仍然是 variant
- 不额外引入 wrapper object

动态派发通过“值的实际名义类型”去查找对应方法实现。

## Record / Variant 与 Trait

`record` 和 `variant` 都是名义类型，因此都可以作为 trait 实现目标。

例如：

```mulang
trait Measurable {
    def area(self : Self) : Double;
}

type Shape =
    Circle { radius : Double }
  | Rect { width : Double, height : Double };

implement Measurable for Shape {
    def area(self : Self) : Double {
        match self {
            case Circle { radius } => return 3.1415926 * radius * radius;
            case Rect { width, height } => return width * height;
        }
    }
}
```

这表示给名义类型 `Shape` 增加一个 trait 实现，不表示引入 `Circle <: Shape` 这类静态子类型规则。

## `Self` 规则

`Self` 在 trait 中总是表示“实现该 trait 的具体名义类型”。

例如：

```mulang
trait Counter {
    def next(self : Self) : Self;
    def read(self : Self) : Int;
}
```

对具体实现类型进行类型检查时，`Self` 会被替换成该具体类型。

### Trait Object 上的 `Self`

trait-typed 值上的 `Self` 采用如下规则：

- receiver 位置的 `Self` 允许出现
- 返回值中的 `Self` 允许出现
- 返回值中的 `Self` 在 trait object 视角下会擦除为对应 trait 类型

例如：

```mulang
trait Counter {
    def next(self : Self) : Self;
    def read(self : Self) : Int;
}
```

若 `x : Counter`，则：

- `x.read()` 的结果类型是 `Int`
- `x.next()` 的结果类型仍然视为 `Counter`

### Object Safety 约束

当前 trait object 只开放一小部分 object-safe 方法。

允许：

- `Self` 出现在 receiver 上
- `Self` 出现在返回值上

不允许：

- `Self` 出现在非 receiver 参数里，并通过 trait-typed 值调用

例如：

```mulang
trait Equatable {
    def eq(self : Self, other : Self) : Bool;
}
```

这类方法在具体类型上仍然可以实现和调用，但若值被看作 `Equatable`，则 `eq` 不可用。

原因是：

- trait object 只保留“当前值实现了某个 trait”的信息
- 它不保证另一个参数与当前值拥有同一个具体类型

## Trait Implementation 约束

### 目标类型

trait 实现目标必须是一个名义类型：

- `record`
- `variant`

例如：

```mulang
implement Measurable for Circle { ... }
implement Measurable for Shape { ... }
```

### receiver 约束

实现中的方法必须把第一个参数写成 receiver，并与目标类型匹配。

例如：

```mulang
implement Circle {
    def area(self : Self) : Double { ... }
}
```

若 receiver 不是 `Self` 对应的目标类型，则实现会被拒绝。

### trait 方法完整性

`implement Trait for Type` 必须覆盖 trait 中声明的全部方法，且签名必须匹配。

## Generic Trait

当前已经支持泛型 trait。

例如：

```mulang
trait Iterator[T] {
    def next(self : Self) : Option[T];
}
```

trait 类型本身也可以带参数出现：

```mulang
var it : Iterator[Int] = ...;
def consume(it : Iterator[Int]) : Int { ... }
```

trait 参数是 trait 类型自身的一部分，因此：

- `Iterator[Int]` 和 `Iterator[String]` 是不同的 trait 类型
- 具体类型实现某个 trait 时，必须连同 trait 参数一起匹配

## Generic Trait Implementation 语法

当前约定如下：

```mulang
implement Iterator[T] for BoxIter[T] {
    ...
}
```

这条语法的语义是：

- 绑定发生在 `for` 后面的目标类型上
- `BoxIter[T]` 引入并绑定 `T`
- `Iterator[T]` 只是引用这个已经绑定的参数

这和普通类型实例化语法保持一致：

- `BoxIter[Int]` 是具体实例化
- `BoxIter[T]` 是带绑定参数的实现头

因此当前不引入额外的 `implement[T] ...` 风格 binder。

### 约束

`implement Trait[args] for Type[params]` 中：

- `Type[params]` 决定 impl 绑定了哪些参数
- `Trait[args]` 只能使用这些已绑定参数
- trait 实参与目标类型实例参数一起参与匹配

例如：

```mulang
implement Iterator[T] for BoxIter[T] { ... }
```

表示：

- 对任意 `T`
- `BoxIter[T]` 实现 `Iterator[T]`

而不是“独立地声明一个新的 trait 参数作用域”。

## VM 后端

trait 的签名与实现由 Mulang 类型检查器验证，代码生成器将实现方法写入 VM 类型描述符，通过 VM 方法绑定与调用执行。trait 不引入名义继承体系。

原 Python 后端及其 class 映射已退役，历史实现保存在 Git 历史中。

## 当前未做的事

当前仍未引入：

- 基于 trait 的名义继承体系
- `is Trait` / `instanceof Trait` 一类运行时判断
- trait 自身对应的独立运行时类

一句话概括当前设计：

- trait 可以作为值类型使用
- 但这不等于 MuLang 引入了类层次继承
- `Self` 只在 object-safe 的那一小部分位置对 trait object 开放
