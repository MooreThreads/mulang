# Mulang 语法规范

本文档描述当前代码库中已经实现的 Mulang 语言语法与基本语义。本文档以当前实现为准。

## 源文件

- Mulang 源文件后缀为 `.ms`
- 源文件由零条或多条语句组成
- 普通语句必须以 `;` 结束
- `if` / `if ... else ...` 语句本身不以 `;` 结束
- `while` 语句本身不以 `;` 结束
- 当前内建类型包括 `Int`、`Float`、`Double`、`Bool`、`String`、`Unit` 与 `Array[T]`
- 当前还支持用户定义 `record` 类型，包括简单泛型 record
- `return` 必须出现在函数体内，并以 `;` 结束
- 递归函数必须显式声明返回类型，例如 `def fact(n : Int) : Int { ... }`

## 词法元素

### 空白符

以下字符会被当作空白符并忽略：

- 空格
- 制表符
- 换行
- 回车

### 注释

Mulang 当前支持两种注释。

块注释：

```mulang
(* this is a comment *)
```

行注释：

```mulang
# this is a comment
print(1 + 2); # inline comment
```

说明：

- `#` 开头的注释遵循 Python 风格，从 `#` 一直延续到该行结束
- 行注释可以单独占一行，也可以写在语句后面
- `(* ... *)` 块注释不可嵌套
- 未闭合块注释会产生词法错误

### 关键字

- `print`
- `var`
- `val`
- `if`
- `else`
- `while`
- `def`
- `record`
- `new`
- `return`
- `Int`
- `Float`
- `Double`
- `Bool`
- `String`
- `Unit`
- `Array`

### 标识符

标识符规则：

- 首字符：字母或下划线 `_`
- 后续字符：字母、数字或下划线 `_`

示例：

```mulang
foo
_tmp
value1
```

注意：当前语言支持变量声明、变量引用与赋值，但不支持 `let` 绑定。

### 整数字面量

整数由十进制数字组成：

```mulang
0
1
42
100
```

当前实现没有单独的负数字面量；负数通过表达式构造，例如 `0 - 1`。

### 浮点数字面量

浮点字面量分两类：

- `Float` 使用 `f` 或 `F` 后缀，例如 `1.5f`
- `Double` 使用十进制小数形式，例如 `1.5`

当前实现没有单独的负数字面量；负数通过表达式构造，例如 `0.0 - 1.5`。

### 字符串字面量

字符串使用双引号包围：

```mulang
"hello"
"hello, world"
```

当前支持的转义序列：

- `\"`
- `\\`
- `\n`
- `\r`
- `\t`

### 符号

- `+`
- `-`
- `*`
- `/`
- `<`
- `==`
- `->`
- `=`
- `:`
- `(`
- `)`
- `{`
- `}`
- `[`
- `]`
- `;`

## 语法

以下使用接近 EBNF 的形式描述当前语法。

```ebnf
program      ::= stmt*

stmt         ::= simple_stmt ";"
               | "record" ID [ "[" ID { "," ID } "]" ] "{" [ record_field { "," record_field } ] "}"
               | "def" ID "(" [ param { "," param } ] ")" [ ":" type_annotation ] block
               | "while" "(" expr ")" block
               | "if" "(" expr ")" block "else" block
               | "if" "(" expr ")" block

simple_stmt  ::= "print" "(" expr ")"
               | "return" expr
               | "var" ID ":" type_annotation
               | "var" ID [ ":" type_annotation ] "=" expr
               | "val" ID [ ":" type_annotation ] "=" expr
               | postfix_expr "(" [ call_arg { "," call_arg } ] ")"
               | ID "=" expr
               | postfix_expr "." ID "=" expr
               | postfix_expr "[" expr "]" "=" expr
               | expr

block        ::= "{" stmt* "}"

record_field ::= [ "var" ] ID ":" type_annotation

call_arg     ::= ID "=" expr
               | expr

type_annotation ::= atomic_type
                  | atomic_type "->" type_annotation

atomic_type  ::= "Int"
               | "Float"
               | "Double"
               | "Bool"
               | "String"
               | "Unit"
               | "Array" "[" type_annotation "]"
               | "(" type_annotation ")"

expr         ::= INT
               | FLOAT
               | DOUBLE
               | STRING
               | "true"
               | "false"
               | "unit"
               | ID
               | ID "[" type_annotation { "," type_annotation } "]"
               | "new" "Array" "[" type_annotation "]" "(" expr ")"
               | postfix_expr "(" [ call_arg { "," call_arg } ] ")"
               | expr "[" expr "]"
               | expr "." ID
               | "(" expr ")"
               | expr "+" expr
               | expr "-" expr
               | expr "*" expr
               | expr "/" expr
               | expr "<" expr
               | expr "==" expr
```

说明：

- 数值运算 `+` `-` `*` `/` `<` 要求两侧操作数类型一致
- `Int`、`Float`、`Double` 之间不发生隐式转换
- 需要显式使用 `cvtInt(expr)`、`cvtFloat(expr)`、`cvtDouble(expr)` 完成数值转换

## 运算符优先级

从高到低：

1. `*` `/`
2. `+` `-`
3. `<` `<=` `>` `>=` `==` `!=`

说明：

- 同一优先级的二元运算按左结合解析
- 比较运算 `<`、`<=`、`>`、`>=`、`==` 和 `!=` 的优先级低于算术运算
- 括号可以显式改变结合方式

示例：

```mulang
print(1 + 2 * 3);
print((1 + 2) * 3);
if ((1 + 2) < (2 * 3)) { print(0); }
```

## 语句形式

### 打印语句

打印语句必须写成函数样式：

```mulang
print(1 + 2);
```

旧语法 `print 1 + 2;` 不合法。

### 返回语句

函数体内可以使用 `return` 返回一个表达式值：

```mulang
def add(a : Int, b : Int) : Int {
    return a + b;
}
```

当前 `return` 只能出现在函数体内。

如果函数体内没有任何 `return`，则该函数的返回值类型默认为 `Unit`，返回值为唯一值 `unit`：

```mulang
def start() {
    print("hello");
}

print(start()); # prints unit after hello
```

如果函数体内发生递归调用，则必须显式声明返回类型：

```mulang
def fact(n : Int) : Int {
    if (n == 1) {
        return 1;
    } else {
        return n * fact(n - 1);
    }
}
```

### 函数值

函数是第一类值，可以像普通变量一样赋给 `var` / `val`：

```mulang
def sum(a : Int, b : Int) {
    return a + b;
}

var sum_all : Int -> Int -> Int = sum;
print(sum_all(3, 4));
```

函数类型使用右结合的 `->` 表示。上面的 `Int -> Int -> Int` 表示接收两个 `Int` 参数并返回 `Int` 的函数值。

对于泛型函数，调用时如果实参已经足够决定类型参数，则可以省略显式类型实参：

```mulang
def id[T](x : T) : T {
    return x;
}

print(id(1));        # 等价于 id[Int](1)
print(id("hello"));  # 等价于 id[String]("hello")
```

说明：

- 如果某个类型参数无法从调用实参中唯一确定，则仍然需要显式写出类型实参
- const 泛型参数当前仍要求显式提供
- 裸泛型函数名仍不能直接当作一等函数值使用；只有调用位置会触发自动实例化

### 变量声明

当前变量声明语法为：

```mulang
var a : Int = 1;
var f : Float = 1.5f;
var d : Double = cvtDouble(1);
var c : String = "hello";
var u : Unit = unit;
var arr : Array[Int] = new Array[Int](3);
var later : Int;
val d = 1;
```

说明：

- `var` 后必须跟变量名
- 类型标注采用后置写法：变量名后写 `: Int`、`: String` 或 `: Array[Int]`
- 当前用户代码中支持的内建类型为 `Int`、`Float`、`Double`、`Bool`、`String`、`Unit` 和 `Array[T]`
- 初始化表达式必须与声明类型一致
- 数值类型之间不允许隐式转换，例如 `var x : Double = 1;` 不合法
- 没有初始化表达式时，必须显式写出类型
- 未初始化变量在第一次赋值前不能被读取
- 变量声明必须以 `;` 结束

### Record

当前支持 `record` 定义、record 构造和值字段读取：

```mulang
record Point {
    x : Int,
    y : Int
}

var p : Point = Point(x = 1, y = 2);
print(p.x);
```

说明：

- record 字段必须全部显式初始化
- 当前字段读取使用 `expr.field`
- record 字段名在同一个 record 内必须唯一
- 当前支持简单泛型 record，例如 `record Box[T] { value : T }`
- record 构造支持命名参数与位置参数，例如 `Point(x = 1, y = 2)` 与 `Point(1, 2)`
- 泛型 record 可以显式实例化为 `Box[Int](value = 1)` 或 `Box[Int](1)`
- 如果字段初始化表达式已经足够确定类型参数，也可以省略显式类型实参，例如 `Box(1)` 或 `Box(value = "ok")`
- record 名只能出现在类型位置，不能当作普通函数值使用

当右侧表达式类型可推导时，类型标注可以省略：

```mulang
var a = 1;
var c = "hello";
val d = 1;
```

变量可在后续语句中引用：

```mulang
var a : Int = 1;
var b : Int = 2;
print(a + b);
```

### val 声明

`val` 声明创建不可重新赋值的只读绑定，语义上等价于 C++ 中的 `const` 值：

```mulang
val d = 1;
```

说明：

- `val` 支持和 `var` 相同的类型标注与类型推导规则
- `val` 声明后的变量可以被读取
- `val` 声明后的变量不能被重新赋值

### 赋值语句

当前支持对已声明变量赋值：

```mulang
var a : Int = 1;
a = a + 1;
```

说明：

- 赋值目标必须是已声明变量
- 当前赋值表达式类型必须与变量声明类型一致
- 赋值语句必须以 `;` 结束

数组元素也支持索引读写：

```mulang
var arr : Array[Int] = new Array[Int](3);
arr[0] = 1;
print(arr[0]);
```

说明：

- `new Array[T](n)` 创建长度为 `n` 的数组
- 当前数组长度必须是非负整数
- `Array[Int]` 默认值为 `0`
- `Array[Float]` 默认值为 `0.0`
- `Array[Double]` 默认值为 `0.0`
- `Array[Bool]` 默认值为 `false`
- `Array[String]` 默认值为 `""`
- `Array[Unit]` 默认值为 `unit`
- 数组索引必须是 `Int`
- 数组元素赋值必须与数组元素类型一致

### 表达式语句

任意表达式都可以单独作为语句，但它的值会被忽略：

```mulang
1 + 2 * 3;
```

### if 语句

Mulang 当前支持：

- `if (cond) { ... }`
- `if (cond) { ... } else { ... }`

示例：

```mulang
if (1 < 2) {
    print(0);
}

if (1 < 2) {
    print(0);
} else {
    print(1);
}
```

注意：

- `if` 条件必须放在括号中
- 语句块必须使用 `{}` 包围
- `if` 语句结尾不加 `;`

### while 语句

Mulang 当前支持：

```mulang
while (i < 10) {
    i = i + 1;
}
```

说明：

- `while` 条件必须放在括号中
- 语句块必须使用 `{}` 包围
- `while` 语句结尾不加 `;`
- `while` 条件必须是布尔值

## 表达式语义

### 值类型

当前运行时存在三类值：

- 整数
- 布尔值
- 字符串

### 算术运算

以下运算要求左右两侧都是整数：

- `+`
- `-`
- `*`
- `/`

除法为整数除法。

被零除会触发运行时错误。

### 比较运算

当前支持 `<`、`<=`、`>`、`>=`、`==` 和 `!=`：

```mulang
1 < 2
1 <= 2
2 > 1
2 >= 1
1 == 1
1 != 2
```

大小比较的左右两侧必须是相同的数值类型，结果是布尔值。相等/不等比较的左右两侧必须是相同类型，结果也是布尔值。

### 条件判断

`if` 条件必须是布尔值。当前布尔值通常由比较表达式产生，例如：

```mulang
if (1 < 2) {
    print(0);
}
```

### 变量与作用域

- 顶层 `var` 声明会把变量加入后续语句可见的环境
- 顶层 `val` 声明也会把变量加入后续语句可见的环境
- 块内声明只在对应块执行期间有效，不向块外导出
- `var` 声明的变量支持通过赋值语句更新
- `val` 声明的变量不允许通过赋值语句更新

## 当前未实现的语法

以下形式当前不属于 Mulang 已实现语法：

- `let`
- 函数定义
- 函数调用
- `for`
- 逻辑运算
- 列表
- 模式匹配

## 示例程序

### 算术与打印

```mulang
print(1 + 2);
print((1 + 2) * 3);
```

### 变量

```mulang
var a : Int = 1;
var b : Int = 2;
print(a + b);
```

### 控制流

```mulang
if (1 < 2) {
    print(0);
} else {
    print(1);
}
```
