# Golden-Frame Corpus — Format Spec

A versioned corpus of real (and a few synthetic bootstrap) IO-Homecontrol frame captures,
used as regression fixtures for the host test suite. Every capture is a fixture: an issue log
becomes a permanent parser regression test the day it's ingested, and a device-specific
protocol bug is not considered fixed until its capture is in the corpus. This file is the
normative format spec — read it before adding or editing a capture.

## Directory layout

```
tests/corpus/
  README.md                # this file
  captures/
    <phase>/               # one directory per protocol phase: exchange/ pairing/ probe/ oneway/ …
      <id>.yaml            # filename is always the capture id + ".yaml"
  sessions/
    bridle_<layer>_<scenario>.yaml  # recorded Bridle sessions, see "Bridle sessions" below
```

**One directory per protocol phase, one YAML file per scenario, `filename == id`.** Nothing in
the tooling reads the path — `build.py`/`validate.py` `rglob` everything and key off the in-file
`id:` — so the tree is purely a browse aid. It groups by the axis you reach the corpus from
("I'm working on the pairing engine / status decode / 1W"); `validate.py` enforces that a
capture sits in the directory matching its id's phase token.

Every other axis is a one-line shell query: `ls captures/*/somfy_awning_*` (one device),
`ls captures/pairing/` (one phase), `grep -rl 'origin: github-issue' captures/`,
`grep -rl 'issues/98' captures/`.

### Naming convention

```
id = <subject>_<phase>[_<scenario>][_<chip>]
```

- **`subject`** — the capture source. A real device family (`somfy_awning`, `somfy_izymo_dimmer`,
  `velux_window`, `somfy_rs100`, …), a third-party controller whose traffic this is
  (`velux_kig300`, `somfy_connectivity_kit`), a lab or synthetic device (`tilt_cover`, `synthetic`,
  `reference_1w`, `selfpair`), `wind_sensor` / `unidentified_1w_remote` for an overheard device
  whose vendor is not established, or `multi_somfy` for a passive capture of several foreign
  devices at once. **For a 1W capture the subject is the *transmitting* device, not the
  receiver** (the receiver, if relevant, goes in `scenario`) — unless the transmitter is our own
  hub, in which case name the target device. **The full set is `SUBJECTS` in
  `scripts/corpus/naming.py`, enforced by `validate.py`** — a genuinely new device/source is a
  one-line addition there (it exists to stop `somfy_dimmer` drifting back in beside
  `somfy_izymo_dimmer`, or a `velux_windwo` typo, from reaching `main`).
- **`phase`** — a **closed** vocabulary (`PHASES` in `scripts/corpus/naming.py`, enforced by
  `validate.py`). The token right after the subject must be one of:
  - **`exchange`** — any 2W authenticated command (`0x00` EXECUTE, `0x20` WRITE_PRIVATE,
    `0x50`/`0x52` name get/set) + `0x3C`/`0x3D` + ack. Also a bare `0x3C`/`0x3D` loopback.
  - **`statuspoll`** — a `0x03` → `0x04` **plain** position poll, challenged or not.
  - **`probe`** — a **diagnostic** read: `0x03` at a non-default function id / the extended
    form, `0x0C` (private2), `0x54`–`0x58`, or a `0x4A`/`0x4B` record read. (`0x50`/`0x52` name
    is a user-facing op → `exchange`, not `probe`.)
  - **`pairing`** — `0x31`/`0x32`/`0x33` key exchange, either role; key extraction is pairing
    seen from the device side and goes in `scenario`.
  - **`discovery`** — `0x28`/`0x29`, `0x2A`/`0x2B` roll-call, `0x2E`/`0x2F` alt-discovery.
  - **`oneway`** — 1W transmit / overheard traffic (`0x00`/`0x20` with no 2W challenge).
  - **`enrollment`** — 1W `0x30` add-controller / `0x39` remove-controller.
  - **`unsolicited`** — `0x71` STATUS_UPDATE with no preceding request.
  - **`identify`** — `0x1E` identify / jog.

  A passive multi-phase sniff takes the phase of its dominant / most-interesting traffic. A
  later phase word inside `scenario` (e.g. `..._pairing_key_exchange_retry_success`) is fine —
  only the leading `<subject>_<phase>` is checked. Adding a phase is a one-line change to
  `naming.py` — do it deliberately, not to dodge a `scenario`.
- **`scenario`** — free snake_case, the distinguishing detail; omit when `subject`+`phase` is
  already unique.
- **`chip`** — `sx1276` / `sx1262` / `lr1121`, **required whenever two captures differ only by
  radio chip**, omitted otherwise. (`selfpair_pairing_sx1262_device_sx1276_hub` names both chips
  mid-scenario because it *is* the scenario — the trailing-`<chip>` rule doesn't apply there.)

Issue provenance is **not** in the name — it lives in `source.issue:` (find them with
`grep -rl 'issues/<n>' captures/`). Cite a capture — from code, docs, or another capture's
`description:`/`note:` — as its full path `tests/corpus/captures/<phase>/<id>.yaml`;
`validate.py` checks every such path (globs, `{a,b}` braces, comment-line-wrapped) resolves
*and* points at the right phase directory. A bare id (`somfy_awning_exchange_force_open_sx1276`)
in any tracked file is checked by `make corpus-citation-check` (part of `make lint`): it must name
a capture, or be the prefix of a family of captures; example ids in the tools' own help and
self-tests are listed in `scripts/check-corpus-citations.py`.

The C++ fixture header (`build/corpus/corpus_generated.h`) is a **build artifact**, generated
by `scripts/corpus/build.py` automatically as part of `make unit-test` and git-ignored — never
hand-edit it, and there is nothing to commit or keep in sync: the YAML captures are the single
source of truth, so there is no second copy of the data that can drift.

## Capture file schema

```yaml
id: somfy_awning_exchange_position_50   # unique across the whole corpus; snake_case, == filename, == <subject>_<phase>[_<scenario>][_<chip>]
description: >
  Free-text summary of the scenario.
source:
  device: "Somfy awning actuator (io Vertical)"   # free text, as much as known
  captured_with: sx1262                    # sx1276 | sx1262 | lr1121 | other | synthetic (radio chip)
  firmware: "2026.6 / commit f981dce"              # best effort, optional
  date: 2026-07-06
  origin: own-hardware                # own-hardware | github-issue | contributor | reference-material | synthetic-bootstrap
  issue: null                          # e.g. "https://github.com/.../issues/42", else null
key: corpus            # corpus = HMAC/key-transfer bytes verify under the public corpus key
                       # unknown = raw community capture, crypto not verifiable
frames:
  - dir: tx                          # tx = controller->device, rx = device->controller
    t_ms: 0                          # relative timestamp in ms if known, else omit
    freq: 868950000                  # Hz; omit or 0 if unknown
    hex: "F6 20 96 D2 67 C0 FF EE 00 01 61 64 00 64 00 00 00 00 00 00 4C 8A"
    crc: present                     # present | absent — whether the trailing 2 bytes are the CRC
    note: "execute position 50 (raw 0x64), START"
  - dir: rx
    t_ms: 41
    freq: 868950000
    hex: "8E 10 C0 FF EE 96 D2 67 3C 01 23 45 67 89 AB 11 F0"
    crc: present
    note: "challenge request, challenge = 01 23 45 67 89 AB"
expect:                              # deliberately sparse — only assert what a human verified
  exchange:
    kind: authenticated_command       # direct | authenticated_command | pairing | oneway | status_poll
    outcome: success                  # success | timeout | failure
  frames:
    - {cmd: 0x00, start: true, end: false, protocol: 2w}
    - {cmd: 0x3C, classification: REQUIRE_AUTH}
    - {cmd: 0x3D, hmac_valid: true}
    - {cmd: 0x04, start: false, end: true, protocol: 2w}
  device:
    reported_position: 50
    reported_tilt: 72
    name: "Terrace Awning"
  oneway:
    intent: CLOSE
    target_type: 2
    originator: 0x01
    acei: 2
```

### Field reference

- `id` (string, required): globally unique. `validate.py`/`build.py` hard-fail on duplicates.
- `description` (string, required): what the scenario is and why it's here.
- `source.*`: provenance metadata, enforced by `validate.py`. Required: `origin` (one of
  `own-hardware`, `github-issue`, `contributor`, `synthetic-bootstrap`, `reference-material` — see
  `docs/adr/0023-reference-material-as-a-corpus-origin.md` for what each one means, and
  `docs/adr/0047-home-io-control-drives-a-bridle-co-processor-as-one-more-radio-driver.md` for `contributor`), `captured_with` (one of `sx1276`,
  `sx1262`, `lr1121`, `other`, `synthetic` — the **radio chip**, not the board model; `build.py` reads this
  unconditionally to pick a chip-mock in `corpus_exchange_replay_test.cpp`, which today only
  branches for `sx1262` — `sx1276`, `lr1121`, `other` and `synthetic` all replay against the same
  generic mock, since only SX1262's exchange timing has been found to differ. Note the exact
  board/product if useful in `source.device` or `firmware` free text — e.g. "Heltec WiFi LoRa32
  V3" or "LilyGO T3-S3" — `captured_with` itself should not encode it), `device`, `date`.
  Optional: `firmware`, `issue` (set to `null` when
  there is no originating discussion, e.g. synthetic-bootstrap captures).
- `key` (required): `corpus` or `unknown`. See "Key hygiene" below — this is a promise the file
  makes, and `validate.py` enforces it cryptographically: every `key: corpus` capture's 0x3C/0x3D
  HMACs and 0x32 key-transfer payloads must verify under the public corpus key.
- `node_map` (optional): role -> remapped node ID, only present if a capture's
  `--remap` was used at ingest. Node IDs are **not** treated as secret (see "Key hygiene" below)
  so most captures — own-hardware or community — keep the node IDs as captured and omit this
  field entirely.
- `frames` (required, at least 1): every frame is a fixture even with zero `expect` entries —
  the universal wire invariants (round-trip, CRC, CTRL0 length) apply to all of them.
  - `dir`: `tx` (controller->device) or `rx` (device->controller).
  - `t_ms` (optional): relative timestamp in milliseconds, from the log line's timestamp. A
    `tx` frame is stamped when its transmission starts, so a `tx`→`rx` gap includes the `tx`
    frame's own airtime. When every frame has one, the replay suites run the capture on this
    timeline (see "Timed replay" below).
  - `freq` (optional): capture frequency in Hz; omit or `0` if unknown.
  - `hex` (required): the exact wire bytes as captured, space-separated hex, even number of
    hex digits. Includes the trailing CRC bytes when `crc: present`.
  - `crc`: `present` or `absent` — whether the trailing 2 bytes of `hex` are the CRC.
  - `note` (optional): human annotation.
- `expect` (optional): sparse, per-field-optional assertions. Nothing here is required; add
  only what a human has verified against real behavior — see "Expectations are
  human-verified" below.
  - `frames[].classification` (optional): a symbolic name from one of the `decisions::`
    disposition enums in `decisions_exchange.h` and `decisions_pairing.h`, checked by `corpus_classification_test.cpp` against
    the pure classifier ExchangeEngine/PairingEngine actually call. Allowed names: `REQUIRE_AUTH`,
    `COMPLETE_DIRECT`, `IGNORE_UNRELATED`, `ACCEPT`, `NO_RESPONSE`, `INVALID`, `IGNORE`, and
    `DISCOVERY_ACCEPT` (`PairingDiscoveryDisposition::ACCEPT` specifically — disambiguated from
    the plain `ACCEPT` used by `ExchangeFinalResponseDisposition`/`PairingKeyChallengeDisposition`
    because the three enums don't share the same underlying numeric value for "accept"; see
    `scripts/corpus/build.py :: CLASSIFICATION_ENUM` for the full mapping). For `authenticated_command`
    / `direct` / `status_poll` exchanges, the first `rx` frame is classified via
    `classify_exchange_first_response()` and every `rx` frame after that via
    `classify_exchange_final_response()`, both against the origin `tx` frame — the same shape
    `ExchangeEngine::send_and_receive()` uses. For `pairing` captures, only a `CMD_DISCOVER_RESP`
    (0x29) frame can carry a `classification` expectation today (`classify_pairing_discovery_response()`
    needs only the frame itself); `classify_pairing_key_challenge()` additionally needs the
    discovered device's and controller's node IDs, which the schema doesn't carry yet.
  - `device.reported_tilt` (optional): human-verified slat-angle percentage, checked by
    `corpus_decode_test.cpp` against every `CMD_PRIVATE_RESP` frame long enough (>=15 data bytes)
    to carry the extended tilt block (selector `0x20` at data offset 12, 16-bit angle at 13..14),
    decoded via `decode_tilt_report()`. This is a **different** field from the tilt-shaped bytes at
    data offset 4..6 in the immediate reply to our own EXECUTE-tilt command — that one is the
    device's *pre-command* tilt, not a live or target reading (see
    `tilt_cover_exchange_ack_echoes_precommand_tilt.yaml`), and `hub_status.cpp` never decodes it
    into device state. Only a status-poll reply is long enough and positioned right to trip the
    `reported_tilt` check, so don't set this expectation on an EXECUTE-ack capture even if its
    bytes happen to satisfy the length/selector test.

### 2.4 GHz captures (`phy: io_2g4`)

The 2.4 GHz io-homecontrol variant carries the same io frames as 868 MHz, inside 802.15.4 PSDUs:
the header `01 69 6F`, the io frame without its io CRC, and the 802.15.4 FCS (CRC-16/KERMIT, the
same algorithm as the io CRC). The corpus stores the io frame, so every frame, crypto, decode and
classification suite runs on a 2.4 GHz capture unchanged; the rest is metadata:

```yaml
phy: io_2g4                      # capture level; omitted = io_868, so no 868 capture changes
psdu_header: "01 69 6F"          # required with io_2g4
t_us_stamp: {at: sfd, resolution_us: 1}   # optional: what t_us marks and its tick
frames:
  - dir: tx
    t_us: 4884                   # µs, rebased to the log's first stamp; never mixed with t_ms
    wake_train: {frames_captured: 3, first_counter: 3, last_counter: 0, first_t_us: 0, last_t_us: 2931}
    freq: 2450000000             # an io channel: 2425, 2450 or 2475 MHz (802.15.4 ch 15/20/25)
    hex: "52 20 11 22 33 AA BB CC 03 01 FE 01 01 01 01 01 01 01 00"
    crc: absent                  # always: the io CRC is not on air at 2.4 GHz
```

- The PSDU is not stored: it is `psdu_header` + `hex` + an FCS the ingester has checked, and a
  re-keyed frame would need a new FCS anyway.
- `t_us` is what the capturing tool stamped, so only differences within a capture carry meaning.
  `t_us_stamp` says what the stamp marks (`at`: `frame_end`, the last bit, as a sniffer stamps, or
  `sfd`, as a Bridle co-processor stamps a received frame) and the clock's tick (`resolution_us`: 1
  for a co-processor's 1 MHz clock, 977 for a clock that advances at 1 024 Hz). Absent, it is
  `frame_end` on a 31 µs tick. The wake-train test sizes its tolerances from it. A capture uses
  `t_us` or `t_ms`, never both, and `t_us` and `t_us_stamp` belong to `io_2g4` captures only.
- `wake_train` folds the wake frames (`00` + a 16-bit counter counting down to 0) onto the START
  frame they precede: the first and last counter seen and how many frames were captured, plus the
  first and last frame's `t_us` when the frame has one. A counter the sniffer missed shows as
  `frames_captured` below the counter span; `last_counter` is always 0.
  The train reaches the C++ tests as `CorpusFrame::has_wake_train` and its fields, which
  `corpus_io2g4_wake_train_test.cpp` checks against `Io2g4Phy::tx_shape()`.
- The exchange replay (`corpus_exchange_replay_test.cpp`) runs a `phy: io_2g4` capture over the
  Bridle driver on a scripted 2.4 GHz co-processor (`corpus_test::make_stand_in()` picks the radio
  stand-in by `phy`), with the capture's air frequency mapped to the hub's logical channel
  (`corpus_test::logical_freq()`). Its origin frame's `wake_train` is checked against the wake-up
  level the hub asked for. The pairing replay models 868 MHz radios only and skips such a capture by
  name (`corpus_test::pairing_replay_skip_reason()`).
- A capture stamped in `t_us` (or `t_ms`) replays on its own timeline: each reply arrives its
  captured gap after the send it answers, measured from the main frame's start.

`scripts/corpus/ingest_2g4.py` turns a sniffer log (`[<t_us>] <channel>: <PSDU hex>` per line), or
with `--from-trace --window FROM:TO` a Bridle trace of a listen session, into such a capture:
it checks every FCS and header, folds the wake trains, and sets `dir` from `--tx-node`. With `--with-tx` the trace's
transmissions are frames too: a bench tool's requests and answers, read from each `tx` command and its `tx_done`, with a
commanded strobe as the wake train in front of the frame (a controller's own train comes from a sniffer). A `--window` counts
seconds from the first frame of the trace: the first received frame, whatever its FCS, or with `--with-tx` the first frame sent if that is earlier. A capture with 2W crypto is written outside the repo and re-keyed with
`rekey_capture.py`; one without can go straight into the corpus.

### Bridle sessions (`tests/corpus/sessions/`)

A session fixture is one recorded conversation between the hub's driver and a Bridle co-processor
(the [Bridle protocol](https://github.com/laberning/bridle/blob/bridle-v0.11.0/README.md)), in the recording format of
that release ([specification §12.1](https://github.com/laberning/bridle/blob/bridle-v0.11.0/SPECIFICATION.md#121-traces-and-session-recordings)).
It is not a golden-frame capture: it holds the link's messages. A host test replays it by playing every recorded
co-processor message back at its recorded gap after the command it followed and comparing each command the hub sends
with the recorded one by type and body: the link and boot fixtures through the driver alone
(`tests/radio/radio_bridle_session_replay_test.cpp`), the exchange fixtures through the exchange engine
(`corpus_bridle_session_replay_test.cpp`).

- **Naming.** `filename == id`, `bridle_<layer>_<scenario>.yaml`.
- **Provenance.** Every fixture but one carries a `source` block with origin `synthetic-bootstrap`: the driver talking
  to a scripted stand-in, recorded from the host test named in `source.recorded_by`. These fixtures pin the hub's own
  command sequence, so a changed command shows as a playback difference; they show nothing a real co-processor does.
  `bridle_868_hardware_phantom_exchanges` has origin `own-hardware`: the boot of a real 868 MHz co-processor and four
  exchanges to phantom nodes that never answer, recorded on the bench on 2026-12-04 from an ESP32-C3 host running the
  phantom config (`config/esp32c3-supermini-bridle-868-phantom.yaml`). Its replay checks the hub's commands against
  that real conversation, the hub's own channel readings before every request included. It is not regenerated by
  `make bridle-sessions-regen`; record it again from the bench with `bridle-session from-log`.
  The golden-frame captures `*_through_coprocessor` (`tests/corpus/captures/`) are the same bench's exchanges with a real
  Somfy Izymo dimmer and a real Somfy Sunea io awning, their frames taken from the payloads the hub exchanged with the
  co-processor and their HMACs re-keyed to the corpus key at ingest.
- **Regeneration.** `make bridle-sessions-regen` re-records every fixture from the test that writes it
  (`scripts/regen-bridle-sessions.py` lists them). A regenerated fixture passes its replay by construction, so
  review the diff of every file it changes before committing it. Regenerate when the hub's commands change on
  purpose, or when the protocol version moves (a recording carries the version it was made with).
- **Protocol versions.** The replay skips by name a recording the driver's version rule refuses, and the fixture
  list check in `corpus_bridle_session_replay_test.cpp` keeps every fixture accounted for.
- **Checks.** `make bridle-session-check` validates each fixture against the session schema and lints it against the
  specification's session rules; `make bridle-trace-check` lints the traces the unit tests write while they run
  (`HIOC_BRIDLE_TRACE_DIR`, set for the default variant only).
- **Keys.** A fixture carries only keys already public in this repository (the corpus key or the host tests' key);
  `make key-material-scan` stays green.

### Raw bytes are immutable

Once a capture YAML is committed, its `hex` bytes are never hand-edited. Only
`scripts/corpus/ingest.py` (`--rekey` for re-key/anonymize) and `scripts/corpus/rekey_capture.py`
may rewrite bytes, and only before the first commit of that capture. `expect:` values may be
corrected by hand with a commit message explaining why (e.g. the code's prior behavior was itself
the bug).

There is no exception, including for a capture that turns out to hold real key material after it
was committed. That case is real — an `own-hardware` capture ingested without `--rekey` keeps HMACs
computed under the maintainer's real key, and a committed HMAC is a permanent offline oracle for
that key. **Delete it and re-record the scenario**; do
not rewrite it in place. Re-keying committed bytes would mean the corpus's central promise ("these
are the bytes that were on the wire") holds only until someone decides otherwise, and a fixture
whose provenance is "we edited it later" is worth less than a re-recorded one. If the re-record
cannot happen immediately, note the missing coverage where the next reader will look — the
deleted capture's id is what someone will grep for.

### Malformed / truncated frames cannot be represented here

`frames[].hex`'s byte count must agree with its own CTRL0 length field — this is one of the
universal wire invariants `validate.py` enforces on every frame, with no per-fixture opt-out. A
genuinely malformed or truncated capture (a partial reception, a corrupted length byte) fails that
check by definition, so it cannot become a corpus fixture no matter how real the underlying
capture is. This came up concretely for three community-log samples tagged `stage=parse_fail`, and
for one frame originally proposed for `velux_kig300_probe_capability_burst.yaml` (a 10-of-25-byte
truncated `GET_NAME_RESP`, still documented in that fixture's own `description:`): none of the
four could be ingested, and none is in the tree.

Parser robustness against malformed/truncated *input* is real coverage this project wants — it is
just not this mechanism's job. `ProtoFrame.ParseRejectsNullAndTruncatedInputs`
(`tests/proto/proto_frame_test.cpp`) is the place for it: it constructs short/invalid byte buffers
directly, unconstrained by the golden-frame corpus's "these are real captured wire bytes" promise.

### Key hygiene — ⚠️ read before ever pasting a pairing log

- The real system key must never appear in any committed file, generated file, test, log
  output, or step report.
- `key: corpus` promises the capture's HMAC / key-transfer bytes and every 1W frame's MAC verify
  under the public corpus key (`tests/support/test_helpers.h::TEST_SYSTEM_KEY`) — never the real key.
- **Pairing captures (containing a `0x32` key-transfer frame) leak the real system key** if
  committed as captured — the transfer key is public and hardcoded, so anyone with the raw
  bytes can recover the real key. Pairing captures should be re-keyed before they are ever
  committed, and raw pairing logs should never be pasted into a public GitHub issue. That
  recoverability cuts both ways: it is also what lets `rekey_capture.py` re-key a third party's
  published pairing capture (workflow step 3) without anyone ever holding their key.
- **Only the real system key is secret.** Node IDs — controller ID, device IDs, remote/sensor
  IDs — are not: they're routing addresses on an already-broadcast RF protocol, not credentials,
  and knowing one gives no path to a device or its key. Captures (own-hardware **and**
  community) keep node IDs exactly as captured by default; `ingest.py --remap`/`--role` exist
  but are optional and not the recommended default. `key: unknown` community captures need no
  cryptographic anonymization either — HMAC bytes without the key are not attackable. Keeping
  node IDs as captured also makes a capture directly cross-referenceable against its source (a
  linked GitHub thread, or your own device labels).

### Naming what a value was compared with

A description says what a value means in our own words first, then what it was compared with, the way a person
saw it: the device's display, the vendor's app or cloud, a gateway's report ("matched the TaHoma app's yearly
total"). A capture compared through an integration that names the vendor's states, such as Home Assistant's Overkiz
integration, may give the state's name once per register as a cross-reference, in the form "(Overkiz state
`core:WaterConsumptionState`)", so someone with the same integration can repeat the comparison. Frame notes do not
repeat it. Code and the user docs name the value by our own names and cite the capture by its id, not by the
vendor's state names.

### Expectations are human-verified

`expect:` fields are not auto-derived and bulk-accepted from current code output — that would
just enshrine today's behavior, bugs included. A human (or an AI agent, with explicit
per-capture review reasoning recorded in the change) confirms each expectation before commit.

### Crypto enforcement

`validate.py` recomputes and verifies crypto for every capture, independent of what its `key:`
field claims:
- `key: corpus` captures: every 0x3C/0x3D HMAC must verify, and every 0x32 key-transfer
  payload must decrypt, under the public corpus key
  (`scripts/corpus/protolib.py :: CORPUS_SYSTEM_KEY`, mirroring
  `tests/support/test_helpers.h :: TEST_SYSTEM_KEY`). HMACs count in both directions: usually
  the controller answers a device's challenge (`tx` 0x3D), but a device answering a
  controller-issued challenge (`rx` 0x3D, see `velux_kux100_pairing_full.yaml`) is the
  same construction mirrored — the challenged party HMACs its own preceding frame's cmd+data.
- `key: corpus` captures also have their **self-authenticated** frames checked: a 0x2A payload
  is `[6-byte challenge | 6-byte HMAC over the command byte]`, a whole challenge-response inside
  one broadcast frame. There are no surrounding frames to pair it with, so the 0x3C/0x3D check
  above cannot see it and a reader sees only an opaque blob — which is exactly how an
  un-re-keyed one can slip through review still carrying real-key-derived bytes.
  `scripts/corpus/protolib.py :: SELF_AUTHENTICATED_COMMANDS` lists the commands with this
  shape; only add one there once a capture verifies under a known key.
- `key: corpus` captures also have their **one-way (1W) frames** checked, by one rule rather
  than a list per command. A 0x30 add-controller frame is checked on its own: its wrapped key
  must unwrap to the corpus key (in any capture, see below) and its optional MAC trailer must
  verify. Every other 1W frame (protocol bit set in CTRL0: remove-controller 0x39, the hub's own
  EXECUTE 0x00 commands, a remote's 0x20, ...) must end `seq(2) + mac(6)` inside its declared
  length, and that MAC, taken over `cmd + data` with the sequence, must verify under the
  corpus key (`scripts/corpus/protolib.py :: oneway_mac_parts()`). A 1W frame of any other
  shape fails, so a new 1W command cannot slip through unchecked: teach `oneway_mac_parts()` the
  shape, or leave the capture `key: unknown`. `--rekey` verifies each such frame under the real
  1W key (`--oneway-key-from` or `IOHOME_ONEWAY_KEY`; for the hub's own commands that is its
  system key) and re-signs it. `key: unknown` captures of real remotes are not checked, because
  they are signed with keys that are not ours.
- **Any** capture, regardless of `key:` mode, containing a 0x32 key-transfer frame whose
  payload does not decrypt to the corpus key is a hard validation failure — this is the safety
  net that stops an un-re-keyed raw pairing capture from ever being committed. A key is either
  **pushed** (`0x31` → `0x3C` → `0x32`: the IV is built from the `0x31` command byte and the
  `0x3C` challenge) or **pulled** (`0x38` carrying a challenge → `0x32` from the other party:
  the IV is built from the whole `0x38` body, as a KLR 200 does it), and
  `scripts/corpus/protolib.py :: find_key_transfers()` places both. A `0x32` it cannot place,
  because the frames it was masked with are missing, fails too: it cannot be shown to hold the
  corpus key.

Cross-language agreement between this Python port and the real C++ implementation is pinned by
known-answer vectors: `scripts/corpus/tests/data/crypto_kat.yaml` and the hardcoded vectors in
`tests/corpus/corpus_crypto_test.cpp` are both generated from the same C++ run
(`tests/corpus/corpus_bootstrap_dump_test.cpp :: DISABLED_PrintCryptoKatVectors`); a divergence between
the two implementations fails a gate on both sides.

### Timed replay

`corpus_exchange_replay_test.cpp` and `corpus_pairing_replay_test.cpp` drive the real exchange and
pairing engines with a capture's frames. When every frame of a real (non-synthetic) capture has a
`t_ms`, the replay runs on the capture's own timeline, under the host test clock's manual mode:

- each `rx` frame arrives its captured gap after the start of the send that answers to the `tx`
  frame before it. In the exchange replay that is the send with the same index; in the pairing
  replay, the first send with the same bytes, since retry counts there are not asserted. Within a
  run of identical retries, the gap is taken from the last try, the one the reply followed;
- every send takes its modelled airtime (preamble, sync word, and the frame and its CRC as 10-bit
  UART cells, at 38.4 kbps), so the engine starts listening when a real one would;
- `rx` frames before the first `tx` arrived before the exchange began and are not replayed.

The engine's real response windows, retry gap and exchange budget therefore decide what it hears:
a window shorter than a captured reply, or a budget that no longer fits the retries a capture
shows, fails the replay. There is no tolerance band to tune. A captured reply time is a fixed
input, and the only question is whether the engine was listening.

When the replayed side sends a longer preamble than the capture did, a captured gap can end
before this side's own transmission does. The reply is then delivered as soon as the engine
listens, not dropped. The capture never showed a loss, and a replay must not invent one.

A capture of a whole move (a command and the status reads that follow it, several exchanges) has no
`expect.exchange`; `corpus_move_replay_test.cpp` replays it through the hub's status poll policy
instead. The hub sends the command and then reads when its policy says a read is due, each device
reply arrives its captured gap after the matching send, and the test asserts how many reads the move
costs and when the last one goes out.

A capture is replayed by the exchange suites only when it has `expect.exchange`. `validate.py`
warns about a capture in a replayed phase (`exchange`, `statuspoll`, `pairing`, `discovery`) that
has `tx` frames but no `expect.exchange`. The warning is expected for:

- an excerpt that is missing frames the engine needs (for example a challenge);
- a log that spans several exchanges;
- a roll-call, which has its own suite (`corpus_spe_rollcall_replay_test.cpp`);
- a discovery or pairing attempt that is not a completed pairing.

Add `expect.exchange` when a capture is one complete exchange, and check that it replays.

## Contribution workflow

1. Capture frames — own hardware, or a community-supplied log via `IOHOME_FRAME_LOG`/monitor
   configs (see `docs/configuration/tuning.md` and the
   [Reporting unsupported devices](../../docs/contributing.md#reporting-unsupported-devices)
   checklist).
   ⚠️ Never paste a raw pairing log (`0x31`/`0x32`/`0x33`) publicly — see "Key hygiene" above.

   **Getting the raw `0x32` bytes for `--rekey`:** a normal build cannot produce them — `0x32`
   payloads are always masked in frame logs (`log_frame.h`'s `render_frame_hex_redacted()`),
   independent of `IOHOME_FRAME_LOG`. To capture a genuine own-hardware pairing exchange for
   re-keying, temporarily rebuild with the separate, maintainer-only
   `-DIOHOME_UNSAFE_LOG_KEY_MATERIAL` flag (see its doxygen in `log_frame.h` for the full rules),
   capture the one exchange you need, then rebuild without it immediately. Never commit a config
   with it enabled, never use it on a device whose logs anyone else can see, and never paste
   output captured under it anywhere before `--rekey` has run. (If the raw bytes genuinely cannot
   be obtained at all and you independently know the plaintext inputs — a real recovered key, the
   challenge, and the IV `data` convention — the corpus-key payload can instead be computed
   directly via `crypt_key()`/`protolib.crypt_key()` without ever touching the real key bytes;
   label such a frame's `note:` clearly as computed, not captured, if you ever fall back to this.)
2. Scaffold a capture YAML with `scripts/corpus/ingest.py`, which parses both on-air log tags
   (`io_capture` structured, legacy `io_frame`) plus a liberal fallback for mangled pastes, and
   proposes mechanically-derivable `expect:` fields (cmd/start/end/protocol only):
   ```bash
   python3 scripts/corpus/ingest.py pasted_capture.txt \
       --id somfy_awning_discovery_with_overheard_smoove_1w --device "Somfy Sunea IO motor" \
       --captured-with sx1262 --origin github-issue \
       --issue https://github.com/laberning/home_io_control/issues/27 --date 2026-07-06
   ```
   `--id` must follow the `<subject>_<phase>[_<scenario>][_<chip>]` convention above; `-o`
   defaults to `tests/corpus/captures/<phase>/<id>.yaml` (phase taken from the id) and rarely
   needs to be given.
   Pipe a trimmed excerpt through stdin (`sed -n '10,40p' file.txt | ingest.py - ...`) instead of
   ingesting a whole log when you only want one scenario out of it. Every capture `ingest.py`
   emits is `key: unknown` unless you pass `--rekey`.
3. **Own-hardware captures with a real system key**: re-key at ingest time instead of committing
   real crypto. `--rekey` verifies every captured HMAC / key-transfer payload against your real
   key (hard abort on any mismatch — never silently produces bad output), rewrites them under
   the public corpus key, and marks `key: corpus`. Node IDs are kept as captured — see "Key
   hygiene" above, only the key itself needs this treatment:
   ```bash
   python3 scripts/corpus/ingest.py my_capture.log --rekey \
       --system-key-from config/secrets.yaml \
       --id somfy_awning_exchange_open_sx1262 --device "..." --captured-with sx1262 \
       --origin own-hardware --date 2026-07-06
   ```
   `--system-key-from` refuses to read a path that is not git-ignored. Run this only locally,
   never in CI, and never on a community-supplied log you don't have the real key for.
   `--remap OLDHEX=NEWHEX`/`--role NEWHEX=name` are available if you ever want to anonymize a
   specific node ID for some other reason, but are not needed for privacy.
   **Someone else's pairing capture** (`reference-material`, ADR 0023 — a published log from a
   device this project has no access to) has no `--system-key-from` file to point at: the system
   key is a third party's and exists nowhere but inside the capture. Use
   `scripts/corpus/rekey_capture.py` instead, which recovers that key in memory by decrypting the
   capture's own `0x32` payload under the public `TRANSFER_KEY`, hands it straight to the same
   verify-and-rewrite pipeline, and never prints or stores it — the only thing it says out loud
   is a sha256 fingerprint:
   ```bash
   python3 scripts/corpus/rekey_capture.py ~/outside-the-repo/raw_capture.yaml \
       -o tests/corpus/captures/pairing/velux_kux100_pairing_full.yaml
   ```
   Unlike `ingest.py`, it takes an already-written capture YAML rather than a log, and edits it
   as *text*: only the rewritten `hex:` values and `key:` change, so hand-written descriptions,
   notes and `expect:` blocks survive verbatim. Write that pre-re-key YAML outside the repo (or
   under a git-ignored path — the tool refuses an untracked committable input, since until it runs
   the file is a verbatim record of a real key) and delete it once the re-keyed capture is in place.

   `rekey_capture.py` also takes `--system-key-from` for a capture that has **no** 0x32 to recover
   a key from — an own-hardware exchange whose only crypto is a 0x3D HMAC, hand-assembled from a
   log rather than piped through `ingest.py`. For a contributor's exchange whose key only appears
   in a separate key-transfer capture of the same installation, `--system-key-from-capture
   RAW.yaml` recovers it from that capture instead, in memory, under the same "not committable"
   rule for both inputs. Same pre-commit rule: run it before the capture is
   ever committed. A wrong key aborts before writing anything (the captured HMAC must verify
   first), so a mistyped path cannot corrupt a capture. Prose is never rewritten, so the tool
   prints a reminder if the file still says something like "HMAC not verifiable" after the bytes
   have been re-keyed.

   **The tell that a capture needed this and didn't get it:** `key: unknown` on an
   `origin: own-hardware` capture that contains 0x3D/0x32/0x2A frames. `key: unknown` is honest
   only when nobody involved has the key — a community log, or reference material. On your own
   hardware you *do* have it, so the label is wrong and the HMACs are real-key bytes.
4. Fill/correct `expect:` only with fields you have verified — `ingest.py`'s proposals are
   marked `# PROPOSED — verify before commit` and must be confirmed against real decoded output
   (own hardware) or the issue thread's established facts (community logs), not rubber-stamped.
5. Run `python3 scripts/corpus/validate.py` locally (or `make corpus-validate`, part of `make lint`)
   to check the capture is internally self-consistent (CRC, CTRL0 length, schema) and that its
   crypto promises hold (`key: corpus` HMACs verify; any `0x32` frame, in any capture, decrypts
   to the corpus key — see "Crypto enforcement" above).
6. Commit the capture YAML. That's it — `make unit-test` regenerates the C++ fixture header
   from it automatically; there is no generated file to commit alongside it.

### Growth convention

A device-specific protocol bug is not considered fixed until its capture is in the corpus: the
fixing PR should add the capture (and a decode/classification assertion that would have caught
the bug) in the same change. Name it by its subject and protocol phase like every other capture
(see "Naming convention" above) so it lands in the right `<phase>/` directory, and set
`source.issue` to the originating discussion — issue traceability lives in that field
(`grep -rl 'issues/<n>' captures/`), never in a filename prefix.
