# VELUX INTEGRA and the KLR/KLF/KUX family
<!-- doxygen-label: dev_velux_integra -->

One landing page for the VELUX side of the ecosystem: the roof-window actuators, the control pads
and hubs that make good key sources, the wired bridges, and the products controlled over 1W.

## What works

| Device | Status |
|---|---|
| INTEGRA roof-window actuator | ✅ Confirmed — open, close, position, ventilation. A second installation of five type 4/1 windows (factory name "Window operator") answers keyed roll-calls and commands under a key copied from a KLR 100, reported with another controller. This component found all five in one Scan Paired Devices run, read their positions and moved one. They answer the sun level and battery level requests with "command unknown", reported with another controller (issue #242) |
| INTEGRA roller shutter, mains-wired | 📣 Reported — a 230 V installation of two window actuators and their shutters, driven alongside two KLR 200s (issue #57) |
| INTEGRA CVP flat roof window (060090), two-way | ✅ Confirmed (one reporter, Heltec V3, SX1262) — the key pulled from a KLR 200; open, close and set position, with position feedback, and the rain sensor read, which followed real rain in both directions (issue #272) |
| INTEGRA CVP roof window (060090) behind a KLI 311 wall switch, 1W enrollment | 📣 Reported — the windows moved on Enroll (two windows, Heltec Wireless Paper V1.2, SX1262, issue #249); commands afterwards not reported yet. Discover & Pair got no answer (`rf_silent`) |
| KLR 100 two-way control pad | 📣 Reported as a key-extraction source — with System settings, Copy system open, the pad answers an addressed key request and proves the key; reported with another controller. While Copy system runs (not when the entry is only highlighted), the pad answers this component's discovery as a remote controller; the key pull through the hub is untested (issue #242) |
| KLR 200 two-way control pad | ✅ Confirmed as a key-extraction source |
| KLR 300 two-way control pad | ✅ Confirmed as a key-extraction source (one community tester) |
| KLF 200 gateway | 📣 Reported as a key-extraction source (one reporter) — use **SEARCH FOR PRODUCTS**, and repeat it while armed if it finds nothing |
| KIG 300 hub | ⚠️ Partial — one extraction succeeded, one stalled |
| Devices behind an extracted key | ✅ Confirmed, with `low_power: true` |
| MSU 100100 solar awning screen | 📣 Reported (one owner) — open and close work; `stop` mid-travel reported to work (issue #95); how reliably is not known yet |
| SSL solar roller shutter | ⚠️ Partial — Discover & Pair, open, close, position and status work; `stop` reaches it mid-travel, but not on every attempt |
| SSL solar roller shutter behind a KLR 200 key | 📣 Reported (one reporter, two shutters, Heltec V4.3) — registered to the KLR 200 from its KLI 110, then found by Scan Paired Devices; open, close, `stop` mid-travel, position and status, with no motor reset |
| INTEGRA SOLAR blinds | 📣 Reported, no capture |
| SML electric roller shutter, 1W enrollment + control | ✅ Confirmed — Gear on the KLI, wait for the ready sequence, then Enroll, `low_power: false`. A one-way cover with a `timed` slider is reported on shutters behind a KUX 110 (issue #74) |
| SML electric roller shutter, two-way | 📣 Reported (one reporter) — Discover & Pair after Gear, with a short discovery preamble; open, close, stop mid-travel, set position and status |
| Interior blinds behind a KLI 312, 1W enrollment + control | ✅ Confirmed — `enrollment_classes: [vertical_interior_blind, interior_venetian_blind]`, `low_power: true`; a DSL MK06 solar blackout blind starts from rest on the first press only with `low_power: true` (issue #279) |
| DSL solar blackout blind (MK04), two-way | ✅ Confirmed (one reporter, four blinds, Heltec V4.3) — Discover & Pair after Gear on the KLI 312, `vertical_interior_blind`, `low_power: true`; position during the move and at its end, battery level; no sun level (it answers the request with "command unknown"). One paired only after a full reset and pairing it with its KLI 312 again (issue #57). A DSL MK06 paired the same way on an ESP32 with a hand-wired Wio-SX1262; set position, favourite position and stop mid-travel work (issue #279) |
| SSS solar blackout awning, two-way | 📣 Reported (one reporter, SX1262) — Gear on the KLI 313, then Discover & Pair with `pairing_discovery_preamble_ms: 7`, no reset; it reports itself as `roller_shutter`. Open, close, stop mid-travel, set position, status and battery level; the KLI keeps working. Two SSS behind one KLI 313 pair one after the other: Gear and Discover & Pair once per awning (issue #74) |
| SSS solar blackout awning, 1W enrollment + control | 📣 Reported (one reporter, SX1262) — `vertical_exterior_awning`, `manufacturer: velux`, `execute_broadcast: all`, `low_power: true`; open, close, stop, and a one-way cover follows the KLI 313 (issue #74) |
| FSC solar pleated blind, 1W enrollment + control | 📣 Reported (one reporter) — reset, pair the KLI, Gear, wait for the ready sequence, then Enroll; `enrollment_classes: [vertical_interior_blind, interior_venetian_blind]`, `low_power: true`. Discover & Pair got no answer. A one-way cover with a `timed` slider showed 48 % for 50 % (issue #74) |

## Onboarding routes

**Key extraction, essentially always — when there's a two-way hub.** VELUX installations almost
all have a control pad or hub already, and that hub is what you extract from. Against a KLR 200
this succeeded end to end on the first attempt, including the node verification round that follows it.

On a **KLF 200** gateway, arm the hub's **Recover System Key** switch, then open the KLF 200 web
interface, go to the Products page and press **SEARCH FOR PRODUCTS**. The gateway also checks the
products it already knows during that search, so it can end with "No product was found" without
taking the ESP. Press the search again while the switch is still armed: in issue #195 it took
several searches to deliver the key, and with it Scan Paired Devices found all the reporter's motors. **COPY PRODUCTS** is not a route: the gateway sends nothing a Discover &
Pair could answer.

Once you hold the key, press **Scan Paired Devices** rather than pairing each device. Every device
that trusts the key answers with a ready-to-paste snippet.

For an installation with no hub at all — only a 1W wall switch or remote, or a device fresh out of
the box — key extraction has nothing to extract from. If a KLI remote already drives the product,
try **1W enrollment**, the route confirmed on an SML roller shutter and on KLI 312 interior blinds: press the
Gear button on that remote, wait for the product's ready sequence to finish, then press the hub's
Enroll button. It gives open/close/stop without status (see
[Sending 1W commands](../configuration/oneway-transmit.md)). An SSL solar roller shutter pairs
two-way directly instead; see [SSL solar roller shutter](#ssl-solar-roller-shutter) below, or joins
through a KLR 200 if the house has one. An SML
roller shutter has been reported to pair two-way too; see the SML section below. So has a DSL solar
blackout blind: press Gear on its KLI 312, then Discover & Pair (issue #57).

## SSL solar roller shutter

The SSL pairs two-way directly with Discover & Pair. It needs no hub to extract a key from, only a
motor-side reset.

**1. Tuning.** No tuning is required: the default discovery goes out behind a short preamble,
which the motor answers (it ignores a 1024-byte one), and pairing uses the same length for every
frame it sends to the motor afterwards. The reporters' setup also set these two lines; they are
not known to be required:

```yaml
home_io_control:
  tuning:
    pairing_discovery_destination: "0x00003F"   # confirmed setup; not known to be required
    pairing_discovery_ack_capable: true         # confirmed setup; not known to be required
```

**2. Reset the motor.** An SSL ships registered to its KLI wall switch. Pair it right after a reset,
which clears the motor's registrations and opens a registration window (10 minutes on the P-button
motor). The gesture depends on the motor:

- **Motor with an I/O switch and a P button** (under the top-casing cover): set the switch to **0**
  for 10 seconds, back to **I**, then hold **P** for about 10 seconds until the shutter moves.
  Repeat the gesture if the window lapses.
- **Switchless motor with a single button** ("4V" type): hold the button for about 7 seconds until
  the motor buzzes three times, wait a few seconds, then press it once briefly. The shutter moves
  to confirm.

**3. Pair.** Wait until the shutter has stopped moving, then press **Discover & Pair**. Repeat it if
the first attempt finds nothing. The motor doesn't answer the optional settings frame at the end of
pairing; the log says so, and the pairing is complete anyway. Add the printed snippet with
`low_power: true`:

```yaml
cover:
  - platform: home_io_control
    name: "Roller Shutter"
    io_device_id: "BE2142"          # from the pairing log
    io_device_type: "roller_shutter"
    io_subtype: 0
    low_power: true
```

**4. Register the wall remote again.** The reset removed it. Short-press the motor's button (P on
the I/O-switch motor; the switchless motor then moves three times, so wait until it stops). Then
press the remote's recessed registration button with a paperclip, and close the shutter fully with
the remote's down button. The remote and the hub then both work. Use a short press here: the long
hold from step 2 resets the motor again and removes the hub as well.

**In use:** open, close, set position and status work from rest. A command can take up to three
tries to reach a sleeping motor. A `stop` sent while the shutter moves reaches it, and so do the
status polls that follow (the one right after the `stop` makes up to three tries), so the shutter
halts and its real position arrives about a second later.
It does not land on every attempt — press stop again if the shutter keeps moving, or use the wall
remote.

**When a paired shutter stops answering:** check its battery and solar panel before you reset or
re-pair anything. A shutter whose battery runs low goes into a safe mode after a few moves and then
ignores its wall remote and the hub alike, which looks like a lost pairing. One owner's shutter worked
again with its remote and the hub after a new battery and a new solar panel; a new battery alone,
fitted months earlier, had not lasted
([issue #301](https://github.com/laberning/home_io_control/issues/301)).

### Through a KLR 200 key instead of a motor reset

When a KLR 200 already runs other products in the house, an SSL can be added to the KLR 200 and then
reached with the KLR 200's key. Nothing is reset, the shutter keeps its own remote, and Discover &
Pair is not needed. One owner set up two SSL shutters this way, each on its original KLI 110, with a
Heltec V4.3 (R8):

1. Extract the key from the KLR 200 as described in [Key extraction](../key-extraction.md).
2. Open the shutter for registration from its own remote. The KLI 110 is the older remote with a
   recessed RESET button and no Gear or Pair buttons. Hold RESET with a paperclip for about 10
   seconds, until the shutter moves up and down briefly; VELUX's KLI 110 instructions give a
   10-minute registration window. A short press of up to 1 second is the gesture for a *new* control
   registering itself, not this one.
3. On the KLR 200, add the product (on a German-language pad: **Neues Produkt** >
   **Neue Produkte hinzufügen**). The shutter then runs from the KLR 200 too.
4. Press **Scan Paired Devices**. The shutter answers as a low-power `roller_shutter`, subtype 0,
   and its snippet carries `low_power: true`.

The KLI 110 keeps working afterwards. Open, close, `stop` mid-travel, position and status then
work as described above (issue #240).

## SML electric roller shutter

The mains-powered SML takes either route. 1W enrollment gives open, close and stop without
status, as described under Onboarding routes above. Two-way pairing, reported by one user
on an SX1262 board (issue #230), gives status, position and a working stop mid-travel as well.

**Two-way pairing.** The shutter needs a short discovery preamble, as the SSL does. Set
`pairing_discovery_preamble_ms: 7`; with that line alone the reporter of issue #230 paired (with 32 bytes, 6.7 ms on their board), and
`pairing_discovery_ack_capable` is not needed:

```yaml
home_io_control:
  tuning:
    pairing_discovery_preamble_ms: 7
```

Press Gear on the shutter's own KLI 310 for about one second; the shutter starts to jog. While it
jogs, press **Discover & Pair** once. One press is enough: the search sends the discovery request
up to three times, and in the report the shutter answered the second one. Pairing ends the
registration window, so the shutter stops jogging. No motor reset is needed, and the KLI remotes and
a 1W enrollment of the same shutter keep working. Discover & Pair found nothing in issue #17, which
ran with a discovery preamble of about 213 ms (1024 bytes).

Once paired, the shutter answers status reads while it moves, with the time left to its target,
so the cover's position follows the move. Stop mid-travel works, set position lands
within a few percent, and a press on a linked KLI shows up as described in
[Linked remotes](../configuration/remotes.md).

**Several shutters on one KUX 110 run one at a time.** A shutter commanded while another one on
the same KUX 110 moves accepts the command and starts when the first has finished. While it waits,
it reports that it waits for power, and the hub follows it: the cover shows opening
or closing toward its target, `Active Issue` reads `NODE_WAITING_FOR_POWER` from the first status
read, and the position follows once the motor runs. The shutter says "waiting for power" in the
answer to every command, also when nothing else moves, so the hub shows the waiting state only from
a status read, never from that answer. It keeps reading every few seconds while the shutter waits
and follows the move that starts after the wait by its own remaining time, so a short move is seen.
A command to the position the shutter already has also reports waiting for power, and nothing
moves. The hub follows a cover for 4 minutes after the command, which covers two shutters one after
the other. This is confirmed on a VELUX SML shutter behind a KUX 110 (issue
#230; see [Position and state](../configuration/cover.md#position-and-state)). The group KLI moves
the shutters one after the other.

## Working YAML

```yaml
home_io_control:
  # ... radio pins ...
  node_id: "810BAB"        # recovered from the KLR 200
  system_key: "…"          # recovered from the KLR 200
  scan_paired_devices_button: true

cover:
  - platform: home_io_control
    name: "Roof Window"
    io_device_id: "6544C6"
    io_device_type: "window_opener"
    io_subtype: 0
    # low_power: true   # only for a solar or battery product; a mains window runs without it
```

`io_device_type: "window_opener"` is what generates the **Ventilation Position** button, which
moves the window to its predefined air-exchange opening rather than fully open.

## Known quirks

- **A solar or battery product needs `low_power: true` for directed commands; a mains product runs
  without it.** Solar and battery actuators sleep between commands, and without the option the hub
  addresses them with the wrong preamble. Mains-wired windows report themselves as always alive and
  answer the short preamble (issue #87). `scan_paired_devices` does not consult this property — its low-power pass is
  built specifically to reach a sleeping device and pre-fills `low_power: true` in the
  ready-to-paste snippet when it hears one — but a *directed* command (open/close/stop, status
  polls) still needs the property set to reach the device once it is registered. If a known
  device's scan result shows a `hint:` line, follow
  it: that means the registered YAML and the device's self-reported power class disagree.
- **A moving VELUX solar product answers only the short start preamble.** It ignores the
  1024-byte wake-up burst that reaches the same motor at rest, so the hub leads with the short
  preamble whenever it has reason to believe the motor is awake — see
  [`low_power_wake_belief`](../configuration/tuning.md#low_power_wake_belief). On the SSL solar
  roller shutter that is what lets a `stop`, and the status polls after it, land mid-travel; it
  does not land on every attempt, so press stop again if the shutter keeps moving. A status poll that
  goes unanswered while the shutter's own remaining time says it is still travelling does not
  switch the hub to the wake-up preamble; the read at the predicted end of travel leads with it
  (experimental: not yet confirmed on a solar shutter). Leave
  `low_power_wake_belief` on: with it off, every `stop` goes out with the long preamble and never
  lands mid-travel. The boot log states it (`Low-power wake belief: on`). At rest the SSL answers
  only the wake-up preamble, and not on every try: about half the tries at about 213 ms, about three
  in four at 427 ms, and all of eight with about 600 ms
  ([issue #114](https://github.com/laberning/home_io_control/issues/114),
  [issue #151](https://github.com/laberning/home_io_control/issues/151)). The hub makes three
  attempts, so a silent shutter holds it for about 3.2 s. The default wake-up is 510 ms
  ([ADR 0118](../adr/0118-the-wake-up-preamble-defaults-to-510-ms.md)); if commands to a resting shutter
  still often need a second press, try `600` or longer in
  [`low_power_wake_ms`](../configuration/tuning.md#low_power_wake_ms). One owner
  reports that `stop` also lands mid-travel on the MSU solar awning screen (issue #95), with no
  log yet; if it does not land, press stop again or use the product's own wall remote.
- **1W enrollment is a Gear press on the existing KLI, not a button on the product.** Press the
  Gear button ("open for registration") on the KLI that already drives the product for about
  1 second. Not the Pair button: that one is for a *new* control, which the hub's Enroll button
  stands in for, and Gear followed by Pair on the same switch deletes all its products. The
  product then runs a ready sequence that can take half a minute on a shutter (travel to about 10%
  closed, several jogs, back to the start); once it has finished, press Enroll on the hub. If the
  cover ends up fully closed, the closing step at the end of Enroll shows no movement, so check with
  Open afterwards. The enrollment classes must match the remote: the default fits a KLI
  310/313 (exterior shading, e.g. an SML roller shutter), while a KLI 312 interior blind needs
  `enrollment_classes: [vertical_interior_blind, interior_venetian_blind]`. The remote's own `0x2E` log lines after Gear name
  the classes: a KLI 312's name exactly these two, reported from a log with no corpus capture.
  Confirmed in issue #74 (see
  [Sending 1W commands](../configuration/oneway-transmit.md)).
- **The KUX 110 powers the products; each KLI pairs with each product directly.** It feeds 24 V DC
  to mains-powered products such as SML roller shutters, and the io-homecontrol receiver that the
  hub and the KLIs talk to is in each product's own motor. The KUX 110 also has an RF unit of its
  own according to its instructions, and products on one KUX 110 run one at a time (see the SML
  section above); what that RF unit does is not known. An SML can equally be powered from an
  electric roof window with no KUX at all. If several products share one supply, a reset that works
  by interrupting power resets every product connected to it — including their pairings with the hub.
  Disconnect the others first if only one should be reset.
- **One Gear press can open several products at once.** Gear opens registration on every product
  that KLI drives, and each of them then registers whatever control is enrolled next. For one Home
  Assistant cover per product, enroll one identity per product and press Gear on a control that
  drives only that product.
- **An FSC solar pleated blind (PK10) takes one new control after a reset.** Reset the blind, pair
  its KLI, press Gear on the KLI for 1 s, wait for the ready sequence (about 45 s) to end, then
  Enroll: the KLI first, then the hub. Discover & Pair got no answer, not even after a factory reset.
  A command a few seconds after a stop was sometimes ignored while the motor went back to sleep; the
  reporter cured it with a longer wake-up copy. With `low_power: true` the hub's wake-up copy lasts
  [`low_power_wake_ms`](../configuration/tuning.md#low_power_wake_ms), 510 ms by default, which you
  can raise ([ADR 0115](../adr/0115-a-low-power-one-way-wake-up-lasts-the-hubs-wake-up-duration.md)).
  Reported on a Heltec V4.2 (issue #74).
- **A CVP roof window behind a KLI 311 enrolls after a Gear press of about 1 s.** Hold Gear on the
  KLI 311, wait until the window stops moving, then press Enroll, with `manufacturer: velux`,
  `io_device_type: window_opener` and `enrollment: true`. Enrollment worked at a greater distance
  than control did. Whether a window answers a second enrollment is not known (issue #249).
- **A type 4/1 window ends an identify by itself.** The
  [identify actions](../configuration/actions.md#identify_device) end with the default (the
  device's own time, done about 26 s after the request) and with a bounded time, and stop with
  `seconds: 0`. The reporter ran these with their own controller rather than this component, the
  default and the stop once each (issue #241). The window marking reported is GGL-P08, a marking
  rather than a confirmed commercial model.
- **VELUX uses a different 1W enrollment gesture from Somfy**, and a different priority byte on
  `CMD_EXECUTE`. Set `manufacturer: velux` on any 1W identity aimed at these devices — see
  [Sending 1W commands](../configuration/oneway-transmit.md).

## Roof window travel speed

A VELUX control pad moves a window with a short command that carries no speed, and the window
travels at its own speed. Without a `travel_speed:` key the hub sends the same short command, so the
window moves alike from the pad and from the hub: a full travel of one roof window took 44.5 s.
Set `travel_speed: fast` on the window's cover for its fast speed, 26.5 s and audibly louder, or
`silent` for the slowest, about 65 s (issue #205); see
[Travel speed](../configuration/cover.md#travel-speed).

Windows differ here. A window in another installation answered both speed profiles and a numeric
speed with result code 5 (parameter unknown) and still moved to the requested position (issue #242). On such
a window `travel_speed:` changes nothing, and the hub logs one warning per device and boot.

## Rain protection

A VELUX window with a wired rain sensor limits its own opening while it rains and then refuses to
open past its ventilation position. The rain sensor talks only to the window, so the hub learns
about rain only by asking. Set `rain_sensor_poll_interval` on the window's cover to read the
window's opening limit on a schedule; the hub then generates a `<Cover Name> Rain sensor` binary
sensor that is on while the window's minimum limit is 89 % or more:

```yaml
cover:
  - platform: home_io_control
    name: "Roof Window"
    io_device_id: "123ABC"
    io_device_type: window_opener
    rain_sensor_poll_interval: 15min
```

This is hardware-validated on a VELUX INTEGRA roof-window actuator with a wired rain sensor (issue
#98). On a CVP 060090 flat roof window the sensor followed real rain in both directions, the start
and the end of the rain ([issue #272](https://github.com/laberning/home_io_control/issues/272)).
The reading is as fresh as the interval and uses transmit time on a shared band, so pick the
interval with [Polling for rain](../configuration/cover.md#polling-for-rain). VELUX KLF 200 API
specification v3.18 (section 8.1) describes the same arrangement: a gateway learns of rain only by
asking the window. Only a VELUX window is validated for this reading; on another manufacturer's device the
Rain sensor is experimental.

During an override the sensor keeps showing rain, whether the user opened the window with the remote or the hub did
with `open_in_rain_device`; [Polling for rain](../configuration/cover.md#polling-for-rain) says how, and that this has
not run on hardware yet.

### How it relates to Active Issue

The two entities answer different questions and work independently:

- **Rain sensor** says the window reports an opening limit right now.
- **Active Issue** shows `LIMITATION_BY_RAIN` while the last move was ordered by the rain sensor,
  or while an `open` stops short soon after the window last reported the rain sensor. The hub works
  this out from the status replies it already reads, with no extra radio traffic, so it only updates
  on the next command or status poll. It clears after the next `open` that reaches its target.

Other signs of a rain closure, without the poll:

- **Last Command Source** shows `rain_sensor(0x02)` after a poll that follows a rain closure.
- The cover stops at the ventilation position (about 93 % closed on the INTEGRA window that
  reported this, fully closed on a CVP 060090) instead of opening fully.
- The action [`force_open_device`](../configuration/actions.md#force_open_device) does not lift
  the rain protection: a CVP 060090 answered it with result code 9 and stayed closed.
- To open a window with a rain sensor while it rains, use
  [`open_in_rain_device`](../configuration/actions.md#open_in_rain_device), which sends the two commands
  of the KLR 200 remote's rain override. A CVP 060090 opened to 50 % on it and closed again by itself
  after about 15 minutes (issue #272, corpus `velux_window_exchange_rain_override_by_hub`). It needs
  `io_subtype: 1` on the window's cover (a window with an integrated rain sensor, as Scan Paired
  Devices reports it).

The same read is available once as the `limitation` [diagnostic probe](../diagnostic-probes.md),
for checking what a window reports without enabling the sensor.
Field data comes from issue #98.

A rain closure moves the window without telling the hub, so the cover keeps its old position
until something reads it; so does a KLR 200 command the hub did not overhear. Set
`status_refresh_interval` on the window's cover to read it at rest on a schedule; see
[Refreshing the status at rest](../configuration/cover.md#refreshing-the-status-at-rest).

## Evidence

Corpus captures across the family: 5 for the INTEGRA roof-window actuator (probe replies, a dry and a
rain-limited limitation read, and private-function sweeps dry and in the rain state, from issue #98),
1 for a KLF 200 gateway polling nine devices at 868 MHz (issue #98), 1 for the successful KLR 200 key extraction (node `810BAB`, issue #80), 2 for a KLR 300 extraction and the node verification round after it (node `E2D1FF`, a community tester),
4 for the KIG 300 hub (node `BEFEDB`), 3 for KLR200 ↔ KUX100 bridge traffic, 3 for the KLI 310
and KLI 313 remotes, and 6 for the SSL solar roller shutter (a TaHoma pairing it; this hub pairing it,
with the long preamble ignored and the short one answered; a set-position ack; a stop and status
polls that go unanswered while it moves).
One more capture holds five type 4/1 windows answering keyed roll-calls, received with another controller's
receiver (issue #242).
On the same installation this component read position and limitation status from all five windows. One
moved from 39 % open to 31 % and back, and the window reported stopped at each target (issue #242).
Two captures hold the rain override of a CVP 060090 flat roof window, once from its KLR 200 remote and once from
the hub with the window's replies (issue #272).
One capture holds the status polls of a whole close of a DSL blind (`velux_dsl_statuspoll_close_with_remaining_time_predicted_end_read_sx1262`, issue #57).

Field reports: #17 (SML discovery), #74 (SML roller shutter, KLI 312 blind and FSC pleated blind 1W enrollment, SSS awning over 1W and two-way), #80 (KLR 200 extraction), #87 (roll-call preamble), #95 (MSU
screen stop), #98 (INTEGRA probes), #112 and #114 (SSL solar roller shutter), #195 (KLF 200 extraction), #205 (roof window travel speed), #57 (mains-wired roller shutters, four DSL solar blackout blinds two-way), #230 (SML two-way pairing, shutters queued on one KUX 110), #240 (two SSL shutters behind a KLR 200 key), #241 (identify on a type 4/1 window), #242 (KLR 100 Copy system, five type 4/1 windows driven by this component), #249 (CVP roof windows behind a KLI 311), #272 (a CVP flat roof window two-way under a KLR 200 key), #301 (an SSL shutter that stopped answering on a low battery).

## See also

- [Key extraction](../key-extraction.md)
- [Scan Paired Devices](../scan-paired-devices.md)
- [Troubleshooting](../troubleshooting.md#commands-are-ignored-mid-motion)
