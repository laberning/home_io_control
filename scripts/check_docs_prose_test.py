#!/usr/bin/env python3
"""Self-tests for the paragraph-length rule of scripts/check-docs-prose.py.

Stdlib `assert`-based, no pytest, in-memory Markdown fixtures -- same style as
scripts/check_private_paths_test.py. The script under test is hyphen-named, so it is loaded via
importlib.util.spec_from_file_location.

Run via `python3 scripts/check_docs_prose_test.py`; wired into `make docs-prose-check`.
"""

import importlib.util
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent

_spec = importlib.util.spec_from_file_location("check_docs_prose", REPO_ROOT / "scripts" / "check-docs-prose.py")
cdp = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(cdp)

LIMIT = cdp.ARCHITECTURE_BLOCK_WORD_LIMIT


def words(n: int) -> str:
    return " ".join(["word"] * n)


def test_paragraph_over_the_limit_fails():
    hits = cdp.find_long_blocks(f"# T\n\n{words(LIMIT + 1)}\n", LIMIT)
    assert [(line, count) for line, count, _ in hits] == [(3, LIMIT + 1)]


def test_paragraph_at_the_limit_passes():
    assert cdp.find_long_blocks(f"# T\n\n{words(LIMIT)}\n", LIMIT) == []


def test_wrapped_paragraph_counts_all_its_lines():
    text = f"{words(60)}\n{words(61)}\n"
    assert [count for _, count, _ in cdp.find_long_blocks(text, LIMIT)] == [121]


def test_list_item_counts_alone_not_the_whole_list():
    text = f"- {words(LIMIT)}\n- {words(LIMIT)}\n1. {words(LIMIT)}\n"
    assert cdp.find_long_blocks(text, LIMIT) == []
    over = f"- short\n- {words(LIMIT + 1)}\n"
    assert [line for line, _, _ in cdp.find_long_blocks(over, LIMIT)] == [2]


def test_nested_list_item_is_a_block_of_its_own():
    text = f"- {words(100)}\n  - {words(100)}\n"
    assert cdp.find_long_blocks(text, LIMIT) == []


def test_code_span_counts_as_one_word():
    spaced = "`a long span with many words inside` " * LIMIT
    assert cdp.find_long_blocks(spaced, LIMIT) == []
    assert len(cdp.find_long_blocks(spaced + "`x`", LIMIT)) == 1


def test_link_counts_as_its_text():
    text = "[two words](../a/very/long/path/that/has/no/spaces.md) " * LIMIT
    assert [count for _, count, _ in cdp.find_long_blocks(text, LIMIT * 2)] == []
    assert len(cdp.find_long_blocks(text, LIMIT)) == 1


def test_table_rows_headings_comments_and_fences_are_not_counted():
    text = (
        f"## {words(200)}\n\n<!-- {words(200)} -->\n\n| a | b |\n|---|---|\n| {words(200)} | x |\n\n"
        f"```\n{words(200)}\n```\n\nafter the fence\n"
    )
    assert cdp.find_long_blocks(text, LIMIT) == []


def test_line_number_survives_a_fence_before_the_block():
    text = f"```\nx\ny\n```\n\n{words(LIMIT + 1)}\n"
    assert [line for line, _, _ in cdp.find_long_blocks(text, LIMIT)] == [6]


def test_the_architecture_page_is_within_the_limit_and_the_rule_sees_a_longer_one():
    """The tracked page passes; the same text with one more over-long paragraph fails."""
    source = (REPO_ROOT / "docs" / "architecture_overview.md").read_text(encoding="utf-8")
    assert cdp.find_long_blocks(source, LIMIT) == [], "the architecture page is over the limit"
    assert cdp.find_long_blocks(source + f"\n{words(LIMIT + 1)}\n", LIMIT) != []


def test_main_applies_the_rule_to_the_architecture_page_only():
    """main() reports an over-long paragraph on the architecture page and ignores the same one elsewhere."""
    import contextlib
    import io
    import tempfile

    long_page = f"# T\n\n{words(LIMIT + 1)}\n"
    saved_root, saved_sources = cdp.REPO_ROOT, cdp.stage_docs._sources
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        (root / "docs").mkdir()
        arch = root / "docs" / "architecture_overview.md"
        other = root / "docs" / "other.md"
        other.write_text(long_page, encoding="utf-8")
        try:
            cdp.REPO_ROOT = root
            cdp.stage_docs._sources = lambda: [other]
            with contextlib.redirect_stdout(io.StringIO()):
                assert cdp.main() == 0, "the length rule reached a page other than the architecture map"
            arch.write_text(long_page, encoding="utf-8")
            cdp.stage_docs._sources = lambda: [arch]
            err = io.StringIO()
            with contextlib.redirect_stderr(err):
                assert cdp.main() == 1
            assert "docs/architecture_overview.md:3:" in err.getvalue()
        finally:
            cdp.REPO_ROOT, cdp.stage_docs._sources = saved_root, saved_sources


def main() -> int:
    tests = [(n, f) for n, f in sorted(globals().items()) if n.startswith("test_") and callable(f)]
    for name, fn in tests:
        fn()
    print(f"check_docs_prose_test: {len(tests)} tests passed")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
