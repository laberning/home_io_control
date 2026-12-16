# Somfy Sunea IO
<!-- doxygen-label: dev_somfy_sunea_io -->

A family of tubular motors for awnings and screens. The hub pairs them two-way with Discover & Pair
and sets and reads their position. One awning motor is the project's reference device, on all three
radios; the 70/17 and 40/17 awning motors are confirmed by a field report.

## What works

| Capability | Status |
|---|---|
| Open, close, stop | ✅ Confirmed |
| Set position (0–100%) | ✅ Confirmed |
| Position feedback | ✅ Confirmed |
| Favorite / My position | ✅ Confirmed |
| Write the favorite position with [`set_favorite_position`](../configuration/actions.md#set_favorite_position) | ✅ Confirmed on the awning: a write of 40 % read back as 40 % (`somfy_awning_exchange_set_favorite_position_sx1262`) |
| Clear the favorite position with [`clear_favorite_position`](../configuration/actions.md#clear_favorite_position) | ✅ Confirmed on the awning: the Favorite Position button then moves nothing, also at 10 % (`somfy_awning_exchange_favorite_cleared_at_10_percent_sx1262`) |
| Force open | ✅ Confirmed to move the device |
| Read and write the stored device name | ✅ Confirmed |
| Identify (jog) | ✅ Confirmed |
| Status read at the end of the reported travel time | ✅ Confirmed (corpus `somfy_awning_statuspoll_close_with_remaining_time_predicted_end_read_sx1262`); see [Covers](../configuration/cover.md) |
| Discover & Pair | ✅ Confirmed |
| Driven by a linked 1W Smoove remote | ✅ Confirmed |
| Open, close, stop from a [1W controller identity](../configuration/oneway-transmit.md) | ✅ Confirmed on a bench run (one-way identity paired with PROG, each command read back over two-way), including STOP during travel; Open extends and Close retracts the awning (issue #196) |
| Moving to a percentage over 1W, from the [one-way cover's slider](../configuration/oneway-transmit.md#a-slider-value-on-the-cover) | ✅ Confirmed on a bench run: `set_position: timed` (open, close, then a stop when the travel time says so) landed at 50 and 51 % for a 50 % value; `set_position: frame` (one position frame) moved it to 50 % |

## Pairing a Sunea motor

**Discover & Pair** for the awning and for the 70/17 and 40/17 awning motors.

If your motor has ever been paired to a TaHoma or a Connectivity Kit, start with
[key extraction](../key-extraction.md) and not with discovery. A Sunea on a vertical screen that a
TaHoma Switch holds runs this way, next to the TaHoma (issue #27); corpus
`somfy_awning_exchange_priority_level_sx1276` holds a query the TaHoma sent it.

## Configuration

```yaml
cover:
  - platform: home_io_control
    name: "Patio Awning"
    io_device_id: "30E1F2"
    io_device_type: "vertical_exterior_awning"
    io_subtype: 0
    invert_position: true
    status_poll_interval: 2s
    linked_remotes:
      - "9D6085"     # the Smoove wall switch
```

The 70/17 and 40/17 motors of issue #65 report `io_device_type: "horizontal_awning"`. Use the type the
ready-to-paste block prints for your motor.

## Limits

- **The command acknowledgement can report a stale target position.** The ack that comes back
  immediately after an open or close sometimes still carries the *previous* target. The follow-up
  status poll is the value to trust, and the component treats it that way.
- **Listen-before-talk contention is real on this device.** A busy channel delays the command
  rather than failing it. If `Exchange Failures` is climbing, see
  [Radio tuning](../configuration/tuning.md).
- **Solar variants need `low_power: true`.** The Sunea itself is mains-powered, but the RS100 and
  Oximo solar motors in the same catalogue are not — see [Somfy RS100](somfy-rs100.md).
- **A status read while the motor runs is sometimes missed.** In the reported cases the next
  poll caught up, so the cover's position lagged by one poll (issue #196).
- **The Rain sensor reads dry, and a wet reading is experimental.** With `rain_sensor_poll_interval:` set, the awning
  answers the limitation read and the sensor shows "off". No capture shows the awning under a rain or wind lock, so
  whether the sensor turns on in that state is unconfirmed. See
  [Polling for rain](../configuration/cover.md#polling-for-rain).
- **An error reply is not silence.** The awning answers an identify and a priority-level request with
  `ERROR_RESP FE 05` while it holds the hub's key; the byte splits as result code 0, state done. Useful when
  diagnosing: silence means the device never heard you, an error reply means it did.

## Evidence

31 corpus captures on the maintainer's own hardware, node `30E1F2` ("Patio Awning"). They cover
every control command, position feedback, name get/set, identify, favorite, force-open, LBT
contention, an identify answered with an error reply, and ten probe scenarios, on SX1276, SX1262 and LR1121.

A reporter's Heltec V4.3 with its board package delivered every two-way command in two logged
sessions, including stop during travel, and missed 3 of 14 status reads, all while the motor ran
(issue #196).

The 70/17 and 40/17 awning motors rest on issue #65. A horizontal awning pair and an IO Vertical awning are
also captured.

## See also

- [Covers](../configuration/cover.md)
- [Key extraction](../key-extraction.md): the route for a motor that was paired to a two-way hub
- [Somfy MAESTRIA+ io](somfy-maestria.md) and [Somfy shutter, blind and awning motors](somfy-shutter-screen-motors.md)
