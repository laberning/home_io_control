#!/usr/bin/env python3
"""Self-tests for the host test binary's link stamp in the Makefile.

Make relinks a binary only when an object is newer than it, so a test file that is deleted or renamed
leaves the old binary, with the removed tests in it, in place. The Makefile therefore makes the binary
depend on a stamp holding its object list. These cases run the real Makefile with a fake `g++` that only
records its calls and creates the output file, in a throwaway HOST_VARIANT tree, so they take a moment
and need no compiler.

Run via `python3 scripts/makefile_link_stamp_test.py`; wired into `make lint`. Exits non-zero if any case
fails. `MAKEFILE_UNDER_TEST` names another Makefile (to check that the cases fail on an older one).
"""

from __future__ import annotations

import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
MAKEFILE = os.environ.get("MAKEFILE_UNDER_TEST", "Makefile")
VARIANT = f"link_stamp_test_{os.getpid()}"
BINARY = f"build/host/{VARIANT}/test_home_io_control"

# Three real, small sources; the fake g++ never reads them, make only needs them to exist.
SOURCES = ["tests/stubs/stubs.cpp", "tests/support/test_isolation.cpp", "tests/support/fake_coprocessor.cpp"]

# Records "<compile|link> <output>" per call and creates the output, like a compiler would.
FAKE_GPP = """#!/bin/sh
out=
prev=
for arg in "$@"; do
  [ "$prev" = "-o" ] && out="$arg"
  prev="$arg"
done
case " $* " in *" -c "*) kind=compile ;; *) kind=link ;; esac
echo "$kind $out" >> "$FAKE_GPP_LOG"
mkdir -p "$(dirname "$out")"
: > "$out"
"""

_failures: list[str] = []


def check(cond: bool, msg: str) -> None:
    if not cond:
        _failures.append(msg)


class Build:
    """Runs the Makefile for real, with the fake g++, in one variant tree."""

    def __init__(self, tmp: Path) -> None:
        fake = tmp / "bin" / "g++"
        fake.parent.mkdir()
        fake.write_text(FAKE_GPP)
        fake.chmod(0o755)
        self.log = tmp / "calls.log"
        # The calling make's flags and variables (`make -B lint`, `make lint HOST_EXTRA_FLAGS=...`) reach a child make
        # through these; dropped, so the cases see the Makefile alone.
        make_vars = ("MAKEFLAGS", "MFLAGS", "MAKELEVEL", "MAKEOVERRIDES")
        inherited = {k: v for k, v in os.environ.items() if k not in make_vars}
        self.env = {**inherited, "PATH": f"{fake.parent}:{os.environ['PATH']}", "FAKE_GPP_LOG": str(self.log)}

    def run(self, sources: list[str], *variables: str) -> list[tuple[str, str]]:
        self.log.write_text("")
        command = ["make", "-f", MAKEFILE, BINARY, f"HOST_VARIANT={VARIANT}", f"HOST_SRCS={' '.join(sources)}", *variables]
        result = subprocess.run(command, cwd=ROOT, env=self.env, capture_output=True, text=True, check=False)
        if result.returncode != 0:
            raise SystemExit(f"make failed:\n{result.stderr}")
        return [tuple(line.split(" ", 1)) for line in self.log.read_text().splitlines()]  # type: ignore[misc]


def links(calls: list[tuple[str, str]]) -> list[str]:
    return [out for kind, out in calls if kind == "link"]


def compiles(calls: list[tuple[str, str]]) -> list[str]:
    return [out for kind, out in calls if kind == "compile"]


def test_a_deleted_test_file_relinks_without_compiling(build: Build) -> None:
    build.run(SOURCES)
    calls = build.run(SOURCES[:-1])
    check(links(calls) == [BINARY], f"deleted file: expected one link of {BINARY}, got {calls}")
    check(compiles(calls) == [], f"deleted file: expected no compile, got {calls}")


def test_an_added_test_file_is_compiled_and_linked(build: Build) -> None:
    build.run(SOURCES[:-1])
    calls = build.run(SOURCES)
    check(len(compiles(calls)) == 1, f"added file: expected one compile, got {calls}")
    check(links(calls) == [BINARY], f"added file: expected one link, got {calls}")


def test_nothing_is_rebuilt_when_nothing_changed(build: Build) -> None:
    build.run(SOURCES)
    calls = build.run(SOURCES)
    check(calls == [], f"unchanged tree: expected no calls, got {calls}")


def test_changed_compile_flags_rebuild_every_object(build: Build) -> None:
    first = build.run(SOURCES)
    calls = build.run(SOURCES, "HOST_EXTRA_FLAGS=-DSOME_FLAG=1")
    check(sorted(compiles(calls)) == sorted(compiles(first)), f"changed flags: expected every object rebuilt, got {calls}")
    check(len(links(calls)) == 1, f"changed flags: expected one link, got {calls}")


def main() -> int:
    tmp = Path(tempfile.mkdtemp(prefix="hioc-make-"))
    try:
        for case in (
            test_a_deleted_test_file_relinks_without_compiling,
            test_an_added_test_file_is_compiled_and_linked,
            test_nothing_is_rebuilt_when_nothing_changed,
            test_changed_compile_flags_rebuild_every_object,
        ):
            shutil.rmtree(ROOT / "build" / "host" / VARIANT, ignore_errors=True)
            case_tmp = Path(tempfile.mkdtemp(dir=tmp))
            case(Build(case_tmp))
    finally:
        shutil.rmtree(ROOT / "build" / "host" / VARIANT, ignore_errors=True)
        shutil.rmtree(tmp, ignore_errors=True)
    for failure in _failures:
        print(f"FAIL: {failure}", file=sys.stderr)
    if not _failures:
        print("makefile_link_stamp_test: all cases passed")
    return 1 if _failures else 0


if __name__ == "__main__":
    sys.exit(main())
