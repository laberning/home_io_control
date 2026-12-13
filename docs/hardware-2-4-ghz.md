# Hardware for 2.4 GHz
<!-- doxygen-label: hardware_2g4 -->

This page is for IO-Homecontrol devices on 2.4 GHz, which VELUX sells outside Europe. It covers which boards to
buy and how to wire them. Devices sold in Europe use 868 MHz and need a different board: see
[Hardware for 868 MHz](hardware.md). If you are not sure which band your devices use,
[Do you have the 2.4 GHz variant?](2-4-ghz.md#do-you-have-the-24-ghz-variant) says how to tell.

2.4 GHz support is experimental. [Controlling 2.4 GHz devices](2-4-ghz.md) is the guide that leads through the
whole setup, and it sends you here for the boards.

## What you need

- **Any ESP32 board** with two free pins for a serial line. It runs Home IO Control and does not need a LoRa radio.
  This documentation calls it the *hub*.
- **A second small board with an nRF52840 chip**, the *co-processor*. It does the 2.4 GHz radio work and talks to
  the hub over the serial line.
- **[Kite](https://github.com/laberning/kite)**, the firmware for the co-processor. Its releases have a ready
  image for each co-processor board below.
- **Jumper wires**, or two boards that stack, and a USB cable.

## Kits

These pairs of boards are described here. Each row links to its wiring.

| Kit | Hub (ESP32 board) | Co-processor board | Kite image | Tested how |
|---|---|---|---|---|
| [Feather stack](#feather-stack) | Adafruit Feather ESP32-S3 | Adafruit Feather nRF52840 Express | `feather_nrf52840` | Reported by `maser228`: runs real VELUX blinds, see [Supported devices](supported-devices.md#velux-on-24-ghz) |
| [SuperMini and XIAO](#esp32-c3-supermini-and-a-xiao-nrf52840) | ESP32-C3 SuperMini | Seeed XIAO nRF52840 | `xiao_nrf52840` | Built and tested in this project: run against a stand-in device and replayed against recorded 2.4 GHz traffic. Has a tested config, [boards/esp32c3-supermini.yaml](https://github.com/laberning/home_io_control/blob/main/config/boards/esp32c3-supermini.yaml) |
| [ItsyBitsy stack](#itsybitsy-stack) | Adafruit ItsyBitsy ESP32 | Adafruit ItsyBitsy nRF52840 Express | `itsybitsy_nrf52840` | Not built yet; expected to work like the Feather stack |

Any other ESP32 board with two free pins can be the hub. The co-processor has to be a board Kite has an image for:
[Kite's board page](https://github.com/laberning/kite/blob/main/docs/boards.md) lists them with their pins.

## Wire the two boards

Every kit needs the same connections; the reset wire is optional. The pins of each co-processor board are on
[Kite's board page](https://github.com/laberning/kite/blob/main/docs/boards.md).

| Connection | On the hub | On the co-processor |
|---|---|---|
| Serial line, hub to co-processor | the pin you name as `tx_pin` | its UART RX |
| Serial line, co-processor to hub | the pin you name as `rx_pin` | its UART TX |
| Reset (optional) | a free pin, named as `rst_pin` | its reset pin |
| Ground | GND | GND |

The reset wire lets the hub restart the co-processor on its own. The builds described here run without it: a
co-processor that hangs is then restarted by a power cycle. Set `rst_pin` only when the wire is fitted, and leave
the key out otherwise.

### Feather stack

This kit is the design of [maser228](https://github.com/maser228), who runs it with real VELUX blinds; thank you.
It is two Adafruit Feathers stacked on each other: a Feather ESP32-S3 as the hub and a Feather nRF52840 Express as
the co-processor. Take the Feather ESP32-S3 with the PCB antenna; the build in the photos has the version with a
connector for a remote antenna.

![The Feather stack from above: the Feather nRF52840 Express sits on top of the Feather ESP32-S3](images/feather_stack_top.jpg)

![The Feather stack from the side: header pins at both ends join the two boards](images/feather_stack_side.jpg)

Photos by maser228. Only the header pins the stack needs are soldered.

If stacking covers the buttons of one board, cover those of the hub: ESPHome updates it over USB or over the air
without a button, while flashing the co-processor takes its reset button. With plain wires in place of header pins
you can open the stack instead.

The stack joins the pins that sit at the same header position, which is all this kit needs:

| Header position | Feather ESP32-S3 (hub) | Feather nRF52840 Express (co-processor) |
|---|---|---|
| 3V | 3V | 3V |
| GND | GND | GND |
| RX | GPIO38, set as `tx_pin` | UART RX |
| TX | GPIO39, set as `rx_pin` | UART TX |
| Not in the stack: a separate wire (optional) | a free GPIO, set as `rst_pin` | RST |

- Feathers put TX and RX at the same header positions, so a plain stack joins RX to RX and TX to TX. That is fine:
  the ESP32 routes its UART to any pin, so the hub sends on the pin labelled RX and receives on the pin labelled TX:

```yaml
uart:
  id: bridle_uart
  tx_pin: 38          # the Feather ESP32-S3's pin "RX", which meets the co-processor's RX
  rx_pin: 39          # the Feather ESP32-S3's pin "TX", which meets the co-processor's TX
  baud_rate: 1000000
  rx_buffer_size: 1024
```

- One USB cable or one LiPo battery on either board powers both. Keep the battery and the USB cable on the same
  board if you want the battery charged.
- For the rest of the config, start from the one under [Configure the hub](2-4-ghz.md#configure-the-hub): replace its
  `esp32:` block with the one for your board and its `uart:` block with the one above, leave out `rst_pin`
  unless you fit the reset wire, and leave out `output_power`.

### ESP32-C3 SuperMini and a XIAO nRF52840

The kit this project is developed on: an ESP32-C3 SuperMini as the hub and a Seeed XIAO nRF52840 as the co-processor, joined by
wires. The config under [Configure the hub](2-4-ghz.md#configure-the-hub) is for this kit.

| Connection | SuperMini (hub) | XIAO nRF52840 (co-processor) |
|---|---|---|
| Serial line, hub to co-processor | `tx_pin`, GPIO21 | pad D7 (UART RX) |
| Serial line, co-processor to hub | `rx_pin`, GPIO20 | pad D6 (UART TX) |
| Reset (optional, not fitted on the project's build) | a free pin that is not a strapping pin, GPIO10 for example, as `rst_pin` | the reset pad |
| Ground | GND | GND |

The same wiring is in
[config/boards/esp32c3-supermini.yaml](https://github.com/laberning/home_io_control/blob/main/config/boards/esp32c3-supermini.yaml).

### ItsyBitsy stack

An Adafruit ItsyBitsy ESP32 and an ItsyBitsy nRF52840 Express are expected to work as a pair. This kit has not been
tried yet, so it has no pins or config here: make the connections of the table above and adapt the config as
for the Feather stack.

## Why it takes a second board

No radio inside an ESP32 is known to receive this variant: Wi-Fi and Bluetooth cannot, and the 802.15.4 radio of
the ESP32-C6 and C5 has no public way to set the start-of-frame delimiter these frames use
([Bridle ADR 0001](https://github.com/laberning/bridle/blob/main/docs/adr/0001-one-protocol-for-every-band-radios-offer-phy-profiles.md)).

One radio chip would fit a single board well: the Microchip AT86RF233, an 802.15.4 transceiver that an ESP32
drives over SPI, as it drives a LoRa radio. Its datasheet has a register for the start-of-frame delimiter
(`SFD_VALUE`). No ready-made board that combines it with an ESP32 seems to be on sale, and Home IO Control has no
driver for it yet. If you design PCBs and would like to build such a board, please open an
[issue](https://github.com/laberning/home_io_control/issues): with a board to test on, a driver for it could make
2.4 GHz a one-board build like the LoRa boards.

## See also

- [Controlling 2.4 GHz devices](2-4-ghz.md): the whole setup, from flashing the co-processor to a moving blind
- [Hardware for 868 MHz](hardware.md): the boards for devices sold in Europe
- [Updating the co-processor firmware](coprocessor-firmware-update.md): replace the co-processor firmware from the hub, without USB
- [Configuration reference](configuration/index.md): every key of `radio_type: bridle`
- [Kite's board page](https://github.com/laberning/kite/blob/main/docs/boards.md): the pins of each co-processor board
