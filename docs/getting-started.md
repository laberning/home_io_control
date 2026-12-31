# Getting started
<!-- doxygen-label: getting_started -->

From a board in your hand to a blind moving from your home automation system. Allow about an hour
the first time, most of which is flashing and waiting.

To see every step done once on one concrete setup, with the complete files and what the log shows, read
[Example: one roller shutter from start to finish](example-roller-shutter.md) alongside this page.

## Before you start

First, which radio band are your devices on? Devices sold in Europe use 868 MHz, and this guide is
for them. VELUX products sold outside Europe use 2.4 GHz, which needs other hardware and is
experimental: start at [Controlling 2.4 GHz devices](2-4-ghz.md), which hands back to the steps
below.

You need these:

- **A supported board.** An ESP32 with an SX1276, SX1262 or LR1121 radio at 868 MHz. If you have
  not bought one yet see [Hardware for 868 MHz](hardware.md) for some recommendations.
- **A working ESPHome setup**, version 2026.6.0 or newer. An older ESPHome stops at the config
  check with a message naming the version to update to. If ESPHome is new to you, read
  [Setting up ESPHome](setup.md) first: it tells you which tool to install and which files you
  write.
- **Home Assistant, or any system with an MQTT broker.** Home Assistant adopts the hub through its
  native connection. A system such as FHEM, openHAB or ioBroker reaches it over MQTT, see
  [Using the hub over MQTT](mqtt.md). Either gives you the hub's buttons, and
  [Where the buttons are](#where-the-buttons-are) lists the places to press them.
- **An IO-Homecontrol device within radio range**, and either a way to put it into pairing mode or
  an existing hub that already controls it. Which one you have decides your route in step 3.

A short antenna and a device two rooms away is usually fine. The protocol is not fussy about
signal, and [Link Health](diagnostic-entities.md#link-health) will tell you later if it is.

## 1. Make up a node ID and a system key

Your hub needs two identifiers before it will boot. You invent both. There is nothing to look up
and nobody issues them to you.

- **`node_id`** — this hub's own address on the radio. Exactly **6** hex characters.
- **`system_key`** — the shared secret that every device on your installation is paired against.
  Exactly **32** hex characters.

**Hex** is short for hexadecimal, and it means the only characters allowed are the digits `0`–`9`
and the letters `A`–`F`. So `C0FFEE` is a valid node ID; `G0FFEE` is not, because `G` is not one of
them. Upper and lower case both work.

Worth knowing before you pick:

- **The system key is a credential**, not a serial number. Anyone who has it can drive your
  devices. Keep it out of public issue reports and put it in ESPHome's `secrets.yaml` rather than
  in the config you might paste somewhere.
- **Keep both stable.** Changing either one after you have paired devices means pairing all of them
  again.
- **A vendor hub changes this.** If a vendor hub such as a TaHoma or a KLF 200 controls your devices
  today, key extraction in step 3 gives you that hub's node ID and system key, and they replace the
  values you invent here. Invent them anyway: the hub needs both to boot.

## 2. Flash the component

This config gives you a working radio and the entities you need to find your devices. It has no
`cover:` or `light:` entries yet: your devices' addresses come in step 3.

### Start from a starter config

A starter is one complete device YAML for one board. Its radio pins are right, and it has the
onboarding controls that you need to find your devices.

1. Create a new device in ESPHome's web interface. Name it `io-homecontrol`. On the command line,
   create an empty file `io-homecontrol.yaml` instead.
2. Open the starter of your board in the table below. On GitHub, the **Raw** button shows the
   plain text.
3. Replace the whole content of your device YAML with the starter's text, and save.
4. Make the changes named at the top of the starter: your `node_id` from step 1, and your secrets.

| Board | Starter |
|---|---|
| Heltec WiFi LoRa 32 V2 | [heltec-v2.yaml](https://github.com/laberning/home_io_control/blob/main/config/examples/heltec-v2.yaml) |
| Heltec WiFi LoRa 32 V3, V3.2 and V3.4 | [heltec-v3.yaml](https://github.com/laberning/home_io_control/blob/main/config/examples/heltec-v3.yaml) |
| Heltec WiFi LoRa 32 V4.2 | [heltec-v4-2.yaml](https://github.com/laberning/home_io_control/blob/main/config/examples/heltec-v4-2.yaml) |
| Heltec WiFi LoRa 32 V4.3 | [heltec-v4-3.yaml](https://github.com/laberning/home_io_control/blob/main/config/examples/heltec-v4-3.yaml) |
| Heltec Vision Master E290 (needs ESPHome 2026.11.0 or newer) | [heltec-vision-master-e290.yaml](https://github.com/laberning/home_io_control/blob/main/config/examples/heltec-vision-master-e290.yaml) |
| Heltec RadioCore RCC6-62 | [heltec-rcc6-62.yaml](https://github.com/laberning/home_io_control/blob/main/config/examples/heltec-rcc6-62.yaml) |
| Heltec Wireless Tracker V2 | [heltec-wireless-tracker-v2.yaml](https://github.com/laberning/home_io_control/blob/main/config/examples/heltec-wireless-tracker-v2.yaml) |
| LilyGO T3-S3 V1.3 with the LR1121 | [t3s3-lr1121.yaml](https://github.com/laberning/home_io_control/blob/main/config/examples/t3s3-lr1121.yaml) |
| LilyGO T3-S3 with the SX1262 | [t3s3-sx1262.yaml](https://github.com/laberning/home_io_control/blob/main/config/examples/t3s3-sx1262.yaml) |

The starter names the device `io-homecontrol`. If you change `name:` under `esphome:`, use your
name wherever the guides write `io-homecontrol`.

If the board already runs one of ESPHome's ready-made projects, such as a Bluetooth proxy, its device
YAML has a `packages:` entry that loads that project. Replacing the whole content removes it, and
that is what you want: the package sets the board up for the other project and can name the wrong
chip variant.

### Another board

For a board without a starter, take the config below and swap in the pins of your board from
[Supported boards](supported-boards.md). The pin block shown is the one of a
**Heltec WiFi LoRa 32 V3**, and the rest is what every starter holds.

<!-- board-pinout: heltec-v3 -->
```yaml
esphome:
  name: io-homecontrol

esp32:
  variant: esp32s3
  framework:
    type: esp-idf

wifi:
  ssid: !secret wifi_ssid
  password: !secret wifi_password

logger:
  level: DEBUG

ota:
  - platform: esphome

api:

external_components:
  - source: github://laberning/home_io_control

spi:
  clk_pin: 9
  mosi_pin: 10
  miso_pin: 11

home_io_control:
  cs_pin: 8
  rst_pin: 12
  dio1_pin: 14
  busy_pin: 13
  radio_type: sx1262
  tcxo_voltage: 1_8V

  node_id: "A1B2C3"                 # yours, from step 1
  system_key: !secret io_system_key # yours, from step 1

  # Onboarding helpers for two-way devices. A 1W-only device needs none of them.
  # Remove them once set up -- see "Tidying up".
  discover_and_pair_button: true    # "Discover & Pair" button, plus its
                                    # "Last Pairing Result" sensor
  accept_foreign_pairing: true      # "Recover System Key" switch, for key extraction
  scan_paired_devices_button: true  # "Scan Paired Devices" button, lists devices that
                                    # already trust your key
```

### The secrets

The `!secret` lines of a starter and of the config above read their values from `secrets.yaml`,
the file in the same folder as your device YAML. [Setting up ESPHome](setup.md#the-two-config-files-you-need) says where it is in each tool.
Add the lines that are missing there. If ESPHome's web interface asked for your Wi-Fi, the
`wifi_` lines are already in the file; do not add them a second time. The names a starter reads are
listed in
[secrets.yaml.example](https://github.com/laberning/home_io_control/blob/main/config/examples/secrets.yaml.example).

```yaml
wifi_ssid: "MyNetwork"
wifi_password: "verysecret"
io_system_key: "00112233445566778899AABBCCDDEEFF"  # your 32 hex characters from step 1
```

Writing the values straight into the device YAML works too, but then your system key travels with
every config you paste into an issue.

`logger:` at `DEBUG` matters here: every route below reads its result out of the log.

### Flash and check

Flash it. The first flash goes over the USB cable, as in ESPHome's
[first-device guide](https://esphome.io/install/getting-started/). The `ota:` block lets every later
flash go over Wi-Fi. After the flash ESPHome shows the device's log. On the command line,
`esphome logs io-homecontrol.yaml` opens it again.

Check the log:

1. **The radio starts.** A boot block names your chip and its version. If it is missing or reports
   errors, the SPI, reset or BUSY pins are wrong.
2. **The radio receives.** Press any button on an IO-Homecontrol remote near the board. Each press
   logs a few lines starting with `rx 1W remote`, even with no devices configured. If the boot
   block is clean but presses log nothing, check the interrupt pin (`dio0_pin` on SX1276,
   `dio1_pin` on the others) and the antenna: the hub only notices a received packet through that
   pin.

Don't go on to step 3 until both work.

With Home Assistant, the hub appears as a discovered device after its first start. Add it, and its
entities appear on its device page. The buttons the next step asks you to press are there. Without
Home Assistant, [Where the buttons are](#where-the-buttons-are) lists the other places.

## 3. Get your devices onto the hub

What controls a device today decides how it joins the hub. Find your case in the table, follow the
page it names, and come back here with the ready-to-paste block that the log printed.

| What controls the device today | Route | Page |
|---|---|---|
| Nothing: it is new, factory reset, or only wall remotes drive it | Discover & Pair | [Discover & Pair](pairing.md#discover--pair) |
| A vendor hub, such as a TaHoma or a KLF 200 | Key extraction: the hub takes the vendor hub's key, and nothing is reset | [Key extraction](key-extraction.md) |
| A connected Atlantic, Thermor or Sauter radiator or towel dryer | Discover & Pair, started from the heater's menu | [Pairing an Atlantic, Thermor or Sauter heater](pairing-heaters.md) |
| A device that only takes one-way (1W) commands | 1W enrollment: you get open, close and stop, and no position feedback | [Enrolling the hub as a 1W remote](oneway-enrollment.md) |

[Which route should I use?](pairing.md#which-route-should-i-use) has the rarer cases and a decision
tree. A 1W device is configured in the hub block and not as an entity of its own, so skip step 4
for it; [A cover for the identity](configuration/oneway-transmit.md#a-cover-for-the-identity) shows
it as one cover card.

## 4. Add your devices to the YAML

Every two-way route ends the same way: the log prints one ready-to-paste block per device, on the
platform that matches what the device is. A shutter or awning gets a `cover:` block:

```yaml
cover:
  - platform: home_io_control
    name: "Patio Awning"
    io_device_id: "FEEB1E"
    io_device_type: "vertical_exterior_awning"
    io_subtype: 0
```

Paste each block into your YAML and give it a name. A light prints a `light:` block, a radiator a
`climate:` block, and so on; [Configuration](configuration/index.md) has a page per platform.

Keep `io_device_type` and `io_subtype` as the log printed them, including a raw numeric type such as
`0x11`. They are what the device reports itself to be, and they decide what the entity offers: a
`window_opener` gets a Ventilation Position button, a horizontal awning gets its direction inverted.
These choices are made when the firmware is built, so a type learned later over the radio cannot
add them. [Device types](device-types.md#named-device-types) lists every value.

Worth knowing from the start:

- **`low_power: true`** — set this on a solar or battery device. Leaving it off on such a device
  is a common reason a hub pairs successfully and then hears nothing back.
- **`invert_position: true`** — if open and closed come out backwards.

The rest are in [Covers](configuration/cover.md), and on each platform's own page.

Reflash with the updated YAML. A device is an entry in this YAML, so adding one later means
flashing again.

## 5. Check it works

Your devices appear in Home Assistant as native entities, or on your MQTT broker when the hub runs
with `mqtt:`. Operate one — open a cover, toggle a light, set a radiator's target.

What success looks like: the entity responds immediately (that is the optimistic state), the device
itself moves or switches, and a second or two later the entity settles to what the device actually
reports back. That settle is the 2W half doing its job.

If nothing happens, the log is the place to look. [Troubleshooting](troubleshooting.md) is indexed
by what you are seeing rather than by subsystem, so start there and work from the symptom.

## Tidying up

The onboarding flags from step 2 have done their job once your devices are in the YAML. Drop
`discover_and_pair_button:`, `accept_foreign_pairing:` and `scan_paired_devices_button:`, then
reflash.

None of them is dangerous to leave in place; this only spares you the controls you will never
press in normal operation.

## The complete config

After step 4 and the tidy-up, a hub with one cover is the config of step 2 without the onboarding
lines, plus the entity block the log printed:

```yaml
cover:
  - platform: home_io_control
    name: "Patio Awning"
    io_device_id: "FEEB1E"                       # from the log
    io_device_type: "vertical_exterior_awning"   # from the log
    io_subtype: 0                                # from the log
```

Home Assistant talks to the hub through `api:`. For a setup without Home Assistant, replace `api:`
with an `mqtt:` block, as the commented one in each starter config shows;
[Using the hub over MQTT](mqtt.md) has the rest.

## Where the buttons are

The routes in step 3 ask you to press **Discover & Pair**, turn on **Recover System Key**, press
**Scan Paired Devices** or press **Enroll 1W Controller**. The hub makes them as ordinary ESPHome
entities, so you press them wherever your system shows the hub's entities:

| Control | Home Assistant | MQTT topic and payload |
|---|---|---|
| **Discover & Pair** | Press the button on the device's page | `io-homecontrol/button/discover___pair/command`, payload `PRESS` |
| **Recover System Key** | Turn the switch on | `io-homecontrol/switch/recover_system_key/command`, payload `ON` |
| **Scan Paired Devices** | Press the button | `io-homecontrol/button/scan_paired_devices/command`, payload `PRESS` |
| **Enroll 1W Controller** | Press the button | `io-homecontrol/button/<id>_enroll_1w_controller/command`, payload `PRESS`, with `<id>` the `id:` of the `oneway_controllers:` entry in lower case |

The topics exist only when the config has an `mqtt:` block. Each starter config has one, ready to
switch on, and [Using the hub over MQTT](mqtt.md) explains it. The first part of a topic is the
`name:` under `esphome:`, here `io-homecontrol`. The rest comes from the entity name: ESPHome writes
it in lower case and turns every character other than a letter, a digit or `-` into `_`. So the `&`
and the two spaces of Discover & Pair become three underscores.

**The device's own web page** is another place. Add these lines to the config and flash again:

```yaml
web_server:
  port: 80
```

Then open `http://io-homecontrol.local/` in a browser on the same network, or the device's IP
address. The page lists the hub's entities, and you can press its buttons and switch its switches
there. Anyone on your network can use that page. To require a login, set the `auth:` key of
[`web_server:`](https://esphome.io/components/web_server/).

## Next steps

- **Group the entities** so a cover and its companion buttons appear as one device in Home
  Assistant, using ESPHome's `device_id:` — see [Tips and tricks](tips-and-tricks.md).
- **Wire up your existing remotes** so a physical press keeps the entity's state fresh, or
  starts an automation — see
  [Linked remotes](configuration/remotes.md#linked-remotes).
- **Read the full reference** at [Configuration](configuration/index.md) for every option.
- **If the radio is unreliable**, [Radio tuning](configuration/tuning.md) covers timing
  and discovery parameters.
- **Pick up a fix as soon as it lands.** ESPHome downloads the component from GitHub at most once a
  day, so a rebuild right after a change can still use the old copy. Add `refresh: always` to the
  `external_components:` entry to download it on every build:

```yaml
external_components:
  - source: github://laberning/home_io_control
    refresh: always
```

Remove the line again afterwards, since every build then waits for the download.
