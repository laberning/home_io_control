# VELUX INTEGRA and the KLR/KLF/KUX family
<!-- doxygen-label: dev_velux_integra -->

The VELUX products the hub works with: roof windows, shutters, blinds and awnings, and the control
pads and gateways that hand over a key. A VELUX house with a KLR or KLF comes onto the hub by key
extraction, with nothing reset. A product with only its KLI wall switch pairs two-way after a Gear
press, or takes the hub as one more one-way (1W) remote.

## What works

| Product | Status | Route | Details |
|---|---|---|---|
| INTEGRA roof window, mains | ✅ Confirmed | Key extraction from a KLR 100, KLR 200 or KLF 200, then Scan Paired Devices | [Roof windows](#roof-windows) |
| INTEGRA solar roof window (GGU C04) | 📣 Reported | Key extraction from a KLR 100, then Scan Paired Devices | [Roof windows](#roof-windows) |
| INTEGRA CVP flat roof window | ✅ Confirmed (one reporter) | Key extraction from a KLR 200; 1W enrollment behind a KLI 311 | [VELUX CVP flat roof window](velux-cvp.md) |
| INTEGRA roller shutter, mains-wired | 📣 Reported | Key extraction from a KLR 100 or KLR 200, then Scan Paired Devices | A 230 V installation driven alongside two KLR 200s (issue #57). On one reporter's SX1262 board the shutter answered every test command, 30 closes and 60 opens, and the default reply preamble ([`response_preamble_ms`](../configuration/tuning.md#response_preamble_ms)) did as well as a longer one. Another reporter's shutter missed commands on an earlier version, with no newer report (issue #87) |
| SSL solar roller shutter | ⚠️ Partial | Discover & Pair after Gear on its KLI 313 or after a motor-side reset, or the key of a KLR 200 or KLR 100 | [VELUX SSL solar roller shutter](velux-ssl.md) |
| SML electric roller shutter | ✅ Confirmed over 1W; 📣 reported two-way | 1W enrollment, or Discover & Pair after Gear on its KLI 310 | [SML electric roller shutter](#sml-electric-roller-shutter) |
| DSL solar blackout blind | ✅ Confirmed (one reporter) | Discover & Pair after Gear on its KLI 312, or 1W enrollment | [VELUX DSL solar blackout blind](velux-dsl.md) |
| Interior blinds behind a KLI 312, model not reported | ✅ Confirmed over 1W | 1W enrollment with two enrollment classes | [Enrolling the hub as a 1W remote](../oneway-enrollment.md) |
| SSS solar blackout awning | 📣 Reported | Discover & Pair after Gear on its KLI 313, or 1W enrollment | [SSS solar blackout awning](#sss-solar-blackout-awning) |
| FSC solar pleated blind (PK10) | 📣 Reported | 1W enrollment; Discover & Pair got no answer | [FSC solar pleated blind](#fsc-solar-pleated-blind) |
| MSU 100100 solar awning screen | 📣 Reported (one owner) | Not recorded | `low_power: true`. Open and close work; `stop` mid-travel is reported to work (issue #95) |
| INTEGRA SOLAR blinds | 📣 Reported | Key extraction from a KLR 100, then Scan Paired Devices | `low_power: true`, `battery: true`. Open, close and position on three interior blinds, model not reported (issue #335). No capture |

The control pads and gateways that hand over a key are listed with their status in
[Hubs you can take a key from](../supported-devices.md#hubs-you-can-take-a-key-from).

## Which route for which VELUX product

| Your installation | Route |
|---|---|
| A KLR 100, KLR 200, KLR 300 or KLF 200 controls the products | [Key extraction](../key-extraction.md), then [Scan Paired Devices](../scan-paired-devices.md). Every product that holds the key answers with a ready-to-paste block |
| Only a KLI wall switch, and the product is an SSL shutter | Discover & Pair after a Gear press on the KLI 313; a motor-side reset is the fallback: [VELUX SSL solar roller shutter](velux-ssl.md) |
| Only a KLI wall switch, and the product is an SML shutter, a DSL blind or an SSS awning | Discover & Pair after a Gear press on the KLI; the settings are under [SML](#sml-electric-roller-shutter), [VELUX DSL](velux-dsl.md) and [SSS](#sss-solar-blackout-awning) |
| Only a KLI wall switch, and the product never answers Discover & Pair | [1W enrollment](../oneway-enrollment.md): open, close and stop without status |

On a KLF 200, the search can end with "No product was found" without taking the hub. Press it
again while the Recover System Key switch is armed: in issue #195 it took several searches, and
Scan Paired Devices then found all the reporter's motors.

## Roof windows

A mains INTEGRA roof window is confirmed with open, close, position and the Ventilation Position
button. A second installation of five type 4/1 windows (factory name "Window operator") was found
in one Scan Paired Devices run under a key copied from a KLR 100; the hub read their positions and
moved one (issue #242). Three solar windows (GGU C04) work the same way with `io_subtype: 1`,
`low_power: true` and `battery: true`: open, close, position and the Ventilation Position button, and
the rain sensor on the one window that polls it (issue #335).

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

A type 4/1 window answers the sun level and battery level requests with "command unknown",
reported with another controller (issue #242).

### Roof window travel speed

A VELUX control pad moves a window with a short command that carries no speed, and the window
travels at its own speed. Without a `travel_speed:` key the hub sends the same short command, so the
window moves alike from the pad and from the hub: a full travel of one roof window took 44.5 s.
Set `travel_speed: fast` on the window's cover for its fast speed, 26.5 s and audibly louder, or
`silent` for the slowest, about 65 s (issue #205); see
[Travel speed](../configuration/cover.md#travel-speed).

Windows differ here. A window in another installation answered both speed profiles and a numeric
speed with result code 5 (parameter unknown) and still moved to the requested position (issue #242).
Whether its speed changed was not measured. The hub logs one warning per device and boot for such a
window; time a full travel with `silent` to see whether `travel_speed:` does anything on yours.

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

This is confirmed on a VELUX INTEGRA roof-window actuator with a wired rain sensor (issue
#98). On a CVP 060090 flat roof window the sensor followed real rain in both directions, the start
and the end of the rain ([issue #272](https://github.com/laberning/home_io_control/issues/272)).
The reading is as fresh as the interval and uses transmit time on a shared band, so pick the
interval with [Polling for rain](../configuration/cover.md#polling-for-rain). VELUX KLF 200 API
specification v3.18 (section 8.1) describes the same arrangement: a gateway learns of rain only by
asking the window. Only a VELUX window is confirmed for this reading; on another manufacturer's device the
Rain sensor is experimental.

During an override the sensor keeps showing rain, whether the user opened the window with the remote or the hub did
with `open_in_rain_device` (when the window kept to its rain limit on the normal open); a CVP 060090 confirmed both
([issue #272](https://github.com/laberning/home_io_control/issues/272)), and
[Polling for rain](../configuration/cover.md#polling-for-rain) says how it works.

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
  the rain protection: a CVP 060090 answered it with result code 9 and stayed closed. The hub refuses
  it for a window with a rain sensor and names `open_in_rain_device`.
- To open a window with a rain sensor in any weather, use
  [`open_in_rain_device`](../configuration/actions.md#open_in_rain_device). It opens a window fully when
  the window takes a normal open; one that answers with result code 9 gets the two commands of the KLR 200
  remote's rain override. A CVP 060090 opened to 50 % on those and closed again by itself
  after about 15 minutes (issue #272, corpus `velux_window_exchange_rain_override_by_hub`); in dry weather it took
  the normal open and opened fully. The action needs
  `io_subtype: 1` on the window's cover (a window with an integrated rain sensor, as Scan Paired
  Devices reports it).

The same read is available once as the `limitation` [diagnostic probe](../diagnostic-probes.md),
for checking what a window reports without enabling the sensor.
Field data comes from issue #98.

A rain closure moves the window without telling the hub, so the cover keeps its old position
until something reads it; so does a KLR 200 command the hub did not overhear. Set
`status_refresh_interval` on the window's cover to read it at rest on a schedule; see
[Refreshing the status at rest](../configuration/cover.md#refreshing-the-status-at-rest).

## SML electric roller shutter

The mains-powered SML takes either route. 1W enrollment gives open, close and stop without
status, as described in [Enrolling the hub as a 1W remote](../oneway-enrollment.md). Two-way pairing, reported by one user
on an SX1262 board (issue #230), gives status, position and a working stop mid-travel as well.

**Two-way pairing.** The reporter of issue #230 paired with `pairing_discovery_preamble_ms: 7`
alone (32 bytes, 6.7 ms on their board); the default, which is also short, was not tried, and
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

## SSS solar blackout awning

One reporter runs SSS awnings both ways on an SX1262 board (issue #74).

- **Two-way:** press Gear on the KLI 313, then Discover & Pair, with
  `pairing_discovery_preamble_ms: 7` and no reset. The awning reports itself as `roller_shutter`.
  Open, close, stop mid-travel, set position, status and battery level work, and the KLI keeps
  working. Two SSS behind one KLI 313 pair one after the other: Gear and Discover & Pair once per
  awning.
- **Over 1W:** an identity with `io_device_type: vertical_exterior_awning`, `manufacturer: velux`,
  `execute_broadcast: all` and `low_power: true`. Open, close and stop work, and a one-way cover
  follows the KLI 313. The awning moved up, not down, at the end of enrollment.

## FSC solar pleated blind

One reporter runs an FSC PK10 over 1W with a KLI 312 on a Heltec V4.2 (issue #74). Discover & Pair
got no answer, not even after a factory reset.

- **The blind takes one new control after a reset.** Reset the blind, pair its KLI, press Gear on
  the KLI for 1 second, wait for the ready sequence (about 45 seconds) to end, then press Enroll:
  the KLI first, then the hub.
- **Set `enrollment_classes: [vertical_interior_blind, interior_venetian_blind]` and
  `low_power: true`.**
- **A command a few seconds after a stop was sometimes ignored** while the motor went back to
  sleep. The reporter cured it with a longer wake-up copy:
  [`low_power_wake_ms`](../configuration/tuning.md#low_power_wake_ms), 510 ms by default
  ([ADR 0115](../adr/0115-a-low-power-one-way-wake-up-lasts-the-hubs-wake-up-duration.md)).
- **A one-way cover with a `timed` slider** showed 48 % for 50 %.

## Limits

- **A solar or battery product needs `low_power: true` for directed commands; a mains product runs
  without it.** Solar and battery devices sleep between commands, and without the option the hub
  addresses them with the wrong preamble. Mains-wired windows report themselves as always alive and
  answer the short preamble (issue #87). `scan_paired_devices` does not consult this property — its low-power pass is
  built specifically to reach a sleeping device and pre-fills `low_power: true` in the
  ready-to-paste snippet when it hears one — but a *directed* command (open/close/stop, status
  polls) still needs the property set to reach the device once it is registered. If a known
  device's scan result shows a `hint:` line, follow
  it: that means the registered YAML and the device's self-reported power class disagree.
- **The KUX 110 powers the products; each KLI pairs with each product directly.** It feeds 24 V DC
  to mains-powered products such as SML roller shutters, and the IO-Homecontrol receiver that the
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
- **A type 4/1 window ends an identify by itself.** The
  [identify actions](../configuration/actions.md#identify_device) end with the default (the
  device's own time, done about 26 s after the request) and with a bounded time, and stop with
  `seconds: 0`. The reporter ran these with their own controller rather than this component, the
  default and the stop once each (issue #241). The window marking reported is GGL-P08, a marking
  rather than a confirmed commercial model.
- **A moving solar product answers only the short start preamble**, which is why a `stop` does not
  land on every attempt: [Commands are ignored mid-motion](../troubleshooting.md#commands-are-ignored-mid-motion).

## Evidence

Corpus captures across the family: 5 for the INTEGRA roof-window actuator (probe replies, a dry and a
rain-limited limitation read, and private-function sweeps dry and in the rain state, from issue #98),
1 for a KLF 200 gateway polling nine devices at 868 MHz (issue #98), 1 for the successful KLR 200 key extraction (node `810BAB`, issue #80), 2 for a KLR 300 extraction and the node verification round after it (node `E2D1FF`, a community tester),
4 for the KIG 300 hub (node `BEFEDB`), 3 for KLR 200 ↔ KUX 100 bridge traffic, 3 for the KLI 310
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
screen stop), #98 (INTEGRA probes), #112 and #114 (SSL solar roller shutter), #195 (KLF 200 extraction), #205 (roof window travel speed), #57 (mains-wired roller shutters, four DSL solar blackout blinds two-way), #230 (SML two-way pairing, shutters queued on one KUX 110), #240 (two SSL shutters behind a KLR 200 key), #241 (identify on a type 4/1 window), #242 (KLR 100 Copy system, five type 4/1 windows driven by this component), #249 (CVP roof windows behind a KLI 311), #272 (a CVP flat roof window two-way under a KLR 200 key), #301 (an SSL shutter that stopped answering on a low battery), #335 (three solar roof windows and three solar interior blinds, key from a KLR 100), #336 (five SSL shutters of two owners after Gear on their KLI 313).

## See also

- [VELUX SSL solar roller shutter](velux-ssl.md), [VELUX DSL solar blackout blind](velux-dsl.md),
  [VELUX CVP flat roof window](velux-cvp.md): the products with a page of their own
- [Key extraction](../key-extraction.md)
- [Scan Paired Devices](../scan-paired-devices.md)
- [Enrolling the hub as a 1W remote](../oneway-enrollment.md)
