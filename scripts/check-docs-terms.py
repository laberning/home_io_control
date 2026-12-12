#!/usr/bin/env python3
"""Terms gate for the user docs: one spelling for each name the docs use often.

A reader who meets "KLR200", "KLR 200" and "Velux KLR" on three pages cannot tell
whether they are one product. This check holds the spellings that have exactly one
right form, so a page cannot drift back. It is deliberately small: a term whose
right form depends on the sentence ("device" or "motor", "confirmed" or "reported")
is left to review.

What is checked is prose only. Fenced blocks, code spans, link targets, bare URLs and
HTML comments are blanked first, with their length kept, so a host name such as
`io-homecontrol.local`, a YAML key or an issue URL never trips a rule and the reported
column is the one in the file.

Decision records (`docs/adr/`) are exempt: they are dated records, and rewording one
for a spelling adds nothing to the decision.

Each rule is (pattern, what to write instead). A hit that is legitimate takes a narrow
"<path>:<substring of the line>" entry in ALLOWLIST.

Run via `make docs-prose-check`; part of the `lint` composite target.
"""

from __future__ import annotations

import importlib.util
import re
import sys
from pathlib import Path

from md_fences import FENCE_RE

REPO_ROOT = Path(__file__).parent.parent

# Which files ship is stage-docs.py's business (hyphen in the name -> load by path).
_spec = importlib.util.spec_from_file_location("stage_docs", Path(__file__).parent / "stage-docs.py")
stage_docs = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(stage_docs)

# (pattern, replacement advice). Patterns are case-sensitive on purpose: most rules
# are about casing.
RULES: "list[tuple[re.Pattern[str], str]]" = [
    # The protocol's name. The right form itself does not match: the lower-case "h"
    # is what every wrong form has in common, plus the forms without the hyphen.
    (re.compile(r"\b(?:[Ii][Oo]-homecontrol|io-Homecontrol|[Ii][Oo] [Hh]omecontrol|[Ii][Oo][Hh]omecontrol)\b"),
     'write "IO-Homecontrol"'),
    (re.compile(r"\b(?:Velux|velux)\b"), 'write "VELUX"'),
    (re.compile(r"\b(?:Tahoma|TAHOMA|tahoma)\b"), 'write "TaHoma"'),
    # VELUX product codes carry a space: "KLR 200", "KLI 310".
    (re.compile(r"\b(?:KLR|KLF|KLI|KIG|KUX|KRX|KSX)\d{3}\b"), "write the product code with a space, as in \"KLR 200\""),
    (re.compile(r"\b(?:Lilygo|LILYGO|lilygo|LilyGo)\b"), 'write "LilyGO"'),
    # "WiFi" is right only inside Heltec's product names ("WiFi LoRa 32", "WiFi Kit 32").
    # A file name in a link text ("heltec-wifi-lora-32-v3.yaml") is not the word.
    (re.compile(r"\bWiFi\b(?! LoRa| Kit)|(?<![\w-])(?:Wifi|wifi|WIFI)(?![\w-])"),
     'write "Wi-Fi" (Heltec\'s product names keep "WiFi")'),
    (re.compile(r"\b(?:HomeAssistant|Home assistant|home assistant|Homeassistant)\b"), 'write "Home Assistant"'),
    (re.compile(r"\b[Rr]e-flash(?:es|ed|ing)?\b"), 'write "reflash"'),
    # One name for the key. "network key" is what one-way remotes are sometimes said to
    # share; the YAML key is `system_key` there too.
    (re.compile(r"\b(?:installation|network) keys?\b", re.I), 'write "system key"'),
    # The feature is key extraction; "recover" belongs to the one-way key only.
    (re.compile(r"(?<!1W )\bkey (?:recovery|retrieval)\b", re.I), 'write "key extraction" ("1W key recovery" for the one-way key)'),
    (re.compile(r"\bbi-?directional\b", re.I), 'write "two-way (2W)"'),
    # Onboarding choices are named, not lettered.
    (re.compile(r"\bRoutes? [ABC]\b"), "name the route (Discover & Pair, key extraction, 1W enrollment), not a letter"),
    (re.compile(r"\b(?:paste-ready|copy-paste(?:able)?|copy-pasteable)\b", re.I), 'write "ready-to-paste"'),
]

# "<repo-relative path>:<substring that must appear on the line>".
ALLOWLIST: "set[str]" = {
    # The terms table names the wrong forms in order to rule them out.
    "docs/contributing.md:| The protocol | IO-Homecontrol |",
    "docs/contributing.md:| The key | system key |",
    "docs/contributing.md:| Getting the key from a vendor hub |",
    "docs/contributing.md:| Direction |",
    "docs/contributing.md:| How a device gets onto the hub |",
    "docs/contributing.md:| Boards |",
    "docs/contributing.md:| Vendors and products |",
    "docs/contributing.md:| Other | Wi-Fi, Home Assistant, reflash",
}

_COMMENT_RE = re.compile(r"<!--.*?-->", re.DOTALL)
_CODE_SPAN_RE = re.compile(r"(`+)(?!`).+?\1", re.DOTALL)
_LINK_TARGET_RE = re.compile(r"\]\([^)\s]*\)")
_URL_RE = re.compile(r"https?://[^\s)>\]]+")


def _blank(m: "re.Match[str]") -> str:
    """The match as spaces, with its newlines kept, so lines and columns stay put."""
    return re.sub(r"[^\n]", " ", m.group(0))


def prose_only(text: str) -> str:
    """Return *text* with everything that is not prose blanked out, same length.

    Fenced blocks, HTML comments, code spans, link targets and bare URLs are code,
    markers or addresses: a spelling rule about prose does not apply to them.
    """
    for pattern in (FENCE_RE, _COMMENT_RE, _CODE_SPAN_RE, _LINK_TARGET_RE, _URL_RE):
        text = pattern.sub(_blank, text)
    return text


def find_term_hits(text: str) -> "list[tuple[int, str, str]]":
    """Return (line, the wrong form, the advice) for every rule hit in the prose of *text*."""
    hits: list[tuple[int, str, str]] = []
    for n, line in enumerate(prose_only(text).split("\n"), 1):
        for pattern, advice in RULES:
            for m in pattern.finditer(line):
                hits.append((n, m.group(0), advice))
    return hits


def _rel(p: Path) -> str:
    return str(p.relative_to(REPO_ROOT))


def _allowed(path: Path, line: str) -> bool:
    prefix = _rel(path) + ":"
    return any(entry.startswith(prefix) and entry[len(prefix):] in line for entry in ALLOWLIST)


def main() -> int:
    errors: list[str] = []
    checked = 0
    for src in stage_docs._sources():
        if src.parent.name == "adr":
            continue
        checked += 1
        raw = src.read_text(encoding="utf-8")
        lines = raw.split("\n")
        for n, wrong, advice in find_term_hits(raw):
            if _allowed(src, lines[n - 1]):
                continue
            errors.append(f'{_rel(src)}:{n}: "{wrong}": {advice}.\n      {lines[n - 1].strip()[:110]}')

    if errors:
        print("Documentation terms check failed:", file=sys.stderr)
        for e in errors:
            print(f"  - {e}", file=sys.stderr)
        print(
            "\nThe terms are listed in docs/contributing.md, \"Terms\". If a hit is legitimate, add a "
            "narrow '<path>:<substring>' entry to ALLOWLIST in this script.",
            file=sys.stderr,
        )
        return 1

    print(f"Documentation terms OK ({checked} published file(s) checked).")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
