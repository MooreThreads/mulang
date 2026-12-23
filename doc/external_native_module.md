# MuLang 外部 Native 模块设计（v1 草案）

Tensor 另有独立的版本化 C ABI 和动态库 libmulang_tensor.so，见 [Tensor 后端](../tensor/README.md)。该边界传递 Host buffer 描述和自有结果，不把 VM 对象暴露给插件，也不改变本文标量 / 字符串 external ABI。

本文定义 MuLang 运行时加载外部共享库模块的第一版方案。目标不是一步到位做通用 FFI，而是先支持像 `std.math` 这样“纯函数 + 基本类型”的外部模块，并且明确区分：

- VM 内部 builtin
- 用户通过模块系统导入的外部 native 函数

## 设计目标

### 1. 保持 import 的编译期语义

MuLang 的 `import` 仍然是静态名字解析与类型检查行为，不变成 Python 风格的运行期动态导入。

编译器负责：

- 解析模块图
- 读取外部模块的接口声明
- 在使用点完成类型检查

VM 负责：

- 按模块名装载共享库
- 绑定外部符号
- 在调用点完成参数编组与结果拆装箱

### 2. 明确区分 builtin 与 external

这里必须把两类 native 能力分开：

#### BuiltinFunctionObj

`BuiltinFunctionObj` 只表示 **VM 内部定义的 builtin callable**。

它的特点：

- 由 VM 自己构造
- 不通过模块装载器解析
- 不承诺稳定插件 ABI
- 可以直接依赖 VM 内部对象模型
- 主要用于运行时内部能力，例如数组迭代器、容器方法、内部 helper

当前代码中的 Array 方法就是这一路：

- `vm/include/mulang_vm/object.hpp`
- `vm/src/vm.cpp`

#### ExternalFunctionObj

新增 `ExternalFunctionObj`，只表示 **从外部共享库导入的模块函数**。

它的特点：

- 来自外部模块描述表
- 通过稳定 C ABI 加载
- 不直接暴露 VM 内部 `Obj*` 布局给插件
- 在对象层和调用分派层都与 `BuiltinFunctionObj` 分开

这样做的直接收益是：

- builtin 可以继续追求内部实现便利和性能
- external ABI 可以单独版本化、收敛、加校验
- 避免“为了兼容插件而冻结整个 VM 内部对象布局”

## 非目标

v1 不试图解决：

- 通用任意类型 FFI
- 外部对象持久化到 VM 堆里
- 外部模块为记录类型注入方法表
- 复杂资源所有权与析构回调
- 多线程插件调用

v1 先支持：

- 外部模块导入的顶层函数
- 参数 / 返回值为基础标量或短生命周期字符串
- 纯调用，不保留跨调用 VM 对象引用

## 总体架构

```text
MuLang 源码/接口文件
  -> 编译器读取 extern 声明
  -> bytecode 中记录 external symbol 引用
  -> VM 启动时/首次使用时解析外部模块
  -> 装载共享库 + 校验 ABI
  -> 创建 ExternalFunctionObj
  -> CALL 时经 external adapter 调用共享库函数
```

这条链路里，模块系统与调用系统分两层：

- 编译期：只看声明，不看 `.so`
- 运行期：只看描述表，不做类型推导

## 源码级接口设计

外部模块仍然需要一个 MuLang 接口文件参与编译期检查。建议引入 `extern def`：

```mulang
module std.math;

export extern def sin(x: Double) : Double;
export extern def sqrt(x: Double) : Double;
```

语义：

- `extern def` 只有签名，没有函数体
- 它参与模块导出、import、类型检查
- 它告诉 backend：这个符号不是 bytecode 函数，而是外部函数引用

v1 约束：

- `extern def` 只能出现在模块顶层
- `extern def` 不能带函数体
- `extern def` 不支持泛型
- `extern def` 不支持默认参数
- `extern def` 只支持固定参数个数

### 为什么需要接口文件

因为 MuLang 的 `import` 是编译期行为，所以编译器必须能在不加载共享库的情况下知道：

- 模块名
- 导出函数名
- 参数类型
- 返回类型

因此 `.ms` 接口声明是必须的，不能只靠运行时 `dlopen` 反射。

## 运行时模块边界

v1 采用 **一模块对应一共享库** 的简单模型。

例如模块：

```text
std.math
```

对应共享库文件：

```text
libmulang_ext_std_math.so
```

平台映射：

- Linux: `libmulang_ext_std_math.so`
- macOS: `libmulang_ext_std_math.dylib`
- Windows: `mulang_ext_std_math.dll`

共享库命名规则只是一层默认约定；后续如果需要，可以在 bytecode 的外部符号表里显式记录库名。

## 稳定插件 ABI

### 原则

外部模块 ABI 必须是 **C ABI + POD 数据结构**。

不要把下列 C++ 内部类型暴露给插件：

- `Obj*`
- `Heap&`
- `MetadataSpace&`
- `std::string`
- `std::vector`
- `std::function`

原因是这些东西会把插件 ABI 绑定到：

- 编译器实现
- C++ 标准库实现
- VM 内部对象布局
- moving GC 的生命周期细节

### 建议的 C ABI 入口

```c
#define MLG_EXT_ABI_VERSION 1

typedef struct {
  uint32_t abi_version;
  const char* module_name;
  const struct MLGExtFunctionDecl* functions;
  uint32_t function_count;
} MLGExtModule;

#ifdef __cplusplus
extern "C" {
#endif

const MLGExtModule* mulang_ext_init_v1(void);

#ifdef __cplusplus
}
#endif
```

要求：

- 入口函数名固定
- 返回的模块描述表由共享库静态持有，生命周期覆盖整个进程
- VM 校验 `abi_version` 与 `module_name`

## 外部函数 ABI

v1 采用 **值编组**，而不是直接把 VM 对象裸传给外部模块。

### 值类型

```c
typedef enum {
  MLG_EXT_UNIT = 1,
  MLG_EXT_BOOL = 2,
  MLG_EXT_I64 = 3,
  MLG_EXT_F64 = 4,
  MLG_EXT_STRING = 5,
} MLGExtValueTag;

typedef struct {
  const char* data;
  uint32_t length;
} MLGExtStringView;

typedef struct {
  MLGExtValueTag tag;
  union {
    uint8_t boolean;
    int64_t i64;
    double f64;
    MLGExtStringView string;
  } as;
} MLGExtValue;
```

### 调用约定

```c
typedef struct {
  const char* message;
} MLGExtError;

typedef bool (*MLGExtCallFn)(
    const MLGExtValue* args,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error);

typedef struct MLGExtFunctionDecl {
  const char* name;
  uint32_t arity;
  MLGExtValueTag return_tag;
  const MLGExtValueTag* param_tags;
  MLGExtCallFn call;
  const char* doc;
} MLGExtFunctionDecl;

语义：

- VM 在调用前把参数从 `Obj` 编组成 `MLGExtValue[]`
- 插件函数返回 `true` 表示成功，返回值写入 `out_result`
- 返回 `false` 表示失败，错误信息写入 `out_error`
- 若返回字符串，VM 在调用结束前立即复制，不允许插件把该指针保存给 VM 长期持有

### 为什么 v1 只做值编组

因为 MuLang 当前 GC 是 moving heap，直接暴露对象指针会立刻引出：

- 根管理
- pinned object
- 跨调用保活
- 宿主持有引用回收时机
- ABI 兼容性

对于 `std.math` 这类库，这些复杂度完全没有必要。先走值编组，能把边界收得很清楚。

## VM 对象模型修改

### 新增对象种类

建议把对象种类从：

- `Function`
- `BuiltinFunction`

扩展为：

- `Function`
- `BuiltinFunction`
- `ExternalFunction`

建议新增：

```c++
struct ExternalFunctionObj final : Obj {
  std::uint32_t module_runtime_id;
  std::uint32_t function_index;
};
```

这里不要把复杂的插件状态直接塞进 GC heap。更稳的方案是：

- `ExternalFunctionObj` 只持有稳定索引
- `ExternalModuleRegistry` 放在 VM 外部运行时结构里
- registry 负责保存 `dlopen` handle、模块描述表、函数声明数组

这样有几个好处：

- GC clone 成本低
- 避免把宿主资源对象搬进 moving heap
- VM 可以统一管理模块卸载策略（v1 可直接“不卸载直到进程退出”）

### 与 BuiltinFunctionObj 的职责分界

建议职责严格分开：

- `BuiltinFunctionObj`: VM 内建 callable，允许访问 VM 内部对象
- `ExternalFunctionObj`: 外部模块 callable，只能通过 external adapter 访问编组后的值

不要让外部模块复用 `BuiltinFunctionObj`，否则会带来两个问题：

- 概念上 builtin / external 混在一起，调试和错误信息不清晰
- ABI 被 `NativeFunction` 签名绑死，后续很难收敛成稳定插件接口

## VM 运行时结构

建议新增一张外部模块注册表：

```text
ExternalModuleRegistry
  -> LoadedExternalModule[]
       - module_name
       - shared_library_handle
       - module_desc
       - function name -> function index
```

职责：

- 按模块名加载共享库
- 缓存已加载模块
- 校验 ABI 版本
- 校验模块名
- 校验函数声明与 bytecode 记录是否匹配
- 为 `ExternalFunctionObj` 提供调用元数据

## bytecode / image 扩展

为了让 bytecode 能描述“这个全局函数来自外部模块”，建议新增一套外部符号表。

### 1. 扩展 `GlobalInitKind`

```c++
enum class GlobalInitKind : std::uint16_t {
  Uninitialized = 0,
  Const = 1,
  CodeObject = 2,
  ExternalFunction = 3,
};
```

其中 `init_ref` 不再指向 code/const，而是指向外部符号表项。

### 2. 新增 `ExternSection`

建议在 bytecode 中新增一个 section，例如：

```text
ExternSection
```

每条记录至少包含：

- `module_name_sid`
- `symbol_name_sid`
- `arity`
- `return_tag`
- `param_tag[]`

这样 VM 在装载 bytecode 时，不需要重新推断签名，只需要做：

- 模块定位
- ABI 校验
- 签名匹配校验

### 3. 编译器 backend 行为

当遇到：

```mulang
export extern def sin(x: Double) : Double;
```

backend 不生成 `CodeObject`，而是：

- 生成一个全局符号
- 该全局的初始化类型为 `ExternalFunction`
- `init_ref` 指向 `ExternSection` 中对应条目

这样 runtime 侧拿到全局时，能够直接 materialize 为 `ExternalFunctionObj`。

## 调用分派

当前 `CALL` 已经区分：

- `Function`
- `BuiltinFunction`

建议扩展为：

- `Function` -> 走 bytecode 调用路径
- `BuiltinFunction` -> 走 VM 内建 native fast path
- `ExternalFunction` -> 走 external adapter 路径

external adapter 流程：

1. 从 `ExternalFunctionObj` 找到 registry 中的函数声明
2. 校验 `argc`
3. 把参数 `ObjPtr` 编组为 `MLGExtValue[]`
4. 调用外部函数指针
5. 把 `MLGExtValue` 拆装箱回 `ObjPtr`
6. 若失败，抛出 `VmError` 或后续专门的 `ExternalCallError`

## 类型映射规则（v1）

建议先只支持这些 MuLang 类型：

- `Int` <-> `MLG_EXT_I64`
- `Double` <-> `MLG_EXT_F64`
- `Bool` <-> `MLG_EXT_BOOL`
- `String` <-> `MLG_EXT_STRING`
- `Unit` <-> `MLG_EXT_UNIT`

v1 明确不支持：

- `Float`
- `Array[T]`
- `Tuple`
- `record`
- `trait object`
- 泛型实例参数

`Float` 暂不支持的原因不是技术上做不到，而是 boundary type 越少，ABI 越容易稳定。

### 关于数值转换

v1 不建议像示例中的 `get_double` 那样在插件内部静默接受多种 VM 数字类型然后兜底成 `0`。

更稳的做法是：

- 编译器和类型检查器决定函数签名
- VM adapter 严格按签名编组
- 类型不匹配直接报错
- 如语言层允许 `Int -> Double` 扩宽，应由编译器插入显式转换或由 VM adapter 做受控转换，但不能静默失败

## 错误模型

建议把外部模块错误分成三层：

### 1. 装载错误

例如：

- 找不到共享库
- `dlsym` 失败
- ABI 版本不匹配
- 模块名不匹配

报错示例：

```text
External module load failed: std.math
```

### 2. 绑定错误

例如：

- bytecode 需要 `sqrt(Double) -> Double`
- 插件只导出了 `sqrt(Int) -> Double`

这类错误应在模块装载/符号解析阶段尽量提前发现。

### 3. 调用错误

例如：

- `sqrt(-1.0)` 按模块策略报 domain error
- 插件内部检查失败

调用错误由插件返回错误字符串，VM 再转成运行时异常。

## 搜索路径与装载时机

建议外部模块搜索路径优先级：

1. 显式 CLI 参数（后续可加）
2. 环境变量 `MULANG_EXT_PATH`
3. 可执行文件同级 `lib/` 目录
4. 项目根目录下约定扩展目录

装载时机建议采用：

- **首次需要某模块的外部符号时懒加载**

原因：

- 启动成本低
- 不导入的模块不需要装载
- 失败能准确指向正在使用的模块

## 文档 / 调试输出

为了体现 builtin 与 external 的差异，建议对象字符串化也分开：

- `BuiltinFunctionObj` -> `<builtin-function>`
- `ExternalFunctionObj` -> `<external-function std.math.sqrt>`

这样调试输出、错误栈、REPL 表现会更清楚。

## 一个完整例子

### MuLang 接口文件

```mulang
module std.math;

export extern def sin(x: Double) : Double;
export extern def sqrt(x: Double) : Double;
```

### C 侧导出描述表

```c
static MLGExtValueTag sqrt_params[] = { MLG_EXT_F64 };
static MLGExtValueTag sin_params[] = { MLG_EXT_F64 };

static bool math_sqrt(
    const MLGExtValue* args,
    uint32_t argc,
    MLGExtValue* out_result,
    MLGExtError* out_error) {
  if (argc != 1 || args[0].tag != MLG_EXT_F64) {
    out_error->message = "sqrt expects one Double";
    return false;
  }
  if (args[0].as.f64 < 0.0) {
    out_error->message = "sqrt domain error";
    return false;
  }
  out_result->tag = MLG_EXT_F64;
  out_result->as.f64 = sqrt(args[0].as.f64);
  return true;
}

static MLGExtFunctionDecl k_functions[] = {
  { "sin", 1, MLG_EXT_F64, sin_params, math_sin, "sin(x)" },
  { "sqrt", 1, MLG_EXT_F64, sqrt_params, math_sqrt, "square root" },
};

static MLGExtModule k_module = {
  MLG_EXT_ABI_VERSION,
  "std.math",
  k_functions,
  2,
};

const MLGExtModule* mulang_ext_init_v1(void) {
  return &k_module;
}
```

这里可以看到，它和 `BuiltinFunctionObj` 已经明显分层：

- 外部模块只看到 `MLGExtValue`
- 不知道 VM heap、GC、对象布局
- 也不需要 `ObjList`、`HiObject*` 这类内部类型

## 版本演进建议

### v1

- `extern def`
- `ExternalFunctionObj`
- C ABI 描述表
- 标量 / 字符串值编组
- 顶层函数导入

### v2

可以再考虑：

- `Float`
- `Bytes`
- 受控的外部资源句柄
- 显式模块 manifest
- 外部模块方法绑定
- 更细的异常类型

### v3

再讨论：

- 通用对象句柄
- pin / root API
- 回调到 MuLang
- 多线程调用

## 总结

这版设计的核心结论有三条：

1. `import` 继续保持编译期语义，外部模块必须有 `.ms` 接口声明。
2. `BuiltinFunctionObj` 与外部导入函数必须分开；新增 `ExternalFunctionObj` 才是更稳的边界。
3. 外部模块 ABI 先收敛成 `C ABI + 值编组`，不要直接暴露 VM 内部对象模型。

按这个方向推进，`std.math` 这类模块可以很快落地，而且不会把 VM 内部实现细节过早锁死成插件 ABI。
