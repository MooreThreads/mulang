# 单错误诊断契约（P1-07a）

C++ parser、linker、checker、依赖缓存和代码生成共用 `Diagnostic`。
每次编译仍只返回首个错误；不增加恢复推导、多错误列表、覆盖 witness 或预算诊断。
原 `error`、`line`、`column` 与 checker 的 `kind` 保留，新增字段：

| 字段 | 规则 |
| --- | --- |
| `code` | 稳定类别，不从错误消息文本推断；见下表 |
| `source` | 出错节点的源码路径；匿名 `parse(source)` 未提供文件名时为空 |
| `expected` / `found` | 在类型关系检查处记录的类型文本；仅类型不匹配提供，不把任意错误伪装为类型比较 |
| `origins` | 有序来源帧，每帧包含 `kind/name/source/line/column`；缺少来源时为空列表 |

| 错误码 | 含义 |
| --- | --- |
| `E_PARSE` | 词法/语法错误，包括导入文件中的解析失败 |
| `E_MODULE` | 模块解析、导入、导出和加载错误 |
| `E_TYPE` | 其他类型规则错误，例如名字未绑定、不可变绑定写入或不存在的方法 |
| `E_TYPE_MISMATCH` | 已记录 expected/found 的类型不匹配 |
| `E_UNSUPPORTED` | checker 明确报告尚不支持的能力 |
| `E_LIBRARY` | 显式库入口、格式或重建错误，以及仅有描述符却请求执行 |
| `E_CODEGEN` | 类型检查之后的生成错误 |
| `E_INTERNAL` | checker 出口/一致性审计失败 |

这些是当前公开的粗粒度类别，消息可随说明改善而变化。工具应使用 `code` 分流，
不要用消息子串判断 expected/found。现有 checker `kind` 保留历史分类；阶段以 `code` 为准。
`expected/found` 是展示文本，不是稳定的类型 JSON schema（后者仍属 P2-07）。

类型关系记录覆盖变量/参数/返回、上下文容器与 lambda、条件和 match 分支、
Bool 条件、数组元素/写入、常见运算符等。没有唯一期望类型的约束、算术或声明错误
继续使用 `E_TYPE`，不凭最近一次试探比较制造 expected/found。

## 来源顺序与位置

- `source` 和主行列指向失败的源码节点。
- `import` 帧按入口到依赖的顺序保存导入目标与导入语句位置。
- `instantiation` 帧记录活动泛型实例化的调用点；紧随的 `definition` 帧记录定义位置。
  采用作用域栈，在失败发生时截取；不会把之前成功的泛型访问列入错误链。
- 显式 `--library` 消费者附加 `library` 帧，表明参与检查的产物路径。
- 链接重写、模板克隆、私有 checkpoint 和无源码公共 Core 模板保留节点位置。
  依赖缓存的临时构建入口不进入产物；错误报告补回当前用户入口的导入位置。
  定义文件已删除时仍可报告原位置，不要求恢复源码内容。
  合并共享模板时忽略诊断位置，继续比较正文/符号/声明引用，避免导入路径产生假冲突。

例如 `main.ms` 导入 `a`，`a.ms` 再导入 `b`，而 `b.ms` 中有
`val value:Int="bad"`：主位置是 `b.ms`，expected 为 `Int`，found 为 `String`，
来源依次是 `main.ms` 导入 `a` 与 `a.ms` 导入 `b`。

## 格式及验证

公共 MLBC 仍为 1.8，公共类型 schema 仍为 8；来源信息只改变可重建的内部格式：
checker checkpoint v14、私有库标记 `mulang-cpp-library-v3-diagnostics`、
Core 模板 v5、自动缓存 key v23。旧显式内部产物拒绝并提示重建；自动缓存失效重建。
不增加旧私有格式兼容分支，不改变公共 MLBC 1.0—1.8 的加载范围。

`frontend-diagnostics-cli` 验证单错误、类型两端、两层导入、导入解析/缺失、
冷暖缓存和源码变更失效、嵌套实例化、删除定义源码后带/不带私有 section 的公共库、
旧模板重建、MLLIB/MLMI 的检查和执行边界。其余 `frontend-*` 保持回归。
P1-07b 的多错误恢复、P1-07c 的 witness/预算诊断继续单列。

2026-11-19 验证：全部 C++ 前端测试目标、CLI 与 VM 重建通过；33 项 frontend-* 加 aot-scalar，
最终 34/34 通过（68.37 秒）。模板共享定义比较另有位置差异通过、正文变化拒绝测试。
未运行自举或全量 CTest。
