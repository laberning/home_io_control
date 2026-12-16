# Setting up ESPHome
<!-- doxygen-label: setup -->

Home IO Control is a component for [ESPHome](https://esphome.io/). ESPHome builds the firmware
for your board from a text file that describes your hub, and writes it onto the board; this is
called flashing. So you need ESPHome first, and the config files that you
write. This page covers both, and [Getting started](getting-started.md) continues from there. If
you have already built and flashed a device with ESPHome, go straight to
[Getting started](getting-started.md).

## Choose how you run ESPHome

Every form builds the same firmware, so take the one that fits what you already have.
[ESPHome's install page](https://esphome.io/install/) has the
install steps for each form.

- **ESPHome Device Builder app in Home Assistant OS.** Take this when your Home Assistant is
  Home Assistant OS. Install the app inside Home Assistant, under
  **Settings → Apps → Install App**. Older Home Assistant versions call apps add-ons. A Home
  Assistant that runs in a Docker container has no apps and shows no **Apps** in its **Settings**;
  take the desktop app or the Docker container then.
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

You write and keep the device YAML and `secrets.yaml`. ESPHome gets everything else itself: the line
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

## Next

ESPHome runs and you know where your files are. [Getting started](getting-started.md) gives you the
content of both files, flashes the board and adds your devices.
