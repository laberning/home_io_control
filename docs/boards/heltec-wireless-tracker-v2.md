# Heltec Wireless Tracker V2
<!-- doxygen-label: board_heltec_wireless_tracker_v2 -->

A small ESP32-S3 board with an SX1262 radio, a [front-end module](../front-end-modules.md), a colour
LCD and a GNSS receiver. It is confirmed in this project at close range with a Somfy Izymo dimmer and
a Somfy Sunea IO awning, two-way. Pairing from the board and its range are not measured here.

## At a glance

| | |
|---|---|
| Price | About US$30 |
| Radio | SX1262 with a front-end module. Keep `tx_power: 1` |
| Display | 160x80 colour LCD |
| Case | None listed by Heltec |
| 868 MHz antenna | SMA cable with a small screw-on antenna included |
| Wi-Fi antenna | Built in, no connector for an external one |
| Power | USB-C, a battery or a solar panel |
| Flash | 8 MB |
| Extras | GNSS (GPS) receiver, which the hub does not use |

## Strengths and drawbacks

**Strengths**

- The amplifier also works for receiving, so the board may hear a device that is far away or behind a wall. How
  much range it adds is not measured.
- An SMA cable is in the box, so you can screw on a larger antenna without buying an adapter.
- The only board here with a colour display, and you can
  [make it your own](../status-display.md#making-the-display-your-own).

**Drawbacks**

- It costs more than the Heltec V4.3, which has the same amplifier.
- No case from Heltec: you print or build one.

## What to order

Order the option for 863~870MHz. Make sure it is the V2: the pins follow Heltec's V2.3 schematic. The Tracker V1.x has another radio wiring and no front-end
module, so this config does not fit it. The version is printed on the board.

## Configuration

Start from [its starter config](https://github.com/laberning/home_io_control/blob/main/config/examples/heltec-wireless-tracker-v2.yaml). Its pin block:

<!-- board-pinout: heltec-wireless-tracker-v2 -->
```yaml
spi:
  - id: radio_spi
    clk_pin: 9
    mosi_pin: 10
    miso_pin: 11

home_io_control:
  spi_id: radio_spi
  cs_pin: 8
  rst_pin: 12
  dio1_pin: 14
  busy_pin: 13
  radio_type: sx1262
  tcxo_voltage: 1_8V
  fem: kct8103l
  vfem_pin: 7
  fem_en_pin: 4
  fem_pa_pin: 5
  tx_power: 1
```

`spi:` is a list because the display has a bus of its own, and `spi_id` tells the hub which one the
radio is on. [The Vision Master E290 and the Wireless Tracker V2](../status-display.md#the-vision-master-e290-and-the-wireless-tracker-v2)
describes the display and how to change it.

Keep `tx_power: 1`, as the starter sets it. The amplifier comes on top of that value, so a higher one can
exceed the legal limit for 868 MHz. [Front-end modules](../front-end-modules.md) has the details.

## See also

- [Supported boards](../supported-boards.md): all boards side by side
- [Front-end modules](../front-end-modules.md): transmit power and signal strength on this board
