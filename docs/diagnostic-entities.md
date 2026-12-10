# Diagnostic entities
<!-- doxygen-label: diagnostic_entities -->

Every cover, light, lock, switch and climate entity comes with eight companion entities that report
on the device behind it. They need no YAML: each is generated from the parent entity and named
after it, so a cover called `Awning` gets `Awning Active Issue`, `Awning RSSI` and so on. If the
parent has a `device_id:`, they group under the same Home Assistant device.

Only Active Issue is enabled by default. The rest are opt-in so the entity list stays manageable;
enable one from the device page in Home Assistant when you need it.

| Companion | Kind | Enabled | What it reports |
|---|---|---|---|
| `<Name> Active Issue` | Text | ✅ Yes | Why a command was refused — a wind or rain lockout, for instance. Empty the rest of the time. |
| `<Name> Device Name` | Text | No | The name stored inside the actuator itself, read once at boot. |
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

The name stored inside the actuator, the one the vendor's own app shows. The hub reads it once at
boot; a device that does not support the request keeps an empty name, and a failed request never
affects control or status. A `low_power` device that is sent no status read (the
[pilot-wire interface](devices/thermor-pilot-wire-interface.md)) is not asked, because the read would
cost a long wake-up at every boot. To change the stored name, use the `rename_device` action
([Hub actions](configuration/actions.md#rename_device)), which reads the name back
afterwards so this sensor stays correct.

## Active Issue

Enabled by default because it turns a silent "nothing happened" into an explanation: pressing
"open" on an awning during high wind surfaces `LIMITATION_BY_WIND` on the sensor, not only in
the log.

It is not a per-command result. It is set only while an issue is outstanding:

- It publishes the symbolic result name, such as `LIMITATION_BY_RAIN`, `LIMITATION_BY_WIND` or
  `THERMAL_PROTECTION`. The same name appears in the log at WARN level, decoded rather than
  collapsed into a generic failure:
  `Device ABC123: command 0x00 returned limitation result=0xEB LIMITATION_BY_WIND (parameter was limited by a wind sensor)`.
- It is empty until the first refusal, and empties again once the device answers a later status
  poll or command successfully. A limitation from an hour ago is worse than none, so it does not
  linger once the device is confirmed working.
- Both an unsolicited report (a device announcing a limitation on its own, after a wind gust) and a
  refusal in direct reply to a command from the hub are recorded.
- **A cover's execution state shows while it lasts.** `NODE_WAITING_FOR_POWER` while a cover waits
  for power (a VELUX shutter queued behind another one on a shared KUX 110), `NOT_EXECUTING` after
  it reported that it cannot run its command under the current conditions, `EXECUTION_ERROR` after
  it reported an error during its last move. A motor that is blocked before it reaches its target
  reports this, for example a shutter that stopped a third of the way down in frost
  ([issue #282](https://github.com/laberning/home_io_control/issues/282)) or an awning whose bar met
  the cassette while the motor still reported 8 % to go
  ([issue #303](https://github.com/laberning/home_io_control/issues/303)); the position then shows
  where the motor came to rest. Each stays until the cover's next status reply says it
  runs or is done. A rain limit or an explicit refusal takes precedence. Only a status read or report
  shows a waiting state, not the answer to a command, see
  [Position and state](configuration/cover.md#position-and-state).
- **Rain on a VELUX window is derived, not reported.** A VELUX window sends no error when rain
  protection clamps an `open`; it stops at its ventilation position. The hub reads `LIMITATION_BY_RAIN`
  from the window's own status replies instead: the last move was ordered by the rain sensor, or an
  `open` was accepted and then clamped soon after the window last reported the rain sensor. No extra
  radio traffic is used, so the value is as fresh as the last status poll, and it is not a direct
  "is it raining" reading. An explicit refusal from the device takes precedence. See
  [Rain protection](devices/velux-integra.md#rain-protection). For a direct reading of the window's
  opening limit, set `rain_sensor_poll_interval` and use the Rain sensor binary sensor — see
  [Polling for rain](configuration/cover.md#polling-for-rain).

- **A radio that stops responding shows on every device.** When the board's radio fails after
  boot (typically a BUSY timeout), every device's Active Issue reads `RADIO_STOPPED_RESPONDING` and
  stays so until the board is rebooted: no command reaches any device until then. A Bridle bridge
  whose firmware is the cause recovers without a reboot once its firmware is updated
  ([Updating the bridge firmware](bridge-firmware-update.md#when-the-radio-is-out)). See
  [The radio does not start](troubleshooting.md#the-radio-does-not-start).
- **The result code of a status answer is logged, not shown.** A device that lacks a parameter the
  hub's status read asks for answers with result code 5 and still sends the values it has, which the
  hub applies. The first such answer of a device is noted in the log at INFO level, once per boot
  (`status read answered with result code 5 PARAMETER_UNKNOWN`); any other non-zero code warns once
  per device and code. Neither sets Active Issue or Last Result Code, which keep the meaning of a
  refusal.

A refused command also reverts the entity to the device's last reported state — see
[Position and state](configuration/cover.md#position-and-state).

## Link Health

Three `sensor:` entities for radio and exchange health. They are low-level radio diagnostics
rather than everyday values, which is why they are disabled by default.

- **RSSI** (dBm): a smoothed signal-strength reading (exponential moving average, 1/8 weight per
  sample), updated on every frame received from the device, whether a reply to the hub or
  unsolicited traffic. Unavailable until the first frame; a placeholder 0 dBm is never published.
  It is the level of the frame itself, taken while the frame is on air, on every radio chip; the
  SX1276 latches it at sync-word detection because its signal register falls back to the noise
  floor once the frame ends (a bench measurement on a Heltec V2 read -42 dBm during a dimmer's
  frame and -84 dBm after it), and the LR1121 reads it live as soon as it notices the sync word.
  When the radio cannot tell that a level belongs to the frame (it noticed the frame only after it
  ended), the frame gives no sample: the reading and its average keep their previous values
  ([ADR 0112](adr/0112-a-frames-rssi-is-its-own-or-unknown.md)). It is measured at the antenna: a
  board with a front-end module has the amplifier's gain removed (see [Hardware](hardware.md)), so
  readings from different boards share one scale. Where a board
  stands and how its antenna points still move its reading by several dB.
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
- The originator decode is field-validated on roller shutters only, where it is a clean
  remote-versus-motor-button split. Other device classes (a mains gate, so far) have shown
  originator bytes with no defined name, which is what `unknown(0xXX)` is for.
- The record is **not** read from the immediate reply to a command from the hub, whose payload
  layout depends on the request. It updates on the settle poll a second or two later.

## See also

- [Configuration reference](configuration/index.md) — the options every entity shares
- [Troubleshooting](troubleshooting.md) — which of these to look at for a given symptom
- [Diagnostic probes](diagnostic-probes.md) — when these sensors are not enough and you want to
  ask the device directly
