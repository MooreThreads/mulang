#!/bin/sh
# Build the compiler with the checked-in bytecode seed and the C++ VM only.
set -eu
mulang_root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
mulang_output="$mulang_root/build/bootstrap"
mulang_seed="$mulang_root/bootstrap/seed/compiler.mlgb"
mulang_vm="$mulang_root/build/vm/mulang-vm"
mulang_temporary=""
cleanup() {
    if [ -n "$mulang_temporary" ]; then rm -f -- "$mulang_temporary"; fi
}
trap cleanup EXIT HUP INT TERM

if [ ! -f "$mulang_seed" ]; then
    printf '%s\n' "Missing compiler seed: $mulang_seed" >&2
    exit 1
fi
(cd "$mulang_root/bootstrap/seed" && sha256sum -c SHA256SUMS)
(cd "$mulang_root/vm/third_party/tomlplusplus" && sha256sum -c SHA256SUMS)
# The compiler does not need SDL, but once a developer enables the graphics
# extensions, later bootstrap runs must not silently disable them again.
mulang_sdl=${MULANG_VM_ENABLE_SDL:-}
if [ -z "$mulang_sdl" ] && [ -f "$mulang_root/build/vm/CMakeCache.txt" ]; then
    mulang_sdl=$(sed -n 's/^MULANG_VM_ENABLE_SDL:BOOL=//p' "$mulang_root/build/vm/CMakeCache.txt")
fi
if [ -z "$mulang_sdl" ]; then
    mulang_sdl=OFF
fi
cmake -S "$mulang_root/vm" -B "$mulang_root/build/vm" \
    -DMULANG_VM_ENABLE_SDL="$mulang_sdl"
cmake --build "$mulang_root/build/vm" --parallel 4
mkdir -p "$mulang_output"
# Remove the retired backend artifact from earlier builds.
rm -f -- "$mulang_output/python_compiler.mlgb"

field() {
    mulang_field_size=$(printf '%s' "$1" | LC_ALL=C wc -c | tr -d '[:space:]')
    printf '%s\n%s' "$mulang_field_size" "$1"
}
compile() {
    mulang_compiler="$1"
    mulang_input="$2"
    mulang_target="$3"
    mulang_temporary=$(mktemp "$mulang_output/.compiling.XXXXXX")
    # The compiler/CLI are large compilation units and can exceed the VM's
    # 256 MiB old-generation default. Scope the build budget to this process;
    # an explicitly configured limit still takes precedence.
    {
        field mulang-link-v1
        field file
        field "$mulang_input"
        field "$mulang_root"
        field "$mulang_root/stdlib"
    } | MULANG_VM_QUIET=1 MULANG_GC_OLD_MAX_BYTES="${MULANG_GC_OLD_MAX_BYTES:-1073741824}" \
        "$mulang_vm" "$mulang_compiler" > "$mulang_temporary"
    if [ "$(head -c 4 "$mulang_temporary")" != MLBC ]; then
        cat "$mulang_temporary" >&2
        printf '\n%s\n' "Compilation failed: $mulang_input" >&2
        exit 1
    fi
    mv -f -- "$mulang_temporary" "$mulang_target"
    mulang_temporary=""
}

printf '%s\n' 'Building compiler stage 1 with the Mulang seed...'
compile "$mulang_seed" "$mulang_root/new_compiler/main.ms" "$mulang_output/compiler-stage1.mlgb"
printf '%s\n' 'Building compiler stage 2 with stage 1...'
compile "$mulang_output/compiler-stage1.mlgb" "$mulang_root/new_compiler/main.ms" "$mulang_output/compiler.mlgb"
cmp "$mulang_output/compiler-stage1.mlgb" "$mulang_output/compiler.mlgb"
printf '%s\n' 'Compiler stages are byte-identical; building the CLI...'
compile "$mulang_output/compiler.mlgb" "$mulang_root/new_compiler/cli.ms" "$mulang_output/cli.mlgb"
printf '%s\n' 'Building Tau with the self-hosted Mulang compiler...'
compile "$mulang_output/compiler.mlgb" "$mulang_root/tau/main.ms" "$mulang_output/tau.mlgb"
printf '%s\n' 'Ready: bin/mlc FILE|MODULE; bin/tau --help'
