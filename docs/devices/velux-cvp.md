# VELUX CVP flat roof window
<!-- doxygen-label: dev_velux_cvp -->

An electric flat roof window with a built-in rain sensor (CVP 060090). Under the key of its
KLR 200 the hub opens and closes it, sets and reads its position, reads its rain sensor and opens
it in any weather, with the KLR 200's own rain override when the window keeps to its rain limit. One window is confirmed by one reporter on a Heltec V3
(SX1262). Behind a KLI 311 wall switch the window enrolls the hub one-way (1W); commands after
that enrollment are not reported.

## What works

| Capability | Status |
|---|---|
| Key extraction from its KLR 200, then Scan Paired Devices | ✅ Confirmed (one reporter) |
| Open, close, set position, position feedback | ✅ Confirmed |
| Rain sensor (`rain_sensor_poll_interval:`) | ✅ Confirmed: it followed real rain in both directions and reads 100 % when wet |
| Opening in rain with [`open_in_rain_device`](../configuration/actions.md#open_in_rain_device) | ✅ Confirmed ([issue #272](https://github.com/laberning/home_io_control/issues/272)): in dry weather the window took the normal open and opened fully; in rain it refused that with result code 9, opened to 50 % on the override and closed again by itself after about 15 minutes |
| [`force_open_device`](../configuration/actions.md#force_open_device) in rain | ❌ Refused with result code 9; the window stays closed. The hub refuses the action for this window and names `open_in_rain_device` |
| Following the KLR 200 with `linked_remotes` | ✅ Confirmed |
| Entities and a hub action over MQTT, from FHEM | ✅ Confirmed |
| 1W enrollment behind a KLI 311 | 📣 Reported: two windows moved on Enroll; commands afterwards not reported |

## Getting the window onto the hub

- **With a KLR 200:** take the KLR 200's key with [Key extraction](../key-extraction.md), then
  press **Scan Paired Devices**. The window answers with a ready-to-paste block.
- **With only a KLI 311 wall switch:** Discover & Pair got no answer. Hold **Gear** on the KLI 311
  for about 1 second, wait until the window stops moving, then press **Enroll 1W Controller**, with
  `manufacturer: velux`, `io_device_type: window_opener` and `enrollment: true` on the identity:
  [Enrolling the hub as a 1W remote](../oneway-enrollment.md). Enrollment worked at a greater
  distance than control did. Whether a window answers a second enrollment is not known.

## Configuration

```yaml
cover:
  - platform: home_io_control
    name: "Flat roof window"
    io_device_id: "A1B2C3"
    io_device_type: "window_opener"
    io_subtype: 1
    rain_sensor_poll_interval: 60s
    linked_remotes:
      - "B1C2D3"     # the KLR 200
```

- **`io_subtype: 1`** marks a window with an integrated rain sensor, as Scan Paired Devices
  reports it. `open_in_rain_device` needs it.
- **No `low_power:`.** The window is mains-powered.

## Opening the window in rain

A wet rain sensor closes the window and keeps it closed. To open it in any weather, call
[`open_in_rain_device`](../configuration/actions.md#open_in_rain_device). It sends a normal open first;
in dry weather the window opens fully. In rain the window answers with result code 9, and the action sends
the two commands of the KLR 200's own rain override: the window opens to 50 % and closes again by itself
after about 15 minutes. A second open during the override is refused and does not extend it. The Rain sensor
keeps showing rain during an override.

[Rain protection](velux-integra.md#rain-protection) explains the Rain sensor and how it relates to
Active Issue.

## Limits

- **In rain the window closes fully**, not to a ventilation position.
- **`force_open_device` does not lift the rain protection**, and the hub refuses it for this window.

## Evidence

- Issue #272: one CVP 060090 under a KLR 200 key on a Heltec V3 (SX1262), also driven from FHEM
  over MQTT. Corpus `velux_klr200_exchange_rain_override_execute_pair` (the KLR 200's rain
  override) and `velux_window_exchange_rain_override_by_hub` (the hub's, with the window's
  replies).
- Issue #249: two CVP 060090 behind a KLI 311 on a Heltec Wireless Paper V1.2 (SX1262), 1W
  enrollment only.

## See also

- [VELUX INTEGRA and the KLR/KLF/KUX family](velux-integra.md): the other VELUX products
- [Polling for rain](../configuration/cover.md#polling-for-rain)
- [Using the hub over MQTT](../mqtt.md)
- [Using the hub with FHEM](../fhem.md)
