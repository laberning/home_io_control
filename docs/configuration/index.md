# Configuration reference
<!-- doxygen-label: cfg_index -->

Every YAML key this component accepts, grouped by what it configures.

## How these pages are organised

The hub comes first: one `home_io_control:` block per board, holding the radio pins and the
installation's identity. Everything else attaches to it.

| Page | What it configures |
|---|---|
| This page | The `home_io_control:` hub block, and the options every entity shares |
| [Covers](cover.md) | `cover:` — shutters, blinds, awnings, openers, curtains |
| [Lights, locks and switches](light-lock-switch.md) | `light:`, `lock:`, `switch:` |
| [Heating and climate](climate.md) | `climate:` — electric radiators, towel dryers and pilot-wire interfaces; thermostats and generic heat pumps, untested on hardware |
| [Exterior heating](fan.md) | `fan:` — terrace and patio heaters, untested on hardware |
| [Water heaters](water-heater.md) | `water_heater:` — domestic hot water heaters |
| [Sensor-only devices](sensor.md) | `sensor:` — devices that only keep values to read, such as a heat pump's energy counters |
| [Hub actions](actions.md) | Hub-level actions such as `rename_device` and `scan_paired_devices`, from Home Assistant or the device's own automations, and `on_action_result:` |
| [Linked remotes and sender events](remotes.md) | `linked_remotes:`, `exposed_senders:` |
| [Sending 1W commands](oneway-transmit.md) | `oneway_controllers:` — driving devices that only listen for a remote |
| [Radio tuning](tuning.md) | `tuning:` — radio timing and discovery parameters |
| [Using the hub over MQTT](../mqtt.md) | `mqtt:` with or without `api:`, for systems other than Home Assistant |
| [Using the hub with FHEM](../fhem.md) | A roof window in FHEM over MQTT, step by step |

## The `home_io_control:` hub block

One per board. It owns the radio and the installation's identity, and every entity attaches to it.

The pins below are for a Heltec WiFi LoRa 32 (V3) and its SX1262 — take the ones for your own board
from [Supported boards](../supported-boards.md). Which pin keys you need depends on the radio
chip rather than the board; see [Radio pin requirements](../supported-boards.md#radio-pin-requirements).

<!-- board-pinout: heltec-v3 -->
```yaml
home_io_control:
  cs_pin: 8
  rst_pin: 12
  dio1_pin: 14
  busy_pin: 13
  radio_type: sx1262
  tcxo_voltage: 1_8V
  node_id: "C0FFEE"
  system_key: "00112233445566778899AABBCCDDEEFF"
```

## Configuration variables:

- `id` (Optional): Manually specify the hub ID for code generation. Use this when entity blocks should reference a specific hub with `home_io_control_id`.
- `cs_pin` (Required for an SPI radio): SPI chip select pin for the radio.
- `rst_pin` (Required for an SPI radio, optional on `radio_type: bridle`): Radio reset pin. On `radio_type: bridle` it is the reset line of the co-processor. Leave it out when that wire is not fitted: the hub then asks the co-processor to answer over the UART, and cannot restart one that hangs.
- `dio0_pin` (Optional): SX1276 DIO0 interrupt pin.
- `dio4_pin` (Optional): SX1276 DIO4 preamble-detect pin. Most boards do not wire this.
- `dio1_pin` (Optional): The chip's IRQ line — SX1262 DIO1, or LR1121 DIO9.
- `busy_pin` (Optional): SX1262/LR1121 BUSY pin.
- `node_id` (Required): The hub's 3-byte node ID as exactly 6 hexadecimal characters.
- `system_key` (Required): 16-byte system key as exactly 32 hexadecimal characters.
- `tx_power` (Optional, default: `17`): Radio transmit power, `0` to `22`. On `radio_type: bridle` it is a power in dBm, `-40` to `22`, that the co-processor clamps to what its radio allows; left out, the co-processor uses its maximum.
- `pa_pin` (Optional, default: `BOOST`): SX1276 PA path. Valid values are `BOOST` and `RFO`.
- `radio_type` (Required): The radio fitted to your board. Valid values are `sx1276`, `sx1276_software` (an SX1276 that frames in software, see [Which radio chip?](../hardware.md#which-radio-chip)), `sx1262`, `lr1121` and `bridle` — see [Hardware for 868 MHz](../hardware.md); `bridle` is for the two-board builds of [Hardware for 2.4 GHz](../hardware-2-4-ghz.md).
- `uart_id`, `bridle_band` (`radio_type: bridle` only): a radio co-processor behind a UART instead of a chip on an SPI bus; the boards are on [Hardware for 2.4 GHz](../hardware-2-4-ghz.md), and [Controlling 2.4 GHz devices](../2-4-ghz.md) takes you from the parts to a moving device. `uart_id` names the `uart:` block it is wired to and is required. The UART runs at 1 Mbaud unless the co-processor was built for another rate (115200, 230400, 460800 or 921600; set the same rate on both sides), and at least 460800 baud on `io_2g4`, where another controller's wake-up train puts a frame on the air every millisecond. Set `rx_buffer_size` of the UART to at least 1024, and set a pull-up on its `rx_pin` (`mode: {input: true, pullup: true}`): the co-processor's TX pin floats while it restarts, and the config logs a warning for an `rx_pin` without one, which an external pull-up resistor makes harmless. A co-processor has no SPI bus, so `cs_pin`, `busy_pin`, `dio0_pin`, `dio1_pin`, `dio4_pin` and `tcxo_voltage` are rejected. `bridle_band` (default `io_2g4`) is the band: `io_2g4` is IO-Homecontrol on 2.4 GHz over 802.15.4, and `io_868` is IO-Homecontrol on 868 MHz over a `gfsk_raw` radio ([ADR 0047](../adr/0047-home-io-control-drives-a-bridle-co-processor-as-one-more-radio-driver.md), [ADR 0048](../adr/0048-io-868-over-bridle.md)). A [tuning key](tuning.md#keys-a-hub-with-a-co-processor-reads) the band's radio ignores is rejected.
  - On `io_2g4`, a try that gets no reply is retried on another channel after a short pause, and a device counts as `low_power` unless you set it otherwise (see `low_power` below). `oneway_controllers:` and `recover_oneway_key:` are refused at validation, because no one-way frame has been seen on 2.4 GHz; receiving one-way frames (`linked_remotes:`, `exposed_senders:`) still works.
  - 2.4 GHz is also the band of Wi-Fi. When the hub is connected, a request leaves out each io channel that lies within 15 MHz of the hub's own Wi-Fi channel (the middle channel, 2450 MHz, sits inside Wi-Fi channels 6 to 11), and the log shows one line after Wi-Fi connects naming the channel given up and the Wi-Fi channels that would keep it. The hub knows only its primary 20 MHz channel, so an access point on 40 MHz is wider than the guard.
- `bridle_trace` (Optional, default: `false`, `radio_type: bridle` only): log every message between the hub and the co-processor, one `[bridle]` line per message in each direction, at the `DEBUG` log level. Use it for short captures while you investigate a problem and turn it off afterwards: every line costs serial time on the hub, and a busy band produces many messages. While the hub waits for a reply it provoked, nothing is printed; the lines follow when the wait ends.
- `fem_en_pin` (Optional): Front-end module enable pin (chip enable / CSD) for boards with an external RF front-end. Required by `fem: gc1109`/`fem: kct8103l`; not used by `fem: xy16p35` (that part has no such pin).
- `vfem_pin` (Optional): Front-end module power pin for boards with an external RF front-end. Required whenever `fem:` is set to a profile other than `none`.
- `fem_pa_pin` (Optional): Front-end module mode-select pin for boards with an external RF front-end — CPS on a GC1109, CTX on a KCT8103L (active-HIGH during TX on both); the LNA-control pin on an XY16P35 (active-LOW during TX — the inverse sense). Required whenever `fem:` is set to a profile other than `none`. `fem:` never fills this pin in — set it explicitly, per your board package.
- `fem` (Optional, default: `none`): Which RF front-end part is fitted — `none`, `gc1109` (Heltec WiFi LoRa 32 V4.2), `kct8103l` (V4.3 / V4 R8, Wireless Tracker V2), or `xy16p35` (LilyGO T-Beam 1W SX1262). Requires `radio_type: sx1262`. Selects the driver's per-transmission switching behaviour and which of `vfem_pin`/`fem_en_pin`/`fem_pa_pin` your board must set — it never supplies a pin number itself; a missing required pin fails the build, naming which key is absent. See [Front-end modules](../front-end-modules.md).
- `tcxo_voltage` (Optional, default: `1_8V`): SX1262/LR1121 TCXO control voltage. Valid values are `1_6V`, `1_7V`, `1_8V`, `2_2V`, `2_4V`, `2_7V`, `3_0V`, `3_3V`, and `none`. Use `none` only on a board that has a bare crystal instead of a TCXO — the driver then skips all TCXO programming and calibrates off the crystal.
- `exposed_senders` (Optional, default: empty list): List of 1W sender node IDs (6 hex characters each — remotes *or* sensors) allowed to fire the `esphome.home_io_control_sender_event` event to Home Assistant and to run `on_sender_event:`. Empty by default — see [Why this is opt-in](remotes.md#why-this-is-opt-in), and
  [Linked remotes](remotes.md#linked-remotes) for how this differs from `linked_remotes`.
- `coprocessor_firmware_update` (Optional, `radio_type: bridle` only): The Kite firmware the hub carries for its co-processor, and the entities that install it: a "Co-processor Firmware" text sensor and an "Update Co-processor Firmware" button (two presses within 15 seconds). See [Updating the co-processor firmware](../coprocessor-firmware-update.md).
  - `board` (Required): The co-processor's board: `feather_nrf52840`, `itsybitsy_nrf52840`, `xiao_nrf52840` or `xiao_nrf52840_sx1262`.
  - `release` (Optional): The tag of a [Kite release](https://github.com/laberning/kite/releases), `vX.Y.Z`. The build fetches the board's image and checks it against the release's `SHA256SUMS`.
  - `file` (Optional): A local Kite `.image` file instead of a release. Set exactly one of `release` and `file`.
- `tuning` (Optional): Diagnostics block for pairing/radio parameters. See [Radio tuning](tuning.md).
- `accept_foreign_pairing` (Optional, default: `false`): Adds a "Recover System Key" switch entity for pulling a device's system key from another controller. See [Key extraction](../key-extraction.md).
- `scan_paired_devices_button` (Optional, default: `false`): Adds a "Scan Paired Devices" button entity — a one-tap trigger for the `scan_paired_devices` action. See
  [Scan Paired Devices](../scan-paired-devices.md).
- `discover_and_pair_button` (Optional, default: `false`): Adds a "Discover & Pair" button entity that starts discovery and pairing, plus its companion "Last Pairing Result" diagnostic sensor. See
  [Discover & Pair](../pairing.md#discover--pair).
- `time_id` (Optional): The `time:` entry (`homeassistant`, `sntp`, ...) that gives the hub the local time of day. A
  climate entry with `sync_clock: true` uses it, to set its heater's clock (confirmed on a Thermor Allure 3 G, experimental on other heaters), a
  water heater entry with `sync_clock: true` sets its clock (written each hour on an electric storage water heater, read
  first and set when off on a heat-pump water heater; confirmed on one Calypso Split V2 and one Thermor Malicio, experimental on other water heaters) and one with a `clock_difference:` sensor shows how far that clock is off
  ([The clock of a water heater](water-heater.md#the-clock-of-a-water-heater)), and the
  [`set_away_from_until`](actions.md#set_away_from_until) action takes an absence's start from it when none is given;
  without `time_id:` the hub has no time source, `sync_clock: true` and `clock_difference:` are refused and `set_away_from_until` needs a start. Set `timezone:` on the `time:` entry: the heater is given that
  local time. See [Setting the clock of a heater](climate.md#setting-the-clock-of-a-heater).
- `diagnostic_probes` (Optional, default: `false`): Enables the `probe_device`/`probe_sweep` actions for sending opcodes this project hasn't fully decoded yet. See
  [Diagnostic probes](../diagnostic-probes.md#calling-the-actions).
- `on_action_result` (Optional, [Automation](https://esphome.io/automations/actions.html)): Runs for every result of a hub action, with or without `api:`. Variables: `data`, `action`, `device_id`, `success`. See
  [Reacting to a result](actions.md#reacting-to-a-result).
- `on_sender_event` (Optional, [Automation](https://esphome.io/automations/actions.html)): Runs for every press of a sender in `exposed_senders`, with or without `api:`. Variables: `data`, `remote_id`, `intent`. See
  [Reacting to a press](remotes.md#reacting-to-a-press-in-the-devices-own-automations).

## Options every entity shares

Every entity platform binds an entity to one device on the hub, so they all take the same set of
keys. Platform-specific options are documented on each platform's own page.

- `name` (Required): The entity's name. ESPHome's device-name idiom (`name: ""`,
  or the literal `name: None`) is supported, but an entity using it must also declare an explicit
  `id:` — otherwise the companion entity IDs below cannot be derived uniquely.
- `home_io_control_id` (Optional): Which hub this entity attaches to. Only needed when more than
  one `home_io_control:` block exists.
- `io_device_id` (Required): The device's 3-byte address, as exactly 6 hexadecimal characters. If
  you do not know it yet, use the Discover & Pair button — see [Pairing](../pairing.md). A device is
  declared by one entry only, whichever of the platforms `cover:`, `light:`, `lock:`, `switch:`, `climate:`,
  `fan:`, `water_heater:` and `sensor:` it is on; a second entry with the same `io_device_id` is a configuration
  error that names both entries.
- `io_device_type` (Optional): The device's IO-Homecontrol type, named (`vertical_exterior_awning`) or raw (`0x11`).
  Declaring it is what enables type-specific behaviour such as the Favorite Position button
  (not on garage openers), automatic direction inversion and the open/close-only cover of a
  subtype 58 opener; see [Covers that only open and close](cover.md#covers-that-only-open-and-close). The full list of names is in
  [Device types and manufacturers](../device-types.md). A declared type is authoritative: the hub may
  learn a type from the radio when none is declared, but never overwrites a declared one.
  A kind that no capture or report has confirmed on a real device is marked "(experimental)" in
  [Node types and subtypes](../device-types.md#node-types-and-subtypes); declaring one logs a
  warning when the config is built that links to
  [Reporting unsupported devices](../contributing.md#reporting-unsupported-devices).
- `io_subtype` (Optional): The device's subtype, `0`–`63`.
- `io_model` (Optional): The product model, for products that report the same type and subtype but
  need different handling. You declare it, together with `io_device_type` and `io_subtype`: the hub never
  sets it from the radio. [Discover & Pair](../pairing.md) and [Scan Paired Devices](../scan-paired-devices.md)
  can suggest one in the block they print, for a product they recognise. These models sit under
  `io_device_type: electrical_heater`. With `io_subtype: 1`: `towel_dryer`, for a towel dryer
  such as the [Atlantic Adelis](../devices/atlantic-adelis.md), and `heater_with_light`, for a heater
  with a [night light](climate.md#heaters-with-a-night-light) such as the Sauter Hekla. With
  `io_subtype: 0`: `pilot_wire_interface`, for an
  [interface for pilot-wire heaters](../heating.md#level-heaters-and-pilot-wire-interfaces). These sit under
  `io_device_type: domestic_hot_water` with `io_subtype: 0`: `calypso_split`, for an
  [Atlantic Calypso Split V2](../devices/atlantic-calypso-split.md), `explorer_v4`, for an
  [Atlantic Explorer V4](../devices/atlantic-explorer-v4.md) water heater, and `electric_water_heater`, for an
  electric storage water heater such as the [Sauter Guelma connecté](../devices/sauter-guelma.md). One sits under
  `io_device_type: vertical_exterior_awning` with `io_subtype: 0`: `rs100_solar`, for a
  [Somfy RS100 Solar io](../devices/somfy-rs100.md). A model the declared kind does not offer, or `io_model` without both other keys, fails when the config is built. The models of each
  kind are listed in [Node types and subtypes](../device-types.md#node-types-and-subtypes).
- `status_poll_interval` (Optional): Follow-up poll cadence while movement is expected. See the
  note below.
- `low_power` (Optional): Marks a battery or solar device, which changes how the hub addresses it
  on the radio. Set this on solar and battery devices; leaving it off on such a device is a
  common cause of a hub that pairs but then hears nothing back. Left out, the device is
  mains-powered on the 868 MHz band; a radio on a band whose devices all sleep gives it the
  low-power class instead, and writing `low_power: false` keeps a mains device mains-powered there.
  The boot log says for each device where its value comes from.
- `linked_remotes` (Optional): 1W remotes or device classes whose presses should update this
  entity's state. See [Linked remotes and sender events](remotes.md).
- `system_key` (Optional): A 32-character hex key this one device keeps of its own. Every exchange
  with the device then uses it instead of the hub's `system_key`. Set it for a device that does not
  share your installation's key, such as an Atlantic AGILIA radiator, where each radiator has its
  own. A key equal to the hub's changes nothing. Devices without the option keep using the hub key.
  Keep the key in `secrets.yaml` like the hub's (example below). Scan Paired Devices calls each
  distinct key in turn and prints the key's check value next to every device that answered under
  it; see [Scan Paired Devices](../scan-paired-devices.md).

The example below gives one radiator its own key:

```yaml
climate:
  - platform: home_io_control
    name: "Bedroom Radiator"
    io_device_id: "4D5E6F"
    io_device_type: electrical_heater
    io_subtype: 1
    system_key: !secret bedroom_radiator_key
```

### Companion entities

Every entity on these platforms generates companion diagnostic entities named after the
parent: Active Issue (enabled by default), Device Name, RSSI, Last Contact, Exchange Failures,
Unconfirmed Exchanges, Last Commanded By and Last Command Source.
[Diagnostic entities](../diagnostic-entities.md) explains each one and when to enable it.

## Notes

- The SPI bus itself is configured separately in the top-level `spi:` block.
- The component extends ESPHome's SPI device schema, so standard SPI-device options apply in addition to the keys above.
- Some boards route the SPI bus through an ESP32 strapping pin (GPIO5's `clk_pin` on classic ESP32, GPIO3's `miso_pin` on ESP32-S3). ESPHome refuses to reuse a strapping pin as a plain GPIO unless you set `ignore_strapping_warning: true` on that pin's expanded schema, e.g. `clk_pin: {number: 5, ignore_strapping_warning: true}`. The Heltec V3 used in this page's examples needs none of this; see [Strapping pins](../supported-boards.md#strapping-pins) for the boards that do.
- SX1276 uses a different interrupt pin set (`dio0_pin`/`dio4_pin`) than SX1262/LR1121 (`dio1_pin`/`busy_pin`, shared — LR1121 reuses the same two keys, with `dio1_pin` carrying its DIO9 line). Only configure the pins for the radio you actually have.
- User control commands (position, STOP, tilt, light/switch/lock state) are prioritized over background status polls in the operation queue. A queued status poll for the same device is dropped when a control command arrives, since the command reply provides fresher state. An in-flight exchange cannot be interrupted, so the worst-case latency is one full exchange (~1–3 s) regardless of the queue.
- On a cover, light, switch or lock, `status_poll_interval` sets how fast the hub follows a movement; it does not read the device at rest. (A heater is different: there it is a regular poll, see [Climate](climate.md).) Without it, the hub polls after commands, after overheard changes by another controller (a command, or a read at most every 10 minutes) and after a status read finds the device moving (the read shortly after start-up, a manual read, or a status update the device sends), at the device-reported remaining travel time plus 1 s, but at most 3 s apart, until the device reports a stable state or the bounded 4-minute window expires. With it, the hub uses min(remaining time + 1 s, configured interval) — the device can shorten your interval but never stretch it. A cover that reports its remaining travel time is also read once at the end of its count (confirmed on a Somfy Sunea io awning and a VELUX DSL blind, experimental for other covers, see [Cover](cover.md)); a STOP command always confirms the resting position within ~1 s regardless. Either way polling stops once the device settles. The minimum is `500ms`. To read a cover at rest on a schedule, set the cover's own `status_refresh_interval`; see [Refreshing the status at rest](cover.md#refreshing-the-status-at-rest).

## A complete example

One worked config, for a Heltec WiFi LoRa 32 (V3) — an SX1262 board. The pin block is the only
part that differs between boards — take the pins for yours from
[Supported boards](../supported-boards.md).

<!-- board-pinout: heltec-v3 -->
```yaml
esphome:
  name: io-homecontrol-sx1262

esp32:
  variant: esp32s3
  framework:
    type: esp-idf

wifi:
  ssid: !secret wifi_ssid
  password: !secret wifi_password

logger:

api:

ota:
  - platform: esphome

spi:
  clk_pin: 9
  mosi_pin: 10
  miso_pin: 11

external_components:
  - source: github://laberning/home_io_control

home_io_control:
  cs_pin: 8
  rst_pin: 12
  dio1_pin: 14
  busy_pin: 13
  radio_type: sx1262
  tcxo_voltage: 1_8V
  node_id: "C0FFEE"
  system_key: "00112233445566778899AABBCCDDEEFF"
  discover_and_pair_button: true

cover:
  - platform: home_io_control
    name: "Awning"
    io_device_id: "FEEB1E"
    io_device_type: "vertical_exterior_awning"
    io_subtype: 0
    invert_position: true
```

With `io_device_type: "vertical_exterior_awning"`, the example above also generates an `Awning Favorite Position`
button automatically; which companion buttons a cover gets is listed under
[Covers](cover.md).

## Working configs in this repo

**Start from a starter.** Each starter in
[config/examples/](https://github.com/laberning/home_io_control/tree/main/config/examples), listed
below, is one complete config for one 868 MHz board and reads no other file. Copy its content
into a new ESPHome device, as [Getting started](../getting-started.md#start-from-a-starter-config)
describes. Each starter holds the board's pins, `api:`, `ota:` and the onboarding controls,
with a commented `mqtt:` block for a setup without Home Assistant. It has no devices yet:
[Getting started](../getting-started.md) adds them.

| Starter | Board and radio |
|---|---|
| [heltec-v2.yaml](https://github.com/laberning/home_io_control/blob/main/config/examples/heltec-v2.yaml) | Heltec WiFi LoRa 32 V2, SX1276 |
| [heltec-v3.yaml](https://github.com/laberning/home_io_control/blob/main/config/examples/heltec-v3.yaml) | Heltec WiFi LoRa 32 V3, V3.2 and V3.4, SX1262 |
| [heltec-v4-2.yaml](https://github.com/laberning/home_io_control/blob/main/config/examples/heltec-v4-2.yaml) | Heltec V4.2, SX1262 + GC1109 FEM, `tx_power: 1` |
| [heltec-v4-3.yaml](https://github.com/laberning/home_io_control/blob/main/config/examples/heltec-v4-3.yaml) | Heltec V4.3, SX1262 + KCT8103L FEM, `tx_power: 1`. Confirmed on real hardware; it may help with a distant device — see [Heltec WiFi LoRa 32 V4](../boards/heltec-v4.md) |
| [heltec-vision-master-e290.yaml](https://github.com/laberning/home_io_control/blob/main/config/examples/heltec-vision-master-e290.yaml) | Heltec Vision Master E290, SX1262, e-paper status display |
| [heltec-rcc6-62.yaml](https://github.com/laberning/home_io_control/blob/main/config/examples/heltec-rcc6-62.yaml) | Heltec RadioCore RCC6-62, ESP32-C6 and SX1262 |
| [heltec-wireless-tracker-v2.yaml](https://github.com/laberning/home_io_control/blob/main/config/examples/heltec-wireless-tracker-v2.yaml) | Heltec Wireless Tracker V2, SX1262 + KCT8103L FEM, `tx_power: 1`, colour status display |
| [t3s3-lr1121.yaml](https://github.com/laberning/home_io_control/blob/main/config/examples/t3s3-lr1121.yaml) | LilyGO T3-S3 V1.3, LR1121 |
| [t3s3-sx1262.yaml](https://github.com/laberning/home_io_control/blob/main/config/examples/t3s3-sx1262.yaml) | LilyGO T3-S3, SX1262. Reported by a user (issue #209), not run in this project |

The
[example of the hub's actions over MQTT](https://github.com/laberning/home_io_control/blob/main/config/examples/mqtt-actions.yaml)
is a package you include next to these; [Using the hub over MQTT](../mqtt.md) describes it.

**The development configs are not standalone.** The other files in
[config/](https://github.com/laberning/home_io_control/tree/main/config/) are the project's own,
for building and testing on its boards. Each pulls its board's SPI bus and radio pin assignment
from a package, and the first line of each says so. `config/tests/test-*.yaml` compile in CI on
every commit; the board-specific ones below are validated with `esphome config` by hand whenever
they change.

| Config | Board and radio | What it contains |
|---|---|---|
| [esp32c3-supermini-bridle.yaml](https://github.com/laberning/home_io_control/blob/main/config/esp32c3-supermini-bridle.yaml) | ESP32-C3 SuperMini with a radio co-processor, 2.4 GHz | A hub over a UART (`radio_type: bridle`, `bridle_band: io_2g4`) with one awning and one light |
| [esp32c3-supermini-bridle-868.yaml](https://github.com/laberning/home_io_control/blob/main/config/esp32c3-supermini-bridle-868.yaml) | ESP32-C3 SuperMini with a radio co-processor, 868 MHz | The same on `bridle_band: io_868` |
| [itsybitsy-esp32-bridle.yaml](https://github.com/laberning/home_io_control/blob/main/config/itsybitsy-esp32-bridle.yaml) | Adafruit ItsyBitsy ESP32 with an ItsyBitsy nRF52840 stacked on it, 2.4 GHz | A hub over a UART (`radio_type: bridle`, `bridle_band: io_2g4`) with the co-processor firmware update from a Kite release and the discovery buttons, no entities |
| [heltec-wifi-lora-32-v2-all-types.yaml](https://github.com/laberning/home_io_control/blob/main/config/heltec-wifi-lora-32-v2-all-types.yaml) | Heltec V2, SX1276 | Covers, lights, locks, switches and a water heater with dummy device IDs ready to replace, plus `discover_and_pair_button: true` |
| [heltec-wifi-lora-32-v3-monitor.yaml](https://github.com/laberning/home_io_control/blob/main/config/heltec-wifi-lora-32-v3-monitor.yaml) | Heltec V3/V3.2, SX1262 | A passive monitor: keeps the radio in RX, enables `IOHOME_FRAME_LOG`, creates no entities and no pairing button |

Each development config of an 868 MHz board names its package like this:

```yaml
packages:
  board: !include boards/heltec-v3.yaml
```

The per-board pinouts live once in
[config/boards/](https://github.com/laberning/home_io_control/tree/main/config/boards) —
`heltec-v2.yaml`, `heltec-v3.yaml`, `heltec-v4-2.yaml`, `heltec-v4-3.yaml`, `heltec-vision-master-e290.yaml`, `heltec-rcc6-62.yaml`, `heltec-wireless-tracker-v2.yaml`, `t3s3.yaml`, `t3s3-sx1262.yaml`. To reuse a
development config, copy the whole `config/` directory, or take the starter of your board and add
what you need from the config.

<!-- doxygen-subpages -->
- [Covers](cover.md)
- [Lights, locks and switches](light-lock-switch.md)
- [Heating and climate](climate.md)
- [Exterior heating](fan.md)
- [Water heaters](water-heater.md)
- [Sensor-only devices](sensor.md)
- [Hub actions](actions.md)
- [Linked remotes and sender events](remotes.md)
- [Sending 1W commands](oneway-transmit.md)
- [Radio tuning](tuning.md)
<!-- /doxygen-subpages -->
