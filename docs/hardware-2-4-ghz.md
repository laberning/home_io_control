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
| [ItsyBitsy stack](#itsybitsy-stack) | Adafruit ItsyBitsy ESP32 | Adafruit ItsyBitsy nRF52840 Express | `itsybitsy_nrf52840` | Built and tested in this project: the co-processor firmware update ran 10 of 10 times over the wires. Has a tested config, [boards/itsybitsy-esp32.yaml](https://github.com/laberning/home_io_control/blob/main/config/boards/itsybitsy-esp32.yaml) |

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
  rx_pin:             # the Feather ESP32-S3's pin "TX", which meets the co-processor's TX
    number: 39
    mode:
      input: true
      pullup: true    # holds the line quiet while the co-processor restarts
  baud_rate: 1000000
  rx_buffer_size: 1024
```

- The pull-up on `rx_pin` is for the moments the co-processor restarts and its TX pin floats; see the
  [pull-up note](2-4-ghz.md#configure-the-hub) of the config guide. A pull-up that an earlier build set stays on over
  the air, and only a power cycle clears it.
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

An Adafruit ItsyBitsy nRF52840 Express sits on top of an Adafruit ItsyBitsy ESP32. Both boards have the same two rows of
14 header pins, so the stack joins the pins at the same position and needs no wires, except an optional one for the reset.
The ESP32 is the hub and the nRF52840 the co-processor. Power comes in through either board's USB port and feeds both.

You need:

- an Adafruit ItsyBitsy ESP32 and an Adafruit ItsyBitsy nRF52840 Express;
- male header strips for the nRF52840 and a few female header pieces for the stack;
- a short piece of wire for the optional reset.

![The finished stack from the side, with the nRF52840 on top](images/itsybitsy_stack.jpg)

**The connections.** The stack needs five contacts. The positions are the labels printed on the boards:

| Header position | ItsyBitsy ESP32 (hub) | ItsyBitsy nRF52840 Express (co-processor) |
|---|---|---|
| VHI | the joined supply, so either USB port powers both boards | the joined supply |
| G | GND | GND |
| RX | GPIO8, set as `tx_pin` | UART RX |
| TX | GPIO20, set as `rx_pin` | UART TX |
| A0 | GPIO25, set as `rst_pin` (optional) | A0, which Kite leaves unused; a wire on the nRF52840 carries it to RST |

The ItsyBitsy labels RX and TX like the Feather does, so the stack joins RX to RX and TX to TX. That is what the kit
needs: the ESP32 routes its UART to any pin, so the hub sends on the pin labelled RX and receives on the pin labelled TX.

GPIO8 is the pin labelled RX. ESPHome reserves GPIO8 of a classic ESP32 for the flash chip, and the ESP32 module on this
board wires its flash to other pins, so the config sets `ignore_pin_validation_error` on it. The rest of the pins are in
the tested board config:

<!-- board-pinout: itsybitsy-esp32 -->
```yaml
esp32:
  board: adafruit_itsybitsy_esp32
  framework:
    type: esp-idf

uart:
  id: bridle_uart
  tx_pin:
    number: 8                       # the pin labelled RX, which meets the co-processor's RX
    ignore_pin_validation_error: true
  rx_pin:
    number: 20                      # the pin labelled TX, which meets the co-processor's TX
    mode:
      input: true
      pullup: true                  # holds the line quiet while the co-processor restarts
  baud_rate: 1000000
  rx_buffer_size: 1024

home_io_control:
  radio_type: bridle
  uart_id: bridle_uart
  rst_pin: 25                       # optional, the reset wire below
  bridle_band: io_2g4
  tx_power: 4
```

The complete hub config, with the co-processor firmware update, is
[itsybitsy-esp32-bridle.yaml](https://github.com/laberning/home_io_control/blob/main/config/itsybitsy-esp32-bridle.yaml);
the board's part is
[boards/itsybitsy-esp32.yaml](https://github.com/laberning/home_io_control/blob/main/config/boards/itsybitsy-esp32.yaml).
For the rest of a config, start from the one under [Configure the hub](2-4-ghz.md#configure-the-hub) and replace its
`esp32:` and `uart:` blocks with the ones above.

**Build it in this order.** The order keeps the nRF52840 separable from the stack until everything works:

1. Solder male header strips, pins down, to the nRF52840. It then still fits a breadboard, which is handy while you
   work with it.
2. Push female header pieces onto the nRF52840's pins, but only where a contact is wanted: VHI, A0, G, TX and RX.
3. Push a few more female pieces onto spare pins. They hold the boards together and carry no signal.
4. Put the nRF52840 with its female pieces onto the ESP32, and solder the female pieces to the ESP32.

![Female pieces pushed onto the pins of the nRF52840 where a contact is wanted](images/itsybitsy_assembly.jpg)

5. Check that everything works. [Flash the co-processor](2-4-ghz.md#flash-the-co-processor), flash the hub and read its
   first log. The reset wire is optional, so the check does not need it.

![The two boards: male header strips on the nRF52840 below, female pieces on the ESP32 above](images/itsybitsy_boards.jpg)

6. Only then, add the reset wire if you want it: a short wire on top of the nRF52840 from its A0 pad to its RST pad.
   Through the stack, A0 reaches the ESP32's GPIO25, which lets the hub restart the co-processor.

![The reset wire on top of the nRF52840, from its A0 pad to its RST pad](images/itsybitsy_reset_pin.jpg)

**Pins that must stay out of the stack.** Where you put a female piece decides what the two boards share, so leave
these without a contact:

- **RST**, which would tie both resets together, so a reset of either board would reset the other. The reset wire above
  goes from A0 for this reason.
- **D2**, which sits at the position of a GND pin on the ESP32.
- **USB**, which would join the 5 V of two computers.
- **The pin labelled 5**, a 5 V output on the nRF52840.
- **3V and EN**, the regulator outputs and enables of two boards.
- **BAT**, and **SDA**, which is a strapping pin on the ESP32: better left out.

For a spare pin that only holds the boards together, take one of A1 to A5, SCK, MO, MI or SCL.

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
