# Somfy WireFree io solar roller shutter
<!-- doxygen-label: dev_somfy_wirefree -->

A solar roller shutter motor with a battery, sold as WireFree io, with an Amy 1 Modes io wall
switch. The hub pairs it two-way and reads its position. Four motors are reported by one owner on
a Heltec V4.3 (SX1262), each paired on the first attempt.

> [!NOTE]
> The exact motor model is not known: the label has not been read. It may be the same motor as the
> [RS100 Solar](somfy-rs100.md). If you own one, the model on its label is welcome in
> [issue #282](https://github.com/laberning/home_io_control/issues/282).

## What works

| Capability | Status |
|---|---|
| Discover & Pair | 📣 Reported on four motors, each on the first attempt |
| Open, close, stop, position | 📣 Reported |
| Favorite Position button | 📣 Reported |
| Following its Amy 1 Modes io with `linked_remotes` | 📣 Reported |
| Presses of the Amy as events, with `exposed_senders` | 📣 Reported: one event per press |
| Battery-low sensor (`battery: true`) | 📣 Reported; reads off on all four |
| Sun level and battery percentage | Not tested |

## Pairing a WireFree shutter

1. Move the shutter to about half way.
2. Hold **PROG** on the shutter's Amy 1 Modes io for about 2 seconds and let go at the jog.
3. Press **Discover & Pair** on the hub straight away.

The Amy keeps working afterwards.

## Configuration

```yaml
cover:
  - platform: home_io_control
    name: "Bedroom shutter"
    device_class: shutter
    io_device_id: "A4A4A4"
    io_device_type: "roller_shutter"
    io_subtype: 0
    low_power: true
    battery: true
    status_poll_interval: 2s
    linked_remotes:
      - "B4B4B4"     # the Amy of this shutter
```

Leave `status_refresh_interval` unset on these motors: every refresh wakes the motor with the long
preamble. `status_poll_interval` applies only while the shutter moves, so it costs no battery at
rest.

## Limits

- **A closed shutter does not read 100 %.** All four motors stop at their lower end at 95 to 98 %,
  so Home Assistant shows them a few percent open when they are fully down.
- **A blocked shutter shows `EXECUTION_ERROR`.** One motor stopped a third of the way down in
  frost and reversed a little; Active Issue showed `EXECUTION_ERROR`, and the position showed where
  it came to rest.

## Evidence

Issue #282: four motors with one Amy 1 Modes io each (ref. 5157855B), on a Heltec V4.3 (SX1262).
There is no corpus capture.

## See also

- [Somfy RS100 IO](somfy-rs100.md): the other solar Somfy shutter motor
- [Battery level](../configuration/cover.md#battery-level)
- [Supported devices](../supported-devices.md)
