# Controlling 2.4 GHz devices
<!-- doxygen-label: io_2g4 -->

Some IO-Homecontrol devices talk on 2.4 GHz instead of 868 MHz. Home IO Control controls them with the help of a
second small board that does the radio work. This page takes you from the two boards to a moving blind. It holds only
what differs from the 868 MHz route.

2.4 GHz support is experimental. It moves real VELUX blinds and extracts the key of a KLR 200 remote, but few
devices have been tried and pairing a device to the hub has not: see
[What works and what does not](#what-works-and-what-does-not).

## Do you have the 2.4 GHz variant?

IO-Homecontrol exists on two radio bands. Devices sold in Europe use 868 MHz, and the rest of this documentation is
about them. The 2.4 GHz variant is the same protocol on another radio, and needs different radio boards.

- **VELUX sells it outside Europe.** VELUX lists the frequencies of its IO-Homecontrol products as
  868.25, 868.95 and 869.85 MHz for Europe and 2.425, 2.450 and 2.475 GHz for the rest of the world, in the product
  specification of the VELUX ACTIVE terms of use.
- **How to tell.** The radio frequency band is part of a product's specification in its manual or on its label. A
  band of 2.4 GHz means this variant, 868 MHz the European one.

## What you build

```mermaid
flowchart LR
    HA["Home Assistant<br/>or MQTT broker"]
    HUB["Hub<br/>ESP32 board<br/>runs Home IO Control"]
    COP["Co-processor<br/>nRF52840 board<br/>runs Kite"]
    DEV["Your 2.4 GHz devices"]
    HA <-->|Wi-Fi| HUB
    HUB <-->|"serial line,<br/>Bridle protocol"| COP
    COP <-->|"2.4 GHz radio"| DEV
```

The *hub* is an ESP32 board that runs Home IO Control, as on 868 MHz, but without a LoRa radio. The *co-processor*
is a second small board with an nRF52840 chip that does the 2.4 GHz radio work. **Kite** is the firmware on the
co-processor. **Bridle** is the protocol the two boards speak over the serial line. You need the
[Bridle specification](https://github.com/laberning/bridle/blob/main/SPECIFICATION.md) only if you want to write
your own firmware or a driver for the protocol.

The steps, in order:

1. [Get the two boards](hardware-2-4-ghz.md#kits). The hardware page lists the kits and why it takes two boards.
2. [Flash the co-processor](#flash-the-co-processor) with Kite.
3. [Wire the two boards](hardware-2-4-ghz.md#wire-the-two-boards).
4. [Configure the hub](#configure-the-hub) and read its first log.
5. [Get the system key](#get-the-system-key), then add your devices.

## Flash the co-processor

Put the Kite release image for your board on the co-processor by following
[Kite's flashing guide](https://github.com/laberning/kite/blob/main/docs/flashing.md). It needs a USB cable and no
tools, and it also covers updating and recovering a board.

Take the latest Kite release together with the latest Home IO Control. The two must speak the same Bridle version,
and the latest of each do. If they differ, the hub's log says so on its first start and names both versions.

The first flash is easiest before you wire or stack the boards: the co-processor's buttons are easier to reach, and
no second supply is connected. Flashing first is not required. On the Feather stack a double-click on
the co-processor's reset button starts its bootloader with the hub still attached, so you can install a new Kite
release without taking the boards apart. Wire the boards as [Hardware for 2.4 GHz](hardware-2-4-ghz.md#wire-the-two-boards) shows for your kit.

## Configure the hub

This config is for the [SuperMini kit](hardware-2-4-ghz.md#esp32-c3-supermini-and-a-xiao-nrf52840). For another
kit, change the pins as its wiring section says. It is the part that differs on 2.4 GHz: a `uart:` block in place of `spi:`,
and `radio_type: bridle` with the UART it names. Everything else is as in
[step 2 of Getting started](getting-started.md#2-flash-the-component).

<!-- board-pinout: esp32c3-supermini -->
```yaml
esphome:
  name: io-homecontrol-2g4

esp32:
  variant: esp32c3
  framework:
    type: esp-idf

wifi:
  ssid: !secret wifi_ssid
  password: !secret wifi_password
  output_power: 8.5dB               # for the SuperMini only, see below

logger:
  level: DEBUG

api:

external_components:
  - source: github://laberning/home_io_control

uart:
  id: bridle_uart
  tx_pin: 21
  rx_pin:
    number: 20
    mode:
      input: true
      pullup: true                  # holds the line quiet while the co-processor restarts, see below
  baud_rate: 1000000
  rx_buffer_size: 1024

home_io_control:
  radio_type: bridle
  uart_id: bridle_uart
  bridle_band: io_2g4
  bridle_trace: true                # for the first start, see below

  node_id: "A1B2C3"                 # yours, from step 1 of Getting started
  system_key: !secret io_system_key # yours, from step 1 of Getting started
```

- `output_power` belongs to the SuperMini: at full Wi-Fi transmit power its connection to the access point can fail.
  Leave it out on another board.
- The pull-up on `rx_pin` keeps the line quiet while the co-processor restarts. Its TX pin floats then, and a
  floating line reads as noise bytes; the hub survives most of them, but a noise byte can spoil the one `ready` message
  that tells it the co-processor is up. A pull-up that an earlier build set stays on when you update the hub over the air,
  and only a power cycle or a reset of the board clears it, so power-cycle the hub once after you change this.
- There is no `rst_pin`, because this build has no reset wire. Add `rst_pin: <GPIO>` under `home_io_control:` if you
  fit one.
- `baud_rate` is the rate the Kite release images run at. A Kite build for another rate needs the same rate here,
  and this band needs at least 460800 baud.
- `bridle_trace` writes every message to and from the co-processor to the log as a `[bridle]` line. It helps on the
  first start and slows the hub down, so set it to `false` once the hub runs.

Every key of `radio_type: bridle` is described in the [configuration reference](configuration/index.md).

### First start

Flash the hub and read the log. On a good start it says which radio of the co-processor it uses and the firmware
version that board runs:

```text
using radio 0 of <the board's name>, firmware <Kite's version>
```

If the log shows an error instead,
[Troubleshooting](troubleshooting.md#the-co-processor-does-not-start-or-does-not-answer) names each message the
co-processor can cause and what to do.

## Get the system key

The hub needs the system key your devices already hold, or your devices need the hub's. The routes are those of
the 868 MHz band, described in [step 3 of Getting started](getting-started.md#3-get-your-devices-onto-the-hub): the
hub makes its own key and [pairs a device](pairing.md) to it, or the key comes from a controller that holds it
([key extraction](key-extraction.md)).

[Key extraction](key-extraction.md) from a KLR 200 remote has worked through the hub on 2.4 GHz: turn
**Recover System Key** on, then add a product on the KLR 200, and the hub logs the key. The KLR 200 may then say
"No products found"; the key is still right. Pairing a device to
the hub's own key (Discover & Pair) and `pairing_key_transfer: pull` have not been tried on 2.4 GHz. If you try one,
please open an [issue](https://github.com/laberning/home_io_control/issues) with the log, whatever the outcome.

With the key in place, [steps 4 and 5 of Getting started](getting-started.md#4-add-your-devices-to-the-yaml) add
your devices and check them.

## Choosing the Wi-Fi channel

2.4 GHz is also the band of Wi-Fi, and the two get in each other's way. Set your access point to a Wi-Fi channel
other than 6 and 11: those two overlap two of the three io channels, every other channel overlaps one. Channel 1 is
a good choice. In this project's tests it gave clearly better results than channel 8 while Wi-Fi was busy.

The hub does its part on its own: it looks at the Wi-Fi channel it is connected on and sends its requests on the io
channels that Wi-Fi disturbs least. Its log names the io channel it leaves out after Wi-Fi connects.

## What works and what does not

Works in the tests so far, all of them experimental:

- Open, close, stop and position on VELUX skylight blinds, with the position reported back, in an installation
  that also has a KLF 200 and a KLR 200. See [Supported devices](supported-devices.md#velux-on-24-ghz).
- Reading the status of a resting blind, which the hub wakes first.
- Following a move started from a KLR 200 remote, with the position reported back.
- Showing a STOP pressed on a KLR 200 remote. The hub hears the STOP and its next read leads with the short train and
  then wakes the resting blind, so the entity shows the stop about 5 seconds after the press. This comes from replaying
  the corpus captures `velux_klr200_exchange_stop_while_moving_2g4` and
  `velux_skylight_blind_statuspoll_rewake_after_remote_stop_2g4` through the hub; it is not yet re-measured on
  hardware. If the hub misses the STOP, the entity shows the blind moving until a later read wakes it, about
  16 seconds in the captured case ([ADR 0145](adr/0145-every-stop-a-device-receives-ends-its-remaining-time-hold.md)).
- [Key extraction](key-extraction.md) from a KLR 200.

Not tried, or not supported:

- **Pairing and key transfer** through the hub (Discover & Pair, `pairing_key_transfer: pull`): not tried, see
  [Get the system key](#get-the-system-key).
- **A press while another controller wakes a device**: while a KLF 200 or another controller wakes a blind, the
  co-processor stays on that controller's channel for up to about half a second. A remote press or a device report
  on one of the other two channels in that time can be missed, so the entity may not follow that press.
- **Any other device**: nobody has reported one. Yours may work; please report it either way.
- **One-way (1W) control**: `oneway_controllers:` and `recover_oneway_key:` are refused at validation, because no
  one-way frame has been seen on 2.4 GHz.
- **868 MHz devices through a co-processor** (`bridle_band: io_868`, with an SX1262 module on the co-processor):
  this exists for testing and development only. For 868 MHz devices, buy an ESP32 with a LoRa radio, as
  [Hardware for 868 MHz](hardware.md) describes.

## The captures behind the 2.4 GHz tests

Real traffic from the tests, replayed by the test suite:

- **The hub and the blind:** `velux_skylight_blind_exchange_execute_answer_46ms_2g4` and
  `velux_skylight_blind_exchange_execute_answer_47ms_2g4` (an authenticated open, and the longest
  answer delay the blind accepts), `velux_skylight_blind_exchange_move_to_half_2g4` (the hub moves
  the blind to 50 % and follows it to rest), `velux_skylight_blind_exchange_stop_short_train_2g4`
  (the hub stops it while it opens).
- **Status reads:** `velux_skylight_blind_statuspoll_rewake_after_stop_2g4`,
  `velux_skylight_blind_statuspoll_hub_request_resting_2g4`,
  `velux_skylight_blind_statuspoll_hub_request_setting_off_2g4` and
  `velux_skylight_blind_statuspoll_rewake_after_remote_stop_2g4`.
- **The KLR 200 remote:** `velux_klr200_exchange_execute_open_2g4`,
  `velux_klr200_exchange_stop_while_moving_2g4` (a STOP from the remote while the blind moves) and
  `velux_klr200_probe_status_poll_timed_2g4`.
- **The KLF 200 gateway:** `velux_klf200_probe_status_poll_timed_2g4`.

## How it differs on the air

The frames are the 868 MHz frames byte for byte, behind a short fixed header. They travel as IEEE 802.15.4 frames
with their own start-of-frame delimiter on three channels, 2425, 2450 and 2475 MHz, in place of the three 868 MHz
channels, and a sleeping device is woken by a train of short frames in place of a long preamble. The
[corpus notes](https://github.com/laberning/home_io_control/blob/main/tests/corpus/README.md) describe the frame
layout, and the captures named in
[The captures behind the 2.4 GHz tests](#the-captures-behind-the-24-ghz-tests) are real traffic.

## Getting help

Open an [issue in Home IO Control](https://github.com/laberning/home_io_control/issues) for anything you see, whichever
part causes it: the hub, Kite or the protocol. Say which kit you built and attach the log with `bridle_trace: true`.
Kite's and Bridle's own issue trackers are for people who build or port the firmware or write a driver.

## See also

<!-- doxygen-subpages -->
- [Hardware for 2.4 GHz](hardware-2-4-ghz.md)
<!-- /doxygen-subpages -->

Hardware for 2.4 GHz holds the kits and their wiring. Further pages:

- [Configuration reference](configuration/index.md): every key of `radio_type: bridle`
- [Troubleshooting](troubleshooting.md#the-co-processor-does-not-start-or-does-not-answer): the co-processor's messages
- [Kite](https://github.com/laberning/kite), [Bridle](https://github.com/laberning/bridle): the firmware and the protocol
