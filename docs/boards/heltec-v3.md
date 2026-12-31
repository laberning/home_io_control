# Heltec WiFi LoRa 32 V3
<!-- doxygen-label: board_heltec_v3 -->

An ESP32-S3 board with an SX1262 radio and a small OLED. It is confirmed in this project and the most
common board in user reports. V3, V3.2 and V3.4 all work. This page also covers the
Heltec Wireless Stick Lite V3.1, which has the same pins.

## At a glance

| | |
|---|---|
| Price | About US$20 |
| Radio | SX1262 |
| Display | 0.96 inch OLED |
| Case | Plastic shell as an order option; many designs from other makers |
| 868 MHz antenna | Small snap-on antenna included (IPEX, also called U.FL) |
| Wi-Fi antenna | Built in, no connector for an external one |
| Power | USB-C, or a battery on an SH1.25 socket, with charging |
| Flash | 8 MB |

## Strengths and drawbacks

**Strengths**

- The board most other users have, so a problem you meet has probably been met before.
- This project is developed and tested on it.
- Cases are easy to find, and Heltec offers one when you order.

**Drawbacks**

- A larger, screw-on antenna needs an adapter cable (IPEX to SMA) that is not in the box.

## What to order

Order the option for 863~870MHz. A Heltec V4 looks much like the V3 and needs another config, so check the
version printed on the board.

## Configuration

Start from [its starter config](https://github.com/laberning/home_io_control/blob/main/config/examples/heltec-v3.yaml), as
[Getting started](../getting-started.md#start-from-a-starter-config) describes. Its pin block, which
also fits the Wireless Stick Lite V3.1:

<!-- board-pinout: heltec-v3 -->
```yaml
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
```

`clk_pin`, `mosi_pin` and `miso_pin` belong to ESPHome's own `spi:` bus. The `home_io_control:` block
takes only the pins that go to the radio chip.

## Heltec Wireless Stick Lite V3.1

📣 Reported with two Somfy J406io exterior venetian blinds, two-way (issue #161). It has no display:
delete the display section if you begin with the V3 starter.

## See also

- [Supported boards](../supported-boards.md): all boards side by side
