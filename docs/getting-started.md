# Getting started
<!-- doxygen-label: getting_started -->

From a board in your hand to a blind moving from your home automation system. Allow about an hour
the first time, most of which is flashing and waiting.

## Before you start

First, which radio band are your devices on? Devices sold in Europe use 868 MHz, and this guide is
for them. VELUX products sold outside Europe use 2.4 GHz, which needs other hardware and is
experimental: start at [Controlling 2.4 GHz devices](2-4-ghz.md), which hands back to the steps
below.

You need these:

- **A supported board.** An ESP32 with an SX1276, SX1262 or LR1121 radio at 868 MHz. If you have
  not bought one yet see [Hardware for 868 MHz](hardware.md) for some recommendations.
- **A working ESPHome setup**, version 2026.6.0 or newer. An older ESPHome stops at the config
  check with a message naming the version to update to
  ([ADR 0134](adr/0134-the-component-supports-esphome-2026-6-and-newer.md)). If ESPHome is new to
  you, [Setting up ESPHome](setup.md) tells you which tool to install and which two files you write.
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

Two things worth knowing before you pick:

- **The system key is a credential**, not a serial number. Anyone who has it can drive your
  devices. Keep it out of public issue reports and put it in ESPHome's `secrets.yaml` rather than
  in the config you might paste somewhere.
- **Keep both stable.** Changing either one after you have paired devices means pairing all of them
  again.

## 2. Flash the component

This config gives you a working radio and the entities you need to find your devices. It has no
`cover:` or `light:` entries yet: your devices' addresses come in step 3.

The pin block is for a **Heltec WiFi LoRa 32 (V3)**. For the other boards with a starter config,
copy the starter instead: [Setting up ESPHome](setup.md#start-from-a-starter-config) lists them. For
any other board, swap in its pins from [Hardware](hardware.md#all-supported-boards).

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

  # Onboarding helpers for 2W devices (Routes A and B in step 3). A 1W-only device
  # (Route C) needs none of them. Remove them once set up -- see "Tidying up".
  discover_and_pair_button: true    # "Discover & Pair" button, for Route A, plus its
                                    # "Last Pairing Result" sensor
  accept_foreign_pairing: true      # "Recover System Key" switch, for Route B
  scan_paired_devices_button: true  # "Scan Paired Devices" button, lists devices that
                                    # already trust your key
```

The three `!secret` lines read their values from `secrets.yaml`, the file in the same folder as
your device YAML. [Setting up ESPHome](setup.md#the-two-config-files-you-need) says where it is in each tool.
Add the lines that are missing there. If ESPHome's web interface asked for your Wi-Fi, the two
`wifi_` lines are already in the file; do not add them a second time.

```yaml
wifi_ssid: "MyNetwork"
wifi_password: "verysecret"
io_system_key: "00112233445566778899AABBCCDDEEFF"  # your 32 hex characters from step 1
```

Writing the values straight into the device YAML works too, but then your system key travels with
every config you paste into an issue.

`logger:` at `DEBUG` matters here: every route below reads its result out of the log.

Flash it. The first flash goes over the USB cable, as in ESPHome's
[first-device guide](https://esphome.io/install/getting-started/). The `ota:` block lets every later
flash go over Wi-Fi. After the flash ESPHome shows the device's log. On the command line,
`esphome logs io-homecontrol.yaml` opens it again.

Check two things in the log:

1. **The radio starts.** A boot block names your chip and its version. If it is missing or reports
   errors, the SPI, reset or BUSY pins are wrong.
2. **The radio receives.** Press any button on an IO-Homecontrol remote near the board. Each press
   logs a few lines starting with `rx 1W remote`, even with no devices configured. If the boot
   block is clean but presses log nothing, check the interrupt pin (`dio0_pin` on SX1276,
   `dio1_pin` on the others) and the antenna: the hub only notices a received packet through that
   pin.

Don't go on to step 3 until both work.

With Home Assistant, the hub appears as a discovered device after its first start. Add it, and its
entities appear on its device page.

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

**The device's own web page** is a third place. Add these lines to the config and flash again:

```yaml
web_server:
  port: 80
```

Then open `http://io-homecontrol.local/` in a browser on the same network, or the device's IP
address. The page lists the hub's entities, and you can press its buttons and switch its switches
there. Anyone on your network can use that page. To require a login, set the `auth:` key of
[`web_server:`](https://esphome.io/components/web_server/).

## 3. Get your devices onto the hub

### Which route

| What controls the device today | Route |
|---|---|
| Nothing: it is new, factory reset, or only wall remotes drive it | [Route A](#route-a--no-hub-has-claimed-it), Discover & Pair |
| A VELUX KLF 200 (or a KLR 100, KLR 200, KLR 300, KIG 300) | [Route B](#route-b--a-hub-already-controls-it), key extraction, without a reset |
| A Somfy TaHoma, Connexoon or Connectivity Kit | [Route B](#route-b--a-hub-already-controls-it), key extraction, without a reset |
| A device that only takes 1W commands, such as the VELUX SML roller shutter | [Route C](#route-c--a-1w-only-device) |

The two dialects behind this table are explained next.

### First, 1W and 2W

IO-Homecontrol devices speak two dialects:

- **1W (one-way)** is what an ordinary wall remote uses. It transmits and nothing answers back, so
  the remote never learns whether the device actually moved.
- **2W (two-way)** is what a hub uses. Commands are authenticated with the system key, and the
  device replies with its real position and state.

This component speaks both. 2W gives you position feedback, and it is what pairing sets up. Two
questions pick your route:

1. **Does the device speak 2W at all?** Most do. Some only take 1W commands, for example the VELUX
   SML roller shutter. [Supported devices](supported-devices.md) marks them `1W`. Those take
   Route C.
2. **Is a 2W device already paired to a hub?** A paired device holds that hub's system key and no
   longer answers discovery, so it takes Route B. Wall remotes don't claim a device this way; a
   shutter driven by three wall remotes but never by a hub takes Route A.

### Route A — no hub has claimed it

For a device that is new, factory reset, or has only ever been driven by wall remotes.

1. Put the device into pairing mode, usually a 2 second press of the device's own PROG button. If
   that button is out of reach, hold PROG on a remote already registered to the device for about 2
   seconds, and let go at the first jog. Keep only this one device in pairing mode: power down
   anything else the same remote drives. A Double Power Cut is a reset step, not a pairing
   gesture. After one, register the device's local remote again, if it has one, as its manual
   describes, then use the remote gesture.
2. Press **Discover & Pair** within a few seconds of that, in one of
   [the places the buttons are](#where-the-buttons-are).
3. Read the log. On success it prints a ready-to-paste block with the device's `io_device_id`,
   `io_device_type` and `io_subtype`.

**Expect this to take a few goes.** The pairing window is only a few seconds wide. The hub makes
three attempts per press, and two or three presses are still common. Repeat the whole sequence
before you change any settings, and give each attempt one PROG press: pressing PROG again while the
device is still in pairing mode can close the window the first press opened. Pair one device at a
time.

A connected radiator of the Atlantic group pairs from the connectivity menu on its display and
hands over a key of its own. The log then prints a block that includes that key; see
[Devices that hand over their own key](pairing.md#devices-that-hand-over-their-own-key).

[Pairing](pairing.md) has the full walkthrough and a decision tree.

### Route B — a hub already controls it

For a device controlled today by a Somfy TaHoma, Connexoon or Connectivity Kit, a VELUX KLF 200,
KLR 100, KLR 200, KLR 300 or KIG 300, or similar.

**Discover & Pair cannot reach these devices at all**, however carefully you time it. You have two
ways forward.

#### B1 — take the key from your existing hub

Try this first: nothing gets reset, and every device stays paired exactly as it is.

1. Turn on the **Recover System Key** switch, see [Where the buttons are](#where-the-buttons-are).
   The hub arms for 10 minutes.
2. Put your existing hub into its own "add a device" mode — the same wizard you would use to add a
   new shutter to it. Your hub pairs to this component as though it were a new device.
3. The log prints your installation's real `node_id` and `system_key`.
4. Replace the values you made up in step 1: the `node_id` in your device YAML, and the
   `system_key` as `io_system_key` in `secrets.yaml`. Then flash again.
5. Press **Scan Paired Devices**. Every device that trusts that key answers with its own
   ready-to-paste block.

**If a device you expected is missing from the scan, press the button again.** Paired devices
duty-cycle across the three radio channels on their own schedule, so the hub sweeps all three,
once per power class, on every scan — and one can still be missed. A repeat press has no side
effects.

**If a device never turns up**, you can still write its entity by hand; see
[A device is missing from the scan](troubleshooting.md#a-device-is-missing-from-the-scan).

[Key extraction](key-extraction.md) covers this route in detail.

#### B2 — factory reset the device, then use Route A

This works, but it drops the device from your existing hub, and you repeat it for every device.
The reset is usually a Double Power Cut plus a device-specific sequence of button presses; check
the device's manual for the exact gesture. A Somfy device, for one, comes out of a reset waiting for
its local remote, so register that again before starting Route A.

### Route C — a 1W-only device

The hub joins the device as one more remote. You get open, close and stop buttons, and a cover card
if you name one, but no position feedback, because a 1W device never answers.

1. Add a `oneway_controllers:` entry with `enrollment: true`.
2. Put the device into its learn mode with a remote it already obeys. The gesture depends on the
   vendor.
3. Press **Enroll 1W Controller**, see [Where the buttons are](#where-the-buttons-are).

[Sending 1W commands](configuration/oneway-transmit.md#enrolling-this-hub-as-a-controller) has
the YAML, the gesture per vendor, and how to tell that it worked.
[A cover for the identity](configuration/oneway-transmit.md#a-cover-for-the-identity) shows it as
one cover card. Skip step 4 below: a 1W device is configured in the hub block, not as an entity of
its own.

## 4. Add your devices to the YAML

Routes A and B end the same way: the log prints one ready-to-paste block per device, on the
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

Two options are worth knowing from the start:

- **`low_power: true`** — set this on a solar or battery actuator. Leaving it off on such a device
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

The three onboarding flags from step 2 have done their job once your devices are in the YAML. Drop
`discover_and_pair_button:`, `accept_foreign_pairing:` and `scan_paired_devices_button:`, then
reflash.

None of them is dangerous to leave in place; this only spares you the controls you will never
press in normal operation.

## The complete config

After step 4 and the tidy-up, a hub with one cover is the step 2 config without the onboarding
flags, plus the `cover:` entry. Again for a Heltec WiFi LoRa 32 (V3); `secrets.yaml` stays as in
step 2.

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

## Next steps

- **Group the entities** so a cover and its companion buttons appear as one device in Home
  Assistant, using ESPHome's `device_id:` — see [Tips and tricks](tips-and-tricks.md).
- **Wire up your existing remotes** so a physical press keeps the entity's state fresh, or
  starts an automation — see
  [Linked remotes](configuration/remotes.md#linked-remotes).
- **Read the full reference** at [Configuration](configuration/index.md) for every option.
- **Pick up a fix as soon as it lands.** ESPHome downloads the component from GitHub at most once a
  day, so a rebuild right after a change can still use the old copy. Add `refresh: always` to the
  `external_components:` entry to download it on every build:

```yaml
external_components:
  - source: github://laberning/home_io_control
    refresh: always
```

  Remove the line again afterwards, since every build then waits for the download.
- **If the radio is unreliable**, [Radio tuning](configuration/tuning.md) covers timing
  and discovery parameters.
