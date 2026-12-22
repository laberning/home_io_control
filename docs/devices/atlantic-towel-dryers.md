# Towel dryers of the Atlantic group: Alutu, Allure 3 G, Symphonik
<!-- doxygen-label: dev_atlantic_towel_dryers -->

Connected towel dryers sold as Sauter and Thermor. The hub sets their mode, target, boost and drying
run and reads them back, as on the [Atlantic Adelis](atlantic-adelis.md), and each is declared with
`io_model: towel_dryer`. The Sauter Alutu is confirmed, the Thermor Allure 3 G is confirmed for its
weather display and clock, and the Thermor Symphonik is reported, with its extra sensors untested. A
Thermor Riviera 2 is reported too, see [Thermor Riviera 2](#thermor-riviera-2).

## What works

| Capability | Sauter Alutu 1750W | Thermor Allure 3 G | Thermor Symphonik |
|---|---|---|---|
| Mode and target | ✅ Confirmed | Not reported | 📣 Reported (target) |
| Boost and drying run | ✅ Confirmed | Not reported | 📣 Reported (boost) |
| Boost and drying lengths | ✅ Read | Not reported | 📣 Read; setting them is [experimental and untested](../configuration/climate.md#setting-the-durations) |
| Time left of a boost or drying run | ✅ Confirmed with `status_poll_interval: 60s` | Not reported | Not reported |
| Energy total | ✅ Matches the dryer's display | Not reported | Read; not compared with the display |
| Weather display ([`weather_*`](../configuration/climate.md#weather-display-of-a-towel-dryer)) | Not reported | ✅ Confirmed with the vendor bridge switched off | Not reported |
| Clock from the hub ([`sync_clock:`](../configuration/climate.md#setting-the-clock-of-a-heater)) | Experimental and untested | ✅ Confirmed: it held for more than 13 hours | Experimental and untested |
| Presence sensor ([`occupancy:`](../configuration/climate.md#presence-sensor-of-a-towel-dryer)) | Not reported | Not reported | Experimental; no read with someone in the room is reported |
| Humidity, room temperature, light level ([details](../configuration/climate.md#room-sensors-of-a-towel-dryer)) | Not reported | Not reported | Experimental; not compared with a hygrometer and a thermometer |

## Thermor Riviera 2

A Thermor Riviera 2 paired with Discover & Pair and is declared with `io_model: towel_dryer`. Its climate entity,
boost, boost and drying durations, energy, heating level and remaining time work. Presence reads clear, which the
reporter expects without a presence sensor, and humidity and room temperature stay unknown, as on a dryer without
room sensors. It answers the product number `E725008`,
so Discover & Pair names the model in the block it prints
([issue #334](https://github.com/laberning/home_io_control/issues/334)).

## Pairing a towel dryer of this family

- **Sauter Alutu, Thermor Symphonik, Thermor Riviera 2:** open the pairing entry of the dryer's connectivity menu and
  press Discover & Pair. The dryer hands over its key:
  [Pairing an Atlantic, Thermor or Sauter heater](../pairing-heaters.md).
- **Thermor Allure 3 G on a Cozytouch bridge:** the dryer holds the key of its Cozytouch
  installation. Give its entry that key and its address:
  [The other heaters of the same Cozytouch installation](../pairing-heaters.md#the-other-heaters-of-the-same-cozytouch-installation).

Bring the board close for the pairing. The first attempt on an Alutu failed at about -85 dBm and
worked once the board was moved closer.

## Configuration

```yaml
climate:
  - platform: home_io_control
    name: "Bathroom towel dryer"
    io_device_id: "A1B2C3"
    io_device_type: "electrical_heater"
    io_subtype: 1
    io_model: towel_dryer
    system_key: !secret bathroom_towel_dryer_key
    status_poll_interval: 60s
    energy:
      name: "Energy"
    boost_duration:
      name: "Boost duration"
    drying_duration:
      name: "Drying duration"
```

`status_poll_interval: 60s` makes the time left of a boost or drying run count down in steps of a
minute. With the default the countdown moves every five minutes.

## What you get in Home Assistant

The card of a towel dryer: [Towel dryers](../heating.md#towel-dryers) lists its modes and presets.

## Limits

- **Boost and drying do not start while the dryer is off** (Alutu). Switch it to a heating mode
  first.
- **A running Cozytouch bridge overwrites what the hub writes** (Allure 3 G). It sends the weather
  forecast again at its next send and sets the clock itself. Use the weather entities and
  `sync_clock:` on a dryer whose bridge is switched off.
- **The Symphonik's extra sensors are untested.** Its presence, humidity, temperature and light
  level sensors are offered as experimental entities.

## Help confirm this product

On a Symphonik, these reports are missing: the energy total compared with the display, a read of
the presence sensor while someone is in the room, and the humidity and temperature compared with a
hygrometer and a thermometer. [Reporting unsupported devices](../contributing.md#reporting-unsupported-devices)
says how to report.

## Evidence

- Issue #262: two Sauter Alutu 1750W on a Heemol LoRa V3 (SX1262).
- Issue #285: one Thermor Allure 3 G on an SX1262 board beside a Cozytouch bridge.
- Issue #263: one Thermor Symphonik, right-hand version, on an SX1276 board.
- Issue #334: one Thermor Riviera 2 on a Heltec V3 (SX1262), paired with Discover & Pair.

## See also

- [Atlantic Adelis](atlantic-adelis.md): the towel dryer with the most detail
- [Heating and climate](../configuration/climate.md)
- [Supported devices](../supported-devices.md)
