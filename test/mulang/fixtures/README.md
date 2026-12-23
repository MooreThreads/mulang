# Fixed compiler regression data

These expectations were captured from the historical reference implementation at
`10ded42` before removing its OCaml sources. The reference compiler and its test
harnesses remain in Git history. Tests consume these files with Mulang only;
they do not regenerate expected results from the compiler being tested.

The data/enum migration changes legacy sum declarations in fixture source fields
from `type` to `data`. Both keywords contain four ASCII bytes, so frame lengths
and source positions are preserved. AST/type tags remain SVariantDef/Variant,
and the original expected results are unchanged. Independent `types` regressions
exercise the new syntax, sealed enum case identities, union inclusion and
container invariance; they are not generated from the implementation.

The formerly rejected `(1, 2,);` parser sample now has a hand-written successful
AST expectation, following the accepted literal trailing-comma rule in
`doc/mulang_spec.md` section 9.4. The call-semantics changes below are also
reviewed exceptions; other historical expectations remain fixed.
For these historical comparisons only, the frontend test driver projects the
new `SCompoundAssign` node into the former read/add/write representation. Separate
direct AST assertions verify that the parser retains a single target and RHS,
and execution regressions verify that the target is evaluated once.

The function-call alignment updates these hand-reviewed checker expectations:

- `checker-core.frames` cases 87 and 93 now accept a contextual nested lambda
  and a comma call that continues into a returned function, respectively.
- `checker-returns.frames` cases 63–66, 68, 279–284 and 297–302 retain their
  acceptance, but a zero-argument function returning `Int -> Int` now has
  `Func[Func[Int,Int]]`, preserving the explicit empty-call boundary rather than
  flattening it into `Func[Int,Int]`.
- `checker-records.frames` case 9 now rejects calling `Box(2)` after `val Box=1`;
  the value binding shadows the constructor in expression position.
- `language.frames` case `codegen higher_order/5` now rejects passing a
  zero-argument factory as its returned unary function. Its original source
  is retained; the explicit `use(make())` success path is covered by `calls`.

These changes follow `doc/mulang_spec.md` sections 4.2 and 7.1; they are not
expectations regenerated from the compiler under test.

## Current C++ type-system expectations

The C++ runners apply a small, hand-reviewed expectation overlay while retaining
every original input and frame file. Every case still executes; there are no
expected-failure skips. `frontend/tests/checker_fixture_test.cpp` records the
exact group/case and diagnostic for newly rejected programs, and explicitly
adjusts globals for legal pattern scoping and exhaustive initialization:

- Source type placeholders (`_`), duplicate nominal/value/constructor names,
  repeated pattern fields, escaped case bindings, malformed nominal arguments,
  unsolved phantom arguments, and unknown const arguments now reject.
- Inferred generic returns use the checked body rather than defaulting to Unit.
  Generic methods cannot return Unit as an arbitrary T or assume arithmetic
  without an operation/constraint.
- Case bindings stay local. Exhaustive match assignments initialize outer
  variables, and a case-local binding may shadow an outer binding.

Seven historical language programs and the first module bundle relied on
unconstrained generic arithmetic or constructor redefinition. The C++ execution
runner now checks their specific type errors. Independent execution cases cover
explicit operation callbacks, generic record methods, partial application,
constructor currying/local shadowing, and imported callbacks with cold/warm cache
equality. `examples/generic_func.ms` demonstrates the valid callback form.

Live stdlib dependencies also have two explicit AST migrations: the four Tensor
intrinsic marker declarations no longer have fake `_` input parameters, and
`gui.layer.should_redraw` precedes its generic caller. Both module runners apply
these exact changes to the historical expected tree and retain byte-exact checks
for every other node, including binary float payloads and declaration order.
The Mulang runner retains its frozen checker semantics; C++ type-rule changes are
not applied to the self-hosted checker. No frames are regenerated. The checksum
manifest repairs 41 stale entries from earlier reviewed data/enum migrations;
every fixture byte was checked against HEAD before updating these hashes.

The Python backend, its runtime and REPL are retired. Language cases that
previously compiled or ran through Python now use the VM when they add coverage;
duplicate Python cases and Python-specific file/runtime assertions are removed.
The original sources and expected values remain in Git history. Host runtime API,
JSON bridge and emitted-source spelling checks are also retired. Expected stdout
for retained execution cases is unchanged.

The 13 module bundles that link `stdlib/ui.sdl.ms` or the `gui` event modules
(`bundle-012` through `bundle-016`, `bundle-023` through `bundle-030`) have had
their canonical AST fields refreshed after reviewed stdlib additions: first for
`ui.sdl save_screenshot` plus the `gui.event` key helpers (RA trace viewer), and
again for the `gui.imgui` immediate-mode layer (`EventMouseWheel`, clip rect
helpers). The node-level diffs are purely additive; expected stdout and every
other field are unchanged, and `SHA256SUMS` records the updated hashes.
`test/mulang/tools/refresh_bundles.ms` performs this maintenance refresh.

Large-stderr capture is tested with a Mulang program running in the VM, alongside
binary-loader corruption checks in `backend_test.ms`. Higher-order fixtures
preserve the hand-written expected values from the former code-generation suite.

## Coverage

- 2001 semantic inputs: acceptance, global binding types, mutability and
  initialization. Method bodies use the same abstract reference validation as
  the original differential tests.
- 126 parser samples: repository sources, malformed programs and deterministic
  precedence/associativity combinations. Valid inputs compare every AST node;
  invalid inputs retain rejection and location checks.
- 243 language checks: VM output, syntax/type rejection and code generation.
- 99 module bundles: linked AST, names, dependencies, visibility, errors and output;
  this includes 11 SDL execution cases skipped when the native extension is absent.
- 14 live example files run on the VM and four historical primitive MLBC
  images retained byte-for-byte.

| Semantic group | Inputs |
| --- | ---: |
| const_generics | 69 |
| const_packs | 33 |
| const_type_matrix | 144 |
| core | 96 |
| generic_aliases | 73 |
| generic_functions | 30 |
| generic_implementations | 15 |
| generic_records | 125 |
| generic_type_matrix | 75 |
| generic_variants | 28 |
| match_returns | 216 |
| matches | 35 |
| methods | 38 |
| operators | 539 |
| record_operators | 42 |
| records | 36 |
| returns | 324 |
| traits | 30 |
| variant_methods | 12 |
| variants | 41 |

## Format

Every field is `DECIMAL_BYTE_LENGTH\nPAYLOAD`, concatenated without delimiters
between fields. Payloads may include newlines, UTF-8, NUL and IEEE floating bits.

- `checker-GROUP.frames`: repeated source, `ok|error`, binding count, then
  `(name, canonical type JSON, mutable 0|1, initialized 0|1)` per binding.
- `parser.frames`: repeated name, source, `ok|error`, canonical AST.
- `language.frames`: repeated case name, operation, source, expected stdout.
- `modules.frames`: repeated case name and bundle filename.
- `modules/*.frames`: label, operation, entry path, root count and roots, file
  count and `(relative path, content)` pairs, expected stdout and canonical AST.
  `${CASE}` and `${REPO}` are expanded at runtime. Canonical AST fields are
  reframed after expansion so UTF-8/path byte lengths stay correct.
- `corpus.frames`: repeated repository path and expected stdout.
- `layout/*.bytes`: complete historical bytecode images.

The canonical AST is a preorder sequence of framed `(tag, text, child count)`.
Integer spellings normalize numerically; float literal text normalizes to
little-endian IEEE binary64, retaining exact numeric comparison without a JSON
parser or Python dependency in the test runner.

`SHA256SUMS` records the fixed data. Change expectations only after reviewing the
intended language behavior. Add ordinary tests with `std.test` for new features;
no reference compiler is needed.

Tensor 成为保留的内建类型后，原常量泛型测试中的同名普通 record 改名为 Buffer。该迁移等长替换源码及对应的预期名称，同时等长整理被改动 import 行原有的行尾空格，保留原测试的泛型语义和帧长度。`checker-const_packs.frames` 第 31 项改为接受多项尾包的方法调用，并检查不可变、已初始化的 `n : Int`，对应 TS09 包绑定修复；内建 Tensor 的新行为由独立 tensor 测试组覆盖。

Checker core case 95 retains the historical rejection of `def f() { def f():Int { return 1; } return true; }`. Current C++ expectations accept it with the outer `f:()->Bool`: nested lexical bindings may shadow outer names, and return inference follows the active function identity. The C++ fixture test asserts that exact global signature; the frozen frame is not regenerated.
