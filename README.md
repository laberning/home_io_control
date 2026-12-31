<h1><picture><source media="(prefers-color-scheme: dark)" srcset="docs/images/logo-lockup-dark.svg"><source media="(prefers-color-scheme: light)" srcset="docs/images/logo-lockup.svg"><img src="docs/images/logo-lockup.svg" alt="Home IO Control" height="72"></picture></h1>

[![CI](https://github.com/laberning/home_io_control/actions/workflows/ci.yml/badge.svg)](https://github.com/laberning/home_io_control/actions/workflows/ci.yml)
[![CodeQL](https://github.com/laberning/home_io_control/actions/workflows/codeql.yml/badge.svg)](https://github.com/laberning/home_io_control/actions/workflows/codeql.yml)
[![Fuzz](https://github.com/laberning/home_io_control/actions/workflows/fuzz.yml/badge.svg)](https://github.com/laberning/home_io_control/actions/workflows/fuzz.yml)
[![Docs](https://github.com/laberning/home_io_control/actions/workflows/doxygen-deploy.yml/badge.svg)](https://github.com/laberning/home_io_control/actions/workflows/doxygen-deploy.yml)
[![GitHub](https://img.shields.io/github/license/laberning/home_io_control)](https://github.com/laberning/home_io_control/blob/main/LICENSE)
![GitHub Repo stars](https://img.shields.io/github/stars/laberning/home_io_control)

Home IO Control is an [ESPHome](https://esphome.io/) component that speaks IO-Homecontrol, the
radio protocol of Somfy, VELUX, SIMU, Atlantic, Thermor, Sauter and other manufacturers.
Flash an ESP32 with a LoRa radio and it talks to your devices directly: locally, over the air,
with no vendor hub and no cloud. Shutters, awnings, windows, lights, heaters and water heaters
appear in Home Assistant as native entities, with the state the device itself reports.

## Requirements

- **Your devices speak IO-Homecontrol.** Look for "io" in the product name (Somfy Sunea io,
  RS100 io), the IO-Homecontrol logo on the remote or the manual, a VELUX INTEGRA product, or an
  Atlantic, Thermor or Sauter heater with a connectivity entry in its menu. The [device matrix](docs/supported-devices.md#device-matrix) lists
  what has been tried, and what to do when yours is not there. Somfy RTS devices are another
  protocol and do not work.
- **You run Home Assistant**, where the devices appear on their own.
- **Or you run another system with an MQTT broker**, such as FHEM, openHAB or ioBroker:
  see [Using the hub over MQTT](docs/mqtt.md) and [Using the hub with FHEM](docs/fhem.md).
- **You are willing to edit a text file and flash a board.** ESPHome does the building, as an app
  in Home Assistant OS, a desktop app, a Docker container or a command line; you copy a starter
  config and fill in a few values. [Setting up ESPHome](docs/setup.md) starts from zero.
- **You have about an hour** for the first device, most of it flashing and waiting.

## Hardware

- **One ESP32 board with an SX1276, SX1262 or LR1121 radio for 868 MHz**, the band of everything
  sold in Europe. [Hardware for 868 MHz](docs/hardware.md) helps you choose a board, and
  [Supported boards](docs/supported-boards.md) leads to the pins of each one.
- **For VELUX products sold outside Europe, which use 2.4 GHz:** an ESP32 and a second small board
  in place of the LoRa radio. That support is experimental;
  [Controlling 2.4 GHz devices](docs/2-4-ghz.md) tells which devices these are.

## Ways to add a device

Find what controls your device today; the row names the way to add it and where to start.

| What you own | Route | What you keep | Start at |
|---|---|---|---|
| A motor or light that only wall remotes drive, or a new device | Discover & Pair: put the device into pairing mode, press a button of the hub | Your remotes keep working | [Pairing](docs/pairing.md) |
| Devices on a vendor hub, such as a Somfy TaHoma or Connectivity Kit or a VELUX KLR 200 or KLF 200 | Key extraction: the vendor hub hands its system key to your hub | Nothing is reset, and every device stays paired as it is | [Key extraction](docs/key-extraction.md) |
| An Atlantic, Thermor or Sauter heater that pairs from its own menu, as for the Cozytouch app | Discover & Pair, started from the heater's connectivity menu | The heater stays on its Cozytouch bridge, if it has one | [Pairing an Atlantic, Thermor or Sauter heater](docs/pairing-heaters.md) |
| A VELUX blind or shutter with only its wall switch | Discover & Pair after a Gear press on the KLI wall switch (a motor-side reset is the fallback for an SSL shutter); if the product never answers, one-way (1W) enrollment | The wall switch keeps working | [VELUX INTEGRA](docs/devices/velux-integra.md) |
| A device that only listens for a remote | 1W enrollment: the hub joins as one more remote, without position feedback | Your remotes keep working | [Enrolling the hub as a 1W remote](docs/oneway-enrollment.md) |

[Which route should I use?](docs/pairing.md#which-route-should-i-use) covers the cases this table
leaves out.

## Features

Device types:

- **Covers**: shutters, blinds, awnings, pergolas, curtain tracks, and window, garage and gate
  openers. Open, close, stop and a position from 0 to 100 %, with the real position reported by the
  device, tilt on venetian-style blinds, and buttons for the favorite and ventilation positions
  where the device has them. See [Covers](docs/configuration/cover.md).
- **Lights and switches**: on/off, or dimmable. See
  [Lights, locks and switches](docs/configuration/light-lock-switch.md).
- **Heaters and water heaters**: electric radiators, towel dryers, pilot-wire interfaces and
  water heaters of the Atlantic group: target temperature, modes, boost, and readings such as room
  temperature and energy. See
  [Heaters and water heaters in Home Assistant](docs/heating.md).
- **Locks, exterior heating and thermostats** are implemented and untested on hardware. If you own
  one, try it and [report back](docs/contributing.md#reporting-unsupported-devices).

And around that:

- **Remote and sensor events**: presses of your wall remotes and wind or rain sensor triggers keep
  entity state fresh and can start your automations. See
  [Linked remotes and sender events](docs/configuration/remotes.md).
- **A plain-language advisor** when a pairing attempt fails, and diagnostic entities that show how
  well each device is heard. See [Diagnostic entities](docs/diagnostic-entities.md).
- **SX1276, SX1262 and LR1121 radios**, each confirmed on real devices.

## Quick start

1. Buy a board: [Hardware for 868 MHz](docs/hardware.md).
2. Install ESPHome and learn which files you write: [Setting up ESPHome](docs/setup.md).
3. Copy the starter config of your board, flash it and add your devices:
   [Getting started](docs/getting-started.md).

If ESPHome already builds for you, the whole installation is these lines in your config, and
ESPHome downloads the component when it builds:

```yaml
external_components:
  - source: github://laberning/home_io_control
```

Both the `esp-idf` and `arduino` frameworks are supported, though testing and development mostly
happen on `esp-idf`.

## Documentation

| If you want to… | Go to |
|---|---|
| Get it working for the first time | [Setting up ESPHome](docs/setup.md) · [Getting started](docs/getting-started.md) · [Hardware](docs/hardware.md) · [Supported devices](docs/supported-devices.md) |
| Get a device onto the hub | [Pairing](docs/pairing.md) · [Key extraction](docs/key-extraction.md) · [Scan Paired Devices](docs/scan-paired-devices.md) |
| Look up a YAML option | [Configuration reference](docs/configuration/index.md) |
| Work out why something is broken | [Troubleshooting](docs/troubleshooting.md) · [FAQ](docs/faq.md) · [Radio tuning](docs/configuration/tuning.md) |
| Control 2.4 GHz devices (VELUX outside Europe) | [Controlling 2.4 GHz devices](docs/2-4-ghz.md) |
| Understand the code, or contribute | [Architecture overview](docs/architecture_overview.md) · [Contributing](docs/contributing.md) |

Every page is listed, by section, in the [documentation index](docs/index.md).

## Acknowledgments

This would be a much smaller project without the people who contributed to it — thank you. ❤️

- **Everyone who has tested, reported and sent me logs.** Most of the devices that work today are
  ones I have never owned. Someone put a radio next to theirs, tried what I suggested, and told me
  what came back. Many fixes only exist because someone stuck with a support thread round after
  round. If you would like to join in,
  [report your device](docs/contributing.md#reporting-unsupported-devices): one that *doesn't*
  work is as useful as one that does.
- [maser228](https://github.com/maser228) — captured the 2.4 GHz traffic of a real VELUX
  installation and tests the 2.4 GHz support on a Feather kit.
- [io-rts-esp32](https://github.com/nicolas5000/io-rts-esp32) — an ESP32
  implementation of IO-Homecontrol and Somfy RTS.
- [iown-homecontrol](https://github.com/Velocet/iown-homecontrol) — an open
  documentation effort covering the IO-Homecontrol protocol.
- [iown-homecontrol-esp32sx1276](https://github.com/cridp/iown-homecontrol-esp32sx1276) —
  an IO-Homecontrol implementation for the ESP32 and SX1276.
- [ESPHome](https://esphome.io/) — the framework this component is built on, and what makes
  the devices show up as native entities in Home Assistant or over MQTT.

## Disclaimer & License

> [!WARNING]
> **This project is built for interoperability and right-to-repair: freeing devices, hubs, and networks you already own from lock-in, provided "as is", without warranty of any kind. Only use it on devices, hubs, and networks you own or are authorized to modify — doing so with someone else's is unauthorized access, which is illegal in most jurisdictions.**

This project is licensed under the [MIT License](https://github.com/laberning/home_io_control/blob/main/LICENSE).
