#!/bin/sh
# Build (if needed) and run the physics2d sandbox.
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
name=${1:-demo}
source_file="$root/examples/physics2d/$name.ms"
cache_dir="$root/build/physics2d"
cache_file="$cache_dir/$name.mlgb"

if [ ! -f "$source_file" ]; then
    printf '%s\n' "Unknown physics2d example: $name" >&2
    exit 2
fi

mkdir -p "$cache_dir"
if [ ! -f "$cache_file" ] || [ "$source_file" -nt "$cache_file" ]; then
    MULANG_CLASSPATH="$root/stdlib" "$root/bin/mlc" --write-bytecode "$cache_file" "$source_file"
fi
exec "$root/build/vm/mulang-vm" "$cache_file"
