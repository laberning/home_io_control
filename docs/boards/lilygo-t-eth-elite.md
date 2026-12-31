# LilyGO T-ETH-Elite
<!-- doxygen-label: board_lilygo_t_eth_elite -->

An ESP32-S3 board with Ethernet that takes a LoRa shield. Users report it with two shields, the
**SX1262** and the **SX1276**. It has not been tested in this project.

## At a glance

| | |
|---|---|
| Price | About US$40 with the SX1262 shield |
| Radio | On the shield: SX1262 or SX1276 |
| Display | None |
| Case | None listed by LilyGO |
| Power | USB-C or power over Ethernet (IEEE 802.3af) |
| Network | Ethernet and Wi-Fi |
| Flash | 16 MB |

## Strengths and drawbacks

**Strengths**

- With Ethernet, the hub does not depend on your Wi-Fi.
- One cable can carry network and power. LilyGO states it; no user of this project has reported on it.

**Drawbacks**

- With its shield, the most expensive choice here.
- No case from LilyGO: you print or build one.

## What to order

Order the board and a LoRa shield for 868 MHz with the SX1262 or the SX1276. Each shield has its own pins.

## Pins

There is no starter config for this board: begin with
[Another board](../getting-started.md#another-board) and put in the pins below.

| | SX1262 shield | SX1276 shield |
|---|---|---|
| `spi:` | `interface: spi3`, `clk_pin: 10`, `mosi_pin: 11`, `miso_pin: 9` | `interface: spi2`, `clk_pin: 10`, `mosi_pin: 11`, `miso_pin: 9` |
| `home_io_control:` | `cs_pin: 40`, `rst_pin: 46`, `dio1_pin: 8`, `busy_pin: 16` | `cs_pin: 40`, `rst_pin: 46`, `dio0_pin: 8` |
| Settings | `radio_type: sx1262`, `tcxo_voltage: 1_8V` | `radio_type: sx1276` |

The SX1262 shield needs no `fem:` and no RF-switch setting, since the radio's DIO2 drives the RF switch.

## Settings for both shields

- **Two SPI interfaces.** Give the radio's `spi:` block and the `ethernet:` block different
  `interface:` values, one `spi2` and the other `spi3`. The board's W5500 Ethernet chip and the radio
  each need their own SPI peripheral, and both ways round work.
- **GPIO12 high.** Drive it high with a `gpio` output. It is the chip select of the SD card slot,
  which shares the radio's SPI bus.
- **Strapping pin.** Set `ignore_strapping_warning: true` on `rst_pin`, because GPIO46 is a strapping
  pin.

## Evidence

- SX1262 shield: two Atlantic/Thermor pilot-wire interfaces, two-way ([pull request #302](https://github.com/laberning/home_io_control/pull/302)).
- SX1276 shield: key extraction from a VELUX KLF 200 ([issue #195](https://github.com/laberning/home_io_control/issues/195)).

## See also

- [Supported boards](../supported-boards.md): all boards side by side
