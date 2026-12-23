"""Build each DSAE case once, check device IR, then compare GPU and CPU results."""

import os
from pathlib import Path
import re
import shutil
import subprocess
import tempfile


HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
BUILD = ROOT / "build/vm"
CASES = ("runtime_tile", "argument_compute", "nested_call", "identity_argument")


def run(*args, stdin=None):
    env = os.environ.copy()
    env.setdefault("MULANG_EXT_PATH", str(BUILD))
    result = subprocess.run(args, input=stdin, text=True, capture_output=True, env=env)
    if result.returncode:
        raise RuntimeError((result.stderr + result.stdout).strip())
    return result.stdout


def check_argument_graph(name, csir):
    # CPU reference loops are absent from CIR. Match the device dataflow
    # without assuming names for compiler-generated graphs or SSA values.
    value = r"(%[\w.]+)"
    for graph in re.findall(r"cir\.graph\s+@[^\s{]+\s*\{([^}]*)\}", csir):
        inputs = set(re.findall(value + r" = cir\.input\b", graph))
        outputs = set(re.findall(r"cir\.output " + value, graph))
        three = set(re.findall(value + r" = cir\.constant 3(?:\.0+)?\s+:", graph))
        adds = re.findall(value + r" = cir\.add " + value + ", " + value, graph)
        if name == "identity_argument":
            if any(result in outputs and ((a in inputs and b in three) or (b in inputs and a in three))
                   for result, a, b in adds):
                return
        else:
            sums = {result for result, a, b in adds if a != b and {a, b} <= inputs}
            muls = re.findall(value + r" = cir\.mul " + value + ", " + value, graph)
            if any(result in outputs and a == b and a in sums for result, a, b in muls):
                return
    expected = "square(x + y)" if name == "argument_compute" else "x + 3"
    raise RuntimeError(f"CSIR is missing the device calculation for {expected}")


def check_tile_schedule(source, csir, scratch):
    if "cir.div " in csir:
        raise RuntimeError("tiling was lowered to numeric division")
    # Compare with the same program calling add(x, y), so silently dropping
    # the tiler cannot pass merely because both programs compute the same sum.
    text = source.read_text()
    call = "val actual = add(x / T, y / T);"
    if text.count(call) != 1:
        raise RuntimeError("cannot construct the untiled control for runtime_tile")
    control = scratch / source.name
    control.write_text(text.replace(call, "val actual = add(x, y);"))
    shutil.copyfile(HERE / "dsae_test_utils.ms", scratch / "dsae_test_utils.ms")
    untiled = run(BUILD / "accelerator/accel-dslc", control)

    def schedule_ops(ir):
        return [line.strip() for line in ir.splitlines()
                if "sir." in line and "sir.schedule " not in line]

    if schedule_ops(csir) == schedule_ops(untiled):
        raise RuntimeError("runtime tiling produced the same SIR as add(x, y)")


def main():
    failures = 0
    with tempfile.TemporaryDirectory() as tmp:
        for name in CASES:
            source = HERE / f"{name}.ms"
            image = Path(tmp) / f"{name}.mlbc"
            try:
                csir = run(BUILD / "accelerator/accel-dslc", source)
                if name in ("argument_compute", "identity_argument"):
                    check_argument_graph(name, csir)
                if name == "runtime_tile":
                    check_tile_schedule(source, csir, Path(tmp))
                run(ROOT / "bin/mlc", "--write-bytecode", image, source)
                for t in ((1, 64, 128, 512) if name == "runtime_tile" else (None,)):
                    out = run(BUILD / "mulang-vm", image, stdin="" if t is None else f"{t}\n")
                    if "PASS" not in out.splitlines():
                        raise RuntimeError(f"missing PASS for tile={t}: {out.strip()}")
                print(f"PASS  {name}", flush=True)
            except (OSError, RuntimeError) as err:
                failures += 1
                print(f"FAIL  {name}: {err}", flush=True)
    return 1 if failures else 0


if __name__ == "__main__":
    raise SystemExit(main())
