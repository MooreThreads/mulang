#!/bin/sh
# Compile a mugame example once, then launch the cached bytecode.
#
#   examples/mugame/run.sh snake
#   examples/mugame/run.sh bouncing_ball
#   examples/mugame/run.sh othello
#
# Changes to the entry point, its same-named module directory, the stdlib, or
# the compiler invalidate the cached bytecode.
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
name=${1:-snake}
if [ "$#" -gt 0 ]; then shift; fi
module_dir=$name
if [ "$name" = othello_infer ] || [ "$name" = othello_profile ]; then module_dir=othello; fi
source="$root/examples/mugame/$name.ms"
output="$root/build/mugame/$name.mlgb"
if [ ! -f "$source" ]; then
    printf 'Unknown mugame example: %s\n' "$name" >&2
    exit 2
fi
if [ ! -f "$root/build/vm/mulang-vm" ]; then
    printf 'VM not found; run bootstrap/build.sh first.\n' >&2
    exit 2
fi
mkdir -p "$root/build/mugame"
# The combined graphics + device-aware CNN modules need more compiler heap.
compile_heap=${MULANG_GC_OLD_MAX_BYTES:-1073741824}
rebuild=false
if [ ! -f "$output" ] || [ "$source" -nt "$output" ]; then
    rebuild=true
fi
if [ -f "$root/build/bootstrap/cli.mlgb" ] && [ "$root/build/bootstrap/cli.mlgb" -nt "$output" ]; then
    rebuild=true
fi
if [ -d "$root/examples/mugame/$module_dir" ] && find "$root/examples/mugame/$module_dir" -name '*.ms' -newer "$output" 2>/dev/null | grep -q .; then
    rebuild=true
fi
if [ -d "$root/stdlib" ] && find "$root/stdlib" -name '*.ms' -newer "$output" 2>/dev/null | grep -q .; then
    rebuild=true
fi
if [ "$rebuild" = true ]; then
    printf 'Compiling %s...\n' "$source" >&2
    MULANG_GC_OLD_MAX_BYTES="$compile_heap" MULANG_CLASSPATH="$root/examples/mugame:$root/stdlib" "$root/bin/mlc" --write-bytecode "$output" "$source"
fi
MULANG_GC_OLD_MAX_BYTES=${MULANG_GC_OLD_MAX_BYTES:-536870912}
export MULANG_GC_OLD_MAX_BYTES
MULANG_HOME=${MULANG_HOME:-"$root"}
export MULANG_HOME
# Small-board GEMMs work best without a large BLAS thread pool.
OPENBLAS_NUM_THREADS=${OPENBLAS_NUM_THREADS:-1}
export OPENBLAS_NUM_THREADS
exec "$root/build/vm/mulang-vm" "$output" "$@"
