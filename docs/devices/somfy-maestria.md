# Somfy MAESTRIA+ io
<!-- doxygen-label: dev_somfy_maestria -->

A tubular motor for zip screens, vertical screens and awnings. The hub pairs it two-way, sets its
position and follows it while it moves. Eight motors are confirmed across four reports, on SX1276
and SX1262 boards. The route depends on whether the motor was ever on a Somfy hub.

## What works

| Capability | Status |
|---|---|
| Discover & Pair, for a motor that was never on a two-way hub | ✅ Confirmed on four motors, each on the first attempt |
| Key extraction, for a motor on a Connectivity Kit | ✅ Confirmed on four motors |
| Open, close, stop, set position | ✅ Confirmed |
| Position while moving | ✅ Confirmed |
| Following its Situo remote with `linked_remotes` | ✅ Confirmed; the remote keeps working |
| `travel_speed` | ❌ No effect on the awnings, as on other Somfy motors ([Travel speed](../configuration/cover.md#travel-speed)) |

## Pairing a MAESTRIA+ motor

Pick the route by the motor's history:

| The motor | Route |
|---|---|
| Was never on a TaHoma or Connectivity Kit, only on its remote | [Discover & Pair](../pairing.md#discover--pair): hold PROG on the registered remote for about 2 seconds, let go at the first jog, press Discover & Pair |
| Is on a Connectivity Kit or another two-way hub | [Key extraction](../key-extraction.md), then Scan Paired Devices |

A motor that had been on a Connectivity Kit did not answer Discover & Pair after prolonged effort,
and key extraction worked (issue #103).

## Configuration

```yaml
cover:
  - platform: home_io_control
    name: "Zip screen"
    device_class: shade
    io_device_id: "A1B2C3"
    io_device_type: "vertical_exterior_awning"
    status_poll_interval: 2s
    linked_remotes:
      - "9D6085"     # the Situo of this screen
```

- **Use the type the log prints.** The screens and awnings of the reports are
  `vertical_exterior_awning`, subtype 0.
- **`device_class: shade`** makes the arrows in Home Assistant match a screen that closes from the
  top down.
- **`status_poll_interval`** applies only while the motor moves. A reporter runs `1s`; with many
  covers on one hub, 2 or 3 seconds keeps the radio traffic down:
  [Choosing an interval](../configuration/cover.md#choosing-an-interval).

## Limits

- **`travel_speed` does nothing.** Leave it out.
- **A full run takes about half a minute.** One 3 m by 4 m zip screen closes in about 31 seconds and
  opens in about 33; the motor reports the time that remains while it moves.

## Evidence

- Issue #270: a zip screen with a Situo 1 io Pure II, Discover & Pair on the first attempt, Heltec
  V2 (SX1276).
- Issue #263: three awnings, Discover & Pair on the first attempt, Heltec V2 (SX1276).
- Issue #103: key extraction from a Connectivity Kit, Heltec V3.2 (SX1262).
- Issue #295: three vertical screens after key extraction from a Connectivity Kit, with position
  while moving, Heltec V3.4 (SX1262).

## See also

- [Somfy Sunea IO](somfy-sunea-io.md): the awning motor family next to it
- [Covers](../configuration/cover.md)
- [Supported devices](../supported-devices.md)
