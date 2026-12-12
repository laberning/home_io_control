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

"Not recorded" in the Route column means the report does not say how the device got onto the hub.

**Route** is how the device got onto the hub: [Discover & Pair](pairing.md),
[key extraction](key-extraction.md) from a hub that already controls it, or
[1W enrollment](configuration/oneway-transmit.md#enrolling-this-hub-as-a-controller) for a device
driven one-way. **Type** is the `io_device_type` to declare; the names are on
[Device types and manufacturers](device-types.md).

The notes name the evidence. "Corpus" entries are golden-frame recordings in
[tests/corpus/captures/](https://github.com/laberning/home_io_control/tree/main/tests/corpus/captures) —
real RF frames, replayed by the test suite, and the strongest kind of evidence here. Issue numbers
refer to the project's [issue tracker](https://github.com/laberning/home_io_control/issues). Where a
device has a page of its own, the details, the working YAML and the quirks are there.

A device's absence is not a verdict. The protocol is the same across the alliance's members, so an
unlisted cover-like actuator has a good chance of working with `io_device_type` set to the closest
match.

## Device matrix

### Somfy

| Device | Type | Status | Route | Notes |
|---|---|---|---|---|
| **Sunea IO awning motor** | `vertical_exterior_awning` | ✅ Confirmed | Discover & Pair | 31 corpus captures, all three radios. Over 1W: open, close, stop and the one-way cover's slider (timed stop and position frame) confirmed on a bench run. [Somfy Sunea IO](devices/somfy-sunea-io.md) |
| **Sunea IO 70/17**, **Sunea IO 40/17** (awning motors) | `horizontal_awning` | ✅ Confirmed | Discover & Pair | [Somfy Sunea IO](devices/somfy-sunea-io.md) |
| **MAESTRIA+ io** | The type the log prints: `vertical_exterior_awning` (awnings, zip screen) or `roller_shutter` | ✅ Confirmed | Discover & Pair where no two-way hub was involved; key extraction for one that was on a Connectivity Kit, where Discover & Pair did not succeed | Four motors paired on the first attempt on a Heltec V2 / SX1276: three awnings (issue #263) and a zip screen (issue #270). Position while moving (reported on the zip screen), and the position follows the original remote with `linked_remotes`; the remotes stay paired. `travel_speed` had no effect on the awnings, as on other Somfy motors ([Travel speed](configuration/cover.md#travel-speed)). Key extraction: Heltec V3.2 / SX1262, issue #103; three vertical screens with position while moving on a Heltec V3.4 / SX1262, issue #295. [Somfy Sunea IO](devices/somfy-sunea-io.md) |
| **Sunea IO on a vertical screen** | `vertical_exterior_awning` | 📣 Reported | Key extraction from a TaHoma Switch | Set position in both directions with position updates, next to the TaHoma, on a LilyGO T3 V1.6.1 / SX1276. Issue #27. Corpus `somfy_awning_exchange_priority_level_sx1276` holds a query from a TaHoma Switch |
| **Awning actuator (IO Vertical)** | `vertical_exterior_awning` | ✅ Confirmed | Discover & Pair | Discovery only. Corpus `somfy_awning_discovery_lab_response` |
| **Horizontal awning** (two units) | `horizontal_awning` | ✅ Confirmed | Discover & Pair | Direction is inverted automatically. Corpus `somfy_awning_discovery_spe_paired_rollcall`. Also reported on a LilyGO T3 V1.6.1 / SX1276: position reported, follows a linked Situo 1 io Pure II (issue #289), paired with Discover & Pair after a 2 s PROG hold on that remote (issue #291) |
| **Sunilus IO 50/12** (awning motor) | `horizontal_awning` | ✅ Confirmed | Discover & Pair | The pairing result read `key_exchange_failed` although the motor had taken the key; [Scan Paired Devices](scan-paired-devices.md) found it. Issue #65, corpus `somfy_sunilus_pairing_key_transfer_rejected_error` |
| **Sunilus io** cassette awning | `horizontal_awning` | 📣 Reported | Discovered by the hub; the route is not reported | Open, close and position on a Heltec V4.3 / SX1262, and the position follows a linked Situo 1 io. At the retracted end the motor stops with the bar against the cassette and reports 8 % open with Active Issue `EXECUTION_ERROR`, from Home Assistant and from the Situo alike. Issue #303 |
| **OXIMO io**, **OXIMO 50 io** (wired) roller shutter motors | `roller_shutter` | ✅ Confirmed | Two-way pairing | Open, close, stop, position. Two motors on one Heltec V2 / SX1276 hub, issue #178. The OXIMO 50 io advertises a 5 ms turnaround and drops the exchange when the hub answers its challenge even 5 ms late |
| **WireFree io solar roller shutter motor** (model not reported) | `roller_shutter` | 📣 Reported | Discover & Pair after PROG on its Amy 1 Modes io | `low_power: true`, `battery: true`. Four motors, each paired on the first attempt: open, close, stop, position and Favorite Position. Heltec V4.3 / SX1262, issue #282 |
| **Oximo 40 Solar tubular motor** | `roller_shutter` | 🔍 Traffic captured only | — | `low_power: true`. Corpus `somfy_oximo40_statuspoll_sx1262`, issue #45 |
| **RS100 IO** (mains) | `roller_shutter` | ✅ Confirmed | Discover & Pair on a motor that only knows a one-way remote; [pairing by address](pairing.md#pairing-a-device-by-address) for one a TaHoma holds, where Discover & Pair got no answer | No `low_power:`, and a short `status_poll_interval`. Five motors on a LilyGO T-Beam v1.2 / SX1276, [pull request #258](https://github.com/laberning/home_io_control/pull/258); two S&SO-RS100 io on a Heltec V3 / SX1262 with linked remotes, paired with Discover & Pair on the first attempt, issue #261; one on a Heemol LoRa V3 / SX1262, paired with Discover & Pair on the first attempt, issue #274. [Somfy RS100 IO](devices/somfy-rs100.md) |
| **RS100 Solar** | `vertical_exterior_awning` / `roller_shutter` | ⚠️ Partial | Discover & Pair; retry if the key exchange stalls | `low_power: true`. One motor runs on 1W only (issue #187). [Somfy RS100 IO](devices/somfy-rs100.md) |
| **Sonesse 40 io** (interior blind motor) | `vertical_interior_blind` | 📣 Reported | Discover & Pair | Commands and status reads without a failed exchange in a logged session. Heltec V4.3, issue #196 |
| **J406 IO shutter motor**, also "J406io Protect" | `exterior_venetian_blind` | ✅ Confirmed | Discover & Pair | Enumerates as `0x11`. Corpus `somfy_j406_discovery_1w_overheard` |
| **Exterior venetian blinds** (ten units, model not given) | `exterior_venetian_blind` | 📣 Reported | Key extraction from a TaHoma Switch | Open, close, stop, position and tilt; their Somfy io remotes and a Situo 1 io Pure II as `linked_remotes`. LilyGO T3 V2.1 / SX1276, issue #244 |
| **Pergola io motor** | `horizontal_awning` | ✅ Confirmed | Discover & Pair | One pergola needs `invert_position: true`. Issues #121, #304. [Somfy pergola](devices/somfy-pergola.md) |
| **Bioclimatic pergola louvers** | `bioclimatic_pergola` | ✅ Confirmed | Key extraction | `sx1262_rx_bandwidth: 156.2` on SX1262. Pull request #157. [Somfy pergola](devices/somfy-pergola.md) |
| **Sunea SCR 40 io** | not reported | ✅ Confirmed | Discover & Pair | Open, close, position. Issue #143. [Somfy pergola](devices/somfy-pergola.md) |
| **IO patio-roof motor** | `horizontal_awning`, 1W | ✅ Confirmed | 1W enrollment; Discover & Pair got no answer | Enrollment only; commands afterwards not reported. Issue #147. [Somfy pergola](devices/somfy-pergola.md) |
| **MOTO 1000 io garage drive** (sold by Wisniowski) | `garage_opener`, subtype 58 | 📣 Reported | Discover & Pair | Open, close, stop, Partial Position; no percent positions. Issue #163. [Garage and gate openers](devices/somfy-garage-gate-openers.md) |
| **Dexxo Smart io 800 garage door opener** | `garage_opener`, subtype 58 | 📣 Reported | Key extraction from a TaHoma Switch | Open, close, stop, built-in light. Issue #244. [Garage and gate openers](devices/somfy-garage-gate-openers.md) |
| **Elixo 3S io swing gate opener** | `gate_opener`, subtype 58 | 📣 Reported | Key extraction from a TaHoma Switch | Open, close, stop, light output. Issue #244. [Garage and gate openers](devices/somfy-garage-gate-openers.md) |
| **Izymo IO dimmer** | `light` | ✅ Confirmed | Discover & Pair | `dimmable: true`. Corpus captures on all three radios. [Somfy Izymo IO dimmer](devices/somfy-izymo-dimmer.md) |
| **Izymo IO dimmer, driven over 1W** | `light`, 1W | ✅ Confirmed | 1W enrollment | On and off confirmed; the one-way light entity with `dimmable: true` confirmed in both slider ways (`timed`, `frame`), 50 of 50 each, read back over two-way. [Somfy Izymo IO dimmer](devices/somfy-izymo-dimmer.md) |
| **Izymo io on/off receiver** | `on_off_switch`, subtype 2 | 📣 Reported | Discover & Pair | Switches on and off, follows a linked Situo 1 io Pure II. SX1262 module, [issue #57](https://github.com/laberning/home_io_control/issues/57); also on a Heltec V2 / SX1276 with a linked remote, issue #263 |
| **White LED Receiver io** (4-output LED dimmer) | `light` | ✅ Confirmed | Discover & Pair, once per output; 1W enrollment where an output never answers Discover & Pair | `dimmable: true`. Over 1W on, off and levels; instant with `execute_fp1: 0xC800`, a fade without it (issue #290). Issues #119, #121, #143, #290. [Somfy White LED Receiver io](devices/somfy-white-led-receiver.md) |
| **Pergola light that reports itself as "LIGHT VAR io"** | `light` | 📣 Reported | Discover & Pair after holding PROG on its Situo for about 2 s | `dimmable: true`. On, off and levels, and a level set with the Situo's wheel is read back. Heltec V2 clone / SX1276, issue #304 |

Tilt control is confirmed on a tilt-capable Somfy blind, with 8 corpus captures.

Somfy motors are also sold under other brands. The two awnings this project was originally built
for carry a "Heim & Haus" badge over a Somfy Sunea IO motor, so match your motor to a row by what
is inside the tube rather than by the name on the awning.

`low_power: true` on the solar Somfy motors is a reasoned starting point rather than a confirmed
setting: the option is meant for battery and solar actuators, and it is confirmed on solar VELUX products
(issues #95 and #114), but no RS100 Solar or Oximo report has compared it against `false` on the same
motor. A mains RS100 IO is the other case: it reports `power_save=always_alive` in the roll-call and
answers worse with the flag set, so set the option from what the roll-call reports rather than from
the model name.
Over 1W the same applies: a battery or solar one-way device needs `low_power: true`. Without it the
hub sends four short copies, which a mains-powered receiver obeys and a sleeping one misses
([ADR 0122](adr/0122-an-unset-one-way-low-power-sends-four-short-copies.md),
[Sending 1W commands](configuration/oneway-transmit.md#what-one-command-puts-on-the-air)).

### VELUX

All VELUX rows are described on [VELUX INTEGRA and the KLR/KLF/KUX family](devices/velux-integra.md).

| Device | Type | Status | Route | Notes |
|---|---|---|---|---|
| **INTEGRA roof-window actuator** | `window_opener` | ✅ Confirmed | Key extraction from a KLR 100, KLR 200 or KLF 200, then Scan Paired Devices | Adds a Ventilation Position button; `rain_sensor_poll_interval:` adds a Rain sensor. A type 4/1 window answers the sun level and battery level requests with "command unknown", reported with another controller. 5 corpus captures, issues #98, #242 |
| **INTEGRA roller shutter, mains-wired** | `roller_shutter` | 📣 Reported | Key extraction from a KLR 100 or KLR 200, then Scan Paired Devices | A 230 V installation, driven alongside two KLR 200s, issue #57. Runs without `low_power`. Two reporters on SX1262 boards see many unanswered commands, issue #87 |
| **SSL solar roller shutter** | `roller_shutter` | ⚠️ Partial | Discover & Pair right after a motor-side reset, or the key of a KLR 200 | `low_power: true`. `stop` reaches it mid-travel, but not on every attempt. [SSL solar roller shutter](devices/velux-integra.md#ssl-solar-roller-shutter), issue #240 |
| **MSU 100100 5070WL solar awning screen** | `vertical_exterior_awning` | 📣 Reported | Not recorded | `low_power: true`. Open and close work; `stop` mid-travel is reported to work (one owner, issue #95); how reliably is not known yet |
| **INTEGRA SOLAR blinds** | `vertical_interior_blind` | 📣 Reported | Not recorded | `low_power: true`. No capture |
| **SML electric roller shutter** | `roller_shutter`, 1W or two-way | ✅ Confirmed over 1W (SX1276); 📣 Reported two-way (SX1262) | 1W enrollment, or Discover & Pair after Gear on its KLI 310 | [SML electric roller shutter](devices/velux-integra.md#sml-electric-roller-shutter), issues #17, #230. A one-way cover with a `timed` slider is reported on shutters behind a KUX 110 (issue #74) |
| **Interior blinds behind a KLI 312** | `interior_venetian_blind`, 1W | ✅ Confirmed | 1W enrollment | Open, close, stop (SX1262). `low_power: true` and two `enrollment_classes`. A DSL MK06 solar blackout blind too: it starts from rest on the first press only with `low_power: true` (issue #279) |
| **DSL solar blackout blind** (MK04) | `vertical_interior_blind` | ✅ Confirmed (one reporter) | Discover & Pair after Gear on its KLI 312 | `low_power: true`, `battery: true`. Four blinds on a Heltec V4.3 / SX1262: position during the move and at its end, battery level. No sun level: it answers the request with "command unknown". One paired only after a full reset and pairing it with its KLI 312 again. Issue #57. A DSL MK06 paired after Gear on its KLI 312 too; set position, favourite position and stop mid-travel work (issue #279). Corpus `velux_dsl_statuspoll_close_with_remaining_time_predicted_end_read_sx1262` |
| **SSS solar blackout awning** | `roller_shutter` two-way, `vertical_exterior_awning` over 1W | 📣 Reported | Discover & Pair after Gear on its KLI 313 with `pairing_discovery_preamble_ms: 7` (no reset), or 1W enrollment | `low_power: true`. Two-way: open, close, stop mid-travel, set position, status, battery level; two SSS behind one KLI 313 pair one after the other (Gear and Discover & Pair once per awning). 1W: open, close, stop with `manufacturer: velux` and `execute_broadcast: all`; a one-way cover follows the KLI. SX1262, issue #74 |
| **FSC solar pleated blind** (PK10) | `interior_venetian_blind`, 1W | 📣 Reported | 1W enrollment; Discover & Pair got no answer | Open, close, stop; a one-way cover with a `timed` slider showed 48 % for 50 %. With a KLI 312, Heltec V4.2, issue #74 |
| **INTEGRA CVP flat roof window (060090)**, two-way | `window_opener`, subtype 1 | ✅ Confirmed (one reporter) | Key extraction from a KLR 200 | Open, close and set position, with position feedback; the rain sensor is read (`rain_sensor_poll_interval:`) and followed real rain in both directions, reading 100 % when wet; entities and a hub action work over MQTT from FHEM. [`force_open_device`](configuration/actions.md#force_open_device) does not lift its rain protection (result code 9). The action [`open_in_rain_device`](configuration/actions.md#open_in_rain_device) sends the two commands the KLR 200 remote sends to open it in rain; from the hub the window opened to 50 % and closed again by itself after about 15 minutes. Heltec V3 / SX1262, issue #272. Corpus `velux_klr200_exchange_rain_override_execute_pair` (the KLR 200's rain override) and `velux_window_exchange_rain_override_by_hub` (the hub's, with the window's replies) |
| **INTEGRA CVP roof window (060090)** behind a KLI 311 | `window_opener`, 1W | 📣 Reported | 1W enrollment; Discover & Pair got no answer | Enrollment only; commands afterwards not reported. Issue #249 |
| **KUX 100 / PK03 / PK04 wired bridge** | Bridge | 🔍 Traffic captured only | — | 3 corpus captures of KLR 200 ↔ KUX 100 traffic |

Devices behind an extracted VELUX key are often solar or battery powered. Scan Paired Devices
reaches them without any setting; a directed command to a solar or battery product needs
`low_power: true` on the device's entry. A mains-wired product runs without it (issue #87).

### VELUX on 2.4 GHz

The 2.4 GHz variant needs a [co-processor board](2-4-ghz.md); the devices below are the ones tried so far. The
tests ran on a system key that was already known. Key extraction from a KLR 200 worked in a separate test; pairing a
device to the hub's own key has not been tried on 2.4 GHz.

| Device | Type | Status | Route | Notes |
|---|---|---|---|---|
| **VELUX skylight blind** | Not recorded | 🧪 Experimental | Key already known | Open, close, stop and position with the position reported back. Corpus `velux_skylight_blind_exchange_execute_answer_46ms_2g4` and `velux_skylight_blind_exchange_execute_answer_47ms_2g4` (an authenticated open, and the longest answer delay the blind accepts), `velux_skylight_blind_exchange_move_to_half_2g4` (the hub moves the blind to 50 % and follows it to rest), `velux_skylight_blind_exchange_stop_short_train_2g4` (the hub stops it while it opens), `velux_skylight_blind_statuspoll_rewake_after_stop_2g4`, `velux_skylight_blind_statuspoll_hub_request_resting_2g4` and `velux_skylight_blind_statuspoll_hub_request_setting_off_2g4` (the hub's status read). A move started from the KLR 200 remote is followed to its end. A STOP pressed on the remote shows on the entity about 5 s later, after the hub's read wakes the resting blind (replayed from `velux_klr200_exchange_stop_while_moving_2g4` and `velux_skylight_blind_statuspoll_rewake_after_remote_stop_2g4`, not yet re-measured on hardware) |
| **KLR 200 remote** | Remote | 🧪 Experimental | Key extraction | Drives the same blinds. Its system key was extracted through the hub twice, and the tester confirmed the key; no capture. Corpus `velux_klr200_exchange_execute_open_2g4`, `velux_klr200_exchange_stop_while_moving_2g4` (a STOP from the remote while the blind moves), `velux_klr200_probe_status_poll_timed_2g4` |
| **KLF 200 gateway** | Hub | 🔍 Traffic captured only | — | Its traffic is in the corpus: `velux_klf200_probe_status_poll_timed_2g4` |

### SIMU

| Device | Type | Status | Route | Notes |
|---|---|---|---|---|
| **T3.5 E BHz DC solar tubular motor** (Autosun 2 BHz) | `roller_shutter` | ✅ Confirmed | Discover & Pair after PROG on its BHz transmitter | `low_power: true`. Six motors, issues #138, #149. [SIMU T3.5 E BHz DC](devices/simu-t35-bhz.md) |

SIMU also sells a **T3.5 EHz DC**, without the B. That motor uses SIMU-Hz at 433 MHz, not
io-homecontrol, so this project cannot control it. Check the motor label or its box for "E BHz"
before pairing; the [device page](devices/simu-t35-bhz.md#check-the-motor-first) has the details.

### Heating and hot water

Electric heaters, towel dryers, water heaters and heat pumps of the Atlantic group (Atlantic,
Thermor, Sauter). What each one's card offers in Home Assistant is on
[Heaters and water heaters in Home Assistant](heating.md).

| Device | Kind | Status | Route | Notes |
|---|---|---|---|---|
| **Atlantic AGILIA IO** (electric radiator, display model) | Radiator with a setpoint | ✅ Confirmed | Discover & Pair from the radiator's menu | Three radiators, issue #165. [Atlantic AGILIA IO](devices/atlantic-agilia-io.md) |
| **Thermor EMOTION 3 H** (electric radiator) | Radiator with a setpoint | ✅ Confirmed | Discover & Pair from the radiator's menu | Two radiators, issue #228. A target in `auto` changes the comfort temperature in a comfort period and in AUTO, and is a temporary override in an eco period of PROG. [Thermor EMOTION 3 H](devices/thermor-emotion-3h.md) |
| **Sauter Hekla** (electric heater with a night light) | `io_model: heater_with_light` | ✅ Confirmed | Discover & Pair from the heater's menu | Three heaters, alongside a Cozytouch, issue #222. [Sauter Hekla](devices/sauter-hekla.md) |
| **Sauter Tahual** (electric radiator) | Radiator with a setpoint | ⚠️ Partial | Not recorded | Reports `0x34/1`, so it is declared like the AGILIA IO, with no `io_model`. Only the energy total is reported, read by the contributor's own build of the `energy:` sensor and equal to the display on two radiators ([pull request 238](https://github.com/laberning/home_io_control/pull/238), corpus `sauter_tahual_probe_energy_register`). See [Energy sensor](configuration/climate.md#energy-sensor) |
| **Atlantic Adelis** (towel dryer, "ADELIS 2 DIGIT" and "ADELIS 2 M") | `io_model: towel_dryer` | ✅ Confirmed | Discover & Pair from the dryer's menu | Three units, issues #202, #243. Setting the [boost and drying lengths](configuration/climate.md#setting-the-durations) is confirmed on the ADELIS 2 M: the hub keeps them and writes them to a run it starts; the ADELIS 2 M refuses a write of its [central-heating mode](configuration/climate.md#central-heating-mode-sensor). [Atlantic Adelis](devices/atlantic-adelis.md). Setting the dryer's clock from the hub's time source with [`sync_clock:`](configuration/climate.md#setting-the-clock-of-a-heater) is experimental and untested. |
| **Sauter Alutu 1750W** (towel dryer) | `io_model: towel_dryer` | ✅ Confirmed | Discover & Pair from the dryer's menu | Two units: mode, target, boost, drying, the durations, the time left of a boost or drying run (with `status_poll_interval: 60s`) and the energy total, which matches the dryer's display. Boost and drying do not start while the dryer is off. Issue #262. Setting the dryer's clock from the hub's time source with [`sync_clock:`](configuration/climate.md#setting-the-clock-of-a-heater) is experimental and untested. |
| **Thermor Symphonik** (towel dryer, right-hand version) | `io_model: towel_dryer` | 📣 Reported | Discover & Pair from the dryer's menu | One unit on an SX1276 board: target, boost, the heating level and the durations; the energy total has not been compared with the display. Its presence sensor is offered as the experimental [`occupancy:`](configuration/climate.md#presence-sensor-of-a-towel-dryer) sensor; a read of it while someone is in the room is not reported yet. Its humidity, temperature and light level are offered as the experimental [`humidity:`, `room_temperature:` and `light_level:`](configuration/climate.md#room-sensors-of-a-towel-dryer) sensors; their values are not yet compared with a hygrometer and a thermometer. Setting the durations is [experimental and untested](configuration/climate.md#setting-the-durations). Issue #263. Setting the dryer's clock from the hub's time source with [`sync_clock:`](configuration/climate.md#setting-the-clock-of-a-heater) is experimental and untested. |
| **Thermor Allure 3 G** (towel dryer) | `io_model: towel_dryer` | ✅ Confirmed (one reporter) | The key of its Cozytouch installation | One unit on an SX1262 board beside a Cozytouch bridge: with the vendor bridge switched off, the hub's [`weather_min_temperature:`, `weather_max_temperature:` and `weather_condition:`](configuration/climate.md#weather-display-of-a-towel-dryer) entities wrote the forecast of the dryer's weather display, read it back and the display followed, driven by an automation from a weather forecast. [`sync_clock:`](configuration/climate.md#setting-the-clock-of-a-heater) set the dryer's clock, which had been moved an hour on the panel, and it held for more than 13 hours. A running vendor bridge overwrites the forecast at its next send and sets the clock itself. Issue #285. |
| **Thermor Interface Cozytouch for pilot-wire heaters** (ref. 450 251), **Atlantic pilot-wire interface** (ref. 602 251) | `io_model: pilot_wire_interface` | ✅ Confirmed | The key of its Cozytouch installation; it cannot be paired on its own | All six orders work; no level is reported back. `low_power: true`. On an SX1262 board every command is confirmed. Issue #228 (Thermor, SX1276), pull request #302 (two Atlantic, SX1262). [Thermor Interface Cozytouch](devices/thermor-pilot-wire-interface.md) |
| **Atlantic Tatou Pilotage Intelligent Connecté** (electric radiator) | — | ❌ Unsupported | Discover & Pair gets no answer | Its key has not been retrieved. Discovery on every channel, key extraction and a key pull were tried without a key. SX1276 board, issue #199 |
| **Atlantic Alfea Duo Extensa A.I.** (air-to-water heat pump) | `sensor:` entry | ⚠️ Partial | The key of the installation it belongs to | Reads the heating and hot-water energy counters, the first zone's temperature and target, the hot-water target and, experimentally, the outdoor temperature and the second zone's temperature and target, alongside the installation's TaHoma; writes nothing. Issue #244. [Atlantic Alfea heat pump](devices/atlantic-heat-pump.md) |
| **Atlantic Naia** (gas boiler) | `sensor:` entry | ⚠️ Partial | No key: its reads are not authenticated | Reads the zone temperature, the heating target, the comfort and eco targets, the hot-water target, the total, heating and hot-water gas counters, the heating period and the error code, alongside the installation's TaHoma; sets the heating mode, the comfort, eco and hot-water targets and the hot-water mode, and switches heating, hot water and its boost. Issue #281. [Atlantic Naia boiler](devices/atlantic-boiler.md) |
| **Atlantic Calypso Connecté** (heat-pump water heater) | Water heater | ✅ Confirmed | Discover & Pair | Readings, target, mode, boost and away; takes only its own fixed targets. Issue #198. [Atlantic Calypso Connecté](devices/atlantic-calypso.md) |
| **Atlantic Calypso Split V2** (heat-pump water heater with an outdoor unit, 200 L) | `io_model: calypso_split` | ⚠️ Partial | Discover & Pair | One unit on an SX1262 board: the water temperature, mode, energy total (matches the display), boost and the electric backup sensor work. The heater sets no heat pump flag, so the experimental `heating:` sensor takes the heat pump sensor's place. The experimental target is read and written in the heater's three steps, 50, 52 and 55 °C, and shows none in automatic mode or away. The experimental `top_temperature:`, `air_temperature:` and operating hours match the installer menu. A connectivity reset on the heater gives it a new address. Issue #308. [Atlantic Calypso Split V2](devices/atlantic-calypso-split.md) |
| **Atlantic Explorer V4** (heat-pump water heater) | `io_model: explorer_v4` | ✅ Confirmed | Pairing | Readings, target, mode, boost and away on two units. Pull request #252 and issue #198. [Atlantic Explorer V4](devices/atlantic-explorer-v4.md) |
| **Sauter Guelma connecté** (electric storage water heater, 80 L) | `io_model: electric_water_heater` | ✅ Confirmed | Not recorded | One heater, issue #247. [Sauter Guelma connecté](devices/sauter-guelma.md) |
| **Sauter Pagosa Green** (heat-pump water heater, ref. 396007) | `domestic_hot_water`, subtype 0 | ❌ Unsupported | Discover & Pair is answered now and then, the key exchange never starts | Under investigation. The heater answers discovery in a small share of the attempts and never the confirm that follows. LilyGO T3 V1.6.1 / SX1276, issue #310 |

### Hubs you can take a key from

A vendor hub you already own hands its installation key to this component, and keeps working
alongside it. [Key extraction](key-extraction.md) describes the procedure.

| Hub | Status | What to press on the hub | Notes |
|---|---|---|---|
| **Somfy TaHoma Switch** | ✅ Confirmed | Its "add a device" wizard | Corpus `somfy_tahoma_pairing_key_extraction_success_sx1276` |
| **Somfy Connectivity Kit** | ✅ Confirmed | Its "add a device" wizard, with a Smoove-type control point | Two extractions succeeded on SX1262 boards, issues #103 and #295. An earlier one stalled: corpus `somfy_connectivity_kit_pairing_key_extraction_stall` |
| **VELUX KLR 200 control pad** | ✅ Confirmed | "Register product" | First attempt, including the node verification round. Corpus `velux_klr200_pairing_key_extraction_success` |
| **VELUX KLR 300 control pad** | ✅ Confirmed | "Search for new products" | One tester on an SX1276 board, first attempt. Corpus `velux_klr300_pairing_key_extraction_success` |
| **VELUX KLR 100 control pad** | 📣 Reported | "Register product" | Issue #87. Its Copy system answers a key request too, reported with another controller. While Copy system runs, the pad answers this component's discovery as a remote controller; the key pull through the hub is untested (issue #242) |
| **VELUX KLF 200 gateway** | 📣 Reported | **SEARCH FOR PRODUCTS**, repeated while the switch is armed | LilyGO T-ETH-Elite / SX1276, issue #195, and Heltec V4.3 / SX1262, issue #98. COPY PRODUCTS is not a route |
| **VELUX KIG 300 hub** | ⚠️ Partial | Not recorded | One extraction succeeded, one stalled. 4 corpus captures |
| **Somfy Nina io remote** | ❌ Unsupported | Not recorded | The Nina finds the hub, and the key transfer never follows. Heltec V3 / SX1262, issue #162 |
| **Freebox Delta** | ✅ Confirmed | "Share your network" in the Freebox app | Uses Discover & Pair with `pairing_key_transfer: pull`, not the Recover System Key switch. Issue #215. [Freebox Delta](devices/freebox-delta.md) |

The connected radiators of the Atlantic group need no hub for this: each hands over its key from
its own menu; see [Devices that hand over their own key](pairing.md#devices-that-hand-over-their-own-key).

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
| **Somfy Situo 5 Variation io** | 📣 Reported | On exterior venetian blinds its UP, STOP and DOWN decode, and a turn of its wheel sends one `EXECUTE` frame per turn that decodes as a tilt step (`TILT +7%`, `TILT -56%`, see [Tilt steps](configuration/remotes.md#tilt-steps)). A linked cover of an exterior venetian blind adjusts its tilt by a step once an absolute tilt was sent or heard, and ignores steps before that ([Tilting the slats](configuration/oneway-transmit.md#tilting-the-slats), experimental). Pull request #306, capture `tests/corpus/captures/oneway/somfy_situo_5_variation_oneway_venetian_blind_wheel_sx1262.yaml` |
| **Somfy KeyGo io** (4-button remote) | 📣 Reported | Each button has its own sender address. Issue #244 |
| **Somfy Amy 1 Modes io wall switch** (5157855B) | 📣 Reported | OPEN, CLOSE and STOP fire one sender event per press, and as a linked remote it refreshes a WireFree io shutter. The `WRITE_PRIVATE` frames after a press are not decoded. Its room-temperature reports are recognised and do not trigger a read of the linked shutter; the value is not decoded yet. Issue #282 |
| **Somfy combined wind/rain protection station** | ✅ Confirmed | 2 corpus captures |
| **Somfy Eolis 3D WireFree IO wind sensor** | 📣 Reported | A standalone wind sensor that links directly to its awning motor |
| **SIMU BHz wall transmitter** (1 channel) | ✅ Confirmed | Its PROG press decodes as an add-controller frame and opens the motor's two-way pairing window |
| **VELUX KLI 310 universal wall remote** | ✅ Confirmed | OPEN, CLOSE and STOP decode, and a cover follows its presses as a linked remote: 20 of 20 presses heard (issue #230). Corpus `velux_kli310_discovery_alt_sweep` |
| **VELUX KLI 313 remote** (ships with the SML roller shutter and the SSS awning) | ✅ Confirmed | OPEN, CLOSE and STOP decode, and a one-way cover follows its presses (issue #74). 3 corpus captures |
| **VELUX KLI 312 interior-blind remote** (label `3LI D12 WW`) | 📣 Reported | Its Gear press and its OPEN, CLOSE and STOP are reported from logs; no corpus capture. A second frame to the class `interior_venetian_blind` follows OPEN and CLOSE; what it does is not known. Issue #279 |
| **VELUX 3UR B01 WW remote** (type 860963) | ✅ Confirmed | OPEN, CLOSE and STOP fire sender events; UP is a `WRITE_PRIVATE` frame that is read as OPEN. Holding a button sends STOP on release. Paired with a VELUX INTEGRA CVP 060090 window and added to the window's `linked_remotes`, the window's cover follows OPEN, CLOSE and STOP, and the hub reads the stop position after a held button (issue #272). 4 corpus captures, pull request #283 |
| **VELUX 3LI D11 WW wall remote** | 📣 Reported | OPEN, CLOSE and STOP decode and fire sender events; STOP is sent twice per press, with two sequence numbers. Tested with a remote that was not paired with a VELUX product. Pull request #283 |

### Other manufacturers

| Device | Type | Status | Route | Notes |
|---|---|---|---|---|
| **Teleco white light receiver** (`WHITE1_TELECO`) | `light` | 📣 Reported | Key extraction from a Somfy Connectivity Kit | On, off and levels with `dimmable: true`; the light reports levels set elsewhere back. Heltec V3.4 / SX1262, issue #295 |
| **Teleco RGB light receiver** (`RGB_TELECO`) | `light`, subtype 1 | 📣 Reported | Key extraction from a Somfy Connectivity Kit | Takes commands and reports levels back; nothing was wired to its output, so the effect is unseen. Issue #295 |

Honeywell, Hörmann, Assa Abloy, Niko, WindowMaster, Renson, CIAT, Secuyou and Overkiz are names the
schema accepts, not devices anyone has reported. Only `somfy` and `velux` have a verified 1W wire
profile; see [Named manufacturers](device-types.md#named-manufacturers).

## Device pages

These devices have enough evidence behind them to be worth a page of their own.

<!-- doxygen-subpages -->
- [Somfy Izymo IO dimmer](devices/somfy-izymo-dimmer.md)
- [Somfy Sunea IO](devices/somfy-sunea-io.md)
- [Somfy RS100 IO](devices/somfy-rs100.md)
- [Somfy White LED Receiver io](devices/somfy-white-led-receiver.md)
- [Somfy pergola and patio-roof motors](devices/somfy-pergola.md)
- [Somfy garage and gate openers](devices/somfy-garage-gate-openers.md)
- [VELUX INTEGRA and the KLR/KLF/KUX family](devices/velux-integra.md)
- [SIMU T3.5 E BHz DC solar shutter motor](devices/simu-t35-bhz.md)
- [Atlantic AGILIA IO electric radiator](devices/atlantic-agilia-io.md)
- [Thermor EMOTION 3 H electric radiator](devices/thermor-emotion-3h.md)
- [Atlantic Adelis towel dryer](devices/atlantic-adelis.md)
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

A report is welcome whether the device worked or not — a clean failure is as useful as a success,
and several rows above started as failures.

Open an issue with:

- **The device**: vendor, model, and the catalogue number if you have it.
- **What you tried**: Discover & Pair, key extraction, or 1W enrollment.
- **What happened**: paired and moves, paired but nothing moves, never found, and so on.
- **Your board and radio**: for example Heltec V3 with `radio_type: sx1262`.
- **The "Last Pairing Result" sensor**, if pairing got that far. It carries the device type, the
  node ID, and a machine-readable outcome — see [Pairing](pairing.md).
- **Logs** around the attempt, if you can capture them. Build with `-DIOHOME_FRAME_LOG` as well
  as `DEBUG` logging. Both settings are in
  [Reporting unsupported devices](contributing.md#reporting-unsupported-devices).

If the device is listed above with a status you can improve on — you got a 📣 Reported row working,
or you have a capture for a 🔍 row — that is worth an issue too. It is how rows move up.

## See also

- [Getting started](getting-started.md) — the whole path from a board to a working entity
- [Pairing](pairing.md) — Discover & Pair, for a device no hub has claimed
- [Key extraction](key-extraction.md) — the route when a hub already controls it
- [Device types and manufacturers](device-types.md) — the names `io_device_type` accepts
