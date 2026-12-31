# Somfy pergola and patio-roof motors
<!-- doxygen-label: dev_somfy_pergola -->

The motors of a Somfy-driven pergola: the roof or screen motor, the louvers of a bioclimatic
pergola, and the side screens. The roof or screen motor, the louvers and the side screens are confirmed on the hub, and the patio-roof motor for enrollment only; the route differs per motor. The kit's LED lighting has its own page,
[Somfy White LED Receiver io](somfy-white-led-receiver.md).

## What works

| Device | Type | Status |
|---|---|---|
| Pergola io motor | `horizontal_awning` | ✅ Confirmed |
| Bioclimatic pergola louvers (TaHoma: "Pergola louver IO") | `bioclimatic_pergola` (`0x1D`) | ✅ Confirmed — position, open, close, stop; a second roof (maker not reported) works too, issue #295 |
| Sunea SCR 40 io screen motor | not reported | ✅ Confirmed — open, close, position |
| IO patio-roof motor (logs as a "Somfy IO motor", behaves as a horizontal awning) | `horizontal_awning`, 1W | ✅ Confirmed for enrollment (the roof moved on Enroll); commands afterwards not reported |

## Pairing a pergola motor

- **Pergola io motor:** [Discover & Pair](../pairing.md) after a single PROG hold on its Situo, on a
  Heltec V3 (SX1262), issue #121. For the rest of the kit see
  [Pairing a pergola kit](somfy-white-led-receiver.md#pairing-a-pergola-kit). Also Discover & Pair
  at the first attempt after holding PROG on the back of a Situo 5 Variation A/M io Pure II for
  about 2 s, on a Heltec V2 clone (SX1276), issue #304.
- **Bioclimatic pergola louvers:** [key extraction](../key-extraction.md), on a Heltec V3 (SX1262),
  pull request #157, and from a Somfy Connectivity Kit on a Heltec V3.4 (SX1262), issue #295.
- **Sunea SCR 40 io:** Discover & Pair, in a pergola kit alongside a White LED Receiver io, on a
  Heltec V3 (SX1262), issue #143.
- **IO patio-roof motor:** two-way Discover & Pair got no answer. 1W enrollment worked: hold PROG on
  the existing Situo 1 until the roof jogs, then press Enroll. The entry uses
  `manufacturer: somfy`, `execute_broadcast: all` and `enrollment: true`; see
  [Enrolling the hub as a 1W remote](../oneway-enrollment.md).
  SX1276 board, issue #147.

## Configuration

```yaml
cover:
  - platform: home_io_control
    name: "Pergola Louvers"
    io_device_id: "…"
    io_device_type: "bioclimatic_pergola"
    io_subtype: 0
```

No tuning is needed to start with. If the log shows missed replies from the louvers on an SX1262 board, widen the
receive filter as described under Limits on this page.

## The pergola's light

- **A light that reports itself as "LIGHT VAR io"** pairs with Discover & Pair after a PROG hold
  of about 2 seconds on its Situo, and is declared as a `light:` with `dimmable: true`. On, off and
  levels work, and a level set with the Situo's wheel is read back (Heltec V2 clone / SX1276,
  issue #304).
- **A White LED Receiver io** has its own page:
  [Somfy White LED Receiver io](somfy-white-led-receiver.md).

## Limits

- **One pergola io motor needs [`invert_position: true`](../configuration/cover.md).** Without the
  key its cover shows open as folded (issue #304).
- **The louvers can need a wider receive filter on an SX1262.** One roof missed about one reply in four
  at 58.6 kHz and one in 60 at 156.2 kHz (pull request #157). Another works at the default, 117.3 kHz
  (issue #295). If replies are missed, set
  [`sx1262_rx_bandwidth`](../configuration/tuning.md#sx1262_rx_bandwidth) to `156.2`; the Sunea SCR 40 io
  keeps working at that setting.
- **The louvers stop about 1 % off target**, and report no position after a STOP.
- **The patio-roof motor's enrollment gesture is a broadcast.** The full Somfy enrollment gesture
  goes to `00003F`.
- **A weak link to a Sunea SCR 40 io loses status replies.** On one board about 30 % of its status
  reads lost the motor's last reply at a received level of about -83 to -86 dBm. After a change to
  an 868 MHz dipole whip antenna it ran two weeks without a loss (issue #245).

## Evidence

- Bioclimatic pergola louvers: pull request #157, with corpus captures
  `somfy_pergola_louver_probe_get_info2_sx1262` and
  `somfy_pergola_louver_exchange_open_close_position_stop_sx1262`. A second roof: issue #295.
- Pergola io motor: issues #121 and #304. Sunea SCR 40 io: issues #143 and #245. IO patio-roof motor: issue #147.

## See also

- [Somfy White LED Receiver io](somfy-white-led-receiver.md) — the kit's LED lighting
- [Covers](../configuration/cover.md)
