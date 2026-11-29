#!/usr/bin/env python3
"""Schema and self-consistency validation for the golden-frame corpus.

Checks every capture YAML under tests/corpus/captures/**/*.yaml:
  * required fields present, `key`, `source.origin`, and `source.captured_with` hold allowed
    values;
  * `hex` is well-formed (even count of hex digits, whitespace-tolerant);
  * frame byte count is >= FRAME_MIN_SIZE (+2 when `crc: present`);
  * CTRL0 length bits (bits [4:0] = frame_length - 1, CRC bytes not counted) agree with the
    non-CRC byte count — mirrors proto_frame.cpp parse()/frame_length();
  * CRC-CCITT (poly 0x1021 reversed = 0x8408, init 0x0000) matches the trailing 2 bytes where
    `crc: present` — ported from crc_ccitt() in proto_frame.cpp;
  * duplicate `id` across the whole corpus is a hard error;
  * `phy: io_2g4` captures carry their PSDU header, `crc: absent`, io 2.4 GHz channel
    frequencies, `t_us` times and well-formed `wake_train`s; no capture mixes `t_ms` and `t_us`
    (tests/corpus/README.md "2.4 GHz captures");
  * `expect.*` keys are restricted to the set build.py actually consumes, and `expect.frames`
    cannot have more entries than were captured — both are otherwise silently accepted by
    build.py's dict.get()/index-bounded lookups, defeating the "expectations are
    human-verified" rule (see tests/corpus/README.md).

`key: corpus` cryptographic promises are enforced: every 0x3C/0x3D HMAC in a `key: corpus`
capture must verify under the public corpus key (protolib.CORPUS_SYSTEM_KEY, mirroring
tests/support/test_helpers.h :: TEST_SYSTEM_KEY). Independently of `key:`, ANY capture (any key
mode) containing a 0x32 key-transfer frame — pushed (0x31/0x3C/0x32) or pulled (0x38/0x32) — whose
payload does not decrypt to the corpus key, or that cannot be decrypted because its preceding
frames are missing, is a hard failure — this is the safety net that stops an un-re-keyed raw
pairing capture (which would leak a real system key) from ever being committed, regardless of what
its `key:` field claims.

The same two-tier treatment applies to 1W: a CMD_ONEWAY_ADD_CONTROLLER (0x30) frame's `enc_key`
directly encodes recoverable key material (wrapped only under the public TRANSFER_KEY, same as
0x32), so it is checked unconditionally, same severity as the 0x32 check. Its optional
out-of-length MAC trailer and the MAC of every other 1W frame do not encode the key directly, so
they follow the 0x3D tier: enforced only for `key: corpus` captures. "Every other 1W frame" is one
rule, not a list per command: any frame with the 1W protocol bit set that is not 0x30 must end
`seq(2) + mac(6)` inside its declared length (remove-controller 0x39, the hub's EXECUTE 0x00
commands, a remote's 0x20, ...) and its MAC, over `cmd + data` with the sequence, must verify under
the corpus key. A 1W frame of any other shape fails (fail closed). `key: unknown` captures hold real
remotes' frames, signed with keys that are not ours to check, and are left alone.

Run via `make corpus-validate` (part of the `lint` composite). Dependencies: PyYAML, cryptography.
"""

import re
import subprocess
import sys
from pathlib import Path

import yaml

sys.path.insert(0, str(Path(__file__).resolve().parent))
from build import CLASSIFICATION_ENUM, DEFAULT_PHY, PHY_ENUM  # noqa: E402
from naming import PHASES, id_naming_problem, phase_of_id  # noqa: E402,F401
import protolib  # noqa: E402
from protolib import CTRL0_LENGTH_MASK, FRAME_MAX_SIZE, FRAME_MIN_SIZE, HMAC_SIZE, crc_ccitt  # noqa: E402
from protolib import parse_hex as protolib_parse_hex  # noqa: E402

REPO_ROOT = Path(__file__).resolve().parent.parent.parent
CAPTURES_DIR = REPO_ROOT / "tests" / "corpus" / "captures"

ALLOWED_KEY_MODES = {"corpus", "unknown"}
ALLOWED_ORIGINS = {"own-hardware", "github-issue", "contributor", "synthetic-bootstrap", "reference-material"}
# Mirrors ingest.py's --captured-with choices — build.py hard-requires source.captured_with
# (render_capture() reads capture["source"]["captured_with"] unconditionally) but validate.py
# didn't check it was present, so a hand-edited or older capture missing it passed validation
# and then died in build.py with a raw KeyError traceback instead of a readable message.
ALLOWED_CAPTURED_WITH = {"sx1276", "sx1262", "lr1121", "other", "synthetic"}
ALLOWED_DIRS = {"tx", "rx"}
ALLOWED_CRC = {"present", "absent"}
# `phy` (capture level, default io_868): the band a capture's frames were on. io_2g4 frames are the
# same io frames, carried in 802.15.4 PSDUs, so every frame check applies to them unchanged.
ALLOWED_PHYS = set(PHY_ENUM)
WAKE_TRAIN_REQUIRED_KEYS = {"frames_captured", "first_counter", "last_counter"}
WAKE_TRAIN_TIME_KEYS = {"first_t_us", "last_t_us"}
# What a timed io_2g4 capture's `t_us` stamps mean (`t_us_stamp:`): the instant in the frame it refers to
# and the clock's tick. build.py hands both to the C++ tests, which size their tolerances from them.
STAMP_AT_VALUES = {"frame_end", "sfd"}
STAMP_KEYS = {"at", "resolution_us"}


def check_names_and_citations(seen_ids: dict) -> list:
    """filename == id, capture lives in its phase directory, and every cited capture path resolves.

    The corpus is `tests/corpus/captures/<phase>/<id>.yaml` with `filename == id` and `<phase>`
    the phase token of the id. A citation from code/docs is that path — optionally line-wrapped
    through a comment lead, or ending in a `*` glob / `{a,b}` brace group. Nothing checked these
    before, and a rename silently rotted them. (Bare `` `<id>` `` mentions are intentionally not
    checked: too many unrelated snake_case tokens in the docs to tell apart without a
    false-positive storm.)
    """
    problems: list = []
    real_dir = CAPTURES_DIR.resolve() == (REPO_ROOT / "tests" / "corpus" / "captures").resolve()
    valid_ids = set()  # ids that pass id_naming_problem() — safe to call phase_of_id() on

    for cid, path in seen_ids.items():
        if path.stem != cid:
            problems.append(f"{path}: filename stem {path.stem!r} != id {cid!r} (filename must equal id)")
        naming = id_naming_problem(cid)
        if naming:
            problems.append(f"{path}: id {cid!r} {naming} (see tests/corpus/README.md 'Naming convention')")
            continue
        valid_ids.add(cid)
        if real_dir and path.parent.name != phase_of_id(cid):
            problems.append(
                f"{path}: capture is in {path.parent.name!r}/ but its phase is {phase_of_id(cid)!r} "
                f"— move it to tests/corpus/captures/{phase_of_id(cid)}/"
            )

    # The citation half only makes sense against the real, complete corpus — skip it when a
    # caller has pointed CAPTURES_DIR at a scratch dir (the tool self-tests do this).
    if not real_dir:
        return problems

    try:
        tracked = subprocess.run(
            ["git", "-C", str(REPO_ROOT), "ls-files",
             "components", "tests", "scripts", "docs", "README.md"],
            capture_output=True, text=True, check=True,
        ).stdout.split()
    except (subprocess.CalledProcessError, FileNotFoundError):
        return problems  # not a git checkout — skip the citation half

    # Scan source/doc files AND the capture YAMLs themselves — the corpus cross-references itself
    # in `description:`/`note:` prose, and a rename rots those exactly as it rots a code comment.
    scan = [
        REPO_ROOT / f for f in tracked
        if f.rsplit(".", 1)[-1] in ("h", "hpp", "cpp", "c", "py", "md", "yaml", "yml")
        and not f.startswith("docs/doxygen/")
        and not f.startswith("scripts/corpus/tests/")  # self-tests carry deliberately-fake citations
    ]
    # join a path split across a comment continuation: "<...>captures/\n /// exchange/foo.yaml"
    unwrap = re.compile(r"[ \t]*\n[ \t]*(?:///?|\*|#)+[ \t]*")
    # tests/corpus/captures/<phase>/<stem>[*].yaml.  The <phase>/ dir group is optional (so a
    # stale flat citation still fails resolution) and accepts a `*` (so `*/synthetic_*.yaml` is
    # checked). The stem accepts `{a,b}` brace groups anywhere and must contain at least one
    # underscore outside a brace — every real id has several — so a fake path like "foo/bar.yaml"
    # in an unrelated predicate test is not mistaken for a citation.
    tok = r"(?:[A-Za-z0-9_]|\{[A-Za-z0-9_,]+\})"
    path_ref = re.compile(
        r"tests/corpus/captures/(?:([a-z0-9_]+|\*)/)?"
        rf"({tok}*_{tok}*)(\*)?\.yaml"
    )

    def expand(stem: str):
        """Cartesian-expand every {a,b} group in a stem."""
        out = [stem]
        while True:
            nxt = []
            grew = False
            for s in out:
                m = re.search(r"\{([A-Za-z0-9_,]+)\}", s)
                if not m:
                    nxt.append(s)
                    continue
                grew = True
                nxt += [s[:m.start()] + opt + s[m.end():] for opt in m.group(1).split(",")]
            out = nxt
            if not grew:
                return out

    for f in scan:
        try:
            text = f.read_text(encoding="utf-8", errors="replace")
        except OSError:
            continue
        joined = unwrap.sub("", text)
        rel = f.relative_to(REPO_ROOT)
        for phase_dir, stem, glob_star in path_ref.findall(joined):
            for cand in expand(stem):
                matches = [cid for cid in valid_ids if cid == cand or (glob_star and cid.startswith(cand))]
                if not matches:
                    shown = f"{phase_dir + '/' if phase_dir else ''}{cand}{glob_star}.yaml"
                    problems.append(f"{rel}: cites tests/corpus/captures/{shown} — no such capture")
                    continue
                if phase_dir and phase_dir != "*" and any(phase_of_id(cid) != phase_dir for cid in matches):
                    problems.append(
                        f"{rel}: cites tests/corpus/captures/{phase_dir}/{cand}{glob_star}.yaml — "
                        f"wrong phase dir (capture is under {phase_of_id(matches[0])}/)"
                    )
    return problems

# --- Mirrors the expect-schema keys scripts/corpus/build.py actually consumes -------------
# A key outside these sets is silently ignored by build.py (dict.get() just returns None), so
# a typo'd expectation (e.g. `cmdd:` instead of `cmd:`) would never be checked despite the human
# believing they wrote a verified expectation. Fail loudly here instead.
ALLOWED_EXPECT_KEYS = {"frames", "exchange", "device", "oneway"}
ALLOWED_EXPECT_FRAME_KEYS = {"cmd", "start", "end", "protocol", "classification", "hmac_valid"}
ALLOWED_EXPECT_EXCHANGE_KEYS = {"kind", "outcome"}
ALLOWED_EXPECT_DEVICE_KEYS = {"reported_position", "reported_tilt", "name"}
ALLOWED_EXPECT_ONEWAY_KEYS = {"intent", "target_type", "originator", "acei", "am_state"}
# `none` asserts the frame is not an A/M switch report; the other three are oneway_mode_switch_name()'s values.
ALLOWED_ONEWAY_AM_STATES = {"auto", "manual", "unknown", "none"}

# Names only — imported from build.py::CLASSIFICATION_ENUM rather than hand-mirrored, so a new
# disposition name needs one coordinated edit (there, plus the static_assert in
# corpus_classification_test.cpp) instead of two. validate.py only needs to reject typos before
# they reach build.py's own hard-error; the numeric mapping stays in build.py.
ALLOWED_CLASSIFICATIONS = set(CLASSIFICATION_ENUM)


class ValidationError(Exception):
    """A single capture failed validation; carries a human-readable message."""


def parse_hex(hex_str: str, context: str) -> bytes:
    """Thin, error-context-carrying adapter over protolib.parse_hex (the canonical implementation)."""
    compact = "".join(hex_str.split())
    if len(compact) % 2 != 0:
        raise ValidationError(f"{context}: hex string has an odd number of digits: {hex_str!r}")
    try:
        return protolib_parse_hex(hex_str)
    except ValueError as exc:
        raise ValidationError(f"{context}: hex string is not valid hex: {hex_str!r} ({exc})") from exc


def require(condition: bool, message: str) -> None:
    if not condition:
        raise ValidationError(message)


def validate_frame(frame: dict, index: int, capture_id: str) -> None:
    context = f"{capture_id} frame[{index}]"
    for field in ("dir", "hex", "crc"):
        require(field in frame, f"{context}: missing required field '{field}'")

    require(frame["dir"] in ALLOWED_DIRS, f"{context}: dir must be one of {sorted(ALLOWED_DIRS)}, got {frame['dir']!r}")
    require(frame["crc"] in ALLOWED_CRC, f"{context}: crc must be one of {sorted(ALLOWED_CRC)}, got {frame['crc']!r}")

    raw = parse_hex(frame["hex"], context)
    crc_present = frame["crc"] == "present"
    non_crc_len = len(raw) - 2 if crc_present else len(raw)

    require(
        non_crc_len >= FRAME_MIN_SIZE,
        f"{context}: frame is {non_crc_len} bytes (excluding CRC), below FRAME_MIN_SIZE={FRAME_MIN_SIZE}",
    )
    # A frame's non-CRC bytes are either exactly the CTRL0-declared length, or that length plus
    # the out-of-length MAC trailer some 1W frames carry (a CMD 0x30 add-controller payload
    # overflows CTRL0's 5-bit length field alongside its MAC — see
    # reference_1w_enrollment_add_controller_kat.yaml — so the MAC rides after the declared
    # length instead, mirrored by proto_frame.cpp parse()'s two accepted shapes, IoFrame::has_mac).
    # The declared length alone can never exceed FRAME_MAX_SIZE (CTRL0's 5-bit field), so the
    # widest legal non_crc_len is FRAME_MAX_SIZE + HMAC_SIZE; this still hard-rejects a genuinely
    # oversized or otherwise-malformed frame rather than going blind to it.
    max_non_crc_len = FRAME_MAX_SIZE + HMAC_SIZE
    require(
        non_crc_len <= max_non_crc_len,
        f"{context}: frame is {non_crc_len} bytes (excluding CRC), above FRAME_MAX_SIZE+HMAC_SIZE={max_non_crc_len}",
    )

    ctrl0 = raw[0]
    expected_declared = (ctrl0 & CTRL0_LENGTH_MASK) + 1
    has_mac_trailer = non_crc_len == expected_declared + HMAC_SIZE
    require(
        expected_declared == non_crc_len or has_mac_trailer,
        f"{context}: CTRL0 length bits imply {expected_declared} bytes (or {expected_declared + HMAC_SIZE} bytes "
        f"with a MAC trailer), but captured non-CRC length is {non_crc_len}",
    )

    if crc_present:
        payload = raw[:non_crc_len]
        computed = crc_ccitt(payload)
        captured_crc = raw[non_crc_len] | (raw[non_crc_len + 1] << 8)
        require(
            computed == captured_crc,
            f"{context}: CRC mismatch — computed 0x{computed:04X}, captured 0x{captured_crc:04X}",
        )


def validate_wake_train(frame: dict, context: str) -> None:
    """A 2.4 GHz wake train folded onto the START frame it precedes (tests/corpus/README.md)."""
    train = frame["wake_train"]
    require(isinstance(train, dict), f"{context}: wake_train must be a mapping")
    require_known_keys(train, WAKE_TRAIN_REQUIRED_KEYS | WAKE_TRAIN_TIME_KEYS, f"{context}: wake_train")
    missing = WAKE_TRAIN_REQUIRED_KEYS - train.keys()
    require(not missing, f"{context}: wake_train lacks {sorted(missing)}")
    require(all(isinstance(v, int) and not isinstance(v, bool) and v >= 0 for v in train.values()),
            f"{context}: wake_train values must be non-negative integers")
    raw = parse_hex(frame["hex"], context)
    require(protolib.is_start(raw[0]), f"{context}: a wake train precedes a START frame, and this frame is not one")
    require(train["last_counter"] == 0,
            f"{context}: wake_train.last_counter is {train['last_counter']}, but a train counts down to 0 before the "
            "frame it wakes the receiver for")
    span = train["first_counter"] - train["last_counter"] + 1
    require(1 <= train["frames_captured"] <= span,
            f"{context}: wake_train.frames_captured {train['frames_captured']} does not fit counters "
            f"{train['first_counter']}..{train['last_counter']} ({span} frames)")
    times = WAKE_TRAIN_TIME_KEYS & train.keys()
    require(bool(times) == ("t_us" in frame),
            f"{context}: wake_train carries first_t_us/last_t_us exactly when its frame carries t_us")
    if times:
        require(times == WAKE_TRAIN_TIME_KEYS, f"{context}: wake_train needs both first_t_us and last_t_us")
        require(train["first_t_us"] <= train["last_t_us"] <= frame["t_us"],
                f"{context}: wake_train times must satisfy first_t_us <= last_t_us <= the frame's t_us")


def validate_stamp(data: dict, capture_id: str) -> None:
    """The optional capture-level `t_us_stamp: {at, resolution_us}` of a timed io_2g4 capture."""
    stamp = data["t_us_stamp"]
    require(isinstance(stamp, dict), f"{capture_id}: t_us_stamp must be a mapping")
    require_known_keys(stamp, STAMP_KEYS, f"{capture_id}: t_us_stamp")
    require(STAMP_KEYS <= stamp.keys(), f"{capture_id}: t_us_stamp needs {sorted(STAMP_KEYS)}")
    require(stamp["at"] in STAMP_AT_VALUES, f"{capture_id}: t_us_stamp.at must be one of {sorted(STAMP_AT_VALUES)}")
    require(isinstance(stamp["resolution_us"], int) and not isinstance(stamp["resolution_us"], bool)
            and stamp["resolution_us"] >= 1, f"{capture_id}: t_us_stamp.resolution_us must be a positive integer")
    require(any("t_us" in frame for frame in data["frames"]), f"{capture_id}: t_us_stamp describes t_us, which no frame has")


def validate_phy(data: dict, capture_id: str) -> None:
    """Band-specific rules: io_2g4 carries its PSDU header, no io CRC, io channel frequencies,
    µs timestamps and folded wake trains; io_868 carries none of the 2.4 GHz fields.
    """
    phy = data.get("phy", DEFAULT_PHY)
    require(phy in ALLOWED_PHYS, f"{capture_id}: phy must be one of {sorted(ALLOWED_PHYS)}, got {phy!r}")
    frames = data["frames"]
    has_t_ms = any("t_ms" in frame for frame in frames)
    has_t_us = any("t_us" in frame for frame in frames)
    require(not (has_t_ms and has_t_us), f"{capture_id}: frames mix t_ms and t_us; a capture uses one time base")
    if phy == DEFAULT_PHY:
        require("psdu_header" not in data, f"{capture_id}: psdu_header belongs to phy: io_2g4 captures only")
        require("t_us_stamp" not in data, f"{capture_id}: t_us_stamp belongs to phy: io_2g4 captures only")
        for index, frame in enumerate(frames):
            for key in ("t_us", "wake_train"):
                require(key not in frame, f"{capture_id} frame[{index}]: {key} belongs to phy: io_2g4 captures only")
        return

    header = protolib.IO_2G4_PSDU_HEADER
    require(parse_hex(str(data.get("psdu_header", "")), f"{capture_id}: psdu_header") == header,
            f"{capture_id}: an io_2g4 capture needs psdu_header: \"{header.hex(' ').upper()}\"")
    require(not has_t_ms, f"{capture_id}: io_2g4 frames are timed in t_us, not t_ms")
    if "t_us_stamp" in data:
        validate_stamp(data, capture_id)
    for index, frame in enumerate(frames):
        context = f"{capture_id} frame[{index}]"
        require(frame["crc"] == "absent", f"{context}: io_2g4 frames carry no io CRC on air, so crc must be absent")
        freq = frame.get("freq", 0)
        require(freq == 0 or freq in protolib.IO_2G4_FREQS_HZ,
                f"{context}: freq {freq} is not an io 2.4 GHz channel {sorted(protolib.IO_2G4_FREQS_HZ)}")
        if "t_us" in frame:
            require(isinstance(frame["t_us"], int) and frame["t_us"] >= 0,
                    f"{context}: t_us must be a non-negative integer")
        if "wake_train" in frame:
            validate_wake_train(frame, context)


def require_known_keys(mapping: dict, allowed: set, context: str) -> None:
    unknown = set(mapping.keys()) - allowed
    require(not unknown, f"{context}: unknown key(s) {sorted(unknown)}; expected one of {sorted(allowed)}")


def validate_expect(expect: dict, frame_count: int, capture_id: str) -> None:
    """Fail loudly on unknown expect.* keys and on more expect.frames entries than were captured
    — both are silently accepted by build.py today, defeating the "expectations are
    human-verified" rule (the extra/misspelled expectation is simply never checked).
    """
    require(isinstance(expect, dict), f"{capture_id}: 'expect' must be a mapping")
    require_known_keys(expect, ALLOWED_EXPECT_KEYS, f"{capture_id}: expect")

    expect_frames = expect.get("frames")
    if expect_frames is not None:
        require(isinstance(expect_frames, list), f"{capture_id}: expect.frames must be a list")
        require(
            len(expect_frames) <= frame_count,
            f"{capture_id}: expect.frames has {len(expect_frames)} entries but only {frame_count} "
            "frame(s) were captured — the extra entries would be silently ignored by build.py",
        )
        for index, expect_frame in enumerate(expect_frames):
            require(isinstance(expect_frame, dict), f"{capture_id}: expect.frames[{index}] must be a mapping")
            require_known_keys(expect_frame, ALLOWED_EXPECT_FRAME_KEYS, f"{capture_id}: expect.frames[{index}]")
            if "classification" in expect_frame:
                require(
                    expect_frame["classification"] in ALLOWED_CLASSIFICATIONS,
                    f"{capture_id}: expect.frames[{index}].classification must be one of "
                    f"{sorted(ALLOWED_CLASSIFICATIONS)}, got {expect_frame['classification']!r}",
                )

    exchange = expect.get("exchange")
    if exchange is not None:
        require(isinstance(exchange, dict), f"{capture_id}: expect.exchange must be a mapping")
        require_known_keys(exchange, ALLOWED_EXPECT_EXCHANGE_KEYS, f"{capture_id}: expect.exchange")

    device = expect.get("device")
    if device is not None:
        require(isinstance(device, dict), f"{capture_id}: expect.device must be a mapping")
        require_known_keys(device, ALLOWED_EXPECT_DEVICE_KEYS, f"{capture_id}: expect.device")

    oneway = expect.get("oneway")
    if oneway is not None:
        require(isinstance(oneway, dict), f"{capture_id}: expect.oneway must be a mapping")
        require_known_keys(oneway, ALLOWED_EXPECT_ONEWAY_KEYS, f"{capture_id}: expect.oneway")
        if "am_state" in oneway:
            require(
                oneway["am_state"] in ALLOWED_ONEWAY_AM_STATES,
                f"{capture_id}: expect.oneway.am_state must be one of {sorted(ALLOWED_ONEWAY_AM_STATES)}",
            )


def _non_crc_raw_frame(frame: dict) -> "protolib.RawFrame":
    """Wrap a YAML frame dict as a protolib.RawFrame holding exactly the non-CRC bytes, so byte
    offsets (cmd, data, HMAC/key-transfer payload) line up regardless of `crc: present/absent` —
    reuses protolib's own triple-finders instead of re-deriving frame shape logic here.
    """
    raw = bytes.fromhex("".join(frame["hex"].split()))
    if frame.get("crc") == "present":
        raw = raw[:-2]
    return protolib.RawFrame(frame["dir"], raw.hex())


# CMD_ONEWAY_ADD_CONTROLLER captures whose enc_key wraps a synthetic, publicly-published
# (CC0-1.0) documentation example — `01020304050607080910111213141516` — rather than any real
# device's key. `origin: reference-material` alone does not imply this (velux_kux100_pairing_full.yaml is reference-material and still encodes a real installation's real key, so it
# still had to be re-keyed); the distinction this set captures is specifically "is there a real
# key behind these bytes".
#
# These captures' value is being byte-exact against their published source, so re-keying them
# would defeat their purpose rather than protect anything — see oneway_add_controller_kat.yaml's
# own description (reference_1w_enrollment_add_controller_kat.yaml), and OneWayEnrollment.AddControllerReproducesPublishedVector / ProtoCrypto.
# Create1wHmacMatchesPublishedAddControllerVector / ProtoCrypto.Crypt1wKeyMatchesPublishedAddControllerVector,
# which all pin this exact vector by id. Add to this set only for a capture with the same
# property: a synthetic, published example vector, checked and reasoned about individually.
KNOWN_PUBLIC_VECTOR_IDS = {"reference_1w_enrollment_add_controller_kat"}


def validate_crypto(data: dict, capture_id: str) -> None:
    """Crypto enforcement — see module docstring. Frames are already known well-formed by the
    time this runs (validate_frame ran first), so CTRL0-implied length == actual length holds.
    """
    frames = [_non_crc_raw_frame(frame) for frame in data["frames"]]

    transfers = protolib.find_key_transfers(frames)
    for transfer in transfers:
        require(
            len(protolib.non_crc_bytes(transfer.transfer)) >= FRAME_MIN_SIZE + protolib.AES_KEY_SIZE,
            f"{capture_id}: 0x32 key-transfer frame payload is shorter than {protolib.AES_KEY_SIZE} bytes",
        )
        require(
            len(transfer.challenge) == protolib.HMAC_SIZE,
            f"{capture_id}: the challenge a 0x32 key-transfer is masked with is shorter than expected",
        )
        decrypted = protolib.crypt_key(transfer.iv_data, transfer.challenge, transfer.encrypted_payload)
        require(
            decrypted == protolib.CORPUS_SYSTEM_KEY,
            f"{capture_id}: SECURITY: a 0x32 key-transfer frame's payload does not decrypt to the public "
            "corpus key — this capture must be re-keyed (scripts/corpus/ingest.py --rekey or rekey_capture.py) "
            "before it can ever be committed; committing it as-is would leak whatever real key it currently encodes",
        )
    # A 0x32 neither finder can place (its 0x31/0x3C or 0x38 was not captured) can't be checked
    # above, so it can't be proven not to hold a real key: refuse it rather than let it through.
    placed = {id(transfer.transfer) for transfer in transfers}
    for frame in frames:
        require(
            protolib.frame_cmd(frame) != protolib.CMD_KEY_TRANSFER or id(frame) in placed,
            f"{capture_id}: SECURITY: a 0x32 key-transfer frame has no preceding 0x31/0x3C (push) or 0x38 "
            "(pull) to decrypt it with, so it cannot be shown to hold the corpus key — include the frames it "
            "was masked with, or leave the 0x32 out of the capture",
        )

    # Same severity as the 0x32 check above, same reason: enc_key directly encodes recoverable key
    # material, wrapped only under the public TRANSFER_KEY (see crypt_1w_key()'s doxygen). Checked
    # unconditionally — a capture claiming `key: unknown` gets no pass here either — except the
    # narrow, explicit KNOWN_PUBLIC_VECTOR_IDS allowlist (see its own comment for why).
    for frame in protolib.find_oneway_add_controller_frames(frames):
        if capture_id in KNOWN_PUBLIC_VECTOR_IDS:
            continue
        parts = protolib.oneway_add_controller_parts(frame)
        unwrapped = protolib.crypt_1w_key(parts.src, parts.enc_key)
        require(
            unwrapped == protolib.CORPUS_SYSTEM_KEY,
            f"{capture_id}: SECURITY: a 0x30 add-controller frame's enc_key does not unwrap to the public "
            "corpus key — this capture must be re-keyed (scripts/corpus/ingest.py --rekey "
            "--oneway-key-from <path>) before it can ever be committed; committing it as-is would leak "
            "whatever real 1W controller key it currently encodes",
        )

    if data["key"] != "corpus":
        return

    for origin, challenge, response in protolib.find_challenge_response_triples(frames):
        challenge_raw = challenge.raw()
        response_raw = response.raw()
        require(
            len(challenge_raw) >= FRAME_MIN_SIZE + protolib.HMAC_SIZE,
            f"{capture_id}: 0x3C challenge frame is shorter than expected",
        )
        require(
            len(response_raw) >= FRAME_MIN_SIZE + protolib.HMAC_SIZE,
            f"{capture_id}: 0x3D challenge-response frame payload is shorter than {protolib.HMAC_SIZE} bytes",
        )
        parts = protolib.hmac_parts(origin, challenge, response)
        require(
            protolib.verify_hmac(parts.transcript, parts.hmac, parts.challenge, protolib.CORPUS_SYSTEM_KEY),
            f"{capture_id}: key: corpus promise broken — a 0x3D HMAC does not verify under the public "
            "corpus key",
        )

    # Self-authenticated frames (0x2A: payload = [challenge | HMAC]) carry a complete
    # challenge-response with no surrounding frames to pair them with, so the loop above cannot
    # see them — they are opaque blobs to a reader and were, until a real capture turned up,
    # invisible to this enforcement too.
    for frame in protolib.find_self_authenticated_frames(frames):
        transcript, self_challenge, self_hmac = protolib.self_auth_parts(frame)
        require(
            protolib.verify_hmac(transcript, self_hmac, self_challenge, protolib.CORPUS_SYSTEM_KEY),
            f"{capture_id}: key: corpus promise broken — the HMAC half of a self-authenticated "
            f"0x{protolib.CMD_DISCOVER_SPE_REQ:02X} payload does not verify under the public corpus key "
            "(re-key it with scripts/corpus/ingest.py --rekey or rekey_capture.py)",
        )

    # 0x30's enc_key is already checked unconditionally above (and guaranteed, by that check
    # having passed, to already unwrap to CORPUS_SYSTEM_KEY) — here only its optional trailer MAC
    # (real Somfy hardware omits it — protolib.oneway_add_controller_parts()'s docstring) is
    # checked, gated on key: corpus like every other MAC-only check in this function.
    for frame in protolib.find_oneway_add_controller_frames(frames):
        parts = protolib.oneway_add_controller_parts(frame)
        if not parts.trailer:
            continue
        span = bytes([protolib.CMD_ONEWAY_ADD_CONTROLLER]) + parts.enc_key
        require(
            protolib.create_1w_hmac(span, parts.sequence, protolib.CORPUS_SYSTEM_KEY) == parts.trailer,
            f"{capture_id}: key: corpus promise broken — a 0x30 add-controller frame's MAC trailer does not "
            "verify under the public corpus key",
        )

    # Every other 1W frame ends `seq + mac` (protolib.oneway_mac_parts()). Fail closed: a 1W
    # frame of a shape the tools do not know cannot be checked, so it cannot be committed as
    # `key: corpus` either -- a new 1W command must be modelled (or its capture left `key:
    # unknown`) rather than slip through unchecked.
    for frame in protolib.find_oneway_mac_frames(frames):
        parts = protolib.oneway_mac_parts(frame)
        require(
            parts is not None,
            f"{capture_id}: key: corpus capture holds a 1W frame ({frame.raw().hex().upper()}) that does "
            "not end seq(2) + mac(6) inside its declared length, so its MAC cannot be checked -- teach "
            "protolib.oneway_mac_parts() the shape, or mark the capture `key: unknown`",
        )
        require(
            protolib.create_1w_hmac(parts.span, parts.sequence, protolib.CORPUS_SYSTEM_KEY) == parts.mac,
            f"{capture_id}: key: corpus promise broken -- the MAC of a 1W 0x{frame.raw()[8]:02X} frame does "
            "not verify under the public corpus key (re-key it with scripts/corpus/ingest.py --rekey "
            "--oneway-key-from <path>)",
        )


# Phases whose captures the host replay suites drive through the real engine
# (tests/corpus/corpus_exchange_replay_test.cpp, corpus_pairing_replay_test.cpp).
REPLAY_PHASES = frozenset({"exchange", "statuspoll", "pairing", "discovery"})


def unreplayed_capture_warning(data: dict, phase: str) -> "str | None":
    """Why a capture that could drive a replay isn't one, or None.

    A capture in a replay phase that transmitted something but has no `expect.exchange` is never
    replayed: its frames still face every per-frame check, but its timing and the engine's answer
    to it go unasserted. That is legitimate for an excerpt missing frames, a multi-exchange log or
    a roll-call, and worth a look otherwise, so it is a warning, not an error. A capture with no
    `tx` frame (passive traffic) has nothing to replay and never warns.
    """
    if phase not in REPLAY_PHASES:
        return None
    if not any(frame.get("dir") == "tx" for frame in data.get("frames", [])):
        return None
    if "exchange" in (data.get("expect") or {}):
        return None
    return f"{data['id']}: {phase} capture has tx frames but no expect.exchange, so no replay suite runs it"


def validate_capture(data: dict, path: Path, check_crypto: bool = True) -> str:
    """Validate one capture; returns its id. `check_crypto=False` skips validate_crypto(), for an
    ingester checking the shape of a capture that still holds real key material before re-keying.
    """
    for field in ("id", "description", "source", "key", "frames"):
        require(field in data, f"{path}: missing required top-level field '{field}'")

    capture_id = data["id"]
    require(isinstance(capture_id, str) and capture_id, f"{path}: 'id' must be a non-empty string")

    require(data["key"] in ALLOWED_KEY_MODES, f"{capture_id}: key must be one of {sorted(ALLOWED_KEY_MODES)}")

    source = data["source"]
    require(isinstance(source, dict), f"{capture_id}: 'source' must be a mapping")
    for field in ("origin", "captured_with", "device", "date"):
        require(field in source, f"{capture_id}: source.{field} is required")
    require(
        source["origin"] in ALLOWED_ORIGINS,
        f"{capture_id}: source.origin must be one of {sorted(ALLOWED_ORIGINS)}, got {source['origin']!r}",
    )
    require(
        source["captured_with"] in ALLOWED_CAPTURED_WITH,
        f"{capture_id}: source.captured_with must be one of {sorted(ALLOWED_CAPTURED_WITH)}, "
        f"got {source['captured_with']!r}",
    )

    frames = data["frames"]
    require(isinstance(frames, list) and len(frames) > 0, f"{capture_id}: 'frames' must be a non-empty list")
    for index, frame in enumerate(frames):
        validate_frame(frame, index, capture_id)
    validate_phy(data, capture_id)

    if "expect" in data:
        validate_expect(data["expect"], len(frames), capture_id)

    if check_crypto:
        validate_crypto(data, capture_id)

    return capture_id


def main() -> int:
    if not CAPTURES_DIR.is_dir():
        print(f"error: captures directory not found: {CAPTURES_DIR}", file=sys.stderr)
        return 1

    paths = sorted(CAPTURES_DIR.rglob("*.yaml"))
    if not paths:
        print("validate.py: no capture YAML files found (nothing to validate)")
        return 0

    seen_ids: dict = {}
    errors: list = []
    warnings: list = []
    total_frames = 0

    for path in paths:
        try:
            with path.open(encoding="utf-8") as handle:
                data = yaml.safe_load(handle)
            capture_id = validate_capture(data, path)
        except ValidationError as exc:
            errors.append(str(exc))
            continue
        except yaml.YAMLError as exc:
            errors.append(f"{path}: YAML parse error: {exc}")
            continue

        warning = unreplayed_capture_warning(data, path.parent.name)
        if warning is not None:
            warnings.append(warning)

        if capture_id in seen_ids:
            errors.append(f"{path}: duplicate id '{capture_id}' (already used by {seen_ids[capture_id]})")
        else:
            seen_ids[capture_id] = path
            total_frames += len(data["frames"])

    errors.extend(check_names_and_citations(seen_ids))

    if warnings:
        print(f"validate.py: {len(warnings)} warning(s), not replayed (see tests/corpus/README.md, Timed replay):",
              file=sys.stderr)  # fmt: skip
        for warning in warnings:
            print(f"  warning: {warning}", file=sys.stderr)

    if errors:
        print("validate.py: FAILED", file=sys.stderr)
        for error in errors:
            print(f"  {error}", file=sys.stderr)
        return 1

    print(f"validate.py: OK ({len(seen_ids)} captures, {total_frames} frames)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
