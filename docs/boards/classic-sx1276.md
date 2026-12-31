# Heltec V2, LilyGO T3 and T-Beam with SX1276
<!-- doxygen-label: board_classic_sx1276 -->

Boards with the original ESP32 and an SX1276 radio, wired almost alike. The **Heltec WiFi LoRa 32 V2**
is confirmed in this project. The **LilyGO T3 V1.6.1** (TTGO LoRa32 V2.1), **LoRa32 V1.3** and
**T-Beam v1.2** are reported by users. They work well for most devices, so keep one you own. For a
new purchase, [Hardware for 868 MHz](../hardware.md) helps you compare the current boards.

## At a glance

| | |
|---|---|
| Price | About US$15 for the LilyGO T3 V1.6.1 |
| Radio | SX1276 |
| Display | 0.96 inch OLED; on the T-Beam an option for its header |
| 868 MHz antenna | Heltec V2: SMA cable with a small screw-on antenna included. T3 V1.6.1: SMA connector. LoRa32 V1.3: IPEX (U.FL) connector |
| Power | Micro-USB on the T3 V1.6.1 and LoRa32 V1.3; battery socket with charging on the Heltec V2 and T3 V1.6.1; the T-Beam has a holder for an 18650 cell |
| Flash | T3 V1.6.1: 4 MB |
| Extras | T-Beam: GPS receiver, which the hub does not use |

## Strengths and drawbacks

**Strengths**

- The only radio chip here with [IO-Homecontrol support in hardware](../hardware.md#which-radio-chip).
- Long in use with Somfy, VELUX, Atlantic and Thermor devices.
- The T3 V1.6.1 is one of the cheapest boards here.
- A larger antenna screws on without an adapter: the Heltec V2 has an SMA cable in the box, and the T3 V1.6.1 an
  SMA connector on the board.

**Drawbacks**

- An older generation. Heltec is phasing out the V2.
- The hardware mode loses the frames of a few devices. The [software driver](#if-a-device-stays-silent) reads them.

## Pins

All four use `radio_type: sx1276` and the same `spi:` pins: `clk_pin: 5`, `mosi_pin: 27`,
`miso_pin: 19`. Only the reset pin differs.

| Board | `home_io_control:` pins |
|---|---|
| Heltec V2, LilyGO LoRa32 V1.3 | `cs_pin: 18`, `rst_pin: 14`, `dio0_pin: 26` |
| LilyGO T3 V1.6.1, LilyGO T-Beam v1.2 | `cs_pin: 18`, `rst_pin: 23`, `dio0_pin: 26` |

## If a device stays silent

Set `radio_type: sx1276_software`. The chip's hardware mode drops the frames of a few devices without a trace,
and this driver reads them. [Which radio chip?](../hardware.md#which-radio-chip) explains why.

## Heltec V2

Start from [its starter config](https://github.com/laberning/home_io_control/blob/main/config/examples/heltec-v2.yaml). Its pin block:

<!-- board-pinout: heltec-v2 -->
```yaml
spi:
  clk_pin:
    number: 5
    ignore_strapping_warning: true
  mosi_pin: 27
  miso_pin: 19

home_io_control:
  cs_pin: 18
  rst_pin: 14
  dio0_pin: 26
  radio_type: sx1276
```

One clone of the V2 pairs an Atlantic Adelis towel dryer, but an Atlantic Tatou radiator answered none
of its requests and answered an SX1262 board seconds later ([issue #199](https://github.com/laberning/home_io_control/issues/199)).

## LilyGO T3 V1.6.1

Begin with the Heltec V2 starter and set `rst_pin: 23`. Then change three things in its display section:

1. Set `sda: 21` and `scl: 22`.
2. Delete the `power_supply:` block: its GPIO21 is the T3's SDA line.
3. Delete `reset_pin: 16` from `display:`. The board boot-loops with it (issue #291).

📣 Reported by five users: VELUX SSL shutters (two users, one of them in issue #57), VELUX roof windows
(issue #225), Thermor radiators (issue #228), and a Somfy horizontal awning two-way with a Situo 1 io
Pure II (issues #289, #291).

## LilyGO LoRa32 V1.3

📣 Reported with three awnings and five shutters (issue #57).

## LilyGO T-Beam v1.2

The on-board power chip needs no configuration: the radio comes up with no `axp` block and no rail
setting. The OLED header is I2C SDA 21 / SCL 22, as on the T3 V1.6.1.

📣 Reported with five mains Somfy RS100 IO roller shutters, two-way ([pull request #258](https://github.com/laberning/home_io_control/pull/258)).

## See also

- [Supported boards](../supported-boards.md): all boards side by side
