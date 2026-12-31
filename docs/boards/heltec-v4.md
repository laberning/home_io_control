# Heltec WiFi LoRa 32 V4
<!-- doxygen-label: board_heltec_v4 -->

The Heltec V3 with a [front-end module](../front-end-modules.md) that amplifies what the radio
receives and what it sends. There are two versions with different modules. The **V4.3** is confirmed
in this project. The **V4.2** is reported by one user for one-way use only.

## At a glance

| | |
|---|---|
| Price | About US$20 to 25 |
| Radio | SX1262 with a front-end module. Keep `tx_power: 1` |
| Display | OLED; Heltec also sells it without |
| Case | A plastic cover over the display; no full case included |
| 868 MHz antenna | V4.3: small snap-on antenna included (IPEX, also called U.FL) |
| Wi-Fi antenna | V4.3: built in, with a snap-on connector (IPEX) for an external one. With the OLED, a tiny resistor has to be moved first; without it, the connector works as delivered |
| Power | USB-C, a battery or a solar panel, each on an SH1.25 socket |
| Flash | 16 MB |

## Strengths and drawbacks

**Strengths**

- The amplifier also works for receiving, so the board may hear a device that is far away or behind a wall. How
  much range it adds is not measured.
- Costs about as much as the V3.
- If you can solder, the board can use an external Wi-Fi antenna, which helps where the Wi-Fi is weak.

**Drawbacks**

- No full case from Heltec, only a cover over the display.
- A larger, screw-on antenna needs an adapter cable (IPEX to SMA) that is not in the box.

## What to order

Order the option for 863~870MHz. For a two-way setup, take the V4.3 or the
[V3](heltec-v3.md): two-way use of the V4.2 is not reported.

## Which version do you have?

Read the version printed on the board before you pick a config. The modules of the V4.2 and V4.3 are
different parts, wired the other way round, so a result on one does not carry over to the other. A wrong pick
gives no error, only missing replies.

## Transmit power

Keep `tx_power: 1`, as the starter configs set it. The amplifier comes on top of that value, so a higher one
can exceed the legal limit for 868 MHz. [Front-end modules](../front-end-modules.md) has the details.

## Heltec V4.3

✅ Confirmed. The config also covers the `heltec_v4_r8` variant. Start from
[its starter config](https://github.com/laberning/home_io_control/blob/main/config/examples/heltec-v4-3.yaml). Its pin block:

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

[Heltec's product page](https://heltec.org/project/wifi-lora-32-v4-r2) shows which resistor to move for an
external Wi-Fi antenna, under "2.4G Antenna".

## Heltec V4.2

📣 Reported over 1W with a VELUX FSC solar pleated blind (issue #74). Start from
[its starter config](https://github.com/laberning/home_io_control/blob/main/config/examples/heltec-v4-2.yaml). Its pin block:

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

## See also

- [Supported boards](../supported-boards.md): all boards side by side
- [Front-end modules](../front-end-modules.md): transmit power and signal strength on this board
