# Supported devices
<!-- doxygen-label: supported_devices -->

Which IO-Homecontrol devices this project has been run against and how each one got onto the hub.
If your device is not listed, that usually means nobody has reported it yet rather than that it
fails — see [Getting your device added](#getting-your-device-added).

## How to read the tables

| Status | Meaning |
|---|---|
| ✅ **Confirmed** | Worked end to end on real hardware. |
| ⚠️ **Partial** | Some operations work and others reproducibly do not. The notes say which. |
| 📣 **Reported** | A field report says it works. Not reproduced here, and no capture in the corpus. |
| 🔍 **Traffic captured only** | Frames from this device are decoded in the corpus, but this project has never controlled it. |
| 🧪 **Experimental** | Worked on real devices in the first tests of the [2.4 GHz support](2-4-ghz.md), which is itself experimental. The notes name the capture; the behaviour without a capture was reported by the tester. |
| ❌ **Unsupported** | Tried and failed. The cause is either understood or under investigation. |

These words describe a single feature or key in the notes and on the pages:

| Word | Meaning |
|---|---|
| **experimental** | The feature is built and has run on at most one device, or rests on the protocol's public description. Hardware has not confirmed it yet; a report is welcome. |
| **untested** | No report from real hardware exists. |

**Route** is how the device got onto the hub, in these words; the notes and the device's page
give the gesture.

| Route | Meaning |
|---|---|
| Discover & Pair | [Discover & Pair](pairing.md), after the device's own pairing gesture or menu entry |
| Key extraction | [Key extraction](key-extraction.md) from a hub that already controls the device |
| 1W enrollment | [Enrolling the hub as a 1W remote](oneway-enrollment.md), for a device driven one-way |
| Pairing by address | [Pairing a device by address](pairing.md#pairing-a-device-by-address) |
| Shared key | The device uses the key of an installation the hub already holds a key for; it is declared, not paired |
| No key | The device answers without a key |
| None found | Every route tried has failed |
| Not recorded | The report does not say how the device got onto the hub |
| — | The hub has not controlled the device |

**Type** is the `io_device_type` to declare; the names are on
[Device types and manufacturers](device-types.md).

The notes name the evidence. "Corpus" entries are golden-frame recordings in
[tests/corpus/captures/](https://github.com/laberning/home_io_control/tree/main/tests/corpus/captures) —
real RF frames, replayed by the test suite, and the strongest kind of evidence here. Issue numbers
refer to the project's [issue tracker](https://github.com/laberning/home_io_control/issues). Where a
device has a page of its own, the details, the working YAML and the quirks are there.

A device's absence is not a verdict. The protocol is the same across the alliance's members, so an
unlisted cover-like device has a good chance of working with `io_device_type` set to the closest
match.

## Device matrix

### Somfy

| Device | Type | Status | Route | Notes |
|---|---|---|---|---|
| **Sunea IO awning motor** | `vertical_exterior_awning` | ✅ Confirmed | Discover & Pair | The project's reference motor, on all three radios; also driven over 1W. [Somfy Sunea IO](devices/somfy-sunea-io.md) |
| **Sunea IO 70/17**, **Sunea IO 40/17** (awning motors) | `horizontal_awning` | ✅ Confirmed | Discover & Pair | Issue #65. [Somfy Sunea IO](devices/somfy-sunea-io.md) |
| **Sunea IO on a vertical screen** | `vertical_exterior_awning` | 📣 Reported | Key extraction | Key from a TaHoma Switch. Set position with position updates, next to the TaHoma. Issue #27 |
| **MAESTRIA+ io** (screens, awnings) | `vertical_exterior_awning` | ✅ Confirmed | Discover & Pair or Key extraction | Eight motors in four reports. [Somfy MAESTRIA+ io](devices/somfy-maestria.md) |
| **J406 io**, also "J406io Protect" (exterior venetian blind) | `exterior_venetian_blind` | ✅ Confirmed | Discover & Pair | Position and tilt. [Somfy J406 io](devices/somfy-j406.md) |
| **RS100 IO** (mains) | `roller_shutter` | ✅ Confirmed | Discover & Pair or Pairing by address | No `low_power:`. [Somfy RS100 IO](devices/somfy-rs100.md) |
| **RS100 Solar** | `vertical_exterior_awning` / `roller_shutter` | ⚠️ Partial | Discover & Pair | `low_power: true`. One motor runs on 1W only (issue #187). [Somfy RS100 IO](devices/somfy-rs100.md) |
| **WireFree io solar roller shutter** (motor model not reported) | `roller_shutter` | 📣 Reported | Discover & Pair | `low_power: true`, `battery: true`. Four motors, issue #282. [Somfy WireFree io](devices/somfy-wirefree.md) |
| **OXIMO io**, **OXIMO 50 io** (mains roller shutter motors) | `roller_shutter` | ✅ Confirmed | Discover & Pair | PROG on the Smoove Origin io wall remote until the motor jogs, then Discover & Pair, one motor at a time. Three motors on one hub, issues #178 and #323. [Somfy shutter, blind and awning motors](devices/somfy-shutter-screen-motors.md) |
| **Oximo 40 Solar** | `roller_shutter` | 🔍 Traffic captured only | — | Corpus `somfy_oximo40_statuspoll_sx1262`. [Somfy shutter, blind and awning motors](devices/somfy-shutter-screen-motors.md) |
| **Sonesse 40 io** (interior blind motor) | `vertical_interior_blind` | 📣 Reported | Discover & Pair | Issue #196. [Somfy shutter, blind and awning motors](devices/somfy-shutter-screen-motors.md) |
| **Sunilus IO 50/12**, **Sunilus io** cassette awning | `horizontal_awning` | 📣 Reported | Discover & Pair (50/12); Not recorded (cassette awning) | Issues #65, #303. [Somfy shutter, blind and awning motors](devices/somfy-shutter-screen-motors.md) |
| **Horizontal awning**, model not reported | `horizontal_awning` | ✅ Confirmed | Discover & Pair | The hub inverts the direction by itself. [Somfy shutter, blind and awning motors](devices/somfy-shutter-screen-motors.md) |
| **Exterior venetian blinds**, model not reported | `exterior_venetian_blind` | 📣 Reported | Key extraction | Key from a TaHoma Switch. Ten blinds with position and tilt, issue #244. [Somfy shutter, blind and awning motors](devices/somfy-shutter-screen-motors.md) |
| **Awning actuator (IO Vertical)** | `vertical_exterior_awning` | ✅ Confirmed | Discover & Pair | Discovery only. Corpus `somfy_awning_discovery_lab_response` |
| **Pergola io motor** | `horizontal_awning` | ✅ Confirmed | Discover & Pair | One pergola needs `invert_position: true`. [Somfy pergola](devices/somfy-pergola.md) |
| **Bioclimatic pergola louvers** | `bioclimatic_pergola` | ✅ Confirmed | Key extraction | `sx1262_rx_bandwidth: 156.2` on SX1262. [Somfy pergola](devices/somfy-pergola.md) |
| **Sunea SCR 40 io** | not reported | ✅ Confirmed | Discover & Pair | Open, close, position. [Somfy pergola](devices/somfy-pergola.md) |
| **IO patio-roof motor** | `horizontal_awning`, 1W | ✅ Confirmed | 1W enrollment | Enrollment only; commands afterwards not reported. [Somfy pergola](devices/somfy-pergola.md) |
| **MOTO 1000 io garage drive** (sold by Wisniowski) | `garage_opener`, subtype 58 | 📣 Reported | Discover & Pair | Open, close, stop, Partial Position; no percent positions. [Garage and gate openers](devices/somfy-garage-gate-openers.md) |
| **Dexxo Smart io 800 garage door opener** | `garage_opener`, subtype 58 | 📣 Reported | Key extraction | Key from a TaHoma Switch. Open, close, stop, built-in light. [Garage and gate openers](devices/somfy-garage-gate-openers.md) |
| **Serenia 700 io garage door opener** | `garage_opener`, subtype 58, `low_power: true`, `battery: true` | 📣 Reported | Key extraction | Key from a TaHoma Switch. Open, close, stop. Issue #244. [Garage and gate openers](devices/somfy-garage-gate-openers.md) |
| **Elixo Smart io sliding gate opener** | `gate_opener`, subtype 58 | 📣 Reported | Key extraction | Key from a TaHoma Switch. Open, close, stop, Pedestrian Position button. Issue #244. [Garage and gate openers](devices/somfy-garage-gate-openers.md) |
| **Elixo 3S io swing gate opener** | `gate_opener`, subtype 58 | 📣 Reported | Key extraction | Key from a TaHoma Switch. Open, close, stop, light output. [Garage and gate openers](devices/somfy-garage-gate-openers.md) |
| **Izymo IO dimmer** | `light` | ✅ Confirmed | Discover & Pair or 1W enrollment | `dimmable: true`. Two-way and over 1W. [Somfy Izymo IO dimmer](devices/somfy-izymo-dimmer.md) |
| **Izymo io on/off receiver** | `on_off_switch`, subtype 2 | 📣 Reported | Discover & Pair | Switches on and off and follows a linked Situo 1 io Pure II. Issues #57, #263 |
| **White LED Receiver io** (4-output LED dimmer) | `light` | ✅ Confirmed | Discover & Pair or 1W enrollment | `dimmable: true`. [Somfy White LED Receiver io](devices/somfy-white-led-receiver.md) |
| **Pergola light that reports itself as "LIGHT VAR io"** | `light` | 📣 Reported | Discover & Pair | Pairs after a PROG hold of about 2 s on its Situo and is declared with `dimmable: true`; a level set with the Situo's wheel is read back. Heltec V2 clone / SX1276, issue #304 |

Somfy motors are also sold under other brands. The two awnings this project was originally built
for carry a "Heim & Haus" badge over a Somfy Sunea IO motor, so match your motor to a row by what
is inside the tube and not by the name on the awning.

Set `low_power: true` for a solar or battery motor and leave it out for a mains motor. The scan
reports which one a motor is (`power_save=`), and that is what to follow, not the model name. The
same holds over 1W.

### VELUX

[VELUX INTEGRA and the KLR/KLF/KUX family](devices/velux-integra.md) is the overview for these
rows and says which route fits which installation.

| Device | Type | Status | Route | Notes |
|---|---|---|---|---|
| **INTEGRA roof-window actuator** | `window_opener` | ✅ Confirmed | Key extraction | Key from a KLR 100, KLR 200 or KLF 200, then Scan Paired Devices. Adds a Ventilation Position button and, with `rain_sensor_poll_interval:`, a Rain sensor. [Roof windows](devices/velux-integra.md#roof-windows) |
| **INTEGRA solar roof window** (GGU C04) | `window_opener`, subtype 1 | 📣 Reported | Key extraction | Key from a KLR 100, then Scan Paired Devices. `low_power: true`, `battery: true`. Position and Ventilation Position on three windows, the rain sensor on one, issue #335. [Roof windows](devices/velux-integra.md#roof-windows) |
| **INTEGRA CVP flat roof window (060090)** | `window_opener`, subtype 1 | ✅ Confirmed (one reporter) | Key extraction | Key from a KLR 200. Position, rain sensor and opening in rain. [VELUX CVP flat roof window](devices/velux-cvp.md) |
| **INTEGRA CVP roof window (060090)** behind a KLI 311 | `window_opener`, 1W | 📣 Reported | 1W enrollment | Enrollment only; commands afterwards not reported. [VELUX CVP flat roof window](devices/velux-cvp.md) |
| **INTEGRA roller shutter, mains-wired** | `roller_shutter` | 📣 Reported | Key extraction | Key from a KLR 100 or KLR 200, then Scan Paired Devices. Runs without `low_power`. On one reporter's SX1262 board the shutter answered every test command, with the default reply preamble too; another reporter's shutter missed commands on an earlier version, with no newer report (issues #57, #87) |
| **SSL solar roller shutter** | `roller_shutter` | ⚠️ Partial | Discover & Pair after Gear on its KLI 313 or after a motor reset, or Key extraction | `low_power: true`. `stop` reaches it mid-travel, in some homes not on every attempt. `travel_speed:` changed the speed for one owner (issue #336). [VELUX SSL solar roller shutter](devices/velux-ssl.md) |
| **SML electric roller shutter** | `roller_shutter`, 1W or two-way | ✅ Confirmed over 1W (SX1276); 📣 Reported two-way (SX1262) | 1W enrollment or Discover & Pair | [SML electric roller shutter](devices/velux-integra.md#sml-electric-roller-shutter) |
| **DSL solar blackout blind** (MK04, MK06) | `vertical_interior_blind` | ✅ Confirmed (one reporter) | Discover & Pair or 1W enrollment | `low_power: true`, `battery: true`. [VELUX DSL solar blackout blind](devices/velux-dsl.md) |
| **Interior blinds behind a KLI 312**, model not reported | `interior_venetian_blind`, 1W | ✅ Confirmed | 1W enrollment | `low_power: true` and two `enrollment_classes`. [Enrolling the hub as a 1W remote](oneway-enrollment.md) |
| **SSS solar blackout awning** | `roller_shutter` two-way, `vertical_exterior_awning` over 1W | 📣 Reported | Discover & Pair or 1W enrollment | `low_power: true`. [SSS solar blackout awning](devices/velux-integra.md#sss-solar-blackout-awning) |
| **FSC solar pleated blind** (PK10) | `interior_venetian_blind`, 1W | 📣 Reported | 1W enrollment | [FSC solar pleated blind](devices/velux-integra.md#fsc-solar-pleated-blind) |
| **MSU 100100 5070WL solar awning screen** | `vertical_exterior_awning` | 📣 Reported | Not recorded | `low_power: true`. Open and close work; `stop` mid-travel is reported to work (one owner, issue #95) |
| **INTEGRA SOLAR blinds** | `vertical_interior_blind` | 📣 Reported | Key extraction | `low_power: true`, `battery: true`. Open, close and position. Three blinds, model not reported, key from a KLR 100 (issue #335). No capture |
| **KUX 100 / PK03 / PK04 wired bridge** | Bridge | 🔍 Traffic captured only | — | 3 corpus captures of KLR 200 ↔ KUX 100 traffic |

Scan Paired Devices reaches a solar or battery product without any setting; a command to one needs
`low_power: true` on its entry. A mains-wired product runs without it (issue #87).

### VELUX on 2.4 GHz

The 2.4 GHz variant needs a [co-processor board](2-4-ghz.md); the devices below are the ones tried so far. The
tests ran on a system key that was already known. Key extraction from a KLR 200 worked in a separate test; pairing a
device to the hub's own key has not been tried on 2.4 GHz.

| Device | Type | Status | Route | Notes |
|---|---|---|---|---|
| **VELUX skylight blind** | Not recorded | 🧪 Experimental | Not recorded | The key was known before the test. Open, close, stop and position, with the position reported back; a move started from the KLR 200 is followed to its end. 8 corpus captures |
| **KLR 200 remote** | Remote | 🧪 Experimental | Key extraction | Drives the same blinds. Its system key was extracted through the hub twice, and the tester confirmed the key. 3 corpus captures |
| **KLF 200 gateway** | Hub | 🔍 Traffic captured only | — | Corpus `velux_klf200_probe_status_poll_timed_2g4` |

[What works and what does not](2-4-ghz.md#what-works-and-what-does-not) says what was tried, and
[The captures behind the 2.4 GHz tests](2-4-ghz.md#the-captures-behind-the-24-ghz-tests) names the
captures.

### SIMU

| Device | Type | Status | Route | Notes |
|---|---|---|---|---|
| **T3.5 E BHz DC solar tubular motor** (Autosun 2 BHz) | `roller_shutter` | ✅ Confirmed | Discover & Pair | `low_power: true`. Six motors, issues #138, #149. [SIMU T3.5 E BHz DC](devices/simu-t35-bhz.md) |

SIMU also sells a **T3.5 EHz DC**, without the B. That motor uses SIMU-Hz at 433 MHz, not
IO-Homecontrol, so this project cannot control it. Check the motor label or its box for "E BHz"
before pairing; the [device page](devices/simu-t35-bhz.md#check-that-this-is-your-product) has the details.

### Heating and hot water

Electric heaters, towel dryers, water heaters and heat pumps of the Atlantic group (Atlantic,
Thermor, Sauter). What each one's card offers in Home Assistant is on
[Heaters and water heaters in Home Assistant](heating.md).

| Device | Kind | Status | Route | Notes |
|---|---|---|---|---|
| **Atlantic AGILIA IO** (electric radiator, display model) | Radiator with a setpoint | ✅ Confirmed | Discover & Pair | Three radiators, issue #165. [Atlantic AGILIA IO](devices/atlantic-agilia-io.md) |
| **Thermor EMOTION 3 H** (electric radiator) | Radiator with a setpoint | ✅ Confirmed | Discover & Pair | Two radiators, issue #228. [Thermor EMOTION 3 H](devices/thermor-emotion-3h.md) |
| **Sauter Hekla** (electric heater with a night light) | `io_model: heater_with_light` | ✅ Confirmed | Discover & Pair | Three heaters, alongside a Cozytouch, issue #222. [Sauter Hekla](devices/sauter-hekla.md) |
| **Sauter Tahual** (electric radiator) | Radiator with a setpoint | ⚠️ Partial | Not recorded | Declared like the AGILIA IO. Only the energy total is reported, and it equals the display on two radiators ([pull request 238](https://github.com/laberning/home_io_control/pull/238), corpus `sauter_tahual_probe_energy_register`). [Energy sensor](configuration/climate.md#energy-sensor) |
| **Atlantic Adelis** (towel dryer, "ADELIS 2 DIGIT" and "ADELIS 2 M") | `io_model: towel_dryer` | ✅ Confirmed | Discover & Pair | Three units, issues #202, #243. [Atlantic Adelis](devices/atlantic-adelis.md) |
| **Sauter Alutu 1750W** (towel dryer) | `io_model: towel_dryer` | ✅ Confirmed | Discover & Pair | Two units, issue #262. [Towel dryers of the Atlantic group](devices/atlantic-towel-dryers.md) |
| **Thermor Allure 3 G** (towel dryer) | `io_model: towel_dryer` | ✅ Confirmed (one reporter) | Shared key | Weather display and clock set from the hub, issue #285. [Towel dryers of the Atlantic group](devices/atlantic-towel-dryers.md) |
| **Thermor Riviera 2** (towel dryer) | `io_model: towel_dryer` | 📣 Reported | Discover & Pair | Answers product number `E725008`. Climate, boost, boost and drying durations, energy, heating level and remaining time work; presence reads clear, and humidity and room temperature stay unknown. Heltec V3 / SX1262, issue #334. [Towel dryers of the Atlantic group](devices/atlantic-towel-dryers.md#thermor-riviera-2) |
| **Thermor Symphonik** (towel dryer, right-hand version) | `io_model: towel_dryer` | 📣 Reported | Discover & Pair | One unit, issue #263; its extra sensors are experimental. [Towel dryers of the Atlantic group](devices/atlantic-towel-dryers.md) |
| **Thermor Interface Cozytouch for pilot-wire heaters** (ref. 450 251), **Atlantic pilot-wire interface** (ref. 602 251) | `io_model: pilot_wire_interface` | ✅ Confirmed | Shared key | It cannot be paired on its own. All six orders work; no level is reported back. On an SX1276 board set `radio_type: sx1276_software` (issues #228, #310). [Thermor Interface Cozytouch](devices/thermor-pilot-wire-interface.md) |
| **Atlantic Tatou Pilotage Intelligent Connecté** (electric radiator) | Climate | ⚠️ Partial | Discover & Pair | Pairing only, on an SX1262 board and with four `tuning:` lines. The owner's later try failed, no command has been reported yet, and an SX1276 board got no answer. Issue #199. [Atlantic Tatou](devices/atlantic-tatou.md) |
| **Atlantic Alfea Duo Extensa A.I.** (air-to-water heat pump) | `sensor:` entry | ⚠️ Partial | Shared key | Reads energy counters, temperatures and targets; sets each zone's comfort and eco temperature (experimental, untested with this hub; needs the TaHoma's `node_id` from key extraction). Three installations, on an SX1276 and two SX1262 boards; both zones' temperatures and targets match the unit and its thermostats. Issue #244. [Atlantic Alfea heat pump](devices/atlantic-heat-pump.md) |
| **Atlantic Naia** (gas boiler) | `sensor:` entry | ⚠️ Partial | No key | Reads temperatures, targets and gas counters; sets the modes and targets and overrides the target; a climate card shows the zone. Issue #281. [Atlantic Naia boiler](devices/atlantic-boiler.md) |
| **Atlantic Calypso Connecté** (heat-pump water heater) | Water heater | ✅ Confirmed | Discover & Pair | Readings, target, mode, boost and away; optional sensors for the operating hours, the air and the evaporator temperature, the tank size and the anti-legionella cycles. Three units: a 200 L one on an SX1276 board and two 250 L ones on SX1262 boards, one with readings only and one whose target and boost were set by firmware adapted from this project. Issues #198, #341. [Atlantic Calypso Connecté](devices/atlantic-calypso.md) |
| **Atlantic Calypso Split V2** (heat-pump water heater with an outdoor unit, 200 L) | `io_model: calypso_split` | ✅ Confirmed | Discover & Pair or Key extraction | Two units. Readings, optional sensors for the probes, the operating hours, the tank size and the anti-legionella cycles, target in three steps (a fixed 55 °C in automatic mode), mode, boost, away, clock, heating slots and operating range; whether the heat pump runs is experimental. Issues #308, #313. [Atlantic Calypso Split V2](devices/atlantic-calypso-split.md) |
| **Atlantic Calypso V2, wall-mounted** (heat-pump water heater, 100 L) | Water heater | 📣 Reported | Key extraction | Key from a Cozytouch bridge. Declared as the Calypso Connecté, without `io_model`. Temperature, target, mode, boost and away; the operating hours, the air and the evaporator temperature and `heat_pump_running:` and `electric_backup_running:` match its display, and the tank size, the anti-legionella cycles and the heating slots match the heater. Its display offers two targets, 50 and 55 °C. Also sold as the Thermor Aeromax VM100, see below. Issue #313. [Atlantic Calypso Connecté](devices/atlantic-calypso.md#the-wall-mounted-calypso-v2) |
| **Thermor Aeromax VM100, wall-mounted** (heat-pump water heater, 100 L) | Water heater | 📣 Reported | Discover & Pair | The same heater as the wall-mounted Calypso V2: it answers the same product number, `E722803`. Declared like it, without `io_model`. Paired on the first try. The water, air and evaporator temperatures and the anti-legionella setting match its display; a target of 55 °C, 62 °C in performance mode and the mode work from the hub. It keeps the operating ranges `time_slots`, `element_time_slots` and `around_the_clock` and heating slots of 12 hours or more. Boost (62 °C, ends by itself after 24 hours) and away (until turned off) work from the hub. Issues #309, #313. [Atlantic Calypso Connecté](devices/atlantic-calypso.md#the-wall-mounted-calypso-v2) |
| **Atlantic Explorer V4** (heat-pump water heater) | `io_model: explorer_v4` | ✅ Confirmed | Not recorded | Paired; the reports do not name the button. Readings, target, mode, boost and away on two units, a third reported in issue #311. [Atlantic Explorer V4](devices/atlantic-explorer-v4.md) |
| **Sauter Guelma connecté** (electric storage water heater, 80 L) | `io_model: electric_water_heater` | ✅ Confirmed | Not recorded | One heater, issue #247. [Sauter Guelma connecté](devices/sauter-guelma.md) |
| **Thermor Malicio** (flat electric storage water heater) | `io_model: electric_water_heater` | ⚠️ Partial | Not recorded | One heater; the absence between two dates, the clock, the hot water volume, the second water temperature, the fault code, the anti-legionella setting and the model name are experimental. Pull requests #315 to #319, #325 and #326. [Sauter Guelma connecté](devices/sauter-guelma.md) |
| **Sauter Pagosa Green** (heat-pump water heater, ref. 396007) | `domestic_hot_water`, subtype 0 | 📣 Reported | Key extraction | Key from a Cozytouch bridge. Works on an SX1276 board with `radio_type: sx1276_software`: status, boost, away and the sensors (water and air temperature, energy, operating hours, heating source), declared without `io_model`. With `radio_type: sx1276` the board receives almost none of its replies, most likely because it pauses between characters (see [Pauses between characters](hardware.md#pauses-between-characters)). Setting the mode and the target is untested. Discover & Pair has not completed. LilyGO T3 V1.6.1 / SX1276, issue #310 |

### Hubs you can take a key from

A vendor hub you already own hands its system key to this hub. [Key extraction](key-extraction.md)
describes the procedure and what to choose on each vendor hub.

| Hub | Status | Notes |
|---|---|---|
| **Somfy TaHoma Switch** | ✅ Confirmed | Corpus `somfy_tahoma_pairing_key_extraction_success_sx1276` |
| **Somfy Connectivity Kit** | ✅ Confirmed | Two extractions succeeded on SX1262 boards, issues #103 and #295. An earlier one stalled: corpus `somfy_connectivity_kit_pairing_key_extraction_stall` |
| **VELUX KLR 200 control pad** | ✅ Confirmed | First attempt, including the node verification round. Corpus `velux_klr200_pairing_key_extraction_success` |
| **VELUX KLR 300 control pad** | ✅ Confirmed | One tester on an SX1276 board, first attempt. Corpus `velux_klr300_pairing_key_extraction_success` |
| **VELUX KLR 100 control pad** | 📣 Reported | "Register product" with the Recover System Key switch on hands over the key: issues #57, #87, #335. Its Copy system is a second route: it answers a key request from another controller, and this component's discovery as a remote controller, but the key pull through the hub is untested (issue #242) |
| **VELUX KLF 200 gateway** | 📣 Reported | LilyGO T-ETH-Elite / SX1276, issue #195, and Heltec V4.3 / SX1262, issue #98. COPY PRODUCTS is not a route |
| **Atlantic Cozytouch bridge** | ⚠️ Partial | One extraction succeeded on the first try, on a LilyGO T3-S3 / SX1262, and the bridge kept working (issue #313). A second bridge sent its key to a LilyGO T3 V1.6.1 / SX1276 (issue #310). A third found the hub and sent no key (issue #222) |
| **VELUX KIG 300 hub** | ⚠️ Partial | One extraction succeeded, one stalled. 4 corpus captures |
| **Atlantic Navilink A59 thermostat** | ❌ Unsupported | In its key-sharing mode it refuses the key request as an unknown command (`0xFE 0x08`) and sends no key. One thermostat, Heltec V3 / SX1262, pull request #328 |
| **Somfy Nina io remote** | ❌ Unsupported | The Nina finds the hub, and the key transfer never follows. Heltec V3 / SX1262, issue #162 |
| **Freebox Delta** | ✅ Confirmed | Uses Discover & Pair with `pairing_key_transfer: pull`, not the Recover System Key switch. Issue #215. [Freebox Delta](devices/freebox-delta.md) |

The connected radiators of the Atlantic group need no hub for this: each hands over its key from
its own menu; see [Pairing an Atlantic, Thermor or Sauter heater](pairing-heaters.md).

### Remotes and sensors you can listen to

One-way senders the hub overhears. Add one to an entity's `linked_remotes:` to keep its state fresh,
or to `exposed_senders:` to fire sender events; see
[Linked remotes and sender events](configuration/remotes.md).

| Device | Status | Notes |
|---|---|---|
| **Somfy Smoove IO wall switch and remote** | ✅ Confirmed | Also re-pairs a reset Izymo. 8 corpus captures, corpus `somfy_smoove_enrollment_monitor_sx1276`, issue #27 |
| **Somfy Smoove 1 A/M io wall switch** | ✅ Confirmed | The hub hears its A/M flips, see [Auto/manual switches](configuration/remotes.md#automanual-switches); 4 corpus captures. Its motor refuses a move at automation priority on M (reported, pull request #268) and answers the hub's lock read with a lock; the read is experimental until a reporter's hardware confirms it, see [Automation lock](configuration/cover.md#automation-lock) |
| **Somfy Situo 1 io** | ✅ Confirmed | Its PROG hold decodes as an add-controller frame to `00003F` followed by two `0x20` frames, and opens the motor's 1W learning window (issue #147) |
| **Somfy Situo 1 io Pure II** | 📣 Reported | Its EXECUTE frames decode (open and stop, issue #270). As a linked remote it refreshes a MAESTRIA+ io screen (issue #270), an Izymo on/off receiver (issue #57), exterior venetian blinds (issue #244) and a horizontal awning (issue #289). Holding PROG on its back for about 2 s opens the awning's pairing window for Discover & Pair (issue #291) |
| **Somfy Situo 5 io Pure II** | ✅ Confirmed | Its PROG hold and EXECUTE frames decode, and a Somfy awning paired from that gesture |
| **Somfy Situo 5 Variation A/M io Pure II** | 📣 Reported | Each channel has its own sender address. Its EXECUTE frames decode (on and off), and as a linked remote it refreshes a pergola motor and a dimmable light. A turn of its wheel sends one `ACTIVATE_MODE` frame per turn that decodes as a dim step (`DIM UP 1`, `DIM DOWN 4`, see [Dim steps](configuration/remotes.md#dim-steps)); a linked light keeps its state and is read after the step, and one detent is 5 % on a LIGHT VAR io. Holding PROG on its back for about 2 s opens the pairing window for Discover & Pair. Issue #304 |
| **Somfy Situo 5 Variation io** | 📣 Reported | On exterior venetian blinds its UP, STOP and DOWN decode, and a turn of its wheel sends one `EXECUTE` frame per turn that decodes as a tilt step (`TILT +7%`, `TILT -56%`, see [Tilt steps](configuration/remotes.md#tilt-steps)). A linked cover of an exterior venetian blind adjusts its tilt by a step once an absolute tilt was sent or heard, and ignores steps before that ([Tilting the slats](configuration/oneway-transmit.md#tilting-the-slats)). One click toward more light reads `TILT +7%`. Pull request #306, capture `tests/corpus/captures/oneway/somfy_situo_5_variation_oneway_venetian_blind_wheel_sx1262.yaml` |
| **Somfy KeyGo io** (4-button remote) | 📣 Reported | Each button has its own sender address. Issue #244 |
| **Somfy Amy 1 Modes io wall switch** (5157855B) | 📣 Reported | OPEN, CLOSE and STOP fire one sender event per press, and as a linked remote it refreshes a WireFree io shutter. The `WRITE_PRIVATE` frames after a press are not decoded. Its room-temperature reports are recognised and do not trigger a read of the linked shutter; the value is not decoded yet. Issue #282 |
| **Somfy combined wind/rain protection station** | ✅ Confirmed | 2 corpus captures |
| **Somfy Eolis 3D WireFree IO wind sensor** | 📣 Reported | A standalone wind sensor that links directly to its awning motor |
| **SIMU BHz wall transmitter** (1 channel) | ✅ Confirmed | Its PROG press decodes as an add-controller frame and opens the motor's two-way pairing window |
| **VELUX KLI 310 universal wall remote** | ✅ Confirmed | OPEN, CLOSE and STOP decode, and a cover follows its presses as a linked remote: 20 of 20 presses heard (issue #230). Corpus `velux_kli310_discovery_alt_sweep` |
| **VELUX KLI 313 remote** (ships with the SML and SSL roller shutters and the SSS awning) | ✅ Confirmed | OPEN, CLOSE and STOP decode, and a one-way cover follows its presses (issue #74). Its Gear press opens an SSL shutter for Discover & Pair (issue #336). 3 corpus captures |
| **VELUX KLI 312 interior-blind remote** (label `3LI D12 WW`) | 📣 Reported | Its Gear press and its OPEN, CLOSE and STOP are reported from logs; no corpus capture. A second frame to the class `interior_venetian_blind` follows OPEN and CLOSE; what it does is not known. Issue #279 |
| **VELUX 3UR B01 WW remote** (type 860963) | ✅ Confirmed | OPEN, CLOSE and STOP fire sender events; UP is a `WRITE_PRIVATE` frame that is read as OPEN. Holding a button sends STOP on release. Paired with a VELUX INTEGRA CVP 060090 window and added to the window's `linked_remotes`, the window's cover follows OPEN, CLOSE and STOP, and the hub reads the stop position after a held button (issue #272). 4 corpus captures, pull request #283 |
| **VELUX 3LI D11 WW wall remote** | 📣 Reported | OPEN, CLOSE and STOP decode and fire sender events; STOP is sent twice per press, with two sequence numbers. Tested with a remote that was not paired with a VELUX product. Pull request #283 |

### Other manufacturers

| Device | Type | Status | Route | Notes |
|---|---|---|---|---|
| **Teleco white light receiver** (`WHITE1_TELECO`) | `light` | 📣 Reported | Key extraction | Key from a Somfy Connectivity Kit. On, off and levels with `dimmable: true`; the light reports levels set elsewhere back. Heltec V3.4 / SX1262, issue #295 |
| **Teleco RGB light receiver** (`RGB_TELECO`) | `light`, subtype 1 | 📣 Reported | Key extraction | Key from a Somfy Connectivity Kit. Takes commands and reports levels back; nothing was wired to its output, so the effect is unseen. Issue #295 |

Honeywell, Hörmann, Assa Abloy, Niko, WindowMaster, Renson, CIAT, Secuyou and Overkiz are names the
schema accepts, not devices anyone has reported. Only `somfy` and `velux` have a confirmed 1W wire
profile; see [Named manufacturers](device-types.md#named-manufacturers).

## Device pages

Each page says what works, how the product gets onto the hub, a configuration that works, and
its limits.

<!-- doxygen-subpages -->
- [Somfy Izymo IO dimmer](devices/somfy-izymo-dimmer.md)
- [Somfy Sunea IO](devices/somfy-sunea-io.md)
- [Somfy MAESTRIA+ io](devices/somfy-maestria.md)
- [Somfy J406 io exterior venetian blind](devices/somfy-j406.md)
- [Somfy RS100 IO](devices/somfy-rs100.md)
- [Somfy WireFree io solar roller shutter](devices/somfy-wirefree.md)
- [Somfy shutter, blind and awning motors](devices/somfy-shutter-screen-motors.md)
- [Somfy White LED Receiver io](devices/somfy-white-led-receiver.md)
- [Somfy pergola and patio-roof motors](devices/somfy-pergola.md)
- [Somfy garage and gate openers](devices/somfy-garage-gate-openers.md)
- [VELUX INTEGRA and the KLR/KLF/KUX family](devices/velux-integra.md)
- [VELUX SSL solar roller shutter](devices/velux-ssl.md)
- [VELUX DSL solar blackout blind](devices/velux-dsl.md)
- [VELUX CVP flat roof window](devices/velux-cvp.md)
- [SIMU T3.5 E BHz DC solar shutter motor](devices/simu-t35-bhz.md)
- [Atlantic AGILIA IO electric radiator](devices/atlantic-agilia-io.md)
- [Thermor EMOTION 3 H electric radiator](devices/thermor-emotion-3h.md)
- [Atlantic Adelis towel dryer](devices/atlantic-adelis.md)
- [Towel dryers of the Atlantic group: Alutu, Allure 3 G, Symphonik](devices/atlantic-towel-dryers.md)
- [Atlantic Tatou Pilotage Intelligent Connecté](devices/atlantic-tatou.md)
- [Sauter Hekla electric heater](devices/sauter-hekla.md)
- [Thermor Interface Cozytouch for pilot-wire heaters](devices/thermor-pilot-wire-interface.md)
- [Atlantic Calypso Connecté water heater](devices/atlantic-calypso.md)
- [Atlantic Calypso Split V2 water heater](devices/atlantic-calypso-split.md)
- [Atlantic Explorer V4 water heater](devices/atlantic-explorer-v4.md)
- [Sauter Guelma connecté water heater](devices/sauter-guelma.md)
- [Atlantic Alfea heat pump](devices/atlantic-heat-pump.md)
- [Atlantic Naia gas boiler](devices/atlantic-boiler.md)
- [Freebox Delta](devices/freebox-delta.md)
<!-- /doxygen-subpages -->

## Getting your device added

A report is welcome whether the device worked or not: a clean failure is as useful as a success,
and several rows above started as failures. A device listed above with a status you can improve
on, such as a 📣 Reported row you have a capture for, is worth an issue too.
[Reporting unsupported devices](contributing.md#reporting-unsupported-devices) says what to include
and how to capture a log.

## See also

- [Getting started](getting-started.md) — the whole path from a board to a working entity
- [Pairing](pairing.md) — Discover & Pair, for a device no hub has claimed
- [Key extraction](key-extraction.md) — the route when a hub already controls it
- [Device types and manufacturers](device-types.md) — the names `io_device_type` accepts
