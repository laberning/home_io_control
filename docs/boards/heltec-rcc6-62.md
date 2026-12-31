# Heltec RadioCore RCC6-62
<!-- doxygen-label: board_heltec_rcc6_62 -->

A small ESP32-C6 board with an SX1262 radio in a plastic housing. It is confirmed in this project at
close range with a Somfy Izymo dimmer and a Somfy Sunea IO awning, two-way. Pairing from the board and
its range are not measured here.

## At a glance

| | |
|---|---|
| Price | About US$15 |
| Radio | SX1262 |
| Display | None; a small light shines through the case |
| Case | Included: an ABS housing of 40 x 24 x 13 mm |
| 868 MHz antenna | Small snap-on antenna (IPEX 4) and an SMA cable for a screw-on antenna included |
| Power | USB-C. A battery needs the Li-ion Battery Expansion Board of the accessory kit |
| Flash | 16 MB |

## Strengths and drawbacks

**Strengths**

- Tiny and already boxed, so it is easy to place almost anywhere.
- One of the cheapest boards here, with the case included.
- Ready out of the box, with no soldering and no assembly: plug in the antenna and a USB-C cable.
- An SMA cable is in the box, so you can screw on a larger antenna without buying an adapter.

**Drawbacks**

- Easy to order the wrong one: the plain RCC6 has nearly the same name and no radio.
- No battery socket on the board itself: running it from a battery takes the version with the accessory kit.

## What to order

Order the **RCC6-62** with the option for 863~870MHz. The basic version is
enough: the antenna and the SMA cable are in the box. The version with the accessory kit adds the Li-ion
Battery Expansion Board, which you need only to run the hub from a battery.

## Configuration

Start from [its starter config](https://github.com/laberning/home_io_control/blob/main/config/examples/heltec-rcc6-62.yaml), which sets `variant: esp32c6`. Its pin block:

<!-- board-pinout: heltec-rcc6-62 -->
```yaml
spi:
  clk_pin: 21
  mosi_pin: 22
  miso_pin: 20

home_io_control:
  cs_pin: 23
  rst_pin:
    number: 8
    ignore_strapping_warning: true
  dio1_pin: 19
  busy_pin: 10
  radio_type: sx1262
  tcxo_voltage: 1_8V
```

GPIO8 is a strapping pin of the ESP32-C6, which is why `rst_pin` carries the extra line. GPIO7 and
GPIO11 lead to the radio module too, but their role is not documented, so the starter leaves them
alone.

## See also

- [Supported boards](../supported-boards.md): all boards side by side
