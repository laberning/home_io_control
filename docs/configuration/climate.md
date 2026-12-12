# Heating and climate
<!-- doxygen-label: cfg_climate -->

The `climate:` entity drives electrical heaters, towel dryers, a heating temperature interface and a
generic heat pump. This page is about writing the entry: its keys, the `io_model:` to choose, polling,
the companion entities and the `heating_control` action. What the card then offers, and what each mode,
preset and target does on the heater, is on
[Heaters and water heaters in Home Assistant](../heating.md).

> [!NOTE]
> Confirmed on hardware: the [Atlantic AGILIA IO](../devices/atlantic-agilia-io.md) radiator, the
> [Atlantic Adelis](../devices/atlantic-adelis.md) and Sauter Alutu towel dryers, the [Sauter Hekla](../devices/sauter-hekla.md),
> the Thermor EMOTION 3 H and a [Thermor pilot-wire interface](../devices/thermor-pilot-wire-interface.md).
> Untested: the heating temperature interface and the generic heat pump, which have not run on
> hardware yet. **If you own a heater that is not on this list, please try it and report what
> happens** on the [issue tracker](https://github.com/laberning/home_io_control/issues): success,
> silence, or a wrong setpoint are all useful.

Scan Paired Devices and Discover & Pair print a ready-to-paste `climate:` block for a heater they find.

## `climate:` entity

```yaml
climate:
  - platform: home_io_control
    name: "Living Room Radiator"
    io_device_id: "FEEB22"
    io_device_type: "electrical_heater"
    io_subtype: 1
    status_poll_interval: 5min  # optional; default 5 min, at least 60 s
```

## Configuration variables:

The keys every entity platform shares (`name`, `io_device_id`, `io_device_type`, `io_subtype`,
`io_model`, `low_power`, `system_key`, `linked_remotes`, `home_io_control_id`) are documented in
[the configuration reference](index.md). The options below are the heater's own.

- `io_device_type`, `io_subtype`, `io_model`: Together they name the heater kind, and the kind decides
  the card. The table in
  [What each heater kind offers](../heating.md#what-each-heater-kind-offers) lists every combination;
  the section "Choosing `io_model:`" below says when a model is needed.
- `status_poll_interval` (Optional): How often the heater is read. Default 5 minutes, minimum 60 s.
  See the section "Polling and read-back" below.
- `heating_level` (Optional): A text sensor with the level the heater applies right now. Accepted on a
  plain electrical heater and a towel dryer, the kinds that report a level. See the section "Heating
  level sensor" below.
- `central_heating_mode` (Optional): A binary sensor, on while a mixed towel dryer runs on central
  heating. Experimental. Accepted on `io_model: towel_dryer` only. See the section "Central-heating
  mode sensor" below.
- `occupancy_detection` (Optional): A switch for the heater's occupancy detection. Experimental, except
  on a Sauter Hekla. Accepted on a radiator or `io_model: heater_with_light` only. See the section
  "Occupancy detection" below.
- `occupancy` (Optional): A binary sensor, on while the heater sees someone in the room. Experimental,
  except on a Sauter Hekla and a Thermor EMOTION 3 H. Accepted on the same kinds and on
  `io_model: towel_dryer`, where it shows the dryer's own presence sensor (experimental). See the sections
  "Occupancy detection" and "Presence sensor of a towel dryer" below.
- `humidity`, `room_temperature`, `light_level` (Optional): Sensors for the relative humidity in percent, the
  temperature in degrees and the light level of the room that a towel dryer's room sensors measure. Experimental.
  Accepted on `io_model: towel_dryer` only. See the section "Room sensors of a towel dryer" below.
- `energy` (Optional): A sensor with the energy the heater has used, in kWh, for the energy dashboard.
  Confirmed on a Sauter Tahual, Hekla and Alutu, experimental on other heaters. Accepted on a radiator,
  `io_model: towel_dryer` or `io_model: heater_with_light` only. See the section "Energy sensor" below.
- `remaining_time` (Optional): A sensor with the minutes left of the boost or drying run in progress.
  Experimental, except on a Sauter Alutu. Accepted on `io_model: towel_dryer` only. See the section
  "Boost and drying times" below.
- `boost_duration`, `drying_duration` (Optional): Sensors with the duration set for the boost, and the
  duration of the last drying run started, in minutes. Experimental. Accepted on the same kind. See the
  same section.
- `boost_duration_setting`, `drying_duration_setting` (Optional): Numbers for the length a boost and a drying
  run started from Home Assistant last, in minutes. The hub keeps the values, also across reboots. Experimental:
  that the dryer takes a length written right after a start is not yet confirmed on hardware.
  Accepted on the same kind. See the section "Setting the durations" below.
- `weather_min_temperature`, `weather_max_temperature` (Optional): Numbers for the forecast minimum and maximum
  a towel dryer's weather display shows, in whole degrees. Confirmed on a Thermor Allure 3 G, experimental on every
  other towel dryer. Accepted on `io_model: towel_dryer` only. See the section "Weather display of a towel dryer"
  below.
- `weather_condition` (Optional): A select for the icon of that display. Accepted on the same kind. See the same
  section.
- `sync_clock` (Optional, default: `false`): Have the hub set the heater's clock from the time source named by
  `time_id:` on `home_io_control:`. Confirmed on a Thermor Allure 3 G, experimental on every other heater. Accepted on a
  radiator, `io_model: towel_dryer` and `io_model: heater_with_light`, and needs `time_id:` on the hub. See
  [Setting the clock of a heater](#setting-the-clock-of-a-heater).
- `night_light` (Optional): A light entity for the heater's night light. Accepted on
  `io_model: heater_with_light` only. See the section "Heaters with a night light" below.
- `min_temperature`, `max_temperature` (Optional): The range a thermostat encodes its temperature
  over. Accepted on `io_device_type: heating_temperature_interface` only. See the section "Temperature
  range of a thermostat" below.
- All standard options of the ESPHome [climate](https://esphome.io/components/climate/) base schema
  also apply.

A `climate:` entity needs a heater kind that has a card. The Atlantic heat pump and boiler (node type
22, subtypes 1 and 2) have none, and exterior heating is a [fan](fan.md). An entry bound to such a
device by its raw type value fails at boot with a log line saying so. The card of an Atlantic boiler's
zone is the `climate:` key of the boiler's `sensor:` entry
([Atlantic Naia boiler](../devices/atlantic-boiler.md#the-climate-card)).

## Choosing `io_model:`

Some products report the same type and subtype on the radio and still need different handling. The
hub cannot tell them apart, so the entry names the model.

| Your heater | Entry | Without the model |
|---|---|---|
| A radiator with a setpoint, such as an Atlantic AGILIA IO or a Thermor EMOTION 3 H | `io_subtype: 1`, no `io_model:` | |
| A towel dryer, such as an Atlantic Adelis | `io_subtype: 1`, `io_model: towel_dryer` | It runs as a radiator: the target and the room temperature work, but the mode writes go to the radiator's register, boost and drying are missing, and the window entities do nothing |
| A radiator with a night light, such as a [Sauter Hekla](../devices/sauter-hekla.md) | `io_subtype: 1`, `io_model: heater_with_light` | The heater works; a `night_light:` block is rejected |
| An interface for pilot-wire heaters, such as the [Thermor Interface Cozytouch](../devices/thermor-pilot-wire-interface.md) | `io_subtype: 0`, `io_model: pilot_wire_interface` | The card offers a `boost` preset, which the interface ignores |
| A plain electrical heater commanded by level | `io_subtype: 0`, no `io_model:` | |

The block that Discover & Pair or Scan Paired Devices prints names the type and subtype only, so add
the `io_model:` line yourself.

```yaml
climate:
  - platform: home_io_control
    name: "Bathroom towel dryer"
    io_device_id: "BD684B"
    io_device_type: "electrical_heater"
    io_subtype: 1
    io_model: towel_dryer
    system_key: !secret towel_dryer_key

  - platform: home_io_control
    name: "Bedroom heater"
    io_device_id: "A1B2C3"
    io_device_type: "electrical_heater"
    io_subtype: 0
    io_model: pilot_wire_interface
```

At the first poll the hub reads the model name of every heater with a setpoint (`io_subtype: 1`) and
logs it, for example `Device BD684B reports model name "ADELIS 2 DIGIT"`. It also logs a warning when
the declaration looks wrong: a heater declared as a towel dryer that holds no towel-dryer mode, or one
declared as anything else that does. The warning never changes what the hub does. No AGILIA radiator
has been read for the towel dryer's registers yet, so the warning says "looks like".

## Polling and read-back

How the hub reaches a heater depends on its kind:

- **A heater with a setpoint** (`io_subtype: 1`) is driven over its private register protocol
  (`CMD_WRITE_PRIVATE`, 0x20): the hub reads and writes registers such as the setpoint, the mode and
  the room temperature. Reads and writes are confirmed on an Atlantic AGILIA IO radiator; the design is
  in [ADR 0054](../adr/0054-heaters-are-read-back-over-the-private-register-protocol.md).
- **A plain electrical heater** (`io_subtype: 0`) is commanded with heating levels in the standard
  EXECUTE, the eight-byte frame a Cozytouch bridge was heard sending in issue #228, with the level in
  the main parameter. It is read with the ordinary status request. The control is confirmed on a
  Thermor pilot-wire interface (issue #228), which the hub never reads: its status carries no level.
- **A heating temperature interface and a heat pump** carry a temperature or a named setpoint in the
  standard EXECUTE's main parameter, and report it in the ordinary status read.

Which card each kind gets is decided by its heating profile
([ADR 0055](../adr/0055-a-climate-entitys-traits-come-from-the-devices-heating-profile.md)).

The heater is polled every `status_poll_interval` (default 5 minutes, minimum 60 s), and the first
poll runs about five seconds after boot. A read in the last column that gets no answer is asked again
at a later poll:

| Heater kind | One poll reads | The first poll also reads |
|---|---|---|
| Radiator with a setpoint | Five registers: room temperature, setpoint, mode, regulator state, window sensor. While its program runs, also the temperature in force. Then the open-window-detection setting, and with `io_model: heater_with_light` the light's state and brightness; a read of these that gets no answer leaves the entity as it was and is asked again at the next poll. With an `occupancy_detection:`, `occupancy:` or `energy:` block, one more register each, read after these on the same terms. With `sync_clock: true`, at most once an hour, the clock register (see [Setting the clock of a heater](#setting-the-clock-of-a-heater)) | The maximum setpoint, and for the declaration check the model name and the towel dryer's mode register |
| Towel dryer | Five registers: room temperature, setpoint, mode, temporary state, working rate. While its program runs with no boost or drying, also the temperature in force. Then one status read, which names the level the dryer applies, in every mode and whether or not a `heating_level:` sensor is configured. With a `central_heating_mode:`, `occupancy:`, `energy:`, `boost_duration:` or `drying_duration:` sensor, or a `boost_duration_setting:` or `drying_duration_setting:` number, one more register each (the sensor and the number of one duration share it), or a `weather_min_temperature:`, `weather_max_temperature:` or `weather_condition:` entity, one more register each, and with any of `humidity:`, `room_temperature:` and `light_level:` one register for all three, read before the status read; with `remaining_time:`, one more register while a boost or drying run is on. With `sync_clock: true`, at most once an hour, the clock register (see [Setting the clock of a heater](#setting-the-clock-of-a-heater)) | The maximum setpoint and the model name |
| Plain electrical heater | One status read | |
| Pilot-wire interface | Nothing: the hub sends it commands only, and `status_poll_interval` has no effect | |
| Thermostat, heat pump | One status read | |

- When a read fails the hub retries with a growing delay and keeps polling at the regular interval.
- After an accepted mode or setpoint write to a heater with a setpoint, the hub reads the register
  back, so a setpoint the heater adjusts shows as the heater holds it. It polls the heater again 45
  seconds later, so `heating` / `idle` follows the change without waiting a whole poll interval.
- After a level write to a plain heater, the next status read shows the level when the heater reports
  one.
- A heater that reports a change made on the device itself (a Thermor Allure 3 G does, for its mode and its temporary
  state) writes it to its controller's node id. The hub shares that id, so it reads the device at once and the
  entities follow within seconds instead of at the next poll. The value in the report is never shown: only the read
  decides. The hub sends no acknowledgement for it, because a vendor bridge on the same id would answer too. This is
  experimental ([issue #285](https://github.com/laberning/home_io_control/issues/285),
  [ADR 0151](../adr/0151-a-devices-unsolicited-write-to-the-hub-is-a-hint-for-a-read.md)).
- A mode, preset or target you set goes out a moment later, when the radio is free, and the entity shows it
  once the heater has accepted the write; until then it shows the previous value. A target
  the hub does not write is logged as a warning that names the reason, and the entity stays as it was.
- A target on a radiator or a towel dryer costs one to three more reads before the write, because
  the hub first asks what the heater runs; see
  [A target set while the heater's program runs](../heating.md#a-target-set-while-the-heaters-program-runs).

`Last Contact` shows when the heater last answered a poll. A pilot-wire interface is never polled, so
its `Last Contact` moves only when it answers a command.

## Readings that repeat the previous answer

Some towel dryers answer a read of a register they do not have with the answer to the register read just before it.
The hub does not show such an answer as a reading. When a register answers with the bytes of the one before it, the
hub reads a register it knows the heater holds and asks again: an answer that follows that read is a repeat, and an
answer that stays the same is the heater's own value. A repeat on a reading you declare in the YAML (`occupancy:`,
`energy:` and the like) or on the temperature in force leaves that entity without a state, and the hub logs once that
the register repeats the previous answer and stops asking for it until the next boot. A real value that equals the one
before it still shows. The check costs two extra reads for each register whose answer
equals the one before it, once after each boot; an answer that differs costs nothing.

## Companion entities of a heater

The usual companion diagnostic sensors (`Device Name`, `Active Issue`, `Last Contact`, `RSSI`,
`Exchange Failures`, `Unconfirmed Exchanges`, `Last Commanded By`, `Last Command Source`) are
generated as for the other platforms.

| Entity | Generated for | Notes |
|---|---|---|
| `Window` binary sensor (`device_class: window`) | `io_device_type: "electrical_heater"` with `io_subtype: 1`, without `io_model: towel_dryer` | The heater's own window sensor. Reported to work on an AGILIA IO and on a Sauter Hekla (issue #222) |
| `Open Window Detection` switch | The same entries | Experimental, disabled by default. The setting is read on every poll, so a change made at the heater's panel or in the vendor app appears at the next poll (issue #222). A poll that misses the setting keeps the switch as it was. A change made with the switch shows a moment after the command, once the heater has accepted it and the hub has read the setting back |
| Night light | An entry with a `night_light:` block | See the section "Heaters with a night light" below |
| `Heating level` text sensor | An entry with a `heating_level:` block, on a plain electrical heater or a towel dryer | See the section "Heating level sensor" below |
| Central heating mode binary sensor | An entry with a `central_heating_mode:` block | Experimental. See the section "Central-heating mode sensor" below |
| `Occupancy detection` switch, `Occupancy` binary sensor | An entry with an `occupancy_detection:` or `occupancy:` block | See the sections "Occupancy detection" and "Presence sensor of a towel dryer" below |
| Humidity, room temperature and light level sensors | An entry with a `humidity:`, `room_temperature:` or `light_level:` block | Experimental. See the section "Room sensors of a towel dryer" below |
| Energy sensor | An entry with an `energy:` block | See the section "Energy sensor" below |
| Remaining time, boost duration and drying duration sensors | An entry with a `remaining_time:`, `boost_duration:` or `drying_duration:` block | Experimental. See the section "Boost and drying times" below |
| Boost duration and drying duration numbers | An entry with a `boost_duration_setting:` or `drying_duration_setting:` block | Confirmed on an Atlantic ADELIS 2 M, experimental on every other towel dryer. See the section "Setting the durations" below |
| (none: the clock is set in the background) | An entry with `sync_clock: true` | Confirmed on a Thermor Allure 3 G, experimental on every other heater. The hub reads and, when it is off, sets the heater's clock. See [Setting the clock of a heater](#setting-the-clock-of-a-heater) |
| Weather minimum and maximum numbers, weather icon select | An entry with a `weather_min_temperature:`, `weather_max_temperature:` or `weather_condition:` block | Confirmed on a Thermor Allure 3 G, experimental on every other towel dryer. See the section "Weather display of a towel dryer" below |

A towel dryer has no window function, so it gets neither window entity. A heater declared without
`io_device_type` gets none either, because nothing in the YAML says what it is.

## Heaters with a night light

A [Sauter Hekla](../devices/sauter-hekla.md) has a dimmable night light and reports the same type and subtype as the AGILIA
radiator. Add `io_model: heater_with_light` to its entry, and a `night_light:` block to get a light
entity for it:

```yaml
climate:
  - platform: home_io_control
    name: "Kids' room heater"
    io_device_id: "29FB38"
    io_device_type: "electrical_heater"
    io_subtype: 1
    io_model: heater_with_light
    night_light:
      name: "Kids' room night light"
```

The heater itself works as the radiator does: the same card, the same window entities. `night_light:`
takes the options of any ESPHome [light](https://esphome.io/components/light/), and it is rejected on a
heater without `io_model: heater_with_light`.

Reading the night light, switching it on and off and dimming it from Home Assistant are confirmed
on a Hekla (issue #222).

- The light shows what the heater reports. It has no state until the first poll, and every switch or
  brightness change the heater acknowledges is read back. A change it does not acknowledge leaves the
  light showing the heater's last reading. The change goes out a moment after the command, when the
  radio is free, so the light shows the new value once the heater has accepted and reported it.
- Brightness is a percentage, 100 % in Home Assistant being the heater's full brightness. The heater's
  brightness register runs from 0 to 10000, and the light writes and shows a percentage on the same
  scale as the vendor's
  Cozytouch app: 33 % is 1000, 66 % is 2000 and 100 % is 10000, evenly spaced in between (issue
  #222). Most of the visible change happens below 2000, so it takes two thirds of the slider. The
  [Sauter Hekla](../devices/sauter-hekla.md) page lists the levels its panel offers and what is known
  about the values in between. Switching on at the brightness the light already shows sends only
  the on command.
- Each poll reads the light's state and brightness after the heater's own registers, so a light
  switched from the Cozytouch app or at the heater shows at the next poll. A
  heater that has no night light answers these reads empty; the rest of its poll still counts as
  good.
- The light changes at once: `default_transition_length` is 0 s, because each step of a fade would
  be a radio command. A transition you ask for anyway, for example in a scene, sends only its end value to the
  heater, and the light shows the heater's level again once that has been sent.

## Heating level sensor

A heater that reports its level takes an optional `heating_level:` text sensor that shows the level it
applies right now: `comfort`, `eco`, `frost protection` and so on.

```yaml
climate:
  - platform: home_io_control
    name: "Bathroom towel dryer"
    io_device_id: "BD684B"
    io_device_type: "electrical_heater"
    io_subtype: 1
    io_model: towel_dryer
    heating_level:
      name: "Bathroom towel dryer level"
```

The block takes every [text sensor](https://esphome.io/components/text_sensor/) option. It adds no
radio traffic: the level comes from a status read the poll makes anyway.

Which heaters report a level decides where the key is accepted:

| Heater kind | `heating_level:` |
|---|---|
| Towel dryer (`io_subtype: 1`, `io_model: towel_dryer`) | Accepted. Experimental |
| Plain electrical heater (`io_subtype: 0`) | Accepted |
| Radiator with a setpoint, heater with a light | Rejected: the hub reads no level from them, so the configuration fails with a hint to remove the key |
| Pilot-wire interface (`io_subtype: 0`, `io_model: pilot_wire_interface`) | Rejected: its status carries no level (issue #228), so the configuration fails with a hint to remove the key |
| Any other device, or an entry without `io_device_type` | Rejected |

The values, and what each heater kind shows, are in
[The level a heater applies](../heating.md#the-level-a-heater-applies).

## Central-heating mode sensor

A mixed towel dryer (an Atlantic ADELIS 2 M) heats from the house's water loop and has an electric
element as well. While its central-heating mode is on, the element never runs: the card shows
`idle`, and Drying does not start. Boost still runs, on the dryer's separate fan heater. The
optional `central_heating_mode:` binary sensor shows that setting, so you can see why. Set the mode on the
dryer's panel: the dryer refuses a write of it over the radio.

```yaml
climate:
  - platform: home_io_control
    name: "Bathroom towel dryer"
    io_device_id: "BD684B"
    io_device_type: "electrical_heater"
    io_subtype: 1
    io_model: towel_dryer
    central_heating_mode:
      name: "Bathroom towel dryer central heating"
```

The sensor is on in central-heating mode and off while the dryer uses its element. The block takes
every [binary sensor](https://esphome.io/components/binary_sensor/) option. The key is accepted on
`io_model: towel_dryer` only, and an entry without it reads nothing extra. It costs one register
read per poll. A dryer that answers the read without a value, as an electric unit is expected to,
leaves the sensor without a state; the hub logs that once and stops asking until the next boot.

> [!NOTE]
> Experimental. The register followed the panel's setting over four toggles on one ADELIS 2 M
> ([issue #243](https://github.com/laberning/home_io_control/issues/243)). The same dryer refused a write of the
> mode in both directions: it acknowledged each write with the mode it kept, and its panel did not change. So the
> hub only reads the mode, and a `central_heating_mode_switch:` block is a configuration error. What an electric
> unit answers is not known.

## Occupancy detection

Some electric heaters notice when someone is in the room and lower their temperature while the room is
empty. Two optional blocks show that: a switch that turns the detection on or off,
and a binary sensor that is on while the heater sees someone. Both are confirmed on a Sauter Hekla
([issue #222](https://github.com/laberning/home_io_control/issues/222)): with the detection on, the Hekla goes
to its comfort temperature when it sees someone and back to eco a few minutes after it sees no one.
The binary sensor is also confirmed on two Thermor EMOTION 3 H radiators
([issue #228](https://github.com/laberning/home_io_control/issues/228)). Their detection lasts only a short
time, sometimes a single poll, so a short visit between two polls can be missed.

```yaml
climate:
  - platform: home_io_control
    name: "Kids' room heater"
    io_device_id: "29FB38"
    io_device_type: "electrical_heater"
    io_subtype: 1
    io_model: heater_with_light
    occupancy_detection:
      name: "Kids' room occupancy detection"
    occupancy:
      name: "Kids' room occupancy"
```

- **The switch** shows the heater's setting, register `0x0101`, from a reply only: it has no state
  until the heater has answered, and it never shows a restored guess. Switching it writes the register
  and reads it back, so the switch shows what the heater holds. A change made in the vendor app or on
  the heater shows at the next poll, or soon after the hub hears the vendor's controller write it.
  It belongs to the config entity category.
- **The sensor** shows register `0x0110` as the heater reports it: on while it sees someone, off while
  it does not, and no state until the heater has answered or when it answers without a value. On a
  Hekla it shows presence whether the detection is on or off; with the detection off, the heater
  ignores it.
- Each block costs one register read per poll, and an entry without it reads nothing extra. A heater
  that answers a read without a value leaves that entity without a state; the hub logs that once and
  stops asking for that register until the next boot.
- Both keys are accepted on a radiator (`io_subtype: 1` with no `io_model`) and on
  `io_model: heater_with_light`. The `occupancy_detection:` switch is rejected on a towel dryer, a pilot-wire
  interface and every other device, and the `occupancy:` sensor on a pilot-wire interface and every other device
  except a towel dryer (next section). A heater declared without `io_device_type` is rejected as well, because
  nothing says it has the registers.
- The `set_presence` function of the [`heating_control` action](#the-heating_control-action) tells
  the heater that someone is there and writes the same register the sensor reads. It is refused on a
  towel dryer, like the switch.

> [!NOTE]
> The switch is experimental on a radiator: the Hekla is the only heater that has answered both registers.
> A Thermor EMOTION 3 H answers the presence register; its switch has not been tried. An AGILIA IO may
> answer them differently, or not at all. Please report your heater's result.

## Presence sensor of a towel dryer

Some towel dryers have a presence sensor and heat to comfort while someone is in the bathroom. The `occupancy:`
block of a towel dryer shows that sensor as a binary sensor with the device class occupancy, which can drive an
automation such as a fan or a light. A Thermor Symphonik reports it
([issue #263](https://github.com/laberning/home_io_control/issues/263)).

```yaml
climate:
  - platform: home_io_control
    name: "Bathroom towel dryer"
    io_device_id: "5E6F71"
    io_device_type: "electrical_heater"
    io_subtype: 1
    io_model: towel_dryer
    status_poll_interval: 60s
    occupancy:
      name: "Bathroom occupancy"
```

- **The sensor** shows register `0x013F`: on while its first byte reads 1, off while it reads 0, and no state until
  the dryer has answered. The register has a second byte that has only been seen as 0; the hub ignores it.
- **The dryer holds "occupied" for a while.** A Symphonik reported motion for about 6.5 minutes after a short
  visit and about 30 minutes after a long one (issue #263), so the hub catches a visit at the next poll. Choose a
  `status_poll_interval` of one or two minutes (60 s is the shortest); at the default of five minutes a short
  visit can pass between two polls.
- The block costs one register read per poll. A dryer without the sensor answers the read without a value or with
  the answer to the read before it; the sensor then stays without a state, and the hub logs that once and stops
  asking until the next boot. See [Readings that repeat the previous answer](#readings-that-repeat-the-previous-answer).
- The sensor shows what a read of the register returns, never the presence messages the dryer sends on its own.

> [!NOTE]
> Experimental. The register's meaning rests on the reports in issue #263, which read it in an empty room. A read of
> `1` while someone is in the room is not reported yet. Please report your dryer's result.

## Room sensors of a towel dryer

Some towel dryers measure the bathroom they hang in: the relative humidity, the temperature and the light level. The
`humidity:`, `room_temperature:` and `light_level:` blocks of a towel dryer show those three values as sensors, which
can start a fan when the air is humid or switch a light. A Thermor Symphonik reports them about every ten minutes
([issue #263](https://github.com/laberning/home_io_control/issues/263)).

```yaml
climate:
  - platform: home_io_control
    name: "Bathroom towel dryer"
    io_device_id: "5E6F71"
    io_device_type: "electrical_heater"
    io_subtype: 1
    io_model: towel_dryer
    status_poll_interval: 60s
    humidity:
      name: "Bathroom humidity"
    room_temperature:
      name: "Bathroom temperature"
    light_level:
      name: "Bathroom light level"
```

- **The sensors** show register `0x0140` after every poll of the dryer. The three blocks are independent, and one read
  of the register feeds all of them, so declaring three costs no more than declaring one.
- **The temperature is the room sensor's**, a reading of its own next to the current temperature on the card, which
  comes from another register; the two can differ.
- **The light level has no unit.** The dryer reports a count on its own scale, which fell from 10 to 0 over the hour
  reported in issue #263; it is not known to be lux, so the sensor shows the number as it is.
- **A change can show within seconds.** A Symphonik writes the register to its controller about every ten minutes and
  whenever someone comes or goes. When the hub has that controller's node id, it reads the dryer at once, as for any
  register a heater reports (see [Polling and read-back](#polling-and-read-back)); otherwise a change shows at the
  next poll. The value in the report is never shown: only the read decides.
- **A dryer without the sensors** answers the read with empty bytes, with the answer to the read before it or, like a
  Thermor Allure 3 G, with a light level of 0, a humidity of 100.0 % and a temperature of 0
  ([issue #285](https://github.com/laberning/home_io_control/issues/285)). No room gives these together, so all three
  sensors stay without a state, the hub logs that once and stops asking until the next boot. See
  [Readings that repeat the previous answer](#readings-that-repeat-the-previous-answer).

> [!NOTE]
> Experimental. How the register's seven bytes map onto the three values is read from the reports in issue #263 and
> fits them: the values move as a room does, but they have not been compared with a hygrometer and a thermometer next
> to a dryer. Compare them with yours and please report the result.

## Energy sensor

Many electric heaters count the energy they have used, in whole kilowatt-hours, and show the total on
their display. The optional `energy:` block shows that counter as a sensor, so in Home Assistant the
heater appears in the energy dashboard. The total matches the display of two Sauter Tahual radiators
([pull request 238](https://github.com/laberning/home_io_control/pull/238), corpus capture
`sauter_tahual_probe_energy_register`), reads correctly on three Sauter Hekla heaters
([issue #222](https://github.com/laberning/home_io_control/issues/222)), and matches the display of two
Sauter Alutu towel dryers ([issue #262](https://github.com/laberning/home_io_control/issues/262)).

```yaml
climate:
  - platform: home_io_control
    name: "Living room radiator"
    io_device_id: "65F57F"
    io_device_type: "electrical_heater"
    io_subtype: 1
    energy:
      name: "Living room radiator energy"
```

- **The sensor** shows register `0x0116` in kWh as the heater reports it (device class `energy`, state
  class `total_increasing`, no decimals), from a reply only: it has no state until the heater has
  answered, or when it answers without a value, and never starts at 0 on its own. The counter is in
  whole kilowatt-hours, so a heater of 500 W moves it about once in two hours at full power.
- **After the heater restarts, the total can go back a little.** A Thermor EMOTION 3 H read 9 kWh
  less after a restart (issue #228). You see a small negative step in the energy dashboard and a
  warning in the Home Assistant log.
- The block costs one register read per poll, and an entry without it reads nothing extra. A heater
  that answers the read without a value leaves the sensor without a state; the hub logs that once and
  stops asking for the register until the next boot.
- The key is accepted on a radiator (`io_subtype: 1` with no `io_model`), on `io_model: towel_dryer` and
  on `io_model: heater_with_light`, and rejected on a pilot-wire interface and every other device. A
  heater declared without `io_device_type` is rejected as well, because nothing says it has the
  register.
- There is no power sensor: Home Assistant can derive the power from the energy total with its Derivative
  helper.

> [!NOTE]
> Experimental except on a Sauter Tahual, a Sauter Hekla and a Sauter Alutu. Two Thermor EMOTION 3 H radiators
> ([issue #228](https://github.com/laberning/home_io_control/issues/228)) and two Atlantic Adelis towel
> dryers ([issue #202](https://github.com/laberning/home_io_control/issues/202)) answer the register, but
> nobody has compared their total with the display; neither has the owner of a Thermor Symphonik towel dryer
> ([issue #263](https://github.com/laberning/home_io_control/issues/263)). A vendor app
> may show a different total than the heater's own counter. Please compare yours and report the result.

## Boost and drying times

A boost or a drying run started on a towel dryer's panel lasts the time set there (a boost up to an hour, a drying
run up to two hours). Three optional sensors show the times, all in minutes.

```yaml
climate:
  - platform: home_io_control
    name: "Bathroom towel dryer"
    io_device_id: "BD684B"
    io_device_type: "electrical_heater"
    io_subtype: 1
    io_model: towel_dryer
    remaining_time:
      name: "Bathroom towel dryer time left"
    boost_duration:
      name: "Bathroom towel dryer boost duration"
    drying_duration:
      name: "Bathroom towel dryer drying duration"
```

- **`remaining_time:`** shows the minutes left of the run in progress: the boost's while a boost runs,
  rounded up to the minute, and the drying run's while drying runs. It shows 0 while neither runs. Right
  after you start or end a run from the hub it has no value until the next poll, about 45 seconds
  later, so the time left of an earlier run never shows as the new one's. The dryer reports the two in separate registers, so the hub reads the one that matches
  its temporary state, only while a run is on: an idle dryer costs no extra read. The sensor follows
  the poll, so the time left moves in steps of the `status_poll_interval`. With the default of 5 minutes
  it can look stuck, so set `status_poll_interval: 60s` on a towel dryer whose time left you watch.
  The shorter poll also helps a dryer with a weak signal: after a failed read, the next poll a minute
  later brings the value back.
- **`boost_duration:`** shows the duration of the current or last boost. The dryer updates it when a boost
  starts. Whether a change on the panel shows while nothing runs is not clear: on one Atlantic Adelis it showed
  one to three minutes later, and in a later check it did not show at all
  ([issue #202](https://github.com/laberning/home_io_control/issues/202)).
- **`drying_duration:`** shows the duration of the last drying run that was started. The dryer updates
  it when a run starts, so a change on the panel alone does not show until the next run.
- Each key costs one register read per poll, except `remaining_time:`, which reads a register while a
  run is on. The keys take every [sensor](https://esphome.io/components/sensor/) option. They are
  accepted on `io_model: towel_dryer` only, and rejected on every other device and on an entry without
  `io_device_type`. A dryer that answers a read without a value leaves that sensor without a state; the
  hub logs that once and stops asking for the register until the next boot.
- The sensors only show the times. On an Atlantic Adelis a boost or drying run started from the hub lasted
  the dryer's maximum, 60 or 120 minutes, while a run started on the panel lasted the panel's setting
  ([issue #202](https://github.com/laberning/home_io_control/issues/202)). The numbers in the next section
  give a run started from the hub a length of your choice (experimental).

> [!NOTE]
> Experimental. The registers were read on Atlantic Adelis units during a boost and a drying run, and the
> time left matched the display ([issue #202](https://github.com/laberning/home_io_control/issues/202),
> corpus captures `atlantic_adelis_probe_boost_remaining` and `atlantic_adelis_probe_register_01_sweep_drying`).
> On two Sauter Alutu dryers the time left counts down during a boost and a drying run with a 60 s poll
> ([issue #262](https://github.com/laberning/home_io_control/issues/262)).
> Please report whether the sensors match your dryer's display.

## Setting the durations

> [!NOTE]
> Confirmed on an Atlantic ADELIS 2 M: a boost and a drying run started from Home Assistant took the set 20 and 45
> minutes, the panel showed them, and the lengths were kept across a restart. A value written to the time-left register while a run was on
> became its time left at once, and a value written while nothing ran was acknowledged and dropped
> ([issue #202](https://github.com/laberning/home_io_control/issues/202)). Experimental on every other towel dryer;
> please report what yours does.

A run started from Home Assistant lasts the dryer's maximum, 60 minutes for a boost and 120 for a drying run, because
the dryer keeps the length of a run started over the radio nowhere the hub can read it. Two optional numbers give those
runs the length you choose, in whole minutes.

```yaml
climate:
  - platform: home_io_control
    name: "Bathroom towel dryer"
    io_device_id: "BD684B"
    io_device_type: "electrical_heater"
    io_subtype: 1
    io_model: towel_dryer
    boost_duration_setting:
      name: "Bathroom towel dryer boost length"
    drying_duration_setting:
      name: "Bathroom towel dryer drying length"
```

- **`boost_duration_setting:`** is the length of a boost, from 1 to 60 minutes. **`drying_duration_setting:`** is the
  length of a drying run, from 1 to 120 minutes. The hub keeps the value and shows it: the number has no state until
  you set one, and then keeps it across reboots and firmware updates. The hub saves it in the board's flash only when
  you change it. Replacing the board loses it, and the runs last the maximum until you set it again.
- Starting a boost or drying run from the climate card (the `boost` and `Drying` presets) writes the set length to
  the run's time-left register as soon as the dryer reports the run on. With no length set, nothing is written and
  the run lasts the maximum. A run you start on the dryer's panel keeps the length set on the panel; the hub never
  changes it.
- Setting the number while the dryer reports a run of that kind on also sets the time left of that run. While no run
  of that kind is on, the number only keeps the value for the next run. The hub judges that from the dryer's last
  poll, so set `status_poll_interval: 60s` if you change the number often during a run.
- A length above the maximum the dryer reports with its duration, or one the dryer does not acknowledge, is logged
  and the run lasts the maximum. The hub does not write before the dryer has reported that maximum, which the first
  poll brings.
- The numbers are independent of the `boost_duration:` and `drying_duration:` sensors, which keep showing the
  dryer's own register, the length of the last run. A write that the dryer accepts shows there at the next read.
- The numbers take every [number](https://esphome.io/components/number/) option, are accepted on
  `io_model: towel_dryer` only, and are rejected on every other device and on an entry without `io_device_type`.
  Each number also reads its duration register once per poll, like the sensor.
- The [`heating_control`](#the-heating_control-action) functions `set_boost_duration` and `set_drying_duration` write
  the time left of the run in progress and keep nothing.

If your dryer behaves differently, report its model and the log in
[issue #202](https://github.com/laberning/home_io_control/issues/202).

## Weather display of a towel dryer

> [!NOTE]
> Confirmed on a Thermor Allure 3 G ([issue #285](https://github.com/laberning/home_io_control/issues/285)): with
> the vendor bridge switched off, the hub's entities wrote the three registers below, read them back and the
> display followed. Which other towel dryers have the display is not known, so the entities are experimental on
> every other dryer. A dryer without the display
> shows no state for them. Please report your dryer's model and what its display did.

Some towel dryers show a small weather block on their display: the day's lowest and highest temperature and one
weather icon. Their vendor's bridge fills it. Three optional entities let you fill it instead, from any
forecast you choose.

```yaml
climate:
  - platform: home_io_control
    name: "Bathroom towel dryer"
    io_device_id: "495D02"
    io_device_type: "electrical_heater"
    io_subtype: 1
    io_model: towel_dryer
    weather_min_temperature:
      name: "Bathroom forecast minimum"
    weather_max_temperature:
      name: "Bathroom forecast maximum"
    weather_condition:
      name: "Bathroom forecast icon"
```

- **Each key is optional and writes only its own register.** `weather_min_temperature:` writes register `0x0150`,
  `weather_max_temperature:` register `0x0151` and `weather_condition:` register `0x0149`. On the Allure 3 G a
  maximum written alone and an icon written alone were displayed as sent. The keys are accepted on `io_model: towel_dryer` only,
  and are rejected on every other device and on an entry without `io_device_type`.
- **The two numbers take whole degrees Celsius** from -128 to 127, the span of the signed byte the register holds.
  A value with a fraction or outside that span is refused before anything is sent, with one log line. The hub
  sets no limit of its own: only forecasts from -6 to 20 degrees have been seen on a display. A maximum below the
  minimum is sent as it is and the display shows it as sent. Round the forecast to whole degrees before you write
  it.
- **The select offers the icons of the table below.** An option sends one code, shown in the last column; no other
  code can be written. Each icon is reached by two consecutive codes. The hub sends the code the vendor bridge was
  seen sending for the four icons the bridge sent (`sun`, `sun_cloud`, `cloud` and `sun_cloud_rain`), and the first
  code of the pair for the others. What the second code of a pair does differently, if anything, is not known.
- **The entities show what the dryer answers.** Each has no state until the first read, shows the value the dryer
  reads back after an acknowledged write, and shows a value another controller wrote at the next poll. Either code
  of a pair shows the pair's name. A code above 20 has no icon: the select keeps the name it had, as the dryer's
  display keeps its icon, and follows again when the register holds a code of the table. A write the dryer does not
  acknowledge leaves the old value and is logged.
- **Each entity costs one register read per poll.** A dryer without these registers answers the read without a value
  or with the answer to the read before it; the entity then stays without a state, and the hub logs that once and
  stops asking until the next boot. See
  [Readings that repeat the previous answer](#readings-that-repeat-the-previous-answer).
- **A running vendor bridge overwrites the values.** The bridge writes its own forecast about every three hours, and
  after a change of location in its app. The bridge's next send replaces whatever the hub wrote, and the
  entities show the bridge's values at the next poll. The entities are most useful without the bridge,
  or for a forecast the bridge does not have.
- The entities take every [number](https://esphome.io/components/number/) or
  [select](https://esphome.io/components/select/) option. The registers are not functions of the
  [`heating_control`](#the-heating_control-action) action.

| Option | Icon on the display | Codes | Code sent |
|---|---|---|---|
| `none` | `---`, the temperatures are hidden | 0 | 0 |
| `sun` | Sun | 1, 2 | 1 |
| `sun_cloud` | Sun behind a cloud | 3, 4 | 4 |
| `cloud` | Cloud | 5, 6 | 6 |
| `sun_cloud_snow` | Sun behind a cloud, snowflake | 7, 8 | 7 |
| `sun_cloud_lightning` | Sun behind a cloud, lightning | 9, 10 | 9 |
| `cloud_rain` | Cloud, rain | 11, 12 | 11 |
| `sun_cloud_rain` | Sun behind a cloud, rain | 13, 14 | 13 |
| `cloud_storm` | Cloud, storm | 15, 16 | 15 |
| `cloud_snow` | Cloud, snowflake | 17, 18 | 17 |
| `frost` | Frost | 19, 20 | 19 |

Every code in the table was written to the Allure 3 G one by one and its icon read from the display (issue #285).
A code above 20 kept the previous icon while the temperatures changed.

### Feeding the display from a forecast

The display has one icon for the whole day, so feed it the condition of the day's forecast and not the current
condition of the weather entity. An automation that runs at the interval you like (every three hours matches the
vendor bridge) does four things: it asks the weather integration for today's daily forecast, writes the lowest
temperature, rounded to whole degrees, to the minimum number, writes the highest to the maximum number, and
selects the option for the forecast's condition in the icon select. The Home Assistant documentation of the
[weather integration](https://www.home-assistant.io/integrations/weather/) describes how an automation reads a
forecast, and the numbers and the select are set with the standard `number.set_value` and `select.select_option`
actions of Home Assistant.

The table maps Home Assistant's weather conditions to the options. The first six rows are the mapping the reporter
of issue #285 used on an Allure 3 G; the rows marked as a suggestion are not tested.

| Weather condition | Option | |
|---|---|---|
| `sunny` | `sun` | Used in issue #285 |
| `partlycloudy` | `sun_cloud` | Used in issue #285 |
| `cloudy` | `cloud` | Used in issue #285 |
| `rainy`, `pouring` | `cloud_rain` | Used in issue #285 |
| `lightning` | `cloud_storm` | Used in issue #285 |
| `snowy` | `cloud_snow` | Used in issue #285 |
| `lightning-rainy` | `cloud_storm` | Suggestion |
| `snowy-rainy` | `cloud_snow` | Suggestion |
| `fog` | `cloud` | Suggestion |

The options `sun_cloud_rain`, `sun_cloud_snow`, `sun_cloud_lightning` and `frost` have no condition in the table; use
them where they suit your forecast. Choose `none` to hide the weather block.

## Setting the clock of a heater

> [!NOTE]
> Confirmed on a Thermor Allure 3 G ([issue #285](https://github.com/laberning/home_io_control/issues/285)), with
> the vendor bridge switched off: the clock was in step after a boot and the hub wrote nothing; after the clock was
> set an hour ahead on the dryer's panel, the next hourly check wrote it back and it held for more than 13 hours.
> The register is also read on Atlantic Adelis towel dryers and a Sauter Hekla
> ([issue #202](https://github.com/laberning/home_io_control/issues/202),
> [issue #222](https://github.com/laberning/home_io_control/issues/222)). Every other heater is experimental. Please
> report what the log says and whether the heater's display followed.

Atlantic-group heaters keep their own clock, and their weekly programme runs on it. The vendor's bridge sets that
clock; a heater that is paired with the hub alone is never given the time, so its programme can switch at the wrong
hours. With `sync_clock: true` on a heater's `climate:` entry and a `time:` entry on the hub, the hub sets the clock
of that heater to the local time of the `time:` entry:

```yaml
time:
  - platform: homeassistant
    id: house_time
    timezone: Europe/Berlin

home_io_control:
  time_id: house_time
  # ... the rest of the hub's configuration

climate:
  - platform: home_io_control
    name: "Towel Dryer"
    io_device_id: "4D5E6F"
    io_device_type: electrical_heater
    io_subtype: 1
    io_model: towel_dryer
    sync_clock: true
```

Without Home Assistant, use `platform: sntp` in place of `homeassistant`.

Set `timezone:` explicitly. The heater gets the local time of the `time:` entry, so its `timezone:` decides what the
heater shows and when its programme switches. When it is missing, ESPHome takes the time zone of the machine that
builds the firmware, which on a build container is often UTC, and every heater would be set one or two hours wrong.

`sync_clock:` is accepted on a radiator, `io_model: towel_dryer` and `io_model: heater_with_light`; it needs
`time_id:` on `home_io_control:`, and the configuration is refused without it. A heater without the key is never
read or written for its clock, whatever the hub has.

The hub does this at the heater's poll, once every register of the poll was answered, and only while the time source
has a valid time:

1. It reads the clock register `0x010F`. A heater that answers without a value, with another length than eight bytes,
   or with a copy of the register read before it does not hold the register: the log says once at INFO that the heater
   has no clock, and the hub leaves it alone until the next boot.
2. A clock within a minute of the hub's time, with the weekday that belongs to its date, is left alone (a DEBUG line
   shows both times). The next read is an hour later, so a change between summer and winter time is found within
   the hour.
3. Any other clock, one that was never set included, is written with the hub's local time, then read back. A read-back
   within ten seconds of the hub's time logs at INFO that the clock was set, with the old and the new time.
4. A write the heater does not acknowledge, or a read-back that is still off or silent, logs one warning that names the
   heater and both times, and the hub sends that heater no further clock write until the next boot.
5. A clock that is off again after three checks in a row each set it does not stay set: the hub logs one warning with
   the heater's time and its own and sends that heater no further clock write until the next boot. A check that finds
   the clock in step starts the count again.

The write does not start the short poll that a setting write does. A vendor bridge that is still running sets the same
register and may overwrite the hub's value; the hub's next hourly read finds that and sets it again. The vendor bridge
writes local time too, as measured on the Allure 3 G, so a bridge and a hub with the same time zone agree. A bridge that
sets another time before every hourly check ends the hub's writes after three sets (step 5), so give both the same
time zone. There is no entity and no `heating_control` function for the clock, and a water heater's clock is not
covered.

## Setpoint range of a radiator or towel dryer

The setpoint goes on the wire as a **16-bit little-endian value in tenths of a degree**
(`round(10 × °C)`, so 28.0 °C is `18 01`). This component accepts 7.0–28.0 °C, 28.0 being the
ceiling Atlantic radiator manuals document, and **rejects** anything outside that range rather than
clamping or truncating. Setpoints above 25.5 °C need the second byte, and that part
of the encoding is unverified on real hardware. If your radiator's own panel allows a different
maximum, that is worth reporting.

7.0–12.0 °C is the frost-protection (*hors-gel*) band on these radiators, not a comfort setpoint;
the panel's own comfort range starts at 12 °C. The codec still accepts 7–12 °C so a
frost-protection setpoint can be commanded directly.

## Temperature range of a thermostat

A heating temperature interface encodes its temperature over a range, assumed to be −40 to +80 °C.
`min_temperature:` and `max_temperature:` (each −50 to +100 °C, minimum below maximum) set another
one. They are the range the device encodes over. The card offers 5.0 to 30.0 °C, cut to that range,
so it never offers a target the device cannot take: with `min_temperature: 10` and
`max_temperature: 25` it offers 10.0 to 25.0 °C. A target outside the range (from an automation, since
the card stops at its ends) is refused with a warning in the log and nothing is sent. A heat pump uses
the fixed range −40 to +80 °C, so the keys are rejected there and on every other kind; its card offers
5.0 to 30.0 °C.

```yaml
climate:
  - platform: home_io_control
    name: "Thermostat"
    io_device_id: "6F7092"
    io_device_type: "heating_temperature_interface"
    min_temperature: -30   # optional: the range the thermostat encodes over
    max_temperature: 70
```

## The `heating_control` action

Takes `device_id`, `function`, and `value`. It reaches heaters that use the private register protocol
(`io_subtype: 1`); a plain heater is commanded through the `climate:` entity only. Each function
writes what it is told, whatever the heater runs. A function for a part only some heaters have is
refused on a kind of heater without that part, and nothing is sent: the durations exist on
`io_model: towel_dryer` only, and presence, open-window detection and
the window sensor on every other heater with a setpoint, not on a towel dryer. These are the kinds
that accept the matching YAML keys. A bare `set_comfort_setpoint` takes effect without a prior mode
write (confirmed on an AGILIA IO). `verified` is always `false`: an
acknowledged write means the heater took the frame, and the climate entity reads the register back to
show the result.

A function is named after the register it runs: `set_` plus the register's name for a register the
action writes, `read_` plus the name for one it reads. The name is also the register's label in the
device log.

| `function` | `value` | Effect |
|---|---|---|
| `read_paired_devices` | *(ignored)* | Reads the paired-device list (register `0x012C`); the ACK payload is logged at DEBUG. |
| `set_comfort_setpoint` | float °C, `7.0`–`28.0` | Setpoint (the comfort temperature, register `0x0103`), written whatever the heater runs. |
| `set_derogated_setpoint` | float °C, `7.0`–`28.0`, or `0` | A temporary override of the program (register `0x011D`) on a towel dryer or a radiator with a setpoint: it holds until the program's next change; any value that equals zero (`0`, `0.0`) cancels it. Confirmed in an eco period, `0` included, on a towel dryer (issue #202) and on a Thermor EMOTION 3 H radiator (issue #228); both refuse it in a comfort period; experimental on other heaters. See [A target set while the heater's program runs](../heating.md#a-target-set-while-the-heaters-program-runs). Refused on heaters without a program. |
| `set_operating_mode` | `auto` \| `manual` \| `prog` \| `off` | Operating mode. |
| `set_presence` | `on` \| `off` | Presence / absence (register `0x0110`). The AGILIA IO acknowledges it; no visible effect observed. A Sauter Hekla reports detected presence in the same register, which the `occupancy:` sensor shows. |
| `set_open_window_detection` | `on` \| `off` | Switches the heater's open-window detection on or off (register `0x0106`). |
| `set_boost_duration` | whole minutes, `1`–`60` | Sets the time left of a towel dryer's running boost by writing one byte of minutes to register `0x013A`, the one the dryer counts a boost down in. Experimental: on an ADELIS 2 M it is dropped while no boost runs, and it keeps no length for later runs (the [`boost_duration_setting:`](#setting-the-durations) number does). Refused until the dryer has reported its maximum, and for a value above it. |
| `set_drying_duration` | whole minutes, `1`–`120` | Sets the time left of a running drying run the same way, through register `0x013C`. Experimental. |
| `read_window_open` | *(ignored)* | Reads the heater's window sensor (register `0x010E`) and reports `window open` or `window closed` in the result `message`. |
| `read_setpoint_block` | *(ignored)* | Reads register `0x0130` (the comfort/eco/auto setpoint block). The payload is a `0x60` **read**; the device's clock register is `0x010F`, which the hub writes only for a heater with `sync_clock: true` (see [Setting the clock of a heater](#setting-the-clock-of-a-heater)). Provided for protocol exploration; the ACK payload is logged at DEBUG. |

```yaml
action: esphome.hioc_heltec_v2_heating_control
data:
  device_id: "FEEB22"
  function: set_comfort_setpoint
  value: "20.5"
```

An unknown function, an out-of-range temperature, or a non-climate `device_id` is reported in the
result event's `message` and nothing is transmitted. A `CMD_ERROR_RESP` from the device surfaces
its decoded result code in `result_code` / `result_code_name`. For `read_paired_devices` and
`read_setpoint_block` the `0x21` ACK payload is written to the DEBUG log; a `read_setpoint_block`
read returns the ~17-byte setpoint block, which can help settle the 25.5-vs-28 °C question on real
hardware.

### Old function names

The old names still work and send the same frames. Each call that uses one logs a warning and ends
the result event's `message` with the new name. The old names stop working after June 2027
([ADR 0109](../adr/0109-an-action-function-is-retired-in-two-stages.md)); change your automations to
the new ones before then.

| Old name | New name |
|---|---|
| `power_on` | `read_paired_devices` |
| `set_temperature` | `set_comfort_setpoint` |
| `set_mode` | `set_operating_mode` |
| `set_derogation` | `set_derogated_setpoint` |
| `midnight_sync` | `read_setpoint_block` |
| `window_open` | `read_window_open` |

## See also

- [Heaters and water heaters in Home Assistant](../heating.md) — what the card offers for each heater kind
- [Hub actions](actions.md) — how to trigger an action and read its result event
- [ESPHome Climate Component](https://esphome.io/components/climate/)
