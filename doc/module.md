# MuLang Module / Import Design

本文给出 MuLang 下一步的模块定义与导入设计。目标是尽量借用 Python 的使用习惯，但保持 MuLang 的静态编译与类型检查特征，不把 Python 的运行时导入语义原样搬进来。

## 设计目标

- 导入写法尽量接近 Python，降低学习成本
- 名字解析发生在编译期，而不是运行期
- imported symbol 在使用点参与类型检查
- 模块关系对 backend 明确可见，便于多文件编译
- 避免 Python 式循环导入时“拿到半初始化模块”的问题

一句话概括：

- 语法借用 Python
- 语义更接近“静态模块系统”

## 核心原则

### 1. 文件就是模块

每个 `.ms` 文件对应一个模块。

例如：

```text
src/std/math.ms   -> std.math
src/app/main.ms   -> app.main
```

这样最符合现有 MuLang “一个文件 parse 成一个 program”的实现结构，也最容易接到当前 typechecker 的 `context`。

### 2. 类型定义只允许出现在模块顶层

这是模块系统的一个基础约束。

允许出现在模块顶层的类型声明包括：

- `type`
- `record`
- `trait`

不允许：

- 在 `def` 内定义 `type`
- 在 `if` / `while` / `match` 的 block 内定义 `record`
- 在局部作用域里定义 `trait`

这样做的直接收益是：

- 模块接口可以在函数体类型检查之前一次性收集完成
- import 只需要处理模块级导出，不需要处理局部类型逃逸
- 避免“一个函数执行后才产生新类型名”的语义

MuLang 因此更像静态编译语言，而不是带局部类型声明的脚本语言。

### 3. module 名由路径决定，但允许显式声明

建议模块文件顶部允许写：

```mulang
module std.math;
```

作用：

- 明确模块的逻辑名
- 让编译器检查“模块名和文件路径是否一致”
- 便于以后做缓存、增量编译和更好的报错

如果省略 `module`，可以先按文件路径推导；但长期看，显式声明更稳。

### 4. import 是编译期行为

MuLang 的 `import` 不应像 Python 一样在运行时执行一段“动态加载模块”的逻辑。

更合理的语义是：

- 编译器先解析 import graph
- 装载被导入模块的接口
- 再检查当前模块中的表达式、类型、方法调用

所以 `import` 的本质是：

- 名字可见性声明
- 编译单元依赖声明

不是“运行到这里再加载文件”。

## 建议语法

### 模块声明

```mulang
module std.math;
```

要求：

- 只能出现在文件开头
- 一个文件最多一个 `module`

### 导入整个模块

```mulang
import std.math;
import std.math as math;
```

语义：

- 第一种把模块 `std.math` 作为名字 `math` 引入当前作用域
- 第二种显式指定别名 `math`

因此推荐把 `import std.math;` 解析成默认别名 `math`。

使用方式：

```mulang
import std.math;

print(math.add(1, 2));
var x : math.IntBox = math.IntBox(value = 1);
```

注意这里的 `math.IntBox` 既可以出现在值位置，也可以出现在类型位置。

### 从模块导入名字

```mulang
from std.math import add;
from std.math import add as plus, PI;
from data.list import List, Nil, Cons;
```

如果在值位置构造零字段分支，应写成 `Nil()` 这类调用形式。

语义：

- 只把列出的导出名放入当前模块作用域
- `as` 只改当前作用域绑定名，不改变原模块接口

### 不建议在 v1 支持的语法

```mulang
from std.math import *;
```

理由：

- 污染作用域
- 增加名字冲突和 shadowing 复杂度
- 让类型错误更难定位
- 不利于后续做增量编译缓存

结论：

- `import *` 不建议进入第一版

## 导出模型

模块设计不能只定义 import，还要定义“什么东西会被导出”。

这里建议不要完全照搬 Python 的“默认都可见”。

MuLang 更适合显式导出：

```mulang
module std.math;

export val PI : Double = 3.1415926;

export def add(a : Int, b : Int) : Int {
    return a + b;
}

export record IntBox {
    value : Int
}
```

推荐 `export` 可用于：

- `val`
- `def`
- `type`
- `record`
- `trait`

对于：

- `implement`

建议不单独作为“被 import 的名字”暴露，而是附着到对应类型上。只要目标类型和方法名可见，方法解析就能工作。

这样做的原因是 `implement` 更像“补充类型能力”，不是独立命名项。

## 泛型函数的约束

为简化 import、名字解析和模块接口，MuLang 不把“未实例化的泛型函数”视为第一类值。

允许：

```mulang
export def map[T](xs : Array[T], f : T -> T) : Array[T] { ... }

val ys = map[Int](xs, inc);
val mapper : Array[Int] -> (Int -> Int) -> Array[Int] = map[Int];
```

不允许：

```mulang
val f = map;
def use(fn : ???) { ... }         # 不能把未实例化的泛型函数作为入参
def make() : ??? { return map; }  # 不能返回未实例化的泛型函数
```

更精确地说：

- 裸泛型函数名只能出现在实例化或直接调用的位置
- 可以写 `map[Int](...)`
- 可以把 `map[Int]` 绑定给变量
- 可以把 `map[Int]` 作为参数传递
- 可以把 `map[Int]` 作为返回值返回
- 不能把 `map` 直接绑定给变量
- 不能把 `map` 直接作为参数传递
- 不能把 `map` 直接作为返回值返回

这会直接简化模块设计，因为 imported generic function：

- 裸名字 `map` 不会直接进入普通值空间
- `map[Int]` 这种实例化结果可以进入普通值空间
- 编译器只需要支持“显式实例化后得到一个单态函数值”
- 不需要支持跨模块传递“仍未定型的多态函数值”

它在接口里仍然是一个“可实例化的顶层定义”，而不是一个普通函数值；只有实例化表达式才产生普通函数类型。

## 名字空间模型

当前 MuLang 的 typechecker 里，值、函数、类型、record、variant、trait、method 是分开管理的。

模块系统最好延续这个思路。一个模块接口可以建模为：

```ocaml
type module_interface = {
  values : value_sig StringMap.t;
  functions : function_sig StringMap.t;
  generic_functions : generic_function_sig StringMap.t;
  aliases : alias_def StringMap.t;
  records : record_def StringMap.t;
  variants : variant_def StringMap.t;
  traits : trait_def StringMap.t;
  methods : method_env;
}
```

导入时分两层处理：

- `import std.math as m`
  把 `m` 绑定为一个模块名空间对象
- `from std.math import add, Box`
  把 `add`、`Box` 对应的导出项直接放进当前模块作用域

这里要特别区分：

- 普通函数 imported 之后仍然可以像今天一样作为值使用
- 裸泛型函数 imported 之后不能直接进入值层
- 实例化后的泛型函数，例如 `map[Int]`，可以进入值层

### 作用域规则

建议规则：

- 模块别名和本地顶层名字不能重名
- `from ... import x` 引入的 `x` 不能和当前模块已有顶层名字重名
- 不做隐式覆盖，直接报错

这样比 Python 更严格，但更适合静态语言。

## 接口与实现分离

这是 MuLang 和 Python 的最大不同点。

Python `import` 的时候，往往是：

- 加载模块
- 执行顶层代码
- 然后得到模块对象

MuLang 不应这样做。MuLang 更应该先拿接口，再检查实现。

### 建议编译阶段

第一阶段：解析模块头

- 读取 `module`
- 读取 `import` / `from import`
- 建立依赖图

第二阶段：收集接口

- 只收集顶层 `export`
- 得到每个模块的 `module_interface`
- 这里不需要先执行模块

第三阶段：类型检查

- 在当前模块 context 中装入 imported interface
- 检查函数体、变量初始化、record 构造、方法访问等

第四阶段：代码生成

- 按拓扑顺序输出 backend 代码
- 保证依赖模块先于当前模块生成和初始化

## 接口里应包含什么

### 1. 值签名

对于：

```mulang
export val answer : Int = 42;
```

接口中至少要有：

- 名字 `answer`
- 类型 `Int`
- 是否可变

### 2. 函数签名

对于：

```mulang
export def add(a : Int, b : Int) : Int { ... }
```

接口中只需要：

- 名字
- 参数列表
- 返回类型
- 泛型参数

不需要函数体。

但这里需要拆成两类：

- 普通函数签名
- 泛型函数签名

区别不是声明长相，而是使用规则不同：

- 普通函数可以作为值
- 裸泛型函数不能直接作为值
- 泛型函数实例化后的结果可以作为值

### 3. 类型定义

对于 `type` / `record` / `trait` / `variant`，接口需要完整保留其声明信息，因为别的模块在类型检查时会用到。

例如：

- record 字段类型
- variant constructor 字段
- trait 方法签名

同时，由于类型定义只允许出现在模块顶层，接口收集阶段不需要扫描局部 block，也不需要处理条件式类型导出。

### 4. method 信息

如果模块里有：

```mulang
export record Vec2 { x : Int, y : Int }

implement Vec2 {
    def norm(self : Self) : Int { ... }
}
```

那么别的模块 `import math;` 后写：

```mulang
math.Vec2(x = 1, y = 2).norm()
```

就要求 imported interface 里已经带有 `Vec2` 的方法表。

所以 method 也必须进入模块接口。

## 顶层语句限制

如果完全照搬当前单文件脚本模型，模块里可以有：

```mulang
print(1);
if (...) { ... }
```

这会让 import 语义变得非常接近 Python，也会引入初始化顺序和副作用问题。

建议把“模块文件”和“脚本入口文件”区分开。

### 模块文件建议限制为声明导向

模块文件中允许：

- `export val`
- `export def`
- `export type`
- `export record`
- `export trait`
- `implement`
- 普通非导出辅助定义

不允许：

- 局部类型定义
- `print`
- 顶层 `if`
- 顶层 `while`
- 顶层表达式语句

这样模块更像静态编译单元，而不是脚本。

### 入口文件

入口文件可以继续保持今天的脚本风格，例如：

```mulang
import app.server;

def main() : Unit {
    app.server.run();
}

main();
```

如果以后需要，更进一步可以规定：

- 非入口模块禁止顶层执行语句
- 只有 root module / main file 可以有顶层执行

这会显著简化 backend。

## 类型检查规则

### 1. 使用整个模块导入

```mulang
import std.math as math;

val x : Int = math.add(1, 2);
```

类型检查过程：

- 先解析 `math` 是模块别名
- 查 `std.math` 接口里的 `add`
- 得到签名 `Int, Int -> Int`
- 再检查调用参数

### 2. 类型位置上的模块限定

```mulang
import data.list as list;

val xs : list.List[Int] = list.Nil();
```

说明：

- 模块限定名必须同时适用于值位置和类型位置
- 因此 parser / AST 里不能只把 `a.b` 当普通字段访问

更合适的做法是把它统一表示成“qualified name”，再由 typechecker 判断它出现在值上下文还是类型上下文。

### 3. from import 的检查

```mulang
from std.math import add;

val z : Int = add(1, 2);
```

这里 `add` 在当前模块中表现得像一个普通顶层名字，但它的定义来源仍然记录为 `std.math.add`，用于报错和后续代码生成。

如果 `add` 是泛型函数，例如：

```mulang
from std.math import map;

val ys = map[Int](xs, inc);
val f : Array[Int] -> (Int -> Int) -> Array[Int] = map[Int];
```

那么规则是：

- 允许 `map[Int](...)`
- 允许 `val f = map[Int]`
- 不允许 `val g = map`

### 4. 报错信息

建议错误信息保留源模块：

- `Unbound export add in module std.math`
- `Type mismatch when calling std.math.add`
- `Module data.list not found`

这样比只报本地名字更有用。

## 循环导入

Python 的循环导入之所以麻烦，是因为模块对象在“半初始化”状态也可能被访问。

MuLang 既然是静态编译，就不应该接受这个语义。

### v1 建议

- 直接禁止模块循环依赖

例如：

- `a` import `b`
- `b` import `a`

直接报错。

理由：

- 最容易实现
- 报错清晰
- 避免 interface / init order / backend 三处同时复杂化

### 未来可扩展

以后如果确实需要，可以只允许：

- 类型声明层面的循环引用

但这不建议进入第一版。

## 对现有实现的落地点

当前代码库里，`typechecker.context` 已经有：

- `vars`
- `funcs`
- `aliases`
- `traits`
- `records`
- `variants`
- `methods`
- `generic_funcs`

所以模块实现不必先改表达式类型系统，重点是新增两层：

### 1. 模块级 AST

需要在现有 `program = stmt list` 外面再包一层，例如：

```ocaml
type import_item =
  | ImportModule of string list * string option
  | ImportNames of string list * (string * string option) list

type module_decl = {
  name : string list option;
  imports : import_item list;
  body : program;
}
```

另外还需要在语义上补一条校验：

- `type` / `record` / `trait` 只能出现在 `module_decl.body` 的顶层
- 进入函数体和局部 block 后，这类声明直接报错

### 2. 编译单元环境

在 typechecker 之前增加：

```ocaml
type module_env = module_interface StringMap.t
```

当前模块类型检查时：

- 先把 imported modules 的 interface 合并进当前 `context`
- 同时保留模块限定名到 interface 的映射

其中 imported `generic_functions` 不应被合并到普通 `vars` / `funcs` 的可取值层，而应保留在“仅可直接调用”的命名空间。

当 typechecker 看到 `map[Int]` 这类显式实例化表达式时，再把它降成一个普通函数类型值参与后续检查。

## AST 设计建议

现有 AST 的 `EFieldAccess(expr, name)` 不能很好表达：

- `math.add`
- `list.List[Int]`

因为这两者不是对象字段访问，而是模块限定名。

建议新增：

```ocaml
type qname = string list

type expr =
  | ...
  | EQualifiedName of qname
```

类型注解里也应支持：

```ocaml
type type_annotation =
  | ...
  | TQualifiedName of qname
  | TQualifiedAppliedType of qname * generic_arg list
```

或者更统一一点，直接让类型位置也复用 `qname` 解析。

这样 `record.field` 和 `module.name` 就不会混在一套语义里。

## Backend 语义

Mulang 编译器先完成模块解析、名称改写和依赖排序，再进行类型检查与 VM 代码生成。各模块合并为一个字节码镜像，运行时不需要按 Python import 语义动态加载源码。

原 Python 后端及其编译期展平实现已退役，历史实现保存在 Git 历史中。

## 推荐的第一版范围

建议第一版只做：

- 文件级模块
- `module a.b;`
- `import a.b;`
- `import a.b as c;`
- `from a.b import x, y as z;`
- `export`
- 无 `import *`
- 无循环导入
- 类型定义仅限模块顶层
- 裸泛型函数不可作为值传递
- 显式实例化后的泛型函数值可以传递
- 顶层仅允许声明式模块内容

这样已经足够支撑：

- 标准库拆文件
- 用户代码拆模块
- 编译期名字解析
- imported API 的静态类型检查

## 示例

### `src/std/math.ms`

```mulang
module std.math;

export val PI : Double = 3.1415926;

export def add(a : Int, b : Int) : Int {
    return a + b;
}

export record Box[T] {
    value : T
}
```

### `src/app/main.ms`

```mulang
module app.main;

import std.math as math;
from std.math import add;

val a : Int = add(1, 2);
val b : math.Box[Int] = math.Box[Int](value = a);

print(b.value);
```

## 总结

最合适的方向不是“把 Python import 原样搬过来”，而是：

- 借用 Python 的表面写法
- 采用静态模块接口和编译期依赖解析

这样既保留易用性，也符合 MuLang 现有的 typechecker 结构。

如果继续往实现上推进，建议顺序是：

1. 增加 `module/import/export` 语法与 AST
2. 先实现多文件接口收集与依赖图检查
3. 再把 imported interface 接进现有 `typechecker.context`
4. 最后处理 backend 的多文件输出或展平输出
