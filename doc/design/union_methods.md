# Union 公共方法与相等（P1-04）

## 公共签名

`A | B` 可以直接调用两个成员都提供的方法。编译期分别解析每个成员的方法，以各自的所属类型作为 `Self` 比较签名；不搜索公共父类型，不插入数值转换，也不根据异型结果自动构造联合。

```mulang
record Text { value : Int }
record Bytes { value : Int }
implement Text {
    def foo(self : Self, other : Self) : Int { return self.value + other.value; }
}
implement Bytes {
    def foo(self : Self, other : Self) : Int { return self.value + other.value + 1; }
}
def combine(a : Text | Bytes, b : Text | Bytes) : Int {
    return a.foo(b);
}
```

`Text.foo(Text)` 与 `Bytes.foo(Bytes)` 对齐为 `foo(Self)`。参数个数、调用形式及其余参数/返回类型必须一致；显式写所属类型与写 Self 等价。缺少方法或签名不一致均在 checker 报错。

首版替换直接的所属类型参数和返回类型，不把 `Array[Text]` / `Array[Bytes]` 等不同容器类型推广成 `Array[Self]`。直接返回 Self 的公共方法返回原 Union，这是明确的 Self 替换；其他不同的返回类型拒绝。支持已有的绑定方法、部分应用和返回普通函数；返回函数内部的不同 Self 类型仍拒绝，不产生额外的函数适配器。

## 执行与 Self 实参

接收者先求值并保存本次值；参数按既有顺序各求值一次，随后检查 Self 实参与接收者的实际成员是否一致。同一成员时调用该成员的实现；不同成员时普通方法报 `Union Self argument has a different runtime member: <name>`，不进入方法体。参数表达式已经产生的副作用保留。

绑定方法保存取得它时的接收者；重新赋值原变量不改变已取得的方法。部分应用沿用既有闭包规则，Self 检查在方法实际执行时进行。

不含 Self 实参、且各分支使用相同派发键的方法，直接复用现有 VM 方法查找。这也适用于不需要判断擦除参数的公共方法，例如 `Array[Int] | Array[String]` 的 `length()`、不同泛型 record 实例的同签名方法；不读取数组元素、不恢复泛型实参。

需要验证 Self 实参的派发沿用 P1-03 的可靠判别范围：基础标量和无泛型 record/data。不同泛型实例、精确数组元素类型或函数签名无法可靠区分时，checker 拒绝这种 Self 耦合调用。同一 data 声明的所有构造器属于同一个 Self 成员。方法是否能调用仍由签名决定，不通过任意布尔条件或谓词推导类型，也不引入 is。

## `==` 与 `!=`

两种操作独立检查对应的 `__eq__` / `__ne__`，均要求一个参数、返回 Bool，并遵循相同的 Self 签名规则。内建标量相等作为 `Self × Self → Bool` 参与检查，不作跨数值类型转换。

- 同运行时成员的 Self 配对调用该成员自己的方法。
- 不同成员的 Self 配对，`==` 返回 false、`!=` 返回 true，不调用成员方法。
- 一部分成员有方法而另一部分没有，或者方法签名不一致，编译时报错；不混用自定义相等与默认对象身份比较。
- 所有成员都没有对应自定义方法时，保留现有对象身份比较。不会从 `__eq__` 自动合成 `__ne__`，反之亦然。

如果各成员显式声明相同的其他参数类型，例如都接受 Int，则按该公共签名调用；不强制改成 Self。二元操作以左值为接收者，右值须满足公共参数类型；不隐式交换操作数。

## Checker、Core 与字节码

checker 为每处投影/操作记录公共签名、声明参数个数、Self 参数位置、返回 Self 标志，以及每个成员的具体方法证据。typed Core 独立保留 `CheckedUnionDispatch` 表，source AST 与 checker 的表达式/成员表删除后仍可生成代码。checker 出口和 Core 入口都审计成员覆盖、签名对齐、方法身份及 Self 证据，拒绝缺少/矛盾的交接状态。

后端只消费这些证据，生成捕获接收者的 wrapper：可共享的派发复用 `BindMethod`；Self 耦合的派发先做种类/名义布局测试，再建立具体类型的临时寄存器并调用对应方法。原 Union 寄存器不被改成某个成员的类型。所有 wrapper、判别结果和具体临时值均提供完整 CodeTypes。

新增 MLBC **1.8** 的 opcode 129 `FAIL message_sid:u32`，共 5 字节，无寄存器定义；VM 抛出该消息对应的运行时错误。链接器重定位消息字符串 ID，bcdump 显示 FAIL；继续读取公共 1.0—1.7。未使用新指令的产物不强制升级。

公共类型 schema 8、符号 Core 模板 v4 保持不变；模板按现有语法保存并在实例化时重新检查，产生新的派发证据。私有 checker checkpoint v13、自动缓存 v22；内部旧格式明确重建。

## 验收

`frontend-union-methods-cli` 覆盖公共方法、自定义与内建相等、不同成员配对、求值顺序、绑定/部分应用/返回函数、返回 Self、同签名的擦除实例方法、错误签名与不可靠 Self 耦合拒绝。库用例移除源码并剥离私有 checker section，验证新泛型实例化、双库顺序和名义布局/FAIL 消息重定位。

`frontend-union-methods` 覆盖不依赖源 AST 的 typed Core 执行、破坏派发证据后的拒绝、完整 CodeTypes，以及 FAIL 的长度/零定义契约。

2026-11-19 验证：C++ CLI、VM、bcdump、全部前端目标及相关直接测试构建通过；**32 项 frontend-*，加 aot-scalar、vm-gc-helpers、vm-tasks、tensor-runtime、accelerator-device-compiler，共 37/37 通过**。bcdump 已检查 TEST_TYPE / FAIL 输出。未运行自举、全量 CTest 或设备硬件测试。
