#!/usr/bin/env python3
"""Self-tests for scripts/check-docs-terms.py.

Stdlib `assert`-based, no pytest, in-memory Markdown fixtures -- same style as
scripts/check_docs_prose_test.py. The script under test is hyphen-named, so it is loaded via
importlib.util.spec_from_file_location.

Run via `python3 scripts/check_docs_terms_test.py`; wired into `make docs-prose-check`.
"""

import contextlib
import importlib.util
import io
import tempfile
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent

_spec = importlib.util.spec_from_file_location("check_docs_terms", REPO_ROOT / "scripts" / "check-docs-terms.py")
cdt = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(cdt)


def wrong(text: str) -> "list[str]":
    """The wrong forms the check finds in *text*, in order."""
    return [form for _, form, _ in cdt.find_term_hits(text)]


def test_every_fixed_spelling_is_caught():
    cases = {
        "It speaks io-homecontrol at 868 MHz.": "io-homecontrol",
        "The IO-homecontrol protocol.": "IO-homecontrol",
        "An IO Homecontrol motor.": "IO Homecontrol",
        "An IO-HomeControl motor.": "IO-HomeControl",
        "An iohomecontrol motor.": "iohomecontrol",
        "A Velux window.": "Velux",
        "A Tahoma Switch.": "Tahoma",
        "Hold the button on the KLR200.": "KLR200",
        "The KLI310 wall switch.": "KLI310",
        "A Lilygo board.": "Lilygo",
        "Join the WiFi network.": "WiFi",
        "Join the wifi network.": "wifi",
        "Open HomeAssistant.": "HomeAssistant",
        "Then re-flash the board.": "re-flash",
        "The installation key is shared.": "installation key",
        "Its network key is its own.": "network key",
        "Start with key recovery.": "key recovery",
        "A bidirectional motor.": "bidirectional",
        "Take Route B.": "Route B",
        "Then take route C.": "route C",
        "A paste-ready block.": "paste-ready",
    }
    for text, form in cases.items():
        assert wrong(text) == [form], (text, wrong(text))


def test_the_right_forms_pass():
    text = (
        "IO-Homecontrol, VELUX, TaHoma, the KLR 200 and the KLI 310, a LilyGO T3, Wi-Fi, "
        "Home Assistant, reflash, the system key, key extraction, two-way (2W), a route, "
        "a ready-to-paste block."
    )
    assert wrong(text) == []


def test_heltec_product_names_keep_wifi():
    assert wrong("A Heltec WiFi LoRa 32 V3 or a Heltec WiFi Kit 32.") == []


def test_one_way_key_recovery_is_allowed():
    assert wrong("The 1W key recovery switch.") == []


def test_code_is_not_prose():
    text = (
        "Name it `io-homecontrol` and open `http://io-homecontrol.local/`.\n\n"
        "```yaml\nesphome:\n  name: io-homecontrol  # wifi, Velux, KLR200\n```\n"
    )
    assert wrong(text) == []


def test_link_targets_urls_and_comments_are_not_prose():
    text = (
        "See [the VELUX page](devices/velux-integra.md) and "
        "https://github.com/example/io-homecontrol-notes for more.\n"
        "<!-- doxygen-label: dev_velux_klr200 -->\n"
    )
    assert wrong(text) == []


def test_a_file_name_as_link_text_is_not_the_word():
    assert wrong("| [heltec-wifi-lora-32-v3-monitor.yaml](https://example.org/x.yaml) | a starter |") == []


def test_link_text_is_prose():
    assert wrong("See [the Velux page](devices/velux-integra.md).") == ["Velux"]


def test_the_line_number_is_the_one_in_the_file():
    text = "# T\n\n```yaml\na: 1\nb: 2\n```\n\nA Velux window.\n"
    assert [(n, form) for n, form, _ in cdt.find_term_hits(text)] == [(8, "Velux")]


def test_decision_records_are_exempt_and_the_allowlist_is_narrow():
    saved_root, saved_sources, saved_allow = cdt.REPO_ROOT, cdt.stage_docs._sources, cdt.ALLOWLIST
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        (root / "docs" / "adr").mkdir(parents=True)
        adr = root / "docs" / "adr" / "0001-x.md"
        adr.write_text("# ADR 0001\n\nA Velux window.\n", encoding="utf-8")
        page = root / "docs" / "page.md"
        page.write_text("# Page\n\nA Velux window.\n\nAnother Velux blind.\n", encoding="utf-8")
        try:
            cdt.REPO_ROOT = root
            cdt.stage_docs._sources = lambda: [adr]
            with contextlib.redirect_stdout(io.StringIO()):
                assert cdt.main() == 0, "a decision record was checked"

            cdt.stage_docs._sources = lambda: [adr, page]
            err = io.StringIO()
            with contextlib.redirect_stderr(err):
                assert cdt.main() == 1
            assert "docs/page.md:3:" in err.getvalue() and "docs/page.md:5:" in err.getvalue()

            # An entry excuses the line that holds its text, not the page.
            cdt.ALLOWLIST = {"docs/page.md:A Velux window."}
            err = io.StringIO()
            with contextlib.redirect_stderr(err):
                assert cdt.main() == 1
            assert "docs/page.md:3:" not in err.getvalue() and "docs/page.md:5:" in err.getvalue()
        finally:
            cdt.REPO_ROOT, cdt.stage_docs._sources, cdt.ALLOWLIST = saved_root, saved_sources, saved_allow


def main() -> int:
    tests = [(n, f) for n, f in sorted(globals().items()) if n.startswith("test_") and callable(f)]
    for name, fn in tests:
        fn()
    print(f"check_docs_terms_test: {len(tests)} tests passed")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
