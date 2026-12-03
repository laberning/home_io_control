#!/usr/bin/env python3
"""Self-tests for the golden-frame corpus toolchain (protolib.py / ingest.py / validate.py).

Stdlib `assert`-based, no pytest — mirrors scripts/check-tuning-sync.py's dependency-light
style. Fixtures under scripts/corpus/tests/data/ are trimmed excerpts of real on-air logs
(plus one synthetic mangled paste exercising the fallback tier).

Run via `build/tools/venv/bin/python scripts/corpus/tests/run_tests.py` (`make tools`); wired into `make corpus-validate`.
Exits non-zero with a description of the first failure.
"""

import argparse
import contextlib
import copy
import io
import subprocess
import sys
import tempfile
from pathlib import Path
from types import SimpleNamespace

import yaml

REPO_ROOT = Path(__file__).resolve().parent.parent.parent.parent
SCRIPTS_DIR = REPO_ROOT / "scripts" / "corpus"
DATA_DIR = Path(__file__).resolve().parent / "data"

sys.path.insert(0, str(SCRIPTS_DIR))
from bridle import bridle as bridle_module  # noqa: E402  (the trace tests build Bridle messages)
import build as build_module  # noqa: E402
import ingest as ingest_module  # noqa: E402
import protolib  # noqa: E402
import reply_latency as reply_latency_module  # noqa: E402
import rekey_capture as rekey_capture_module  # noqa: E402
import ingest_2g4 as ingest_2g4_module  # noqa: E402
import validate as validate_module  # noqa: E402


def _read(name: str) -> str:
    return (DATA_DIR / name).read_text(encoding="utf-8")


def test_clean_io_capture_sx1262() -> None:
    frames = protolib.parse_log(_read("clean_io_capture_sx1262.txt"))
    assert len(frames) == 2, f"expected 2 frames, got {len(frames)}"
    assert [f.direction for f in frames] == ["rx", "rx"]
    assert not any(f.unverified for f in frames), "clean io_capture lines must not be unverified"
    expected0 = bytes.fromhex("96 00 26 94 11 E6 73 34 04 05 00 00 00 C8 00 00 19 E6 73 34 00 00 00".replace(" ", ""))
    assert frames[0].raw() == expected0, f"frame0 bytes mismatch: {frames[0].raw().hex()}"
    assert frames[0].freq == 868250000
    assert frames[0].chip == "sx1262"
    assert not frames[0].crc_present(), "23-byte payload matches CTRL0 length exactly (0x96 -> 23) — no CRC"

    expected1 = bytes.fromhex("11 B3 A1 98 44 05 00 02 00 C8 00 00 00 B3 A1 98 10 00".replace(" ", ""))
    assert frames[1].raw() == expected1, f"frame1 bytes mismatch: {frames[1].raw().hex()}"
    assert frames[1].freq == 869850000


def test_io_frame_legacy_dedup_and_no_cmd_field() -> None:
    frames = protolib.parse_log(_read("io_frame_legacy.txt"))
    # The io_capture tx_frame + io_frame TX lines describe the same physical frame and must
    # merge into one; the standalone io_frame RX line (no cmd= field, older firmware shape) is
    # a second, distinct frame.
    assert len(frames) == 2, f"expected 2 frames after dedup, got {len(frames)}"
    tx, rx = frames
    assert tx.direction == "tx"
    assert rx.direction == "rx"
    expected_tx = bytes.fromhex("50 20 7F 59 58 31 BA F7 00 01 E7 D4 00 20 32 00 00".replace(" ", ""))
    assert tx.raw() == expected_tx, f"tx bytes mismatch: {tx.raw().hex()}"
    assert tx.freq == 868950000, "merge must keep the (agreeing) freq from either side"
    assert tx.chip == "sx1276", "merge must keep chip from the io_capture side (io_frame has none)"
    assert not tx.unverified

    expected_rx = bytes.fromhex("0E 00 31 BA F7 7F 59 58 3C EE 4B 9D FE 53 07".replace(" ", ""))
    assert rx.raw() == expected_rx, f"rx bytes mismatch: {rx.raw().hex()}"
    assert not rx.unverified, "the no-cmd= io_frame shape must still be recognized (not fallback tier)"
    assert not rx.crc_present(), "15-byte payload matches CTRL0 length exactly (0x0E -> 15) — no CRC"


def test_no_crc_write_private() -> None:
    frames = protolib.parse_log(_read("no_crc_write_private.txt"))
    assert len(frames) == 1
    frame = frames[0]
    expected = bytes.fromhex(
        "F5 00 00 00 3F 2F 9A 98 20 02 03 05 02 00 0F 84 FF FC 46 0E AC 87".replace(" ", "")
    )
    assert frame.raw() == expected, f"bytes mismatch: {frame.raw().hex()}"
    assert len(frame.raw()) == protolib.ctrl0_implied_length(frame.raw()[0]) == 22
    assert not frame.crc_present(), "22-byte payload matches CTRL0 length exactly (0xF5 -> 22) — no CRC"


def test_mangled_paste_fallback_tier() -> None:
    frames = protolib.parse_log(_read("mangled_paste.txt"))
    assert len(frames) == 1, f"expected exactly 1 recovered frame, got {len(frames)}"
    frame = frames[0]
    assert frame.unverified, "fallback-tier extraction must be marked unverified"
    expected = bytes.fromhex("50 20 7F 59 58 31 BA F7 00 01 E7 D4 00 20 32 00 00".replace(" ", ""))
    assert frame.raw() == expected, f"fallback extraction bytes mismatch: {frame.raw().hex()}"


def test_io_frame_only_retry_not_merged() -> None:
    # Regression for a false merge found ingesting a real io_capture-disabled log: two
    # genuinely distinct io_frame-only TX lines with identical bytes (a retried PRIVATE status
    # poll retransmitting the exact same request after a first-response timeout) must stay two
    # frames, not collapse into one via the io_capture/io_frame dedup heuristic.
    frames = protolib.parse_log(_read("io_frame_only_retry.txt"))
    assert len(frames) == 2, f"expected 2 distinct retry frames, got {len(frames)}"
    assert frames[0].direction == frames[1].direction == "tx"
    assert frames[0].raw() == frames[1].raw(), "both retries carry the identical request payload"
    assert frames[0].chip is None and frames[1].chip is None, "io_frame-only lines never carry chip"


def test_merge_prefers_nonzero_freq_and_t_ms() -> None:
    # Reproduces the observed firmware quirk: a retried DISCOVER_REQ's
    # io_capture tx_frame entry logs freq=0/ts=0 (no capture context at that call site), while
    # the paired io_frame entry for the exact same transmission carries the real freq.
    a = protolib.RawFrame("tx", "C8 00 00 00 3B C0 FF EE 28", freq=0, t_ms=0, chip="sx1262", unverified=False)
    b = protolib.RawFrame("tx", "C8 00 00 00 3B C0 FF EE 28", freq=868950000, t_ms=1234, chip=None, unverified=False)
    assert protolib._same_physical_frame(a, b)
    merged = protolib._merge_frames(a, b)
    assert merged.freq == 868950000
    assert merged.t_ms == 1234
    assert merged.chip == "sx1262"


def test_crc_ccitt_matches_known_vector() -> None:
    # Cross-check against tests/corpus/captures/oneway/synthetic_oneway_close.yaml, whose bytes
    # were generated from the real C++ crc_ccitt() (tests/corpus/corpus_bootstrap_dump_test.cpp).
    payload = bytes.fromhex("EC 00 00 00 BF AA BB CC 00 01 41 C8 00".replace(" ", ""))
    assert protolib.crc_ccitt(payload) == 0x7E35, f"crc mismatch: 0x{protolib.crc_ccitt(payload):04X}"


def test_uart_encode_matches_cpp() -> None:
    # Vectors printed by the C++ uart_encode_packet() (radio_soft_phy.cpp). The first is the
    # SX1276 sync word, whose encoding tests/radio/radio_soft_phy_test.cpp derives the SX1262
    # sync register from; the second covers all-zero, all-one and both single-bit edge bytes plus
    # the ones padding of a partial last byte.
    assert protolib.uart_encode(bytes([0x55, 0xFF, 0x33])) == bytes.fromhex("555FF667")
    assert protolib.uart_encode(bytes([0x00, 0x01, 0x80, 0xFE, 0xA5])) == bytes.fromhex("0050100CFF52FF")


def _valid_capture_dict() -> dict:
    """A minimal, self-consistent capture — the same bytes as
    tests/corpus/captures/oneway/synthetic_oneway_close.yaml (real crc_ccitt() output, see
    test_crc_ccitt_matches_known_vector above), as a plain dict for validate_capture()/
    render_frame(), which both take dicts directly — no temp files needed for schema tests.
    """
    return {
        "id": "self_test_valid",
        "description": "schema self-test fixture",
        "source": {
            "origin": "synthetic-bootstrap",
            "captured_with": "synthetic",
            "device": "self-test fixture",
            "date": "2026-07-06",
        },
        "key": "unknown",
        "frames": [
            {
                "dir": "rx",
                "freq": 868950000,
                "hex": "EC 00 00 00 BF AA BB CC 00 01 41 C8 00 35 7E",
                "crc": "present",
            }
        ],
        "expect": {
            "frames": [{"cmd": 0x00, "start": True, "end": True, "protocol": "1w"}],
        },
    }


def _assert_validation_fails(data: dict, needle: str) -> None:
    try:
        validate_module.validate_capture(data, Path("<self-test>"))
    except validate_module.ValidationError as exc:
        assert needle in str(exc), f"expected {needle!r} in error, got: {exc}"
        return
    raise AssertionError(f"expected ValidationError containing {needle!r}, but validation passed")


def test_validate_ctrl0_length_mismatch_is_rejected() -> None:
    data = copy.deepcopy(_valid_capture_dict())
    # 0xEC -> 0xED changes the CTRL0 length bits (0x0C -> 0x0D) without changing the byte count.
    data["frames"][0]["hex"] = "ED 00 00 00 BF AA BB CC 00 01 41 C8 00 35 7E"
    _assert_validation_fails(data, "CTRL0 length bits")


def test_validate_crc_mismatch_is_rejected() -> None:
    data = copy.deepcopy(_valid_capture_dict())
    data["frames"][0]["hex"] = "EC 00 00 00 BF AA BB CC 00 01 41 C8 00 00 00"
    _assert_validation_fails(data, "CRC mismatch")


def test_validate_unknown_expect_key_is_rejected() -> None:
    data = copy.deepcopy(_valid_capture_dict())
    data["expect"]["not_a_real_expect_key"] = True
    _assert_validation_fails(data, "unknown key(s)")


def test_validate_over_length_expect_frames_is_rejected() -> None:
    data = copy.deepcopy(_valid_capture_dict())
    data["expect"]["frames"].append({"cmd": 0x01})
    _assert_validation_fails(data, "expect.frames has")


def test_validate_bad_classification_name_is_rejected() -> None:
    data = copy.deepcopy(_valid_capture_dict())
    data["expect"]["frames"][0]["classification"] = "NOT_A_REAL_DISPOSITION"
    _assert_validation_fails(data, "classification must be one of")


def test_validate_warns_on_replayable_capture_without_expect_exchange() -> None:
    capture = _valid_capture_dict()
    capture["frames"][0]["dir"] = "tx"
    capture.pop("expect", None)
    assert validate_module.unreplayed_capture_warning(capture, "exchange") is not None
    # Asserting the exchange silences it.
    capture["expect"] = {"exchange": {"kind": "direct", "outcome": "success"}}
    assert validate_module.unreplayed_capture_warning(capture, "exchange") is None
    # A phase without a replay suite never warns.
    capture.pop("expect")
    assert validate_module.unreplayed_capture_warning(capture, "oneway") is None
    # Passive traffic (no tx frame) has nothing to replay.
    capture["frames"][0]["dir"] = "rx"
    assert validate_module.unreplayed_capture_warning(capture, "statuspoll") is None


def test_naming_convention_id_parsing() -> None:
    import naming

    ok = [
        "somfy_awning_exchange_open_sx1276",
        "somfy_izymo_dimmer_statuspoll_light_off_lr1121",
        "somfy_rs100_pairing_key_exchange_retry_success",  # 'exchange' word inside the scenario is fine
        "selfpair_pairing_sx1262_device_sx1276_hub",
        "wind_sensor_oneway_execute_sx1276",
        "reference_1w_enrollment_add_controller_kat",
    ]
    for cid in ok:
        assert naming.id_naming_problem(cid) is None, f"{cid!r} should be a valid id"

    assert naming.phase_of_id("somfy_rs100_pairing_key_exchange_retry_success") == "pairing", \
        "phase is the FIRST phase token, not a later one in the scenario"
    assert naming.phase_of_id("somfy_awning_exchange_open_sx1276") == "exchange"

    bad = {
        "somfy_awning_open_sx1276": "no phase token",
        "somfy_dimmer_exchange_on": "unregistered subject",
        "velux_windwo_probe_x": "typo'd subject",
        "exchange_open_sx1276": "phase token but no subject before it",
    }
    for cid, why in bad.items():
        assert naming.id_naming_problem(cid) is not None, f"{cid!r} should be rejected ({why})"

    try:
        naming.phase_of_id("no_phase_here")
    except ValueError:
        pass
    else:
        raise AssertionError("phase_of_id() must raise ValueError (not a bare StopIteration) for a phaseless id")


def test_validate_citation_regex_covers_every_shape() -> None:
    """The path_ref regex must match brace / dir-glob / stem-glob / stale-dir citation forms.

    The regex is a function local in validate.check_names_and_citations; this reproduces it
    verbatim, so a divergence here is a prompt to keep the two in sync.
    """
    import re

    tok = r"(?:[A-Za-z0-9_]|\{[A-Za-z0-9_,]+\})"
    path_ref = re.compile(
        r"tests/corpus/captures/(?:([a-z0-9_]+|\*)/)?" + rf"({tok}*_{tok}*)(\*)?\.yaml"
    )
    cases = {
        "tests/corpus/captures/oneway/somfy_smoove_oneway_{open,close,stop}_sx1276.yaml": ("oneway", 3),
        "tests/corpus/captures/*/synthetic_*.yaml": ("*", 1),
        "tests/corpus/captures/somfy_awning/exchange_open_sx1276.yaml": ("somfy_awning", 1),
        "tests/corpus/captures/exchange/somfy_awning_exchange_ack_reports_stale_target_*.yaml": ("exchange", 1),
    }
    for text, (want_dir, want_expansions) in cases.items():
        found = path_ref.findall(text)
        assert found, f"regex must match {text!r}"
        got_dir, stem, _ = found[0]
        assert got_dir == want_dir, f"{text!r}: dir group {got_dir!r} != {want_dir!r}"
    # A fake path with an underscore-free stem must NOT be treated as a citation.
    assert not path_ref.findall("tests/corpus/captures/foo/bar.yaml")


def test_validate_flags_stale_and_wrong_phase_citations(tmp_helpers=None) -> None:
    """check_names_and_citations() catches a stale-dir citation and a wrong-phase-dir citation."""
    seen = {
        "somfy_awning_exchange_open_sx1276": Path("x/exchange/somfy_awning_exchange_open_sx1276.yaml"),
    }
    # Point the scan at a throwaway tree containing one .md with two bad citations.
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        (root / "components").mkdir()
        (root / "components" / "x.h").write_text(
            "// see tests/corpus/captures/somfy_awning/exchange_open_sx1276.yaml\n"
            "// and tests/corpus/captures/pairing/somfy_awning_exchange_open_sx1276.yaml\n",
            encoding="utf-8",
        )
        subprocess.run(["git", "init", "-q"], cwd=root, check=True)
        subprocess.run(["git", "add", "-A"], cwd=root, check=True)
        orig_root, orig_dir = validate_module.REPO_ROOT, validate_module.CAPTURES_DIR
        try:
            validate_module.REPO_ROOT = root
            validate_module.CAPTURES_DIR = root / "tests" / "corpus" / "captures"
            (root / "tests" / "corpus" / "captures").mkdir(parents=True)
            problems = validate_module.check_names_and_citations(seen)
        finally:
            validate_module.REPO_ROOT, validate_module.CAPTURES_DIR = orig_root, orig_dir
    joined = " ".join(problems)
    assert "somfy_awning/exchange_open_sx1276.yaml — no such capture" in joined, joined
    assert "wrong phase dir" in joined, joined


def test_build_partial_flag_expectation_is_rejected() -> None:
    # build.py's own hard-error: start/end/protocol must be specified all together
    # or not at all — a partial set would silently assert false for the missing two.
    frame = {"dir": "rx", "hex": "EC 00 00 00 BF AA BB CC 00 01 41 C8 00", "crc": "absent"}
    try:
        build_module.render_frame("self_test", 0, frame, {"start": True})
    except SystemExit as exc:
        assert "partial flag expectation" in str(exc)
        return
    raise AssertionError("expected build.py to reject a partial start/end/protocol expectation")


def test_build_output_is_deterministic() -> None:
    # Invariant 0.5.5: build.py's output must be byte-identical across runs (no timestamps, no
    # unordered iteration) — rendering the real corpus twice must produce the same bytes.
    captures = build_module.load_captures()
    first = build_module.render(captures)
    second = build_module.render(captures)
    assert first == second, "build.py render() must be byte-identical across repeated runs"


def test_end_to_end_scaffold_validate_build_roundtrip() -> None:
    """ingest.py on a fixture log -> validate.py on its output passes -> build.py compiles it.

    Uses a throwaway temp directory (auto-cleaned) — this output is a tool self-test artifact,
    never corpus material.
    """
    with tempfile.TemporaryDirectory() as tmp:
        tmp_path = Path(tmp)
        captures_dir = tmp_path / "captures"
        captures_dir.mkdir()
        output_yaml = captures_dir / "synthetic_probe_scaffold_smoke.yaml"

        argv = [
            str(DATA_DIR / "clean_io_capture_sx1262.txt"),
            "--id",
            "synthetic_probe_scaffold_smoke",
            "--device",
            "self-test fixture",
            "--captured-with",
            "sx1262",
            "--origin",
            "github-issue",
            "--issue",
            "https://github.com/laberning/home_io_control/issues/3",
            "--date",
            "2026-07-06",
            "-o",
            str(output_yaml),
        ]
        rc = _run_ingest_main(argv)
        assert rc == 0, "ingest.py should exit 0 on a well-formed fixture"
        assert output_yaml.is_file(), "ingest.py must write the requested output file"

        original_captures_dir = validate_module.CAPTURES_DIR
        try:
            validate_module.CAPTURES_DIR = captures_dir
            assert validate_module.main() == 0, "validate.py must accept the scaffolded capture"
        finally:
            validate_module.CAPTURES_DIR = original_captures_dir

        original_build_captures_dir = build_module.CAPTURES_DIR
        original_output_path = build_module.OUTPUT_PATH
        try:
            build_module.CAPTURES_DIR = captures_dir
            build_module.OUTPUT_PATH = tmp_path / "corpus_generated.h"
            assert build_module.main() == 0, "build.py must compile the scaffolded capture"
            assert build_module.OUTPUT_PATH.is_file()
            generated = build_module.OUTPUT_PATH.read_text(encoding="utf-8")
            assert "synthetic_probe_scaffold_smoke" in generated
        finally:
            build_module.CAPTURES_DIR = original_build_captures_dir
            build_module.OUTPUT_PATH = original_output_path
    # tmp (and the throwaway scaffold/generated header) is deleted on context-manager exit.


def test_build_main_skips_rewrite_when_unchanged() -> None:
    # Guards the incremental host build (finding #1): if build.py rewrote the header on every
    # run, its mtime would bump on every `make unit-test`, forcing the corpus-dependent test
    # TUs to recompile even when no capture changed.
    original_output_path = build_module.OUTPUT_PATH
    with tempfile.TemporaryDirectory() as tmp:
        try:
            build_module.OUTPUT_PATH = Path(tmp) / "corpus_generated.h"
            assert build_module.main() == 0
            first_mtime = build_module.OUTPUT_PATH.stat().st_mtime_ns
            assert build_module.main() == 0
            second_mtime = build_module.OUTPUT_PATH.stat().st_mtime_ns
            assert first_mtime == second_mtime, "second run with unchanged captures must not rewrite the file"
        finally:
            build_module.OUTPUT_PATH = original_output_path


def _run_ingest_main(argv: "list[str]") -> int:
    old_argv = sys.argv
    try:
        sys.argv = ["ingest.py"] + argv
        return ingest_module.main()
    finally:
        sys.argv = old_argv


def test_crypto_kat_vectors_match_cpp() -> None:
    """Python port (protolib.create_hmac) must reproduce the vectors generated from the real
    C++ implementation (tests/corpus/corpus_bootstrap_dump_test.cpp :: DISABLED_PrintCryptoKatVectors),
    pinned again as a hardcoded C++ test in tests/corpus/corpus_crypto_test.cpp. A divergence between
    the two implementations fails this gate.
    """
    kat_path = SCRIPTS_DIR / "tests" / "data" / "crypto_kat.yaml"
    with kat_path.open(encoding="utf-8") as handle:
        kat = yaml.safe_load(handle)
    key = bytes.fromhex(kat["key"].replace(" ", ""))
    challenge = bytes.fromhex(kat["challenge"].replace(" ", ""))
    assert key == protolib.CORPUS_SYSTEM_KEY, "crypto_kat.yaml key must match protolib.CORPUS_SYSTEM_KEY"
    for vector in kat["vectors"]:
        data = bytes.fromhex(vector["data"].replace(" ", ""))
        expected_hmac = bytes.fromhex(vector["hmac"].replace(" ", ""))
        got = protolib.create_hmac(data, challenge, key)
        assert got == expected_hmac, f"{vector['name']}: got {got.hex().upper()}, expected {expected_hmac.hex().upper()}"
    pull_iv = bytes([protolib.CMD_LAUNCH_KEY_TRANSFER]) + challenge
    expected_pull = bytes.fromhex(kat["pull_key_transfer"].replace(" ", ""))
    got = protolib.crypt_key(pull_iv, challenge, key)
    assert got == expected_pull, f"pull_key_transfer: got {got.hex().upper()}, expected {expected_pull.hex().upper()}"


# --- --rekey pipeline self-tests -------------------------------------------------------------

_REKEY_CONTROLLER_ID = bytes.fromhex("112233")
_REKEY_DEVICE_ID = bytes.fromhex("AABBCC")


def _make_raw_frame(direction: str, ctrl0_flags: int, dst: bytes, src: bytes, cmd: int, data: bytes) -> "protolib.RawFrame":
    total_len = protolib.FRAME_MIN_SIZE + len(data)
    ctrl0 = (ctrl0_flags & 0xE0) | ((total_len - 1) & 0x1F)
    raw = bytes([ctrl0, 0x00]) + dst + src + bytes([cmd]) + data
    return protolib.RawFrame(direction, raw.hex())


def _build_synthetic_exchange(real_key: bytes) -> "list[protolib.RawFrame]":
    """tx EXECUTE-shaped origin -> rx 0x3C challenge -> tx 0x3D response, HMAC computed under
    `real_key` exactly as create_challenge_resp() would (proto_commands.cpp): transcript =
    [origin.cmd] + origin.data.
    """
    origin_data = bytes([0x01, 0x02, 0x03])
    origin = _make_raw_frame("tx", 0x40, _REKEY_DEVICE_ID, _REKEY_CONTROLLER_ID, 0x00, origin_data)
    challenge_bytes = bytes([0x11, 0x22, 0x33, 0x44, 0x55, 0x66])
    challenge = _make_raw_frame("rx", 0x00, _REKEY_CONTROLLER_ID, _REKEY_DEVICE_ID, protolib.CMD_CHALLENGE_REQ,
                                challenge_bytes)
    transcript = bytes([0x00]) + origin_data
    real_hmac = protolib.create_hmac(transcript, challenge_bytes, real_key)
    response = _make_raw_frame("tx", 0x00, _REKEY_DEVICE_ID, _REKEY_CONTROLLER_ID, protolib.CMD_CHALLENGE_RESP,
                               real_hmac)
    return [origin, challenge, response]


def _write_fake_key_file(key: bytes) -> Path:
    """Writes a scratch key file under build/ (git-ignored, confirmed by --rekey's own check)
    so the self-test can exercise --system-key-from's git-ignore refusal honestly rather than
    special-casing it away.
    """
    path = REPO_ROOT / "build" / "corpus" / "_test_rekey_key.txt"
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(key.hex(), encoding="utf-8")
    return path


def test_rekey_happy_path_rewrites_hmac_under_corpus_key() -> None:
    real_key = bytes([0xA5] * 16)
    frames = _build_synthetic_exchange(real_key)
    key_path = _write_fake_key_file(real_key)
    try:
        args = SimpleNamespace(system_key_from=str(key_path), remap=[], role=[])
        returned_key, warnings, node_map = ingest_module.apply_rekey(frames, args)
        assert returned_key == real_key
        assert warnings == []
        assert node_map == {}

        response_raw = frames[2].raw()
        rewritten_hmac = response_raw[protolib.FRAME_MIN_SIZE:protolib.FRAME_MIN_SIZE + protolib.HMAC_SIZE]
        origin_data = bytes([0x01, 0x02, 0x03])
        transcript = bytes([0x00]) + origin_data
        challenge_bytes = bytes([0x11, 0x22, 0x33, 0x44, 0x55, 0x66])
        assert protolib.verify_hmac(transcript, rewritten_hmac, challenge_bytes, protolib.CORPUS_SYSTEM_KEY), (
            "rekeyed HMAC must verify under the corpus key")
        assert not protolib.verify_hmac(transcript, rewritten_hmac, challenge_bytes, real_key), (
            "rekeyed HMAC must NOT still verify under the real key — it must have been rewritten, not just checked")
    finally:
        key_path.unlink(missing_ok=True)


def test_rekey_tamper_abort() -> None:
    """A captured HMAC that does not verify under the resolved real key must hard-abort —
    never silently pass through or produce output.
    """
    real_key = bytes([0xA5] * 16)
    frames = _build_synthetic_exchange(real_key)
    response_raw = bytearray(frames[2].raw())
    response_raw[-1] ^= 0xFF  # corrupt the last HMAC byte
    frames[2].hex_bytes = bytes(response_raw).hex()

    key_path = _write_fake_key_file(real_key)
    try:
        args = SimpleNamespace(system_key_from=str(key_path), remap=[], role=[])
        try:
            ingest_module.apply_rekey(frames, args)
            raise AssertionError("expected RekeyError on a tampered/corrupted captured HMAC")
        except ingest_module.RekeyError:
            pass
    finally:
        key_path.unlink(missing_ok=True)


def test_rekey_refuses_non_gitignored_key_path() -> None:
    args = SimpleNamespace(system_key_from=str(REPO_ROOT / "README.md"), remap=[], role=[])
    try:
        ingest_module.resolve_system_key(args)
        raise AssertionError("expected RekeyError for a key path that is not git-ignored")
    except ingest_module.RekeyError:
        pass


def test_rekey_output_safety_scan_trips_on_key_leakage() -> None:
    real_key = bytes([0x5A] * 16)
    leaking_frame = _make_raw_frame("tx", 0x00, _REKEY_DEVICE_ID, _REKEY_CONTROLLER_ID, 0x32, real_key)
    try:
        ingest_module.assert_no_key_leakage([leaking_frame], real_key)
        raise AssertionError("expected RekeyError when a frame still contains the real key's bytes")
    except ingest_module.RekeyError:
        pass
    # A frame that does NOT contain the key must pass cleanly.
    clean_frame = _make_raw_frame("tx", 0x00, _REKEY_DEVICE_ID, _REKEY_CONTROLLER_ID, 0x32, bytes(16))
    ingest_module.assert_no_key_leakage([clean_frame], real_key)  # must not raise


def test_find_challenge_response_triple_device_side_response() -> None:
    """The protocol is symmetric: a controller can challenge a *device*'s response (tx 0x3C, rx
    0x3D), and the device HMACs its own preceding frame. Matching only tx 0x3D would leave such
    HMACs unrewritten by --rekey and unchecked by validate.py — see
    tests/corpus/captures/pairing/velux_kux100_pairing_full.yaml for the real capture.
    """
    origin_data = bytes([0xB6, 0x2B, 0xBB])
    origin = _make_raw_frame("rx", 0x00, _REKEY_CONTROLLER_ID, _REKEY_DEVICE_ID, 0x37, origin_data)
    challenge = _make_raw_frame("tx", 0x00, _REKEY_DEVICE_ID, _REKEY_CONTROLLER_ID, protolib.CMD_CHALLENGE_REQ,
                                bytes([0x64, 0x45, 0xE0, 0x81, 0xDC, 0x93]))
    response = _make_raw_frame("rx", 0x80, _REKEY_CONTROLLER_ID, _REKEY_DEVICE_ID, protolib.CMD_CHALLENGE_RESP,
                               bytes(protolib.HMAC_SIZE))
    triples = protolib.find_challenge_response_triples([origin, challenge, response])
    assert len(triples) == 1, f"expected 1 device-side triple, got {len(triples)}"
    found_origin, found_challenge, found_response = triples[0]
    assert found_origin is origin, "origin must be the responder's own preceding frame, not the challenger's"
    assert found_challenge is challenge and found_response is response
    parts = protolib.hmac_parts(found_origin, found_challenge, found_response)
    assert parts.transcript == bytes([0x37]) + origin_data, f"transcript mismatch: {parts.transcript.hex()}"

    # The ordinary controller-side direction must still resolve exactly as before.
    controller_side = protolib.find_challenge_response_triples(_build_synthetic_exchange(bytes([0xA5] * 16)))
    assert len(controller_side) == 1, "controller-side 0x3D must still be found"
    assert controller_side[0][0].direction == "tx"


# --- rekey_capture.py self-tests (re-key from the capture's own 0x32 frame) --------------------


def _synthetic_pairing_capture_yaml(real_key: bytes) -> str:
    """A pairing capture as it looks *before* re-keying: a 0x31/0x3C/0x32 triple carrying
    `real_key`, plus a device-side 0x3D HMAC computed under the same key.
    """
    challenge_bytes = bytes([0x11, 0x22, 0x33, 0x44, 0x55, 0x66])
    key_init = _make_raw_frame("tx", 0x40, _REKEY_DEVICE_ID, _REKEY_CONTROLLER_ID, protolib.CMD_KEY_INIT, b"")
    challenge = _make_raw_frame("rx", 0x00, _REKEY_CONTROLLER_ID, _REKEY_DEVICE_ID, protolib.CMD_CHALLENGE_REQ,
                                challenge_bytes)
    transfer = _make_raw_frame("tx", 0x00, _REKEY_DEVICE_ID, _REKEY_CONTROLLER_ID, protolib.CMD_KEY_TRANSFER,
                               protolib.crypt_key(bytes([protolib.CMD_KEY_INIT]), challenge_bytes, real_key))
    origin_data = bytes([0xB6, 0x2B, 0xBB])
    origin = _make_raw_frame("rx", 0x00, _REKEY_CONTROLLER_ID, _REKEY_DEVICE_ID, 0x37, origin_data)
    challenge2_bytes = bytes([0x64, 0x45, 0xE0, 0x81, 0xDC, 0x93])
    challenge2 = _make_raw_frame("tx", 0x00, _REKEY_DEVICE_ID, _REKEY_CONTROLLER_ID, protolib.CMD_CHALLENGE_REQ,
                                 challenge2_bytes)
    response = _make_raw_frame("rx", 0x80, _REKEY_CONTROLLER_ID, _REKEY_DEVICE_ID, protolib.CMD_CHALLENGE_RESP,
                               protolib.create_hmac(bytes([0x37]) + origin_data, challenge2_bytes, real_key))

    frames = [key_init, challenge, transfer, origin, challenge2, response]
    frame_yaml = "".join(
        f'  - dir: {f.direction}\n    hex: "{f.hex_bytes.upper()}"\n    crc: absent\n    note: "note {i}"\n'
        for i, f in enumerate(frames))
    return (
        "id: self_test_rekey_capture\n"
        "description: >\n  pre-re-key self-test fixture\n"
        "source:\n  device: \"self-test fixture\"\n  captured_with: other\n  firmware: null\n"
        "  date: 2026-08-09\n  origin: reference-material\n  issue: null\n"
        "key: unknown\n"
        "frames:\n" + frame_yaml
    )


def test_rekey_capture_recovers_key_from_capture_and_rewrites_text() -> None:
    real_key = bytes([0x3C] * 15 + [0x01])
    text = _synthetic_pairing_capture_yaml(real_key)
    capture = yaml.safe_load(text)
    frames = rekey_capture_module.load_frames(capture)
    original_hex = [f.hex_bytes for f in frames]

    recovered = rekey_capture_module.recover_system_key(frames)
    assert recovered == real_key, "the key must be recovered from the capture's own 0x32 payload"

    hmac_count, transfer_count = ingest_module.rekey_2w_frames(frames, recovered, protolib.CORPUS_SYSTEM_KEY)
    assert (hmac_count, transfer_count) == (1, 1), f"expected 1 HMAC + 1 key-transfer rewrite, got {hmac_count}/{transfer_count}"

    rendered, changed = rekey_capture_module.rewrite_text(text, frames, original_hex)
    assert changed == 2, f"only the two crypto-bearing frames may change, got {changed}"
    assert "key: corpus\n" in rendered and "key: unknown\n" not in rendered
    for i in range(6):
        assert f'note "note {i}"' not in rendered  # sanity: notes are quoted, not mangled
        assert f'note: "note {i}"' in rendered, "hand-written notes must survive the rewrite verbatim"

    # The re-keyed result must satisfy validate.py's own crypto enforcement, and no longer hold
    # anything derived from the real key.
    rekeyed = yaml.safe_load(rendered)
    validate_module.validate_crypto(rekeyed, rekeyed["id"])  # must not raise
    rekey_capture_module.assert_output_is_clean(rendered, rekeyed, real_key)  # must not raise


def test_rekey_capture_refuses_already_rekeyed_and_keyless_captures() -> None:
    text = _synthetic_pairing_capture_yaml(protolib.CORPUS_SYSTEM_KEY)
    frames = rekey_capture_module.load_frames(yaml.safe_load(text))
    try:
        rekey_capture_module.recover_system_key(frames)
        raise AssertionError("expected RekeyError on an already-re-keyed capture")
    except ingest_module.RekeyError as exc:
        assert "already re-keyed" in str(exc), exc

    # No 0x32 frame at all: there is nothing to recover, and the tool must say so rather than
    # silently emitting an unchanged `key: corpus` capture.
    try:
        rekey_capture_module.recover_system_key(_build_synthetic_exchange(bytes([0xA5] * 16)))
        raise AssertionError("expected RekeyError on a capture with no key-transfer frame")
    except ingest_module.RekeyError as exc:
        assert "no key transfer" in str(exc), exc


def test_rekey_capture_refuses_committable_input() -> None:
    """The pre-re-key file is a verbatim record of a real system key; any committable path is
    refused. A *tracked* path is refused too — re-keying an already-committed capture is not a
    supported repair (it is deleted and re-recorded instead), so the tool must not offer one.
    """
    for committable in (REPO_ROOT / "README.md", REPO_ROOT / "not_a_real_untracked_capture.yaml"):
        try:
            rekey_capture_module.assert_input_is_not_committable(committable)
            raise AssertionError(f"expected RekeyError for a committable input path: {committable}")
        except ingest_module.RekeyError:
            pass

    # A git-ignored path inside the repo, and any path outside it, are both fine.
    rekey_capture_module.assert_input_is_not_committable(REPO_ROOT / "build" / "corpus" / "raw.yaml")
    rekey_capture_module.assert_input_is_not_committable(Path(tempfile.gettempdir()) / "raw.yaml")


def test_rekey_capture_explicit_key_for_capture_without_key_transfer() -> None:
    """The remediation path: a capture with HMACs but no 0x32 cannot self-supply its key, so the
    key comes from a git-ignored file instead. This is what fixes an own-hardware capture that was
    committed without a re-key.
    """
    real_key = bytes([0x77] * 16)
    frames = _build_synthetic_exchange(real_key)
    assert not protolib.find_key_transfers(frames), "fixture must have no 0x32 to recover from"

    key_path = _write_fake_key_file(real_key)
    try:
        resolved, how = rekey_capture_module.resolve_key(frames, str(key_path))
        assert resolved == real_key
        assert "key file" in how

        count, _ = ingest_module.rekey_2w_frames(frames, resolved, protolib.CORPUS_SYSTEM_KEY)
        assert count == 1
        rewritten = frames[2].raw()[protolib.FRAME_MIN_SIZE:protolib.FRAME_MIN_SIZE + protolib.HMAC_SIZE]
        transcript = bytes([0x00, 0x01, 0x02, 0x03])
        challenge = bytes([0x11, 0x22, 0x33, 0x44, 0x55, 0x66])
        assert protolib.verify_hmac(transcript, rewritten, challenge, protolib.CORPUS_SYSTEM_KEY)

        # Without a key file and without a 0x32, there is nothing to resolve — must not guess.
        try:
            rekey_capture_module.resolve_key(frames, None)
            raise AssertionError("expected RekeyError when neither a key file nor a 0x32 frame is available")
        except ingest_module.RekeyError:
            pass
    finally:
        key_path.unlink(missing_ok=True)


def _make_self_authenticated_frame(key: bytes, challenge: bytes) -> "protolib.RawFrame":
    """A 0x2A frame whose payload is [challenge | HMAC-over-the-command-byte] under `key`."""
    hmac = protolib.create_hmac(bytes([protolib.CMD_DISCOVER_SPE_REQ]), challenge, key)
    return _make_raw_frame("tx", 0xC0, bytes.fromhex("00003B"), _REKEY_CONTROLLER_ID,
                           protolib.CMD_DISCOVER_SPE_REQ, challenge + hmac)


def test_rekey_self_authenticated_frame_hmac_half_only() -> None:
    """A 0x2A payload carries a whole challenge-response in one frame. Only the HMAC half is
    key-derived, so only that half may be rewritten — the challenge is a real captured random
    value and must survive.
    """
    real_key = bytes([0xA5] * 16)
    challenge = bytes([0x4A, 0x15, 0xC2, 0x1F, 0x97, 0x33])
    frame = _make_self_authenticated_frame(real_key, challenge)

    assert protolib.find_self_authenticated_frames([frame]) == [frame]
    count = ingest_module.rekey_self_authenticated_frames([frame], real_key, protolib.CORPUS_SYSTEM_KEY)
    assert count == 1, f"expected 1 rewrite, got {count}"

    transcript, new_challenge, new_hmac = protolib.self_auth_parts(frame)
    assert transcript == bytes([protolib.CMD_DISCOVER_SPE_REQ])
    assert new_challenge == challenge, "the captured challenge half must not be rewritten"
    assert protolib.verify_hmac(transcript, new_hmac, challenge, protolib.CORPUS_SYSTEM_KEY), (
        "rewritten HMAC must verify under the corpus key")
    assert not protolib.verify_hmac(transcript, new_hmac, challenge, real_key), (
        "rewritten HMAC must no longer verify under the real key")


def test_rekey_self_authenticated_frame_aborts_on_unverifiable_payload() -> None:
    """Right length, wrong content: the shape assumption is wrong for this frame (or its bytes
    are corrupt), so re-keying must abort rather than overwrite real capture data with fiction.
    """
    real_key = bytes([0xA5] * 16)
    frame = _make_self_authenticated_frame(real_key, bytes([0x11] * 6))
    raw = bytearray(frame.raw())
    raw[-1] ^= 0xFF
    frame.hex_bytes = bytes(raw).hex()
    try:
        ingest_module.rekey_self_authenticated_frames([frame], real_key, protolib.CORPUS_SYSTEM_KEY)
        raise AssertionError("expected RekeyError on a [challenge|HMAC] payload that does not verify")
    except ingest_module.RekeyError:
        pass


def test_validate_enforces_self_authenticated_hmac_for_key_corpus() -> None:
    """The 0x3C/0x3D loop cannot see a self-contained challenge-response, so an un-re-keyed 0x2A
    used to pass `key: corpus` validation while still holding real-key-derived bytes.
    """
    wrong_key = bytes([0x5A] * 16)
    data = {
        "key": "corpus",
        "frames": [{"dir": "tx", "hex": _make_self_authenticated_frame(wrong_key, bytes(6)).hex_bytes,
                    "crc": "absent"}],
    }
    _assert_validation_fails_crypto(data, "self-authenticated")

    ok = {
        "key": "corpus",
        "frames": [{"dir": "tx", "hex": _make_self_authenticated_frame(protolib.CORPUS_SYSTEM_KEY, bytes(6)).hex_bytes,
                    "crc": "absent"}],
    }
    validate_module.validate_crypto(ok, "self_test_ok")  # must not raise


def _assert_validation_fails_crypto(data: dict, needle: str) -> None:
    try:
        validate_module.validate_crypto(data, "self_test_capture")
    except validate_module.ValidationError as exc:
        assert needle in str(exc), f"expected {needle!r} in error, got: {exc}"
        return
    raise AssertionError(f"expected ValidationError containing {needle!r}, but validation passed")


def test_validate_hard_fails_key_transfer_not_decrypting_to_corpus_key() -> None:
    """validate.py's 0x32 safety net must hard-fail regardless of the capture's `key:` field —
    this is what stops an un-re-keyed raw pairing capture from ever being committed.
    """
    wrong_key = bytes([0x5A] * 16)
    key_init = _make_raw_frame("tx", 0x40, _REKEY_DEVICE_ID, _REKEY_CONTROLLER_ID, protolib.CMD_KEY_INIT, b"")
    challenge_bytes = bytes([0x11, 0x22, 0x33, 0x44, 0x55, 0x66])
    challenge = _make_raw_frame("rx", 0x00, _REKEY_CONTROLLER_ID, _REKEY_DEVICE_ID, protolib.CMD_CHALLENGE_REQ,
                                challenge_bytes)
    # Encrypted under wrong_key, never rekeyed to the corpus key — this must be rejected.
    encrypted = protolib.crypt_key(bytes([protolib.CMD_KEY_INIT]), challenge_bytes, wrong_key)
    transfer = _make_raw_frame("tx", 0x00, _REKEY_DEVICE_ID, _REKEY_CONTROLLER_ID, protolib.CMD_KEY_TRANSFER,
                               encrypted)

    data = {
        "key": "unknown",  # even key:unknown must be rejected — the field is not a safety boundary
        "frames": [
            {"dir": "tx", "hex": key_init.hex_bytes, "crc": "absent"},
            {"dir": "rx", "hex": challenge.hex_bytes, "crc": "absent"},
            {"dir": "tx", "hex": transfer.hex_bytes, "crc": "absent"},
        ],
    }
    try:
        validate_module.validate_crypto(data, "fake_unsafe_pairing_capture")
        raise AssertionError("expected ValidationError for a 0x32 payload not decrypting to the corpus key")
    except validate_module.ValidationError:
        pass


def _make_oneway_mac_frame(key: bytes, cmd: int, data: bytes, sequence: int = 0x0123) -> "protolib.RawFrame":
    """A 1W frame (`cmd + data + seq(2) + mac(6)`) signed under `key` over `cmd + data`."""
    mac = protolib.create_1w_hmac(bytes([cmd]) + data, sequence, key)
    return _make_raw_frame("tx", 0xE0, bytes.fromhex("00003B"), _REKEY_CONTROLLER_ID, cmd,
                           data + bytes([sequence >> 8, sequence & 0xFF]) + mac)


def _make_oneway_unknown_shape_frame() -> "protolib.RawFrame":
    """A 1W frame whose payload is too short to carry seq + mac."""
    return _make_raw_frame("tx", 0xE0, bytes.fromhex("00003B"), _REKEY_CONTROLLER_ID, 0x5A, bytes(3))


def test_oneway_mac_parts_slices_execute_0x20_and_remove_frames() -> None:
    """One span rule for every 1W command: `cmd + data`, with seq and mac as the last 8 bytes."""
    key = bytes([0xA5] * 16)
    for cmd, data in ((0x00, bytes([0x03, 0xC8, 0x00, 0x00, 0x00, 0x00])), (0x20, b"\x01\x02"), (0x39, b"\x01"),
                      (0x20, b"")):
        frame = _make_oneway_mac_frame(key, cmd, data)
        assert protolib.find_oneway_mac_frames([frame]) == [frame]
        parts = protolib.oneway_mac_parts(frame)
        assert parts is not None and parts.data == data and parts.span == bytes([cmd]) + data
        assert parts.sequence == 0x0123
        assert protolib.create_1w_hmac(parts.span, parts.sequence, key) == parts.mac


def test_oneway_mac_parts_unknown_shape_and_exclusions() -> None:
    """Too short, or longer than declared: no parts (None). 0x30 and 2W frames are not in the set."""
    assert protolib.oneway_mac_parts(_make_oneway_unknown_shape_frame()) is None
    frame = _make_oneway_mac_frame(bytes(16), 0x00, b"\x01")
    frame.hex_bytes += "00"  # a stray byte beyond the declared length
    assert protolib.oneway_mac_parts(frame) is None
    key_wrap = _make_raw_frame("tx", 0xE0, _REKEY_DEVICE_ID, _REKEY_CONTROLLER_ID, protolib.CMD_ONEWAY_ADD_CONTROLLER,
                               bytes(20))
    two_way = _make_raw_frame("tx", 0x40, _REKEY_DEVICE_ID, _REKEY_CONTROLLER_ID, 0x00, bytes(10))
    assert protolib.find_oneway_mac_frames([key_wrap, two_way]) == []


def test_rekey_oneway_mac_frames_rewrites_execute_under_corpus_key() -> None:
    real_key = bytes([0xA5] * 16)
    data = bytes([0x03, 0xC8, 0x00, 0x00, 0x00, 0x00])
    frame = _make_oneway_mac_frame(real_key, 0x00, data)
    before = frame.raw()
    assert ingest_module.rekey_oneway_mac_frames([frame], real_key, protolib.CORPUS_SYSTEM_KEY) == 1
    after = frame.raw()
    assert after[:-protolib.HMAC_SIZE] == before[:-protolib.HMAC_SIZE], "only the MAC may change"
    parts = protolib.oneway_mac_parts(frame)
    assert protolib.create_1w_hmac(parts.span, parts.sequence, protolib.CORPUS_SYSTEM_KEY) == parts.mac
    assert protolib.create_1w_hmac(parts.span, parts.sequence, real_key) != parts.mac


def test_rekey_oneway_mac_frames_aborts_on_wrong_key_or_unknown_shape() -> None:
    real_key = bytes([0xA5] * 16)
    wrong = _make_oneway_mac_frame(bytes([0x5A] * 16), 0x00, b"\x01")
    for frame in (wrong, _make_oneway_unknown_shape_frame()):
        original = frame.hex_bytes
        try:
            ingest_module.rekey_oneway_mac_frames([frame], real_key, protolib.CORPUS_SYSTEM_KEY)
            raise AssertionError("expected RekeyError")
        except ingest_module.RekeyError:
            pass
        assert frame.hex_bytes == original, "an aborted re-key must not touch the frame"


def _oneway_capture(key_mode: str, frame: "protolib.RawFrame") -> dict:
    return {"key": key_mode, "frames": [{"dir": "tx", "hex": frame.hex_bytes, "crc": "absent"}]}


def test_validate_checks_oneway_mac_for_key_corpus_only() -> None:
    """key: corpus: a re-keyed 1W EXECUTE passes, a real-key one and an unknown shape fail;
    key: unknown captures of real remotes are left alone."""
    good = _make_oneway_mac_frame(protolib.CORPUS_SYSTEM_KEY, 0x00, b"\x01\x02")
    real = _make_oneway_mac_frame(bytes([0x5A] * 16), 0x00, b"\x01\x02")
    unknown = _make_oneway_unknown_shape_frame()
    validate_module.validate_crypto(_oneway_capture("corpus", good), "self_test_ok")
    _assert_validation_fails_crypto(_oneway_capture("corpus", real), "does not verify under the public corpus key")
    _assert_validation_fails_crypto(_oneway_capture("corpus", unknown), "does not end seq(2) + mac(6)")
    validate_module.validate_crypto(_oneway_capture("unknown", real), "self_test_unknown")
    validate_module.validate_crypto(_oneway_capture("unknown", unknown), "self_test_unknown")


def test_reply_latency_pairs_low_power_tx_requests_with_their_replies() -> None:
    dst, hub = "11 22 33", "AA BB CC"
    request = f"4B 20 {dst} {hub} 03 03 00 00"
    reply = f"96 00 {hub} {dst} 04 05 00 00"
    plain_request = f"4B 00 {dst} {hub} 03 03 00 00"
    frames = [
        {"dir": "tx", "t_ms": 100, "hex": request},
        {"dir": "rx", "t_ms": 350, "hex": reply},  # answered 250 ms after the request: counted
        {"dir": "tx", "t_ms": 1000, "hex": plain_request},
        {"dir": "rx", "t_ms": 1100, "hex": reply},  # request without the low-power bit: not counted
        {"dir": "tx", "t_ms": 2000, "hex": request},
        {"dir": "tx", "t_ms": 2700, "hex": request},  # a newer try replaces the unanswered one
        {"dir": "rx", "t_ms": 2900, "hex": reply},  # 200 ms after the newest try
        {"dir": "rx", "t_ms": 3000, "hex": request},  # an overheard request is not a hub request
        {"dir": "rx", "t_ms": 3100, "hex": reply},
        {"dir": "tx", "t_ms": 4000, "hex": request, "note": "never answered"},
    ]
    assert reply_latency_module.latencies_in_capture(frames) == [250, 200], "unexpected latencies"
    assert reply_latency_module.percentile([10, 20, 30, 40], 0.5) == 20
    assert reply_latency_module.percentile([10, 20, 30, 40], 1.0) == 40
    assert reply_latency_module.latencies_in_capture([{"dir": "tx", "hex": request}]) == [], "no stamp, no sample"
    assert reply_latency_module.latencies_in_capture(frames, low_power=False) == [100], "mains: the plain request"
# --- Pull key transfers (0x38 -> 0x32) ----------------------------------------------------------


_PULL_CHALLENGE = bytes([0x31, 0x6E, 0x71, 0xBB, 0x01, 0x49])


def _synthetic_pull_frames(real_key: bytes) -> "list[protolib.RawFrame]":
    """A key pull as seen on 2.4 GHz io: the new remote sends 0x38 with a challenge, the key
    holder answers with the masked key (IV seeded with the 0x38 frame), then the new remote
    challenges that 0x32 and the holder answers with a 0x3D over it. All under `real_key`.
    """
    launch = _make_raw_frame("tx", 0x40, _REKEY_DEVICE_ID, _REKEY_CONTROLLER_ID, protolib.CMD_LAUNCH_KEY_TRANSFER,
                             _PULL_CHALLENGE)
    masked = protolib.crypt_key(bytes([protolib.CMD_LAUNCH_KEY_TRANSFER]) + _PULL_CHALLENGE, _PULL_CHALLENGE,
                                real_key)
    transfer = _make_raw_frame("rx", 0x00, _REKEY_CONTROLLER_ID, _REKEY_DEVICE_ID, protolib.CMD_KEY_TRANSFER, masked)
    challenge_bytes = bytes([0xA6, 0x3D, 0x20, 0xCD, 0xC8, 0x0F])
    challenge = _make_raw_frame("tx", 0x00, _REKEY_DEVICE_ID, _REKEY_CONTROLLER_ID, protolib.CMD_CHALLENGE_REQ,
                                challenge_bytes)
    hmac = protolib.create_hmac(bytes([protolib.CMD_KEY_TRANSFER]) + masked, challenge_bytes, real_key)
    response = _make_raw_frame("rx", 0x80, _REKEY_CONTROLLER_ID, _REKEY_DEVICE_ID, protolib.CMD_CHALLENGE_RESP, hmac)
    return [launch, transfer, challenge, response]


def _capture_dict(frames: "list[protolib.RawFrame]", key: str) -> dict:
    return {"key": key, "frames": [{"dir": f.direction, "hex": f.hex_bytes, "crc": "absent"} for f in frames]}


def _capture_yaml(frames: "list[protolib.RawFrame]", capture_id: str) -> str:
    frame_yaml = "".join(f'  - dir: {f.direction}\n    hex: "{f.hex_bytes.upper()}"\n    crc: absent\n'
                         for f in frames)
    return (f"id: {capture_id}\n"
            "description: >\n  pre-re-key self-test fixture\n"
            "source:\n  device: \"self-test fixture\"\n  captured_with: other\n  firmware: null\n"
            "  date: 2026-09-28\n  origin: reference-material\n  issue: null\n"
            "key: unknown\n"
            "frames:\n" + frame_yaml)


def test_find_key_transfers_places_push_and_pull() -> None:
    real_key = bytes([0x42] * 16)
    pull = _synthetic_pull_frames(real_key)
    transfers = protolib.find_key_transfers(pull)
    assert len(transfers) == 1 and transfers[0].transfer is pull[1], "the 0x32 must pair with its 0x38"
    assert transfers[0].iv_data == bytes([protolib.CMD_LAUNCH_KEY_TRANSFER]) + _PULL_CHALLENGE
    assert protolib.crypt_key(*transfers[0][1:]) == real_key

    # A 0x38 in the same direction as the 0x32 is not its request, and a 0x3C in between makes it a push.
    same_dir = [pull[0], _make_raw_frame("tx", 0x00, _REKEY_DEVICE_ID, _REKEY_CONTROLLER_ID,
                                         protolib.CMD_KEY_TRANSFER, bytes(16))]
    assert not protolib.find_key_transfers(same_dir)
    push = rekey_capture_module.load_frames(yaml.safe_load(_synthetic_pairing_capture_yaml(real_key)))
    assert [t.iv_data for t in protolib.find_key_transfers(push)] == [bytes([protolib.CMD_KEY_INIT])]


def test_validate_rejects_unrekeyed_pull_transfer() -> None:
    """The security finding behind pull support: a raw pull capture used to pass validation with
    its real key recoverable. It must now fail regardless of `key:`, and pass once re-keyed.
    """
    real_key = bytes([0x5A] * 16)
    frames = _synthetic_pull_frames(real_key)
    _assert_validation_fails_crypto(_capture_dict(frames, "unknown"), "SECURITY")

    hmac_count, transfer_count = ingest_module.rekey_2w_frames(frames, real_key, protolib.CORPUS_SYSTEM_KEY)
    assert (hmac_count, transfer_count) == (1, 1), f"got {hmac_count}/{transfer_count}"
    # The 0x3D authenticates the 0x32, so it must verify over the *re-keyed* 0x32.
    validate_module.validate_crypto(_capture_dict(frames, "corpus"), "self_test_pull")  # must not raise
    assert frames[0].hex_bytes == _synthetic_pull_frames(real_key)[0].hex_bytes, "the 0x38 challenge is data"


def test_validate_rejects_unplaceable_key_transfer() -> None:
    """A 0x32 without the frames it was masked with can't be decrypted, so can't be proven safe."""
    lone = _make_raw_frame("rx", 0x00, _REKEY_CONTROLLER_ID, _REKEY_DEVICE_ID, protolib.CMD_KEY_TRANSFER,
                           bytes(range(16)))
    _assert_validation_fails_crypto(_capture_dict([lone], "unknown"), "no preceding")


def test_rekey_capture_key_from_other_capture() -> None:
    """--system-key-from-capture: an exchange with only a 0x3C/0x3D takes its key from a raw pull
    capture of the same installation. The key never reaches the output or the console.
    """
    real_key = bytes([0x6B] * 15 + [0x02])
    scratch = REPO_ROOT / "build" / "corpus"
    scratch.mkdir(parents=True, exist_ok=True)
    pull_path = scratch / "_test_raw_key_pull.yaml"
    pull_path.write_text(_capture_yaml(_synthetic_pull_frames(real_key), "self_test_pull"), encoding="utf-8")
    exchange_text = _capture_yaml(_build_synthetic_exchange(real_key), "self_test_exchange")
    try:
        frames = rekey_capture_module.load_frames(yaml.safe_load(exchange_text))
        original_hex = [f.hex_bytes for f in frames]
        out = io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(out):
            key, how = rekey_capture_module.resolve_key(frames, None, str(pull_path))
        assert key == real_key and str(pull_path) in how
        assert real_key.hex() not in out.getvalue().lower()
        ingest_module.rekey_2w_frames(frames, key, protolib.CORPUS_SYSTEM_KEY)
        rendered, _ = rekey_capture_module.rewrite_text(exchange_text, frames, original_hex)
        rekey_capture_module.assert_output_is_clean(rendered, yaml.safe_load(rendered), real_key)  # must not raise

        for bad in ((str(pull_path), str(pull_path)), (None, str(REPO_ROOT / "README.md"))):
            try:
                rekey_capture_module.resolve_key(frames, *bad)
                raise AssertionError(f"expected RekeyError for key sources {bad}")
            except ingest_module.RekeyError:
                pass
    finally:
        pull_path.unlink(missing_ok=True)


# --- 2.4 GHz captures (phy: io_2g4) and ingest_2g4.py ----------------------------------------


def _ingest_2g4_args(**overrides) -> SimpleNamespace:
    args = dict(input="sniffer_2g4_synthetic.txt", id="velux_klr200_statuspoll_self_test", device="self-test",
                captured_with="other", origin="own-hardware", issue=None, date="2026-09-28", firmware=None,
                description="self-test", output=None, tx_node="AABBCC")
    args.update(overrides)
    return SimpleNamespace(**args)


def _io_2g4_capture() -> dict:
    """The synthetic sniffer log as ingest_2g4.py renders it, loaded as a dict."""
    rendered, _ = ingest_2g4_module.build_capture(_ingest_2g4_args(), _read("sniffer_2g4_synthetic.txt"))
    return yaml.safe_load(rendered)


def test_ingest_2g4_folds_trains_and_strips_the_psdu() -> None:
    data = _io_2g4_capture()
    assert data["phy"] == "io_2g4" and data["psdu_header"] == "01 69 6F"
    request, reply = data["frames"]
    assert (request["dir"], reply["dir"]) == ("tx", "rx"), "direction is relative to --tx-node"
    assert request["hex"].startswith("52 20 11 22 33 AA BB CC 03"), "the PSDU header must be stripped"
    assert request["crc"] == "absent" and request["freq"] == 2_450_000_000
    assert request["wake_train"] == {"frames_captured": 3, "first_counter": 3, "last_counter": 0,
                                     "first_t_us": 0, "last_t_us": 2931}, request["wake_train"]
    assert (request["t_us"], reply["t_us"]) == (4884, 7814), "times are rebased to the log's first frame"
    validate_module.validate_capture(data, Path("<self-test>"))  # must not raise


def test_ingest_2g4_rejects_damaged_logs() -> None:
    text = _read("sniffer_2g4_synthetic.txt")
    request_line = next(line for line in text.splitlines() if " 52 20 " in line)
    cases = {
        "FCS": text.replace(request_line, request_line[:-2] + "00"),
        "not a sniffer PSDU line": text + "garbage\n",
        "ends inside a wake train": text + "1009000 20: 00 00 00 00 00\n",
        "mixes timestamped": text + "20: 00 00 00 00 00\n",
        "do not count down": text.replace("1001954 20: 00 00 01 89 11", "1001954 20: 00 00 03 9B 32"),
    }
    for needle, damaged in cases.items():
        try:
            ingest_2g4_module.build_capture(_ingest_2g4_args(), damaged)
            raise AssertionError(f"expected SnifferLogError containing {needle!r}")
        except ingest_2g4_module.SnifferLogError as exc:
            assert needle in str(exc), f"expected {needle!r} in: {exc}"


def test_validate_io_2g4_rules() -> None:
    def mutated(edit) -> dict:
        data = _io_2g4_capture()
        edit(data)
        return data

    _assert_validation_fails(mutated(lambda d: d.update(phy="io_5g")), "phy must be one of")
    _assert_validation_fails(mutated(lambda d: d.pop("psdu_header")), "psdu_header")
    _assert_validation_fails(mutated(lambda d: d["frames"][0].update(freq=2_430_000_000)), "not an io 2.4 GHz channel")
    _assert_validation_fails(mutated(lambda d: d["frames"][1].update(t_ms=3)), "mix t_ms and t_us")
    _assert_validation_fails(mutated(lambda d: d["frames"][0]["wake_train"].update(last_counter=1)), "counts down to 0")
    _assert_validation_fails(mutated(lambda d: d["frames"][0]["wake_train"].update(frames_captured=5)), "does not fit")
    _assert_validation_fails(mutated(lambda d: d["frames"][0]["wake_train"].pop("last_t_us")), "both first_t_us")
    _assert_validation_fails(mutated(lambda d: d["frames"][0]["wake_train"].update(speed=1)), "unknown key")
    _assert_validation_fails(mutated(lambda d: d["frames"][1].update(wake_train=d["frames"][0]["wake_train"])),
                             "not one")

    def as_crc_present(d):
        frame = d["frames"][1]
        raw = bytes.fromhex(frame["hex"].replace(" ", ""))
        crc = protolib.crc_ccitt(raw)
        frame.update(hex=(raw + bytes([crc & 0xFF, crc >> 8])).hex(" "), crc="present")
    _assert_validation_fails(mutated(as_crc_present), "crc must be absent")

    _assert_validation_fails(mutated(lambda d: d.update(t_us_stamp={"at": "sfd"})), "needs ['at', 'resolution_us']")
    _assert_validation_fails(mutated(lambda d: d.update(t_us_stamp={"at": "preamble", "resolution_us": 1})),
                             "t_us_stamp.at must be one of")
    _assert_validation_fails(mutated(lambda d: d.update(t_us_stamp={"at": "sfd", "resolution_us": 0})),
                             "resolution_us must be a positive integer")
    _assert_validation_fails(mutated(lambda d: d.update(t_us_stamp={"at": "sfd", "resolution_us": 1, "x": 1})),
                             "unknown key")
    _assert_validation_fails(mutated(lambda d: [f.pop("t_us") for f in d["frames"]] and
                                     [f.pop("wake_train", None) for f in d["frames"]] and
                                     d.update(t_us_stamp={"at": "sfd", "resolution_us": 1})),
                             "which no frame has")
    validate_module.validate_capture(mutated(lambda d: d.update(t_us_stamp={"at": "sfd", "resolution_us": 1})),
                                     Path("<self-test>"))  # a complete stamp is accepted

    # The 2.4 GHz fields do not belong on an 868 capture.
    for field, value in (("psdu_header", "01 69 6F"), ("t_us_stamp", {"at": "sfd", "resolution_us": 1})):
        data = _valid_capture_dict()
        data[field] = value
        _assert_validation_fails(data, "phy: io_2g4 captures only")
    data = _valid_capture_dict()
    data["frames"][0]["t_us"] = 5
    _assert_validation_fails(data, "phy: io_2g4 captures only")


def _bridle_trace_of(sniffer_log: str, extra: "list[tuple[int, str, str]]" = ()) -> str:
    """A Bridle trace (spec §12.1) holding one `rx` event per line of `sniffer_log`, on channel 20 with a good
    FCS, plus `extra` events as (t_us, crc state, payload hex). It starts with the host's `hello`, as a trace does."""
    lines = ["[bridle] > 1000 " + bridle_module.frame(bridle_module.MSG_TYPE["hello"], 0, b"")[0].hex()]
    events = [(int(line.split()[0]), "ok", "".join(line.split(":")[1].split())) for line in sniffer_log.splitlines()
              if line[:1].isdigit()] + list(extra)
    for seq, (t_us, crc, payload) in enumerate(events, start=1):
        fields = {"radio": 0, "t_sync_us": t_us, "freq_hz": 2_450_000_000, "rssi_dbm": -60, "lqi": 200, "fcs": crc,
                  "payload": payload}
        message = bridle_module.frame(bridle_module.MSG_TYPE["rx_frame"], seq, bridle_module.encode_body("rx_frame", fields))[0]
        lines.append(f"[bridle] < {1000 + seq} {message.hex()}")
    return "\n".join(lines) + "\n"


def test_ingest_2g4_reads_a_bridle_trace() -> None:
    sniffer = _read("sniffer_2g4_synthetic.txt")
    trace = _bridle_trace_of(sniffer, extra=[(9_000_000, "bad", "00000000")])
    log = ingest_2g4_module.trace_to_sniffer_log(trace)
    assert log.splitlines()[0] == "1000000 20: 00 00 03 9B 32", "bytes in the sniffer log's layout, FCS kept"
    assert len(log.splitlines()) == 5, "the frame with a bad FCS is left out"
    data = yaml.safe_load(ingest_2g4_module.build_capture(_ingest_2g4_args(), log, ingest_2g4_module.TRACE_STAMP)[0])
    assert data["t_us_stamp"] == {"at": "sfd", "resolution_us": 1}
    assert data["frames"][0]["wake_train"]["frames_captured"] == 3
    validate_module.validate_capture(data, Path("<self-test>"))

    # A window counts seconds from the first received frame, its end excluded: the first three frames, or nothing.
    first = ingest_2g4_module.trace_to_sniffer_log(trace, (0.0, 0.003))
    assert first.splitlines() == log.splitlines()[:3]
    try:
        ingest_2g4_module.trace_to_sniffer_log(trace, (50.0, 60.0))
        raise AssertionError("an empty window must be refused")
    except ingest_2g4_module.SnifferLogError as exc:
        assert "no received frame" in str(exc)

    # `t_us` is a u32: times across its wrap stay increasing.
    wrapped = _bridle_trace_of("4294966000 20: 00 00 03 9B 32\n700 20: 00 00 01 89 11\n")
    stamps = [int(line.split()[0]) for line in ingest_2g4_module.trace_to_sniffer_log(wrapped).splitlines()]
    assert stamps[1] - stamps[0] == 1996, stamps


def test_ingest_2g4_window_counts_from_the_first_frame_of_the_trace_even_with_a_bad_fcs() -> None:
    sniffer = _read("sniffer_2g4_synthetic.txt")
    trace = _bridle_trace_of(sniffer, extra=[(999_000, "bad", "00000000")])  # 1 ms before the first good frame
    # The window starts at the bad frame, so the first good frame sits 1 ms in: a window of 0.5 ms holds nothing.
    try:
        ingest_2g4_module.trace_to_sniffer_log(trace, (0.0, 0.0005))
        raise AssertionError("the window counts from the first frame, the bad one included")
    except ingest_2g4_module.SnifferLogError as exc:
        assert "no received frame" in str(exc)
    assert len(ingest_2g4_module.trace_to_sniffer_log(trace, (0.0, 0.0015)).splitlines()) >= 1


def _bridle_trace_with_a_transmission(strobe_late: int = 0) -> str:
    """A Bridle trace with the host's `tx` of an io frame behind a 3-frame strobe, its `tx_done` (reporting
    `strobe_late` late strobe frames), and one `rx` reply."""
    io_frame = bytes.fromhex("4B 20 51 6B 10 C0 FF EE 03 03 00 00")
    strobe = {"count": 3, "period_ns": 1_000_000, "main_gap_ns": 1_036_000, "counter_offset": 1, "counter_width": 2,
              "counter_unit_ns": 1_000_000, "counter_adjust": -1, "frame_template": "000000"}
    tx = {"radio": 0, "freq_hz": 2_450_000_000, "then_rx": True, "strobe": strobe,
          "payload": (protolib.IO_2G4_PSDU_HEADER + io_frame).hex()}
    done = {"cmd_seq": 6, "radio": 0, "t_main_start_us": 1_000_000, "t_main_end_us": 1_000_900, "strobe_sent": 3,
            "strobe_late": strobe_late}
    reply_body = bytes.fromhex("96 00 C0 FF EE 51 6B 10 04 05 60 5E 00 5E 1F 00 01 4D 84 A6 01 00 00")
    psdu = protolib.IO_2G4_PSDU_HEADER + reply_body
    psdu += protolib.crc_ccitt(psdu).to_bytes(2, "little")
    rx = {"radio": 0, "t_sync_us": 1_003_300, "freq_hz": 2_450_000_000, "rssi_dbm": -60, "lqi": 200, "fcs": "ok",
          "payload": psdu.hex()}
    frame = bridle_module.frame
    return "\n".join([
        "[bridle] > 1000 " + frame(bridle_module.MSG_TYPE["hello"], 0, b"")[0].hex(),
        "[bridle] > 2000 " + frame(bridle_module.MSG_TYPE["tx"], 6, bridle_module.encode_body("tx", tx))[0].hex(),
        "[bridle] < 3000 " + frame(bridle_module.MSG_TYPE["tx_done"], 4, bridle_module.encode_body("tx_done", done))[0].hex(),
        "[bridle] < 4000 " + frame(bridle_module.MSG_TYPE["rx_frame"], 5, bridle_module.encode_body("rx_frame", rx))[0].hex(),
    ]) + "\n"


def test_ingest_2g4_reads_the_hosts_transmissions_with_their_commanded_train() -> None:
    trace = _bridle_trace_with_a_transmission()
    received_only = ingest_2g4_module.trace_to_sniffer_log(trace)
    assert len(received_only.splitlines()) == 1, "without --with-tx only the received frame is read"

    log = ingest_2g4_module.trace_to_sniffer_log(trace, with_tx=True).splitlines()
    assert len(log) == 5, "three strobe frames, the main frame and the reply"
    stamps = [int(line.split()[0]) for line in log]
    assert stamps == sorted(stamps), "in time order"
    # Strobe frame i starts main_gap + (count - 1 - i) x period before the main frame; the stamp is its SFD's end.
    assert stamps[:3] == [1_000_000 - 1036 - 2000 + 160, 1_000_000 - 1036 - 1000 + 160, 1_000_000 - 1036 + 160]
    assert stamps[3] == 1_000_000 + 160, "the main frame's stamp is its start plus the preamble and SFD"
    assert " 20: 00 00 02 " in log[0], "the first strobe frame carries counter 2"
    data = yaml.safe_load(ingest_2g4_module.build_capture(
        _ingest_2g4_args(tx_node="C0FFEE"), "\n".join(log) + "\n", ingest_2g4_module.TRACE_STAMP)[0])
    first = data["frames"][0]
    assert first["dir"] == "tx" and first["wake_train"]["first_counter"] == 2 and first["wake_train"]["last_counter"] == 0
    assert first["wake_train"]["frames_captured"] == 3
    assert data["frames"][1]["dir"] == "rx"
    validate_module.validate_capture(data, Path("<self-test>"))

    # A window counts from the first frame kept, so a request and its reply can be cut out together.
    cut = ingest_2g4_module.trace_to_sniffer_log(trace, (0.0, 0.0035), with_tx=True).splitlines()
    assert len(cut) == 4, "the train and the request, not the reply"


def test_ingest_2g4_pairs_each_tx_done_with_the_tx_before_it_when_the_command_number_repeats() -> None:
    """The 8-bit command number wraps in a long trace: two `tx` commands with the same number, each followed by its
    own `tx_done`, keep their own trains (3 frames, then 8)."""
    io_frame = bytes.fromhex("4B 20 51 6B 10 C0 FF EE 03 03 00 00")
    frame = bridle_module.frame
    lines = ["[bridle] > 1000 " + frame(bridle_module.MSG_TYPE["hello"], 0, b"")[0].hex()]
    for n, (count, start_us) in enumerate(((3, 1_000_000), (8, 5_000_000))):
        strobe = {"count": count, "period_ns": 1_000_000, "main_gap_ns": 1_036_000, "counter_offset": 1,
                  "counter_width": 2, "counter_unit_ns": 1_000_000, "counter_adjust": -1, "frame_template": "000000"}
        tx = {"radio": 0, "freq_hz": 2_450_000_000, "then_rx": True, "strobe": strobe,
              "payload": (protolib.IO_2G4_PSDU_HEADER + io_frame).hex()}
        done = {"cmd_seq": 6, "radio": 0, "t_main_start_us": start_us, "t_main_end_us": start_us + 900,
                "strobe_sent": count, "strobe_late": 0}
        lines.append(f"[bridle] > {2000 + n * 4000} " + frame(bridle_module.MSG_TYPE["tx"], 6, bridle_module.encode_body("tx", tx))[0].hex())
        lines.append(f"[bridle] < {3000 + n * 4000} " + frame(bridle_module.MSG_TYPE["tx_done"], 4 + n, bridle_module.encode_body("tx_done", done))[0].hex())
    log = ingest_2g4_module.trace_to_sniffer_log("\n".join(lines) + "\n", with_tx=True).splitlines()
    assert len(log) == 3 + 1 + 8 + 1, "each transmission with its own train"
    assert " 20: 00 00 02 " in log[0] and " 20: 00 00 07 " in log[4], "the first train counts from 2, the second from 7"


def test_ingest_2g4_refuses_a_train_with_late_strobe_frames() -> None:
    try:
        ingest_2g4_module.trace_to_sniffer_log(_bridle_trace_with_a_transmission(strobe_late=1), with_tx=True)
        raise AssertionError("a late strobe must be refused")
    except ingest_2g4_module.SnifferLogError as exc:
        assert "late strobe" in str(exc)


def test_ingest_2g4_parses_a_window() -> None:
    assert ingest_2g4_module.parse_window("143.5:144.2") == (143.5, 144.2)
    for bad in ("143.5", "a:b", "5:5", "6:5"):
        try:
            ingest_2g4_module.parse_window(bad)
            raise AssertionError(f"{bad!r} must be refused")
        except argparse.ArgumentTypeError:
            pass


def test_ieee802154_channel_of_freq_hz_inverts_the_channel_table() -> None:
    assert [protolib.ieee802154_channel_of_freq_hz(protolib.ieee802154_channel_freq_hz(c)) for c in range(11, 27)] == \
        list(range(11, 27))
    for freq in (2_402_000_000, 2_407_000_000, 2_485_000_000, 868_250_000):
        try:
            protolib.ieee802154_channel_of_freq_hz(freq)
            raise AssertionError(f"{freq} is no channel centre")
        except ValueError:
            pass


def test_build_emits_phy_and_t_us() -> None:
    data = _io_2g4_capture()
    _, request = build_module.render_frame("s", 0, data["frames"][0], {})
    # t_us, then the wake train (frames_captured, first and last counter, and its stamps)
    assert request.rstrip("},").endswith("true, 4884u, true, 3u, 3u, 0u, true, 0u, 2931u"), request
    _, no_train = build_module.render_frame("s", 0, {**data["frames"][0], "wake_train": None}, {})
    assert no_train.rstrip("},").endswith("true, 4884u, false, 0u, 0u, 0u, false, 0u, 0u"), no_train
    _, untimed = build_module.render_frame(
        "s", 0, {**data["frames"][0], "wake_train": {"frames_captured": 8, "first_counter": 7, "last_counter": 0}}, {}
    )
    assert untimed.rstrip("},").endswith("true, 8u, 7u, 0u, false, 0u, 0u"), untimed
    _, capture_init = build_module.render_capture(data)
    assert capture_init.rstrip("},").endswith("Phy::IO_2G4, false, 31u"), "stamps default to frame end, 31 us"
    stamped = {**data, "t_us_stamp": {"at": "sfd", "resolution_us": 1}}
    _, stamped_init = build_module.render_capture(stamped)
    assert stamped_init.rstrip("},").endswith("Phy::IO_2G4, true, 1u"), stamped_init
    _, legacy = build_module.render_capture(_valid_capture_dict())
    assert legacy.rstrip("},").endswith("Phy::IO_868, false, 31u"), "a capture without phy is io_868"


def test_ingest_2g4_keeps_real_key_crypto_out_of_the_repo() -> None:
    """A sniffed exchange with a 0x3C/0x3D is under a real key: the corpus path is refused."""
    def line(t_us: int, body: bytes) -> str:
        crc = protolib.crc_ccitt(body)
        return f"{t_us} 20: {(body + bytes([crc & 0xFF, crc >> 8])).hex(' ')}"

    header = protolib.IO_2G4_PSDU_HEADER
    origin = _make_raw_frame("tx", 0x40, _REKEY_DEVICE_ID, _REKEY_CONTROLLER_ID, 0x00, bytes([1, 2, 3])).raw()
    challenge = _make_raw_frame("rx", 0x00, _REKEY_CONTROLLER_ID, _REKEY_DEVICE_ID, protolib.CMD_CHALLENGE_REQ,
                                bytes(6)).raw()
    response = _make_raw_frame("tx", 0x00, _REKEY_DEVICE_ID, _REKEY_CONTROLLER_ID, protolib.CMD_CHALLENGE_RESP,
                               bytes(6)).raw()
    log = "\n".join(line(t, header + body) for t, body in ((0, origin), (2000, challenge), (4000, response)))
    log_path = REPO_ROOT / "build" / "corpus" / "_test_sniffer_2g4.txt"
    log_path.parent.mkdir(parents=True, exist_ok=True)
    log_path.write_text(log + "\n", encoding="utf-8")
    argv = ["ingest_2g4.py", str(log_path), "--tx-node", _REKEY_CONTROLLER_ID.hex(), "--id",
            "velux_klr200_exchange_self_test", "--device", "self-test", "--origin", "own-hardware", "--date",
            "2026-09-28"]
    committable = ingest_module.default_output_path("velux_klr200_exchange_self_test")
    old_argv = sys.argv
    try:
        sys.argv = argv
        with contextlib.redirect_stderr(io.StringIO()) as err:
            assert ingest_2g4_module.main() == 1, "a committable output path must be refused"
        assert "refusing to write" in err.getvalue() and not committable.exists()
        sys.argv = argv + ["-o", str(log_path.with_suffix(".yaml"))]
        with contextlib.redirect_stdout(io.StringIO()):
            assert ingest_2g4_module.main() == 0, "a git-ignored output path is fine"
    finally:
        sys.argv = old_argv
        log_path.unlink(missing_ok=True)
        log_path.with_suffix(".yaml").unlink(missing_ok=True)


TESTS = [
    test_reply_latency_pairs_low_power_tx_requests_with_their_replies,
    test_clean_io_capture_sx1262,
    test_io_frame_legacy_dedup_and_no_cmd_field,
    test_no_crc_write_private,
    test_mangled_paste_fallback_tier,
    test_merge_prefers_nonzero_freq_and_t_ms,
    test_crc_ccitt_matches_known_vector,
    test_uart_encode_matches_cpp,
    test_validate_ctrl0_length_mismatch_is_rejected,
    test_validate_crc_mismatch_is_rejected,
    test_validate_unknown_expect_key_is_rejected,
    test_validate_over_length_expect_frames_is_rejected,
    test_validate_bad_classification_name_is_rejected,
    test_validate_warns_on_replayable_capture_without_expect_exchange,
    test_naming_convention_id_parsing,
    test_validate_citation_regex_covers_every_shape,
    test_validate_flags_stale_and_wrong_phase_citations,
    test_build_partial_flag_expectation_is_rejected,
    test_build_output_is_deterministic,
    test_build_main_skips_rewrite_when_unchanged,
    test_end_to_end_scaffold_validate_build_roundtrip,
    test_crypto_kat_vectors_match_cpp,
    test_rekey_happy_path_rewrites_hmac_under_corpus_key,
    test_rekey_tamper_abort,
    test_rekey_refuses_non_gitignored_key_path,
    test_rekey_output_safety_scan_trips_on_key_leakage,
    test_find_challenge_response_triple_device_side_response,
    test_rekey_capture_recovers_key_from_capture_and_rewrites_text,
    test_rekey_capture_refuses_already_rekeyed_and_keyless_captures,
    test_rekey_capture_refuses_committable_input,
    test_rekey_capture_explicit_key_for_capture_without_key_transfer,
    test_rekey_self_authenticated_frame_hmac_half_only,
    test_rekey_self_authenticated_frame_aborts_on_unverifiable_payload,
    test_validate_enforces_self_authenticated_hmac_for_key_corpus,
    test_validate_hard_fails_key_transfer_not_decrypting_to_corpus_key,
    test_io_frame_only_retry_not_merged,
    test_oneway_mac_parts_slices_execute_0x20_and_remove_frames,
    test_oneway_mac_parts_unknown_shape_and_exclusions,
    test_rekey_oneway_mac_frames_rewrites_execute_under_corpus_key,
    test_rekey_oneway_mac_frames_aborts_on_wrong_key_or_unknown_shape,
    test_validate_checks_oneway_mac_for_key_corpus_only,
    test_find_key_transfers_places_push_and_pull,
    test_validate_rejects_unrekeyed_pull_transfer,
    test_validate_rejects_unplaceable_key_transfer,
    test_rekey_capture_key_from_other_capture,
    test_ingest_2g4_folds_trains_and_strips_the_psdu,
    test_ingest_2g4_rejects_damaged_logs,
    test_validate_io_2g4_rules,
    test_build_emits_phy_and_t_us,
    test_ingest_2g4_reads_a_bridle_trace,
    test_ingest_2g4_parses_a_window,
    test_ingest_2g4_window_counts_from_the_first_frame_of_the_trace_even_with_a_bad_fcs,
    test_ingest_2g4_reads_the_hosts_transmissions_with_their_commanded_train,
    test_ingest_2g4_pairs_each_tx_done_with_the_tx_before_it_when_the_command_number_repeats,
    test_ingest_2g4_refuses_a_train_with_late_strobe_frames,
    test_ieee802154_channel_of_freq_hz_inverts_the_channel_table,
    test_ingest_2g4_keeps_real_key_crypto_out_of_the_repo,
]


def main() -> int:
    failures = []
    for test in TESTS:
        try:
            test()
        except AssertionError as exc:
            failures.append(f"{test.__name__}: {exc}")
        except Exception as exc:  # noqa: BLE001 - surface any unexpected error as a failure
            failures.append(f"{test.__name__}: unexpected {type(exc).__name__}: {exc}")

    if failures:
        print("run_tests.py: FAILED", file=sys.stderr)
        for failure in failures:
            print(f"  {failure}", file=sys.stderr)
        return 1

    print(f"run_tests.py: OK ({len(TESTS)} tests)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
