# Front-end modules
<!-- doxygen-label: front_end_modules -->

Some boards put a front-end module (FEM) between the SX1262 and the antenna: a power amplifier for
sending and a low-noise amplifier for receiving. It changes what `tx_power` means, and it needs pins
of its own. These boards have one: the [Heltec V4.2 and V4.3](boards/heltec-v4.md), the
[Heltec Wireless Tracker V2](boards/heltec-wireless-tracker-v2.md) and the LilyGO T-Beam 1W.

## Setting up a board with a front-end module

1. **Check the version printed on the board before you pick a config.** The two Heltec V4
   revisions differ only there, and a V4.3 looks much like a V3. A wrong pick gives no error: a
   V4.3.1 flashed with the V3 pin block boots normally, but its front-end module is never
   switched, so it sends and listens through an unpowered amplifier. Replies go missing and
   listen-before-talk reads the channel as busy (issue #196).
2. **Use the board's starter as it is**: the
   [V4.2 starter](https://github.com/laberning/home_io_control/blob/main/config/examples/heltec-v4-2.yaml),
   the
   [V4.3 starter](https://github.com/laberning/home_io_control/blob/main/config/examples/heltec-v4-3.yaml)
   or the
   [Wireless Tracker V2 starter](https://github.com/laberning/home_io_control/blob/main/config/examples/heltec-wireless-tracker-v2.yaml).
3. **Keep `tx_power: 1`.** The amplifier turns `tx_power` into much more power at the antenna than
   a bare SX1262 produces. Raising it without a spectrum analyser risks exceeding your region's
   868 MHz limit.

## What to set for each module

`fem:` selects how the driver switches the module. It never supplies a pin number, so set every
pin the module needs
([ADR 0035](adr/0035-fem-support-is-a-behaviour-profile-boards-always-supply-pins.md)).

| Board | Module | `fem:` | Pins to set |
|---|---|---|---|
| Heltec WiFi LoRa 32 V4.2 | GC1109 | `gc1109` | `vfem_pin`, `fem_en_pin`, `fem_pa_pin` |
| Heltec WiFi LoRa 32 V4.3, and the `heltec_v4_r8` variant | KCT8103L | `kct8103l` | `vfem_pin`, `fem_en_pin`, `fem_pa_pin` |
| Heltec Wireless Tracker V2 | KCT8103L | `kct8103l` | `vfem_pin`, `fem_en_pin`, `fem_pa_pin` |
| LilyGO T-Beam 1W SX1262, 868 MHz variant | XY16P35 | `xy16p35` | `vfem_pin`, `fem_pa_pin` |

The T-Beam 1W has no board package yet: the module's TCXO control voltage is not confirmed.

## Transmit power

| Module | Gain over `tx_power` | Highest `tx_power` before the build warns |
|---|---|---|
| GC1109 | roughly +11 dB | `3` |
| KCT8103L | roughly +13 dB | `1` |
| XY16P35 | roughly +14 dB | `0` |

The GC1109 and KCT8103L figures hold at low drive and are uncertain by several dB without a
measurement. The XY16P35 figure comes from LilyGO's own measurements. The build warns once
`tx_power` would put the estimate over +14 dBm. The driver logs its estimate and the uncertainty at
boot and repeats it in the config dump that `esphome logs` requests on connect.

## Received signal strength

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

## See also

- [Supported boards](supported-boards.md): every board, with and without a module
- [Radio tuning](configuration/tuning.md): the radio settings you can change
