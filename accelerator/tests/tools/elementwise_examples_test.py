"""Run the v1 elementwise DSL through accel-dslc -> accel-opt -> accel-llc.

This test deliberately stops before `mcc` and GPU launch: those are exercised
separately by the integration runner on a machine with the MUSA SDK.
"""

from pathlib import Path
import subprocess
import sys
import tempfile


def run(*args, input_text=None):
    return subprocess.run(
        [str(arg) for arg in args],
        input=input_text,
        text=True,
        capture_output=True,
        timeout=90,
        check=True,
    )


def check_division(dslc, directory):
    source = directory / "tile_division.ms"
    template = """module tile_division;
from std.tensor import F32;
@target=musa
def test(x : gtensor[F32, global, [_] : [1]]) : Tensor[F32, _] {
    val out = g.zeros_like(x);
    val T = 19;
    val width = 16 * 2;
    val xt = x / TILE;
    val ot = out / 32;
    ot[:] = xt / 2.0;
    return out;
}
"""
    for tile in ("32", "width", "g.layout([width] : [1])"):
        source.write_text(template.replace("TILE", tile))
        csir = run(dslc, source).stdout
        assert "sir.split %i {size = 32}" in csir, csir
        assert csir.count("cir.div ") == 1 and "cir.constant 2.0 " in csir, csir

    for tile, diagnostic in [
        ("0", "positive compile-time integer"),
        ("g.size(x)", "positive compile-time integer"),
        ("g.layout([32] : [2])", "tiler requires g.layout"),
        ("16", "same tile size"),
    ]:
        source.write_text(template.replace("TILE", tile))
        result = subprocess.run([dslc, source], capture_output=True, text=True)
        assert result.returncode and diagnostic in result.stderr, (tile, result.stderr)


def main(argv):
    if len(argv) < 6:
        print("usage: elementwise_examples_test.py DSLc OPT LLC FILE.ms...", file=sys.stderr)
        return 2

    dslc, opt, llc = Path(argv[0]), Path(argv[1]), Path(argv[2])
    files = [Path(path) for path in argv[3:]]

    with tempfile.TemporaryDirectory() as scratch:
        check_division(dslc, Path(scratch))

    for source in files:
        csir = run(dslc, source).stdout
        assert "module {" in csir and "cir.graph @" in csir, source
        assert "sir.schedule @" in csir, source
        assert "%i = sir.axis" in csir, source
        assert "%inner, %tile = sir.split" in csir, source
        assert "%base = sir.layout" in csir, source
        assert "%tiled = sir.tile_layout" in csir, source
        assert "%xt = sir.view" in csir, source
        assert "sir.cache_read" in csir, source
        assert "sir.writeback" in csir, source

        implicit_launch = source.name in {
            "vector_arithmetic.ms",
            "vector_exp_log.ms",
            "vector_rounding.ms",
        }
        if implicit_launch:
            assert "sir.launch_config" not in csir, source
        else:
            assert "sir.launch_config" in csir, source

        selected = run(
            opt,
            "--input-kind=csir",
            "--passes=SelectLaunchConfig",
            "--emit=csir",
            "-",
            input_text=csir,
        ).stdout
        assert "%launch = sir.launch" in selected, source

        mir = run(
            opt,
            "--input-kind=csir",
            "--passes=OpFusion,SelectLaunchConfig,MapExecution,PlanStorage,"
            "convert-csir-to-gir,convert-gir-to-mir",
            "--emit=mir",
            "-",
            input_text=csir,
        ).stdout
        assert "mir.kernel @" in mir, source
        assert "mir.float_" in mir or "mir.index.less_than" in mir or "mir.return" in mir, source

        musa = run(llc, "--emit=kernel-and-bridge", "-", input_text=mir).stdout
        assert "__global__ void " in musa, source
        assert (
            "mulang_device_launch(" in musa
            or "mulang_device_launch_" in musa
        ), source

    print(f"ran accelerator toolchain for {len(files)} elementwise examples")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
