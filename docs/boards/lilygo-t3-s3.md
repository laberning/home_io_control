# LilyGO T3-S3
<!-- doxygen-label: board_lilygo_t3_s3 -->

An ESP32-S3 board that LilyGO sells with several radios. The **T3-S3 V1.3 LR1121** is confirmed in this project. The version
with the **SX1262** is reported by users. The version with the **SX1276** is
[untested](../supported-boards.md#untested-boards).

## At a glance

| | |
|---|---|
| Price | About US$25 with the LR1121, US$15 with the SX1262 |
| Radio | LR1121, SX1262 or SX1276, by version |
| Display | 0.96 inch OLED; one version has a 2.13 inch e-paper display |
| Case | None from LilyGO; users publish models for 3D printing |
| 868 MHz antenna | V1.3 LR1121: SMA cable with a small screw-on antenna included |
| Wi-Fi antenna | Built in. V1.3: a snap-on connector (IPEX) next to pin IO38 for an external one, used only after a tiny resistor is moved |
| Power | USB-C; the V1.3 LR1121 also takes a battery (PH2.0, with charging) or a solar panel |
| Flash | 4 MB |
| Extras | microSD slot and, on the V1.3 LR1121, a QWIIC socket |

## Strengths and drawbacks

**Strengths**

- The hub can [update the firmware](../lr1121-firmware.md) of the LR1121, so that radio can receive fixes.
- This project is developed and tested on the LR1121 version.
- The V1.3 LR1121 has an SMA cable in the box, so you can screw on a larger antenna without buying an adapter.
- The SX1262 version is one of the cheapest boards here.
- If you can solder, the V1.3 can use an external Wi-Fi antenna, which helps where the Wi-Fi is weak.

**Drawbacks**

- Easy to order the wrong one: several versions share the name and differ in the radio.
- No case from LilyGO: you print or build one.

## An external Wi-Fi antenna

The connector next to pin IO38 is not connected when the board arrives: a resistor sends the signal to the
built-in antenna. An antenna plugged in there does nothing until you move that resistor.
[LilyGO's hardware page](https://github.com/Xinyuan-LilyGO/LilyGo-LoRa-Series/blob/master/docs/en/t3_s3_lr1121/t3_s3_lr1121_hw.md#wifi-ipex)
has a photo of the spot. The 868 MHz antenna belongs on the connector at the other end,
next to pin IO37.

## What to order

For the LR1121, order the "T3 S3 V1.3" with the LR1121 radio for 868 MHz: that is the board this
project runs. The earlier "T3 S3 LR1121" has the same radio and the same pins, so it should work too.
Each radio needs its own config.

## T3-S3 with the LR1121

✅ Confirmed. Start from [its starter config](https://github.com/laberning/home_io_control/blob/main/config/examples/t3s3-lr1121.yaml). Its pin block:

<!-- board-pinout: t3s3 -->
```yaml
spi:
  clk_pin: 5
  mosi_pin: 6
  miso_pin:
    number: 3
    ignore_strapping_warning: true

home_io_control:
  cs_pin: 7
  rst_pin: 8
  busy_pin: 34
  dio1_pin: 36
  radio_type: lr1121
  tcxo_voltage: 3_0V
```

`dio1_pin` carries the LR1121's DIO9 interrupt line. Updating the radio's firmware is optional.
Release `1.5` is a security release and needs a newer bootloader than most boards ship with:
[LR1121 firmware update](../lr1121-firmware.md) describes both updates.

## T3-S3 with the SX1262

📣 Reported with two VELUX solar screens and their 1W remotes linked (issue #209), and with two
Atlantic Calypso water heaters, whose key came from a Cozytouch bridge (issue #313). All run
two-way. The pins should be the same on v1.2 and v1.3. Start from
[its starter config](https://github.com/laberning/home_io_control/blob/main/config/examples/t3s3-sx1262.yaml). Its pin block:

<!-- board-pinout: t3s3-sx1262 -->
```yaml
spi:
  clk_pin: 5
  mosi_pin: 6
  miso_pin:
    number: 3
    ignore_strapping_warning: true

home_io_control:
  cs_pin: 7
  rst_pin: 8
  busy_pin: 34
  dio1_pin: 33
  radio_type: sx1262
  tcxo_voltage: 1_8V
```

The board of issue #313 is the version with an e-paper display. Its pins are the same, and its
display stays unused: the starter drives only the OLED, so delete the display section on that board.

## See also

- [Supported boards](../supported-boards.md): all boards side by side
