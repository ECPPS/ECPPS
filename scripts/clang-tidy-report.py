#!/usr/bin/env python3
"""Run strict clang-tidy analysis using a configured CMake compilation database."""

from __future__ import annotations

import argparse
import concurrent.futures
import hashlib
import json
import os
import re
import shlex
import subprocess
import sys
import time
from pathlib import Path
from typing import NotRequired, TextIO, TypedDict


STANDALONE_INPUTS = {
    "testing/compiler/sources/playground.cpp": "compiler playground input",
    "testing/compiler/test_compiler.cpp": "standalone compiler smoke input",
    "testing/compiler/tests/integration/test_ast.cpp": "unregistered placeholder",
    "testing/compiler/tests/unit/parsing/test_tokenise.cpp": "unregistered legacy test",
    "testing/compiler/tests/unit/test_platform_identify.cpp": "unregistered legacy test",
    "testing/compiler/tests/unit/test_sbo_vector.cpp": "unregistered legacy test",
    "testing/compiler/tests/unit/test_tokenise.cpp": "unregistered legacy test",
}
SOURCE_SUFFIXES = {".cpp", ".cc", ".cxx", ".ixx", ".cppm", ".c++", ".C", ".c"}


class CompileCommand(TypedDict):
    directory: str
    file: str
    command: NotRequired[str]
    arguments: NotRequired[list[str]]
    output: NotRequired[str]


def split_command(command: str) -> list[str]:
    if os.name != "nt":
        return shlex.split(command)

    import ctypes
    from ctypes import wintypes

    shell = ctypes.WinDLL("shell32", use_last_error=True)
    split = shell.CommandLineToArgvW
    split.argtypes = [wintypes.LPCWSTR, ctypes.POINTER(ctypes.c_int)]
    split.restype = ctypes.POINTER(wintypes.LPWSTR)
    free = ctypes.WinDLL("kernel32").LocalFree
    free.argtypes = [ctypes.c_void_p]
    free.restype = ctypes.c_void_p
    count = ctypes.c_int()
    argv = split(command, ctypes.byref(count))
    if not argv:
        raise ctypes.WinError(ctypes.get_last_error())
    try:
        return argv[:count.value]
    finally:
        free(argv)


def command_arguments(entry: CompileCommand) -> list[str]:
    if "arguments" in entry:
        return entry["arguments"]
    if "command" in entry:
        return split_command(entry["command"])
    raise ValueError(f"Compilation database entry for {entry['file']} has neither arguments nor command.")


def textual_pch(arguments: list[str], directory: Path) -> list[str]:
    compiler = Path(arguments[0]).stem.lower()
    cl_mode = bool(re.fullmatch(r"cl|clang-cl(?:-\d+)?", compiler)) or "--driver-mode=cl" in arguments
    result: list[str] = []
    gnu_headers: list[tuple[int, str]] = []
    forced_headers: list[str] = []
    index = 0

    while index < len(arguments):
        arg = arguments[index]
        tail = arguments[index:]
        if arg.startswith("@") and arg.endswith(".modmap"):
            module_map = directory / arg[1:]
            if module_map.is_file():
                result.append(f"@{module_map}")
            index += 1
        elif tail[:3] == ["-Xclang", "-include-pch", "-Xclang"] and len(tail) >= 4:
            gnu_headers.append((len(result), tail[3]))
            index += 4
        elif arg == "-include-pch" and len(tail) >= 2:
            gnu_headers.append((len(result), tail[1]))
            index += 2
        elif cl_mode and arg.startswith(("/Yu", "-Yu", "/Fp", "-Fp")) and index:
            if arg in {"/Fp", "-Fp"} and len(tail) >= 2:
                index += 1
            index += 1
        else:
            if tail[:3] == ["-Xclang", "-include", "-Xclang"] and len(tail) >= 4:
                forced_headers.append(tail[3])
            elif arg == "-include" and len(tail) >= 2:
                forced_headers.append(tail[1])
            elif cl_mode and arg.startswith(("/FI", "-FI")):
                forced_headers.append(arg[3:] or (tail[1] if len(tail) >= 2 else ""))
            result.append(arg)
            index += 1

    def path(header: str) -> Path:
        return (directory / header).resolve()

    forced = {path(header) for header in forced_headers}
    for position, binary in reversed(gnu_headers):
        header = path(binary).with_suffix("")
        if header not in forced:
            if not header.is_file():
                raise ValueError(f"No textual header for PCH {binary}")
            result[position:position] = ["-include", str(header)]
    return result


def tracked_sources(root: Path) -> set[Path]:
    names = subprocess.check_output(["git", "ls-files", "-z"], cwd=root)
    return {
        (root / name).resolve() for name in os.fsdecode(names).split("\0")
        if Path(name).suffix in SOURCE_SUFFIXES
    }


def discover(
    root: Path, database: Path, configuration: str
) -> tuple[dict[Path, CompileCommand], list[str], set[Path], int]:
    entries: list[CompileCommand] = json.loads(database.read_text(encoding="utf-8"))
    tracked = tracked_sources(root)
    commands: dict[Path, CompileCommand] = {}
    priorities: dict[Path, bool] = {}
    skipped: set[str] = set()
    duplicates = 0

    for entry in entries:
        directory = Path(entry["directory"])
        source = (directory / entry["file"]).resolve()
        if source.suffix not in SOURCE_SUFFIXES:
            continue
        if "_deps" in source.parts or not (
            source.is_relative_to(root) or source.is_relative_to(database.parent)
        ):
            skipped.add(f"{source} (external dependency)")
            continue
        if source.name.startswith("cmake_pch.") and "CMakeFiles" in source.parts:
            skipped.add(f"{source} (CMake PCH creation input)")
            continue

        arguments = command_arguments(entry)
        config = next(
            (arg.split("=", 1)[1].strip('"') for arg in arguments
             if arg.startswith(("-DCMAKE_INTDIR=", "/DCMAKE_INTDIR="))),
            configuration,
        )
        if config != configuration:
            continue
        if not source.is_file():
            raise ValueError(f"CMake source does not exist: {source}. Generate it before linting.")

        output = entry.get("output")
        if output is None and "-o" in arguments:
            output = arguments[arguments.index("-o") + 1]
        if output is None:
            output = next((arg[3:] for arg in arguments if arg.startswith("/Fo")), "")
        is_test_target = bool(re.search(r"(?:^|[/\\])testing[/\\]", output))
        if source in commands:
            duplicates += 1
            if not priorities[source] or is_test_target:
                continue
        priorities[source] = is_test_target
        commands[source] = {
            "directory": entry["directory"], "file": str(source),
            "arguments": textual_pch(arguments, directory),
        }

    missing = tracked - commands.keys()
    platform = root / "compiler/platformlib/src"
    for active, inactive in (("Windows", "Linux"), ("Linux", "Windows")):
        alternate = platform / f"StackTrace{inactive}.cpp"
        if platform / f"StackTrace{active}.cpp" in commands and alternate in missing:
            missing.remove(alternate)
            skipped.add(f"{alternate.relative_to(root).as_posix()} ({inactive} only)")
    for source in sorted(missing):
        name = source.relative_to(root).as_posix()
        if name in STANDALONE_INPUTS:
            skipped.add(f"{name} (no CMake entry: {STANDALONE_INPUTS[name]})")
    return commands, sorted(skipped), {
        source for source in missing if source.relative_to(root).as_posix() not in STANDALONE_INPUTS
    }, duplicates


def available_memory() -> int | None:
    if os.name == "nt":
        import ctypes

        class MemoryStatus(ctypes.Structure):
            _fields_ = [
                ("length", ctypes.c_uint32), ("load", ctypes.c_uint32),
                ("total_physical", ctypes.c_uint64), ("available_physical", ctypes.c_uint64),
                ("total_page_file", ctypes.c_uint64), ("available_page_file", ctypes.c_uint64),
                ("total_virtual", ctypes.c_uint64), ("available_virtual", ctypes.c_uint64),
                ("available_extended_virtual", ctypes.c_uint64),
            ]

        status = MemoryStatus()
        status.length = ctypes.sizeof(status)
        if ctypes.windll.kernel32.GlobalMemoryStatusEx(ctypes.byref(status)):
            return status.available_physical
        return None

    memory = Path("/proc/meminfo")
    if not memory.is_file():
        return None
    available = next(
        (int(line.split()[1]) * 1024 for line in memory.read_text().splitlines() if line.startswith("MemAvailable:")),
        None,
    )
    limit = Path("/sys/fs/cgroup/memory.max")
    usage = limit.with_name("memory.current")
    if limit.is_file() and usage.is_file():
        value = limit.read_text().strip()
        if value != "max":
            remaining = max(0, int(value) - int(usage.read_text()))
            available = remaining if available is None else min(available, remaining)
    return available


def worker_count() -> int:
    if override := os.environ.get("CLANG_TIDY_JOBS"):
        workers = int(override)
        if workers < 1:
            raise ValueError("CLANG_TIDY_JOBS must be a positive integer.")
        return workers
    process_count = getattr(os, "process_cpu_count", os.cpu_count)()
    capacity = len(os.sched_getaffinity(0)) if hasattr(os, "sched_getaffinity") else process_count or 1
    quota = Path("/sys/fs/cgroup/cpu.max")
    if quota.is_file():
        limit, period = quota.read_text().split()
        if limit != "max":
            capacity = min(capacity, max(1, int(limit) // int(period)))
    memory = available_memory()
    if memory is not None:
        gib = 1024**3
        capacity = min(capacity, max(1, (memory - 2 * gib) // (3 * gib // 2)))
    return min(capacity, 6)


def analyse(source: Path, tidy_dir: Path, profile: Path | None) -> tuple[float, int, str]:
    command = [
        "clang-tidy", "-p", str(tidy_dir), str(source), "--warnings-as-errors=*",
        r"--exclude-header-filter=[/\\]_deps[/\\]",
    ]
    if profile is not None:
        profile_key = hashlib.sha256(os.fsencode(source)).hexdigest()[:16]
        command.extend(["--enable-check-profile", f"--store-check-profile={profile / profile_key}"])
    start = time.perf_counter()
    try:
        result = subprocess.run(command, capture_output=True, text=True, errors="replace", check=False)
        return time.perf_counter() - start, result.returncode, result.stdout + result.stderr
    except OSError as error:
        return time.perf_counter() - start, 1, str(error)


def run(args: argparse.Namespace, root: Path, report: TextIO) -> int:
    build = (root / args.build_dir).resolve()
    database = build / "compile_commands.json"
    version = subprocess.check_output(["clang-tidy", "--version"], text=True).strip()
    print(f"{version}\nBuild directory: {build}\nCompilation database: {database}", file=report)
    commands, skipped, missing, duplicates = discover(root, database, args.config)
    sources = sorted(commands)
    print(f"Configuration: {args.config}\nTranslation units discovered: {len(sources) + len(missing) + len(skipped)}",
          file=report)
    print(f"Additional compile commands for already represented files: {duplicates}", file=report)
    print(f"Missing compilation database entries requiring action: {len(missing)}", file=report)
    for source in sorted(missing):
        print(f"  {source}", file=report)
    print(f"Skipped files: {len(skipped)}", file=report)
    for reason in skipped:
        print(f"  {reason}", file=report)
    if not sources:
        raise ValueError("No project translation units found for the requested configuration.")

    jobs = min(worker_count(), len(sources))
    tidy_dir = build / "tidy"
    tidy_dir.mkdir(exist_ok=True)
    (tidy_dir / "compile_commands.json").write_text(json.dumps(list(commands.values())), encoding="utf-8")
    print(f"Analysis database: {tidy_dir / 'compile_commands.json'}\nWorkers: {jobs}", file=report)
    print(f"Analysing {len(sources)} translation units with {jobs} workers.", flush=True)
    profile = (root / args.profile_dir).resolve() if args.profile_dir else None
    if profile:
        profile.mkdir(parents=True, exist_ok=True)

    elapsed_sum = 0.0
    failed = 0
    with concurrent.futures.ThreadPoolExecutor(max_workers=jobs) as pool:
        futures = [pool.submit(analyse, source, tidy_dir, profile) for source in sources]
        for source, future in zip(sources, futures, strict=True):
            seconds, status, output = future.result()
            elapsed_sum += seconds
            failed += int(status != 0)
            kind = "test" if source.is_relative_to(root / "testing") else "production"
            if source.is_relative_to(build):
                kind = "generated"
            print(f"\nFile: {source} ({kind}, {seconds:.2f}s, exit {status})\n{output}", file=report)
            if status != 0:
                print(f"clang-tidy failed for {source} (exit {status}). See the diagnostics report.", file=sys.stderr)
            report.flush()

    summary = (
        f"Translation units analysed: {len(sources)}\nFailed invocations: {failed}\n"
        f"Missing required entries: {len(missing)}\n"
        f"Average invocation time: {elapsed_sum / len(sources):.2f}s"
    )
    print(summary, file=report)
    print(summary)
    return int(bool(failed or missing))


def main() -> int:
    parser = argparse.ArgumentParser(
        description=__doc__,
        epilog="PR, merge queue and manual runs use full analysis. Configure-only databases lack "
               "the header dependency data needed for safe incremental analysis. "
               "Set CLANG_TIDY_JOBS to override the automatic worker limit.",
    )
    parser.add_argument("report", type=Path, nargs="?", default=Path("clang-tidy-errors.txt"),
                        help="report path (default: clang-tidy-errors.txt)")
    parser.add_argument("--build-dir", type=Path, default=Path(os.environ.get(
        "CLANG_TIDY_BUILD_DIR", "out/build/Win64-Clang" if os.name == "nt" else "out/build/Linux-Clang"
    )))
    parser.add_argument("--config", default="Release", help="CMake configuration (default: Release)")
    parser.add_argument("--profile-dir", type=Path, help="write per-check timing profiles to this directory")
    args = parser.parse_args()
    root = Path(__file__).resolve().parents[1]
    report_path = root / args.report
    report_path.parent.mkdir(parents=True, exist_ok=True)
    start = time.perf_counter()
    with report_path.open("w", encoding="utf-8") as report:
        try:
            return run(args, root, report)
        except (OSError, ValueError, KeyError, subprocess.SubprocessError) as error:
            print(f"clang-tidy setup failed: {error}", file=report)
            print(f"clang-tidy setup failed: {error}", file=sys.stderr)
            return 1
        finally:
            elapsed = f"Total elapsed time: {time.perf_counter() - start:.2f}s"
            print(elapsed, file=report)
            print(elapsed)


if __name__ == "__main__":
    sys.exit(main())
