# Supported boards
<!-- doxygen-label: supported_boards -->

Every board this project knows, by how you get it: ready to use, as parts that plug together, or
wired by hand. The board's page has its price, strengths and drawbacks, pins and quirks. If you
have no board yet, [Hardware for 868 MHz](hardware.md) helps you choose one.

## What the status means

✅ and 📣 mean the same as on [Supported devices](supported-devices.md); 🧪 here means untested:

| Status | Meaning |
|---|---|
| ✅ Confirmed | Has run against real IO-Homecontrol devices in this project |
| 📣 Reported | A user runs the board and says it works. It has not been tested here |
| 🧪 Untested | The pins come from the vendor. Nobody has reported a run |

"1W only" means the reporter drives the device one-way; two-way use of that board is not reported.
"Tested at close range" means status reads, dimmer commands and awning moves worked near the
devices; pairing from the board and its range are not measured.

A starter config is a complete file for one board. Without one, begin with
[Another board](getting-started.md#another-board) and take the pins from the board's page.

## Prices

The prices on the board pages are rough, in US dollars, and without shipping and taxes. What you pay
depends on your region and the shop, so compare the total before you order.

## Ready to use

The radio is on the board: connect an antenna and a USB cable.

| Board | Radio | Status | Display | Starter config | Notes |
|---|---|---|---|---|---|
| [Heltec WiFi LoRa 32 V3, V3.2, V3.4](boards/heltec-v3.md) | SX1262 | ✅ Confirmed | OLED | [heltec-v3.yaml](https://github.com/laberning/home_io_control/blob/main/config/examples/heltec-v3.yaml) | The most common board in user reports |
| [LilyGO T3-S3 V1.3 LR1121](boards/lilygo-t3-s3.md) | LR1121 | ✅ Confirmed | OLED | [t3s3-lr1121.yaml](https://github.com/laberning/home_io_control/blob/main/config/examples/t3s3-lr1121.yaml) | The hub can update the radio firmware |
| [Heltec WiFi LoRa 32 V4.3](boards/heltec-v4.md) | SX1262 with [front-end module](front-end-modules.md) | ✅ Confirmed | OLED | [heltec-v4-3.yaml](https://github.com/laberning/home_io_control/blob/main/config/examples/heltec-v4-3.yaml) | Amplifies both directions. Keep `tx_power: 1` |
| [Heltec Vision Master E290](boards/heltec-e-paper.md) | SX1262 | ✅ Confirmed | E-paper, 2.9 inch | [heltec-vision-master-e290.yaml](https://github.com/laberning/home_io_control/blob/main/config/examples/heltec-vision-master-e290.yaml) | Needs ESPHome 2026.11.0 or newer. Tested at close range |
| [Heltec Wireless Tracker V2](boards/heltec-wireless-tracker-v2.md) | SX1262 with [front-end module](front-end-modules.md) | ✅ Confirmed | Colour LCD | [heltec-wireless-tracker-v2.yaml](https://github.com/laberning/home_io_control/blob/main/config/examples/heltec-wireless-tracker-v2.yaml) | Keep `tx_power: 1`. Tested at close range |
| [Heltec RadioCore RCC6-62](boards/heltec-rcc6-62.md) | SX1262 | ✅ Confirmed | None | [heltec-rcc6-62.yaml](https://github.com/laberning/home_io_control/blob/main/config/examples/heltec-rcc6-62.yaml) | ESP32-C6, comes in a housing. Tested at close range |
| [Heltec WiFi LoRa 32 V2](boards/classic-sx1276.md) | SX1276 | ✅ Confirmed | OLED | [heltec-v2.yaml](https://github.com/laberning/home_io_control/blob/main/config/examples/heltec-v2.yaml) | An older board; Heltec recommends the V3 for new projects |
| [Heltec WiFi LoRa 32 V4.2](boards/heltec-v4.md) | SX1262 with [front-end module](front-end-modules.md) | 📣 Reported, 1W only | OLED | [heltec-v4-2.yaml](https://github.com/laberning/home_io_control/blob/main/config/examples/heltec-v4-2.yaml) | Prefer the V3 or V4.3 for two-way use |
| [LilyGO T3-S3 SX1262](boards/lilygo-t3-s3.md) | SX1262 | 📣 Reported | OLED or e-paper | [t3s3-sx1262.yaml](https://github.com/laberning/home_io_control/blob/main/config/examples/t3s3-sx1262.yaml) | The starter drives the OLED version |
| [LilyGO T3 V1.6.1](boards/classic-sx1276.md), also sold as TTGO LoRa32 V2.1 | SX1276 | 📣 Reported | OLED | None | The most reported SX1276 board |
| [LilyGO LoRa32 V1.3](boards/classic-sx1276.md) | SX1276 | 📣 Reported | OLED | None | An older board |
| [LilyGO T-Beam v1.2](boards/classic-sx1276.md) | SX1276 | 📣 Reported | OLED header | None | The power chip needs no configuration |
| [Heltec Wireless Stick Lite V3.1](boards/heltec-v3.md) | SX1262 | 📣 Reported | None | None | Same pins as the V3 |
| [Heltec Wireless Paper V1.2](boards/heltec-e-paper.md) | SX1262 | 📣 Reported, 1W only | E-paper | None | This project has no driver for its display |

## Plug-together kits

Two parts that fit on each other. Some come without pin headers, which you then solder on.

| Board | Radio | Status | Display | Starter config | Notes |
|---|---|---|---|---|---|
| [LilyGO T-ETH-Elite with LoRa shield](boards/lilygo-t-eth-elite.md) | SX1262 or SX1276 | 📣 Reported | None | None | Ethernet |
| [Seeed XIAO ESP32-S3 with Wio-SX1262](boards/seeed-xiao.md) | SX1262 | 📣 Reported | None | None | Needs `fem_pa_pin: 38` |
| [Seeed XIAO ESP32-C6 with Wio-SX1262](boards/seeed-xiao.md) | SX1262 | 📣 Reported | None | None | Needs `fem_pa_pin: 23` |

## Hand-wired and custom boards

An ESP32 board and a radio module joined by wires, or a board of the reporter's own design.

| Board | Radio | Status | Notes |
|---|---|---|---|
| [ESP32 DevKit with XL1276-P01](boards/hand-wired.md#esp32-devkit-with-an-xl1276-p01) | SX1276 | 📣 Reported | |
| [ESP32 DevKit with XL1262-P01](boards/hand-wired.md#esp32-devkit-with-an-xl1262-p01-llcc68) | LLCC68, driven as `sx1262` | 📣 Reported, 1W only | Needs a wider receive filter |
| [ESP32-S3-Zero with RFM95](boards/hand-wired.md#esp32-s3-zero-with-an-rfm95) | SX1276 | 📣 Reported | |
| [ESP32 FireBeetle with Wio-SX1262](boards/hand-wired.md#esp32-firebeetle-with-a-wio-sx1262) | SX1262 | 📣 Reported | Wire the `RF_SW` line |
| [Custom ESP32-S3 board with DX-LR30-900M22SP](boards/hand-wired.md#custom-esp32-s3-board-with-a-dx-lr30-900m22sp) | SX1262 | 📣 Reported | Follows a linked remote |

## Untested boards

| Board | Radio | `spi:` pins | `home_io_control:` pins | Notes |
|---|---|---|---|---|
| LilyGO T3-S3 SX1276 | SX1276 | `clk_pin: 5`, `mosi_pin: 6`, `miso_pin: 3` | `cs_pin: 7`, `rst_pin: 8`, `dio0_pin: 9` | The [T3-S3](boards/lilygo-t3-s3.md) with another radio chip |
| LilyGO T-Beam 1W SX1262 | SX1262 | `clk_pin: 13`, `mosi_pin: 11`, `miso_pin: 12` | `cs_pin: 15`, `rst_pin: 3`, `dio1_pin: 1`, `busy_pin: 38` | `fem: xy16p35`, `vfem_pin: 40`, `fem_pa_pin: 21`, from LilyGO's documentation. The TCXO control voltage is not confirmed: do not build from this row |

Any other ESP32 board with an SX1276, SX1262 or LR1121 can work: take the pins from its
documentation and set the matching `radio_type`. A clone of the Heltec V2 or V3 with the same
printed labels and pin map generally works with the pins of the original. Treat it as untested until it
has run.

If you run a board that is not listed, or one with a status you can improve,
[an issue](https://github.com/laberning/home_io_control/issues) with your pins and your device is welcome.

## Radio pin requirements

Which pins the `home_io_control:` block needs depends on the radio chip, not on the board:

| Radio | Required hub pins | Optional hub pins | Typical extra setting |
| --- | --- | --- | --- |
| SX1276 | `cs_pin`, `rst_pin`, `dio0_pin` | `dio4_pin` | `radio_type: sx1276` (or `sx1276_software`), `pa_pin: BOOST` |
| SX1262 | `cs_pin`, `rst_pin`, `dio1_pin`, `busy_pin` | `fem_en_pin`, `vfem_pin`, `fem_pa_pin`, `fem` | `radio_type: sx1262`, `tcxo_voltage: 1_8V` |
| LR1121 | `cs_pin`, `rst_pin`, `dio1_pin`, `busy_pin` | — | `radio_type: lr1121`, `tcxo_voltage: 3_0V` |

Always set `radio_type`. The hub does not detect the chip, so a mis-wired chip is never driven with
the wrong command set.

## Strapping pins

GPIO5 (`clk_pin` on the classic ESP32 boards) and GPIO3 (`miso_pin` on the T3-S3 boards) are
strapping pins. ESPHome warns about a strapping pin used as a plain GPIO unless that pin sets
`ignore_strapping_warning: true`, for example
`clk_pin: {number: 5, ignore_strapping_warning: true}`. The
[V2 starter](https://github.com/laberning/home_io_control/blob/main/config/examples/heltec-v2.yaml)
and the
[T3-S3 starter](https://github.com/laberning/home_io_control/blob/main/config/examples/t3s3-lr1121.yaml)
show the pattern. The Heltec V3's radio pins include no strapping pin.

On the RCC6-62, `rst_pin` is GPIO8, a strapping pin of the ESP32-C6:
`rst_pin: {number: 8, ignore_strapping_warning: true}`, as in the
[RCC6-62 starter](https://github.com/laberning/home_io_control/blob/main/config/examples/heltec-rcc6-62.yaml).

## Board pages

<!-- doxygen-subpages -->
- [Heltec WiFi LoRa 32 V3](boards/heltec-v3.md)
- [Heltec WiFi LoRa 32 V4](boards/heltec-v4.md)
- [Heltec e-paper boards](boards/heltec-e-paper.md)
- [Heltec Wireless Tracker V2](boards/heltec-wireless-tracker-v2.md)
- [Heltec RadioCore RCC6-62](boards/heltec-rcc6-62.md)
- [LilyGO T3-S3](boards/lilygo-t3-s3.md)
- [LilyGO T-ETH-Elite](boards/lilygo-t-eth-elite.md)
- [Heltec V2, LilyGO T3 and T-Beam with SX1276](boards/classic-sx1276.md)
- [Seeed XIAO with Wio-SX1262](boards/seeed-xiao.md)
- [Hand-wired and custom boards](boards/hand-wired.md)
<!-- /doxygen-subpages -->

## See also

- [Front-end modules](front-end-modules.md): the boards with an amplifier
- [Status display](status-display.md): what a display shows and how to change it
- [Configuration reference](configuration/index.md): every `home_io_control:` key
