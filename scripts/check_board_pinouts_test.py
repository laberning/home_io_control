#!/usr/bin/env python3
"""Self-tests for the status display part of scripts/check-board-pinouts.py.

Stdlib `assert`-style, no pytest -- mirrors scripts/check_include_graph_test.py. Each case copies the real
display packages and one real starter into a tmpdir, damages the copy and runs ``check_display_sections()``.

Run via `python3 scripts/check_board_pinouts_test.py`; wired into `make board-pinout-sync`.
Exits non-zero if any case fails.
"""

from __future__ import annotations

import importlib.util
import shutil
import sys
import tempfile
from pathlib import Path

SCRIPTS = Path(__file__).resolve().parent

_spec = importlib.util.spec_from_file_location("check_board_pinouts", SCRIPTS / "check-board-pinouts.py")
cbp = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(cbp)

STARTER = "heltec-v3.yaml"
PACKAGE = cbp.DISPLAY_STARTERS[STARTER]

_failures: list[str] = []


def check(cond: bool, msg: str) -> None:
    if not cond:
        _failures.append(msg)


def run(edit_starter=None, edit_package=None, edit_shared=None) -> list[str]:
    """Copy the real files into a tmpdir, apply the edits (str -> str) and check the one starter."""
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        boards, examples = root / "boards", root / "examples"
        boards.mkdir()
        examples.mkdir()
        sources = [
            (cbp.EXAMPLES_DIR / STARTER, examples / STARTER, edit_starter),
            (cbp.BOARDS_DIR / f"{PACKAGE}.yaml", boards / f"{PACKAGE}.yaml", edit_package),
            (cbp.DISPLAY_SHARED, root / "display-status.yaml", edit_shared),
        ]
        for src, dst, edit in sources:
            text = src.read_text()
            dst.write_text(edit(text) if edit else text)
        original = cbp.DISPLAY_STARTERS
        cbp.DISPLAY_STARTERS = {STARTER: PACKAGE}
        try:
            return cbp.check_display_sections(boards, examples, root / "display-status.yaml")
        finally:
            cbp.DISPLAY_STARTERS = original


def replaced(old: str, new: str):
    def edit(text: str) -> str:
        assert old in text, f"test setup: {old!r} not in the file"
        return text.replace(old, new, 1)

    return edit


def main() -> int:
    check(run() == [], "the shipped starter and packages must agree")

    # Every starter with a display section is checked, V4.2 included; a pin edit in its package fails there too.
    global STARTER, PACKAGE
    for starter, package in cbp.DISPLAY_STARTERS.items():
        STARTER, PACKAGE = starter, package
        check(run() == [], f"{starter}: the shipped starter and its display package must agree")
        errors = run(edit_package=replaced("sda: ", "sda: 1"))
        check(any("i2c" in e for e in errors), f"{starter}: a differing display pin must fail, got {errors}")
    STARTER = "heltec-v3.yaml"
    PACKAGE = cbp.DISPLAY_STARTERS[STARTER]

    errors = run(edit_package=replaced("sda: 17", "sda: 41"))
    check(any("i2c" in e and "sda" in e for e in errors), f"a differing display pin must fail, got {errors}")

    errors = run(edit_package=replaced("number: 36", "number: 35"))
    check(any("power_supply" in e for e in errors), f"a differing supply pin must fail, got {errors}")

    errors = run(edit_starter=replaced('id(display_font_title), "Home IO Control");', 'id(display_font_title), "Home IO");'))
    check(any("display" in e and "lambda" in e for e in errors), f"a differing row must fail, got {errors}")

    errors = run(edit_shared=replaced("delay: 5min", "delay: 5s"))
    check(any("script" in e for e in errors), f"a differing timeout must fail, got {errors}")

    errors = run(edit_starter=replaced("\n" + cbp.DISPLAY_END, "\noutput:\n  - platform: gpio\n    id: extra\n    pin: 2\n" + cbp.DISPLAY_END))
    check(any("'output:'" in e for e in errors), f"a key the packages lack must fail, got {errors}")

    errors = run(edit_starter=replaced(cbp.DISPLAY_BEGIN, "# begin"))
    check(any(cbp.DISPLAY_BEGIN in e for e in errors), f"a missing begin marker must fail, got {errors}")

    errors = run(edit_starter=lambda text: text + "\nlogger:\n  level: INFO\n")
    check(any("end of the file" in e for e in errors), f"text after the end marker must fail, got {errors}")

    errors = run(edit_starter=replaced(cbp.DISPLAY_DOCS_ANCHOR, "docs/hardware.md"))
    check(any("links" in e or "link" in e for e in errors), f"a missing docs link must fail, got {errors}")

    if _failures:
        for failure in _failures:
            print(f"FAIL: {failure}", file=sys.stderr)
        return 1
    print("check_board_pinouts_test: ok")
    return 0


if __name__ == "__main__":
    sys.exit(main())
