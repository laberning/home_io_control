# Somfy shutter, blind and awning motors
<!-- doxygen-label: dev_somfy_shutter_screen_motors -->

Somfy motors that work with the hub and have no page of their own: the OXIMO roller shutter motors,
the Sonesse interior blind motor, the Sunilus awning motors, and motors whose model the reports do
not name. A motor that was never on a hub pairs with
[Discover & Pair](../pairing.md#discover--pair), and each is declared as a `cover:` with the type
the pairing log prints.

Somfy motors are also sold under other brands. Match your motor to a section by what is inside the
tube, not by the name on the shutter or awning.

## What works

| Motor | Type | Status | What is reported |
|---|---|---|---|
| OXIMO io, OXIMO 50 io (mains) | `roller_shutter` | ✅ Confirmed | Open, close, stop, position |
| Oximo 40 Solar | `roller_shutter` | 🔍 Traffic captured only | A status exchange is in the corpus |
| Sonesse 40 io (interior blind) | `vertical_interior_blind` | 📣 Reported | Commands and status reads |
| Sunilus IO 50/12 (awning) | `horizontal_awning` | 📣 Reported | Found by a scan after the pairing |
| Sunilus io cassette awning | `horizontal_awning` | 📣 Reported | Open, close, position, follows its Situo 1 io |
| Horizontal awning, model not reported | `horizontal_awning` | ✅ Confirmed | Position, follows a Situo 1 io Pure II |
| Exterior venetian blinds, model not reported | `exterior_venetian_blind` | 📣 Reported | Open, close, stop, position and tilt |

## OXIMO io and OXIMO 50 io

Mains roller shutter motors. Two OXIMO io and one OXIMO 50 io run on one Heltec V2 (SX1276) hub
([issue #178](https://github.com/laberning/home_io_control/issues/178)). They had only been on one-way remotes before. To pair one, press PROG on its Smoove
Origin io wall remote until the motor jogs, then press Discover & Pair; pair the motors one at a
time ([issue #323](https://github.com/laberning/home_io_control/issues/323)).

```yaml
cover:
  - platform: home_io_control
    name: "Kitchen shutter"
    io_device_id: "717122"
    io_device_type: "roller_shutter"
    status_poll_interval: 1000ms
```

- **The OXIMO 50 io expects the hub's answer sooner than other motors.** It advertises a 5 ms
  turnaround where the OXIMO io advertises 40 ms, and it drops an exchange when the hub answers its
  challenge even 5 ms late. The hub sends that answer without a channel check, so no setting is
  needed.
- **An end stop is sometimes noticed late.** The hub then catches up with its next status read.

## Oximo 40 Solar

A solar tubular motor. Its status exchange is in the corpus
(`somfy_oximo40_statuspoll_sx1262`, issue #45); nobody has reported controlling it. Declare it with
`low_power: true`, as for the [RS100 Solar](somfy-rs100.md).

## Sonesse 40 io

An interior blind motor. One motor on a Heltec V4.3 ran commands and status reads without a failed
exchange in a logged session (issue #196). It is declared as `vertical_interior_blind`.

## Sunilus awning motors

- **Sunilus IO 50/12.** Discover & Pair reported no answer although the motor had taken the key,
  and [Scan Paired Devices](../scan-paired-devices.md) then listed it (issue #65). Run a scan
  before you retry a pairing that found nothing or ended in `key_exchange_failed`.
- **Sunilus io in a cassette awning.** Open, close and position work on a Heltec V4.3 (SX1262), and
  the position follows a linked Situo 1 io. At the retracted end the motor stops with the bar
  against the cassette, reports 8 % open and shows `EXECUTION_ERROR` on Active Issue, from Home
  Assistant and from the Situo alike (issue #303). How the awning got onto the hub is not reported.

```yaml
cover:
  - platform: home_io_control
    name: "Terrace awning"
    io_device_id: "A1B2C3"
    io_device_type: "horizontal_awning"
```

The hub inverts the direction of a `horizontal_awning` by itself.

## Motors whose model is not reported

- **A horizontal awning with a Situo 1 io Pure II.** It paired with Discover & Pair after a
  2 second PROG hold on the Situo, reports its position and follows the linked Situo, on a LilyGO
  T3 V1.6.1 (SX1276) (issues #289, #291). Two further horizontal awnings are in the corpus
  (`somfy_awning_discovery_spe_paired_rollcall`).
- **Ten exterior venetian blinds on a TaHoma Switch.** After
  [key extraction](../key-extraction.md) they open, close, stop, take a position and tilt, with
  their Somfy io remotes and a Situo 1 io Pure II as `linked_remotes`, on a LilyGO T3 V2.1 (SX1276)
  (issue #244). The [Somfy J406 io](somfy-j406.md) page describes tilt.
- **An "IO Vertical" awning actuator.** Its discovery is in the corpus
  (`somfy_awning_discovery_lab_response`); nothing beyond discovery is recorded.

## Limits

- **`low_power: true` on a solar Somfy motor is a starting point, not a confirmed setting.** The
  option is confirmed on solar VELUX products (issues #95 and #114). No report has compared it
  against `false` on the same solar Somfy motor. Set it from what the scan reports: a motor that
  reports `power_save=always_alive` runs without it.
- **`travel_speed` has no effect on Somfy motors**:
  [Travel speed](../configuration/cover.md#travel-speed).

## Evidence

Issues #45, #65, #178, #196, #244, #289, #291, #303 and #323, and the corpus captures named above.

## See also

- [Somfy Sunea IO](somfy-sunea-io.md), [Somfy MAESTRIA+ io](somfy-maestria.md),
  [Somfy RS100 IO](somfy-rs100.md), [Somfy J406 io](somfy-j406.md),
  [Somfy WireFree io](somfy-wirefree.md): the motors with a page of their own
- [Covers](../configuration/cover.md)
- [Supported devices](../supported-devices.md)
