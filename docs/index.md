# Documentation
<!-- doxygen-label: docs_index -->

Everything about Home IO Control, from a first flash to the protocol internals. New here? Start with
[Setting up ESPHome](setup.md), then [Getting started](getting-started.md).

## How it works

IO-Homecontrol is the radio protocol behind the motorised shutters, blinds, awnings and
window openers of Somfy, VELUX and SIMU, and behind the connected radiators and water heaters of
Atlantic, Thermor and Sauter. Home IO Control turns an ESP32 with a LoRa radio into a hub for it:
your devices appear in Home Assistant as native entities, with no vendor hub in between. Home
automation systems other than Home Assistant, such as FHEM, openHAB and ioBroker, can use the hub
over MQTT: [Using the hub over MQTT](mqtt.md).

Devices sold in Europe use the 868 MHz band. VELUX products sold outside Europe speak the same
protocol on 2.4 GHz. Support for them is experimental and needs a second board next to the ESP32:
[Controlling 2.4 GHz devices](2-4-ghz.md).

Your configuration is one `home_io_control:` block per board, holding the radio pins and the hub's
identity, plus one entity per device.

## Terms

- **Hub**: the ESP32 board that runs this component. A vendor hub is the box a manufacturer sells
  for the same job, such as a TaHoma or a KLF 200.
- **Node ID**: every participant on the radio has a 3-byte address, written as 6 hex characters
  such as `C0FFEE`. You choose one for the hub; each device has one from the factory.
- **System key**: the 16-byte secret every paired device shares with its hub. Every command that
  changes a device's state is authenticated with it.
- **Two-way (2W)**: what a hub speaks. The device answers every command and reports its real
  position and state.
- **One-way (1W)**: what an ordinary wall remote speaks. It transmits and nothing answers. The hub
  can send 1W commands to devices that only listen for a remote.
- **Pairing**: how a device that no hub has claimed learns your key: put it into pairing mode and
  press Discover & Pair.
- **Key extraction**: how you obtain the key from a vendor hub you already own, so every device
  that hub controls keeps working without being reset.

## Sections

<!-- doxygen-subpages -->
- [Start here](start.md)
- [Adding your devices](adding-devices.md)
- [Reference](reference.md)
- [Help](help.md)
- [Advanced](advanced.md)
- [Contribute](contribute.md)
<!-- /doxygen-subpages -->

- **Start here**: [Setting up ESPHome](setup.md), [Getting started](getting-started.md),
  [Hardware for 868 MHz](hardware.md) and [Supported devices](supported-devices.md) with the device
  pages.
- **Adding your devices**: [Pairing](pairing.md), [Key extraction](key-extraction.md),
  [Pairing an Atlantic, Thermor or Sauter heater](pairing-heaters.md),
  [Enrolling the hub as a 1W remote](oneway-enrollment.md),
  [Scan Paired Devices](scan-paired-devices.md) and
  [Heaters and water heaters in Home Assistant](heating.md).
- **Reference**: the [Configuration reference](configuration/index.md) with a page per platform,
  [Using the hub over MQTT](mqtt.md), [Using the hub with FHEM](fhem.md),
  [Device types and manufacturers](device-types.md) and
  [Diagnostic entities](diagnostic-entities.md).
- **Help**: [Troubleshooting](troubleshooting.md), [FAQ](faq.md),
  [Tips and tricks](tips-and-tricks.md) and [Status display](status-display.md).
- **Advanced**: [Controlling 2.4 GHz devices](2-4-ghz.md), the
  [LR1121 firmware update](lr1121-firmware.md) and
  [Updating the co-processor firmware](coprocessor-firmware-update.md).
- **Contribute**: [Contributing](contributing.md), the
  [Architecture overview](architecture_overview.md), [Development setup](development-setup.md),
  [Hardware verification](hardware-verification.md) and [Diagnostic probes](diagnostic-probes.md).
