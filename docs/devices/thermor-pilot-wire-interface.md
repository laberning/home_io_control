# Thermor Interface Cozytouch for pilot-wire heaters
<!-- doxygen-label: dev_thermor_pilot_wire_interface -->

A small mains-powered IO-Homecontrol module (Thermor reference 450 251) that sits in front of an
electric heater with a pilot wire and passes the Cozytouch's orders on to it. The hub sets the
heater's level through it: comfort, the two reduced comfort levels, eco, frost protection and off.
One interface is reported on a LilyGO T3 V1.6.1 (SX1276, with
[`radio_type: sx1276_software`](../hardware.md#pauses-between-characters)) in
[issue #228](https://github.com/laberning/home_io_control/issues/228), and two Atlantic interfaces
(reference 602 251) are confirmed on a LilyGO T-ETH-Elite (SX1262) in
[pull request #302](https://github.com/laberning/home_io_control/pull/302); see
[Heating and climate](../configuration/climate.md) for the options.

Two things set this interface apart from the other heaters: it cannot be paired on its own, and it
reports no level back.

## What works

| Capability | Status |
|---|---|
| Discover & Pair on the interface itself | ❌ Does not work: a key push draws a challenge and no key confirmation, and a key pull is refused with code `0x08` |
| Control with the key of its Cozytouch installation | ✅ Confirmed |
| Comfort, Comfort -1, Comfort -2, Eco, frost protection and Off | ✅ Confirmed: the heater's display follows each one |
| Boost | ❌ Not offered: the interface ignores a boost |
| Reading the level back | ❌ The interface's status carries no heating level, so the hub does not read it |

What the display of the reported heater showed for each pilot-wire order:

| Order | Heater display |
|---|---|
| Comfort | `PROG 20.0°`, "Montée en température" (heating up) |
| Comfort -1 | `PROG CONF-1 19.0°` |
| Comfort -2 | `PROG CONF-2 18.0°` |
| Eco | `PROG ECO 15.0°` |
| Frost protection | `H.Gel 7.0°`, "Ordre prioritaire" |
| Off | "Délestage / Arrêt prioritaire", the load-shedding display |

## Getting the interface's key

The interface's own pairing does not work with the hub, so the hub controls it with the key it
already holds: the key of the Cozytouch installation it belongs to. A radiator paired with the same
Cozytouch, such as a Thermor EMOTION 3 H, hands over that key.

1. Pair one radiator of the same Cozytouch installation with **Discover & Pair**, as described in
   [Pairing an Atlantic, Thermor or Sauter heater](../pairing-heaters.md). The hub's log prints the key.
   Pairing only reads the radiator's key, so the radiator and the interface keep working with the
   Cozytouch.
2. Put the key into `secrets.yaml` and use it as the `system_key:` of the interface's entry.
3. Find the interface's address. Set `logger: level: DEBUG`, then change the heater's level in the
   Cozytouch app. The hub logs each frame it hears on an `io_capture` line, and the Cozytouch's
   frames to the interface carry its address as `dst=`. The interface's device URL in the Cozytouch
   system also carries the address, in decimal: `9506907` is `91105B` in hexadecimal. Convert it with
   `printf '%X' 9506907`.

Leave the interface's own pairing mode alone. The 4-second press that starts it also gives the
interface a new address, and the reporter had to pair it with the Cozytouch again afterwards.

## Configuration

```yaml
climate:
  - platform: home_io_control
    name: "Bedroom heater"
    io_device_id: "91105B"
    io_device_type: "electrical_heater"
    io_subtype: 0
    io_model: pilot_wire_interface
    low_power: true
    system_key: !secret cozytouch_key
```

`io_model: pilot_wire_interface` removes the `boost` preset, which the interface ignores.
Keep `low_power: true`, although the interface is mains-powered: every confirmed command was sent
with it, and in an earlier run without it the interface answered only on the fifth try.

## What you get in Home Assistant

The card offers `off` and `heat`, with one preset for each pilot-wire order and no boost.
[Level heaters and pilot-wire interfaces](../heating.md#level-heaters-and-pilot-wire-interfaces) has
the table of which choice sends which order.

## Limits

- **The card shows what Home Assistant last sent.** The interface reports no level, so a change made
  at the heater or in the Cozytouch app does not show; see
  [What the card shows comes from the heater](../heating.md#what-the-card-shows-comes-from-the-heater).
- **The interface pauses between characters.** It leaves the line idle for one or two bit times
  between two characters in most of its frames, most often right after the destination address.
  The SX1262 and LR1121 drivers skip up to three idle bit times between two characters, so the
  hub reads the interface's challenge and closing reply, and its commands are confirmed.
  The SX1276 decodes the frames itself and loses each one that has a pause, without a line in the
  log; see [Pauses between characters](../hardware.md#pauses-between-characters). With
  `radio_type: sx1276`, issue #228 saw no closing reply: each command was accepted without one, the
  Unconfirmed Exchanges counter rose, and after a restart the hub sent the first command twice.
  Choose an SX1262 or LR1121 board for this interface, or set `radio_type: sx1276_software` on an
  SX1276 board. That driver frames in software and is new. On a LilyGO T3 V1.6.1 the
  interface of issue #228 confirmed 23 of 23 commands by its owner's count, and another one 25 of 25,
  against 3 of 30 with `radio_type: sx1276` ([issue #310](https://github.com/laberning/home_io_control/issues/310)).
- **The hub never reads the interface's status.** The status carries no level, and the interface
  answered about one read in a hundred, each after a long wake-up (issue #228). So the hub sends it
  commands only, and `status_poll_interval` has no effect on this entry. It does not ask for the stored
  name at boot either, so the Device Name sensor stays empty.
- **A command is sometimes not heard.** Now and then the interface does not answer at all and the card
  keeps the previous state. Send the command again. With `radio_type: sx1276` a command can take two or
  three sends; with `sx1276_software` one of 23 needed a second try.
- **Comfort -1 and Comfort -2 can take a few minutes** to show on the heater's display.

## Evidence

From [issue #228](https://github.com/laberning/home_io_control/issues/228), on a LilyGO T3 V1.6.1:

- [A Cozytouch bridge setting Eco and then Comfort on the interface, overheard by the hub](https://github.com/laberning/home_io_control/blob/main/tests/corpus/captures/exchange/thermor_pilot_wire_interface_exchange_heating_level_execute.yaml)
- The reporter's display readings for each of the six orders, in the issue thread.
- With `radio_type: sx1276_software`, 23 orders over all six levels, all confirmed, with no exchange
  failure and no unconfirmed exchange. These are the reporter's counts from a few minutes of testing.

From [pull request #302](https://github.com/laberning/home_io_control/pull/302), on a LilyGO
T-ETH-Elite with the SX1262 driver at the default RX bandwidth of `117.3` kHz, with two
Atlantic pilot-wire interfaces (reference 602 251) declared with `io_model: pilot_wire_interface`
and `low_power: true`:

- [The hub setting Comfort on one interface, answered with a challenge and a closing reply](https://github.com/laberning/home_io_control/blob/main/tests/corpus/captures/exchange/thermor_pilot_wire_interface_exchange_comfort_challenge.yaml):
  the order, the interface's challenge (`0x3C`), the hub's answer and the interface's 23-byte
  closing reply (`0x04`), received at the first try.
- Without the idle-bit skipping, 17 of 26 level commands failed and the other 9 ended
  without a closing reply. The hub logged the lost frames as unreadable (`Unparsable … 40 bytes`,
  `did not parse as a frame`). Each one had a valid CRC once its pauses were skipped. Changing
  the RX bandwidth (`117.3`, `156.2`, `187.2` kHz) made no difference.
- With it, 12 of 12 level commands (Comfort and Eco in turn, on both interfaces) were
  confirmed on the first try, with the short preamble: the challenge was answered and a 23-byte
  closing reply was received. The Exchange Failures and Unconfirmed Exchanges counters stayed at 0.
- The closing reply of each order is a 23-byte `PRIVATE_RESP` (`0x04`). Both interfaces returned
  identical bytes. Its data bytes 2-3 (the main-parameter slot) repeat the order sent. Its data
  bytes 4-5 take only three values: `C8 00` for Comfort, `00 00` for Eco, and `D4 00` for frost
  protection, Comfort -1, Comfort -2 and Off. The reply follows the order the interface received and
  carries nothing from the heater. The pilot wire runs one way, from the interface to the heater,
  which is why the card shows the order last sent.

| Order            | Sent (main parameter) | Reply bytes 2-3 | Reply bytes 4-5 |
|------------------|-----------------------|-----------------|-----------------|
| Comfort          | `FC 05`               | `FC 05`         | `C8 00`         |
| Eco              | `FC 02`               | `FC 02`         | `00 00`         |
| Frost protection | `FC 01`               | `FC 01`         | `D4 00`         |
| Comfort -1       | `FC 04`               | `FC 04`         | `D4 00`         |
| Comfort -2       | `FC 03`               | `FC 03`         | `D4 00`         |
| Off              | `FC 00`               | `FC 00`         | `D4 00`         |

## See also

- [Heaters and water heaters in Home Assistant](../heating.md)
- [Heating and climate](../configuration/climate.md)
- [Thermor EMOTION 3 H](thermor-emotion-3h.md) — a radiator that hands over the system key
- [The other heaters](../supported-devices.md#heating-and-hot-water)
- [Supported devices](../supported-devices.md)
