#!/usr/bin/env python3
"""Symbol-level layering check: no object below the device layer uses a symbol that a device object defines.

The include rules of scripts/check-include-graph.py (R3, R4, R6, R7) see ``#include`` lines. A wire ``.cpp`` that
declares a device function by hand and calls it links without any include, so those rules cannot see it. This check
reads the symbol tables of the built objects instead (ADR 0158).

The layers below the device knowledge are the wire protocol (``proto_*``), the radio drivers (``radio_*``) and the
frame-log and redaction helpers (``log_frame``, ``redaction``). The device layer is ``device_*``. The check fails when
an object of the first group has an undefined symbol that an object of the second group defines, and names the symbol
and both files.

What counts, so that the check does not fail a clean build:

- Only symbols with external linkage that the device object defines strongly count (``nm`` types T, D, B, R, G, S):
  out-of-line functions and non-inline variables of a ``device_*.cpp``. Inline functions, templates and inline
  variables are weak (or unique) symbols: every object that uses one through its header carries its own copy, and an
  extern template can leave a library member undefined in one object and weakly defined in another, so a weak
  definition is not judged. Local symbols (``static``, an anonymous namespace, a non-inline namespace-scope
  ``constexpr``) are not linkable and are no symbol of the check.
- A symbol that another wire object defines is not a device dependency, whoever else defines it too.
- Symbols from the compiler runtime and the libraries are defined by no device object and never match.

What it cannot see: a device template or inline variable declared by hand in a wire file and resolved against a
device object's weak copy, and code of a header-only file (``log_frame.h``, ``redaction.h`` and the header-only
``proto_*`` files have no object; their code is compiled into the objects that include them, which the include rules
govern).

An object counts only when its source file still exists in the component directory: the object directory of an
incremental build keeps the objects of files that were renamed or removed, and a stale object must not be judged. The
other way round, every wire and device source file must have its object; a missing one is an error, so a partial or
foreign build tree cannot pass with fewer objects.

``nm`` is required; a missing ``nm`` is an error, not a skip. Run it with the object directory of the default host
build: ``make wire-symbol-check`` (it ends ``make unit-test``). Its logic is tested by scripts/check_wire_symbols_test.py,
which ``make include-graph`` runs.
"""

from __future__ import annotations

import shutil
import subprocess
import sys
from pathlib import Path
from typing import NamedTuple

REPO_ROOT = Path(__file__).resolve().parent.parent
COMPONENT_DIR = REPO_ROOT / "components" / "home_io_control"

# Object stems of the layers below the device knowledge, and of the device knowledge itself.
WIRE_PREFIXES = ("proto_", "radio_")
WIRE_STEMS = ("log_frame", "redaction")
DEVICE_PREFIX = "device_"

# nm types of a strongly defined symbol with external linkage: text, initialised data, bss, read-only data, and the
# small-data variants. Weak (W, V), local (lowercase), indirect (i, u) and undefined (U) are not definitions.
STRONG_DEFINITION_TYPES = frozenset("TDBRGS")
UNDEFINED_TYPE = "U"


class Symbols(NamedTuple):
    """The external symbols of one object file."""

    undefined: frozenset[str]
    defined: frozenset[str]  # strong definitions only


class Violation(NamedTuple):
    """A wire object that uses a symbol a device object defines."""

    symbol: str
    wire_object: str
    device_object: str


def parse_nm(text: str) -> Symbols:
    """Parse the output of ``nm -P -g`` (POSIX format: ``name type [value size]``) of one object."""
    undefined: set[str] = set()
    defined: set[str] = set()
    for line in text.splitlines():
        fields = line.split()
        if len(fields) < 2:
            continue
        name, kind = fields[0], fields[1]
        if kind == UNDEFINED_TYPE:
            undefined.add(name)
        elif kind in STRONG_DEFINITION_TYPES:
            defined.add(name)
    return Symbols(frozenset(undefined), frozenset(defined))


def find_violations(wire: dict[str, Symbols], device: dict[str, Symbols]) -> list[Violation]:
    """Every (symbol, wire object, device object) where the wire object needs a symbol a device object defines.

    Both arguments map an object's file name to its symbols. A symbol that any wire object defines is skipped.
    """
    defined_by_wire = frozenset().union(*(symbols.defined for symbols in wire.values()))
    definer: dict[str, str] = {}
    for name in sorted(device):
        for symbol in device[name].defined:
            definer.setdefault(symbol, name)
    violations = [
        Violation(symbol, wire_name, definer[symbol])
        for wire_name, symbols in sorted(wire.items())
        for symbol in sorted(symbols.undefined)
        if symbol in definer and symbol not in defined_by_wire
    ]
    return violations


def layer_of(stem: str) -> str | None:
    """``"wire"`` for an object stem below the device layer, ``"device"`` for device knowledge, else None."""
    if stem.startswith(DEVICE_PREFIX):
        return "device"
    if stem.startswith(WIRE_PREFIXES) or stem in WIRE_STEMS:
        return "wire"
    return None


def read_symbols(nm: str, obj: Path) -> Symbols:
    """Run ``nm`` on one object and parse its external symbols."""
    result = subprocess.run([nm, "-P", "-g", str(obj)], capture_output=True, text=True, check=False)
    if result.returncode != 0:
        raise RuntimeError(f"nm failed on {obj}: {result.stderr.strip()}")
    return parse_nm(result.stdout)


def missing_objects(object_dir: Path, source_dir: Path) -> list[str]:
    """The wire and device source files in ``source_dir`` that have no object in ``object_dir``."""
    return [
        source.name
        for source in sorted(source_dir.glob("*.cpp"))
        if layer_of(source.stem) is not None and not (object_dir / f"{source.stem}.o").exists()
    ]


def collect(object_dir: Path, source_dir: Path, nm: str) -> tuple[dict[str, Symbols], dict[str, Symbols], list[str]]:
    """The symbols of the wire and device objects in ``object_dir`` whose source file still exists, plus the stale ones."""
    wire: dict[str, Symbols] = {}
    device: dict[str, Symbols] = {}
    stale: list[str] = []
    for obj in sorted(object_dir.glob("*.o")):
        layer = layer_of(obj.stem)
        if layer is None:
            continue
        if not (source_dir / f"{obj.stem}.cpp").exists():
            stale.append(obj.name)
            continue
        (wire if layer == "wire" else device)[obj.name] = read_symbols(nm, obj)
    return wire, device, stale


def main(argv: list[str]) -> int:
    if len(argv) != 2:
        print("usage: check-wire-symbols.py <object directory of the default host build>", file=sys.stderr)
        return 2
    nm = shutil.which("nm")
    if nm is None:
        print(
            "check-wire-symbols: `nm` not found on PATH. It comes with binutils, which the host compiler needs too; "
            "install it (apt install binutils) rather than skip this check.",
            file=sys.stderr,
        )
        return 2
    object_dir = Path(argv[1])
    if not object_dir.is_dir():
        print(f"check-wire-symbols: {object_dir} is not a directory; run `make unit-test` first.", file=sys.stderr)
        return 2
    missing = missing_objects(object_dir, COMPONENT_DIR)
    if missing:
        print(
            f"check-wire-symbols: no object in {object_dir} for {', '.join(missing)}; run `make unit-test` first.",
            file=sys.stderr,
        )
        return 2
    wire, device, stale = collect(object_dir, COMPONENT_DIR, nm)
    if not wire or not device:
        print(f"check-wire-symbols: no wire or no device objects in {object_dir}; nothing was checked.", file=sys.stderr)
        return 2
    violations = find_violations(wire, device)
    for violation in violations:
        print(
            f"check-wire-symbols: {violation.wire_object} uses `{violation.symbol}`, "
            f"which {violation.device_object} defines (ADR 0158: the wire layers know nothing of devices)",
            file=sys.stderr,
        )
    if violations:
        return 1
    note = f", {len(stale)} stale object(s) ignored" if stale else ""
    print(f"check-wire-symbols: OK ({len(wire)} wire objects, {len(device)} device objects{note})")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
