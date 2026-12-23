# 顶层声明、前向引用与互递归（P1-05）

## 源码规则

顶层普通函数、泛型函数和 extern 函数允许前向引用。record、data、trait 和 enum 的声明头也在检查正文前可见；字段、trait 签名及函数签名可以引用后面的声明，复杂签名不再受“只支持简单类型”的预扫描限制。data 的构造器名随声明头一起注册。

```mulang
print(even([1, 2], 4));
def even(xs : Array[Int], n : Int) : Bool {
    if (n == 0) { return true; }
    return odd(xs, n - 1);
}
def odd(xs : Array[Int], n : Int) : Bool {
    if (n == 0) { return false; }
    return even(xs, n - 1);
}

data Left = Done | Step { right : Right };
data Right = Back { left : Left };
```

普通函数与泛型函数共用顶层依赖图。包含自环或多个成员的强连通分量是递归组，其中每个函数都必须显式标注全部参数与返回类型；缺少注解时在检查正文前报错。函数值引用也形成依赖，参数、局部变量、局部函数、lambda 参数、for 变量及模式绑定的遮蔽不形成同名顶层依赖。非递归函数可以省略返回注解，由正文推导；前向使用时按需检查并缓存结果。

`val/var` 的声明和初始化仍按源码顺序检查、执行，不预声明值，也不提前执行初始化表达式。函数正文能读取定义处之前声明的值；写在函数定义之后的值不属于该函数的词法作用域。

```mulang
val offset = 2;
def add(x : Int) : Int { return x + offset; }
print(add(3));
```

直接读取后面的值，例如 `val x = y; val y = 1;`，属于未绑定名字错误。通过已声明签名的函数间接读取尚未初始化的全局值，则沿用 VM 的初始化检查：

```mulang
print(read());
val y = 1;
def read() : Int { return y; }
```

上例通过类型检查，执行时报 `Global used before initialization`。前向声明不承诺任意初始化依赖图的推导：省略返回注解的函数需要按需检查正文，若其依赖的值尚不可见，应补充返回注解。此规则不增加局部函数提升或模块循环导入能力。

透明别名仍在使用处展开。首次声明的别名可供前向签名解析，后续重定义在源码位置生效；不得通过重定义改变已经形成的名义类型的字段、方法或约束。循环别名仍拒绝。顶层函数、名义类型及构造器的重复声明仍拒绝，不把预声明误当作允许重载。

## 编译阶段

1. 注册全部名义声明头、首个透明别名和 data 构造器名。
2. 为所有声明准备泛型 binder，再校验 record/data 字段及 trait 签名，允许相互引用。
3. 检查函数名称冲突，建立依赖图，以 Tarjan 算法检查递归组注解；注册 extern、普通函数显式签名及泛型签名。
4. 按源码顺序检查值和正文；非递归返回推导按需执行，结果单独缓存，避免改变调用点的值作用域。泛型正文与模板在定义处保存实际词法环境，保留前面的值与 extern。
5. 沿用现有 typed Core、符号模板、公共声明及 VM lowering；函数代码对象本来就在模块初始化前建立，值初始化指令保持源码顺序。

公共 schema 8、私有 checkpoint v11、Core 模板 v3 和公共 MLBC 容器版本不变。编译语义改变使自动缓存键升级为 **v20-declaration-phases**，旧自动缓存失效重建。

## 验收

`frontend-declaration-phases-cli` 覆盖复杂签名前向调用、普通及泛型互递归、非递归返回推导、前向函数值、互递归 data/泛型 data/record、别名前向引用、局部遮蔽、重复声明、循环别名、值顺序及未初始化诊断。库用例移除源码并剥离私有 checker section，验证公共声明与 Core 模板仍能支持新实例和 VM 执行；交换两库加载顺序和源码导入顺序，结果一致；冷暖缓存结果一致。原有 frontend checker/base 测试继续覆盖透明别名重定义和名义布局保护。

2026-11-19 验证：C++ CLI 与全部前端目标构建通过；27 项 `frontend-*` 加 `aot-scalar`，**28/28 通过**。补充库顺序与 record 用例后，专项复验通过。未运行自举或全量 CTest。
