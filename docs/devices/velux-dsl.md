# VELUX DSL solar blackout blind
<!-- doxygen-label: dev_velux_dsl -->

A solar blackout blind for VELUX roof windows, delivered with a KLI 312 wall switch. The hub pairs
it two-way after a Gear press on that wall switch and then reads its position and battery level.
Four DSL MK04 blinds are confirmed by one reporter on a Heltec V4.3 (SX1262), a second reporter runs a
DSL MK06, and a third runs three DSL blinds with the key of a KLR 100 (both reported).
The blind also runs one-way (1W) as an enrolled remote, without position feedback.

## What works

| Capability | Status |
|---|---|
| Discover & Pair after Gear on its KLI 312 | ✅ Confirmed (one reporter, four MK04); 📣 reported on an MK06 |
| Through the key of a KLR 100, then Scan Paired Devices | 📣 Reported: three blinds on a XIAO ESP32-C6 with a Wio-SX1262, issue #335 |
| Open, close, set position | ✅ Confirmed |
| Position during the move and at its end | ✅ Confirmed |
| Battery level (`battery: true`) | ✅ Confirmed |
| Favourite position, stop mid-travel | 📣 Reported on the MK06 |
| Sun level | ❌ The blind answers the request with "command unknown" |
| Open, close, stop over 1W | 📣 Reported on the MK06 (issue #279) |

## Pairing a DSL blind

1. Press the **Gear** button on the blind's KLI 312 for about 1 second.
2. Press **Discover & Pair** on the hub.
3. Paste the printed block into your YAML and reflash.

No tuning is needed. Never press Pair on the KLI after Gear: Gear followed by Pair deletes every
product from that wall switch.

If a blind does not pair, reset it and pair it with its KLI 312 again, then
repeat the steps. One of the four blinds paired only after that.

If a KLR 100 already runs the blind, take the key from the pad instead
([Key extraction](../key-extraction.md)) and press **Scan Paired Devices**. The pad keeps working
beside the hub (issue #335).

## Configuration

```yaml
cover:
  - platform: home_io_control
    name: "Bedroom blind"
    io_device_id: "A1B2C3"
    io_device_type: "vertical_interior_blind"
    low_power: true
    battery: true
```

`battery: true` sends nothing extra over the radio: it publishes the level the blind already
reports in its status replies. Leave `sun_level_poll_interval` out, because every poll wakes the
blind and the blind refuses the request.

### Over 1W, when you would rather not pair two-way

```yaml
home_io_control:
  oneway_controllers:
    - id: velux_blind
      io_device_type: interior_venetian_blind
      manufacturer: velux
      execute_broadcast: all
      enrollment: true
      enrollment_classes: [vertical_interior_blind, interior_venetian_blind]
      low_power: true
      commands: [open, close, stop]
```

[Enrolling the hub as a 1W remote](../oneway-enrollment.md) has the steps.

## Limits

- **Over 1W, the blind needs `low_power: true` to start from rest.** Without it, stop and a change
  of direction work on the first press, because a moving blind is awake, while a start from rest
  takes several presses (issue #279).
- **No sun level.** A solar panel that charges the battery does not make the blind report the sun.

## Evidence

- Issue #57: four DSL MK04 two-way on a Heltec V4.3 (SX1262). Corpus
  `velux_dsl_statuspoll_close_with_remaining_time_predicted_end_read_sx1262` holds the status reads
  of a whole close.
- Issue #279: a DSL MK06 over 1W and two-way, on an ESP32 with a hand-wired Wio-SX1262.
- Issue #335: three DSL blinds, size not reported, with the key and `node_id` of a KLR 100.
- Issue #74: interior blinds behind a KLI 312 over 1W (blind model not reported).

## See also

- [VELUX INTEGRA and the KLR/KLF/KUX family](velux-integra.md): the other VELUX products
- [Battery level](../configuration/cover.md#battery-level)
- [Sun level and battery level](../configuration/cover.md#sun-level-and-battery-level)
