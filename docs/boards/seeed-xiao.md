# Seeed XIAO with Wio-SX1262
<!-- doxygen-label: board_seeed_xiao -->

A thumb-sized ESP32 board that plugs onto Seeed's Wio-SX1262 radio board. Users report it with the
**XIAO ESP32-S3** and the **XIAO ESP32-C6**. It has not been tested in this project.

## At a glance

| | |
|---|---|
| Price | About US$10 for the ESP32-S3 kit. For the ESP32-C6, about US$5 for the Wio-SX1262 plus the XIAO |
| Radio | SX1262 |
| Display | None |
| Case | Seeed sells the ESP32-S3 kit with a 3D-printed case of 22 x 23 x 57 mm |
| 868 MHz antenna | IPEX (U.FL) connector; the ESP32-S3 kit includes a small antenna |
| Wi-Fi antenna | ESP32-S3: snap-on (IPEX) antenna in the package. ESP32-C6: built in, with a snap-on connector for an external one |
| Power | USB-C, or a battery on solder pads, with charging |
| Flash | ESP32-S3: 8 MB. ESP32-C6: 4 MB |

## Strengths and drawbacks

**Strengths**

- The smallest bare board: a XIAO measures 21 x 17.8 mm, and the ESP32-S3 kit is available with a case.
- The ESP32-S3 kit is the cheapest complete hub here.
- Several owners run solar VELUX products two-way with it.
- Both take an external Wi-Fi antenna without soldering, which helps where the Wi-Fi is weak.

**Drawbacks**

- Seeed calls the small 868 MHz antenna in the kit good for testing only, so plan for a better one.
- The XIAO ESP32-C6 comes without pin headers: you solder them on.
- No battery socket: a battery is soldered to pads.

## Pins

There is no starter config for these kits: begin with
[Another board](../getting-started.md#another-board) and put in the pins below.

The two kits have different pins, because the ESP32-S3 kit joins the boards with a small connector and
the ESP32-C6 sits on the header pins.

| | XIAO ESP32-S3 | XIAO ESP32-C6 |
|---|---|---|
| `esp32:` | `variant: esp32s3` | `variant: esp32c6` |
| `spi:` | `clk_pin: 7`, `mosi_pin: 9`, `miso_pin: 8` | `clk_pin: 19`, `mosi_pin: 18`, `miso_pin: 20` |
| `home_io_control:` | `cs_pin: 41`, `rst_pin: 42`, `dio1_pin: 39`, `busy_pin: 40` | `cs_pin: 22`, `rst_pin: 2`, `dio1_pin: 1`, `busy_pin: 21` |
| Settings | `radio_type: sx1262`, `tcxo_voltage: 1_8V`, `fem: none`, `fem_pa_pin: 38` | `radio_type: sx1262`, `tcxo_voltage: 1_8V`, `fem: none`, `fem_pa_pin: 23` |

## The receive-enable line

The Wio-SX1262 has a line called `RF_SW` that must be high to receive well. It is on GPIO38 of the
ESP32-S3 kit and on GPIO23 (D5) of the ESP32-C6. With `fem: none` and that pin as `fem_pa_pin`, the hub
drives it high at start-up and leaves it there. Do not leave the setting out: the board then receives much weaker, and no message tells you.

On the ESP32-S3 kit, the received signal read about 28 dB weaker with `RF_SW` low; transmit power was
the same either way (issue #275). The RSSI this board reports is probably stronger than the signal at
the antenna, because `RF_SW` appears to switch an amplifier in the receive path.

## An external Wi-Fi antenna on the ESP32-C6

The XIAO ESP32-C6 uses its built-in antenna until two pins say otherwise: GPIO3 low turns the antenna
switch on, and GPIO14 high selects the connector. Set both with a `gpio` output or switch in your YAML when
you plug an antenna in. This follows Seeed's documentation and has not been tried in this project.

## Keep the antenna out of a metal case

One owner's farthest shutter stopped answering with the board in a closed metal enclosure, and answered
again with the antenna outside (issue #336).

## Evidence

- XIAO ESP32-S3: a VELUX SSS solar awning on the Sense version, over 1W and two-way (issues #74, #275); five VELUX SSL solar
  shutters of two owners, two-way (issue #336).
- XIAO ESP32-C6: three VELUX solar roof windows and three solar interior blinds, two-way (issue #335).

## See also

- [Supported boards](../supported-boards.md): all boards side by side
