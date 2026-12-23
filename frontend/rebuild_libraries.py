#!/usr/bin/env python3
"""Rebuild every current C++ standard-library module and the aggregate library.

Does not execute bootstrap compilers, applications or native extensions.
Output publication happens only after all independent builds and aggregate
module-IR linking succeed. Frozen fixtures and unrelated build trees are left
untouched; the compiler's versioned automatic cache invalidates old entries.
"""
import argparse
from concurrent.futures import ThreadPoolExecutor
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import tempfile


def main():
    root = Path(__file__).resolve().parents[1]
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--frontend", type=Path,
                        default=root / "build/vm/frontend/mulang-frontend")
    parser.add_argument("--output", type=Path, default=root / "build/vm/libraries")
    parser.add_argument("--jobs", type=int, default=2)
    parser.add_argument("--refresh-cache", action="store_true",
                        help="remove obsolete C++ library cache entries and warm all modules")
    parser.add_argument("--cache-dir", type=Path, default=root / "build/cache/cpp")
    args = parser.parse_args()
    if args.jobs < 1:
        parser.error("--jobs must be positive")
    compiler = args.frontend.resolve()
    stdlib = root / "stdlib"
    modules = []
    for source in sorted(stdlib.rglob("*.ms")):
        match = re.search(r"^\s*module\s+([\w.]+)\s*;", source.read_text(), re.M)
        if not match:
            raise RuntimeError(f"No module declaration: {source}")
        modules.append((match.group(1), source))
    if len({name for name, _ in modules}) != len(modules):
        raise RuntimeError("Duplicate standard-library module names")
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=True)
    # Always use a new staging directory; old artifacts are never accepted as
    # successful build results or used as inputs to the new aggregate image.
    with tempfile.TemporaryDirectory(prefix=".rebuild-", dir=output) as directory:
        staging = Path(directory)

        def build(entry):
            name, source = entry
            target = staging / "modules" / (name.replace(".", "/") + ".mlgb")
            target.parent.mkdir(parents=True, exist_ok=True)
            command = [str(compiler), "--build-library", str(target), name,
                       "--root", str(stdlib)]
            result = subprocess.run(command, capture_output=True, text=True, timeout=180)
            if result.returncode:
                raise RuntimeError(f"{name}: {result.stdout}{result.stderr}")
            return {"module": name, "source": str(source.relative_to(root)),
                    "source_sha256": hashlib.sha256(source.read_bytes()).hexdigest(),
                    "artifact": str(target.relative_to(staging)),
                    "sha256": hashlib.sha256(target.read_bytes()).hexdigest()}

        with ThreadPoolExecutor(max_workers=args.jobs) as pool:
            records = list(pool.map(build, modules))
        print(f"Built {len(records)} independent modules", flush=True)
        imports = staging / "all.ms"
        imports.write_text("".join(f"import {name};\n" for name, _ in modules))
        aggregate = staging / "stdlib.mlgb"
        command = [str(compiler), "--build-library", str(aggregate), str(imports),
                   "--root", str(stdlib)]
        for record in records:
            command += ["--library", str(staging / record["artifact"])]
        linked = subprocess.run(command, capture_output=True, text=True, timeout=300)
        if linked.returncode:
            raise RuntimeError(f"Aggregate module-IR link: {linked.stdout}{linked.stderr}")
        # Check the artifact itself, not just the compiler process status.
        verified = subprocess.run([str(compiler), "--inspect-library", str(aggregate)],
                                  capture_output=True, text=True, timeout=180)
        if verified.returncode:
            raise RuntimeError(f"Aggregate validation: {verified.stdout}{verified.stderr}")
        manifest = {"compiler": str(compiler),
                    "compiler_sha256": hashlib.sha256(compiler.read_bytes()).hexdigest(),
                    "library_format": "v2-module-ir",
                    "cache_format": "v7-module-ir", "modules": records,
                    "aggregate": {"artifact": "stdlib.mlgb",
                                  "sha256": hashlib.sha256(aggregate.read_bytes()).hexdigest()}}
        for record in records:
            destination = output / record["artifact"]
            destination.parent.mkdir(parents=True, exist_ok=True)
            (staging / record["artifact"]).replace(destination)
        aggregate.replace(output / "stdlib.mlgb")
        (staging / "manifest.json").write_text(json.dumps(manifest, indent=2) + "\n")
        (staging / "manifest.json").replace(output / "manifest.json")
    print(f"Published {len(records)} modules and stdlib.mlgb to {output}", flush=True)
    if args.refresh_cache:
        cache = args.cache_dir.resolve()
        cache.mkdir(parents=True, exist_ok=True)
        removed = 0
        for artifact in cache.glob("*.mlgb"):
            if b"mulang-cpp-library-v1" in artifact.read_bytes():
                artifact.unlink()
                removed += 1
        environment = dict(os.environ, MULANG_CACHE_DIR=str(cache), MULANG_NO_CACHE="0")
        with tempfile.TemporaryDirectory(prefix="mulang-warm-cache-") as directory:
            for name, _ in modules:
                consumer = Path(directory) / "consumer.ms"
                consumer.write_text(f"import {name};\n")
                warmed = subprocess.run(
                    [str(compiler), "--check", str(consumer), "--root", str(stdlib)],
                    stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, text=True,
                    env=environment, timeout=180)
                if warmed.returncode:
                    raise RuntimeError(f"Warm cache {name}: {warmed.stdout}{warmed.stderr}")
        print(f"Removed {removed} obsolete C++ cache libraries; warmed {len(modules)} module closures", flush=True)
        manifest["cache"] = {"directory": str(cache), "obsolete_removed": removed,
                             "module_closures_warmed": len(modules)}
        (output / "manifest.json").write_text(json.dumps(manifest, indent=2) + "\n")


if __name__ == "__main__":
    main()
