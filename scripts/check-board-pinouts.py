#!/usr/bin/env python3
"""Cross-source sync check for board pinouts documented in the published Markdown (``README.md``
and ``docs/**``) and repeated in the starter configs (``config/examples/``) against the single
source of truth in ``config/boards/*.yaml``.

Board pinouts are the one duplicated dataset in this repo that is factual and safety-relevant: a
wrong ``clk_pin`` / ``cs_pin`` / ``dio1_pin`` does not fail a test, it produces a board that
silently does not transmit -- the exact failure mode the radio-robustness work spent weeks
distinguishing from protocol problems. ``config/boards/heltec-v2.yaml`` / ``heltec-v3.yaml`` /
``t3s3.yaml`` are now that dataset's home, consumed by every ``config/*.yaml`` via ``packages:``.
The docs and the starter configs still carry copies for users to paste, and nothing else keeps
those honest.

Same problem shape as ``scripts/check-yaml-emitters.py``: parse the source of truth, parse the
markdown copies with a regex (the starters with a YAML loader), then diff.

Four kinds of copy are checked:

* **Fenced ````yaml```` blocks** carrying an explicit ``<!-- board-pinout: <stem> -->`` marker on
  the line(s) immediately above the opening fence. The marker names the ``config/boards/`` file
  (by stem: ``heltec-v2`` / ``heltec-v3`` / ``t3s3``) the block must agree with. Blocks *without*
  a marker are left alone on purpose -- the docs also carry genuinely illustrative snippets and
  pinouts for boards this repo ships no package for (LilyGO T3-S3 SX1276, T-Beam 1W, ...),
  and those must not be forced to match a shipped board. Resolving by ``radio_type`` alone cannot
  work: the README documents several correct boards per chip.
* **The board pages** in ``docs/boards/``: every board of ``SHIPPED_BOARDS`` must have at least one
  marked block there, and that block must name every pin and setting key of the package except
  ``variant``, because it is the copy a reader takes.
* **The starter configs** in ``config/examples/`` (see ``STARTERS``): every key of the board
  package's ``esp32:``, ``spi:`` and ``home_io_control:`` blocks must be present and equal in the
  starter, and a starter must stand alone, because a newcomer copies the one file into a new
  device: no ``!include``, no ``packages:``, a ``github://`` component source and no local one, and
  no ``!secret`` name that ``config/examples/secrets.yaml.example`` lacks (commented lines count
  for the secrets, since the commented ``mqtt:`` block is meant to be switched on).
* **The status display section** of the starters that have one (see ``DISPLAY_STARTERS``): the text between the
  ``# --- display: begin ---`` and ``# --- display: end ---`` markers, which must be the end of the file, has to
  equal the board's display package (``config/boards/<stem>-display.yaml``: pins, supply, panel) merged with the
  shared files (``config/display-status.yaml``, plus ``config/display-status-oled.yaml`` for a panel without a layout
  of its own, see ``OWN_LAYOUT``), as parsed YAML, so a differing pin or row fails. A display bus in the package's
  ``spi:`` list belongs in the starter's own ``spi:`` block above the section, since a key may appear only once.

The set of Markdown files scanned comes from ``stage-docs.py``'s ``SOURCE_GLOBS``, so a marker is
checked wherever it ends up and moving a doc never touches this script.

Every pin/setting key a checked Markdown block names must match the resolved board file. Outside the
board pages, keys it does not name are not required. A starter must carry every key of its package.

Run via ``make board-pinout-sync``; it is part of the ``lint`` composite target.
"""

import re
import importlib.util
import sys
from pathlib import Path

import yaml

REPO_ROOT = Path(__file__).resolve().parent.parent
BOARDS_DIR = REPO_ROOT / "config" / "boards"

# Which files ship is stage-docs.py's business, not this script's -- a marker must be checked
# wherever it ends up, and no future doc move should touch this file. stage-docs.py is not
# importable by name (hyphen), so load it by path, the same way check-docs-links.py does.
# Deliberately not a `docs/**/*.md` glob: that would walk the generated, git-ignored docs/doxygen/.
_spec = importlib.util.spec_from_file_location("stage_docs", Path(__file__).parent / "stage-docs.py")
stage_docs = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(stage_docs)


def doc_files() -> list[Path]:
    return stage_docs._sources()


# The pages that must show the complete pin block of every shipped board.
BOARD_PAGES_DIR = REPO_ROOT / "docs" / "boards"

# Keys this check compares. PIN_KEYS resolve to a plain integer -- a GPIO number, or (tx_power) a
# numeric setting that is just as safety-relevant on a FEM board, where it drives antenna-port
# power rather than a bare SX1262's. STRING_KEYS (radio_type / tcxo_voltage / variant / fem) are
# compared as strings.
PIN_KEYS = {
    "clk_pin",
    "mosi_pin",
    "miso_pin",
    "cs_pin",
    "rst_pin",
    "dio0_pin",
    "dio1_pin",
    "dio4_pin",
    "busy_pin",
    "fem_en_pin",
    "vfem_pin",
    "fem_pa_pin",
    # The UART of a radio co-processor (radio_type: bridle), which has no SPI pins to compare.
    "tx_pin",
    "rx_pin",
    "tx_power",
}
STRING_KEYS = {"radio_type", "tcxo_voltage", "variant", "fem"}
ALL_KEYS = PIN_KEYS | STRING_KEYS

# The 868 MHz board packages (stems in config/boards/) that users can start from; each needs its pin block on a
# board page.
SHIPPED_BOARDS = {"heltec-v2", "heltec-v3", "t3s3", "t3s3-sx1262", "heltec-v4-2", "heltec-v4-3",
                  "heltec-vision-master-e290", "heltec-rcc6-62", "heltec-wireless-tracker-v2"}

# The starter configs: file in config/examples/ -> the board package (stem in config/boards/) it must
# agree with. Every 868 MHz SPI board with a package has one; the radio co-processor boards do not.
STARTERS = {
    "heltec-v2.yaml": "heltec-v2",
    "heltec-v3.yaml": "heltec-v3",
    "heltec-v4-2.yaml": "heltec-v4-2",
    "heltec-v4-3.yaml": "heltec-v4-3",
    "heltec-vision-master-e290.yaml": "heltec-vision-master-e290",
    "heltec-rcc6-62.yaml": "heltec-rcc6-62",
    "heltec-wireless-tracker-v2.yaml": "heltec-wireless-tracker-v2",
    "t3s3-lr1121.yaml": "t3s3",
    "t3s3-sx1262.yaml": "t3s3-sx1262",
}
# The starters that carry a status display section: file in config/examples/ -> display package (stem in
# config/boards/).
DISPLAY_STARTERS = {
    "heltec-v2.yaml": "heltec-v2-display",
    "heltec-v3.yaml": "heltec-v3-display",
    "heltec-v4-2.yaml": "heltec-v4-2-display",
    "heltec-v4-3.yaml": "heltec-v4-3-display",
    "t3s3-lr1121.yaml": "t3s3-display",
    "t3s3-sx1262.yaml": "t3s3-display",
    "heltec-vision-master-e290.yaml": "heltec-vision-master-e290-display",
    "heltec-wireless-tracker-v2.yaml": "heltec-wireless-tracker-v2-display",
}
# The display packages that bring their own fonts, layout and wake script; the others take the shared OLED file.
OWN_LAYOUT = {"heltec-vision-master-e290-display", "heltec-wireless-tracker-v2-display"}
CONFIG_DIR = REPO_ROOT / "config"
DISPLAY_SHARED = "display-status.yaml"
DISPLAY_SHARED_OLED = "display-status-oled.yaml"
DISPLAY_BEGIN = "# --- display: begin ---"
DISPLAY_END = "# --- display: end ---"
DISPLAY_DOCS_ANCHOR = "docs/status-display.md"
EXAMPLES_DIR = REPO_ROOT / "config" / "examples"
SECRETS_EXAMPLE = EXAMPLES_DIR / "secrets.yaml.example"
# The board package blocks a starter repeats whole.
STARTER_BLOCKS = ("esp32", "spi", "home_io_control")
SECRET_RE = re.compile(r"!secret\s+([A-Za-z0-9_]+)")

# <!-- board-pinout: heltec-v3 --> immediately above a fenced block.
BOARD_MARKER_RE = re.compile(r"<!--\s*board-pinout:\s*([a-z0-9-]+)\s*-->")


def _strip_comment(value: str) -> str:
    # Drop a trailing "  # ..." YAML comment; pin values never contain '#'.
    return value.split("#", 1)[0].strip()


def _coerce(key: str, value: str):
    value = value.strip().strip("'\"")
    if key in PIN_KEYS:
        try:
            return int(value, 0)
        except ValueError:
            return value
    return value


def _parse_pinout_text(text: str) -> dict:
    """Extract the ALL_KEYS this codebase cares about from a chunk of YAML text.

    Handles both ``key: 5`` and the expanded

        key:
          number: 5
          ignore_strapping_warning: true

    form, collapsing the latter to the ``number`` value (the only field this check compares).
    """
    result = {}
    lines = text.splitlines()
    for i, raw in enumerate(lines):
        m = re.match(r"^(\s*)([a-z0-9_]+):\s*(.*)$", raw)
        if not m:
            continue
        indent, key, value = m.group(1), m.group(2), _strip_comment(m.group(3))
        if key not in ALL_KEYS:
            continue
        if value == "":
            # Expanded mapping form — find the nested `number:` on a deeper indent.
            for follow in lines[i + 1 :]:
                fm = re.match(r"^(\s*)number:\s*(\S+)", follow)
                if fm and len(fm.group(1)) > len(indent):
                    value = _strip_comment(fm.group(2))
                    break
                if follow.strip() and not follow.startswith(indent + " "):
                    break
        if value == "":
            continue
        result[key] = _coerce(key, value)
    return result


def load_board_files() -> dict:
    boards = {}
    for path in sorted(BOARDS_DIR.glob("*.yaml")):
        if path.stem.endswith("-display"):
            continue  # a display package holds no radio pins; check_display_sections reads it
        boards[path.stem] = _parse_pinout_text(path.read_text())
    return boards


def iter_marked_yaml_blocks(text: str):
    """Yield (line_number, board_stem, block_text) for every fenced ```yaml block that carries a
    ``<!-- board-pinout: <stem> -->`` marker in the two lines immediately above the fence."""
    lines = text.splitlines()
    for m in re.finditer(r"^```ya?ml[ \t]*\n(.*?)^```", text, re.MULTILINE | re.DOTALL):
        fence_line = text[: m.start()].count("\n")  # 0-based index of the ```yaml line
        marker = None
        for probe in (fence_line - 1, fence_line - 2):
            if 0 <= probe < len(lines):
                mm = BOARD_MARKER_RE.search(lines[probe])
                if mm:
                    marker = mm.group(1)
                    break
        if marker is not None:
            yield fence_line + 1, marker, m.group(1)


def check_board_pages(boards: dict, pages_dir: Path = BOARD_PAGES_DIR) -> list:
    """Errors for shipped boards without a complete marked pin block on a board page."""
    shown: dict[str, list[dict]] = {}
    for page in sorted(pages_dir.glob("*.md")):
        for _, stem, block in iter_marked_yaml_blocks(page.read_text()):
            shown.setdefault(stem, []).append(_parse_pinout_text(block))
    errors = []
    for stem in sorted(SHIPPED_BOARDS):
        wanted = boards[stem].keys() - {"variant"}  # the pin blocks leave out `esp32:`, as in _compare()
        missing = [wanted - found.keys() for found in shown.get(stem, [])]
        if not missing:
            errors.append(f"{_shown(pages_dir)}: no page has a board-pinout block for {stem}")
        elif all(missing):
            errors.append(f"{_shown(pages_dir)}: the block for {stem} lacks {', '.join(sorted(min(missing, key=len)))}")
    return errors


def _compare(found: dict, board_name: str, boards: dict, doc: Path, lineno: int) -> list:
    errors = []
    canonical = boards[board_name]
    for key, value in sorted(found.items()):
        if key == "variant":
            continue  # docs example blocks often omit or abbreviate the esp32 block
        if key not in canonical:
            errors.append(
                f"{doc.relative_to(REPO_ROOT)}:{lineno}: block for {board_name} sets "
                f"'{key}: {value}', but config/boards/{board_name}.yaml has no such key"
            )
        elif canonical[key] != value:
            errors.append(
                f"{doc.relative_to(REPO_ROOT)}:{lineno}: block for {board_name} sets "
                f"'{key}: {value}', but config/boards/{board_name}.yaml has "
                f"'{key}: {canonical[key]}'"
            )
    return errors


class _TolerantLoader(yaml.SafeLoader):
    """Loads a config that uses ESPHome's tags (``!secret``, ``!include``, ...) as plain text."""


_TolerantLoader.add_multi_constructor("!", lambda loader, suffix, node: f"!{suffix}")


def _code_lines(text: str) -> list[tuple[int, str]]:
    """(line number, text) of every line that is not a pure comment: a commented-out block is documentation."""
    return [(n, line) for n, line in enumerate(text.splitlines(), start=1) if not line.lstrip().startswith("#")]


def _shown(path: Path) -> Path:
    """The path as error messages name it: relative to the repository, or unchanged for a test's copy outside it."""
    return path.relative_to(REPO_ROOT) if path.is_relative_to(REPO_ROOT) else path


def _missing_buses(package_spi, starter_spi) -> list:
    """The entries of a package's ``spi:`` list that the starter's ``spi:`` list lacks or changes."""
    found = starter_spi if isinstance(starter_spi, list) else [starter_spi]
    return [bus for bus in package_spi if bus not in found]


def check_starters(boards_dir: Path = BOARDS_DIR, examples_dir: Path = EXAMPLES_DIR) -> list:
    """Errors for the starter configs: agreement with the board package, and standing alone."""
    errors = []
    secrets_file = examples_dir / SECRETS_EXAMPLE.name
    known_secrets = set(yaml.safe_load(secrets_file.read_text()) or {}) if secrets_file.exists() else set()
    if not known_secrets:
        errors.append(f"{_shown(secrets_file)}: missing or empty")
    for name, stem in sorted(STARTERS.items()):
        path = examples_dir / name
        rel = _shown(path)
        if not path.exists():
            errors.append(f"{rel}: missing; the board package {stem} needs a starter")
            continue
        text = path.read_text()
        # Secrets are read from the whole file: a commented block (the MQTT login) must find its names too.
        for secret in sorted(set(SECRET_RE.findall(text)) - known_secrets):
            errors.append(f"{rel}: uses !secret {secret}, which {SECRETS_EXAMPLE.name} does not list")
        for lineno, line in _code_lines(text):
            if "!include" in line:
                errors.append(f"{rel}:{lineno}: a starter stands alone and cannot use !include")
            if re.match(r"^packages:", line):
                errors.append(f"{rel}:{lineno}: a starter stands alone and cannot use packages:")
            if re.search(r"type:\s*local\b", line):
                errors.append(f"{rel}:{lineno}: a starter takes the component from GitHub, not a local path")
        try:
            loaded = yaml.load(text, Loader=_TolerantLoader)
        except yaml.YAMLError as err:
            errors.append(f"{rel}: not valid YAML: {err}")
            continue
        sources = [
            entry.get("source") if isinstance(entry, dict) else None for entry in loaded.get("external_components", [])
        ]
        if not any(isinstance(s, str) and s.startswith("github://") for s in sources):
            errors.append(f"{rel}: external_components must name a github:// source")
        package = yaml.load((boards_dir / f"{stem}.yaml").read_text(), Loader=_TolerantLoader)
        for block in STARTER_BLOCKS:
            if isinstance(package.get(block), list):  # `spi:` of a board with a second bus for its display
                for bus in _missing_buses(package[block], loaded.get(block)):
                    errors.append(f"{rel}: {block}: lacks {bus!r} of config/boards/{stem}.yaml")
                continue
            starter_block = loaded.get(block)
            if not isinstance(starter_block, dict):  # absent, or a list where the package has one block
                errors.append(f"{rel}: {block}: is {starter_block!r}, but config/boards/{stem}.yaml has one block")
                continue
            for key, value in package.get(block, {}).items():
                found = starter_block.get(key, "<missing>")
                if found != value:
                    errors.append(
                        f"{rel}: {block}.{key} is {found!r}, but config/boards/{stem}.yaml has {value!r}"
                    )
    return errors


class _DisplayLoader(_TolerantLoader):
    """The tolerant loader, reading ``!extend <id>`` as its id (the shared display file extends the board's panel)."""


_DisplayLoader.add_constructor("!extend", lambda loader, node: loader.construct_scalar(node))


def _entry_id(entry):
    return entry.get("id") if isinstance(entry, dict) else None


def _merge(old, new):
    """ESPHome's package merge for the keys the display files use: dicts deep-merge; a list entry merges into the
    entry with the same id (the display files repeat an id only as ``!extend <id>``), any other entry is appended."""
    if isinstance(old, dict) and isinstance(new, dict):
        merged = dict(old)
        for key, value in new.items():
            merged[key] = _merge(old[key], value) if key in old else value
        return merged
    if isinstance(old, list) and isinstance(new, list):
        merged = list(old)
        for entry in new:
            wanted = _entry_id(entry)
            target = next((i for i, o in enumerate(merged) if wanted is not None and _entry_id(o) == wanted), None)
            if target is not None:
                merged[target] = _merge(merged[target], entry)
            else:
                merged.append(entry)
        return merged
    return new


def _first_difference(found, expected, path: str = "") -> str:
    """Dotted path of the first place where two parsed YAML values differ, with both values."""
    if isinstance(found, dict) and isinstance(expected, dict):
        for key in sorted(set(found) | set(expected), key=str):
            if found.get(key, "<missing>") != expected.get(key, "<missing>"):
                return _first_difference(found.get(key, "<missing>"), expected.get(key, "<missing>"), f"{path}.{key}")
    if isinstance(found, list) and isinstance(expected, list) and len(found) == len(expected):
        for index, (f, e) in enumerate(zip(found, expected)):
            if f != e:
                return _first_difference(f, e, f"{path}[{index}]")
    return f"{path.lstrip('.')} is {found!r}, but the package has {expected!r}"


def check_display_sections(
    boards_dir: Path = BOARDS_DIR,
    examples_dir: Path = EXAMPLES_DIR,
    shared_dir: Path = CONFIG_DIR,
) -> list:
    """Errors for the status display section of each starter in DISPLAY_STARTERS."""
    errors = []
    for name, package_stem in sorted(DISPLAY_STARTERS.items()):
        path = examples_dir / name
        rel = _shown(path)
        text = path.read_text()
        lines = text.splitlines()
        begins = [i for i, line in enumerate(lines) if line.strip() == DISPLAY_BEGIN]
        ends = [i for i, line in enumerate(lines) if line.strip() == DISPLAY_END]
        if len(begins) != 1 or len(ends) != 1 or begins[0] > ends[0]:
            errors.append(f"{rel}: needs exactly one '{DISPLAY_BEGIN}' followed by one '{DISPLAY_END}'")
            continue
        if any(line.strip() for line in lines[ends[0] + 1 :]):
            errors.append(f"{rel}: the display section must be the end of the file; text follows '{DISPLAY_END}'")
        section = "\n".join(lines[begins[0] : ends[0] + 1])
        if DISPLAY_DOCS_ANCHOR not in section:
            errors.append(f"{rel}: the display section does not link {DISPLAY_DOCS_ANCHOR}")
        shared_names = [DISPLAY_SHARED] + ([] if package_stem in OWN_LAYOUT else [DISPLAY_SHARED_OLED])
        expected = yaml.load((boards_dir / f"{package_stem}.yaml").read_text(), Loader=_DisplayLoader)
        for shared_name in shared_names:
            expected = _merge(expected, yaml.load((shared_dir / shared_name).read_text(), Loader=_DisplayLoader))
        for bus in _missing_buses(expected.pop("spi", []), (yaml.load(text, Loader=_DisplayLoader) or {}).get("spi")):
            errors.append(f"{rel}: spi: lacks the display bus {bus!r} of config/boards/{package_stem}.yaml")
        loaded = yaml.load(section, Loader=_DisplayLoader) or {}
        for key in sorted(set(loaded) - set(expected), key=str):
            errors.append(f"{rel}: display section has '{key}:', which the display packages do not")
        for key, value in sorted(expected.items()):
            found = loaded.get(key, "<missing>")
            if found != value:
                errors.append(
                    f"{rel}: display section, {key}: {_first_difference(found, value)} "
                    f"(config/boards/{package_stem}.yaml and config/{', config/'.join(shared_names)})"
                )
    return errors


def main() -> int:
    boards = load_board_files()
    missing = SHIPPED_BOARDS - boards.keys()
    if missing:
        print(f"ERROR: config/boards/ is missing {sorted(missing)}", file=sys.stderr)
        return 1

    errors = []
    checked = 0
    for doc in doc_files():
        text = doc.read_text()

        for lineno, stem, block in iter_marked_yaml_blocks(text):
            if stem not in boards:
                errors.append(
                    f"{doc.relative_to(REPO_ROOT)}:{lineno}: board-pinout marker names "
                    f"'{stem}', which is not a config/boards/*.yaml file"
                )
                continue
            found = _parse_pinout_text(block)
            pin_hits = [k for k in found if k in PIN_KEYS]
            if len(pin_hits) < 1:
                errors.append(
                    f"{doc.relative_to(REPO_ROOT)}:{lineno}: board-pinout marker for '{stem}' "
                    f"sits above a block that names no pin keys"
                )
                continue
            checked += 1
            errors.extend(_compare(found, stem, boards, doc, lineno))

    errors.extend(check_board_pages(boards))
    starter_errors = check_starters()
    errors.extend(starter_errors)
    errors.extend(check_display_sections())
    checked += len(STARTERS)

    if errors:
        print("Board pinout drift between the docs, the starters and config/boards/:\n", file=sys.stderr)
        for e in errors:
            print(f"  {e}", file=sys.stderr)
        return 1

    print(f"board-pinout-sync: {checked} documented pinout block(s) and starter(s) match config/boards/")
    return 0


if __name__ == "__main__":
    sys.exit(main())
