#!/bin/sh
set -eu
mulang_root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
mulang_prefix=${1:-"$mulang_root/build/install"}
if [ ! -f "$mulang_root/build/bootstrap/cli.mlgb" ] || [ ! -f "$mulang_root/build/bootstrap/tau.mlgb" ] || [ ! -f "$mulang_root/build/vm/tau" ]; then
    printf '%s\n' 'Run bootstrap/build.sh before installing the compiler.' >&2
    exit 1
fi
mkdir -p "$mulang_prefix/bin" "$mulang_prefix/lib" "$mulang_prefix/stdlib" "$mulang_prefix/bootstrap"
mkdir -p "$mulang_prefix/include/mulang_tensor" "$mulang_prefix/include/mulang_gc" "$mulang_prefix/include/mulang_aot"
cp "$mulang_root/tensor/include/mulang_tensor/backend.h" "$mulang_prefix/include/mulang_tensor/"
cp "$mulang_root/tensor/include/mulang_tensor/checkpoint.h" "$mulang_prefix/include/mulang_tensor/"
cp "$mulang_root/tensor/include/mulang_tensor/packed.h" "$mulang_prefix/include/mulang_tensor/"
cp "$mulang_root/tensor/include/mulang_tensor/resident.h" "$mulang_prefix/include/mulang_tensor/"
cp "$mulang_root/gc/include/mulang_gc/gc.h" "$mulang_prefix/include/mulang_gc/"
cp "$mulang_root/runtime/include/mulang_aot/runtime.h" "$mulang_prefix/include/mulang_aot/"
cp "$mulang_root/bin/mlc" "$mulang_prefix/bin/mlc"
cp "$mulang_root/bin/mlc-cpp" "$mulang_prefix/bin/mlc-cpp"
if [ -x "$mulang_root/build/vm/frontend/mulang-frontend" ]; then
    cp "$mulang_root/build/vm/frontend/mulang-frontend" "$mulang_prefix/bin/mulang-frontend"
    for mulang_accel_tool in accel-dslc accel-opt accel-llc; do
        cp "$mulang_root/build/vm/accelerator/$mulang_accel_tool" "$mulang_prefix/bin/$mulang_accel_tool"
    done
fi
cp "$mulang_root/build/vm/tau" "$mulang_prefix/bin/tau"
cp "$mulang_root/build/vm/mulang-vm" "$mulang_prefix/bin/mulang-vm"
for mulang_library in "$mulang_root"/build/vm/gc/libmulang_gc*.so*; do
    if [ -f "$mulang_library" ]; then cp -P "$mulang_library" "$mulang_prefix/lib/"; fi
done
for mulang_library in "$mulang_root"/build/vm/runtime/libmulang_runtime*.so*; do
    if [ -f "$mulang_library" ]; then cp -P "$mulang_library" "$mulang_prefix/lib/"; fi
done
for mulang_library in "$mulang_root"/build/vm/tensor/libmulang_tensor*.so*; do
    if [ -f "$mulang_library" ]; then cp -P "$mulang_library" "$mulang_prefix/lib/"; fi
done
for mulang_library in "$mulang_root"/build/vm/libmulang_ext_*.so; do
    if [ -f "$mulang_library" ]; then cp "$mulang_library" "$mulang_prefix/lib/"; fi
done
cp -R "$mulang_root/stdlib/." "$mulang_prefix/stdlib/"
# Remove retired emulator components when upgrading an existing installation,
# including stale native libraries left in an older build directory.
rm -f -- "$mulang_prefix/stdlib/emu/gb.ms" "$mulang_prefix/lib/libmulang_ext_emu_gb.so"
if [ -d "$mulang_prefix/stdlib/emu" ]; then rmdir "$mulang_prefix/stdlib/emu" 2>/dev/null || :; fi
cp "$mulang_root/build/bootstrap/compiler.mlgb" "$mulang_root/build/bootstrap/cli.mlgb" "$mulang_prefix/bootstrap/"
# Remove the retired Python backend when upgrading an existing installation.
rm -f -- "$mulang_prefix/bootstrap/python_compiler.mlgb" "$mulang_prefix/pythonlib/mulang_std.py" "$mulang_prefix/pythonlib/mulang_codegen.py"
if [ -d "$mulang_prefix/pythonlib" ]; then rmdir "$mulang_prefix/pythonlib" 2>/dev/null || :; fi
cp "$mulang_root/build/bootstrap/tau.mlgb" "$mulang_prefix/bootstrap/"
mkdir -p "$mulang_prefix/share/licenses/tomlplusplus"
cp "$mulang_root/vm/third_party/tomlplusplus/LICENSE" "$mulang_prefix/share/licenses/tomlplusplus/"
chmod 755 "$mulang_prefix/bin/mlc" "$mulang_prefix/bin/mulang-vm"
chmod 755 "$mulang_prefix/bin/mlc-cpp" "$mulang_prefix/bin/tau"
if [ -x "$mulang_prefix/bin/mulang-frontend" ]; then chmod 755 "$mulang_prefix/bin/mulang-frontend"; fi
chmod 644 "$mulang_prefix/bootstrap/compiler.mlgb" "$mulang_prefix/bootstrap/cli.mlgb"
chmod 644 "$mulang_prefix/bootstrap/tau.mlgb"
printf 'Installed Mulang compiler: %s/bin/mlc\n' "$mulang_prefix"
printf 'Installed Tau: %s/bin/tau\n' "$mulang_prefix"
