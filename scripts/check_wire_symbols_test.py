#!/usr/bin/env python3
"""Self-tests for scripts/check-wire-symbols.py.

Stdlib `assert`-style, no pytest -- mirrors scripts/check_include_graph_test.py. The comparison is a pure function over
parsed ``nm -P -g`` output, so the cases feed it text the way ``nm`` prints it; no object file or compiler is needed.

Run via `python3 scripts/check_wire_symbols_test.py`; wired into `make include-graph`.
Exits non-zero if any case fails.
"""

from __future__ import annotations

import importlib.util
import sys
import tempfile
from pathlib import Path

SCRIPTS = Path(__file__).resolve().parent

_spec = importlib.util.spec_from_file_location("check_wire_symbols", SCRIPTS / "check-wire-symbols.py")
cws = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(cws)

_failures: list[str] = []

# What nm prints for a device object: a strong function, a weak inline function, a strong variable, a table in
# read-only data, and a local helper that -g leaves out.
DEVICE_NM = """\
_ZN6esphome16home_io_control22device_has_no_motionENS0_10DeviceTypeEh T 0000000000000000 0000000000000040
_ZN6esphome16home_io_control17find_named_posENS0_12CoverCommandE W 0000000000000040 0000000000000020
_ZN6esphome16home_io_control17g_device_counterE B 0000000000000000 0000000000000004
_ZN6esphome16home_io_control12DEVICE_TABLEE R 0000000000000000 0000000000000100
_ZN6esphome16home_io_control20sort_device_rows_hlpE U
"""


def check(cond: bool, msg: str) -> None:
    if not cond:
        _failures.append(msg)


def symbols(text: str):
    return cws.parse_nm(text)


def test_parse_splits_undefined_from_strong_definitions() -> None:
    parsed = symbols(DEVICE_NM)
    check("_ZN6esphome16home_io_control22device_has_no_motionENS0_10DeviceTypeEh" in parsed.defined, "T is a definition")
    check("_ZN6esphome16home_io_control17g_device_counterE" in parsed.defined, "B is a definition")
    check("_ZN6esphome16home_io_control12DEVICE_TABLEE" in parsed.defined, "R is a definition")
    check("_ZN6esphome16home_io_control17find_named_posENS0_12CoverCommandE" not in parsed.defined, "W is no definition")
    check("_ZN6esphome16home_io_control20sort_device_rows_hlpE" in parsed.undefined, "U is undefined")
    check(len(parsed.defined) == 3 and len(parsed.undefined) == 1, f"unexpected sets {parsed}")


def test_parse_ignores_blank_and_short_lines() -> None:
    check(symbols("\n\nfoo\n") == cws.Symbols(frozenset(), frozenset()), "short lines carry no symbol")


def test_a_wire_object_using_a_device_symbol_is_a_violation() -> None:
    wire = {"proto_frame.o": symbols("_Z22device_has_no_motion10DeviceTypeh U\n_Z5crc16PKhj T 0 10\n")}
    device = {"device_model.o": symbols("_Z22device_has_no_motion10DeviceTypeh T 0 40\n")}
    violations = cws.find_violations(wire, device)
    check(
        violations == [cws.Violation("_Z22device_has_no_motion10DeviceTypeh", "proto_frame.o", "device_model.o")],
        f"the symbol and both files must be named: got {violations}",
    )


def test_a_wire_object_using_another_wire_symbol_or_a_library_symbol_is_clean() -> None:
    wire = {
        "proto_frame.o": symbols("_Z5crc16PKhj T 0 10\n"),
        "proto_codecs.o": symbols("_Z5crc16PKhj U\nmemcpy U\n_ZSt4cout U\n"),
    }
    device = {"device_model.o": symbols("_Z5other T 0 10\n")}
    check(cws.find_violations(wire, device) == [], "nothing of the device layer is used")


def test_a_symbol_the_device_side_defines_weakly_is_not_a_dependency() -> None:
    # An inline function or template: both sides carry their own weak copy; the wire side may even show it as U when
    # an extern template or a library header declares it.
    wire = {"proto_codecs.o": symbols("_ZNSt6vectorIhE9push_backERKh U\n")}
    device = {"device_types.o": symbols("_ZNSt6vectorIhE9push_backERKh W 0 20\n_ZL5table V 0 8\n")}
    check(cws.find_violations(wire, device) == [], "a weak definition on the device side never counts")


def test_a_symbol_a_wire_object_defines_itself_is_not_a_device_dependency() -> None:
    wire = {
        "proto_frame.o": symbols("_Z4sharedv T 0 10\n"),
        "proto_codecs.o": symbols("_Z4sharedv U\n"),
    }
    device = {"device_model.o": symbols("_Z4sharedv T 0 10\n")}
    check(cws.find_violations(wire, device) == [], "the wire layer has its own definition")


def test_every_wire_object_and_every_symbol_is_reported() -> None:
    wire = {
        "radio_sx1276.o": symbols("_Z1av U\n_Z1bv U\n"),
        "proto_codecs.o": symbols("_Z1av U\n"),
    }
    device = {"device_x.o": symbols("_Z1av T 0 1\n"), "device_y.o": symbols("_Z1bv T 0 1\n")}
    got = [(v.symbol, v.wire_object, v.device_object) for v in cws.find_violations(wire, device)]
    expected = [
        ("_Z1av", "proto_codecs.o", "device_x.o"),
        ("_Z1av", "radio_sx1276.o", "device_x.o"),
        ("_Z1bv", "radio_sx1276.o", "device_y.o"),
    ]
    check(got == expected, f"got {got}")


def test_layers_follow_the_object_name() -> None:
    check(cws.layer_of("proto_frame") == "wire", "proto_*")
    check(cws.layer_of("radio_sx1276") == "wire", "radio_*")
    check(cws.layer_of("log_frame") == "wire", "log_frame")
    check(cws.layer_of("redaction") == "wire", "redaction")
    check(cws.layer_of("device_types") == "device", "device_*")
    check(cws.layer_of("hub_core") is None, "the hub is neither")
    check(cws.layer_of("transfer_session") is None, "the session layer is neither")


def test_an_object_without_a_source_file_is_stale_and_not_judged() -> None:
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        objects, sources = root / "obj", root / "src"
        objects.mkdir()
        sources.mkdir()
        for name in ("proto_frame.o", "proto_old_name.o", "device_model.o", "hub_core.o"):
            (objects / name).write_bytes(b"")
        for name in ("proto_frame.cpp", "device_model.cpp", "hub_core.cpp"):
            (sources / name).write_text("", encoding="utf-8")
        fake_nm = root / "nm"
        fake_nm.write_text("#!/bin/sh\necho 'sym T 0 1'\n", encoding="utf-8")
        fake_nm.chmod(0o755)
        wire, device, stale = cws.collect(objects, sources, str(fake_nm))
        check(sorted(wire) == ["proto_frame.o"], f"wire objects: {sorted(wire)}")
        check(sorted(device) == ["device_model.o"], f"device objects: {sorted(device)}")
        check(stale == ["proto_old_name.o"], f"stale objects: {stale}")


def test_a_source_file_without_its_object_is_reported_missing() -> None:
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        objects, sources = root / "obj", root / "src"
        objects.mkdir()
        sources.mkdir()
        for name in ("proto_frame.o", "device_model.o"):
            (objects / name).write_bytes(b"")
        for name in ("proto_frame.cpp", "proto_codecs.cpp", "device_model.cpp", "device_types.cpp", "hub_core.cpp"):
            (sources / name).write_text("", encoding="utf-8")
        missing = cws.missing_objects(objects, sources)
        check(missing == ["device_types.cpp", "proto_codecs.cpp"], f"missing: {missing}")


def test_an_object_directory_without_the_layer_objects_fails() -> None:
    import contextlib
    import io

    real_which = cws.shutil.which
    cws.shutil.which = lambda _name: "nm"  # the missing objects are found before nm runs
    try:
        with tempfile.TemporaryDirectory() as tmp:
            captured = io.StringIO()
            with contextlib.redirect_stderr(captured):
                code = cws.main(["check-wire-symbols.py", tmp])
    finally:
        cws.shutil.which = real_which
    check(code == 2, f"an empty object directory must fail, exit code {code}")
    check("no object in" in captured.getvalue(), f"message: {captured.getvalue()}")


def test_a_failing_nm_is_an_error_not_a_pass() -> None:
    with tempfile.TemporaryDirectory() as tmp:
        fake_nm = Path(tmp) / "nm"
        fake_nm.write_text("#!/bin/sh\necho 'no such file' >&2\nexit 1\n", encoding="utf-8")
        fake_nm.chmod(0o755)
        try:
            cws.read_symbols(str(fake_nm), Path(tmp) / "x.o")
        except RuntimeError as error:
            check("nm failed" in str(error), f"message: {error}")
        else:
            check(False, "a failing nm must raise")


def test_a_missing_nm_is_an_error_with_a_message() -> None:
    real_which = cws.shutil.which
    cws.shutil.which = lambda _name: None
    try:
        with tempfile.TemporaryDirectory() as tmp:
            import contextlib
            import io

            captured = io.StringIO()
            with contextlib.redirect_stderr(captured):
                code = cws.main(["check-wire-symbols.py", tmp])
    finally:
        cws.shutil.which = real_which
    check(code == 2, f"exit code {code}")
    check("`nm` not found" in captured.getvalue(), f"message: {captured.getvalue()}")


def main() -> int:
    tests = [obj for name, obj in sorted(globals().items()) if name.startswith("test_") and callable(obj)]
    for test in tests:
        test()
    if _failures:
        for failure in _failures:
            print(f"FAIL: {failure}")
        return 1
    print(f"check_wire_symbols_test: OK ({len(tests)} tests)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
