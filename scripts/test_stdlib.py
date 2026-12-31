#!/usr/bin/env python3

import argparse
import os
import shlex
import subprocess
import sys
import tempfile
from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]


def run(*command: str | Path) -> None:
    print("+", shlex.join(map(str, command)), flush=True)
    subprocess.run(command, check=True, timeout=30)


def main() -> int:
    parser = argparse.ArgumentParser(description="Run CMake-registered standard library tests.")
    compiler = parser.add_mutually_exclusive_group(required=True)
    compiler.add_argument("--clang", type=Path, metavar="PATH")
    compiler.add_argument("--ecpps", type=Path, metavar="PATH")
    parser.add_argument("source", type=Path, nargs="?", help="Select a registered test source")
    args = parser.parse_args()

    preset = "Win64-MSVC" if os.name == "nt" else "Linux-Clang"
    subprocess.run(["cmake", "--preset", preset, "-DECPPS_BUILD_TESTING=ON"], cwd=ROOT, check=True)
    manifest = ROOT / "out" / "build" / preset / "testing" / "stdlib" / "tests.txt"
    tests: list[tuple[str, Path]] = []
    for line in manifest.read_text(encoding="utf-8").splitlines():
        kind, name = line.split(" ", 1)
        source = ROOT / "testing" / "stdlib" / name
        if not args.source or source.resolve() == args.source.resolve():
            tests.append((kind, source))
    if not tests:
        parser.error(f"Unregistered test: {args.source}" if args.source else "CMake registered no standard library tests")

    failures = 0
    for kind, source in tests:
        print(f"[{kind}] {source}", flush=True)
        try:
            run_test(args, kind, source)
        except (OSError, subprocess.SubprocessError) as error:
            print(f"{source}: {error}", file=sys.stderr)
            failures += 1
    print(f"Tests run: {len(tests)}, failures: {failures}")
    return int(failures != 0)


def run_test(args: argparse.Namespace, kind: str, source: Path) -> None:
    include = ROOT / "stdlib" / "include"
    with tempfile.TemporaryDirectory() as directory:
        image = Path(directory) / ("test.exe" if os.name == "nt" else "test")
        obj = image.with_suffix(".o")
        if args.clang:
            flags: list[str | Path] = ["-std=c++23", "-nostdinc++", "-I", include]
            if kind == "STATIC":
                run(args.clang.absolute(), *flags, "-c", source, "-o", obj)
                return
            run(args.clang.absolute(), *flags, source, "-o", image)
        else:
            output = image if os.name == "nt" else obj
            run(args.ecpps.absolute(), f"/I:{include}", f"/out:{output}", source)
            if kind == "STATIC":
                return
            if output != image:
                run("clang++", output, "-o", image)
        run(image)


if __name__ == "__main__":
    try:
        sys.exit(main())
    except (OSError, subprocess.SubprocessError) as error:
        print(error, file=sys.stderr)
        sys.exit(1)
