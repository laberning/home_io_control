# Hardware for 868 MHz
<!-- doxygen-label: hardware -->

Which board to buy for IO-Homecontrol devices on 868 MHz: everything sold in Europe. VELUX products
sold outside Europe use 2.4 GHz, and no board on this page reaches them: see
[Hardware for 2.4 GHz](hardware-2-4-ghz.md).

If you already own a board, look it up in [Supported boards](supported-boards.md) and use it.

## What you need

- **An ESP32 board with an SX1276, SX1262 or LR1121 radio** for 868 MHz. Many boards are sold for several
  bands: choose the option for 868 MHz, which Heltec calls 863~870MHz.
- **An 868 MHz antenna.** Most boards come with a small one.
- **A USB cable** to flash and power the board.

Other radio chips do not work. There is no driver for the CC1101 (issue #177), and the SX1268 does
not cover 868 MHz.

## A good place to start

Every board marked ✅ Confirmed in [Supported boards](supported-boards.md) works as a hub, so choose by
what you want around the radio. If you do not want to compare, take one of these three. Most of this
project's development and testing happens on the first two.

- **[Heltec WiFi LoRa 32 V3](boards/heltec-v3.md):** the most common board in user reports. Somebody has
  probably met your problem before, and cases are easy to find.
- **[LilyGO T3-S3 V1.3 LR1121](boards/lilygo-t3-s3.md):** its radio can receive fixes, because the hub can
  update the LR1121's own firmware.
- **[Heltec RCC6-62](boards/heltec-rcc6-62.md):** small, cheap and already in a case, if you do not need a
  display.

If you want something else, go through the questions below, or
[compare the boards](#compare-the-boards) side by side. Most boards cost roughly 10 to 40 US dollars. What
you pay depends on where you live: prices, shipping and taxes differ by region.

## Do you want a display?

The display shows the network, the address and the connection to Home Assistant, and you can
[change what it shows](status-display.md). The hub works the same without one.

| Display | Boards |
|---|---|
| None | [Heltec RCC6-62](boards/heltec-rcc6-62.md), [Seeed XIAO kits](boards/seeed-xiao.md) |
| Small OLED | [Heltec V3](boards/heltec-v3.md), [Heltec V4.3](boards/heltec-v4.md), [LilyGO T3-S3](boards/lilygo-t3-s3.md) |
| Small colour LCD | [Heltec Wireless Tracker V2](boards/heltec-wireless-tracker-v2.md) |
| 2.9 inch e-paper, readable without power | [Heltec Vision Master E290](boards/heltec-e-paper.md) |

## Do you want a case?

Most of these boards are sold bare.

- **Included:** the [Heltec RCC6-62](boards/heltec-rcc6-62.md) comes in a small plastic housing.
- **As an option when you order:** the [Heltec V3](boards/heltec-v3.md) and the
  [Seeed XIAO ESP32-S3 kit](boards/seeed-xiao.md).
- **From a 3D printer:** users publish models for the [LilyGO T3-S3](boards/lilygo-t3-s3.md).

A closed metal case shields the radio. If you use one, put the antenna outside.

## Which radio chip?

All three are confirmed on real devices, so the chip need not decide your choice. They differ in these
points:

| Radio | For it | Against it |
|---|---|---|
| **SX1262** | The most common chip on current boards and in user reports | Its firmware is fixed |
| **LR1121** | The hub can [update its firmware](lr1121-firmware.md) | Few boards carry it |
| **SX1276** | The only one of the three with IO-Homecontrol support in the chip itself | That hardware mode loses the frames of a few devices; there is a software driver for them |

The SX1276 reads and writes IO-Homecontrol frames in hardware; on the other two chips the hub does
that in software. The hardware mode has a known weakness: some devices pause for a moment between two
characters of a frame, and the chip drops such a frame without a trace. If a device stays silent on
your SX1276 board, set `radio_type: sx1276_software`. This driver leaves the hardware mode off and
reads those frames too.

## Is a device far away?

A device answers with at most 25 mW, so a louder hub does not reach further: the hub must also
hear the reply. Start with a better antenna, because it helps in both directions
(issue #110). On one board about 30 % of the status
reads of a screen motor lost the device's last reply; after a change to an 868 MHz dipole whip
antenna it ran two weeks without a loss (issue #245).

Some boards are also sold in a "PA" version. A power amplifier (PA) raises the transmit power
above what the radio chip delivers alone. IO-Homecontrol does not need it, for the reason above,
so the version without is the one to get.

Most antennas you buy separately screw onto an SMA connector. The
[LilyGO T3-S3 V1.3 LR1121](boards/lilygo-t3-s3.md), the
[Heltec Wireless Tracker V2](boards/heltec-wireless-tracker-v2.md) and the
[Heltec RCC6-62](boards/heltec-rcc6-62.md) come with a cable that has one. The other boards in the table
below have a small snap-on antenna, on a connector called IPEX or U.FL, and need an adapter cable from
IPEX to SMA.

The [Heltec V4.3](boards/heltec-v4.md) and the
[Heltec Wireless Tracker V2](boards/heltec-wireless-tracker-v2.md) also amplify what they receive, which
may help. How much range that adds is not measured, and on these boards `tx_power` stays at 1: see
[Front-end modules](front-end-modules.md).

## Wi-Fi or a network cable?

Every board here can use Wi-Fi. The [LilyGO T-ETH-Elite](boards/lilygo-t-eth-elite.md) with a LoRa shield
also has Ethernet. Users report it as working; it has no starter config, so you put the YAML together
yourself.

If the Wi-Fi is weak where the hub should sit, try another spot for the hub or the access point first. An
external Wi-Fi antenna can help too. The [Seeed XIAO kits](boards/seeed-xiao.md) take one without soldering;
on the [LilyGO T3-S3](boards/lilygo-t3-s3.md) and the [Heltec V4.3](boards/heltec-v4.md) with a display you
have to move a tiny resistor first.

## Ready-made or build your own?

A board with a starter config is the quickest way: you copy one file and fill in a few values. The
[Seeed XIAO kits](boards/seeed-xiao.md) are smaller, and need some YAML of your own. If you have an ESP32
and a radio module in a drawer, [Hand-wired and custom boards](boards/hand-wired.md) has builds that work
for others.

## Compare the boards

These boards are confirmed in this project, have a starter config and are sold new.

| Board | Display | Case | Radio | Antenna in the box | Amplifier |
|---|---|---|---|---|---|
| [Heltec V3](boards/heltec-v3.md) | OLED | Option | SX1262 | Snap-on | No |
| [Heltec V4.3](boards/heltec-v4.md) | OLED | No | SX1262 | Snap-on | Yes |
| [LilyGO T3-S3 V1.3 LR1121](boards/lilygo-t3-s3.md) | OLED | 3D print | LR1121 | Screw-on, with SMA cable | No |
| [Heltec Vision Master E290](boards/heltec-e-paper.md) (1) | E-paper | No | SX1262 | Snap-on | No |
| [Heltec Wireless Tracker V2](boards/heltec-wireless-tracker-v2.md) (1) | Colour LCD | No | SX1262 | Screw-on, with SMA cable | Yes |
| [Heltec RCC6-62](boards/heltec-rcc6-62.md) (1) | None | Included | SX1262 | Snap-on, plus SMA cable | No |

(1) Tested here with commands and status reads at close range. Pairing from the board and its range are
not measured.

[Supported boards](supported-boards.md) lists every other board, including those only users have reported.

## Board and module pages

<!-- doxygen-subpages -->
- [Supported boards](supported-boards.md)
- [Front-end modules](front-end-modules.md)
<!-- /doxygen-subpages -->

## See also

- [Getting started](getting-started.md): flashing the board you picked
- [Status display](status-display.md): what the board's display shows and how to change it
- [Hardware for 2.4 GHz](hardware-2-4-ghz.md): the boards for VELUX products sold outside Europe
