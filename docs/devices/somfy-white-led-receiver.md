# Somfy White LED Receiver io
<!-- doxygen-label: dev_somfy_white_led_receiver -->

An IO-Homecontrol dimmer for 12/24 V white LED strips with four independent outputs (Somfy
reference 1822611). It turns up in pergola kits alongside a Somfy motor, with a Situo io remote
that drives both. The hub logs it under the name `LightVar_Wh_io`. On, off and brightness
with status readback are confirmed on an SX1262 board; an output that never answers pairing is
confirmed one-way, without readback.

Two things about this receiver are different from other lights, and both catch people out: each
output pairs as a separate device, and an SX1262 board needs a wider receive filter to hear it.

## What works

| Capability | Status |
|---|---|
| On / off | ✅ Confirmed |
| Brightness (intermediate levels) | ✅ Confirmed |
| Status readback after a command | ✅ Confirmed |
| Discover & Pair, one output at a time | ✅ Confirmed on an SX1262 board with `sx1262_rx_bandwidth: 156.2` |
| The Situo remote keeps working alongside the hub | ✅ Confirmed |
| One-way control (on, off and levels, no state feedback) when an output never answers pairing | ✅ Confirmed (one unit, issue #290); instant with `execute_fp1: 0xC800`, a fade on every change without it |

## Each output is its own device

The receiver has four outputs, and each one answers pairing under its own node ID. A command to one
node ID switches only that output. Your config therefore needs one `light:` entry per output you
want to control.

This matters because every output behaves like a working light over the air, including an output
with no LED strip connected. If you pair the wrong output, the hub sends each command, the receiver
confirms it, the entity's state updates, and the lamp stays dark. When that happens, pair the output
the lamp is actually wired to, as described below.

## Setting the receive filter first

On an SX1262 board (Heltec V3, V4), set this before you pair:

```yaml
home_io_control:
  tuning:
    sx1262_rx_bandwidth: 156.2
```

At `58.6` kHz the hub misses most of this receiver's replies, and at the default of `117.3` kHz it
still misses about two in three. Commands then fail with `wait_first_timeout`, and pairing can fail
with no response at all. At `156.2` two separate installations went from mostly missed replies to
reliable ones. The setting applies to every device
on the hub. The Somfy motors paired alongside this receiver kept working at `156.2`. See
[`sx1262_rx_bandwidth`](../configuration/tuning.md#sx1262_rx_bandwidth) for what the value does.

On an LR1121 board the default filter is `117.3` kHz, as on the SX1262. This receiver hasn't been tested on
an LR1121 or an SX1276 board. If its replies go missing there, widen the filter the same way
(`lr1121_rx_bandwidth: 156.2`, or `sx1276_rx_bandwidth: 83.3`).

## Pairing an output of the receiver

**Discover & Pair, once per output, started from the Situo channel that controls that output:**

1. On the Situo, select the channel that switches the LED strip you want to pair.
2. Hold its PROG button for about 2 seconds, until the LED strip flashes briefly. The flash shows
   that output is in programming mode.
3. Press **Discover & Pair** within a few seconds.
4. The hub finds a `LightVar_Wh_io` device and logs a YAML snippet with its node ID. Add it as a
   `light:` entry (see below).
5. Switch its light entity on and check that the right strip lights up.

Repeat for each output you use, selecting that output's Situo channel each time. An output that is
already paired doesn't answer pairing again, so each run finds a new one.

The Situo stays registered with the receiver through all of this, so it keeps controlling the
lights as before.

## Controlling it over one-way when an output never answers pairing

Some units never answer Discover & Pair, whatever the receive filter, preamble or channels
([issue #121](https://github.com/laberning/home_io_control/issues/121),
[issue #290](https://github.com/laberning/home_io_control/issues/290)). Such a unit still takes
commands from the hub when you enroll the hub as a one-way controller, the same way a second Situo is
added. You get on and off, but no state feedback and no reported level.

```yaml
home_io_control:
  oneway_controllers:
    - id: pergola_light_1w
      io_device_type: light
      manufacturer: somfy
      enrollment: true
      execute_broadcast: all
      commands: [open, close]
```

1. On the Situo, select the channel that switches the LED strip.
2. Hold its PROG button for about 2 seconds, until the strip flashes briefly.
3. Press **Enroll 1W Controller** for the identity within a few seconds.

Open then switches the strip on and Close switches it off; the Situo keeps working. Without a
functional parameter the hub's on and off fade the strip in and out, where the Situo switches at
once; [Switching instantly](#switching-instantly) makes the hub switch at once too. See
[Enrolling the hub as a 1W remote](../oneway-enrollment.md)
for the gesture in general and [A light for the identity](../configuration/oneway-transmit.md#a-light-for-the-identity)
for a light entity on top of it. With `dimmable: true` and `set_position: frame`, the receiver reaches
and holds each level the hub sends (50, 75 and 25 % were tested). Without `execute_fp1:` every
change fades, position frames included (issue #290).

## Switching instantly

Set `execute_fp1: 0xC800` and `execute_broadcast: typed` on the identity, and the receiver switches
on and off at once and goes straight to each level. A Situo press ends with a frame to the light
class that carries functional parameter 1 (FP1) = `0xC800`; the `execute_fp1:` key makes the hub send
the same parameter with every command of the identity, and `execute_broadcast: typed` addresses the
light class, as the Situo does. Confirmed on one unit
([issue #290](https://github.com/laberning/home_io_control/issues/290)); `0xD300`, which the Situo
sends in its first frame, still fades. The key is experimental.

```yaml
home_io_control:
  oneway_controllers:
    - id: pergola_light_1w
      io_device_type: light
      manufacturer: somfy
      enrollment: true
      execute_broadcast: typed
      execute_fp1: 0xC800
      commands: [open, close]
```

If the strip still fades on your unit, report what you saw in an issue.

## Pairing a pergola kit

A pergola kit has a motor and this receiver on the same Situo, and often on the same power circuit.
Pair them separately, each from its own Situo channel. Pair the motor first, following the motor's
own route (for a Sunea, see [Somfy Sunea IO](somfy-sunea-io.md)), then pair each LED output as
above.

**A `LightVar_Wh_io` that turns up while you pair the motor is not necessarily your lamp's output.**
A spare output can answer the motor's pairing run, and it looks like a working light even though
nothing is connected to it. Test every light entity against the real strip. If one does nothing,
pair the lamp's output from its Situo channel, then remove the spare entry from your YAML.

## Configuration

```yaml
home_io_control:
  tuning:
    sx1262_rx_bandwidth: 156.2

light:
  - platform: home_io_control
    name: "Pergola Light"
    io_device_id: "0626CD"
    io_device_type: "light"
    io_subtype: 0
    dimmable: true
```

`dimmable: true` gives you brightness control; without it the entity is on/off only. Add a second
`light:` entry with its own `io_device_id` for each further output you pair.

## Limits

- **The reply to a command doesn't prove the lamp switched.** The state the receiver reports
  straight after an on or off can still be the previous one, and it looks the same on an output
  with nothing connected. The status poll that follows is the value to trust, and the strip itself
  is the only proof you have the right output.
- **The closing reply is sometimes lost when the receiver switches a lit lamp.** It shows up as a
  rising [Unconfirmed Exchanges](../diagnostic-entities.md#link-health) count. Check the lamp when
  that happens: an unconfirmed command may or may not have been carried out, and the entity shows
  the real state again after the next status poll.

## Evidence

- [Issue #143](https://github.com/laberning/home_io_control/issues/143): a pergola kit on a Heltec
  V3 / SX1262. An output with nothing connected turned up while the motor (a Sunea SCR 40 io) was
  being paired, and it confirmed every command without switching the lamp. Pairing from the Situo's
  light channel found the lamp's own output, which then did on, off, brightness and status. It
  also established `156.2` as the working filter.
- [Issue #119](https://github.com/laberning/home_io_control/issues/119): a second installation on an
  SX1262, where the receive-filter sweep was done and the lost closing replies were measured.
- [Issue #121](https://github.com/laberning/home_io_control/issues/121): a Pergola io kit whose
  receiver never answered pairing, neither at the default filter (`117.3`) nor at `156.2`, nor with
  shorter discovery preambles. The filter that fixed the other two installations is not enough for
  every unit.
- [Issue #290](https://github.com/laberning/home_io_control/issues/290): the same unit as in issue
  #121. It did not answer either with every channel covered (`pairing_discovery_listen_channels: all`)
  together with `156.2` and a 48-byte preamble. One-way enrollment and on and off worked on the first
  try. Position frames at 50, 75 and 25 % set and held each level, with a fade on every change.
  With `execute_fp1: 0xC800` and `execute_broadcast: typed`, on, off and a 50 % level switched at
  once; with `0xD300` every change still faded.

## See also

- [Lights, locks and switches](../configuration/light-lock-switch.md)
- [Pairing](../pairing.md)
- [Supported devices](../supported-devices.md)
