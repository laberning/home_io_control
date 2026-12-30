# Hardware for 868 MHz
<!-- doxygen-label: hardware -->

Which board to buy, what each board needs in YAML, and the pins the component expects. This page is
for IO-Homecontrol devices on 868 MHz: everything sold in Europe. VELUX products sold outside
Europe use 2.4 GHz, and no board on this page reaches them: see
[Hardware for 2.4 GHz](hardware-2-4-ghz.md).

## What you need

- **An ESP32 board with an SX1276, SX1262 or LR1121 radio** for 868 MHz.
- **An 868 MHz antenna** on the board's antenna connector.
- **A USB cable** to flash and power the board.

Other radio chips do not work. There is no driver for the CC1101 (issue #177), and the SX1268 does
not cover 868 MHz.

## Recommended boards

Most of this project's development and testing happens on these two boards, and both work well.

| | Heltec WiFi LoRa 32 V3 | LilyGO T3-S3 V1.3 LR1121 |
|---|---|---|
| Radio | SX1262 | LR1121 |
| Radio firmware | Fixed at the factory | The hub can update it: see [LR1121 firmware update](lr1121-firmware.md) |
| Other users | The most common board in user reports | Fewer reports |
| 868 MHz antenna connector | IPEX (U.FL) | SMA |
| Battery | SH1.25 socket, with charging | PH2.0 socket, with charging, and a solar input |
| Flash | 8 MB | 4 MB, plus 2 MB of PSRAM |
| Extras | None | microSD card slot and a QWIIC socket |
| Case | Heltec sells a plastic shell as an order option | None from LilyGO; users publish models for 3D printing |

Both have a USB-C port and a 128x64 OLED that the starter config drives: see
[Status display](status-display.md).

- **Choose the Heltec V3** for the board most other users have: a problem you meet has probably
  been met before, and cases for it are easy to find.
- **Choose the T3-S3 V1.3 LR1121** for a radio that can receive fixes: the hub can update the
  LR1121's own firmware.

Both cost roughly 20 to 30 euros or US dollars. Availability and shipping differ by region, so
check which of the two is easier to get where you live.

If you already own a different board from the tables below, use it. One exception: for an Atlantic,
Sauter or Thermor device, read the next section first.

### Pauses between characters

For Atlantic, Sauter and Thermor devices, choose a board with an SX1262 or LR1121. At least one of
these devices pauses for a moment between two characters of a frame. The SX1276 loses every such
frame and the hub's log shows nothing, so the device looks silent. The SX1262 and LR1121 drivers
skip the pauses.

A bench test sent frames with pauses of one and two bit times to two boards: an SX1276 received 0 of
150, an SX1262 received 144 of 150. Of 63 frames without a pause, they received 40 and 60.

Several devices of these brands work on an SX1276, among them the
[Atlantic Calypso](devices/atlantic-calypso.md) water heater and the
[Thermor EMOTION 3 H](devices/thermor-emotion-3h.md) radiator. If yours works on the board you
have, keep it. The pauses are measured on one product, the Atlantic
[pilot-wire interface](devices/thermor-pilot-wire-interface.md) (reference 602 251); which others
pause is not known.

An SX1276 board can also read these frames with `radio_type: sx1276_software`, a driver that frames
in software like the SX1262 and LR1121 drivers
([ADR 0170](adr/0170-the-sx1276-has-a-second-driver-that-frames-in-software.md)). It is new. Try it
when a device stays silent on your SX1276 and you cannot change the board. On a LilyGO T3 V1.6.1, a
Sauter Pagosa water heater answered 221 of 240 requests with it, against 0 of 161 with
`radio_type: sx1276`, and a pilot-wire interface sent its closing reply to 25 of 25 orders, against
3 of 30 ([issue #310](https://github.com/laberning/home_io_control/issues/310)). A second owner
counted 23 of 23 orders confirmed by a pilot-wire interface on the same kind of board
([issue #228](https://github.com/laberning/home_io_control/issues/228)). It hears devices at
the edge of range less often: on a Heltec V2 a device at -94 dBm answered 62 % of scan attempts,
against 71 % with `radio_type: sx1276`. `radio_type: sx1276` stays the default choice for everything
that works today.

### Heltec WiFi LoRa 32 V3

The board is sold as V3, V3.2 and V3.4, and each works. Order the 863–870 MHz option.

Start from
[its starter config](https://github.com/laberning/home_io_control/blob/main/config/examples/heltec-v3.yaml),
as [Getting started](getting-started.md#start-from-a-starter-config) describes. Its pin block:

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

### LilyGO T3-S3 V1.3 LR1121

LilyGO sells the T3-S3 with several radios. Order the "T3 S3 V1.3" with the LR1121 radio for
868 MHz: that is the board this project runs. The earlier "T3 S3 LR1121" has the same radio and
the same pins, so it should work too. The T3-S3 with the SX1262 radio is listed under
[Boards reported by users](#boards-reported-by-users).

Updating the radio's firmware is optional. Release `1.5` is a security release and needs a newer
bootloader than most boards ship with:
[LR1121 firmware update](lr1121-firmware.md) describes both updates.

Start from
[its starter config](https://github.com/laberning/home_io_control/blob/main/config/examples/t3s3-lr1121.yaml).
Its pin block:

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

`dio1_pin` carries the LR1121's DIO9 interrupt line.

### The Heltec V4.3, for a device that is far away

The **Heltec WiFi LoRa 32 V4.3** has a front-end module that amplifies what the radio receives and
what it sends. It may help with a device that is far away or behind a wall; how much range it adds
is not measured. Start from
[its starter config](https://github.com/laberning/home_io_control/blob/main/config/examples/heltec-v4-3.yaml).

The module makes `tx_power` on a V4.3 mean something different from `tx_power` on every other
board. Read [Front-end module (FEM) support](#front-end-module-fem-support) before you choose it.

### More range

A device answers with at most 25 mW, so a louder hub does not reach further: the hub must also
hear the reply. A better antenna is the more promising route, because it helps in both
directions (issue #110). On one board about 30 % of the status
reads of a screen motor lost the device's last reply; after a change to an 868 MHz dipole whip
antenna it ran two weeks without a loss (issue #245).

Some boards are also sold in a "PA" version. A power amplifier (PA) raises the transmit power
above what the radio chip delivers alone. IO-Homecontrol does not need it, for the reason above,
so the version without is the one to get.

## All supported boards

Every row gives the pins for ESPHome's `spi:` bus and for the `home_io_control:` block. The tables
are grouped by how much is known about each board.

### Boards tested in this project

These boards have run against real IO-Homecontrol devices here.

| Board | Radio | `spi:` pins | `home_io_control:` pins | Settings and starter config |
|-------|-------|-------------|-------------------------|-----------------------------|
| Heltec WiFi LoRa32 v2 | SX1276 | `clk_pin: 5`, `mosi_pin: 27`, `miso_pin: 19` | `cs_pin: 18`, `rst_pin: 14`, `dio0_pin: 26` | Starter: [heltec-v2.yaml](https://github.com/laberning/home_io_control/blob/main/config/examples/heltec-v2.yaml) |
| Heltec WiFi LoRa 32 V3 / V3.2 / V3.4 | SX1262 | `clk_pin: 9`, `mosi_pin: 10`, `miso_pin: 11` | `cs_pin: 8`, `rst_pin: 12`, `dio1_pin: 14`, `busy_pin: 13` | `tcxo_voltage: 1_8V`. Starter: [heltec-v3.yaml](https://github.com/laberning/home_io_control/blob/main/config/examples/heltec-v3.yaml) |
| Heltec WiFi LoRa32 V4.3 | SX1262 | `clk_pin: 9`, `mosi_pin: 10`, `miso_pin: 11` | `cs_pin: 8`, `rst_pin: 12`, `dio1_pin: 14`, `busy_pin: 13` | `tcxo_voltage: 1_8V`, `fem: kct8103l` and the FEM pins; also covers the `heltec_v4_r8` variant. Starter: [heltec-v4-3.yaml](https://github.com/laberning/home_io_control/blob/main/config/examples/heltec-v4-3.yaml) |
| LilyGO T3-S3 V1.3 LR1121 | LR1121 | `clk_pin: 5`, `mosi_pin: 6`, `miso_pin: 3` | `cs_pin: 7`, `rst_pin: 8`, `dio1_pin: 36`, `busy_pin: 34` | `tcxo_voltage: 3_0V`; `dio1_pin` carries the LR1121's DIO9 interrupt line. The same silkscreen and form factor as the other T3-S3 boards, with a different radio chip. Starter: [t3s3-lr1121.yaml](https://github.com/laberning/home_io_control/blob/main/config/examples/t3s3-lr1121.yaml) |

### Boards reported by users

Someone running the board says it works. It has not been tested here. "1W only" means the reporter
drives the device one-way; two-way use of that board is not reported.

| Board | Radio | `spi:` pins | `home_io_control:` pins | Settings | Report |
|-------|-------|-------------|-------------------------|----------|--------|
| Heltec WiFi LoRa32 V4.2 | SX1262 | `clk_pin: 9`, `mosi_pin: 10`, `miso_pin: 11` | `cs_pin: 8`, `rst_pin: 12`, `dio1_pin: 14`, `busy_pin: 13` | `tcxo_voltage: 1_8V`, `fem: gc1109` and the FEM pins. Starter: [heltec-v4-2.yaml](https://github.com/laberning/home_io_control/blob/main/config/examples/heltec-v4-2.yaml) | 1W only: a VELUX FSC solar pleated blind (issue #74) |
| Heltec Wireless Stick Lite V3.1 | SX1262 | `clk_pin: 9`, `mosi_pin: 10`, `miso_pin: 11` | `cs_pin: 8`, `rst_pin: 12`, `dio1_pin: 14`, `busy_pin: 13` | `tcxo_voltage: 1_8V`. Same pins as the V3 | Two Somfy J406io exterior venetian blinds, two-way (issue #161) |
| Heemol LoRa V3 (a Heltec V3 clone, ESP32-S3) | SX1262 | `clk_pin: 9`, `mosi_pin: 10`, `miso_pin: 11` | `cs_pin: 8`, `rst_pin: 12`, `dio1_pin: 14`, `busy_pin: 13` | `tcxo_voltage: 1_8V`. Same pins as the Heltec V3 | Two Sauter Alutu towel dryers, two-way (issue #262); a Somfy RS100 IO roller shutter, two-way (issue #274). See the notes below |
| Heltec Wireless Paper V1.2 | SX1262 | Not reported | `cs_pin: 8`, `rst_pin: 12`, `dio1_pin: 14`, `busy_pin: 13` | `tcxo_voltage: 1_8V` | 1W only: two VELUX roof windows (issue #249) |
| LilyGO T-ETH-Elite (ESP32-S3) + LoRa shield SX1276 | SX1276 | `interface: spi2`, `clk_pin: 10`, `mosi_pin: 11`, `miso_pin: 9` | `cs_pin: 40`, `rst_pin: 46`, `dio0_pin: 8` | See the notes below | Key extraction from a VELUX KLF 200 (issue #195) |
| LilyGO T-ETH-Elite (ESP32-S3) + LoRa shield SX1262 | SX1262 | `interface: spi3`, `clk_pin: 10`, `mosi_pin: 11`, `miso_pin: 9` | `cs_pin: 40`, `rst_pin: 46`, `dio1_pin: 8`, `busy_pin: 16` | `tcxo_voltage: 1_8V`; no `fem:` and no RF-switch setting, since the radio's DIO2 drives the RF switch. See the notes below | Two Atlantic/Thermor pilot-wire interfaces, two-way ([pull request #302](https://github.com/laberning/home_io_control/pull/302)) |
| LilyGO T3-S3 SX1262 | SX1262 | `clk_pin: 5`, `mosi_pin: 6`, `miso_pin: 3` | `cs_pin: 7`, `rst_pin: 8`, `dio1_pin: 33`, `busy_pin: 34` | `tcxo_voltage: 1_8V`. Should have the same mapping on v1.2 and v1.3. Starter: [t3s3-sx1262.yaml](https://github.com/laberning/home_io_control/blob/main/config/examples/t3s3-sx1262.yaml) | Two VELUX solar screens, two-way, with their 1W remotes linked (issue #209); two Atlantic Calypso water heaters, two-way, with a key extracted from a Cozytouch bridge, on the e-paper version of the board with its display unused (issue #313) |
| LilyGO LoRa32 V1.3 SX1276 | SX1276 | `clk_pin: 5`, `mosi_pin: 27`, `miso_pin: 19` | `cs_pin: 18`, `rst_pin: 14`, `dio0_pin: 26` | | Three awnings and five shutters (issue #57) |
| LilyGO T3 V1.6.1 (TTGO LoRa32 V2.1) SX1276 | SX1276 | `clk_pin: 5`, `mosi_pin: 27`, `miso_pin: 19` | `cs_pin: 18`, `rst_pin: 23`, `dio0_pin: 26` | Same pins as the Heltec V2 except `rst_pin: 23` | Five users: VELUX SSL shutters (two users, one of them in issue #57), VELUX roof windows (issue #225), Thermor radiators (issue #228), a Somfy horizontal awning two-way with a Situo 1 io Pure II (issues #289, #291) |
| LilyGO T-Beam v1.2 SX1276 | SX1276 | `clk_pin: 5`, `mosi_pin: 27`, `miso_pin: 19` | `cs_pin: 18`, `rst_pin: 23`, `dio0_pin: 26` | Same pins as the T3 V1.6.1. See the notes below | Five mains Somfy RS100 IO roller shutters, two-way ([pull request #258](https://github.com/laberning/home_io_control/pull/258)) |
| ESP32 DevKit + XL1276-P01 module (hand-wired) | SX1276 | `clk_pin: 5`, `mosi_pin: 27`, `miso_pin: 19` (the reporter's wiring) | `cs_pin: 18`, `rst_pin: 23`, `dio0_pin: 26` | Same pins as the T3 V1.6.1. See the notes below | Five mains Somfy RS100 IO roller shutters and an Atlantic Naia gas boiler, two-way ([pull request #337](https://github.com/laberning/home_io_control/pull/337)) |
| ESP32 DevKit + XL1262-P01 module (LLCC68, hand-wired) | LLCC68, as `sx1262` | `clk_pin: 18`, `mosi_pin: 23`, `miso_pin: 19` (the reporter's wiring) | `cs_pin: 26`, `rst_pin: 25`, `dio1_pin: 32`, `busy_pin: 27` | `tcxo_voltage: none`, `sx1262_rx_bandwidth: 156.2`; see the notes below | 1W only: the key of a VELUX KLI 310 remote recovered, a VELUX roller shutter enrolled and driven (issue #177) |
| ESP32-S3-Zero + RFM95 module (hand-wired) | SX1276 | `clk_pin: 6`, `mosi_pin: 7`, `miso_pin: 8` (the reporter's wiring) | `cs_pin: 9`, `rst_pin: 10`, `dio0_pin: 11` | Default `pa_pin: BOOST`, run at 10 dBm | Five VELUX roof windows polled, one moved ([issue #242](https://github.com/laberning/home_io_control/issues/242)) |
| Seeed XIAO ESP32-S3 Sense + Wio-SX1262 (board-to-board kit) | SX1262 | `clk_pin: 7`, `mosi_pin: 9`, `miso_pin: 8` | `cs_pin: 41`, `rst_pin: 42`, `dio1_pin: 39`, `busy_pin: 40` | `tcxo_voltage: 1_8V`, `fem_pa_pin: 38` with `fem: none`. See the notes below | A VELUX SSS solar awning, over 1W and two-way (issues #74, #275); three VELUX SSL solar shutters, two-way, on the XIAO ESP32-S3 without the camera (issue #336) |
| Seeed XIAO ESP32-C6 + Wio-SX1262 for XIAO (on the header pins) | SX1262 | `clk_pin: 19`, `mosi_pin: 18`, `miso_pin: 20` | `cs_pin: 22`, `rst_pin: 2`, `dio1_pin: 1`, `busy_pin: 21` | `tcxo_voltage: 1_8V`, `fem_pa_pin: 23` with `fem: none`. See the notes below | Three VELUX solar roof windows and three solar interior blinds, two-way (issue #335) |
| ESP32 (FireBeetle) + Seeed Wio-SX1262 module (hand-wired) | SX1262 | `clk_pin: 18`, `mosi_pin: 23`, `miso_pin: 19` (the reporter's wiring) | `cs_pin: 26`, `rst_pin: 13`, `dio1_pin: 17`, `busy_pin: 27` | `tcxo_voltage: 1_8V`; `fem: none` with `fem_pa_pin:` on the GPIO wired to the module's `RF_SW` line, see the notes below | A VELUX DSL MK06 solar blackout blind over 1W and two-way ([issue #279](https://github.com/laberning/home_io_control/issues/279)) |
| Custom ESP32-S3 board + DX-LR30-900M22SP module | SX1262 | `clk_pin: 12`, `mosi_pin: 11`, `miso_pin: 13` (the reporter's board) | `cs_pin: 10`, `rst_pin: 15`, `dio1_pin: 14`, `busy_pin: 9` | `tcxo_voltage: none` | A Somfy Izymo on/off receiver, following a linked Somfy io remote ([issue #57](https://github.com/laberning/home_io_control/issues/57)) |

### Untested pin mappings

The pins come from vendor documentation and still need a run against a real IO-Homecontrol device.

| Board | Radio | `spi:` pins | `home_io_control:` pins | Notes |
|-------|-------|-------------|-------------------------|-------|
| LilyGO T3-S3 SX1276 | SX1276 | `clk_pin: 5`, `mosi_pin: 6`, `miso_pin: 3` | `cs_pin: 7`, `rst_pin: 8`, `dio0_pin: 9` | Same board as the T3-S3 V1.3 LR1121 with another radio chip |
| LilyGO T-Beam 1W SX1262 | SX1262 | `clk_pin: 13`, `mosi_pin: 11`, `miso_pin: 12` | `cs_pin: 15`, `rst_pin: 3`, `dio1_pin: 1`, `busy_pin: 38` | `fem: xy16p35`, `vfem_pin: 40` ("LDO EN"), `fem_pa_pin: 21` ("LoRa Ctrl"), per LilyGO's own T-Beam 1W SX1262 docs and schematic. The TCXO control voltage is not yet confirmed: do not build from this row until a board package ships |
| Any other ESP32 + SX1276/SX1262/LR1121 | Any | Board-specific | Board-specific | Use the chip pinout and set the matching `radio_type` |

A clone of the Heltec V2 or V3 with the same silkscreen and pin map generally works with the pins
of the matching row. Treat it as untested until confirmed. One Heltec V2 clone pairs an Atlantic
Adelis towel dryer, but an Atlantic Tatou radiator answered none of its requests and answered an
SX1262 board seconds later ([issue #199](https://github.com/laberning/home_io_control/issues/199)).

### Strapping pins

GPIO5 (`clk_pin` on the classic ESP32 boards above) and GPIO3 (`miso_pin` on the T3-S3 boards) are
strapping pins. ESPHome refuses a strapping pin as a plain GPIO unless that pin sets
`ignore_strapping_warning: true`, for example
`clk_pin: {number: 5, ignore_strapping_warning: true}`. The
[V2 starter](https://github.com/laberning/home_io_control/blob/main/config/examples/heltec-v2.yaml)
and the
[T3-S3 starter](https://github.com/laberning/home_io_control/blob/main/config/examples/t3s3-lr1121.yaml)
show the pattern. The Heltec V3's radio pins include no strapping pin.

## Notes on single boards

- **Heltec WiFi LoRa32 V4.2:** prefer the V3 or the V4.3 for a two-way setup. The V4.2's front-end
  module is a different part from the V4.3's, wired the other way round, so the V4.3 result does
  not carry over, and two-way use of the V4.2 is not reported.
- **Heemol LoRa V3:** switch the Vext supply (GPIO36, active low) on before the I2C bus starts, or
  the OLED stays dark. The reporter of issue #274 drives GPIO36 low in an `on_boot` lambda at
  priority 1100; a `gpio` output at priority 800 failed with I2C errors and a watchdog crash.
- **Heltec Wireless Paper V1.2:** an ESP32-S3 with an e-paper display. The display driver is the
  reporter's own and not part of this project.
- **LilyGO T-ETH-Elite:** give the radio's `spi:` block and the `ethernet:` block different
  `interface:` values, one `spi2` and the other `spi3`. The board's W5500 Ethernet chip and the
  radio each need their own SPI peripheral, and both ways round work
  ([issue #195](https://github.com/laberning/home_io_control/issues/195),
  [pull request #302](https://github.com/laberning/home_io_control/pull/302)). Drive GPIO12 high
  with a `gpio` output: it is the chip select of the SD card slot, which shares the radio's SPI
  bus. Set `ignore_strapping_warning: true` on `rst_pin`, because GPIO46 is a strapping pin. These
  hold for both LoRa shields.
- **LilyGO T3 V1.6.1:** change three things in the display section of the Heltec V2 starter: set
  `sda: 21` and `scl: 22`, delete the `power_supply:` block (its GPIO21 is the T3's SDA line), and
  delete `reset_pin: 16` from `display:`. The board boot-loops with the reset pin (issue #291).
- **LilyGO T-Beam v1.2:** the on-board power chip needs no configuration: the radio comes up with
  no `axp` block and no rail setting. The OLED header is I2C SDA 21 / SCL 22, as on the T3 V1.6.1.
- **ESP32 DevKit + XL1276-P01, hand-wired:** a 0.96 inch SSD1306 OLED on SDA 21 / SCL 22 takes the
  display changes listed for the T3 V1.6.1.
- **Seeed XIAO ESP32-S3 + Wio-SX1262:** set `fem: none` and `fem_pa_pin: 38`. GPIO38 is the
  module's receive-enable line, `RF_SW`, and with this setting the hub drives it high at start-up
  and leaves it there. With `RF_SW` low the received signal read about 28 dB weaker; transmit power
  was the same either way (issue #275). The RSSI this board reports is probably stronger than the
  signal at the antenna, because `RF_SW` appears to switch an amplifier in the receive path.
- **Seeed XIAO ESP32-C6 + Wio-SX1262:** set `variant: esp32c6` under `esp32:`, `fem: none` and
  `fem_pa_pin: 23`. GPIO23 (D5) is the module's `RF_SW` line, which the hub then holds high as on the
  ESP32-S3 kit. The pins differ from that kit because the module sits on the header pins (issue #335).
- **ESP32 (FireBeetle) + Wio-SX1262, hand-wired:** tie the module's `RF_SW` line high. The reporter
  wired it to a free GPIO and set that GPIO as `fem_pa_pin` with `fem: none`; the blind runs
  two-way this way (issue #279). A floating or low `RF_SW` can cost about 28 dB in receive
  (issue #275). Wiring `RF_SW` straight to 3.3 V is not measured.
- **XL1262-P01 module (LLCC68):** the LLCC68 is a reduced SX1262 that keeps the GFSK modem this
  project uses, and the module has a plain crystal. Set `radio_type: sx1262`, `tcxo_voltage: none`, and widen the
  receive filter to 156.2 kHz with
  [`sx1262_rx_bandwidth`](configuration/tuning.md#sx1262_rx_bandwidth); without the wider filter it
  heard no remote. Keep DIO1 off GPIO12, a strapping pin. A hand-wired DIO1 needs a sound joint:
  with it broken, frames still go out but each copy runs into the TX timeout, see
  [The log shows a TX timeout](troubleshooting.md#the-log-shows-a-tx-timeout) (issue #177).

## Radio pin requirements

Which pins the `home_io_control:` block needs depends on the radio chip, not on the board:

| Radio | Required hub pins | Optional hub pins | Typical extra setting |
| --- | --- | --- | --- |
| SX1276 | `cs_pin`, `rst_pin`, `dio0_pin` | `dio4_pin` | `radio_type: sx1276` (or `sx1276_software`), `pa_pin: BOOST` |
| SX1262 | `cs_pin`, `rst_pin`, `dio1_pin`, `busy_pin` | `fem_en_pin`, `vfem_pin`, `fem_pa_pin`, `fem` | `radio_type: sx1262`, `tcxo_voltage: 1_8V` |
| LR1121 | `cs_pin`, `rst_pin`, `dio1_pin`, `busy_pin` | — | `radio_type: lr1121`, `tcxo_voltage: 3_0V` |

Always set `radio_type`. The hub does not detect the chip, so a mis-wired chip is never driven with
the wrong command set. All three chips are confirmed on real devices.

## Front-end module (FEM) support

Some boards put a front-end module between the SX1262 and the antenna: a power amplifier for
sending and a low-noise amplifier for receiving. On such a board, do these things:

1. **Check the version printed on the board before you pick a config.** The two Heltec V4
   revisions differ only there, and a V4.3 looks much like a V3. A wrong pick gives no error: a
   V4.3.1 flashed with the V3 pin block boots normally, but its front-end module is never
   switched, so it sends and listens through an unpowered amplifier. Replies go missing and
   listen-before-talk reads the channel as busy (issue #196).
2. **Use the board's starter as it is**: the
   [V4.2 starter](https://github.com/laberning/home_io_control/blob/main/config/examples/heltec-v4-2.yaml)
   or the
   [V4.3 starter](https://github.com/laberning/home_io_control/blob/main/config/examples/heltec-v4-3.yaml).
3. **Keep `tx_power: 1`.** The amplifier turns `tx_power` into much more power at the antenna than
   a bare SX1262 produces. Raising it without a spectrum analyser risks exceeding your region's
   868 MHz limit.

### What to set for each module

`fem:` selects how the driver switches the module. It never supplies a pin number, so set every
pin the module needs
([ADR 0035](adr/0035-fem-support-is-a-behaviour-profile-boards-always-supply-pins.md)).

| Board | Module | `fem:` | Pins to set |
|---|---|---|---|
| Heltec WiFi LoRa 32 V4.2 | GC1109 | `gc1109` | `vfem_pin`, `fem_en_pin`, `fem_pa_pin` |
| Heltec WiFi LoRa 32 V4.3, and the `heltec_v4_r8` variant | KCT8103L | `kct8103l` | `vfem_pin`, `fem_en_pin`, `fem_pa_pin` |
| LilyGO T-Beam 1W SX1262, 868 MHz variant | XY16P35 | `xy16p35` | `vfem_pin`, `fem_pa_pin` |

The T-Beam 1W has no board package yet: the module's TCXO control voltage is not confirmed.

### Transmit power

| Module | Gain over `tx_power` | Highest `tx_power` before the build warns |
|---|---|---|
| GC1109 | roughly +11 dB | `3` |
| KCT8103L | roughly +13 dB | `1` |
| XY16P35 | roughly +14 dB | `0` |

The GC1109 and KCT8103L figures hold at low drive and are uncertain by several dB without a
measurement. The XY16P35 figure comes from LilyGO's own measurements. The build warns once
`tx_power` would put the estimate over +14 dBm. The driver logs its estimate and the uncertainty at
boot and repeats it in the config dump that `esphome logs` requests on connect.

### Received signal strength

Each module's low-noise amplifier raises every RSSI reading the radio takes. The driver subtracts
the amplifier's gain, so RSSI, the [Link Health](diagnostic-entities.md#link-health) sensor and the
listen-before-talk check read at the antenna, on the same scale as a board without a module.

| Module | Gain subtracted | Source |
|---|---|---|
| KCT8103L | 25 dB | Measured against a bare SX1262 board, about ±4 dB |
| GC1109 | 15 dB | Quoted by Heltec, not measured here |
| XY16P35 | 0 dB | Not published |

On an XY16P35 board RSSI therefore still includes the amplifier's gain, and idle-channel readings
can look busier than they are. The config dump lists the gain and where it comes from.

### Pin blocks

<!-- board-pinout: heltec-v4-2 -->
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
  fem: gc1109
  vfem_pin: 7
  fem_en_pin: 2
  fem_pa_pin:
    number: 46
    ignore_strapping_warning: true
  tx_power: 1
```

<!-- board-pinout: heltec-v4-3 -->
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
  fem: kct8103l
  vfem_pin: 7
  fem_en_pin: 2
  fem_pa_pin: 5
  tx_power: 1
```

## See also

- [Getting started](getting-started.md): flashing the board you picked
- [Status display](status-display.md): what the board's OLED shows and how to change it
- [Hardware for 2.4 GHz](hardware-2-4-ghz.md): the boards for VELUX products sold outside Europe
- [Configuration reference](configuration/index.md): every `home_io_control:` key, including the
  pin names above
