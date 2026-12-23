# Tau

Tau is Mulang's project tool. Project configuration, local dependency resolution,
target selection, checking, compilation, and test orchestration are implemented
in Mulang. The C++ VM supplies filesystem/process operations and a native TOML
binding backed by the vendored toml++ v3.4.0 library.
The launcher is a C++ executable; `bin/tau` in the source tree is a symlink to
the built launcher. Tau introduces no shell or Python implementation.

Tau does not require OCaml or Python to build or run. Compiler regression tests use Mulang and frozen reference data.
The compiler provides only the VM backend; the former Python backend and its REPL are retired.

Tau's project logic is Mulang, but target compilation prefers the native C++
frontend (`bin/mulang-frontend` or `build/vm/frontend/mulang-frontend`). Set
`MULANG_CPP_FRONTEND` to select a different frontend; when no frontend is
available Tau falls back to the self-hosted `new_parser`/`new_compiler` path.

## Build and use

From the repository root:

```sh
bootstrap/build.sh
bin/tau --help
bin/tau new /tmp/hello
cd /tmp/hello
/path/to/mulang/bin/tau build
/path/to/mulang/bin/tau run
```

`bootstrap/build.sh` builds the C++ VM, verifies two consecutive compiler stages
are byte-identical, and compiles Tau with the resulting Mulang compiler. No
dependency downloads happen during the build.

`bootstrap/install.sh /path/to/prefix` installs `bin/tau` alongside `bin/mlc`,
the VM, native libraries, standard library, and precompiled tool bytecode. The
installed Tau works outside the source tree. The toml++ license is installed in
`share/licenses/tomlplusplus/`.


## 标准库编译缓存

C++ frontend 路径不使用标准库源码缓存；它直接编译入口和依赖图。只有回退到
self-hosted 编译器时，设置 `MULANG_STDLIB_CACHE=1` 才会在 `$HOME/.cache/mulang`
（可用 `MULANG_CACHE_DIR` 覆盖）建立并复用标准库快照。首次建立快照较慢，
后续命中缓存。缓存只覆盖 stdlib；项目本地模块仍按依赖图解析和检查。

## Project configuration

```toml
[package]
name = "hello"
version = "0.1.0"
source-root = "src"
test-root = "tests"

[[bin]]
name = "hello"
path = "src/main.ms"

[dependencies]
helpers = { path = "../helpers" }
```

- `package.name` is required. Package and binary names contain ASCII letters,
  digits, underscores, and hyphens; `.` and `..` are excluded.
- `version` defaults to `0.1.0` and is metadata in this release, not a version
  constraint or a promise of SemVer resolution.
- `source-root` defaults to `src`. It must identify a directory inside the
  package. Symlinks escaping a source root, source directory cycles, and directory
  aliases are rejected.
- Binary paths are relative to the manifest directory and must be `.ms` files
  inside `source-root`. Binary names must be unique.
- Module names are relative to `source-root`; explicit module declarations must
  match that path. For example, `src/app/main.ms` declares `module app.main;`.
- Without `[[bin]]`, an existing `src/main.ms` (or `main.ms` in `source-root`)
  supplies the default binary, named after the package. An explicit empty
  `bin = []` at the manifest root disables binary discovery.
- A package without binary targets is a source library. `build` checks its
  source modules; it does not produce a separately compiled library artifact.
- `test-root` defaults to `tests`. Optional `[[test]]` tables have `name` and
  `path` fields and restrict execution to the declared entries; helper modules
  and source fixtures are not independently executed. Paths must be inside
  `test-root`. An explicit root-level `test = []` disables discovery.
- A dependency path points to a directory containing its own `tau.toml`.
  Relative dependency paths are resolved against the declaring manifest.
  The dependency key must match the dependency's declared package name.
- Unknown fields and incorrect field types are errors. Standard TOML syntax is
  accepted, including inline tables, dotted keys, comments, and multiline strings.

All project paths are independent of the command's working directory once the
manifest is located. Without `--manifest-path`, Tau searches the current directory
and its parents for `tau.toml`.

The `examples/tau/hello` project demonstrates a local source library:

```sh
bin/tau run --manifest-path examples/tau/hello/tau.toml
bin/tau test --manifest-path examples/tau/hello/tau.toml
```

## Commands

```sh
tau new PATH
tau init
tau build [--bin NAME]
tau run [--bin NAME] [-- ARGS...]
tau check [--bin NAME]
tau test [--test NAME] [--filter TEXT]
tau clean
```

Project commands accept `--manifest-path PATH`. `--help` and `--version` are
also available.

- `new` creates a new directory; `init` initializes the current directory.
  Both refuse to overwrite an existing manifest or `src/main.ms`.
- `build` writes VM bytecode to `build/tau/NAME.mlgb`. It rebuilds complete
  targets on every invocation. Repeating a build with the same inputs produces
  identical bytecode.
- `run` requires exactly one selected binary. It builds before executing,
  forwards arguments after `--`, runs in the package directory, and returns the
  program's exit status. Arguments are passed directly without shell evaluation.
- `check` checks every source module in the root package, or just the selected
  binary and its reachable imports with `--bin`.
- `test` executes declared entries, or recursively discovers `.ms` files in
  `test-root`. `std.test` supplies named cases, typed assertions, process isolation,
  temporary fixtures, and aggregated case counts. `--test` selects an entry;
  `--filter` selects registered cases by full-name substring. Legacy standalone
  scripts remain supported (zero passes, 77 skips, other exits fail). Compilation
  errors stop the command; runtime case failures allow subsequent cases to run.
  Test modules cannot collide with source/dependency/standard-library modules.
  Names and imports are relative to `test-root`. See [testing](../doc/testing.md).
- `clean` removes only `build/tau`. Build and clean reject symlink redirection
  of the output directory.

## Dependency and module boundaries

Dependency graph resolution detects cycles and multiple source/version identities
for the same package name, including through transitive dependencies. Canonical
paths deduplicate diamond dependencies.

The compiler still identifies modules by logical module name, not package ID.
Consequently, source roots share one module namespace in this release. Duplicate
module names are errors; the `std` and `ui` standard-library namespaces
are reserved. All
resolved dependency roots are visible, including transitive dependencies. Strict
direct-dependency visibility and side-by-side package versions need future compiler
support.

Tau passes explicit module roots to the linker and ignores `MULANG_CLASSPATH`.
Files under hidden directories and directories named `build` are not scanned.

This release supports the VM backend and local path dependencies. Git/registry
dependencies, `tau.lock`, workspaces, content caching, native build declarations,
custom tasks, and parallel scheduling are not implemented yet. Native extensions
continue to use the existing CMake workflow.

## Native support

`std.toml` exposes document/node handles. `parse(text, source)` returns zero for
syntax errors, with diagnostic details available through `error()`. `get` and
`at` return zero for missing keys/indices. `kind`, `size`, `key`, `text`,
`integer`, `boolean`, and `floating` provide typed access. `release(document)`
invalidates the document and all child handles; handles must not be reused.

`std.fs` supplies canonical absolute paths, directory creation and enumeration,
directory checks, and tree removal. `std.process.run(argv, cwd, environment)`
starts a process directly, inherits output and unspecified environment variables,
and returns its exit status. `environment` is an alternating array of variable
names and values. Native array transport uses byte-length framing, preserving
UTF-8, newlines, quotes, and empty arguments without changing the VM's basic-value
external ABI.

## Validation

```sh
bootstrap/build.sh
ctest --test-dir build/vm --output-on-failure
```

`native-toml` checks TOML syntax, scalar types, arrays/tables, diagnostics, and
handle lifetime. `tau-project` creates isolated projects and checks build/run,
local dependencies, target selection, tests, error paths, and output cleanup,
including named-case failure isolation, fixtures, filtering, and explicit entries.
`mulang-unit-*` runs each test target in `tau.toml` independently with
`tau test --test NAME`. CTest can schedule these suites in parallel; `frontend`
and `modules` share a driver cache and run under the same resource lock.
Their subprocesses run with an empty tool search path, without OCaml or Python.
The unit wrapper defaults to a 1 GiB old-generation budget for in-process
compilation of large test targets, while honoring `MULANG_GC_OLD_MAX_BYTES`.
Use the same setting when running the complete `bin/tau test` directly.
When only the VM has been built and Tau bytecode is absent, `tau-project` and
`mulang-unit-*` are explicitly skipped; build the bootstrap artifacts to enable them.
