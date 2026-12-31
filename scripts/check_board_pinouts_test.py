#!/usr/bin/env python3
"""Self-tests for the starter parts of scripts/check-board-pinouts.py: the radio pins and the status display.

Stdlib `assert`-style, no pytest -- mirrors scripts/check_include_graph_test.py. Each case copies real starters
(and, for the display, its packages) into a tmpdir, damages the copy and runs ``check_starters()`` or
``check_display_sections()``.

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


def run(edit_starter=None, edit_package=None, edit_shared=None, edit_oled=None) -> list[str]:
    """Copy the real files into a tmpdir, apply the edits (str -> str) and check the one starter."""
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        boards, examples = root / "boards", root / "examples"
        boards.mkdir()
        examples.mkdir()
        sources = [
            (cbp.EXAMPLES_DIR / STARTER, examples / STARTER, edit_starter),
            (cbp.BOARDS_DIR / f"{PACKAGE}.yaml", boards / f"{PACKAGE}.yaml", edit_package),
            (cbp.CONFIG_DIR / cbp.DISPLAY_SHARED, root / cbp.DISPLAY_SHARED, edit_shared),
            (cbp.CONFIG_DIR / cbp.DISPLAY_SHARED_OLED, root / cbp.DISPLAY_SHARED_OLED, edit_oled),
        ]
        for src, dst, edit in sources:
            text = src.read_text()
            dst.write_text(edit(text) if edit else text)
        original = cbp.DISPLAY_STARTERS
        cbp.DISPLAY_STARTERS = {STARTER: PACKAGE}
        try:
            return cbp.check_display_sections(boards, examples, root)
        finally:
            cbp.DISPLAY_STARTERS = original


def run_starters(name: str, edit) -> list[str]:
    """Copy the real starters and board packages into a tmpdir, edit the one starter and check them all."""
    with tempfile.TemporaryDirectory() as tmp:
        examples = Path(tmp) / "examples"
        shutil.copytree(cbp.EXAMPLES_DIR, examples)
        (examples / name).write_text(edit((examples / name).read_text()))
        return cbp.check_starters(cbp.BOARDS_DIR, examples)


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
        own = package in cbp.OWN_LAYOUT
        errors = run(edit_package=replaced(*(("clk_pin: ", "clk_pin: 1") if own else ("sda: ", "sda: 1"))))
        wanted = "spi: lacks the display bus" if own else "i2c"
        check(any(wanted in e for e in errors), f"{starter}: a differing display pin must fail, got {errors}")
        errors = run(edit_shared=replaced("Wi-Fi not connected", "offline"))
        check(any("interval" in e for e in errors), f"{starter}: a differing row text must fail, got {errors}")
    STARTER = "heltec-v3.yaml"
    PACKAGE = cbp.DISPLAY_STARTERS[STARTER]

    errors = run(edit_package=replaced("sda: 17", "sda: 41"))
    check(any("i2c" in e and "sda" in e for e in errors), f"a differing display pin must fail, got {errors}")

    errors = run(edit_package=replaced("number: 36", "number: 35"))
    check(any("power_supply" in e for e in errors), f"a differing supply pin must fail, got {errors}")

    errors = run(edit_starter=replaced('id(display_font_title), "Home IO Control");', 'id(display_font_title), "Home IO");'))
    check(any("display" in e and "lambda" in e for e in errors), f"a differing row must fail, got {errors}")

    errors = run(edit_oled=replaced("delay: 5min", "delay: 5s"))
    check(any("script" in e for e in errors), f"a differing timeout must fail, got {errors}")

    errors = run(edit_starter=replaced("\n" + cbp.DISPLAY_END, "\noutput:\n  - platform: gpio\n    id: extra\n    pin: 2\n" + cbp.DISPLAY_END))
    check(any("'output:'" in e for e in errors), f"a key the packages lack must fail, got {errors}")

    errors = run(edit_starter=replaced(cbp.DISPLAY_BEGIN, "# begin"))
    check(any(cbp.DISPLAY_BEGIN in e for e in errors), f"a missing begin marker must fail, got {errors}")

    errors = run(edit_starter=lambda text: text + "\nlogger:\n  level: INFO\n")
    check(any("end of the file" in e for e in errors), f"text after the end marker must fail, got {errors}")

    errors = run(edit_starter=replaced(cbp.DISPLAY_DOCS_ANCHOR, "docs/hardware.md"))
    check(any("links" in e or "link" in e for e in errors), f"a missing docs link must fail, got {errors}")

    # The board pages: every shipped board needs one marked block that names all its pins and settings.
    boards = cbp.load_board_files()
    check(cbp.check_board_pages(boards) == [], "the shipped board pages must show every shipped board")
    with tempfile.TemporaryDirectory() as tmp:
        pages = Path(tmp) / "boards"
        shutil.copytree(cbp.BOARD_PAGES_DIR, pages)
        page = pages / "heltec-v3.md"
        page.write_text(page.read_text().replace("  busy_pin: 13\n", ""))
        errors = cbp.check_board_pages(boards, pages)
        check(any("heltec-v3 lacks busy_pin" in e for e in errors), f"a missing pin must fail, got {errors}")
        page.write_text(page.read_text().replace("  tcxo_voltage: 1_8V\n", "  busy_pin: 13\n"))
        errors = cbp.check_board_pages(boards, pages)
        check(any("heltec-v3 lacks tcxo_voltage" in e for e in errors), f"a missing setting must fail, got {errors}")
        page.unlink()
        errors = cbp.check_board_pages(boards, pages)
        check(any("no page" in e and "heltec-v3" in e for e in errors), f"a missing page must fail, got {errors}")

    # The radio pins: a board package holds one `spi:` block, or a list when the display has a bus of its own.
    two_buses = "heltec-vision-master-e290.yaml"
    check(run_starters(two_buses, lambda text: text) == [], "the shipped starters must agree with the board packages")
    for old, new in (("clk_pin: 9", "clk_pin: 7"), ("  - id: radio_spi", "  - id: other_spi"), ("spi:\n", "not_spi:\n")):
        errors = run_starters(two_buses, replaced(old, new))
        check(any("spi: lacks" in e and "radio_spi" in e for e in errors), f"{new!r} must fail, got {errors}")
    errors = run_starters(two_buses, replaced("  spi_id: radio_spi\n", ""))
    check(any("home_io_control.spi_id" in e for e in errors), f"a radio without its bus must fail, got {errors}")
    errors = run_starters("heltec-v3.yaml", replaced("clk_pin: 9", "clk_pin: 7"))
    check(any("spi.clk_pin is 7" in e for e in errors), f"a differing radio pin must fail, got {errors}")
    one_bus, bus_list = "spi:\n  clk_pin: 9\n  mosi_pin", "spi:\n  - clk_pin: 9\n    mosi_pin"
    errors = run_starters("heltec-v3.yaml", lambda text: replaced(one_bus, bus_list)(text).replace("\n  miso_pin", "\n    miso_pin"))
    check(any("spi: is" in e for e in errors), f"a list for a one-bus board must fail with a message, got {errors}")

    if _failures:
        for failure in _failures:
            print(f"FAIL: {failure}", file=sys.stderr)
        return 1
    print("check_board_pinouts_test: ok")
    return 0


if __name__ == "__main__":
    sys.exit(main())
