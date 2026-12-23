# Mulang AOT（第一个可运行切片）

`aot/` 把现有 MLBC 字节码降低为 AArch64 GNU 汇编，并调用 GCC/G++ 完成汇编/链接。编译器自身只到 `.s`；不写 ELF、不做重定位/链接。

## 当前支持

- 标量 `Int`、`Bool`、`Unit`；
- 算术/比较/`Mov`、`if`、`while`、`for`；
- Cell 局部变量映射为栈槽；
- 最多 8 个参数、静态已知 code-object 的直接调用；
- `print(Int/Bool/Unit)`；
- 除零诊断；
- `--aot=asm`（只发射汇编）、`--aot=obj`（`gcc -c`）、`--aot`/`--aot=exe`（`g++` 链接启动库）。

## 明确不支持

GC、对象模型、字符串、record/array/tuple、闭包、Task、Tensor、Resource、浮点、`--aot=so`。遇到这些输入会报错，不会生成错误代码。当前会遍历所有 code object；未使用的导入函数若含不支持 opcode 也会失败。

HIR 在字节码翻译时先用 one-value-per-register 作为构造脚手架，随后 `ssa_convert` 拆成严格 SSA：按支配边界插入 phi、在支配树上重命名，并由 HIR verifier 强制每个使用值恰好一个定义。LIR 非 SSA，`lower_hir` 把 phi 消除为前驱边上的并行拷贝（先写临时值，再写 phi 目的），critical edge 由独立 edge block 处理。指令选择目前由发射器直接完成，宏表/FPR 是后续工作。详见 `doc/design/aot.md` 第 18 节。

2026-11-06 公共类型接口已接通：C++ 前端生成 MLBC 1.5 的类型/符号/代码类型表，AOT 直接使用参数、返回、定义及合并点类型；原 kind 传播、16 轮上限及默认 Int 路径已删除。零捕获函数引用可用于预编译库初始化，有捕获闭包仍未接入 AOT。旧镜像或不完整的类型记录明确拒绝用于 AOT；VM 继续执行旧格式及类型覆盖尚未完成的泛型/对象路径。详见 [字节码格式](../doc/bytecode_spec.md#49-公共类型符号和代码类型表15schema-1)、[类型设计](../doc/design/type_system.md#字节码中的公共类型与符号契约) 和 [AOT 第 12 节](../doc/design/aot.md#12-mlbc-公共类型契约与兼容)。

## 使用

```sh
cmake -S vm -B build/vm -DMULANG_VM_ENABLE_SDL=OFF
cmake --build build/vm --target mulang-frontend mulang-vm -j 4

bin/mlc --aot=asm examples/fact.ms -o build/aot-test/fact.s
cc -c build/aot-test/fact.s -o build/aot-test/fact.o

bin/mlc --aot examples/fact.ms -o build/aot-test/fact
build/aot-test/fact

ctest --test-dir build/vm -R '^aot-scalar$' --output-on-failure
```

`MULANG_AOT_CC` / `MULANG_AOT_CXX` 可覆盖 GCC/G++ 驱动；`MULANG_AOT_KEEP_ASM=1` 保留默认 exe 模式的临时 `.s`；`MULANG_AOT_DEBUG=1` 传 `-g`；`MULANG_AOT_RA_TRACE=1` 输出每个函数的 vreg 位置/溢出槽；`MULANG_AOT_MAX_REGS=1..16` 限制可用 GPR 数，用于强制触发线性扫描溢出路径（测试用）。

## 结构

```text
aot/
  include/mulang_aot/aot.hpp   # 编译器 API
  src/aot.cpp                  # 解码/HIR/LIR/线性扫描/汇编/驱动
  runtime/aot_main.cpp         # main + 标量 print + 除零诊断
  tests/run_aot_tests.sh       # VM/AOT 差分 + GNU as 可接受性
  tests/programs/*.ms          # 标量子集案例
```
