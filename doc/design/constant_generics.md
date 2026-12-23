# 常量泛型与编译期 enum（P1-06 / D16）

本批以 C++ frontend → Core → MLBC → VM 为准。enum 是编译期常量集合，与运行时和类型 `data` 分工；整数/enum/pack 实参参与实例身份，不允许通过运行时值伪造静态参数。

## 参数种类与声明

```mulang
enum Mode = Fast | Slow;
record Token[M:Mode] { value:Int }
def choose[M:Mode]():Int { if(M==Fast){return 1;}return 2; }
def size[N:Int]():Int { return N; }
def dimensions[Shape:Int...]():Array[Int] { return [Shape...]; }
```

`T` 是类型参数，`N:Int` 是整数常量参数，`M:Mode` 是 enum 常量参数，`Shape:Int...` 是整数常量包。enum 参数用独立 AST/Core `EnumParam` / `EnumParameter` 表达，不能继续按 TypeParam 或 trait bound 检查。约束名解析到 enum 声明后分类，导入以公共声明的参数种类为准。

同一参数列表最多一个 pack，必须在末尾；允许零长度。`f[]()` 用于显式空 pack（parser 允许空 []，具体 array index 仍要求一个下标）。`Shape...` 只能在列表位置展开；类型实参、Tensor shape、运行时数组/调用实参展开均保持顺序，运行时物化只能取静态整数元素。普通 scalar 参数不能展开。参数与局部变量按词法作用域区分，局部同名值遮蔽参数，不被替换。

## enum 常量与有限子集

```mulang
enum DType = F32 | F64 | I64 | BOOL;
def floating[D:F32|F64]():Tensor[D,2] { ... }
```

DType 是取值范围；F32 等是带所属声明身份的编译期常量，不是值类型、构造器或子类型。不支持 `val x:DType`、`F32()`、`Array[DType]`、`val x=F32`、`type X=F32` 或 `F32 <: DType`。运行时值选择用 data。不同模块/不同 enum 的同名成员身份不同，导入/重导出不改变身份。

`D:F32|F64` 是常量集合约束，内部为 EnumSet，不是运行时 Union。成员必须同域，重复成员去重；实参必须属于声明集合。两个常量可用 ==/!= 比较；符号参数定义检查时结果是 Bool，实例化后按声明身份折叠。不同域、enum 与整数或运行时值比较拒绝，不生成 enum 运行时对象。集合/成员均不参与 trait 实现。

内部 `TypeTag::EnumDomain` / `EnumValue` / `EnumSet` 描述泛型域及常量身份，不因此赋予它们运行时类型地位。公共类型/出口审计允许它们出现在声明、enum 参数 bound、Tensor dtype 和名义 const 实参槽；在函数值参数/结果、普通 Array 等值类型位置拒绝。

## 整数表达式、比较与静动态边界

支持有符号 64 位十进制常量、参数、括号、一元负号及 `+ - * / %`。乘除取模优先于加减；除法向零截断、余数随被除数符号。除零、溢出、越界 literal、运行时名字/调用等非静态输入报错；不执行任意用户函数求值。

符号表达式用 ConstExpr 保存操作和绑定参数，代入后递归折叠，再用规范化结果作为类型/实例键。`size[2+3*4]()` 与 `size[14]()` 的参数值相同。形状中可用 `Tensor[F32,N+1]`，具体化后检查合法维度。类型推导从直接参数槽收集替换，不求解任意形状方程；本批没有通用代数规范化器或用户定义 constexpr。

常量参数在具体函数正文中物化为 Int，因此既有整数比较/控制流规则可用；不新增静态 if 语法或依赖值分支类型规则。符号定义不能拿参数执行任意编译期副作用。实际数值、enum 身份及 pack 顺序决定实例复用。

DynDim `_` 仍是明确的动态 Tensor 维度标记，允许在 shape 位置及 shape 推导中保留；不能参与静态算术，不能作为普通 Int 值/pack 元素物化。不通过把运行时变量改写为 `_` 来兼容失效静态信息。shape 的实际值通过 `x.shape()` 查询。显式单个标量常量函数的 `_` 应拒绝；Tensor 的动态 shape 构造继续使用原有检查。

## Tensor 与运行时描述接口

```mulang
from std.tensor import DType,F32,zeros;
def make[D:DType,Shape:Int...]():Tensor[D,Shape...] {
  return zeros[D,Shape...]();
}
val x=make[F32,2,3]();
val format:String=x.dtype(); // "F32"
```

std.tensor 的所有 dtype 参数显式为 `D:DType` 或有限常量子集。Tensor 第一实参是 std.tensor.DType 常量，shape 是整数参数/包。既有存储格式、scalar 映射、layout 和算子规则保持；不能拿另一个 enum 的 F32 或 Int 类型代替 dtype。

按用户确定的接口，dtype() 保留并返回规范字符串（如 "F32"），不再返回 enum 对象。Tensor 构造与 native/AD 实现也使用相同的字符串描述 ABI，拒绝旧 Record dtype tag；不得保留 enum case 子类型或旧 tag 兼容分支。dtype 与 shape 在编译期类型上仍然是静态事实，运行时字符串不反向变为静态实参。

## Core、公共库与缓存

所有含常量参数的函数必须在需要时实例化，不把 enum/pack 交给擦除的运行时调用。复用已有 Core 模板载体、具体实例缓存/限制及 Core→checker 适配器，代入类型 recipe 与 ConstExpr、折叠 enum 比较、展开 pack，再按具体 Core 及 CodeTypes 契约发射。模板捕获定义处声明身份，消费者不能用同名常量改变定义；Core 模板仍不是纯 Core-to-Core 特化器。

公共类型 schema **8**：明确 EnumParameter 种类，并把 enum domain/value/subset 和整数 ConstExpr 当常量信息处理。私有 checkpoint **v11**，Core 模板 **v3**，cache **v19**。旧 schema、checkpoint、模板都明确要求重建；自动缓存失效重建，不增加开发期旧格式兼容。公共 MLBC 容器版本不变，但旧 dtype tag ABI 对当前 Tensor native 库不适用，需要重编译源码/库，不可混用。

公共声明导入恢复 enum 参数、集合 bound 和符号整数表达式；新实例不需要源码或私有 checkpoint。Core 模板传递导出后仍可生成新 dtype/shape/整数参数实例。链接器统一匿名根模块声明与常量实参的名字，避免只有引用被加前缀。

## 验收

运行 frontend-*、直接 aot-scalar，以及逐项列出的直接 VM Tensor/AD 测试；不运行自举或依赖冻结编译器产物的测试。旧冻结 enum fixtures 仅记录旧语言：保留文件，C++ harness 对迁移产生的源码诊断执行新约定；新的正负例以 `frontend-constant-generics-cli` 为准，不重新执行冻结编译器。

验收包括源码与无源码/无私有 section 的库导入、有限子集/所属域检查、静态算术/除零/溢出/动态边界、尾包/空包及运行时列表展开、同名局部遮蔽、Tensor dtype String、跨库新实例/传递导出及缓存命中。原有 Tensor/AD 数值回归独立验证运行时描述 ABI。

2026-11-19 P1-06 验证：重建 C++ CLI、全部前端和相关直接 Tensor/AD 目标；明确筛选的 **38/38 通过**（26 项 frontend-*、aot-scalar 和 11 项直接 VM/Tensor/AD）。直接测试：tensor-runtime、tensor-math、autodiff-runtime、tensor-external、tensor-backend、tensor-checkpoint、tensor-autodiff、tensor-inference、tensor-resident、tensor-scratch-pool、tensor-transformer。新增常量专项覆盖整数算术/溢出/除零、enum 域/有限子集、空/尾包和列表展开、局部遮蔽、原声明 dtype 身份、String dtype ABI、无源码/无私有 section 的库及传递导出新实例。当前 schema 8 / checkpoint v11 / Core 模板 v3 / cache v19，旧产物需重建。

验证范围纠正：早期过宽筛选误运行 tensor-pytorch-mnist-fc（依赖冻结自举产物），因旧 dtype tag ABI 失败；未重建自举产物或添加旧 ABI 兼容。该路径已从最终验收排除，之后只运行上述明确列出的 C++/VM/AOT 测试。
