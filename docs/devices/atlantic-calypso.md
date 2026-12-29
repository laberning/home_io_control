# Atlantic Calypso Connecté water heater
<!-- doxygen-label: dev_atlantic_calypso -->

A heat-pump water heater with an electric backup element, sold by Atlantic. It speaks IO-Homecontrol
two-way, so the hub reads its water temperature, target, mode, what is heating and its energy, and
sets the target and the mode, and starts and ends a boost and the away mode.
Three units are reported: in [issue #198](https://github.com/laberning/home_io_control/issues/198) a 200 L one on an
SX1276 board and a 250 L one on an SX1262 board, whose owner reported readings only, and in
[issue #341](https://github.com/laberning/home_io_control/issues/341) a second 250 L one, driven by
firmware adapted from this project; see [Water heaters](../configuration/water-heater.md) for the options.

## What works

| Capability | Status |
|---|---|
| Discover & Pair | ✅ Reported; the heater accepts the key push |
| Water temperature | ✅ Read in every state |
| Target temperature | ✅ Read: 54 °C and 62 °C match the display |
| Mode read-back (automatic / manual ECO on / manual ECO off) | ✅ Read; follows the display |
| Heat pump and electric element running | ✅ Read idle, with the heat pump running, and during a boost |
| Boost duration register | ✅ Reads 1 during a boost started on the display and 0 after it |
| Boost and away state | ✅ Read from the heater's operating-mode word; a boost started on the display shows in Home Assistant |
| Starting and ending a boost from Home Assistant | ✅ Sets the operating mode with a duration of 1; boost on and off work on the heater |
| Energy since installation | ✅ Read; matches the display's "since start" total |
| `heat_pump_hours:` and `electric_backup_hours:` | ✅ Read: the heat pump's and the element's operating hours, two counts of one register ([issue #198](https://github.com/laberning/home_io_control/issues/198)) |
| `air_temperature:` | ✅ Read: the air the heat pump draws in ([issue #198](https://github.com/laberning/home_io_control/issues/198)) |
| `evaporator_temperature:` | ✅ Read: the probe at the evaporator, which falls while the heat pump runs ([issue #198](https://github.com/laberning/home_io_control/issues/198)) |
| `tank_size:` | ✅ Read: 200 L and 250 L on the two Connecté units ([issue #198](https://github.com/laberning/home_io_control/issues/198)), 100 L on the [wall-mounted heater](#the-wall-mounted-calypso-v2) |
| `anti_legionella:` | ✅ Read: the cycles a month; the number matches the setting of the Connecté ([issue #198](https://github.com/laberning/home_io_control/issues/198)) and of the [wall-mounted heater](#the-wall-mounted-calypso-v2) |
| `clock_difference:`, the heater's clock against the hub's time | ✅ Read: the clock register answers with its weekday as `FF` ([issue #198](https://github.com/laberning/home_io_control/issues/198)); see [The clock of a water heater](../configuration/water-heater.md#the-clock-of-a-water-heater) |
| Clock from the hub (`sync_clock:`) | ⚠️ Experimental and untested: read first, written only when more than a minute off |
| `heating_slots:` and `operating_range:` | ⚠️ Both read ([issue #198](https://github.com/laberning/home_io_control/issues/198)), and the slots match the display of the [wall-mounted heater](#the-wall-mounted-calypso-v2) too; writing is experimental and untested on the Connecté, and works on the wall-mounted heater. See [Heating slots and operating range](../configuration/water-heater.md#heating-slots-and-operating-range) |
| Setting the target from Home Assistant | ✅ Works for the heater's own temperature steps; see [Choosing a target](#choosing-a-calypso-target) |
| Changing the mode from Home Assistant | ✅ The display follows all three modes |
| Holiday absence | ✅ Read: the heater reports no target and the heat pump stops; the card shows no target |
| Holiday days left | ✅ Read: register `0x05` counts the days still to run (`FF` for a holiday with no end date); logged at DEBUG ([issue #198](https://github.com/laberning/home_io_control/issues/198)) |
| Starting and ending the holiday mode from Home Assistant | ✅ The card's away mode; runs until turned off; away on and off work on the heater |
| Switching the heater off | ❌ Not offered: no off state has been seen |

## Configuration

```yaml
water_heater:
  - platform: home_io_control
    name: "Hot water"
    io_device_id: "F9CF0F"
    io_device_type: domestic_hot_water
    system_key: !secret calypso_key   # only when the heater holds a key of its own
    # Optional companions:
    energy:
      name: "Hot water energy"
    heat_pump_running:
      name: "Hot water heat pump"
    electric_backup_running:
      name: "Hot water electric backup"
    heating_source:                   # a text sensor
      name: "Hot water heating source"
    heat_pump_hours:
      name: "Hot water heat pump hours"
    electric_backup_hours:
      name: "Hot water electric backup hours"
    air_temperature:
      name: "Hot water air temperature"
    evaporator_temperature:
      name: "Hot water evaporator temperature"
    tank_size:
      name: "Hot water tank size"
    anti_legionella:                  # cycles a month
      name: "Hot water anti-legionella cycles"
    boost:                            # a switch
      name: "Hot water boost"
```

`io_device_type: domestic_hot_water` is required on this platform. Discover & Pair and Scan Paired
Devices print a `water_heater:` block with it.

## What you get in Home Assistant

The display's AUTO, manual with ECO on and manual with ECO off are the card's `eco`, `heat_pump` and
`performance`. [Heat-pump water heaters](../heating.md#heat-pump-water-heaters) has the table, what
heats in each mode, and why the card shows no target in `eco`.

## Choosing a Calypso target

The heater accepts only its own fixed targets, one per number of showers on its display. Set one of
them. The 200 L unit rounds a value between two steps up to the next step and never goes above the
maximum of its mode ([issue #198](https://github.com/laberning/home_io_control/issues/198)). The known steps:

| Showers, 200 L | Showers, 250 L | Target |
|---|---|---|
| 3 | 5 | 50 °C |
| 4 | 6 | 54 °C (a 250 L heater reports 53.5 °C) |
| 5 | 7 | 62 °C, with ECO off only |

On a 250 L heater choose 54 °C: the card then shows the 53.5 °C that the heater reports. Its steps of
6 and 7 showers are confirmed ([issue #341](https://github.com/laberning/home_io_control/issues/341)); the one of
5 showers is from the manual.

The heater's manual lists every step for each tank size. The card offers 20 to 62 °C in 1 °C steps,
so pick a listed value there.

## Starting a boost or away mode

The `boost:` option creates a switch. Turn it on to start a boost and off to end it. The card's away
mode starts and ends the heater's holiday mode, which runs until you turn it off. Both are set through
the heater's operating-mode setting; turning either off ends both. The switch and the card show what
the heater reports, read back right after each change and at every poll, so they stay off if the heater
does not take the setting. The switch writes nothing when the board restarts, so a reboot does not end
a running boost. Details: [Boost and away](../configuration/water-heater.md#boost-and-away).

## What each value is

- **Current temperature** is the water temperature at the tank's probe, in tenths of a degree.
- **Target temperature** is what the heater reports in its status reply, between 20 and 62 °C. During
  a holiday absence the heater reports a main parameter of 0, the bottom of that range, which is no
  target: the card shows none, and a target set from Home Assistant then is not sent.
- **Energy** is the energy the heater has used since it was installed, in kWh, counted up by the
  heater. It fits the Home Assistant energy dashboard.
- **Heat pump running** is on while the compressor runs, **electric backup running** while the electric
  element heats (seen during boost only).
- **Heat pump hours** and **electric backup hours** count the hours each has run, in whole hours.
- **Air temperature** is the air the heat pump draws in; **evaporator temperature** is the probe at the evaporator.
  It read 10.7 °C with the heat pump idle and 7.8 °C while it ran
  ([issue #198](https://github.com/laberning/home_io_control/issues/198)), so a falling value tells you the
  heat pump works. This heater answers the register of the top of the tank empty; `top_temperature:` is the
  [Split V2's](atlantic-calypso-split.md).
- **Boost** and **away** are on while the heater's operating-mode word says so. Its boost and away
  duration registers are read and logged, but they do not decide the state.

The hub polls the heater every five minutes by default: one status read and six register reads,
each answered in about 10 ms. The air temperature and the evaporator temperature add one read each where you declare
them, and the two operating hours sensors one read together. At the first poll the hub also reads the heater's brand
letter and logs it once:

```text
Device F9CF0F reports hot water brand 'A' (0x41)
```

## The wall-mounted Calypso V2

One wall-mounted Calypso V2 is reported, next to a Cozytouch bridge whose key the hub took
([issue #313](https://github.com/laberning/home_io_control/issues/313)). It reports the same node type and
subtype. Declare it like the Calypso Connecté, **without `io_model`**: the water temperature, the
modes, boost and away work that way. With the heater set to 50 °C its status carries `8EDB`, which is
50.0 °C on this page's target scale.

The hub recognises this heater by its reference, the product number `E722803`. It prints no `io_model` for
it, and the check after boot warns when the entry declares `io_model: calypso_split` while the heater answers
this number.

Thermor sells the same heater as the Aeromax VM100. One paired with Discover & Pair on the first try, answered
the same product number and works with the same declaration
([issue #309](https://github.com/laberning/home_io_control/issues/309)). Its owner checked it against the display:

- The water, air and evaporator temperatures match, and the anti-legionella cycles read 0 with the setting off.
- 55 °C from the hub switches the display to two showers.
- The display's AUTO, manual with ECO on and manual with ECO off are `eco`, `heat_pump` and `performance`, as on the
  Connecté, and a mode set from the hub reaches the heater.
- The heater takes 62 °C only in `performance`; the display then shows manual, three showers and 62 °C. In the other
  modes it answers a higher target with 55 °C.
- It keeps the operating ranges `time_slots`, `element_time_slots` and `around_the_clock` when the hub writes them, and
  keeps its range when the hub writes `off_peak` or `element_off_peak`.

Boost works from the hub: the display shows a spiral symbol and a target of 62 °C, and says the boost stops by
itself after 24 hours, or at once when you press OK. Switching boost off from the hub puts the target back to 50 °C. Away works
too: the display shows away until a date that is not programmed, and OK stops it. The display can set a return date,
but the hub's away runs until you turn it off
([issue #309](https://github.com/laberning/home_io_control/issues/309)).

`io_model: calypso_split` is for the [split model](atlantic-calypso-split.md) and not for this heater: its
target stays empty and the top temperature has no probe behind it. The default declaration offers the operating
hours, the air temperature and the evaporator temperature, and the reporter's display agreed with the values the
heater sent: the hours, the air temperature and 17.2 °C at the evaporator, with -6.7 °C as its lowest and
42.9 °C as its highest value ([issue #313](https://github.com/laberning/home_io_control/issues/313)). The heater's
display calls this probe the evaporator; its value falls while the heat pump runs and rises again when a cycle
stops. The tank size, the anti-legionella cycles and the heating slots the hub reads match this heater too
([issue #313](https://github.com/laberning/home_io_control/issues/313)).

The display of this heater sets a first heating slot of at least 4 hours, a second one that is off or at least 2 hours
long, and at least 12 hours in total ([issue #313](https://github.com/laberning/home_io_control/issues/313)). The heater
holds to the 12-hour total for a write from the hub too: an Aeromax VM100 kept 00:00-08:00 and 14:00-18:00 and
answered writes of 8 to 10 hours in total with its own slots
([issue #309](https://github.com/laberning/home_io_control/issues/309)). Once the hub has read the product number of the heater
after boot, it refuses a total under 12 hours and says so in the log; before that it checks 8 hours only, so keep to
the 12 hours yourself in an automation that runs right after a restart.

A target set from Home Assistant reaches the heater: 55 °C switched its display to two showers. The display of
this 100 L heater offers two steps, 1 shower for 50 °C and 2 for 55 °C. `heat_pump_running:` is on while it heats,
and `electric_backup_running:` went off when the backup was switched off on the display
([issue #313](https://github.com/laberning/home_io_control/issues/313)).

## Help confirm this product

If you own this heater, these answers help:

- What a 250 L heater reports for its 5 shower step (50 °C) and for a value between 54 and 62 °C.
- The full list of targets and shower counts for any other tank size, from the heater's manual.
- What the display shows while a boost or away mode started from Home Assistant runs.
- Which boost durations the display offers.
- What the entities show with the heater switched off.
- What the entities show while a holiday absence runs.

## Evidence

Boost on and off and away on and off from Home Assistant, and a boost started on the display showing in
Home Assistant, are confirmed on an Atlantic Calypso Connecté
([issue #198](https://github.com/laberning/home_io_control/issues/198)). The 250 L target steps, and a boost that
a Cozytouch bridge showed as 1 day, are from
[issue #341](https://github.com/laberning/home_io_control/issues/341).

Corpus captures from issue #198, on an SX1276 board:

- [Register reads in the display's states](https://github.com/laberning/home_io_control/blob/main/tests/corpus/captures/exchange/atlantic_calypso_exchange_register_read.yaml), including the operating hours, the air and the evaporator temperature
- [Reads of the tank size and the anti-legionella setting](https://github.com/laberning/home_io_control/blob/main/tests/corpus/captures/exchange/atlantic_calypso_exchange_tank_size_anti_legionella_read.yaml)
- [The status reads that carry the target](https://github.com/laberning/home_io_control/blob/main/tests/corpus/captures/probe/atlantic_calypso_probe_status_mp_fp.yaml)
- [The status reads that carry the operating-mode capabilities and word](https://github.com/laberning/home_io_control/blob/main/tests/corpus/captures/probe/atlantic_calypso_probe_status_fp_high.yaml)

The design is recorded in
[ADR 0068](../adr/0068-a-domestic-hot-water-device-is-a-water-heater.md) and
[ADR 0081](../adr/0081-a-water-heaters-boost-and-away-travel-in-the-operating-mode-word.md).

## See also

- [Atlantic Calypso Split V2 water heater](atlantic-calypso-split.md)
- [Heaters and water heaters in Home Assistant](../heating.md)
- [Water heaters](../configuration/water-heater.md)
- [Supported devices](../supported-devices.md)
