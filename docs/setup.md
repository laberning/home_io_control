# Setting up ESPHome
<!-- doxygen-label: setup -->

Home IO Control is a component for [ESPHome](https://esphome.io/). ESPHome builds the firmware
for your board from a text file that describes your hub, and writes it onto the board; this is
called flashing. So you need ESPHome first, and two config files that you
write. This page covers both, and [Getting started](getting-started.md) continues from there. If
you have already built and flashed a device with ESPHome, go straight to
[Getting started](getting-started.md).

## Choose how you run ESPHome

All four forms build the same firmware, so take the one that fits what you already have.
[ESPHome's install page](https://esphome.io/install/) has the
install steps for each form.

- **ESPHome Device Builder app in Home Assistant OS.** Take this when your Home Assistant is
  Home Assistant OS. Install the app inside Home Assistant, under
  **Settings → Apps → Install App**. Older Home Assistant versions call apps add-ons. A Home
  Assistant that runs in a Docker container has no apps and shows no **Apps** in its **Settings**;
  take one of the next two forms then.
- **ESPHome desktop app.** Take this when you have no Home Assistant, or when your Home Assistant
  runs in a Docker container. It runs on Windows, macOS and Linux, and opens ESPHome's web
  interface in your browser. Install it on the computer you plug the board into, because the first
  flash goes over USB.
- **ESPHome Docker container.** Take this on a server without a desktop, for example next to a
  Home Assistant in Docker. See [ESPHome's Docker page](https://esphome.io/install/docker/).
- **ESPHome command line.** Take this when you prefer a terminal. You build and flash with the
  `esphome` command.

With the desktop app or the command line on macOS or Linux, install Git before the first build:
see [Do I need to install Git?](faq.md#do-i-need-to-install-git).

ESPHome's own [first-device guide](https://esphome.io/install/getting-started/) shows how to add a
device and flash a board over USB. Follow it until your board runs ESPHome, then come back here.

## The two config files you need

You write and keep two files. ESPHome gets everything else itself: the line
`- source: github://laberning/home_io_control` in the device YAML tells it to download the
component when it builds, so there is nothing to clone or download from this repository
([FAQ](faq.md#do-i-download-or-clone-the-repository)).

- **The device YAML** describes your hub: the board, the Wi-Fi, the radio pins and, later, your
  IO-Homecontrol devices. The hub is the board that runs this component. YAML is the text format
  ESPHome configs are written in.
- **`secrets.yaml`** holds your Wi-Fi name, your Wi-Fi password and your system key. They stay out
  of the device YAML, so you can show the device YAML to others. A line `wifi_ssid: "MyNetwork"`
  in `secrets.yaml` is what `!secret wifi_ssid` in the device YAML reads. Each name may appear only
  once in the file.

Both files sit in the same folder:

| Tool | Folder |
|---|---|
| Device Builder app in Home Assistant OS | The `esphome` folder inside Home Assistant's configuration folder |
| Desktop app | `~/esphome/` by default. The tray menu has **Open Config Folder**. |
| Docker container | The folder you mount to `/config` |
| Command line | Any folder you choose. You pass the device YAML to `esphome`, as in `esphome run io-homecontrol.yaml`. |

ESPHome's web interface is the same in the Device Builder app, the desktop app and the Docker
container. You edit `secrets.yaml` there with **Secrets** in the menu behind the three dots at the
top right. When the web interface asked for your Wi-Fi, it already wrote `wifi_ssid` and
`wifi_password` into `secrets.yaml`.

## Start from a starter config

A starter is one complete device YAML for one board. Its radio pins are right, and it has the
three buttons that you need to find your devices.

1. Create a new device in the web interface. Name it `io-homecontrol`. On the command line, create
   an empty file `io-homecontrol.yaml` instead.
2. Open the starter of your board in the table below. On GitHub, the **Raw** button shows the
   plain text.
3. Replace the whole content of your device YAML with the starter's text, and save.
4. Make the two changes named at the top of the starter: your `node_id`, and your secrets.

| Board | Starter |
|---|---|
| Heltec WiFi LoRa 32 V2 | [heltec-v2.yaml](https://github.com/laberning/home_io_control/blob/main/config/examples/heltec-v2.yaml) |
| Heltec WiFi LoRa 32 V3, V3.2 and V3.4 | [heltec-v3.yaml](https://github.com/laberning/home_io_control/blob/main/config/examples/heltec-v3.yaml) |
| Heltec WiFi LoRa 32 V4.2 | [heltec-v4-2.yaml](https://github.com/laberning/home_io_control/blob/main/config/examples/heltec-v4-2.yaml) |
| Heltec WiFi LoRa 32 V4.3 | [heltec-v4-3.yaml](https://github.com/laberning/home_io_control/blob/main/config/examples/heltec-v4-3.yaml) |
| LilyGO T3-S3 with the LR1121 | [t3s3-lr1121.yaml](https://github.com/laberning/home_io_control/blob/main/config/examples/t3s3-lr1121.yaml) |

If the board already runs one of ESPHome's ready-made projects, such as a Bluetooth proxy, its device YAML has a
`packages:` entry that loads that project. Step 3 replaces it, and that is what you want: the package sets the board
up for the other project and can name the wrong chip variant. If you write your own config for another board
instead, remove the `packages:` entry.

Another board? [Hardware for 868 MHz](hardware.md) lists its pins. Take the config of
[Getting started](getting-started.md#2-flash-the-component) and put in the pins of your board.

The starter names the device `io-homecontrol`. If you change `name:` under `esphome:`, use your
name wherever the guides write `io-homecontrol`.

The secrets a starter reads are listed in
[secrets.yaml.example](https://github.com/laberning/home_io_control/blob/main/config/examples/secrets.yaml.example).
You invent the node ID and the system key in
[step 1 of Getting started](getting-started.md#1-make-up-a-node-id-and-a-system-key), and step 2
shows what goes into `secrets.yaml`. Continue there.
