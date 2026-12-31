# Heltec e-paper boards
<!-- doxygen-label: board_heltec_e_paper -->

Two ESP32-S3 boards with an SX1262 radio and an e-paper display. The **Vision Master E290** has a
2.9 inch panel, a starter config that drives it, and is confirmed in this project. The **Wireless
Paper V1.2** is reported by one user for one-way use; its display needs an extra ESPHome component.

## At a glance

| | |
|---|---|
| Price | About US$20 |
| Radio | SX1262 |
| Display | E290: 2.9 inch e-paper, 296x128. Wireless Paper: 2.13 inch e-paper, 250x122 |
| Case | None listed by Heltec |
| 868 MHz antenna | E290: small snap-on antenna included (IPEX, also called U.FL). Wireless Paper: antenna included |
| Wi-Fi antenna | E290: built in, with a second snap-on connector (IPEX). The schematic connects only one of two antenna paths, so expect to move a tiny resistor before an external antenna works; not tried here |
| Power | USB-C or a battery on an SH1.25 socket |
| Flash | E290: 16 MB |
| ESPHome | The E290 starter needs 2026.11.0 or newer |

## Strengths and drawbacks

These are about the Vision Master E290.

**Strengths**

- The display shows the hub's status from the first flash.
- The large 2.9 inch screen has room for more than status. The hub can double as a
  [small dashboard](../status-display.md#a-small-dashboard-on-the-vision-master-e290), for example with the
  temperatures or the energy use of your house.
- E-paper gives off no light and looks like printed paper, so it sits quietly in a living room or bedroom.
- It is readable from the side and in bright light, and it keeps its picture without power.
- It costs about as much as a board with a small OLED.

**Drawbacks**

- Black and white only.
- No backlight: you cannot read it in a dark room.
- E-paper suits values that change now and then, not moving or constantly changing content.
- No case from Heltec: for a place in the room, you print or build one.
- A larger, screw-on antenna needs an adapter cable (IPEX to SMA) that is not in the box.

## What to order

Order the Vision Master E290 with the option "LoRa Band 863~870MHz". Heltec also sells it for other bands and
without a LoRa radio, and those versions do not work for 868 MHz devices.

## Vision Master E290

✅ Confirmed at close range with a Somfy Izymo dimmer and a Somfy Sunea IO awning, two-way.
Pairing from the board and its range are not measured here. Start from
[its starter config](https://github.com/laberning/home_io_control/blob/main/config/examples/heltec-vision-master-e290.yaml). Its pin block:

<!-- board-pinout: heltec-vision-master-e290 -->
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
```

`spi:` is a list because the display has a bus of its own, and `spi_id` tells the hub which one the
radio is on. [The Vision Master E290 and the Wireless Tracker V2](../status-display.md#the-vision-master-e290-and-the-wireless-tracker-v2)
describes the display and how to change it.

## Wireless Paper V1.2

📣 Reported over 1W with two VELUX roof windows (issue #249). The pins for `home_io_control:` are
`cs_pin: 8`, `rst_pin: 12`, `dio1_pin: 14` and `busy_pin: 13`, with `tcxo_voltage: 1_8V`. The `spi:` pins
are not reported.

ESPHome has no built-in model for the display. The reporter published
[a component for it](https://github.com/CKUL/heltec-wireless-paper-v12-esphome), with the display pins and an
example. It is not part of this project and has not been tried here.

## See also

- [Supported boards](../supported-boards.md): all boards side by side
