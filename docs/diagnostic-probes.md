# Diagnostic probes
<!-- doxygen-label: diagnostic_probes -->

Sending opcodes this project has not fully decoded yet, to learn what a device answers. This is a
deliberately gated feature. Every probe but three is read-only reconnaissance; the exceptions,
`subscribe_event` and `unsubscribe_event`, which change the device, and `execute_priority`, which sends a STOP, are
marked as such below. `priority_level` is meant as a read; the two devices captured with no lock active answered it with `ERROR_RESP FE 05`, and two motors locked by their A/M switch answered the level they refuse commands at with a `0x1A` reply and kept working as before. A cover with `automation_lock: true` sends the same request at level 7 by itself, once after boot and then hourly while its Automation Locked sensor is on, and reads the answer (experimental until a reporter's hardware confirms it, see [Automation lock](configuration/cover.md#automation-lock)); the probe never changes a sensor.
`read_object` reads a device object in several frames and is described in [Reading a device object](#reading-a-device-object). `register_00` and `register_01` read one register and are described in [Reading registers](#reading-registers).


> [!WARNING]
> **Sends opcodes this project has not decoded — use with caution.** A probe's reply format is,
> by definition, not yet understood. Sending one to a real device is normally low-risk (most of
> these are read-shaped requests real hubs send routinely), but it is not risk-free: an unknown
> command could have effects on the target device that this project cannot predict. Probes only
> ever reach devices already paired to this hub (see below).
> Prefer the field-observed starting values given below over inventing your own, and prefer
> testing on a light/switch over a motor when you do widen — see "Widen carefully" below.

> [!WARNING]
> **`subscribe_event` writes a subscription into the device, and no confirmed way to remove it is
> known.** `unsubscribe_event` is an untested attempt at one. A battery-powered device may spend
> battery on the reports it then sends. Use it on one device and one event at a time, start with
> `index` 1, and read the table rows below before you run it.

`home_io_control.diagnostic_probes: true` enables two hub actions, `probe_device` and
`probe_sweep`, for sending a handful of opcodes this project has observed on the wire but never
fully decoded, and for reading back the raw, uninterpreted reply. This is protocol-research
tooling for closing exactly that kind of open question on hardware you own — see
[ADR 0024](adr/0024-diagnostic-probes-gated-and-isolated-from-the-status-decoder.md) for how it is
gated and isolated from the rest of this component, and
[ADR 0060](adr/0060-a-state-changing-diagnostic-probe.md) for the one probe that changes a device.

```yaml
home_io_control:
  node_id: "C0FFEE"
  system_key: "..."
  diagnostic_probes: true
```

**It only ever targets a device already paired to this hub.** `probe_device`/`probe_sweep`
resolve their target the same way every other management action does — there is no path from this
instrumentation to a device this hub has not already paired with and does not already hold a key
for. Every probe additionally refuses while the target device's last known state is "moving" —
an unknown frame is never sent into a device state machine that is already mid-transaction. This
is the device's last reported movement state, not a check on anything in flight: it never applies
to a light/switch, and it can be stale if the device was last moved from a physical remote the hub
never saw.

## Calling the actions

Same node-scoped naming as every other action in this component — see
[Hub actions](configuration/actions.md) for the full explanation of
how `<node_name>` is derived from `esphome.name`. For a config with `name: hioc-heltec-v2`:

```yaml
action: esphome.hioc_heltec_v2_probe_device
data:
  device_id: "FEEB1E"
  probe: "private2"
  index: "0x09"
```

To read FP10, FP15 and FP16 of a water heater, pass the FPI2 bitmap to `status_fp_high` as the index:

```yaml
action: esphome.hioc_heltec_v2_probe_device
data:
  device_id: "FEEB1E"
  probe: "status_fp_high"
  index: "0x43"
```

`probe_sweep` takes a range instead of a single `index`:

```yaml
action: esphome.hioc_heltec_v2_probe_sweep
data:
  device_id: "FEEB1E"
  probe: "status_ext"
  first_index: "0x00"
  last_index: "0x01"
```

- `device_id` (required, both actions): the 6-hex-character IO-homecontrol device ID, same as
  every other management action.
- `probe` (required, both actions): which frame to send — see the table below.
- `index` (`probe_device`) / `first_index` + `last_index` (`probe_sweep`): always plain strings —
  `"6"` and `"0x06"` are both accepted; anything else is rejected with a clear error rather than
  silently defaulting to `0`. Home Assistant requires every field of an action, so pass
  `index: "0"` to a probe that takes no index (`get_info1`, `get_info2`, `general_info3`,
  `status_mp_fp`): the hub ignores the value. `probe_sweep` is bounded to 16 indices per call, spaced a second
  apart, and reports one line per index (answered / error-coded / silent / refused).
- Every reply is reported as raw hex plus its command byte, deliberately uninterpreted, because
  the point of a probe is that the reply's meaning is not yet known. The one exception is a
  limitation reply (`0x26`): the message adds a decoded line labelled `assumed layout` beside the
  raw hex. `probe_device` puts it in the
  result event's `response_cmd`/`response_cmd_name`/`response_hex` fields; a sweep's per-index
  replies are inline in `message` — see [Hub actions](configuration/actions.md). Every
  successful reply is also logged
  at the `io_capture` DEBUG tag (the same structured logging every other received frame uses), so
  with `logger: level: DEBUG` a captured reply pastes directly into `scripts/corpus/ingest.py`
  with no reformatting — this does not require the `-DIOHOME_FRAME_LOG` build flag.

## Available probes

| `probe` | Sends | `index` selects | Start with | Evidence for the starting values |
|---|---|---|---|---|
| `private_fn` | `CMD_PRIVATE` (0x03) with a chosen function ID | The function ID | `0x06` or `0x09` | Not field-observed on the wire — every captured `CMD_PRIVATE` frame uses function ID `0x03`. On real hardware (17 solar devices plus this project's own mains motors) `0x06` and `0x09` returned a stored/target **position**: `0x06` is always `00 00`; `0x09` tracked shutters closing. Not a battery probe. |
| `private_fn_sub` | `CMD_PRIVATE` (0x03) at function ID `0x09`, with a chosen second payload byte | The second payload byte (`data[1]`) | `0x01` | **Not field-observed.** Every `CMD_PRIVATE` frame ever captured — by this project or by a real hub — has `0x00` in this byte, so nothing on air pins down what it means. Treat any reply as uninterpreted. |
| `status_ext` | Extended `CMD_PRIVATE` at selector `0x80` | The block/`N` value | `0x00` and `0x01` | Field-observed: real hubs send exactly these two values to real motors. |
| `status_ext_fn6` | Extended `CMD_PRIVATE` at selector `0x80`, function ID `0x06` | The block/`N` value | `0x00`, then `0x80` | The 4-byte extended **shape** is field-observed: a real hub sends `03 80 00 00` and `03 80 01 00` to real motors (40 frames across two logs), and the `0x80` at `data[1]` is what makes the `0x04` reply carry its trailing extended block. The **function ID** `0x06` in that shape is *not* field-observed — no hub has ever been seen sending it. `probe_sweep` caps a run at 16 consecutive indices, so `0x80` is out of reach of a sweep starting at 0 — send it with `probe_device` (or sweep `0x80`–`0x8F` explicitly). |
| `status_ext_fn9` | Extended `CMD_PRIVATE` at selector `0x80`, function ID `0x09` | The block/`N` value | `0x00`, then `0x01` | Same shape evidence as `status_ext_fn6`; the function ID `0x09` in this shape is not field-observed. On the ordinary 3-byte form, `0x09` returned a stored position on every device tested — not a battery value. |
| `get_info1` | `CMD_GET_INFO1` (0x54), no payload | — (`probe_device` only; `probe_sweep` rejects it) | — | Field-observed: a real hub sends `0x54` on air. Two `0x55` answers are in the corpus (`velux_window_probe_metadata_replies`, `somfy_rs100_probe_get_info1_sx1262`); their layout is not decoded. A device may also draw an `0xFE` "opcode not supported" or nothing at all — that is itself a result worth recording. |
| `get_info2` | `CMD_GET_INFO2` (0x56), no payload | — (`probe_device` only; `probe_sweep` rejects it) | — | The **request** has never been captured; it rests on the protocol's even=request / odd=answer pairing rule. The **answer** `0x57` is captured and carries a leading ASCII reference string followed by the packed type/subtype bytes this component already decodes. Reply strings are wire-observable and citable as-is; do not attempt to resolve one to a model name from any non-public source. |
| `general_info3` | `CMD_GET_GENERAL_INFO3` (0x58), no payload | — (`probe_device` only; `probe_sweep` rejects it) | — | — |
| `private2` | `CMD_PRIVATE2` (0x0C), long wire form | The modifier byte | `0x06`, then `0x05`, `0x09` | Field-observed: a real hub sends exactly these modifier bytes in the long form to real motors (e.g. request data `D4 00 80 D8 06 00`). On the Sunea awning and the Izymo dimmer the long form at modifier `0x00` or `0x03` draws only `D4 00` in place of a value, also after a My change; use `private2_short` to read a stored favourite. |
| `private2_short` | `CMD_PRIVATE2` (0x0C), short wire form | Same as `private2` | `0x03`, then `0x09` | Field-observed: a real hub sends the short form with these modifiers (e.g. request data `D8 03 00 00`). Index `0x00` (request `D8 00 00 00`) read the stored favourite position of a Somfy Sunea awning: the reply's main value followed the My position saved with the remote (see "Reading a `private2` / `private2_short` reply" below). Five mains Somfy RS100 IO answered it too. Experimental on any other device. |
| `status_mp_fp` | `CMD_PRIVATE` (0x03) function `0x01`, FPI mask `0xFE` (main parameter plus FP1-FP7), no index | — (`probe_device` only; `probe_sweep` rejects it) | — | The same read-only status request a VELUX KLF 200 gateway sends to its devices (public KLF 200 API specification v3.18, section 10.3.1.4), heard on air at 868 MHz and 2.4 GHz. This is the gateway's position and status poll: it does not read a limitation, so it cannot show rain protection (use `limitation` for that). The probe reports the reply raw: byte 0 `2D` (state 5, done, under result code 5, a parameter the read asked for is unknown), the main parameter, then the parameter values. An Atlantic Calypso Connecté water heater answers this read with the main parameter, its target temperature, and holds none of FP1 to FP7 (corpus `atlantic_calypso_probe_status_mp_fp`); the [water heater](configuration/water-heater.md) poll therefore reads the main parameter with FP15 and FP16. |
| `status_fp_high` | `CMD_PRIVATE` (0x03) function `0x01`, FPI1 `0x00` (main parameter only), FPI2 set to the index, one status type per set bit | The FPI2 bitmap, `0x01` to `0xFF` with at most 7 bits set: bit 7 = FP9 down to bit 0 = FP16 (`0x43` reads FP10, FP15 and FP16; `0x78` reads FP10 to FP13; any other value is rejected; `probe_sweep` refuses this probe because the index is a bitmap) | `0x43` | The `status_mp_fp` request with the second parameter bitmap of the KLF 200 API specification v3.18, section 10.3.1.4. A device that does not know it may answer `0xFE` or stay silent. **Answered on air:** an Atlantic Adelis towel dryer answers index `0x78` with FP10 to FP13 ([issue #202](https://github.com/laberning/home_io_control/issues/202), corpus `atlantic_adelis_probe_status_mp_fp`). In the towel dryer's reply FP12 is the comfort setpoint and FP13 the eco setback, each a big-endian value scaled over a range like a temperature main parameter (FP12 `0x770C` = 19.5 °C over 7–28 °C, FP13 `0x2ADB` = 3.5 K over 2–9 K), equal to the dryer's own registers `0x0103` and `0x0104`. An Atlantic Calypso Connecté water heater answers index `0x43` with FP10, FP15 and FP16, unauthenticated; its main parameter is the target temperature, as in its `status_mp_fp` reply ([issue #198](https://github.com/laberning/home_io_control/issues/198)). The probe reports the reply raw: flags, the main parameter, the FPI2 echo, then one 16-bit value per set bit; nothing decodes it. |
| `limitation` | `CMD_LIMITATION_STATUS_REQ` (0x25) with data `{selector, 00, 00}` | `0` = resulting minimum, `1` = resulting maximum (any other value is rejected; `probe_sweep` accepts `0` to `1`) | `0`, then `1` | The request pair a VELUX KLF 200 gateway sends to its windows every five minutes, heard on air at 868 MHz in issue #98 (selector `80`, then `C0`). Its purpose follows the KLF 200 API specification v3.18, section 10.5 (get limitation: resulting minimum and maximum). The value layout is confirmed on a VELUX window dry and under rain; the originator and remaining-time bytes are unverified. |
| `subscribe_event` | `CMD_SUBSCRIBE_EVENT` (0x73) with data `01 <event hi> <event lo>` | `0` = battery level event `0x2001`, `1` = local sensor event `0x2005` (any other value is rejected; `probe_sweep` refuses this probe) | `1` | **Both indexes accepted by an RS100 Solar io** ([issue #156](https://github.com/laberning/home_io_control/issues/156)). The one probe that changes a device: it asks the device to report the event from now on, and no way to cancel that is known. Only those two events can be sent. A try the device authenticated but did not answer is sent once more, never a third time, so a device that takes the subscription and says nothing back ends as "accepted but no response". The RS100 answers at once with the event's current value, which the probe result names (`[event 0x2005, 5 data bytes]`) and puts on the "Last Device Event" sensor. To read these values regularly, use the cover keys `sun_level_poll_interval` and `battery_level_poll_interval` instead ([Sun level and battery level](configuration/cover.md#sun-level-and-battery-level)). |
| `unsubscribe_event` | `CMD_SUBSCRIBE_EVENT` (0x73) with data `00 <event hi> <event lo>` | Same as `subscribe_event` (`probe_sweep` refuses it too) | `1` | **Untested guess.** The subscribe request with its first byte cleared, as an attempt to undo a subscription. Whether it works shows only in whether the device's reports stop on "Last Device Event" afterwards; an answer to the request alone proves nothing. Same guards and re-send rule as `subscribe_event`. |
| `read_object` | `CMD_TRANSFER_OPEN` (0x46), then `CMD_UNKNOWN4A_REQ` (0x4A) blocks, then a close | `0` to `32`, one object each, listed under "Objects you can read" below, optionally followed by `:<offset>` (any other value is rejected; `probe_sweep` walks the offsets of one row) | `2` first, then `3`, `4`, `0`, `1` | Reads, never writes. See "Reading a device object" below. |
| `register_00` | `CMD_WRITE_PRIVATE` (0x20) with data `0C 60 00 <index>`: a read of register `0x00<index>` | The low byte of the register number, `0` to `255` | `0`, then upward in blocks of 16 (`probe_sweep` accepts it) | Swept on an Atlantic Calypso Connecté water heater ([issue #198](https://github.com/laberning/home_io_control/issues/198)). Only for register-protocol heaters and domestic hot water devices; refused for every other kind. Read direction only: see [Reading registers](#reading-registers). |
| `register_01` | `CMD_WRITE_PRIVATE` (0x20) with data `0C 60 01 <index>`: a read of register `0x01<index>` | The low byte of the register number, `0` to `255` | `0`, then upward in blocks of 16 (`probe_sweep` accepts it) | The request shape climate support sends to Atlantic AGILIA IO radiators when it polls them ([issue #165](https://github.com/laberning/home_io_control/issues/165)). Same kind restriction and read-only guarantee as `register_00`. |
| `execute_priority` | `CMD_EXECUTE` (0x00) STOP (`D2 00`) at a chosen ACEI priority level (`0x47` at level 2, `0xE7` at level 7) | The ACEI priority level, `2` (user_high) to `7` (auto_default); `0` and `1` are protection levels and refused (`probe_sweep` refuses this probe) | `7`, then `2` | **A command, not a read.** A Somfy motor behind a wired Smoove Uno io A/M switch answers `7` with `ERROR_RESP FE 38` (`PRIORITY_LOCKED`) while the switch is on M and takes `2`; on A it takes `7`. A STOP asks a resting cover that question without moving it; compare the answer to `7` with the switch on A and on M. The probe refuses a cover the hub believes is moving, but a STOP still stops a cover that was moved from a pad the hub did not hear. |
| `priority_level` | `CMD_PRIORITY_LEVEL_REQ` (0x19) with one data byte, the priority level | The priority level, `2` (user_high) to `7` (auto_default); `0` and `1` are protection levels and refused (`probe_sweep` refuses this probe) | `7`, then `2` | A real gateway sends this request to a Somfy awning motor with the level 2 and then 4 ([issue #27](https://github.com/laberning/home_io_control/issues/27)); a Somfy Sunea awning (levels 2 to 7) and a Somfy Izymo dimmer (levels 7 and 2), each with no lock active, answered every level with `ERROR_RESP FE 05` (the awning after a challenge, the dimmer without one) (result code 0, state done) and no `0x1A` reply, and took commands from the hub as before (`somfy_awning_probe_priority_level_sx1262`, `somfy_izymo_dimmer_probe_priority_level_sx1262`). Two Somfy motors locked by their A/M switch on M (one behind a wired Smoove Uno io, one behind a wireless Smoove 1 A/M io) answered level 7, the level they refuse commands at, with a `0x1A` reply carrying three data bytes, and level 2 with `ERROR_RESP FE 05`; both took commands as before afterwards ([PR #268](https://github.com/laberning/home_io_control/pull/268)). A Somfy Sunea awning and a Somfy Izymo dimmer locked at the levels 4 to 7 for 150 seconds answered the levels 4 to 7 with `0x1A` and the data `05 04 01`, and the levels 2 and 3 with `ERROR_RESP FE 05`; the second data byte counted down by one every 30 seconds, and after the lock ended level 7 answered `FE 05` again (`somfy_awning_probe_priority_level_locked_sx1262`, `somfy_izymo_dimmer_probe_priority_level_locked_sx1262`). The hub decodes none of the data bytes. That is too few devices to call the probe a pure read, so it is not swept. The probe reports whatever comes back (an answer, an error answer or silence) raw and decodes nothing; the hub's own read of a cover with `automation_lock: true` is [ADR 0156](adr/0156-the-hub-asks-a-covers-motor-whether-automations-are-locked.md). Try `7`, then `2`, on a motor with a lock active (a Smoove Uno io A/M switch on M, or a wind or rain lock), and afterwards move the cover from the hub and from its remote to check that it still takes commands. Please share the raw answers in an issue, and say there if the cover stopped taking a command. |
| `limitation_entry` | `CMD_LIMITATION_STATUS_REQ` (0x25) with data `{selector, 00, 00}` | The selector byte itself: `0`, `1` or `0x40`, the three a VELUX KLR 200 remote was heard sending (any other value is rejected, including `0x80` and `0xC0` of `limitation`; `probe_sweep` refuses this probe) | `0x40`, then `0` | The longer limitation read of a VELUX KLR 200 remote, heard on air with a VELUX INTEGRA CVP 060090 window with a rain sensor ([issue #272](https://github.com/laberning/home_io_control/issues/272); corpus `velux_klr200_probe_limitation_entry_rain_lock_sx1262`, `velux_klr200_probe_limitation_entry_remote_override_sx1262`). The window answers it with 7 data bytes where `limitation` draws 5, and it answers the hub's probe as it answers the remote (corpus `velux_window_probe_limitation_entry_rain_lock_sx1262`, `velux_window_probe_limitation_entry_remote_override_sx1262`, `velux_window_probe_limitation_entry_hub_override_sx1262`, `velux_window_probe_limitation_entry_dry_sx1262`). The last two bytes read as the originator and the remaining time of the public KLF 200 API (specification v3.18, section 10.5.4): originator `02` (rain) in a rain lock, originator `01` (user) with a time that counts down during the remote's 15-minute rain override. After the hub's own rain override (`open_in_rain_device`) the answers name no originator and no time, as in dry weather. The meaning of the other bytes and of the selectors is not known. It sends a plain read and is not swept. The probe reports the answer raw and adds a decoded line labelled `assumed layout`, and applies nothing to the device record, so the cover's rain sensor does not change. On a VELUX window with a rain sensor, send `0x40`, `0` and `1` in each of three situations and share the raw answers in an issue if they differ from the ones recorded below: in dry weather, in a rain lock (a wet sensor), and during a rain override started with the remote (press open on the remote, confirm the rain warning, then run the three probes within the 15 minutes). A window that stays silent is a result too. |

A `get_info2` reply (`0x57`) leads with printable ASCII: paste the raw hex into the corpus and
read the string off it, but record only what the wire shows — do not resolve it to a model name
from any non-public source.

## What each probe and index has returned

A running record of what these frames actually draw back — as much as is understood so far.

| probe / index | what came back |
|---|---|
| `private_fn` fn `0x06` | `data[2..3]` = `00 00` on every device probed — two mains motors of ours plus 17 solar shutters via a field reporter. No content. |
| `private_fn` fn `0x09` | `data[2..3]` = a stored position: `D8 0A` on the dimmer (`0xD8` == `POS_FAVORITE`), `58 22` on the awning; solar shutters in the field data tracked their real position as they closed. |
| `status_ext` (fn `0x03`), index = block | Field-observed selector. Device-dependent framing (see `status_ext_fn9`). Blocks `0x00`/`0x01` are what real hubs send. |
| `status_ext_fn9`, index = block | Reply framing is device-dependent: some devices answer `data[0]` = the `0x04`/`0x05` stopped-flag byte with an `0x80`-tagged block, others answer `data[0] = 0x2D` (state 5, done, under result code 5, a parameter the read asked for is unknown) with no block. On the dimmer the `0x80` block **tail changes with the index** (`… 80 00 00 00` at `0x00` → `… 80 D8 06 00` at `0x01`) — first time one of our own probes drew a non-empty, index-selected block; content is position family (`D8 06`). The awning ignores the index. A Velux window kept `data[2..3]` = its live position and appended an index-selected `0x80` tail (`78 00` / `50 00` / `C8 00` at different blocks — position-family values, meaning undecoded). |
| `status_ext_fn6`, index = block | `data[2..3]` zeroed, same as `private_fn` fn `0x06`. Walking past the last block the device implements draws `ERROR_RESP` result code `0x58` (`TOTAL_INCOHERENCE`) — seen cross-vendor (Somfy Sunea awning + dimmer at block `0x80`; a Velux window at block `0x0F` and every block `0x80`–`0x8F`). Read it as "that index does not exist on this device". |
| `private_fn_sub` (fn `0x09`), index = `data[1]` | Byte-identical to the `private_fn` fn `0x09` reply on both mains devices — the non-zero second payload byte changed nothing. On a Velux window a non-zero `data[1]` flipped the reply's `data[0]` to `0x2D` and, at an irregular set of sub-indices, appended a `00 20` field — both undecoded. |
| `get_info2` (`0x56`) | `0x57` reply: 10 printable ASCII bytes (`5143802A06`, `5071662B09`, `5165948A01`) — a Somfy-internal reference / sw-version code, **not** a public catalogue number. The next two bytes (`data[10..11]`) are the packed device type/subtype this component already decodes via `decode_packed_device_type()` — verified: dimmer → `LIGHT`, awning → `HORIZONTAL_AWNING`, Velux window → `WINDOW_OPENER`. `data[12..15]` undecoded. |
| `get_info1` (`0x54`) | A VELUX window answered `0x55` with `00 00 00 00 00 00 00 00 00 30 03 00 00 00` (corpus `velux_window_probe_metadata_replies`). An RS100 Solar io answered with the ASCII bytes `5163341E02` and then `04 00 FF FF` (corpus `somfy_rs100_probe_get_info1_sx1262`). Nothing decodes either yet. |
| `subscribe_event` (`0x73`) | On an RS100 Solar io, both indexes are accepted behind a challenge and answered with a `0x71`. Index `1`: event `0x2005` with five data bytes `06 00 <hi> <lo> B9`; the value in bytes 2–3 is 0 at night and 183 and 744 in daylight (corpus `somfy_rs100_probe_subscribe_event_sx1262`, `somfy_rs100_probe_subscribe_event_daylight_sx1262`). Index `0`: event `0x2001` with one data byte, 100, while the battery read full (corpus `somfy_rs100_probe_subscribe_event_battery_sx1262`). |
| `unsubscribe_event` (`0x73`, action `00`) | Not yet sent to a device. Run it only after `subscribe_event` drew reports, then record whether they stop. |
| `read_object` (`0x46`/`0x4A`) | Somfy Izymo dimmer, protocol version 3 (`get_info1` byte 11 = `03`): index `2` opened plainly (`47` accepted, 16 bytes), the block reads were challenged and answered, and the record is `00` + "MODULE DIMMER" + padding. Indexes `0` and `1` were refused with status 3 and length 0. Index `3` returned the 14 bytes of the `get_info1` answer and index `4` the 16 bytes of the `get_info2` answer, byte for byte. Somfy RS100 Solar io, protocol version 4 ([issue #156](https://github.com/laberning/home_io_control/issues/156)): index `0` returned all 150 bytes, index `1` 54 of 67 bytes (the last block got no answer), indexes `3` and `4` 14 and 16 bytes, index `3` equal to its `get_info1` answer. A later round on that RS100, with the 650 ms pause, read indexes `1`, `2` and `5` to `29`: 21 of the 27 reads came back in full (object ids `0x8103`, `0x8102`, `0x8104`, `0x8003`, `0x8000`, `0x8005`, `0xC001`, `0x6103`, `0xA602`, `0xA603`, `0xA604`, `0xA607`, `0xA609`, `0xA60B`, `0xA60D`, `0xA610`, `0xA611`, `0xA612`, `0xA614`, `0xA617` and `0xA618`); three are longer (`0xA601` 366 bytes, `0xA613` 431, `0xA615` 341) and have not been read yet; they fit the 432-byte cap; `0xA606` was challenged and then lost, `0x6104` was never answered, and `0x6105` answered status 7 with length 0, twice and with no other transfer open, which the probe reports as an empty object. With the pause, 71 of 82 block requests (87 %) were answered on the first try. The objects read in full ran from 3 to 247 bytes. |
| `register_00` / `register_01` (`0x20`, read) | `register_00` swept 0x00–0x4F on an Atlantic Calypso Connecté water heater ([issue #198](https://github.com/laberning/home_io_control/issues/198)), `register_01` 0x00–0x3F on an Atlantic Adelis towel dryer ([issue #202](https://github.com/laberning/home_io_control/issues/202)). On both, a register the device lacks can answer with an empty value; the Adelis also repeated the value read before it, see [Reading registers](#reading-registers). Record every answer per register, and retry silent ones closer. |
| `general_info3` (`0x58`) | Dimmer answered a real `0x59`; a Somfy awning and a Velux window both replied `ERROR_RESP` result `0x08` (`COMMAND_UNKNOWN`: the device does not implement the command). Device-dependent. |
| `private2` / `private2_short` (`0x0C`), index = modifier | `0x0D` reply; the main value is a stored parameter, not a live reading, and `D4 00` in its place means no stored value. Byte-identical day vs night across 17 solar devices, and byte-identical between two window positions on a Velux window — its short form at modifier `0x03` read back the stored ventilation position (`BA 00`). The Sunea awning's short form at index `0x00` returned its stored favourite position. See "Reading a `private2` / `private2_short` reply" below. |
| `status_mp_fp` | Unauthenticated, answered with a `0x04` and no challenge. A reply heard from a window: `04 2D 60 00 00 80 00 00 00`. The main parameter is `00 00` for open and `C8 00` for closed, followed by `80 00 00 00`. Nothing is applied to the device record. |
| `status_fp_high` | Unauthenticated, like `status_mp_fp`. The reply is reported raw (flags, the main parameter, then the parameter values) and nothing is applied to the device record. |
| `limitation` | Unauthenticated, as heard from a KLF 200. Two replies heard from a window with no limitation active: `26 00 00 00 00 00` after the minimum request and `26 00 C8 00 00 00` after the maximum request. The result message adds a decoded line, `limitation (assumed layout): status=0x00 (code 0, state 0) value=100% (C8 00) originator=local_user(0x00) time=0x00 (30 s)`, which reads the five data bytes as the status byte (result code and execution state), value, originator and remaining time. Under rain protection the same window answered the minimum request with `26 00 BA 00 00 00` (93 %) and the maximum request unchanged. The value bytes read as described; the originator and remaining-time bytes were `00` even then, so those two stay an assumption, and the raw bytes stay beside every decoded value. A Somfy awning answers behind an authentication challenge with `26 05 00 00 00 00` (minimum) and `26 05 C8 00 00 00` (maximum) at every awning position: the first byte is `05`, the same status byte the awning sends in its status answers at rest (result code 0, state 5), so the reply carries a value and reads dry. Nothing is applied to the device record. |
| `limitation_entry` | Unauthenticated when the remote sends it. Heard from a VELUX window answering its KLR 200 remote: after `40 00 00` the 7 data bytes `00 C8 00 00 00 02 00` in a rain lock and `00 C8 00 00 00 01 1B` 75 s into the remote's rain override; after `00 00 00` `00 C8 00 00 00 02 01` in a rain lock and `00 64 00 00 00 01 12` 326 s into an override, and once all zeros. The result message adds `limitation entry (assumed layout): status=0x00 (code 0, state 0) value=100% (C8 00) unknown=00 00 originator=rain_sensor(0x02) time=0x00 (30 s)`: the status byte, a value, two bytes that read `00 00` in every sample, the originator and the remaining time `(n + 1) x 30` s. The same window answered all of the hub's own requests, unchallenged, within 2 to 12 ms. In a rain lock `0x40` and `0` both read `00 C8 00 00 00 02 00`. During the remote's override `0x40` read `00 C8 00 00 00 01 1A` at 99 s (810 s) and `0` read `00 64 00 00 00 01 19` at 106 s (780 s): `0` carries the 50 % minimum limit the `limitation` read shows then, `0x40` keeps `C8`. In dry weather `0x40` read `00 C8 00 00 00 00 00` and `0` all zeros, and after the hub's own rain override every answer equalled the dry one. `1` read all zeros in every state. Nothing is applied to the device record. |

**What the replies do and don't carry.** Across every probe and device tried so far — mains and
solar, day and night — the only things recovered are position/target data and, via `status_ext` /
`private_fn` `data[8..10]`, the last commanding node ID. No reply has carried a per-device
sensor value (battery, charge, luminance, temperature). Out-of-range indices answer result code
`0x58` (`TOTAL_INCOHERENCE`). The remaining non-position unknowns — the `00 20`
`private_fn_sub` field, `get_info2` `data[12..15]` — have no decode and no external source.

## Reading a device object

`read_object` asks a device for one of its stored objects and prints the bytes. Somfy controllers
read the two records at index `0` and `1` from every new actuator right after pairing; they list the
events the actuator can report and the sensor types it carries. Nobody has published their byte
layout, so this probe exists to capture it.

One call does three things: it opens the object, pulls it in blocks of up to 18 bytes, and closes the
transfer. Index `2` is a 16-byte name record; indexes `3` and `4` read the object form of the two info answers (`get_info1`, `get_info2`); on a Somfy Izymo they return the same bytes. Use index `2` first to check that the whole flow works on your device
before you read the records.

```yaml
action: esphome.<your_node>_probe_device
data:
  device_id: "ABC123"
  probe: read_object
  index: "2"
```

The result carries the object id, the transfer's length and the bytes in `response_hex`; the log prints
them 24 bytes to a line. The message also shows the raw answer to the open (`hex=`). For a row that opens
twice, such as row `30`, that is the answer to the last open the device answered: normally the second open,
the one that gives the data, and the empty answer to the first open only when the second goes unanswered.
The probe stops without reading when the device answers with an error, refuses the open, reports a length
of 0, or announces more than 432 bytes. It never writes to the device and never changes the state any entity
shows.

A device serves one transfer at a time. While the hub is reading a data object of the same device on its
schedule, the probe refuses with `a scheduled read of this device is in progress, try again in a moment` and
sends nothing, and a sweep stops at that refusal; a scheduled read takes a few seconds.

Expect devices to answer in different ways. An error answer or no reply at all means the device does
not offer that object. Post the log lines, including a refusal, when you report a result.

The probe tells two silences apart, for the open and for every block request. `no reply after 3 attempts`
means the device sent nothing at all: it is asleep, out of range or ignoring the request. `device accepted the
probe request but sent no response` means the device challenged the request, so it heard it, and still sent no
data. A device that holds a different key ends this way too, because the hub cannot see whether its own answer
to the challenge verified. For a read that stops partway, the result says `device accepted the last block request
but sent no response` when the last block was handled that way. Both silences count as a failed exchange in the
device's link-health figures; the second also adds to its unconfirmed-exchange count.

The index may carry an offset after a colon, `"2:0x10"`: the byte position in the object where the read opens, in decimal or `0x`-prefixed hex, sent in the open request. Without one it is `0`, and every object in the table below reads at offset `0` only; an offset the row does not allow is refused before anything is sent. `probe_sweep` with `first_index: "3"` and `last_index: "3"` reads every offset a row allows, one read each, at most 16 per sweep; give both ends the same row (`"3:0x10"` to `"3:0x40"` limits the range).

The probe waits 650 ms before each block request and before the close, and between two opens
unless the row sets a longer pause (2.5 s for row `32`). An RS100 Solar io missed
every block request sent straight after its previous answer and answered the repeat, so the pause
saves one long transmission per block ([issue #156](https://github.com/laberning/home_io_control/issues/156)).
An object of 150 bytes takes about 11 seconds to read. Its exchanges count in the device's link-health figures like those of any other request.

### Objects you can read

Each index opens one object. The class is the second byte of the open request: class 0 holds the
records of the first ten rows, class 2 holds Somfy manufacturer objects and class `0x0C` the entries of
an Atlantic heat pump or boiler.

| index | class | object | what it is |
|---|---|---|---|
| `0` | 0 | `0x8100` | Actuator capacity record |
| `1` | 0 | `0x8103` | Actuator state record |
| `2` | 0 | `0x8003` | Name record |
| `3` | 0 | `0x8001` | Object form of the `get_info1` answer |
| `4` | 0 | `0x8002` | Object form of the `get_info2` answer |
| `5` to `9` | 0 | `0x8000`, `0x8005`, `0x8102`, `0x8104`, `0xC001` | Objects an RS100 Solar io lists in its capacity record; all five were read in full on that device |
| `10` to `12` | 2 | `0x6103`, `0x6104`, `0x6105` | Somfy objects; on an RS100 Solar io `0x6103` was read in full, `0x6104` got no answer and `0x6105` answered status 7 with length 0 |
| `13` to `29` | 2 | `0xA601`, `0xA602`, `0xA603`, `0xA604`, `0xA606`, `0xA607`, `0xA609`, `0xA60B`, `0xA60D`, `0xA610`, `0xA611`, `0xA612`, `0xA613`, `0xA614`, `0xA615`, `0xA617`, `0xA618` (in this order) | Somfy objects; on an RS100 Solar io 13 of the 17 were read in full, `0xA601` (366 bytes), `0xA613` (431) and `0xA615` (341) have not been read yet, and `0xA606` was lost on the air |
| `30` | `0x0C` | `0x1001`, then `0x1002` | An entry of an Atlantic heat pump ([issue #244](https://github.com/laberning/home_io_control/issues/244)), read at one of the offsets a TaHoma reads: `0x0001`-`0x0004`, `0x0006`-`0x0008`, `0x0019`, `0x001D`, `0x001F`-`0x0021`, `0x0023`, `0x0025`, `0x0027`, `0x002A`, `0x002E`, `0x0041`, `0x0045`, `0x005C`, `0x0062`, `0x0073`, `0x0084`, `0x0088`, `0x0099`, `0x00BD`, `0x00CE`, `0x00F0`, `0x0104`, `0x0108`, `0x010A`, `0x011B`, `0x012B`, `0x013C`-`0x0143`, `0x0154`, `0x0171`-`0x0173`, `0x0175`, `0x0177`, `0x0178`, `0x0189`, `0x019B`, `0x019F`, `0x01A6`, `0x01BB`, `0x01CC`, `0x01DD`, `0x02D8`, `0x02DA`, `0x02DD` and `0x03C2`, the first zone's entries `0x00F1` and `0x018A`, and the second zone's `0x00F2` and `0x018B`; an offset is required. The open of `0x1001` is answered empty and only prepares the open of `0x1002`, which gives the entry. `0x0023` (heating energy), `0x0025` (hot-water energy), `0x018A` (zone temperature), `0x00F1` (heating target) and `0x0104` (hot-water target) are the [heat pump's readings](devices/atlantic-heat-pump.md), and so, experimentally, are `0x019B` (outdoor temperature) and `0x018B` and `0x00F2` (the second zone's temperature and target) |
| `31` | `0x0C` | `0x1001`, then `0x1002` | An entry of an Atlantic boiler ([issue #281](https://github.com/laberning/home_io_control/issues/281)), read at one of the offsets of its [readings](devices/atlantic-boiler.md): `0x0007` (zone count), `0x002F` (heating mode), `0x005C` (hot-water mode), `0x0063` (heating period), `0x0089` (comfort target), `0x009A` (eco target), `0x00F1` (heating target), `0x0101` and `0x0102` (hot-water comfort and eco targets), `0x0104` (hot-water target), `0x010A` (override target), `0x013D` (hot-water boost), `0x018A` (zone temperature), `0x01BC` (heating on or off), `0x01DD` (hot water on or off), `0x02DA` (error code) and `0x02DD` (override on or off). An offset is required. The opens are the heat pump's, so other offsets the boiler shares with the heat pump (up to 18 bytes) can be read at index `30` |
| `32` | `0x0C` | `0x1001`, then `0x1002` | A gas consumption counter of an Atlantic boiler ([issue #281](https://github.com/laberning/home_io_control/issues/281)), read at `0x0022` (total), `0x0024` (heating) or `0x0026` (hot water). An offset is required. Waits 2.5 s between the two opens so the appliance has time to prepare the counter |

A device that does not keep an object answers the open with status 3 and length 0, and nothing more
is sent; the probe reports "the device does not keep this object". Any other refusing status, such as 6
(busy), is reported as "device declined the open". The byte layouts of indexes `5` to `29` are not decoded; they are listed so their bytes can be
captured.

Each block costs a transmission with a long preamble on a band with a duty-cycle limit. Read a few
objects at a time rather than all of them at once.

## Reading registers

`register_00` and `register_01` ask a device for one register over the private register protocol. The
request is `0C 60 <family> <index>`: `60` is the read direction. Neither probe can send the write
direction (`61`) for any index, so they cannot change a setting on the device. They apply only to a
register-protocol heater (such as an Atlantic AGILIA IO radiator) and to a domestic hot water device
(node type `0x33`); for a cover, light, switch, lock or any other kind the action is refused before
anything is sent, and a sweep stops at that first refusal. See
[ADR 0063](adr/0063-a-read-only-register-probe.md).

`register_01` reads the family `0x01xx`, where climate support finds the setpoint, mode and
measurement registers of an AGILIA radiator; an Atlantic Adelis towel dryer answers it too
([issue #202](https://github.com/laberning/home_io_control/issues/202)). `register_00` reads the
family `0x00xx`, which an Atlantic Calypso Connecté water heater serves
([issue #198](https://github.com/laberning/home_io_control/issues/198)).

```yaml
action: esphome.<your_node>_probe_sweep
data:
  device_id: "ABC123"
  probe: register_01
  first_index: "0x00"
  last_index: "0x0F"
```

A device that serves the register answers with a `0x21` that repeats `0C 60 <family> <index>` and then
carries the value. The result prints those bytes after the header as `value: xx xx`, raw. A
register the device does not have can answer the same way, either with an empty value or with the value
of the register read before it. Two Adelis towel dryers repeated the clock of register `0x010F` for
`0x0110` (corpus `atlantic_adelis_probe_register_01_sweep` and
`atlantic_adelis_probe_register_01_sweep_drying`), and a Thermor Symphonik repeated whatever was read before for `0x0101` and
`0x0110` ([issue #263](https://github.com/laberning/home_io_control/issues/263)). So check a value you
want to rely on: read a register whose value you know first, such as `0x0102` (the highest setpoint, on a towel dryer), then the
one in question, a few times in turn. In a sweep, the register read before is the neighbour one index lower,
unless a background poll came in between. Do not rely on a value that only ever repeats the known one. No reply at all is a
lost exchange, not a missing register: on a weak link whole runs of registers went unanswered and
then answered with the board closer (issue #202), so retry those before you conclude anything. An
error answer means the device does not serve that register at this address.

**Domestic hot water devices.** The hub has no entity for node type `0x33`, so the device has to be
registered before it can be probed. Declare it as a switch with its real type; the switch does nothing:

```yaml
switch:
  - platform: home_io_control
    name: "Water heater probe handle"
    io_device_id: "ABC123"
    io_device_type: 0x33
```

Toggling this switch is refused and the hub sends it no status requests.

**Which address answers.** An AGILIA radiator answers register reads at the address one above the one
it pairs under ([ADR 0058](adr/0058-pairing-reads-the-heater-behind-an-atlantic-pairing-node-directly.md)). Which address a water heater answers at is not known. Probe the address it paired
under first; if every read is refused or unanswered, declare the next address up the same way and
probe that.

## Last Device Event

With `diagnostic_probes: true` the hub adds a diagnostic text sensor, **Last Device Event**. It shows
the most recent event report from a paired device, or frame from one that nothing else in this
component handles, in the form

```text
#3 t=5421 24635F 0x71 05 60 20 05 05 06 00 00 00 00
```

That is a running counter, the hub's uptime in seconds, the device, the command byte and the payload
in hex. The counter makes two identical reports two different states, which Home Assistant needs to
keep both in its history. The log carries the same frame at INFO level as `Device event from ...`;
a build without `diagnostic_probes: true` logs it at DEBUG only.

- A device event report is recorded whatever its destination. A report is a `0x71` whose event is
  not the position event `0x100A`, or a `0x70`. A `0x71` payload is a flags byte, a status byte, a
  two-byte event id, the length of the event data and the event data. The RS100 Solar io answered a
  subscription to the local sensor event with event `0x2005`; ordinary position updates carry `0x100A`.
- With probes on, any other frame from a paired device that nothing handles is recorded too, so a
  report with an unexpected command byte is not lost.
- A recorded frame never changes a device's position, state or battery; the entity only shows it
  (see [ADR 0060](adr/0060-a-state-changing-diagnostic-probe.md)). A `0x71` addressed to the hub is
  authenticated and acknowledged like every status update before it is recorded; any other recorded
  frame is never answered.
- A report that arrives while the hub waits for the reply to its own request is recorded, and the
  hub asks once more for the reply it was waiting for. That holds for heater and water heater
  register reads and writes too; writing the same register value twice changes nothing.

Paste the `Device event` log lines and the sensor's history into an issue; they are what lets the
reports be decoded.

## Reading a `private2` / `private2_short` reply

The reply command byte is `CMD_PRIVATE2_RESP` (**0x0D**), not `0x04`. The reply data is
`[status][main value, 2 bytes][bitmap 1][one 2-byte value per bit set in bitmap 1][bitmap 2]`:
`05 <main value> 00 00` in the short-form replies below. The probe result shows the decode next to
the raw hex, for example `result 0, state done, stored position 36.2 % (IO scale, 0 % = open)`. The probe shows the raw
value on the IO scale, not the scale of a cover entity.

- **Status byte.** It splits like the first byte of an error answer: bits 7 to 3 are the result
  code, bits 2 to 0 the execution state. `05` is code 0, state 5 (done); `6D` is code 13
  (`ALIAS_INCOHERENCE`), state 5. A VELUX window answers the same codes with state 0: `00` and
  `68` (`velux_window_probe_metadata_replies`). The decode names a non-zero code.
- **Main value.** A stored parameter on the same `0x0000`-`0xC800` scale as a position (`0xC800`
  is 100 %), not a live position reading. `D4 00` in its place (`POS_UNKNOWN`) carries no value;
  the awning answers it at the indices it holds nothing for, and the decode reads
  `no stored value`. It is not an echo of the request: the short-form request starts with `D8`.
- **Bitmaps.** The long form's `80` announces one value, functional parameter 1, shown as
  `FP1 = ...`. Only that case is captured, so a value for any other parameter is decoded on an
  unconfirmed layout. An answer that does not fit the layout, for example one with bytes after
  bitmap 2, shows as `stored position answer: unexpected payload`.

- **Short form, index 0 (`D8 00 00 00`), favourite position.** A Somfy Sunea awning answered
  `05 48 78 00 00` (about 36 %) while it stood at 0 %, so the value is not its current position.
  After the awning was moved to 25 % and that position was saved as My with the remote, the reply
  was `05 32 00 00 00` (`0x3200`, exactly 25 %). The Favorite Position button then drove the
  awning from 0 % to 25 %. After the awning was moved back to about 36 % and that position was
  saved as My again, the reply was `05 48 27 00 00`, the position it stood at. Captures:
  `somfy_awning_probe_private2_short_favorite_sx1262`,
  `somfy_awning_probe_private2_short_favorite_after_reprogram_sx1262` and
  `somfy_awning_probe_private2_short_favorite_restored_sx1262`. Five mains Somfy RS100 IO each
  answered a different position, and one read back `0x6614` after `0x6600` was written to it
  (`somfy_rs100_probe_private2_short_favorite_five_motors_sx1276`).
- **Short form, index 0, after a clear.** After the
  [`clear_favorite_position`](configuration/actions.md#clear_favorite_position) action the Sunea awning
  answered `05 D1 00 00 00`: it keeps the written value `D1 00`, where an index it holds nothing for
  answers `D4 00` (`somfy_awning_probe_private2_short_favorite_after_clear_sx1262`). The decode reads
  `favorite position cleared`. The Favorite Position button then moved nothing
  (`somfy_awning_exchange_favorite_cleared_at_10_percent_sx1262`). A written position read back as
  written: 40 % as `05 50 00 00 00` (`somfy_awning_probe_private2_short_favorite_after_set_sx1262`)
  and 36 % as `05 48 00 00 00` (`somfy_awning_exchange_restore_favorite_position_sx1262`).
- **Other indices.** On the same awning index 7 and index 9 answered `6D D4 00 00 00`: no stored
  value (`somfy_awning_probe_private2_short_index7_sx1262`,
  `somfy_awning_probe_private2_short_index9_sx1262`). A Somfy garage drive answered index 9 with
  `05 64 00 00 00` (50 %, the partial position its owner had set;
  `wisniowski_moto1000_probe_private2_partial_position`).
- **Long form (`D4 00 80 D8 <modifier> 00`).** The Sunea awning and the Izymo dimmer answered
  `6D D4 00 00 00` at modifier `0x00` and `0x03`, also after the My position was changed
  (`somfy_awning_probe_private2_favorite_after_reprogram_lr1121`). A real hub's `0x06` modifier
  draws a longer reply, for example `05 D4 00 80 C8 00 00` for `1F3807`, which decodes as no
  main value and functional parameter 1 = `0xC800`; the value looks position-shaped and matches the
  `status_ext` last-command tail. It is not battery or charge telemetry, and it does not vary over
  a day/night cycle (checked on 17 solar devices).
  `0x0C` is not a live-telemetry read.
- **Izymo dimmer.** Its short form at index 0 answered `05 70 00 00 00` (56 %), so a light replies
  with a value too (`somfy_izymo_dimmer_probe_private2_short_favorite_sx1262`). The dimmer's
  remote was not used, so it is not confirmed that this value is its stored favourite level.

The favourite-position reading, written and cleared, is confirmed on the Sunea only. Treat it as experimental on any
other device until a second device confirms it. The component does not read it by itself; the probe
reports the reply, and `set_favorite_position` logs what the motor acknowledged (see
[`set_favorite_position`](configuration/actions.md#set_favorite_position)).

## Widen carefully

The starting values above are the safest available for each probe — for `status_ext` and
`private2`/`private2_short` because a real hub sends exactly those bytes to real motors routinely;
for `private_fn` because those two function IDs have drawn harmless position replies on every
device tried. Widening beyond them is a separate, deliberate
decision, not something to do by default — and when you do, prefer the dimmer/light over a motor: a
wrong write-shaped result on a light is visible and trivially reversible, while a motor's stored
configuration is not.

`private_fn_sub`, `status_ext_fn6` and `status_ext_fn9` differ from `status_ext`/`private_fn` in
that only their *shape*, not their *function ID* or *sub-index*, is field-observed — so they are one
byte further from known-safe traffic than anything else in this table. The same "prefer the
dimmer/light over a motor" advice applies, with more reason.

## Expect a long block from `probe_sweep`

A full-range sweep can block the ESPHome loop (API, other components, OTA) for on the order of a
minute at default tuning, longer if a device never answers or if `exchange_start_response_wait_ms`
has been raised — up to 16 indices, each up to 3 retries at the configured response-wait time,
plus a spacing delay between indices. This is
accepted deliberately for this maintainer-triggered, explicitly-opted-in diagnostic rather than
restructured into scheduled steps — expect a warning about a long-blocking operation, and expect
other commands to this device to stall for the duration. `probe_device` (a
single index) does not have this problem; reach for `probe_sweep` only when you actually need the
range in one gesture.

## See also

- [Radio tuning](configuration/tuning.md) — the knobs to try before reaching for a probe
- [Diagnostic entities](diagnostic-entities.md) — what the hub reports about a device without probing it
- [Hub actions](configuration/actions.md) — the other hub-level actions
- [Supported devices](supported-devices.md) — where a probe result turns into a matrix row
