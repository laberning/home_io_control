# Example: one roller shutter from start to finish
<!-- doxygen-label: example_roller_shutter -->

This page follows one setup through every step of [Getting started](getting-started.md), with the
complete files and what you should see after each step. Read it next to Getting started, which
explains each step and covers the other boards and routes.

The setup in this example:

- **Board:** a Heltec WiFi LoRa 32 V3, with an SX1262 radio.
- **ESPHome:** the Device Builder app in Home Assistant OS, or the ESPHome desktop app. Both show
  the same web interface.
- **Device:** a Somfy OXIMO io roller shutter motor, driven so far only by its Smoove Origin io wall
  remote and never by a hub. That motor is confirmed with Discover & Pair in
  [OXIMO io and OXIMO 50 io](devices/somfy-shutter-screen-motors.md#oximo-io-and-oximo-50-io).
- **Home automation:** Home Assistant. Without it, see
  [Without Home Assistant](#without-home-assistant) at the end of this page.

This page does not teach ESPHome itself. Installing it, adding a device and the first flash over
USB are in ESPHome's [first-device guide](https://esphome.io/install/getting-started/), and
[Setting up ESPHome](setup.md) says which form of ESPHome to take.

**Check before you start:** ESPHome's web interface opens, and you know where your device YAML and
`secrets.yaml` are ([the two config files you need](setup.md#the-two-config-files-you-need)).

## Step 1: invent the node ID and the system key

This example uses these two values. Invent your own; nobody issues them.

- `node_id`: `A1B2C3`, 6 hex characters.
- `system_key`: `00112233445566778899AABBCCDDEEFF`, 32 hex characters.

Hex characters are the digits `0` to `9` and the letters `A` to `F`.

**Check:** count the characters. A wrong length stops the build later with an error that names the
key.

## Step 2: write the two files and flash

1. In ESPHome's web interface, create a new device named `io-homecontrol`.
2. Replace the whole content of its YAML with the
   [Heltec V3 starter](https://github.com/laberning/home_io_control/blob/main/config/examples/heltec-v3.yaml).
3. Change `node_id:` in the starter to your value from step 1.
4. Open **Secrets** in the menu behind the three dots at the top right, and add the system key.
   The file then holds these lines, with your own values:

```yaml
wifi_ssid: "MyNetwork"
wifi_password: "verysecret"
io_system_key: "00112233445566778899AABBCCDDEEFF"
```

   If the web interface wrote `wifi_ssid` and `wifi_password` when you created the device, keep
   those lines and add only `io_system_key`.
5. Connect the board by USB and install the firmware, as ESPHome's first-device guide shows.

After the flash, ESPHome shows the device's log.

**Check:**

- The log has the line `SX1262 initialized` and no radio errors around it. If it is missing, the
  board is not the one the starter is for.
- Press up or down on the Smoove Origin io. Each press logs a few lines that start with
  `rx 1W remote`. If presses log nothing, check that the antenna is connected.
- In Home Assistant, **Settings → Devices & services** shows `io-homecontrol` as discovered. Add it.
  Its device page has the **Discover & Pair** button and the **Last Pairing Result** sensor.

Don't go on until all three work.

## Step 3: pair the shutter

The motor has never been on a hub, so Discover & Pair is the route
([which route should I use?](pairing.md#which-route-should-i-use) has the others).

1. Keep the ESPHome log open.
2. Hold PROG on the Smoove Origin io until the shutter jogs, then let go.
3. Press **Discover & Pair** on the hub's device page straight away.

**Check:** the log shows a line like this one, and then the ready-to-paste block:

```
Device A1F3C9 (roller shutter) paired successfully! Add this to your YAML:
  cover:
  - platform: home_io_control
    name: "My Device"
    io_device_id: "A1F3C9"
    io_device_type: "roller_shutter"
    io_subtype: 0
    # travel_speed: silent
    # status_refresh_interval: 1h
    # automation_lock: true
    # optimistic_state: false
```

In the log, each of these lines starts with the time and a tag in square brackets, such as
`[I][home_io_control:…]:`. That part is not YAML; copy only the text after it.

Your `io_device_id` differs: it is the motor's own address. The name is the one the motor has
stored, or `My Device` when it has none. **Last Pairing Result** starts with
`v1; outcome=paired`.

If no block appears, that is common on the first go: hold PROG again and press
**Discover & Pair** again, two or three times if needed. If it never answers, see
[The device is never found](troubleshooting.md#the-device-is-never-found).

## Step 4: add the shutter to the YAML and flash again

1. Copy the block from `cover:` to the last line into the end of your device YAML. In the file,
   `cover:` starts at the left edge, like `api:`.
2. Change `name:` to the name you want in Home Assistant, for example `"Living room shutter"`.
3. Keep `io_device_id`, `io_device_type` and `io_subtype` exactly as printed. The comment lines
   are options; leave them as they are for now.
4. Install again. This and every later flash goes over Wi-Fi.

**Check:** the log of the new firmware shows no error for the cover, and the hub's device page in
Home Assistant shows the cover **Living room shutter**.

## Step 5: move the shutter

Open the cover in Home Assistant, then close it.

**Check:**

- The card changes as soon as you press, the shutter moves, and a second or two later the card
  shows the position the motor reports.
- A press on the Smoove Origin io still moves the shutter. The card follows that press only once
  the remote is listed in the cover's
  [`linked_remotes`](configuration/remotes.md#linked-remotes); until then it shows the change at
  the next command from the hub.

If the card changes but the shutter does not move, start at
[Troubleshooting](troubleshooting.md).

## Step 6: tidy up

Delete the three onboarding lines from the `home_io_control:` block:
`discover_and_pair_button:`, `accept_foreign_pairing:` and `scan_paired_devices_button:`. Install
again.

**Check:** the shutter still moves, and the **Discover & Pair** button is gone from the device page.

## The finished files

`secrets.yaml`:

```yaml
wifi_ssid: "MyNetwork"
wifi_password: "verysecret"
io_system_key: "00112233445566778899AABBCCDDEEFF"
```

The device YAML, without the starter's comments. The status display part at the end of the
starter, from `# --- display: begin ---` to `# --- display: end ---`, stays as it was and is left
out here:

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

  node_id: "A1B2C3"
  system_key: !secret io_system_key

cover:
  - platform: home_io_control
    name: "Living room shutter"
    io_device_id: "A1F3C9"
    io_device_type: "roller_shutter"
    io_subtype: 0
```

For a second device, put the onboarding lines back and install, then go through steps 3 to 6
again. Its block goes under the same `cover:` line, starting with its own
`- platform: home_io_control`.

## Without Home Assistant

The steps stay the same with an MQTT broker. In step 2, delete `api:` from the starter and switch
on its commented `mqtt:` block, as its comment describes. If the broker needs a login, add
`mqtt_user` and `mqtt_password` to `secrets.yaml`. The Home Assistant check of step 2 does not
apply. You press **Discover & Pair** by sending
`PRESS` to `io-homecontrol/button/discover___pair/command`, and in step 5 you drive the cover over
its MQTT topics. [Using the hub over MQTT](mqtt.md) has the topics and the rest.
