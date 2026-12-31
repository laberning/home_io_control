# Hand-wired and custom boards
<!-- doxygen-label: board_hand_wired -->

An ESP32 board and a radio module joined by wires, or a board of your own design. Users report the
builds below. None has been tested in this project. The pins are the reporters' wiring: an ESP32 can
use others, as long as the config matches your wires. Some modules need a setting of their own, listed with the build. Begin with
[Another board](../getting-started.md#another-board) and put in your pins.

## Strengths and drawbacks

**Strengths**

- Any ESP32 board you already have can become a hub.
- You choose the module, the antenna and the case.

**Drawbacks**

- You wire or solder it yourself.
- A bad joint looks like a radio problem: frames can go out while replies never arrive.

## ESP32 DevKit with an XL1276-P01

| | |
|---|---|
| `spi:` | `clk_pin: 5`, `mosi_pin: 27`, `miso_pin: 19` |
| `home_io_control:` | `cs_pin: 18`, `rst_pin: 23`, `dio0_pin: 26` |
| Settings | `radio_type: sx1276` |

These are the pins of the [LilyGO T3 V1.6.1](classic-sx1276.md#lilygo-t3-v161). A 0.96 inch SSD1306 OLED
on SDA 21 / SCL 22 takes the display changes listed there.

📣 Reported with five mains Somfy RS100 IO roller shutters and an Atlantic Naia gas boiler, two-way
([pull request #337](https://github.com/laberning/home_io_control/pull/337)).

## ESP32 DevKit with an XL1262-P01 (LLCC68)

| | |
|---|---|
| `spi:` | `clk_pin: 18`, `mosi_pin: 23`, `miso_pin: 19` |
| `home_io_control:` | `cs_pin: 26`, `rst_pin: 25`, `dio1_pin: 32`, `busy_pin: 27` |
| Settings | `radio_type: sx1262`, `tcxo_voltage: none`, `sx1262_rx_bandwidth: 156.2` |

The LLCC68 is a reduced SX1262 that keeps the GFSK modem this project uses, and the module has a plain
crystal. Widen the receive filter to 156.2 kHz with
[`sx1262_rx_bandwidth`](../configuration/tuning.md#sx1262_rx_bandwidth): without it, the module heard no
remote. Keep DIO1 off GPIO12, a strapping pin. DIO1 needs a sound joint: with it broken, frames still go
out but each copy runs into the TX timeout, see
[The log shows a TX timeout](../troubleshooting.md#the-log-shows-a-tx-timeout).

📣 Reported over 1W: the key of a VELUX KLI 310 remote recovered, and a VELUX roller shutter enrolled and
driven (issue #177).

## ESP32-S3-Zero with an RFM95

| | |
|---|---|
| `spi:` | `clk_pin: 6`, `mosi_pin: 7`, `miso_pin: 8` |
| `home_io_control:` | `cs_pin: 9`, `rst_pin: 10`, `dio0_pin: 11` |
| Settings | `radio_type: sx1276`, the default `pa_pin: BOOST`, run at 10 dBm |

📣 Reported with five VELUX roof windows polled, one of them moved ([issue #242](https://github.com/laberning/home_io_control/issues/242)).

## ESP32 FireBeetle with a Wio-SX1262

| | |
|---|---|
| `spi:` | `clk_pin: 18`, `mosi_pin: 23`, `miso_pin: 19` |
| `home_io_control:` | `cs_pin: 26`, `rst_pin: 13`, `dio1_pin: 17`, `busy_pin: 27` |
| Settings | `radio_type: sx1262`, `tcxo_voltage: 1_8V`, `fem: none`, `fem_pa_pin:` on the GPIO wired to `RF_SW` |

Wire the module's `RF_SW` line to a free GPIO and set that GPIO as `fem_pa_pin`: the hub then holds it
high. A floating or low `RF_SW` can cost about 28 dB in receive, see
[The receive-enable line](seeed-xiao.md#the-receive-enable-line). Wiring it straight to 3.3 V is not
measured.

📣 Reported with a VELUX DSL MK06 solar blackout blind, over 1W and two-way ([issue #279](https://github.com/laberning/home_io_control/issues/279)).

## Custom ESP32-S3 board with a DX-LR30-900M22SP

| | |
|---|---|
| `spi:` | `clk_pin: 12`, `mosi_pin: 11`, `miso_pin: 13` |
| `home_io_control:` | `cs_pin: 10`, `rst_pin: 15`, `dio1_pin: 14`, `busy_pin: 9` |
| Settings | `radio_type: sx1262`, `tcxo_voltage: none` |

📣 Reported with a Somfy Izymo on/off receiver, following a linked Somfy io remote
([issue #57](https://github.com/laberning/home_io_control/issues/57)).

## See also

- [Supported boards](../supported-boards.md): all boards side by side
