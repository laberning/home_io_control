# Somfy J406 io exterior venetian blind
<!-- doxygen-label: dev_somfy_j406 -->

The motor of an exterior venetian blind, also sold as "J406io Protect". The hub pairs it two-way,
moves it, tilts its slats and reads both back. It is confirmed by two reporters: several blinds on
an SX1276 board, and two on a Heltec Wireless Stick Lite V3.1 (SX1262).

## What works

| Capability | Status |
|---|---|
| Discover & Pair | ✅ Confirmed |
| Open, close, stop, set position | ✅ Confirmed |
| Position feedback | ✅ Confirmed |
| Tilt from the tilt slider, with the tilt read back | ✅ Confirmed |
| Position and tilt in one command | ✅ Confirmed from a Home Assistant script |
| Following its remote with `linked_remotes` | ✅ Confirmed (issue #23) |

## What you need

- A remote that is already registered to the blind, such as a Smoove 1 io. The motor has no
  button you can reach.
- The hub flashed with `discover_and_pair_button: true`.

## Pairing a J406 blind

1. If the remote drives several blinds, power the others down.
2. Hold **PROG** on the remote for about 2 seconds and let go when the blind jogs.
3. Press **Discover & Pair** on the hub straight away.
4. Paste the ready-to-paste block from the log into your YAML and reflash.

[Discover & Pair](../pairing.md#discover--pair) has the full steps.

## Configuration

```yaml
cover:
  - platform: home_io_control
    name: "Living room blind"
    io_device_id: "C4CE1D"
    io_device_type: "exterior_venetian_blind"
    io_subtype: 0
    status_poll_interval: 1s
    linked_remotes:
      - "5200E8"     # the Smoove 1 io of this blind
```

The log prints the type as `exterior_venetian_blind`, type `0x11`. The ID above is an example.

## What you get in Home Assistant

A cover with a position slider and a tilt slider. A tilt change keeps the position.

Home Assistant has no single action that sets position and tilt together. A script with both
actions, one after the other, does it: the hub merges them into one command, so the blind reaches
the position and the slat angle in one move.

```yaml
sequence:
  - action: cover.set_cover_position
    target:
      entity_id: cover.living_room_blind
    data:
      position: 50
  - action: cover.set_cover_tilt_position
    target:
      entity_id: cover.living_room_blind
    data:
      tilt_position: 75
```

## Limits

- **The tilt slider follows a moment after a tilt command.** The blind's answer to a tilt command
  still carries the previous tilt. The next status read shows the new one. While the blind moves,
  the hub reads it every 3 seconds; `status_poll_interval: 1s` makes that faster at the cost of
  more radio traffic.
- **A press on the remote is not always heard.** The hub listens on one channel at a time and a
  remote sends on one, so now and then a press goes unnoticed until the next status read.

## If it does not work

- **The pairing result reads `key_exchange_failed` and later attempts find nothing.** The motor may
  have taken the key. Press **Scan Paired Devices**: on two blinds the scan listed them, and they
  worked from then on (issue #161).
- **Anything else:** [The device is never found](../troubleshooting.md#the-device-is-never-found).

## Evidence

- Issues #19, #23 and #60: pairing, tilt control, the combined position and tilt command and the
  tilt read-back, on an SX1276 board.
- Issue #161: two J406io Protect with Smoove 1 io remotes on a Heltec Wireless Stick Lite V3.1
  (SX1262), paired after a 2 second PROG press.
- Corpus `somfy_j406_discovery_1w_overheard`. Tilt control has 8 corpus captures.

## See also

- [Covers](../configuration/cover.md#tilt): the tilt options
- [Linked remotes](../configuration/remotes.md#linked-remotes)
- [Supported devices](../supported-devices.md)
