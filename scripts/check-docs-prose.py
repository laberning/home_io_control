#!/usr/bin/env python3
"""Prose gate for the published docs' two unenforceable-looking writing rules.

`check-docs-links.py` resolves links; this checks the prose around them. Two
independent pattern sets, deliberately small and high-precision -- a gate that
cries wolf gets disabled, and these rules are mostly upheld by review.

1. **Provenance.** A published page must never name a local-only path as the
   source of a fact: it exists only in a developer's own checkout, so a reader
   cannot open it. Check C in check-docs-links.py already fails a *link* into that
   territory -- this catches the far commoner shape, a backticked path in prose,
   which no link checker sees. Matched outside fenced blocks, so an example may
   still name a local path.

   Unlike the history rule below, it has no `docs/adr/` exemption: an ADR is a
   published page and its reader is in exactly the same position.

2. **History.** The docs describe what is true now, so "used to be", "no longer"
   and friends are usually a sentence that should have been deleted or rewritten
   in the present tense. `docs/adr/` *is* exempt: a decision record is about
   change by design, and the Considered/Rejected/Superseded structure depends on
   it.

Both sets take an inline allowlist, keyed by "path:substring" -- narrow on
purpose, so adding an entry is a deliberate act rather than a wildcard.

3. **Length of the architecture map.** `docs/architecture_overview.md` is a map a
   contributor reads in a few minutes, so a paragraph or a list item of it is at
   most `ARCHITECTURE_BLOCK_WORD_LIMIT` words (a code span counts as one word, a
   link as its text). Table rows and headings are not paragraphs and are not
   counted. This one page only: the rule exists so that "one more clause" per change
   cannot grow a single paragraph back into a wall of text.

Run via `make docs-prose-check`; part of the `lint` composite target.
"""

from __future__ import annotations

import importlib.util
import re
import sys
from pathlib import Path

from md_fences import FENCE_RE, strip_fenced_blocks

REPO_ROOT = Path(__file__).parent.parent

# Which files ship is stage-docs.py's business (hyphen in the name -> load by path).
_spec = importlib.util.spec_from_file_location("stage_docs", Path(__file__).parent / "stage-docs.py")
stage_docs = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(stage_docs)

# --- rule 1: provenance -----------------------------------------------------
# A local-only path. Each name needs its trailing slash: the bare words are
# ordinary English that appears constantly in these docs, and one is anchored so
# that longer paths containing it pass. check-private-paths.py applies the same
# rule to every tracked file. Checked outside fenced blocks --
# a shell command or a YAML example may legitimately name a local path.
PROVENANCE_RE = re.compile(r"analysis/|(?<![\w./-])lab/|reference/|AGENTS\.md", re.I)

# --- rule 2: history --------------------------------------------------------
HISTORY_RE = re.compile(
    r"used to be|no longer|in a previous version|formerly|renamed from|"
    r"deprecated in favou?r of|this page was",
    re.I,
)

# --- rule 3: length of the architecture map ---------------------------------
ARCHITECTURE_PAGE = "docs/architecture_overview.md"
ARCHITECTURE_BLOCK_WORD_LIMIT = 120

_CODE_SPAN_RE = re.compile(r"`[^`\n]+`")
_LINK_RE = re.compile(r"\[([^\]]*)\]\([^)\s]*\)")
_LIST_ITEM_RE = re.compile(r"^\s*(?:[-*+]|\d+[.)])\s")


def _word_count(block: str) -> int:
    """Words of a Markdown block: a code span is one word, a link is its text."""
    block = _CODE_SPAN_RE.sub("X", block)
    block = _LINK_RE.sub(r"\1", block)
    return len(block.split())


def find_long_blocks(text: str, limit: int) -> "list[tuple[int, int, str]]":
    """Return (line, words, start of the text) of every paragraph or list item over *limit* words.

    A block ends at a blank line, a heading, a table row, a comment line or the start of the next
    list item; a nested list item is a block of its own. Fenced blocks are skipped with their
    lines kept, so the reported line is the one in the file.
    """
    text = FENCE_RE.sub(lambda m: "\n" * m.group(0).count("\n"), text)
    found: list[tuple[int, int, str]] = []
    start = 0
    lines: list[str] = []

    def flush() -> None:
        nonlocal lines
        if lines:
            block = _LIST_ITEM_RE.sub("", " ".join(lines), count=1)
            words = _word_count(block)
            if words > limit:
                found.append((start, words, block[:80]))
        lines = []

    for n, line in enumerate(text.split("\n"), 1):
        stripped = line.strip()
        if not stripped or stripped.startswith(("#", "|", "<!--")):
            flush()
            continue
        if _LIST_ITEM_RE.match(line):
            flush()
        if not lines:
            start = n
        lines.append(stripped)
    flush()
    return found


# "<repo-relative path>:<substring that must appear on the line>".
ALLOWLIST = {
    # Describes the directory's role in the workflow; sources no fact from it.
    "docs/adr/0034-doxygen-syntax-generated-at-staging-time.md:"
    "planning documents that drove this work will be deleted",
    # Domain usage: the device's key no longer matching, not this repo's history.
    "docs/troubleshooting.md:The identity's `system_key` no longer matches",
    # The style guide quotes the banned phrasing in order to ban it.
    "docs/contributing.md:not \"lights are no longer experimental\" but",
}


def _rel(p: Path) -> str:
    return str(p.relative_to(REPO_ROOT))


def _allowed(path: Path, line: str) -> bool:
    prefix = _rel(path) + ":"
    return any(
        entry.startswith(prefix) and entry[len(prefix):] in line for entry in ALLOWLIST
    )


def main() -> int:
    errors: list[str] = []
    checked = 0

    for src in stage_docs._sources():
        checked += 1
        is_adr = src.parent.name == "adr"
        raw = src.read_text(encoding="utf-8")
        # Fenced blocks are examples, not prose -- a YAML snippet or a shell
        # command may legitimately mention any of the paths below.
        text = strip_fenced_blocks(raw)
        if _rel(src) == ARCHITECTURE_PAGE:
            for n, words, head in find_long_blocks(raw, ARCHITECTURE_BLOCK_WORD_LIMIT):
                errors.append(
                    f"{_rel(src)}:{n}: a paragraph or list item of {words} words is over the "
                    f"{ARCHITECTURE_BLOCK_WORD_LIMIT}-word limit of this page. Split it, or move the "
                    f"detail into the Doxygen comment of the class or file it describes.\n      {head}"
                )
        for n, line in enumerate(text.split("\n"), 1):
            if _allowed(src, line):
                continue
            if PROVENANCE_RE.search(line):
                errors.append(
                    f"{_rel(src)}:{n}: names a local-only path as a source -- a reader "
                    f"cannot open it. Restate the fact and cite repo evidence (a corpus capture "
                    f"id, an ADR, a GitHub issue) instead.\n      {line.strip()[:110]}"
                )
            # A decision record is about change by design; the history rule does not apply.
            if not is_adr and HISTORY_RE.search(line):
                errors.append(
                    f"{_rel(src)}:{n}: narrates history -- the docs describe what is true now. "
                    f"Rewrite in the present tense, or delete the sentence.\n"
                    f"      {line.strip()[:110]}"
                )

    if errors:
        print("Documentation prose check failed:", file=sys.stderr)
        for e in errors:
            print(f"  - {e}", file=sys.stderr)
        print(
            "\nIf a hit is legitimate domain usage, add a narrow "
            "'<path>:<substring>' entry to ALLOWLIST in this script.",
            file=sys.stderr,
        )
        return 1

    print(f"Documentation prose OK ({checked} published file(s) checked).")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
