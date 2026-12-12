# Diagnostic entities
<!-- doxygen-label: diagnostic_entities -->

Every entity bound to a device comes with companion entities that report on the device behind
it. They need no YAML: each is generated from the parent entity and named
after it, so a cover called `Awning` gets `Awning Active Issue`, `Awning RSSI` and so on. If the
parent has a `device_id:`, they group under the same Home Assistant device.

Only Active Issue is enabled by default. The rest are opt-in so the entity list stays manageable;
enable one from the device page in Home Assistant when you need it.

| Companion | Kind | Enabled | What it reports |
|---|---|---|---|
| `<Name> Active Issue` | Text | ✅ Yes | Why a command was refused — a wind or rain lockout, for instance. Empty the rest of the time. |
| `<Name> Device Name` | Text | No | The name stored inside the device itself, read once at boot. |
| `<Name> RSSI` | Sensor (dBm) | No | Signal strength of the last frame from this device. |
| `<Name> Last Contact` | Sensor (s) | No | Seconds since the last frame from this device — an age that keeps counting up, not a timestamp. |
| `<Name> Exchange Failures` | Sensor | No | Running total of exchanges that got no valid reply. |
| `<Name> Unconfirmed Exchanges` | Sensor | No | Running total of exchanges the device authenticated and then never closed. |
| `<Name> Last Commanded By` | Text | No | Which controller last commanded the device. |
| `<Name> Last Command Source` | Text | No | What kind of source that was. |

Other diagnostic sensors belong to specific features and are documented with them: the
"Last Pairing Result" sensor that comes with the Discover & Pair button
([Pairing](pairing.md#diagnosing-a-failed-pairing-attempt)), the "Last 1W Command" sensor each
1W controller identity gets
([Sending 1W commands](configuration/oneway-transmit.md#the-last-1w-command-sensor)), and the
battery sensors a cover gets with `battery: true`
([Battery level](configuration/cover.md#battery-level)), and the "Last Device Event" sensor that
`diagnostic_probes: true` adds ([Last Device Event](diagnostic-probes.md#last-device-event)).

## Device Name

The name stored inside the device, the one the vendor's own app shows. The hub reads it once at
boot; a device that does not support the request keeps an empty name, and a failed request never
affects control or status. A `low_power` device that is sent no status read (the
[pilot-wire interface](devices/thermor-pilot-wire-interface.md)) is not asked, because the read would
cost a long wake-up at every boot. To change the stored name, use the `rename_device` action
([Hub actions](configuration/actions.md#rename_device)), which reads the name back
afterwards so this sensor stays correct.

## Active Issue

Why the device did not do what you asked. Pressing open on an awning in high wind shows
`LIMITATION_BY_WIND` here, and not only in the log. The sensor is enabled by default.

It is empty while nothing is wrong. It is set by a refusal, whether the device sent it in reply to
a command or announced it by itself, and it empties again once the device answers a later status
poll or command successfully.

| Value | What it means | What to do |
|---|---|---|
| `LIMITATION_BY_WIND`, `LIMITATION_BY_RAIN`, `THERMAL_PROTECTION` and other refusals | The device received the command and declined it | Nothing is wrong with the hub: the device protects itself. The value clears with the next command or status poll the device answers successfully |
| `LIMITATION_BY_RAIN` on a VELUX window | Rain protection stopped an `open` at the ventilation position. The window sends no refusal, so the hub derives this from the window's status replies | See [Rain protection](devices/velux-integra.md#rain-protection). For a direct reading, set `rain_sensor_poll_interval` and use the Rain sensor: [Polling for rain](configuration/cover.md#polling-for-rain) |
| `NODE_WAITING_FOR_POWER` | A cover waits for power, such as a VELUX shutter queued behind another one on a shared KUX 110 | Wait. It clears when the cover's next status reply says it runs or is done |
| `NOT_EXECUTING` | The cover reported that it cannot run its command under the current conditions | It clears when the cover's next status reply says it runs or is done |
| `EXECUTION_ERROR` | The cover reported an error during its last move: the motor was blocked before it reached its target. The position shows where it came to rest | Look at the cover. A shutter stopped a third of the way down in frost ([issue #282](https://github.com/laberning/home_io_control/issues/282)), and an awning's bar met the cassette while the motor still reported 8 % to go ([issue #303](https://github.com/laberning/home_io_control/issues/303)) |
| `BAD_MAC` | The device rejected the hub's answer to its challenge: it does not hold the key the hub used | Check the hub's `system_key`, or the entity's own `system_key`: [Pairing succeeds but nothing moves](troubleshooting.md#pairing-succeeds-but-nothing-moves) |
| `RADIO_STOPPED_RESPONDING`, on every device | The board's radio failed after boot. No command reaches any device | Reboot the board: [The radio does not start](troubleshooting.md#the-radio-does-not-start). A Bridle bridge whose firmware is the cause recovers once its firmware is updated: [Updating the co-processor firmware](bridge-firmware-update.md#when-the-radio-is-out) |

- **The same name is in the log** at WARN level:
  `Device ABC123: command 0x00 returned limitation result=0xEB LIMITATION_BY_WIND (parameter was limited by a wind sensor)`.
- **A rain limit or an explicit refusal takes precedence** over a cover's execution state. A
  waiting state shows only from a status read or report, not from the answer to a command: see
  [Position and state](configuration/cover.md#position-and-state).
- **The derived rain value is as fresh as the last status poll.** It uses no extra radio traffic
  and is not a direct "is it raining" reading.
- **A refused command reverts the entity** to the device's last reported state.
- **The result code of a status answer is logged, not shown.** A device that lacks a parameter the
  hub's status read asks for answers with result code 5 and still sends the values it has, which
  the hub applies. The log notes the first such answer of a device at INFO level, once per boot
  (`status read answered with result code 5 PARAMETER_UNKNOWN`); any other non-zero code warns once
  per device and code. Neither sets Active Issue or Last Result Code.

## Link Health

Three `sensor:` entities for radio and exchange health. They are low-level radio diagnostics
rather than everyday values, which is why they are disabled by default.

- **RSSI** (dBm): the signal strength of the device's frames, smoothed over the last frames and
  updated on every frame received from the device, whether a reply to the hub or other traffic.
  Unavailable until the first frame. It is measured at the antenna: a board with a front-end
  module has the amplifier's gain removed (see
  [Received signal strength](hardware.md#received-signal-strength)), so readings from different
  boards share one scale. Where a board stands and how its antenna points still move its reading
  by several dB. A frame whose level the radio could not take from the frame itself gives no
  sample ([ADR 0112](adr/0112-a-frames-rssi-is-its-own-or-unknown.md)).
- **Last Contact** (seconds): time since the last frame from the device. It is an age, not a
  timestamp: it resets to about 0 on every frame, including replies to the hub's own polls, and
  counts up while the device is quiet, republished once a minute so it keeps advancing in Home
  Assistant between frames. It is an age because the hub takes no time of day from its
  own clock (an optional `time:` entry is read only to set a heater's clock), so this is not a
  `timestamp`-class sensor. Unavailable until the first frame. A status frame the device sends to
  another controller counts as a frame from the device, and so does its signal strength. Where a
  second two-way controller shares the device, Last Contact and RSSI follow the device's real
  activity. The hub sets no state from such a frame, and the log says once in ten minutes that the
  device answered another controller
  ([ADR 0131](adr/0131-an-overheard-status-frame-stamps-link-health-and-nothing-else.md)).
- **Exchange Failures** (count): cumulative outbound exchanges to this device (position, tilt,
  status and name requests) that received no valid response. Zero is a real, always-published
  value here. A rising count on an otherwise-working device points at a marginal link — weak
  signal, interference, distance — worth checking against RSSI. Heater and water heater register
  reads and writes count the same way, including an exchange the device challenged but never closed, and so does an
  unanswered [lock read](configuration/cover.md#automation-lock) of a cover with `automation_lock: true`.
- **Unconfirmed Exchanges** (count): cumulative exchanges where the device answered with an
  authentication challenge, the hub answered that, and the closing reply never came. Zero is a
  real, always-published value here too.

Read the last two together, because they separate two different faults. Exchange Failures rising
on its own means the device is not hearing the hub. Unconfirmed Exchanges rising means the device
hears the hub's request, and then either the hub's answer to its challenge or the device's closing
reply gets lost. The two cases need different fixes, and a movement command that ends this way may
not have been carried out. If the device has answered a movement command with a closing reply
before, or the hub does not know yet whether it does (the first command after a restart), the hub
sends that command once more, a little over a second later. A device that leaves this repeat
unanswered and has not closed a command since the restart gets no further repeats until it does.
Named positions (favourite, ventilation, partial and pedestrian) are never repeated, because a second one can undo the first. If the repeat goes unanswered too, the hub
still counts the command as delivered. That makes this sensor the only place it shows up. If the
repeat is answered, the command ends confirmed and this sensor does not count it. The log line
starting `Try N accepted without a closing reply` is then the only record of the lost first reply.

Some devices never send the closing reply and report their new state a few seconds later instead.
For them this counter rises with every movement command, and that is normal.

To tell the two cases apart, look at the `Exchange accepted without a closing reply:` log line, or
at the `Try N accepted without a closing reply` line of a repeated command. Their
`final_rx_ignored` and `final_rx_failed` fields count what the radio received while waiting for
the closing reply. A value above zero means something came back and was lost on the hub's side, so
reach for the receive-side settings. Zeros over many of these lines mean nothing came back: either
the device never got the hub's answer, or it chose not to reply. Watch whether the device actually
carried out those commands. The `cap_*` fields on the same line describe the device's challenge,
not the wait for the closing reply.

RSSI, Exchange Failures and Unconfirmed Exchanges update only when the hub processes a frame or
exchange for the device; there are no background timers to refresh them. Last Contact's
once-a-minute heartbeat is the one exception.

## Last Command

Two `text_sensor:` entities that answer "who moved my shutter" in a house with several remotes
plus a hub, and help spot a forgotten paired remote still commanding a device.

- **Last Commanded By**: the node ID of whatever last commanded the device, read from bytes the
  device includes in every status reply.
- **Last Command Source**: that command's originator, rendered `name(0xXX)`, for example
  `user_remote(0x01)`.

| Situation | `Last Commanded By` | `Last Command Source` |
|---|---|---|
| no record decoded yet | *(empty)* | *(empty)* |
| foreign controller `3B74DC` | `3B74DC` | `user_remote(0x01)` |
| this hub | `C0FFEE (this hub)` | `user_remote(0x01)` |
| device names its own ID | `2FE2D2 (this device)` | `local_user(0x00)` |
| gate, undefined originator | `586E35 (this device)` | `unknown(0x0A)` |

They cost no extra radio traffic: the bytes arrive in every status reply the hub already receives.
Their limits:

- Last-writer-wins and inherently stale: the record refreshes only when something commands the
  device, so it can lag behind reality between commands.
- A foreign controller's node ID has no friendly name unless you recognise it yourself; there is no
  built-in ID-to-name mapping.
- The originator decode is confirmed in the field on roller shutters only, where it is a clean
  remote-versus-motor-button split. Other device classes (a mains gate, so far) have shown
  originator bytes with no defined name, which is what `unknown(0xXX)` is for.
- The record is **not** read from the immediate reply to a command from the hub, whose payload
  layout depends on the request. It updates on the settle poll a second or two later.

## See also

- [Configuration reference](configuration/index.md) — the options every entity shares
- [Troubleshooting](troubleshooting.md) — which of these to look at for a given symptom
- [Diagnostic probes](diagnostic-probes.md) — when these sensors are not enough and you want to
  ask the device directly
