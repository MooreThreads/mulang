#!/bin/sh
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
output="$root/build/qwen3/qwen3.mlgb"
if [ ! -x "$root/build/vm/mulang-vm" ] || [ ! -f "$root/build/bootstrap/cli.mlgb" ]; then
    printf '%s\n' 'Run bootstrap/build.sh before launching this example.' >&2
    exit 2
fi
mkdir -p "$root/build/qwen3"
if [ ! -f "$output" ] || find "$root/examples/qwen3" "$root/stdlib" -name '*.ms' -newer "$output" | grep -q . || [ "$root/build/bootstrap/cli.mlgb" -nt "$output" ]; then
    MULANG_GC_OLD_MAX_BYTES=${MULANG_COMPILE_HEAP:-1073741824} MULANG_CLASSPATH="$root/examples/qwen3/src:$root/stdlib" "$root/bin/mlc" --write-bytecode "$output" "$root/examples/qwen3/qwen3.ms"
fi
export MULANG_VM_QUIET=${MULANG_VM_QUIET:-1}
export MULANG_HOME=${MULANG_HOME:-"$root"}
export MULANG_GC_OLD_MAX_BYTES=${MULANG_GC_OLD_MAX_BYTES:-536870912}
export OPENBLAS_NUM_THREADS=${OPENBLAS_NUM_THREADS:-4}
exec "$root/build/vm/mulang-vm" "$output" "$@"
