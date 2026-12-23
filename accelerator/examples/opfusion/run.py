"""Run the OpFusion IR regressions, optionally retaining each compiler snapshot."""

import argparse
import subprocess
import tempfile
from pathlib import Path


HERE = Path(__file__).resolve().parent
CASES = {
    "sin_relu": ("cir.sinf", "cir.if"),
    "affine_square": ("cir.mul", "cir.sub", "cir.mul"),
    "square_log1p": ("cir.mul", "cir.log1pf"),
}
PASSES = (
    ("OpFusion", "01_after_opfusion.csir"),
    ("SelectLaunchConfig", "02_after_select_launch_config.csir"),
    ("MapExecution", "03_after_map_execution.csir"),
    ("PlanStorage", "04_after_plan_storage.csir"),
    ("convert-csir-to-gir", "05_gir.gir"),
    ("convert-gir-to-mir", "06_mir.mir"),
)


def body(path, declaration):
    text = path.read_text()
    start = text.index("  " + declaration + " {\n")
    return text[start:text.index("\n  }", start)]


def generate(tools, out, name, expected_ops):
    out.mkdir(parents=True, exist_ok=True)
    symbol = "fused_" + name
    current = out / "00_initial.csir"
    subprocess.run([tools / "accel-dslc", HERE / (name + ".ms"), "-o", current], check=True)
    initial = current.read_text()
    assert "sir.fusion @" + symbol + " " in initial and "cir.graph @" + symbol + " " not in initial
    for transform, filename in PASSES:
        dest = out / filename
        subprocess.run([tools / "accel-opt", "--passes=" + transform,
                        "--input-kind=" + current.suffix[1:], "--emit=" + dest.suffix[1:],
                        current, "-o", dest], check=True)
        current = dest
        if transform == "OpFusion":
            graph = body(current, "cir.graph @" + symbol)
            offset = 0
            for op in expected_ops:
                offset = graph.index(op + " ", offset) + len(op)
            assert graph.count("cir.input ") == 1 and graph.count("cir.output ") == 1

    mir = body(current, f"mir.kernel @{symbol}_kernel source, @{symbol}")
    assert mir.count("mir.global_load_f32 ") == mir.count("mir.global_store_f32 ") == 1
    subprocess.run([tools / "accel-llc", "--emit=kernel", current,
                    "-o", out / "07_all_kernels.cpp"], check=True)
    musa = out / "07_musa.cpp"
    subprocess.run([tools / "accel-llc", "--emit=kernel-and-bridge", "--kernel", symbol,
                    current, "-o", musa], check=True)
    assert musa.read_text().count("<<<") == 1
    print(f"{name}: PASS", flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--tools", type=Path, required=True)
    parser.add_argument("--output", type=Path, help="retain IR under this directory")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as scratch:
        root = args.output or Path(scratch)
        for name, ops in CASES.items():
            generate(args.tools.resolve(), root / name, name, ops)


if __name__ == "__main__":
    main()
