#!/usr/bin/env bash
set -euo pipefail

frontend="$1"
vm="$2"
root="$3"
work="$4"

mkdir -p "$work"
tmp="$(mktemp -d "$work/aot-test.XXXXXX")"
trap 'rm -rf "$tmp"' EXIT

check() {
  local name="$1"
  local source="$2"
  "$frontend" --write-bytecode "$tmp/$name.mlgb" "$source"
  MULANG_VM_QUIET=1 "$vm" "$tmp/$name.mlgb" >"$tmp/$name.vm"
  "$frontend" --aot "$source" -o "$tmp/$name.aot"
  "$tmp/$name.aot" >"$tmp/$name.out"
  if ! diff -u "$tmp/$name.vm" "$tmp/$name.out"; then
    echo "AOT differential failed: $name ($source)" >&2
    return 1
  fi
  echo "PASS aot/$name"
}

check fact "$root/examples/fact.ms"
check fib "$root/aot/tests/programs/fib.ms"
check fib_sequence "$root/aot/tests/programs/fib_sequence.ms"
check loops "$root/aot/tests/programs/loops.ms"
check bool "$root/aot/tests/programs/bool.ms"
check arith "$root/aot/tests/programs/arith.ms"
check control "$root/aot/tests/programs/control.ms"
check spill "$root/aot/tests/programs/spill.ms"
check for "$root/aot/tests/programs/for.ms"
check wrappers "$root/aot/tests/programs/wrappers.ms"
check args8 "$root/aot/tests/programs/args8.ms"
check unit "$root/aot/tests/programs/unit.ms"
check unit_print "$root/aot/tests/programs/unit_print.ms"
check unit_call "$root/aot/tests/programs/unit_call.ms"
check bool_arg "$root/aot/tests/programs/bool_arg.ms"
check bool_param_print "$root/aot/tests/programs/bool_param_print.ms"
check bool_hop "$root/aot/tests/programs/bool_hop.ms"
check immediates "$root/aot/tests/programs/immediates.ms"
check int_param_print "$root/aot/tests/programs/int_param_print.ms"
check divmod "$root/aot/tests/programs/divmod.ms"
check for_negative "$root/aot/tests/programs/for_negative.ms"
check nested_loops "$root/aot/tests/programs/nested_loops.ms"
check negative "$root/aot/tests/programs/negative.ms"
check bool_cmp "$root/aot/tests/programs/bool_cmp.ms"
check phi "$root/aot/tests/programs/phi.ms"

# More than sixteen calls must preserve Bool/Unit without backend inference.
printf '%s\n' 'def f0(b : Bool) : Unit { print(b); return unit; }' >"$tmp/deep.ms"
for ((i=1; i<=40; ++i)); do
  printf 'def f%d(b : Bool) : Unit { f%d(b); return unit; }\n' "$i" "$((i-1))" >>"$tmp/deep.ms"
done
printf '%s\n' 'f40(true); f40(false);' >>"$tmp/deep.ms"
check deep_types "$tmp/deep.ms"

# Exercise frontend joins which actually require phi values.
printf '%s\n' 'def choose(b : Bool) : Bool { return true if b else false; } print(choose(true)); print(choose(false));' >"$tmp/typed_phi.ms"
check typed_phi "$tmp/typed_phi.ms"
printf '%s\n' 'def recur(b : Bool, n : Int) : Bool { if (n == 0) { return b; } return recur(b, n - 1); } print(recur(true, 20)); print(recur(false, 20));' >"$tmp/typed_recursive.ms"
check typed_recursive "$tmp/typed_recursive.ms"
printf '%s\n' 'def choose(b : Bool) : Bool { var result : Bool; if (b) { result = true; } else { result = false; } return result; } print(choose(true)); print(choose(false));' >"$tmp/typed_cell.ms"
check typed_cell "$tmp/typed_cell.ms"

# Imports and a precompiled dependency must carry the same public signatures.
cat >"$tmp/typed_api.ms" <<'EOF'
module typed_api;
export def show(b : Bool) : Unit { print(b); return unit; }
export def forward(b : Bool) : Unit { show(b); return unit; }
EOF
printf '%s\n' 'from typed_api import forward; forward(true); forward(false);' >"$tmp/import_types.ms"
check import_types "$tmp/import_types.ms"
"$frontend" --root "$tmp" --build-library "$tmp/typed_api.mlgb" typed_api
mv "$tmp/typed_api.ms" "$tmp/typed_api.source"
"$frontend" --library "$tmp/typed_api.mlgb" --aot "$tmp/import_types.ms" -o "$tmp/prebuilt.aot"
"$tmp/prebuilt.aot" >"$tmp/prebuilt.out"
diff -u "$tmp/import_types.vm" "$tmp/prebuilt.out"
printf '%s\n' 'from typed_api import forward; forward(1);' >"$tmp/bad_import.ms"
if "$frontend" --library "$tmp/typed_api.mlgb" --check "$tmp/bad_import.ms" >"$tmp/bad_import.log" 2>&1; then
  echo "Imported Bool signature accepted an Int" >&2
  exit 1
fi
echo "PASS aot/precompiled-types-without-source"

# Force the linear-scan spill path: only two general registers are available.
MULANG_AOT_MAX_REGS=2 "$frontend" --aot "$root/aot/tests/programs/fib.ms" -o "$tmp/fib_spill.aot"
"$tmp/fib_spill.aot" >"$tmp/fib_spill.out"
MULANG_VM_QUIET=1 "$vm" "$tmp/fib.mlgb" >"$tmp/fib_spill.vm"
if ! diff -u "$tmp/fib_spill.vm" "$tmp/fib_spill.out"; then
  echo "AOT forced-spill differential failed" >&2
  exit 1
fi
echo "PASS aot/forced-spill"

# Phi edge moves must also survive the forced-spill path.
MULANG_AOT_MAX_REGS=2 "$frontend" --aot "$root/aot/tests/programs/phi.ms" -o "$tmp/phi_spill.aot"
"$tmp/phi_spill.aot" >"$tmp/phi_spill.out"
if ! diff -u "$tmp/phi.vm" "$tmp/phi_spill.out"; then
  echo "AOT phi forced-spill differential failed" >&2
  exit 1
fi
echo "PASS aot/phi-forced-spill"

# Division by zero must produce the VM-compatible diagnostic and exit code.
"$frontend" --aot "$root/aot/tests/programs/divzero.ms" -o "$tmp/divzero.aot"
set +e
"$tmp/divzero.aot" >"$tmp/divzero.out" 2>"$tmp/divzero.err"
divzero_status=$?
set -e
if [ "$divzero_status" -ne 2 ] || ! grep -q "Division by zero" "$tmp/divzero.err"; then
  echo "AOT division-by-zero check failed" >&2
  cat "$tmp/divzero.err" >&2
  exit 1
fi
echo "PASS aot/divzero"

# The compiler's native artifact is assembly; prove it is accepted by GNU as.
"$frontend" --aot=asm "$root/examples/fact.ms" -o "$tmp/fact.s"
cc -c "$tmp/fact.s" -o "$tmp/fact.o"
"$frontend" --aot=obj "$root/examples/fact.ms" -o "$tmp/fact-gcc.o"
test -s "$tmp/fact-gcc.o"
echo "PASS aot/assembly-only + object"

# Unsupported inputs must fail with a clear diagnostic, not crash.
if "$frontend" --aot "$root/aot/tests/programs/unsupported.ms" -o "$tmp/unsupported.aot" >"$tmp/unsupported.log" 2>&1; then
  echo "AOT unsupported-string case unexpectedly succeeded" >&2
  exit 1
fi
if ! grep -q "unsupported constant kind" "$tmp/unsupported.log"; then
  echo "AOT unsupported-string diagnostic missing" >&2
  cat "$tmp/unsupported.log" >&2
  exit 1
fi
if "$frontend" --aot "$root/aot/tests/programs/args9.ms" -o "$tmp/args9.aot" >"$tmp/args9.log" 2>&1; then
  echo "AOT nine-argument case unexpectedly succeeded" >&2
  exit 1
fi
if ! grep -q "at most 8 parameters" "$tmp/args9.log"; then
  echo "AOT nine-argument diagnostic missing" >&2
  cat "$tmp/args9.log" >&2
  exit 1
fi
echo "PASS aot/unsupported-diagnostics"
