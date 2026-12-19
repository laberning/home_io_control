# Hub actions
<!-- doxygen-label: cfg_actions -->

Beyond the entities generated from your device YAML, Home IO Control
offers **hub-level actions**. These are one-off and advanced operations that would clutter the
entity UI if they were always-visible buttons, so most are only reachable from Developer Tools or
an automation — `scan_paired_devices` is the exception, with an optional one-tap button. Home
Assistant starts them through ESPHome's native API. An automation on the device itself starts the
same actions as `home_io_control.<action>`, with or without `api:`: see
[Calling an action from the device's own automations](#calling-an-action-from-the-devices-own-automations).

| Action | What it does | `verified` can be `true`? |
|---|---|---|
| [`rename_device`](#rename_device) | Renames a paired device and reads the name back to confirm the write. | Yes |
| [`identify_device`](#identify_device) | Makes a device physically identify itself (jog/flash) for its own default time so you can tell which physical motor a device ID belongs to. | No — no readback exists for a jog |
| [`identify_device_for`](#identify_device_for) ⚠️ *experimental* | Identifies for a number of seconds you choose, or stops a running identify with `0` (the stop is confirmed on a VELUX roof-window actuator). | No — no readback exists for a jog |
| [`force_open_device`](#force_open_device) ⚠️ *experimental* | Requests a fully-open move at elevated protocol priority. A VELUX window with a rain sensor is refused and nothing is sent: use `open_in_rain_device`. | Yes, when the device answers the command |
| [`open_in_rain_device`](#open_in_rain_device) | Opens a VELUX roof window with a rain sensor in any weather: fully when it is dry, to 50 % for 15 minutes when it rains. Takes `device_id` only. | Yes, when the window answers the move |
| [`set_position_automatic`](#set_position_automatic) | Moves a cover at automation priority, which a locked motor (behind a wired A/M switch on M, for example) refuses. | Yes, when the motor answers the move |
| [`scan_paired_devices`](#scan_paired_devices-roll-call) | Broadcasts a roll-call and reports every already-paired device that answers — no target `device_id`, no arguments at all. Also reachable as a one-tap button via `scan_paired_devices_button: true`. | No — nothing here is read back either |
| [`oneway_set_position`](#oneway_set_position) | Sends a numeric position as a configured 1W controller identity. Takes `controller_id` and `position`, not a `device_id` — 1W addresses a device class. | No — 1W has no reply at all |
| [`oneway_set_tilt`](#oneway_set_tilt) | Turns the slats of a one-way exterior venetian blind to a tilt, as a configured 1W controller identity. Takes `controller_id` and `tilt`. | No — 1W has no reply at all |
| [`oneway_set_position_and_tilt`](#oneway_set_position_and_tilt) | Sends a position and a slat tilt of a one-way exterior venetian blind in one frame, as a configured 1W controller identity. Takes `controller_id`, `position` and `tilt`. | No — 1W has no reply at all |
| [`oneway_set_sequence`](#oneway_set_sequence) | Sets the rolling number a 1W controller identity's next command carries, so a device that stopped reacting works again without a reflash. Takes `controller_id`, `sequence` and `allow_lower`. Sends nothing. | No — 1W has no reply at all |
| [`oneway_remove_controller`](#oneway_remove_controller) | Removes a configured 1W controller identity from the receivers that are in their programming mode. Takes `controller_id`. | No — 1W has no reply at all |
| [`heating_control`](#heating_control) ⚠️ *experimental* | Sends one heating/climate function (`CMD_WRITE_PRIVATE` 0x20) to a climate device. Takes `device_id`, `function`, `value`. | No — an acknowledged write is not a readback; `read_window_open` reports the sensor in the `message`, the `read_paired_devices` / `read_setpoint_block` reads are logged |
| [`pair_device`](#pair_device) | Pairs one device your YAML already declares, addressed by its ID, with no discovery broadcast. Takes `device_id`. | No — the `0x33` confirm is the device's own, and nothing reads a key back out of a device |
| [`pull_key`](#pull_key) | Asks a controller you name by its node ID for its system key and proves it, with no discovery broadcast. Takes `controller_id`. | Yes, for a key the controller or the devices under it proved |
| [`set_favorite_position`](#set_favorite_position) | Stores a position as a cover's favorite position, which its Favorite Position button recalls. Takes `device_id` and `position`. | Yes, when the device acknowledges the write; it acknowledges the position it was given rather than the one it stored |
| [`clear_favorite_position`](#clear_favorite_position) ⚠️ *experimental* | Clears a cover's favorite position, so that its Favorite Position button moves nothing. Takes `device_id`. | Yes, when the device acknowledges the write; it acknowledges the value it was given, and only a `private2_short` read shows what it holds |
| [`set_away_from_until`](#set_away_from_until) ⚠️ *experimental* | Programs an absence of an electric storage water heater that starts and ends by itself at the dates you give. Takes `device_id`, `from` and `until`. | No — the heater acknowledges the writes; its away mode and the optional date sensors show what it holds |

The actions [`probe_device`](#probe_device) and [`probe_sweep`](#probe_sweep) exist behind a
separate opt-in (`diagnostic_probes: true`) for sending opcodes this project hasn't fully decoded
yet — see [Diagnostic probes](../diagnostic-probes.md).

## Enabling and triggering actions

Home Assistant starts the actions through the native API, so it needs a normal `api:` block. Home IO Control enables the extra native-API feature flags this needs internally, so no `custom_services:` or `homeassistant_services:` is needed:

```yaml
api:
  encryption:
    key: !secret api_key
```

A hub without `api:` builds and runs. Home Assistant has no connection to it then, so it offers no
Home Assistant action and sends no `esphome.home_io_control_action_result` event. The hub logs
once at start that they are not available, and every result is still written to the device log.
The actions and the results stay available to the device's own automations, which is how a system
other than Home Assistant uses them: see
[Calling an action from the device's own automations](#calling-an-action-from-the-devices-own-automations)
and [Using the hub over MQTT](../mqtt.md).

Each action becomes a node-scoped ESPHome action named `esphome.<node_name>_<action_name>`. `<node_name>` comes from `esphome.name` (not `friendly_name`), which Home Assistant normalizes to snake_case — e.g. the sample V2 config uses `name: hioc-heltec-v2`, so `rename_device` becomes `esphome.hioc_heltec_v2_rename_device`.

**From Home Assistant Developer Tools → Actions**, use the direct action block (no `alias:`/`sequence:`):

```yaml
action: esphome.hioc_heltec_v2_identify_device
data:
  device_id: "FEEB1E"
```

**From an automation or script**, wrap the same block in a normal step:

```yaml
alias: Identify the Patio Awning
sequence:
  - action: esphome.hioc_heltec_v2_identify_device
    data:
      device_id: "FEEB1E"
```

Every action except `scan_paired_devices`, `pull_key` and the `oneway_` actions takes `device_id`: the 6-hex-character IO-Homecontrol device ID — the same value you set as `io_device_id` in the entity's YAML, and the same ID the pairing log prints. This is the protocol-level device ID, **not** the Home Assistant entity ID. `scan_paired_devices` takes no `data:` at all — it isn't aimed at one device. The `oneway_` actions take `controller_id`, the `id` of a 1W controller identity, because 1W addresses a device class and no single device. `pull_key` takes `controller_id` too, the node ID of the controller it asks.

## Calling an action from the device's own automations

Every action is also an ESPHome automation action named `home_io_control.<action>`, so a
`then:` block of any ESPHome automation (an MQTT message, a button, a sensor, a timer) can start it. It takes
the arguments of the Home Assistant action of the same name, under the same names, and runs the same
checks; the result is the same and reaches the log, the Home Assistant event and `on_action_result:`
alike. It works with and without `api:`.

```yaml
mqtt:
  on_message:
    - topic: home/awning/identify
      then:
        - home_io_control.identify_device:
            device_id: "FEEB1E"
```

Every argument is a string, as in Home Assistant: `position: 40` is passed as the text `40`, and an
argument that is a number or `true` or `false` needs no quotes. An argument accepts a fixed value or
a lambda that returns a `std::string`, so it can come from the automation's own variables:

```yaml
mqtt:
  on_json_message:
    - topic: home/awning/rename
      then:
        - home_io_control.rename_device:
            device_id: "FEEB1E"
            new_name: !lambda 'return x["name"].as<std::string>();'
```

A misspelled or missing argument is rejected when the configuration is validated, and so is an
argument the action does not have. `id:` names the hub and is needed only with more than one.

The probe actions are available in YAML whether or not `diagnostic_probes: true` is set. Without
it they fail when they run, with a result that names the option, and send nothing. Home Assistant is
offered them only with the option.

The example file [`config/examples/mqtt-actions.yaml`](https://github.com/laberning/home_io_control/blob/main/config/examples/mqtt-actions.yaml)
connects every action to an MQTT topic; [Using the hub over MQTT](../mqtt.md) shows how to include it.

### Reacting to a result

`on_action_result:` on the `home_io_control:` block runs once for every action result, whoever
started the action (Home Assistant, an automation, a button), with or without `api:` and whether or
not a Home Assistant client is connected. It gives the automation these variables:

| Variable | Type | Meaning |
|---|---|---|
| `data` | map of text | Every field of the [result event](#result-events), under the same names |
| `action` | text | The action name, e.g. `rename_device` |
| `device_id` | text | The `device_id` field of the event |
| `success` | boolean | Whether the action succeeded |

```yaml
home_io_control:
  # radio, node_id and system_key as usual
  on_action_result:
    - logger.log:
        format: "%s: %s"
        args: ['action.c_str()', 'data["message"].c_str()']
    - if:
        condition:
          lambda: 'return !success;'
        then:
          - logger.log: "An action failed"
```

New fields of the event appear in `data` without any change to the variables.

The two firmware-update buttons report their result here too, as an action result, though neither is an action you can
call: `update_coprocessor_firmware` for the [co-processor update](../coprocessor-firmware-update.md#updating) and
`update_lr1121_firmware` for the [LR1121 update](../lr1121-firmware.md). `success` says whether it worked and `message`
says in a sentence what happened. The hub restarts right after an LR1121 update, so that event is sent just before the
restart.

### Starting an action from a trigger

`on_action_result:` and `on_sender_event:` can start an action, for example to identify a device
once it is paired. An action started from `on_action_result:` has a result of its own, which runs
`on_action_result:` again, so test `action` first; an automation that starts an action for every
result never stops:

```yaml
home_io_control:
  on_action_result:
    - if:
        condition:
          lambda: 'return action == "pair_device" && success;'
        then:
          - home_io_control.identify_device:
              device_id: !lambda 'return device_id;'
```

An action runs to its end before the automation goes on, and the hub does nothing else meanwhile:
a roll-call or a pairing takes several seconds. The hub runs one radio exchange at a time, so an
action started while one is under way is refused with the message `a radio exchange was already in
progress; try again once it finishes` and sends nothing. Only an automation that runs during an
exchange can start an action then: a `logger:` `on_message:` trigger, or an automation on a sensor
value that another action publishes while it runs.

## Result events

Every call fires exactly one result. Most actions run at once and fire it when they are done. Five of them only queue
their command for the device: [`force_open_device`](#force_open_device), [`open_in_rain_device`](#open_in_rain_device),
[`set_position_automatic`](#set_position_automatic), [`set_favorite_position`](#set_favorite_position) and
[`clear_favorite_position`](#clear_favorite_position). Their result fires once the queued command has been sent and the
device has answered, usually a second or two after the call, later when other commands are ahead of it. A call that
queues nothing (an unknown device, a device that cannot take the command, a position out of range) fires its result at
once. A queued command's result says what the device did:

| Outcome | `success` | `verified` | `message` ends with |
|---|---|---|---|
| The device took the command | `true` | `true` | `the device took the command` |
| The device received the command and never closed the exchange | `true` | `false` | `the device received the command but never closed the exchange; see the cover state` |
| The device answered and kept to a limit of its own, such as a window under rain protection | `false` | `false` | `the device kept to its limit and did not do what the command asked` and the result code of its reply, which is also in `result_code` (`48`) and `result_code_name` (`PARAMETER_LIMITATION_ADJUSTMENT`) |
| The device refused the command | `false` | `false` | `the device refused the command` and its result code, which is also in `result_code` and `result_code_name` |
| The device did not answer | `false` | `false` | `no answer from the device` |
| The hub sent nothing, because the device is unknown, the hub is not set up or the device cannot take the command | `false` | `false` | `not sent; …` |

The second row applies to a move only. The third row applies to `force_open_device`, `open_in_rain_device` and
`set_position_automatic`: the device answers with result code 9 in a normal reply, which is no refusal, and the result
carries that code under the number a refusal would use for it. A favorite position write that the device challenges
and never closes, and the first command of an `open_in_rain_device` override that the window challenges and never
closes, end as `no answer from the device`: the write needs the device's reply, and no move follows a first command that
was not closed.

`open_in_rain_device` says in its message which way it went:

- `the window took the normal open`: it opens fully.
- `the window kept to its rain limit on the normal open, so the rain override opened it to 50 % for 15 minutes`. When an
  earlier call's override was still running, the message starts with `the hub's rain override was still running`.
- A window that received the last command and never closed the exchange gets a message that names this command, the
  normal open or the move to 50 %, and ends with `see the cover state`.
- A failure keeps the text of the table and adds `; no rain override was sent` when the normal open failed, or
  `; the rain override was sent` when one of the override's two commands did.

A reboot loses a result that was still to come: nothing a queued command waits for survives it. `verified` here means
the device acknowledged the command, not that the cover has reached its position.

Every action fires the same Home Assistant event, `esphome.home_io_control_action_result`, so one automation trigger can react to any of them:

| Field | When present | Meaning |
|---|---|---|
| `action` | always | Action name, e.g. `rename_device`. |
| `device_id` | always | Target device ID — **empty** for `scan_paired_devices`, which has no single target. For the two `oneway_` actions it holds the `controller_id` you sent. |
| `success` | always | Whether the action succeeded. For `scan_paired_devices`, `true` whenever the broadcast went out — a scan that heard nothing back is a successful scan, not a failure. |
| `verified` | always | Whether a follow-up readback confirmed the result — see the table above for which actions can ever set this `true`. |
| `message` | always | Human-readable outcome summary. For `scan_paired_devices` this is the full multi-line report, not a one-line summary. |
| `requested_name`, `applied_name` | `rename_device` only | Requested vs. verified device name. |
| `result_code`, `result_code_name` | `rename_device`, `identify_device`, `identify_device_for`, `probe_device`, `heating_control`, `force_open_device`, `open_in_rain_device`, `set_position_automatic`, `set_favorite_position` and `clear_favorite_position`, when the device replies `CMD_ERROR_RESP`; `force_open_device`, `open_in_rain_device` and `set_position_automatic` also when the device kept to a limit of its own | Decoded protocol result code. |
| `probe`, `index` | `probe_device` and `probe_sweep` only | Probe name and the requested index (or swept range). |
| `response_cmd`, `response_cmd_name`, `response_hex` | `probe_device` only — a sweep's per-index replies are in `message` | The reply's command byte, decoded command name, and full raw wire hex. |

## `rename_device`

Fields: `device_id` (required), `new_name` (required — UTF-8, ASCII whitespace trimmed, must fit the protocol's 15-character Latin-1 write limit).

Sends the authenticated `SET_NAME` write, then immediately sends `GET_NAME` to read it back — `verified` is `true` only if the readback matches the requested name exactly. An explicit device refusal (`CMD_ERROR_RESP`) surfaces its decoded result code in both the logs and the event.

```yaml
action: esphome.hioc_heltec_v2_rename_device
data:
  device_id: "FEEB1E"
  new_name: "Patio Awning"
```

## `identify_device`

Fields: `device_id` (required).

Sends the authenticated `CMD_IDENTIFY` command and asks the device to identify for the time its maker chose, so the jog or flash ends on its own. No device-type gating beyond "is it registered" — identify exists specifically to help you work out what an unknown or unrecognized device physically is. A `CMD_ERROR_RESP` reply still counts as **success**: some devices answer that way to an identify request and jog anyway (confirmed on real hardware — the awning jogged every time despite the error reply).

> [!NOTE]
> A VELUX roof-window actuator (type 4, subtype 1) confirms the device's own time: it jogs, returns to its start position by itself and reports done about 26 seconds after the request. The reporter ran this once, with their own controller rather than this component ([issue #241](https://github.com/laberning/home_io_control/issues/241)). Other devices, Somfy ones included, are not yet confirmed. If a device keeps going, use `identify_device_for` with `seconds: 0` to stop it, and report the device in an issue.

```yaml
action: esphome.hioc_heltec_v2_identify_device
data:
  device_id: "FEEB1E"
```

## `identify_device_for`

Fields: `device_id` (required), `seconds` (required).

> [!NOTE]
> `seconds: 0` is confirmed on a VELUX roof-window actuator (type 4, subtype 1): a window that was still jogging
> finished its return movement and reported done about 5 seconds after the stop. The reporter ran this once, with
> their own controller rather than this component ([issue #241](https://github.com/laberning/home_io_control/issues/241)).
> The stop on other devices, Somfy ones included, and explicit durations of 1 to 253 seconds are experimental; the
> durations follow the public VELUX KLF 200 interface description. A report of what your device does is worth an issue.

Identifies like `identify_device`, but for `seconds` seconds: a whole number from 1 to 253. With `seconds: 0` it stops an identify that is still running. Home Assistant requires every field, so `seconds` is not optional; use `identify_device` for the device's own default time. Any other value (a negative number, a decimal, text, 254 or more) is refused before anything is sent, and the result message names the range.

```yaml
action: esphome.hioc_heltec_v2_identify_device_for
data:
  device_id: "FEEB1E"
  seconds: "5"
```

Stop a running identify:

```yaml
action: esphome.hioc_heltec_v2_identify_device_for
data:
  device_id: "FEEB1E"
  seconds: "0"
```

## `force_open_device`

Fields: `device_id` (required).

> [!NOTE]
> This action is experimental. It moves a device that nothing locks, but it does not get past the
> rain protection of a VELUX window: an INTEGRA CVP 060090 flat roof window with rain sensor
> authenticated six tries in rain and answered each with result code 9 (parameter limitation
> adjustment), so it answered, kept to its rain limit and stayed closed
> ([issue #272](https://github.com/laberning/home_io_control/issues/272)). Whether the action
> overrides a wind lock, or a lock of another make, is not confirmed. If you can test that safely,
> the result is worth an issue. A VELUX roof window with a rain sensor (`io_subtype: 1`) is refused by this action and
> nothing is sent; its action is [`open_in_rain_device`](#open_in_rain_device), which opens it in any weather.

Queued through the same dispatch path as the cover entity and its buttons (capability gating, poll tracking, settle handling, backoff) rather than sent directly, so a non-cover device is rejected the same way any other cover command would be. The result event arrives when the device has answered the command (see [Result events](#result-events)): `success` and `verified` say it took the command, and a refusal carries the device's result code. A window under rain protection that the hub does not know to have a rain sensor (no `io_subtype: 1` on its cover) answers with result code 9 and stays closed: the result then has `success: false`, `result_code: "48"` and `result_code_name: PARAMETER_LIMITATION_ADJUSTMENT`, and its message says the device kept to its limit. The actual movement shows up later through the device's normal cover-state/polling pipeline, the same as any other cover command.

```yaml
action: esphome.hioc_heltec_v2_force_open_device
data:
  device_id: "FEEB1E"
```

## `open_in_rain_device`

Fields: `device_id` (required).

Opens a VELUX roof window with an integrated rain sensor in any weather, so an automation needs no look at the rain
sensor. The hub first sends the normal open. A window that takes it opens fully and nothing more is sent. A window that
answers it with result code 9 (it kept to its rain limit) gets the two commands that its own remote sends after you
confirm the remote's rain warning: the first asks the window to allow an opening for 900 seconds (15 minutes), and only
when the window has acknowledged it, the second moves the window to 50 %. When the time ends, the window's own rain
protection takes over again and closes it. Any other refusal, no answer, or an exchange the window never closed ends
the action: no override is sent and the log names what happened.

While an override that the hub started still runs, the window reads like dry weather and could take a full open in rain.
A second call in that time therefore skips the normal open and sends the override's two commands at once. The hub does
not remember its override over a restart.

Calling the action is your consent to open in rain, and the normal open stays refused: schedules, scenes and the
cover's own buttons still do not open the window in rain. Both ways are confirmed on one window
([issue #272](https://github.com/laberning/home_io_control/issues/272)): dry, it took the normal open and opened fully;
in rain, it answered with result code 9 and took the override. In rain the action costs one more exchange.

The action takes no duration and no position: the override's values are the remote's, because they are the only ones
seen to work. While the override runs, the window's opening limit reads 0 %, like dry weather. A [rain sensor](../devices/velux-integra.md#rain-protection)
that showed rain when the action was accepted therefore stays on until the window reports closed and stopped or the
override time (15 minutes plus 30 seconds) has passed; see
[Polling for rain](cover.md#polling-for-rain). In dry weather the action does not turn the sensor on.

The hub knows a window has a rain sensor from its cover's `io_subtype: 1` (node type `window_opener`, subtype 1, as
[Scan Paired Devices](#scan_paired_devices-roll-call) reports it). Set it on the window's cover, or the action refuses
the window. A device that is not a window with a rain sensor is refused and nothing is sent; the other way round,
[`force_open_device`](#force_open_device) refuses such a window and names this action.

The two commands are the bytes a VELUX KLR 200 remote sent to an INTEGRA CVP 060090 flat roof window with rain
sensor, captured twice (corpus `velux_klr200_exchange_rain_override_execute_pair`). The same window took them from the
hub in rain, acknowledged both, opened to 50 % and closed again by itself after about 15 minutes; the hub's commands and
the window's replies are corpus capture `velux_window_exchange_rain_override_by_hub`
([issue #272](https://github.com/laberning/home_io_control/issues/272)).

The result event arrives when the action has ended: the normal open was taken or failed, or the override's second
command was answered or its first failed (see [Result events](#result-events)), and it says which way it went. A
window that keeps its rain lock after the override's first command answers with a refusal, and the result carries its
result code. If the window challenged the override's first command and never closed the exchange, it counts as not
answering, since no move is sent after it. The movement shows up through the cover's normal status reads.

```yaml
action: esphome.hioc_heltec_v2_open_in_rain_device
data:
  device_id: "9592D3"
```

## `set_position_automatic`

Fields: `device_id` (required), `position` (required, a whole number from `0` = closed to `100` = open, as
`cover.set_cover_position` counts it).

The move an automation sends. It goes out at automation priority (ACEI level 7, byte `0xE7`); the cover entity's moves
keep the normal level 3. A Somfy motor behind a wired Smoove Uno io refuses a level-7 command with `PRIORITY_LOCKED`
(`FE 38`) while the switch is on M and takes it on A. One behind a wireless Smoove 1 A/M io refuses it on M too. So a
sun or time automation that uses this action leaves a cover alone while someone has it on manual, and a move from the
dashboard keeps the normal priority. A wind or rain sensor, or another controller that locks the cover at a higher
priority, can draw the same refusal.

The level-7 command in the capture is a STOP; a position differs from the hub's normal move in the priority byte only.
The position move is confirmed on hardware, taken on A and refused on M (pull request #268).

A refusal shows on the cover's Active Issue sensor as `PRIORITY_LOCKED` until the cover next answers a status read or
takes a command, and turns its [Automation Locked sensor](cover.md#automation-lock) on. A `set_position_automatic` move
the motor takes with a reply turns the sensor off, and one it challenges but never answers leaves it as it was. A cover
with no lock takes the action like any other move. A cover that only opens and closes accepts `0` and `100`; another
position is not sent. The result event arrives when the motor has answered the move: a motor that is locked against
automations answers with the refusal, and the result carries its result code (see [Result events](#result-events)).

```yaml
action: esphome.hioc_heltec_v2_set_position_automatic
data:
  device_id: "7A38D1"
  position: "0"
```

## `set_favorite_position`

Fields: `device_id` (required), `position` (required, a whole number from `0` = closed to `100` = open, as
`cover.set_cover_position` counts it).

Stores `position` as the cover's favorite position, the "My" position of a Somfy motor. Its
**Favorite Position** button, the `FAVORITE` command and the motor's own remote all recall it.
Confirmed on mains Somfy RS100 IO motors and on a Somfy Sunea io awning (a write of 40 % read back as 40 %,
`tests/corpus/captures/exchange/somfy_awning_exchange_set_favorite_position_sx1262.yaml`); every other cover whose kind
has a Favorite Position button is untested. A device whose kind has no favorite position is refused before anything is
sent.

The write replaces the stored position without reading the old one back. The motor's answer to
the write is logged at INFO with the position it acknowledged, on the scale `position` takes: a
`position` of `49` logs
`favorite position acknowledged, result 0, state done, stored position 49.0 %`. A result code
other than 0 is logged as a warning with its name. The write
still counts as delivered either way, and the position in the answer is the one the request carried,
so it does not say what the motor kept. Only the `private2_short` probe reports what a motor currently
holds, with `diagnostic_probes: true` (see [Diagnostic probes](../diagnostic-probes.md)).

A whole percent is coarser than the position a device stores, and a device may round what it is
given. On a mains RS100 IO a request for 49 % open read back as 48.96 % open. A favorite set from a
remote can sit between whole percents: a Somfy Sunea awning held 36.2 % on the IO scale.

Queued through the same dispatch path as the cover entity and its buttons. The result event arrives when the device has
answered the write (see [Result events](#result-events)). The device acknowledges the position it was given, so only a
read-back reports the stored value.

```yaml
action: esphome.hioc_heltec_v2_set_favorite_position
data:
  device_id: "FEEB1E"
  position: "40"
```

## `clear_favorite_position`

⚠️ *Experimental: confirmed on a Somfy Sunea io awning, untested on every other device.*

Fields: `device_id` (required).

Clears the cover's favorite position, the "My" position of a Somfy motor. Its **Favorite Position**
button then moves nothing, also while the cover stands somewhere else. A Sunea awning that held 40 %
acknowledged the clear and kept the value it was given: a `private2_short` read answered `05 D1 00 00 00`,
where an index the awning holds nothing for answers `D4 00`. The button's command was taken and the awning stayed put,
retracted and at 10 % (`tests/corpus/captures/exchange/somfy_awning_exchange_clear_favorite_position_sx1262.yaml`,
`tests/corpus/captures/probe/somfy_awning_probe_private2_short_favorite_after_clear_sx1262.yaml`,
`tests/corpus/captures/exchange/somfy_awning_exchange_favorite_cleared_at_10_percent_sx1262.yaml`). A device whose kind
has no favorite position is refused before anything is sent.

The motor's answer is logged at INFO as `favorite position acknowledged, result 0, state done, favorite position
cleared`. The result event arrives when the device has answered the write (see [Result events](#result-events)), and the
answer repeats the value of the request, so only a `private2_short` read shows what the motor holds, with `diagnostic_probes: true` (see
[Diagnostic probes](../diagnostic-probes.md)).

To set a favorite again, call [`set_favorite_position`](#set_favorite_position) with a position. On the Sunea a write of
36 % after a clear read back as 36 %, and the button then moved the awning to it
(`tests/corpus/captures/exchange/somfy_awning_exchange_restore_favorite_position_sx1262.yaml`,
`tests/corpus/captures/exchange/somfy_awning_exchange_favorite_restored_moves_to_36_percent_sx1262.yaml`).

```yaml
action: esphome.hioc_heltec_v2_clear_favorite_position
data:
  device_id: "30E1F2"
```

## `scan_paired_devices` roll-call

Takes no arguments. Broadcasts a roll-call and reports every device that already holds the hub's key
and answers. The report is the `message` of the result and the device log. Also reachable as a
one-tap button with `scan_paired_devices_button: true`. See [Scan Paired Devices](../scan-paired-devices.md).

```yaml
action: esphome.hioc_heltec_v2_scan_paired_devices
```

## `oneway_set_position`

Fields: `controller_id` (required), `position` (required — a whole number from `0`, fully open, to `100`, fully closed, passed as a string).
This is the 1W scale of [Numeric positions](oneway-transmit.md#numeric-positions), the reverse of
[`set_position_automatic`](#set_position_automatic), which counts like a Home Assistant cover.

Sends the position as the 1W controller identity `controller_id`, with the same four-copy burst as a generated button ([Sending 1W commands](oneway-transmit.md#numeric-positions)). An identity of an inverted device kind mirrors the value on the wire, and the "Last 1W Command" sensor still names what you asked for. The devices the identity lists under [`drives:`](oneway-transmit.md#following-a-device-the-identity-drives) show the position at once and are read afterwards. A `controller_id` that no identity carries, or a `position` that is not a whole number from 0 to 100, is refused before anything is sent, and the result message says which.

```yaml
action: esphome.hioc_heltec_v2_oneway_set_position
data:
  controller_id: velux_windows
  position: "40"
```

The result event reports only that the command was **queued** and never `verified`, because nothing downstream can show that a device moved:

```yaml
action: oneway_set_position
device_id: velux_windows
success: true
verified: false
message: 1W position command queued
```

## `oneway_set_tilt`

Only an exterior venetian blind takes it. Confirmed by one owner on three blinds ([pull request #306](https://github.com/laberning/home_io_control/pull/306)).

Fields: `controller_id` (required), `tilt` (required — a whole number from `0`, slats closed, to `100`, slats open, passed as a string).

Sends the tilt as the 1W controller identity `controller_id`: one frame with the command "current position" and the tilt, in the four-copy burst of a generated button ([Sending 1W commands](oneway-transmit.md#tilting-the-slats)). A blind that is running stops to turn its slats. The tilt is an angle, so an inverted identity does not mirror it. A `controller_id` that no identity carries, an identity whose device kind takes no one-way tilt (only [`exterior_venetian_blind`](../device-types.md#named-device-types) does) and a `tilt` that is not a whole number from 0 to 100 are refused before anything is sent, and the result message says which.

```yaml
action: esphome.hioc_heltec_v2_oneway_set_tilt
data:
  controller_id: venetian_blind
  tilt: "60"
```

The result event reports only that the command was **queued** and never `verified`:

```yaml
action: oneway_set_tilt
device_id: venetian_blind
success: true
verified: false
message: 1W tilt command queued
```

## `oneway_set_position_and_tilt`

Only an exterior venetian blind takes it. Confirmed by one owner on three blinds, which travel first and then set their slats ([pull request #306](https://github.com/laberning/home_io_control/pull/306)).

Fields: `controller_id` (required), `position` (required — a whole number from `0`, fully open, to `100`, fully closed, passed as a string) and `tilt` (required — a whole number from `0`, slats closed, to `100`, slats open, passed as a string).

Sends the position and the tilt as the 1W controller identity `controller_id` in one frame: the blind travels to the position and then sets its slats ([Sending 1W commands](oneway-transmit.md#position-and-tilt-in-one-command)). Two single commands do not do this: a tilt sent after a position stops the travel, and a tilt sent before it is lost, because travelling turns the slats. The frame goes out at any position, `0` and `100` included. An inverted identity mirrors the position and never the tilt. A `controller_id` that no identity carries, an identity whose device kind takes no one-way tilt, a `position` that is not a whole number from 0 to 100 and a `tilt` that is not a whole number from 0 to 100 are refused before anything is sent, and the result message says which.

```yaml
action: esphome.hioc_heltec_v2_oneway_set_position_and_tilt
data:
  controller_id: venetian_blind
  position: "40"
  tilt: "60"
```

The result event reports only that the command was **queued** and never `verified`:

```yaml
action: oneway_set_position_and_tilt
device_id: venetian_blind
success: true
verified: false
message: 1W position and tilt command queued
```

## `oneway_set_sequence`

Fields: `controller_id`, `sequence` (a whole number from `0` to `65535`, passed as a string) and `allow_lower` (`"true"` or `"false"`; an empty value counts as `"false"`). Home Assistant requires every field, so pass `allow_lower: "false"` for an ordinary step forward.

Sets the number the next command of the 1W controller identity `controller_id` carries, and stores it in flash before the action reports success, so it survives a reboot. Use it when a device ignores every command from the identity because the identity's counter fell behind the number the device remembers, for example after a board replacement or a flash erase. Read the number the hub sent last in the "Last 1W Command" sensor and set a higher one. After a board replacement the sensor shows the new board's numbers: take the last number the old board sent from the sensor's history in Home Assistant, or pick a generously higher number when that history is gone. A Somfy Izymo obeys any higher number ([ADR 0120](../adr/0120-a-one-way-counter-that-wraps-is-lost-to-a-somfy-receiver.md)), so one larger step is enough there.

The action sends nothing. Press the identity's own button afterwards: that command is the test.

A `sequence` that is not above the identity's current number is refused, and the result message names the current number. A device that is in step ignores a lower number, so moving backwards would stop it from reacting until the counter passes its old number again. Set `allow_lower: "true"` only when you mean it, for example to undo a step that went too far. A lower number lasts across a reboot only while it is not below the identity's `initial_sequence:`: otherwise the next boot jumps forward to `initial_sequence:` again ([ADR 0114](../adr/0114-a-one-way-counter-resumes-from-its-persisted-value-across-the-wrap.md)), and the result message says so. Lower `initial_sequence:` in the YAML as well in that case. A `controller_id` that no identity carries, a `sequence` that is not a whole number from 0 to 65535 and an `allow_lower` other than `"true"` or `"false"` (in any letter case) are refused with a reason.

```yaml
action: esphome.hioc_heltec_v2_oneway_set_sequence
data:
  controller_id: velux_windows
  sequence: "4000"
  allow_lower: "false"
```

The result event names the old and the new number and how many commands are left before the counter wraps. A wrapped identity is lost on a Somfy receiver, which ignores every step across 65535 to 0, so a low count is the sign to give the identity a new address and enroll it again ([1W commands do nothing](../troubleshooting.md#1w-commands-do-nothing), step 4):

```yaml
action: oneway_set_sequence
device_id: velux_windows
success: true
verified: false
message: next sequence changed from 1237 to 4000; 61536 commands left before the counter wraps (a wrapped identity is lost on a Somfy receiver)
```

## `oneway_remove_controller`

Fields: `controller_id` (required).

Sends one `0x39` remove-controller burst as the 1W controller identity `controller_id`, nothing else. It carries only that identity's own address, so it cannot remove another controller's registration. A receiver acts on it only while its own programming mode is open; see [Un-enrolling without re-enrolling](oneway-transmit.md#un-enrolling-without-re-enrolling) for the steps.

```yaml
action: esphome.hioc_heltec_v2_oneway_remove_controller
data:
  controller_id: velux_windows
```

The result event reports that the burst was **queued**, never that a device forgot the identity:

```yaml
action: oneway_remove_controller
device_id: velux_windows
success: true
verified: false
message: 1W remove-controller (0x39) queued
```

## `set_away_from_until`

⚠️ *Experimental: confirmed on one Thermor Malicio, untested on every other heater.*

Fields: `device_id` (required), `from` (required, the start of the absence, or an empty string for now), `until`
(required, the end). Dates are `YYYY-MM-DD HH:MM` or `YYYY-MM-DD HH:MM:SS` in the local time of the house; a `T` may
stand for the space.

Programs an absence of an electric storage water heater between two dates. The hub first ends an absence that
already runs, because the heater ignores a new one during it. Then it writes what the vendor's bridge writes for an
absence with dates: the start and the end to two date registers of the heater, then its away flag. The heater keeps the
dates and heats again at the end with no further frame from anyone, so it comes out of the absence on time even if the
hub, Home Assistant or the network is down by then.

With a start in the future the heater heats until then, even when it was in absence before, and the card shows away only
from the start to the end. To end the absence early, or to cancel it before it starts, turn away mode off.
While the card already shows it off, call the action that sets it:

```yaml
action: water_heater.set_away_mode
target:
  entity_id: water_heater.hot_water
data:
  away_mode: false
```

Do not turn away mode on while an absence is programmed: that replaces it with one that has no end.

The heater runs the absence on its own clock. Without the vendor's bridge, set `sync_clock: true` on the
[water heater](water-heater.md) so that this clock is right. The dates are local time as the clock shows it, so when
summer time starts or ends during the absence, the end follows the changed clock once the heater's clock has been set.

An empty `from` starts the absence now, from the hub's time, which needs a time source (`time_id:` on
`home_io_control:`, see the [configuration reference](index.md)); a given `from` needs none. The end must be after the
start, and after the hub's time when the hub has one. Otherwise, or with a date in another shape, nothing is sent and
the result says why. Only a water heater declared with `io_model: electric_water_heater` takes it. The writes go
out one after the other, each acknowledged before the next; if one is not acknowledged, the ones after it are not sent.
At the end the hub reads the away flag, and the action fails when the heater does not hold the absence.

When the action fails because a write was not acknowledged, the message names the write:

- The end of the absence before it: that absence probably still runs or stays programmed.
- A later one: the earlier absence has ended and no new one runs, so the heater heats, unless only the acknowledgement of
  the last write was lost.

Run the action again, or turn away mode off. The `absence_start` and `absence_end` sensors of the
[water heater](water-heater.md) show the dates of the absence the heater holds.

The frames are the bytes a vendor bridge sent to a Thermor Malicio when an absence was set from the vendor's cloud; see
[An absence with an end date](../devices/sauter-guelma.md#an-absence-with-an-end-date).

```yaml
action: esphome.hioc_heltec_v3_set_away_from_until
data:
  device_id: "A1B2C3"
  from: "2026-12-13 07:30"
  until: "2026-12-13 15:00"
```

## `heating_control`

Fields: `device_id`, `function` and `value` (all required). Experimental.

Sends one heating function to a climate device; `value` is ignored by the functions that read. Use
it for what the climate card does not offer.

```yaml
action: esphome.hioc_heltec_v2_heating_control
data:
  device_id: "FEEB1E"
  function: set_comfort_setpoint
  value: "20.5"
```

It reaches heaters that use the private register protocol
(`io_subtype: 1`); a plain heater is commanded through the `climate:` entity only. Each function
writes what it is told, whatever the heater runs. A function for a part only some heaters have is
refused on a kind of heater without that part, and nothing is sent: the durations exist on
`io_model: towel_dryer` only, and presence, open-window detection and
the window sensor on every other heater with a setpoint, not on a towel dryer. These are the kinds
that accept the matching YAML keys. A bare `set_comfort_setpoint` takes effect without a prior mode
write (confirmed on an AGILIA IO). `verified` is always `false`: an
acknowledged write means the heater took the frame, and the climate entity reads the register back to
show the result.

A function is named after the register it runs: `set_` plus the register's name for a register the
action writes, `read_` plus the name for one it reads. The name is also the register's label in the
device log.

| `function` | `value` | Effect |
|---|---|---|
| `read_paired_devices` | *(ignored)* | Reads the paired-device list (register `0x012C`); the ACK payload is logged at DEBUG. |
| `set_comfort_setpoint` | float °C, `7.0`–`28.0` | Setpoint (the comfort temperature, register `0x0103`), written whatever the heater runs. |
| `set_derogated_setpoint` | float °C, `7.0`–`28.0`, or `0` | A temporary override of the program (register `0x011D`) on a towel dryer or a radiator with a setpoint: it holds until the program's next change; any value that equals zero (`0`, `0.0`) cancels it. Confirmed in an eco period, `0` included, on a towel dryer (issue #202) and on a Thermor EMOTION 3 H radiator (issue #228); both refuse it in a comfort period; experimental on other heaters. See [A target set while the heater's program runs](../heating.md#a-target-set-while-the-heaters-program-runs). Refused on heaters without a program. |
| `set_operating_mode` | `auto` \| `manual` \| `prog` \| `off` | Operating mode. |
| `set_presence` | `on` \| `off` | Presence / absence (register `0x0110`). The AGILIA IO acknowledges it; no visible effect observed. A Sauter Hekla reports detected presence in the same register, which the `occupancy:` sensor shows. |
| `set_open_window_detection` | `on` \| `off` | Switches the heater's open-window detection on or off (register `0x0106`). |
| `set_boost_duration` | whole minutes, `1`–`60` | Sets the time left of a towel dryer's running boost by writing one byte of minutes to register `0x013A`, the one the dryer counts a boost down in. Experimental: on an ADELIS 2 M it is dropped while no boost runs, and it keeps no length for later runs (the [`boost_duration_setting:`](climate.md#setting-the-durations) number does). Refused until the dryer has reported its maximum, and for a value above it. |
| `set_drying_duration` | whole minutes, `1`–`120` | Sets the time left of a running drying run the same way, through register `0x013C`. Experimental. |
| `read_window_open` | *(ignored)* | Reads the heater's window sensor (register `0x010E`) and reports `window open` or `window closed` in the result `message`. |
| `read_setpoint_block` | *(ignored)* | Reads register `0x0130` (the comfort/eco/auto setpoint block). The payload is a `0x60` **read**; the device's clock register is `0x010F`, which the hub writes only for a heater with `sync_clock: true` (see [Setting the clock of a heater](climate.md#setting-the-clock-of-a-heater)). Provided for protocol exploration; the ACK payload is logged at DEBUG. |

An unknown function, an out-of-range temperature, or a non-climate `device_id` is reported in the
result event's `message` and nothing is transmitted. A `CMD_ERROR_RESP` from the device surfaces
its decoded result code in `result_code` / `result_code_name`. For `read_paired_devices` and
`read_setpoint_block` the `0x21` ACK payload is written to the DEBUG log; a `read_setpoint_block`
read returns the ~17-byte setpoint block, which can help settle the 25.5-vs-28 °C question on real
hardware.

A command the hub refuses after it accepted the arguments (for example a duration before the device
has reported its maximum) answers `success: false` with the message
`heating <register> command not sent; the log says why`. A command that went out and got no
acknowledgement answers `success: false` with `device did not acknowledge the <register> command`.

### Old function names

The old names still work and send the same frames. Each call that uses one logs a warning and ends
the result event's `message` with the new name. The old names stop working after June 2027
([ADR 0109](../adr/0109-an-action-function-is-retired-in-two-stages.md)); change your automations to
the new ones before then.

| Old name | New name |
|---|---|
| `power_on` | `read_paired_devices` |
| `set_temperature` | `set_comfort_setpoint` |
| `set_mode` | `set_operating_mode` |
| `set_derogation` | `set_derogated_setpoint` |
| `midnight_sync` | `read_setpoint_block` |
| `window_open` | `read_window_open` |

## `pair_device`

Fields: `device_id` (required).

Pairs one device your YAML already declares, addressed by its ID, with the key exchange alone and
no discovery.

This is the route for a device **another two-way hub still holds**. Discover & Pair cannot reach
one: discovery is the only broadcast in the flow, and a device that holds a controller's key
answers nothing (see
[The device is never found](../troubleshooting.md#the-device-is-never-found)). A declared entity
already carries the address, kind and power class a discovery answer would have reported. The key
pushed is the one the hub authenticates that device with, so the entity's own
[`system_key:`](index.md) when it declares one and the hub's otherwise. The route and its limits
are recorded in [ADR 0129](../adr/0129-a-declared-device-can-be-paired-by-address-without-discovery.md).

> [!WARNING]
> **The hub that held the device loses it.** The device now holds this hub's key, and nothing in
> this route can give it back. Do not use the action on a device you still need on that hub.

The device's pairing window still has to be open, by the gesture its own manual describes, the
same timing Discover & Pair needs. Outside it the device ignores the key transfer and the action
reports no confirm. Nothing here can open that window.

A device no entity declares is refused before anything is sent, which also keeps the action from
being aimed at an address that is not yours. So is a device an earlier pairing registered: add its
YAML entry first. The action always pushes, so it also refuses when the key transfer direction is
pull, which needs the discovery answer this skips: pair such a device with Discover & Pair, which
reaches it anyway, since a device that hands out its own key is one that answers discovery.

```yaml
action: esphome.hioc_heltec_v2_pair_device
data:
  device_id: "FEEB1E"
```

Success means the device sent its `0x33` key confirm. Nothing reads a key back out of a device, so
the result is never `verified`. The "Last Pairing Result" sensor reports the attempt as it does for
Discover & Pair. A request refused before anything is sent is no attempt, so the sensor keeps the
previous result.

## `pull_key`

Fields: `controller_id` (required).

Asks the controller with that node ID for the system key it holds and checks that it holds it. This
is the part of [Discover & Pair](../pairing.md) that follows discovery, aimed at a node you name,
so no discovery broadcast goes out. It is the route for a controller that shares its key only when
you start a mode on it and does not answer a discovery in that mode. The route and its limits are
recorded in [ADR 0130](../adr/0130-a-controllers-key-can-be-pulled-by-its-node-id-without-discovery.md).

To read the controller's node ID, press a button on it. The device log names every controller the
hub overhears, each one at most once in ten minutes:

```text
Heard a request from 4A2F19: ... to ...
```

Start the controller's key-sharing mode, then run the action within that mode's window.

```yaml
action: esphome.hioc_heltec_v2_pull_key
data:
  controller_id: "4A2F19"
```

The result is one of:

- **Proven.** The controller sent a key that differs from the hub's and proved it holds it. The key
  is printed once in the device log with its check value, and the result carries the check value
  and the advice, never the key. Nothing is registered and nothing more
  is sent. Put the key into the `system_key:` of each device that controller operates, kept in
  `secrets.yaml`.
- **Already this hub's key.** The controller already shares the key of this hub. The result is a
  success, not `verified`.
- **Refused.** The controller answered with an error, and the result carries its code. Most often
  the controller is not in its key-sharing mode.
- **Not proven.** The controller sent a key but did not prove it holds it. The hub then does what
  Discover & Pair does: a roll-call under that key. Devices that answer prove the key, the report
  lists them, and they are registered until the next reboot. If none answers, the key is not
  printed and must not be used.
- **No key.** The controller sent nothing. Check the node ID and the key-sharing mode.

The action refuses before anything is sent when the hub is not initialised, when `controller_id` is
not six hexadecimal digits and when it is this hub's own ID. A refused action is no attempt: "Last
Pairing Result" keeps the previous result. Any other outcome is reported there as for Discover &
Pair, with advice codes of its own: `pull_key_proven`, `pull_key_own_key`, `pull_key_refused`,
`pull_key_unanswered`
([advisor codes](../pairing.md#advisor-codes)).

> [!NOTE]
> The route is confirmed on hardware only for nodes that hand over their key when asked, such as an
> Atlantic AGILIA IO radiator in its pairing mode. A remote in its key-sharing mode, a 2.4 GHz
> VELUX remote's "Copy system" for one, is untested.

See [Key extraction](../key-extraction.md#pulling-the-key-from-a-controller-you-name) for how this
fits the other routes to a key.

## `probe_device`

Fields: `device_id`, `probe` and `index` (all required).

Sends one diagnostic probe frame to a paired device. It exists only with `diagnostic_probes: true`;
without it the action reports a failed result that names the option, and sends nothing. The probes and
their names are in [Diagnostic probes](../diagnostic-probes.md).

## `probe_sweep`

Fields: `device_id`, `probe`, `first_index` and `last_index` (all required).

Sends one probe per index over a bounded range and reports a line per index in the `message`. The same
option and the same refusal apply as for [`probe_device`](#probe_device). See
[Diagnostic probes](../diagnostic-probes.md).

## See also

- [Pairing](../pairing.md) — `scan_paired_devices`, `pair_device` and the Discover & Pair button
- [Heating and climate](climate.md) — `heating_control`
- [Using the hub over MQTT](../mqtt.md) — the actions and the events from a system other than Home Assistant
- [Sending 1W commands](oneway-transmit.md) — the 1W identities that `oneway_set_position`, `oneway_set_tilt`, `oneway_set_position_and_tilt`, `oneway_set_sequence` and `oneway_remove_controller` use
