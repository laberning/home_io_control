# Water heaters
<!-- doxygen-label: cfg_water_heater -->

A domestic hot water heater appears as a Home Assistant water heater: the water temperature, the
target temperature and the operating mode, with away for its holiday mode. Optional companions show
the energy used and what is heating, and a switch starts and ends a boost.

**Status:** confirmed on heat-pump water heaters, an
[Atlantic Calypso Connecté](../devices/atlantic-calypso.md), an
[Atlantic Calypso Split V2](../devices/atlantic-calypso-split.md) and an
[Atlantic Explorer V4](../devices/atlantic-explorer-v4.md), and on an electric storage water heater,
the [Sauter Guelma connecté](../devices/sauter-guelma.md).

```yaml
water_heater:
  - platform: home_io_control
    name: "Hot water"
    io_device_id: "F9CF0F"
    io_device_type: domestic_hot_water
```

## Configuration variables:

- `io_device_type` (**Required**): `domestic_hot_water`. The platform sends its reads and writes only
  to a kind that is read as a water heater, so the build refuses an entry without the key or with
  another kind.
- `status_poll_interval` (Optional): How often the heater is read. Default 5 minutes, minimum 60 s.
- `optimistic_state` (Optional, default: `true`): Show what you asked for at once, on the card, the boost switch and the
  heating slots, and take it back when the change does not reach the heater. Set `false` to show only what the heater
  confirmed. See [What a card shows after a command](../heating.md#what-a-card-shows-after-a-command).
- `io_model` (Optional): `explorer_v4` for an
  [Atlantic Explorer V4](../devices/atlantic-explorer-v4.md), with `io_subtype: 0`. It reports the same
  type, subtype, name and brand as a Calypso, so only the YAML can say which it is. The model gives the
  card the heater's 20 to 70 °C target scale, reads its boost field the other way round (2 while a
  boost runs, where a Calypso reports 1) and reads away from its target, which drops to `0000` while
  away. Without it the card shows 46 °C while the display shows 51 °C, the switch shows a boost while
  none runs, and away never shows. `electric_water_heater` for an electric storage water heater such as
  the [Sauter Guelma connecté](../devices/sauter-guelma.md), with `io_subtype: 0`, described in
  [Electric storage water heaters](#electric-storage-water-heaters). `calypso_split` for an
  [Atlantic Calypso Split V2](../devices/atlantic-calypso-split.md), with `io_subtype: 0`: the card offers the
  heater's three targets, 50, 52 and 55 °C, and its extra sensors are available.
- `energy` (Optional): A sensor of the energy the heater has used since it was installed, in kWh,
  with `device_class: energy` and `state_class: total_increasing`, so it fits the energy dashboard.
  Takes every [sensor](https://esphome.io/components/sensor/) option.
- `current_temperature_probe` (Optional, `main` or `top`, default `main`): The probe whose temperature the card
  shows. `main` is the temperature every water heater reports as its water temperature. `top` is the probe at the
  top of the tank and needs `io_model: calypso_split`; any other heater is refused with a message, because it has no
  top probe. The hub reads the top probe at every poll when the card shows it, with no `top_temperature` sensor.
  The card shows no temperature until the chosen probe has answered, and never the other probe's value. Both
  probes stay available as sensors, whichever one the card shows.
- `water_temperature` (Optional): A sensor of the main probe, in °C, the same value the card shows by default. It
  adds no radio traffic, because the poll reads this register anyway. Use it to keep the main probe on a dashboard
  while the card shows the top probe. Takes every [sensor](https://esphome.io/components/sensor/) option.
- `heating` (Optional): A binary sensor, `device_class: running`, on while the heater heats.
  Confirmed on one Calypso Split V2 with the heat pump alone and in a boost; with the element alone it follows the
  element there, which is experimental. Experimental on the others. Not on an electric storage heater.
- `heat_pump_running` (Optional): A binary sensor, `device_class: running`, on while the heat pump
  runs. Not on an electric storage heater. A Calypso Split V2 reports its heat pump in another byte of the same
  register, which the hub reads with `io_model: calypso_split`; experimental there. Takes every [binary sensor](https://esphome.io/components/binary_sensor/) option.
- `electric_backup_running` (Optional): A binary sensor, `device_class: running`, on while the
  electric element heats. Not on an electric storage heater.
- `heating_source` (Optional): A text sensor that says what heats the water: `heat pump`,
  `electric backup`, `heat pump and electric backup` or `idle`. It has no state until the heater has
  reported its heating state. Not on an electric storage heater. Takes every [text sensor](https://esphome.io/components/text_sensor/)
  option.
- `sync_clock` (Optional, default: `false`): Set the heater's clock from the hub's time source. A heat-pump water
  heater (no `io_model`, `calypso_split` or `explorer_v4`) is read first and written only when its clock is more than
  a minute off; an electric storage water heater (`io_model: electric_water_heater`) cannot be read, so the hub
  writes its clock at the first poll once it has the time and then every hour, and takes the heater's
  acknowledgement as the only confirmation. See
  [The clock of a water heater](#the-clock-of-a-water-heater). Needs `time_id:` on `home_io_control:` (set
  `timezone:` on the `time:` entry). The write is confirmed on one Calypso Split V2 and one Thermor Malicio (an
  electric storage water heater), and experimental on every other water heater.
- `clock_difference` (Optional, no `io_model`, `calypso_split` or `explorer_v4`): A sensor of how far the heater's
  clock is from the hub's time, in seconds, negative when the heater is behind. The hub reads the heater's clock
  once an hour for it and never writes; the sensor has no value until the hub has the time and the heater has
  answered with a date. `device_class: duration`, a diagnostic entity. Needs `time_id:` on `home_io_control:`. The
  read is confirmed on a Calypso Connecté and a Calypso Split V2; an Explorer V4 may not have the register, which the
  log says once. Takes every [sensor](https://esphome.io/components/sensor/) option.
- `heating_slots` (Optional, no `io_model`, `calypso_split` or `explorer_v4`): A text of the heater's two daily heating
  slots, such as `22:00-10:00, 16:00-18:00`, which you can also set. See
  [Heating slots and operating range](#heating-slots-and-operating-range). Confirmed on a Calypso Split V2, read and
  written; also written on a Thermor Aeromax VM100 (the wall-mounted Calypso V2), which takes slots of 12 hours or
  more in total; reading is confirmed on a Calypso Connecté, and writing is experimental there and on an Explorer V4.
  Takes every [text](https://esphome.io/components/text/) option.
- `operating_range` (Optional, same kinds): A select of when the heat pump and the element may heat, with the options
  `off_peak`, `time_slots`, `element_off_peak`, `element_time_slots` and `around_the_clock`. See
  [Heating slots and operating range](#heating-slots-and-operating-range). Confirmed on a Calypso Split V2, read and
  written; also written on a Thermor Aeromax VM100; reading is confirmed on a Calypso Connecté, and writing is
  experimental there and on an Explorer V4. Takes every [select](https://esphome.io/components/select/) option.
- `absence_start` and `absence_end` (Optional, `io_model: electric_water_heater` only): Text sensors of
  the start and the end of a dated absence, as `YYYY-MM-DD HH:MM:SS` in the heater's local time, whether
  it was set by the [`set_away_from_until`](actions.md#set_away_from_until) action or by the vendor app. They are empty while
  no dated absence is held, and have no state until the heater's away flag has been read. A date
  set in the vendor app is exact to the hour only, because the heater reports no minutes; after a
  restart of the hub, so are the dates the hub wrote. Set `time_id:` on `home_io_control:` too. Without it, the dates
  stay empty when the hub first sees an absence that already runs, because it needs the time to tell them
  from the dates of an earlier absence. An absence with no end can show the dates of an earlier one
  if their end is still to come and the absence was started outside Home Assistant or before a
  restart of the hub. The hub reads the two dates at each poll only while the heater is in absence or
  has one programmed. Experimental, one unit (a Thermor Malicio). Take every
  [text sensor](https://esphome.io/components/text_sensor/) option.
- `heat_pump_hours` and `electric_backup_hours` (Optional, no `io_model` or `io_model: calypso_split`): Sensors of
  the operating hours of the heat pump and of the electric element, in h, `state_class: total_increasing`.
- `air_temperature` (Optional, no `io_model` or `io_model: calypso_split`): Sensor of the air the heat pump draws in,
  in °C.
- `evaporator_temperature` (Optional, no `io_model`): Sensor of the probe at the evaporator, in °C. It falls while
  the heat pump runs. The Calypso Split V2 answers this register empty, so it has no such sensor.
- `top_temperature` (Optional, `io_model: calypso_split` only): Sensor of the probe at the top of the tank, in °C.
  To show it on the card instead, set `current_temperature_probe: top`.

  The Explorer V4 offers none of the five sensors above, because nobody has read these registers there, and neither do
  the electric storage heaters, which have no heat pump.
- `tank_size` (Optional, no `io_model`, `calypso_split` or `explorer_v4`): Sensor of the size of the tank, in L, a
  diagnostic entity.
- `anti_legionella` (Optional): Sensor of the anti-legionella cycles a month, 0 while they are off, with no unit, a
  diagnostic entity. The hub reads the setting and does not change it. On an electric storage water heater the number
  may mean something else; see [Electric storage water heaters](#electric-storage-water-heaters).

  Both match the heater on a Calypso Connecté, a Calypso Split V2 and the wall-mounted Calypso V2. They are
  experimental on an Explorer V4, where nobody has read them.

  The hub reads the registers behind these seven sensors only for the ones you declare (and the top probe when the card
  shows it), so a sensor you leave out costs no radio traffic. A heater that answers one of them empty keeps that
  sensor, and a card that shows it, without a value, and the hub does not ask again until the next restart.
- `boost` (Optional): A switch, on while a boost runs. Turning it on starts a boost and turning it off
  ends it; a boost started here asks for a duration of 1, the value the heater showed during a boost
  started on its display. Confirmed on an Atlantic Calypso Connecté, an Atlantic
  Calypso Split V2 and an Atlantic Explorer V4. The switch shows what the heater reports in its operating-mode word and writes nothing at boot, so a
  reboot does not end a running boost; `restore_mode` has no effect. Turning it off ends away mode
  too. Takes the other [switch](https://esphome.io/components/switch/) options.

The keys every entity shares, such as `name`, `io_device_id`, `io_subtype` and `low_power`, are in
[Options every entity shares](index.md#options-every-entity-shares).

## Supported device types

Node type 51, `domestic_hot_water`. Products that report the same type and subtype are told apart
with `io_model:`:

| Product | `io_model:` |
|---|---|
| [Atlantic Calypso Connecté](../devices/atlantic-calypso.md), and the [wall-mounted Calypso V2](../devices/atlantic-calypso.md#the-wall-mounted-calypso-v2) | none |
| [Atlantic Explorer V4](../devices/atlantic-explorer-v4.md) | `explorer_v4` |
| [Atlantic Calypso Split V2](../devices/atlantic-calypso-split.md) | `calypso_split` |
| [Sauter Guelma connecté](../devices/sauter-guelma.md), an electric storage water heater | `electric_water_heater` |

## Entities this creates

- The water heater entity.
- One entity for each optional sensor or switch you add: `energy`, `water_temperature`, `heating`, `heat_pump_running`,
  `electric_backup_running`, `heating_source`, `clock_difference`, `heating_slots`, `operating_range`, `boost`, and the
  model-specific sensors.
- The [companion diagnostic entities](../diagnostic-entities.md) every device gets.

ESPHome has no MQTT part for the `water_heater:` entity, so the entity itself is not on an MQTT
broker. Its companion sensors and switches are, like every other entity; see
[Using the hub over MQTT](../mqtt.md#adding-mqtt).

## What the card shows

| Field | Source |
|---|---|
| Current temperature | The water temperature the heater reports, or the top of the tank with `current_temperature_probe: top` on a Calypso Split V2 |
| Target temperature | The target in the heater's status reply: 20–62 °C on a Calypso and 20–70 °C on an Explorer V4, step 1 °C, and one of 50, 52 and 55 °C on a Calypso Split V2 (a value between two is set to the nearest, halfway to the higher one); none in the heater's automatic mode, except the fixed 55 °C of a Calypso Split V2 |
| Mode | The heater's operating mode, shown as `eco`, `heat_pump` or `performance`; see [Heat-pump water heaters](../heating.md#heat-pump-water-heaters) |
| Away | The heater's holiday mode, as its operating-mode word reports it (its target on an Explorer V4). On an electric storage heater, a dated absence shows only between its start and its end, while the heater reports its absence target of 7 °C |

- Every value comes from the heater's replies; Home Assistant shows them after the first poll, about
  five seconds after boot. Each companion stays without a state until the heater has reported its
  value.
- A target set while the card shows none (in `eco`, and while away) is not sent. The log says why,
  for example `Device F9CF0F: target ignored in automatic mode, the heater chooses its own` or
  `Device F9CF0F: target ignored while away, the heater holds no target then`.
- A change from Home Assistant shows on the card at once and goes out a moment later, when the radio is free. A part
  the heater does not take goes back; see
  [What a card shows after a command](../heating.md#what-a-card-shows-after-a-command). Setting the target sends it to
  the heater, which reports it back at the next status read a few seconds later. Setting the mode writes it, reads it back at once
  and reads the target right after, so the card shows the target the new mode holds. After either the
  hub polls the heater again 45 seconds later, so what is heating follows the change. Until the first
  read succeeds the card keeps the last value the heater accepted.
- When a poll fails the hub retries with a growing delay and keeps polling at the regular interval.

Which heater mode each of the card's modes stands for is on
[Heat-pump water heaters](../heating.md#heat-pump-water-heaters). The Calypso takes only its own
fixed targets; see [Choosing a target](../devices/atlantic-calypso.md#choosing-a-calypso-target).

## Boost and away

Boost and away follow the heater's operating-mode setting. Both are confirmed on an Atlantic Calypso
Connecté ([issue #198](https://github.com/laberning/home_io_control/issues/198)): boost on and off and
away on and off from Home Assistant work, and a boost started on the display shows in Home Assistant.
Writing the boost duration register alone did nothing on that heater, so the hub sets the mode itself.
An Atlantic Explorer V4 (`io_model: explorer_v4`) is confirmed the same way: boost and away from Home
Assistant, on and off, and a boost started on its display. It answers the boost duration write with 0
while no boost runs and sets the register to 1 itself once the boost starts. During a boost it reports
a target of 62 °C, which the card shows, and its own target again afterwards.

- **Starting** a boost writes its duration register (1) and then sets the operating mode; starting away
  writes its duration register (255, until turned off) and then sets the operating mode. The log shows
  the heater's acknowledgement of each write, so a report can say which part the heater keeps.
- **Ending** either sends the operating mode "off", which ends both. Turning boost off while away is on
  also ends away, and the other way round.
- **State** comes from the operating mode the heater reports in every poll: the
  hub reads it right after each write and again 45 seconds later, and that reading replaces what you asked for. An Explorer V4 keeps its operating
  mode at the same value while away, so the hub reads its away from its target instead, which is
  `0000` then. A boost or holiday started or ended on the heater's display shows within one poll.
- **Away from Home Assistant** has no end date and runs until you turn it off. A holiday you set on the
  display with an end date still ends by itself, and the card follows.
- **While away** the heater holds no target of its own: the card shows none, and a target set in Home
  Assistant is not sent; the log says so.
- **A heater that does not report support** for boost or away (its capability word lacks the bit) gets
  no write for it; the log names the refusal. Until the first poll has read the capability word, a write
  is tried.

## The clock of a water heater

A heat-pump water heater can heat by daily time slots, which follow its own clock. After a power cut the clock can be
wrong, and the heater then heats at the wrong hours without any sign in Home Assistant: the clock of one Calypso Split
V2 had fallen back to a date in 2017, which moved its slots by about six hours
([issue #308](https://github.com/laberning/home_io_control/issues/308)). The Calypso Connecté and the Calypso Split V2
answer a read of the clock register `0x000F` with the eight bytes of a radiator's clock, with `FF` where a radiator
gives the weekday ([issue #198](https://github.com/laberning/home_io_control/issues/198), corpus capture
`tests/corpus/captures/exchange/atlantic_calypso_exchange_clock_read.yaml`). Two keys use that:

- `clock_difference:` shows how far the clock is off, and sets nothing. Use it to see a wrong clock, or to have an
  automation warn you.
- `sync_clock: true` also sets the clock. Both keys need `time_id:` on the hub.

```yaml
time:
  - platform: homeassistant
    id: house_time
    timezone: Europe/Berlin

home_io_control:
  time_id: house_time
  # ... the rest of the hub's configuration

water_heater:
  - platform: home_io_control
    name: "Hot water"
    io_device_id: "ECFD44"
    io_device_type: domestic_hot_water
    io_subtype: 0
    io_model: calypso_split
    sync_clock: true
    clock_difference:
      name: "Hot water clock difference"
```

The hub looks at the clock once an hour, at the end of the heater's poll, with the rule it uses for
[radiators](climate.md#setting-the-clock-of-a-heater):

1. It reads the clock. A heater that answers without a value, or with another length than eight bytes, does not hold
   the register: the log says once that the heater has no clock, and the hub does not ask again until the next restart.
   Nobody has read the register on an Explorer V4 yet.
2. A weekday of `FF` is left out of the comparison: the clock is judged by its date and time. Any other weekday that
   does not belong to the date still counts as a wrong clock.
3. With `clock_difference:` the difference is shown from every read, also after a write.
4. With `sync_clock: true`, a clock within a minute of the hub's time is left alone. Any other clock, one that was never
   set included, is set to the nearest whole minute of the hub's local time with the real weekday (Monday is 0), because
   a Calypso Split V2 starts the minute it is given at second 0. The clock can therefore be up to about half a minute
   off after it was set. The hub reads it back to check that the write held.
5. A write that the heater does not acknowledge, or a read-back that is still off or silent, logs one warning and the
   hub writes no more to that heater until the next restart. The same happens when the clock is off again after three
   sets in a row. With `clock_difference:` the clock is still read every hour, so the sensor keeps showing that it is
   off.

When summer time starts or ends, the difference jumps by an hour until the next check sets the clock.

> [!NOTE]
> One Calypso Split V2 took the write and kept its time slots
> ([issue #308](https://github.com/laberning/home_io_control/issues/308)). On a Calypso Connecté and an Explorer V4 the
> write is experimental and untested: please report what the log says and whether the heater's display followed.

An electric storage water heater (`io_model: electric_water_heater`) cannot be read: its clock register answers
empty. With `sync_clock: true` the hub writes it without reading it, as described in
[Electric storage water heaters](#electric-storage-water-heaters); it has no `clock_difference:`.

## Heating slots and operating range

A heat-pump water heater heats in one of a few ranges, and two of them (`time_slots` and `element_time_slots`) follow
two daily time slots on the heater's own clock ([The clock of a water heater](#the-clock-of-a-water-heater) keeps that clock right). `operating_range:`
chooses the range, and `heating_slots:` shows and sets the slots. A Calypso Split V2 took both writes and its display
showed the new slots and range ([issue #308](https://github.com/laberning/home_io_control/issues/308)). A Thermor
Aeromax VM100 read back the slots and three of the five ranges it was written
([issue #309](https://github.com/laberning/home_io_control/issues/309)). The Calypso
Connecté showed on its display what both registers hold ([issue #198](https://github.com/laberning/home_io_control/issues/198), corpus capture
`tests/corpus/captures/exchange/atlantic_calypso_exchange_heating_slots_read.yaml`); writing is experimental there,
and nobody has read either register on an Explorer V4. If a heater has no such register, the log says so once and the entity stays without a
state.

The options of `operating_range:` and what the heater's display calls them:

| Option | Heat pump | Element | Display | Status |
|--------|-----------|---------|---------|--------|
| `around_the_clock` | Any time | Any time | PAC 24h / ELEC 24h | Read on a Calypso Connecté, written on an Aeromax VM100 |
| `element_off_peak` | Any time | Off-peak signal | PAC 24h / ELEC HC | Read on a Calypso Connecté, written on a Calypso Split V2; an Aeromax VM100 keeps its range |
| `time_slots` | Slots | Slots | PAC Prog / ELEC Prog | Read on a Calypso Connecté, written on a Calypso Split V2 and an Aeromax VM100 |
| `element_time_slots` | Any time | Slots | PAC 24h / ELEC Prog | Written on an Aeromax VM100 |
| `off_peak` | Off-peak signal | Off-peak signal | Not reported | An Aeromax VM100 keeps its range |

`off_peak` and `element_off_peak` wait for the off-peak signal of your electricity supplier, which has to be wired to
the heater. Without that signal the part that waits for it may never heat, so `off_peak` can leave you without hot water.

A heater offers only some of these ranges: one Calypso Connecté lists four, and three with solar panels connected. The
select shows what the heater holds after a write, so a range your heater does not take leaves the old one. The hub
writes a range only while it knows the one the heater holds, so a heater that does not answer the register is never
written. If the heater holds a range that is none of the options, the log names its number once, the select does not
show it (an option it showed before stays) and the hub does not write over it. Please report such a number with the
text on the display.

`heating_slots:` is one text with both slots, `HH:MM-HH:MM, HH:MM-HH:MM`. An end before its start is on the next day
(`22:00-10:00` heats overnight). A slot that is off shows as `off`. The heater holds the slots in every range, and
they count only in the ranges that use them. Type the same shape to set both slots in one write:

```yaml
action: text.set_value
target:
  entity_id: text.hot_water_heating_slots
data:
  value: "23:00-11:00, 15:00-17:00"
```

The hub keeps the limits of the Explorer V4 manual (linked in
[issue #311](https://github.com/laberning/home_io_control/issues/311)) and of the Calypso Split's manual and display
for what it writes, and never for what the heater reports:

- The first slot runs 4 to 14 hours, and both slots together 8 to 14 hours (12 to 14 hours on a wall-mounted Calypso V2
  once it has answered its product number, see below). With `io_model: calypso_split` the first
  slot runs at most 12 hours, as the Calypso Split's manual says
  ([issue #308](https://github.com/laberning/home_io_control/issues/308)).
- A second slot that is not off runs at least 2 hours. A Calypso Split V2 refused 1.5 hours and its display offers
  no shorter slot ([issue #308](https://github.com/laberning/home_io_control/issues/308)). The display sets a slot as
  a start and a duration; the text names the start and the end.
- A time is on a full or half hour, and the two slots do not overlap.
- `off` or no second slot writes the second slot as off, keeping the start the heater holds for it. The first slot
  alone then has to keep the 8-hour total.

The display of a wall-mounted Calypso V2 asks for at least 12 hours in total
([issue #313](https://github.com/laberning/home_io_control/issues/313)), and the heater answers a shorter write from
the hub with the slots it holds ([issue #309](https://github.com/laberning/home_io_control/issues/309)). Once the hub
has read the product number of that heater after boot (`E722803`), it checks the 12 hours too and refuses a shorter
total with "12 to 14 hours" in the log. Before that answer, it checks the 8 hours of the general limit only, so keep
to the 12 hours yourself in an automation that runs right after a restart.

A text that breaks a rule is not sent, the log says which rule, and the entity shows what the heater holds. A text that
is sent shows at once, and what the hub reads back then replaces it, so a heater that kept the old slots shows the old
ones. A reading
with an hour above 23 or a minute above 59 shows no text and is not written over.

## Electric storage water heaters

An electric storage water heater heats with its element alone and keeps its whole state in registers, so its
status reply is never read. `io_model: electric_water_heater` declares one; it is confirmed on a
[Sauter Guelma connecté](../devices/sauter-guelma.md) 80 L
([issue #247](https://github.com/laberning/home_io_control/issues/247)).

- **Modes:** `eco` is the heater's automatic mode and `electric` its manual mode. The card offers no other.
- **Target:** the temperature the heater heats to, shown in every mode (7 °C in absence). In manual mode the
  card offers 50, 60 and 70 °C, the heater's 2, 3 and 4 showers (1, 2 and 3 on a Thermor Malicio), and a target is
  written as its shower count once the heater has reported the range it counts in, usually with the first poll. A
  target between them is refused, and so is a target in automatic mode or in absence, where the heater chooses
  its own.
- **Boost and away** are flags the heater keeps, written directly and shown from the value read back. The heater
  refuses a boost during an absence, and the switch then shows it off. The boost switch shows your press at once
  and sends the command a moment later, when the radio is free.
- `energy` reads the same counter as on a heat-pump heater. More optional sensors take every
  [sensor](https://esphome.io/components/sensor/) option:
  - `heating_power`: the power the element draws now, in W, `device_class: power`.
  - `showers_available`: the showers of hot water the heater holds now (the steady showers of its display).
  - `showers_target`: the showers it heats for; 0 in absence.

  Experimental, read on one Thermor Malicio and checked against its vendor's cloud. These are read at each poll
  only while declared, and no more after the heater answers one empty:

  - `hot_water_volume`: the hot water the heater holds, as litres at 40 °C, `device_class: volume_storage`. It
    falls slowly at rest, drops when water is drawn and rises while the heater heats.
  - `second_temperature`: the temperature of the heater's second probe, in °C. A Thermor Malicio has two
    tanks, each with its element and its probe: the water temperature of the card is one tank, this is the
    other, likely the one the cold water comes in by. It is the one that cools when water is drawn, while the
    water temperature barely moves. The heater heats one tank at a time, and `heating_power` tells which:
    1000 W for this one, 1500 W for the other on the one heater seen.
  - `fault_code`: the code of the fault the heater reports, `entity_category: diagnostic`; 255 while it reports
    none. It shows the code alone, without the fault's type and family letter, which the heater also sends.
  - `anti_legionella`: the anti-legionella setting as the heater reports it, `entity_category: diagnostic`, with no
    unit. It shows the value as read: 1 on the one Thermor Malicio seen. Whether the heater means a switch or a
    count is not established.

  Also experimental, and a [text sensor](https://esphome.io/components/text_sensor/) rather than a sensor:

  - `model_name`: the name the heater reports, `entity_category: diagnostic` (`MALICIO` on a Thermor Malicio,
    `GUELMA` on a Sauter Guelma). The hub reads it once after it starts, and only when the sensor is declared.

## Full example

```yaml
water_heater:
  - platform: home_io_control
    name: "Hot water"
    io_device_id: "F9CF0F"
    io_device_type: domestic_hot_water
    status_poll_interval: 5min  # optional; default 5 min, at least 60 s
    energy:
      name: "Hot water energy"
    heat_pump_running:
      name: "Hot water heat pump"
    electric_backup_running:
      name: "Hot water electric backup"
    heating_source:             # a text sensor
      name: "Hot water heating source"
    boost:                      # a switch
      name: "Hot water boost"
    heating_slots:              # a text, experimental
      name: "Hot water heating slots"
    operating_range:            # a select, experimental
      name: "Hot water operating range"
```

## See also

- [Atlantic Calypso Connecté](../devices/atlantic-calypso.md)
- [Atlantic Calypso Split V2](../devices/atlantic-calypso-split.md)
- [Atlantic Explorer V4](../devices/atlantic-explorer-v4.md)
- [Sauter Guelma connecté](../devices/sauter-guelma.md)
- [Supported devices](../supported-devices.md)
- [ADR 0068](../adr/0068-a-domestic-hot-water-device-is-a-water-heater.md) and
  [ADR 0081](../adr/0081-a-water-heaters-boost-and-away-travel-in-the-operating-mode-word.md): the
  design of the entity and of boost and away
