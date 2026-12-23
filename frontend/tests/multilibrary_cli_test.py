#!/usr/bin/env python3
"""Repeated --library, source-free linking and shared initialization on the VM."""
from pathlib import Path
import subprocess
import sys
import tempfile

compiler = Path(sys.argv[1]).resolve()

def invoke(*args):
    result = subprocess.run([str(compiler), *map(str, args)], text=True,
                            capture_output=True, timeout=60)
    if result.returncode:
        raise AssertionError(f"{args}: {result.stdout}{result.stderr}")
    return result.stdout

with tempfile.TemporaryDirectory(prefix="mulang-multilib-cli-") as directory:
    root = Path(directory)
    source = root / "sources"
    source.mkdir()
    (source / "shared.ms").write_text(
        "module shared; print(10); export var state:Int=0; "
        "export def bump():Int { state=state+1; return state; }")
    for name in ("left", "right"):
        (source / f"{name}.ms").write_text(
            f"module {name}; import shared as s; "
            "export def value():Int { return s.bump(); }")
        invoke("--build-library", root / f"{name}.mlgb", name, "--root", source)
    source.rename(root / "unavailable")
    consumer = root / "consumer.ms"
    consumer.write_text("import left as l; import right as r; print(l.value()); print(r.value());")
    libraries = ("--library", root / "left.mlgb", "--library", root / "right.mlgb")
    assert invoke(*libraries, "--no-cache", consumer) == "10\n1\n2\n"
    assert invoke(*libraries, "--library", root / "left.mlgb", consumer) == "10\n1\n2\n"
    # Generate another reusable artifact from already-compiled dependencies.
    merged = root / "merged.mlgb"
    invoke("--build-library", merged, consumer, *libraries)
    invoke("--inspect-library", merged)
    assert invoke("--library", merged, consumer) == "10\n1\n2\n"
    assert invoke("--library", merged, "--library", root / "left.mlgb", consumer) == "10\n1\n2\n"
