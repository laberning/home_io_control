# ADR 0151: A device's unsolicited write to the hub is a hint for a read

<!-- doxygen-label: adr0151 -->

**Status:** Accepted, amends [ADR 0131](0131-an-overheard-status-frame-stamps-link-health-and-nothing-else.md) · **Recorded:** 2026-12

## Context

Some heaters tell their controller at once when something changes on the device. A Thermor Allure 3 G towel dryer
sends a private-register write (`CMD_WRITE_PRIVATE`, `0C 61 01 <register> <value>`) to its controller's node id when
its mode or its temporary state changes on the panel. The frame comes from the node one address below the dryer, the
node that answered pairing, and carries no challenge. A vendor bridge answers it with a short acknowledgement
(corpus `thermor_allure_exchange_device_pushed_register_report`,
[issue #285](https://github.com/laberning/home_io_control/issues/285)).

A hub that took over the controller's node id receives these frames too. It dropped them as unhandled, so a change
made on the device showed in Home Assistant only at the next poll, up to several minutes later.

Nothing proves the sender holds the system key, so the value in the frame cannot be applied
([ADR 0022](0022-unauthenticated-status-frames-are-never-applied.md),
[ADR 0131](0131-an-overheard-status-frame-stamps-link-health-and-nothing-else.md)). Answering it is not safe either:
users often run the hub on the node id of a vendor bridge that is still running, and two acknowledgements would
collide. Whether a device sends the write again when nobody acknowledges it is not known.

## Decision

- **A `CMD_WRITE_PRIVATE` addressed to the hub's own node id, from a registered device or from the node one address
  below one, queues one status read of that device.** For a heater that is its regular poll, which reads everything
  its entities show. The read is the hub's own authenticated exchange.
- **The value in the frame is never stored or shown.** It is logged at DEBUG with the device and the register.
- **The hub sends no acknowledgement.** This is revisited once a device has been observed without a bridge that
  answers.
- A frame from any other node, or a write addressed to another node, is handled as before.

## Consequences

- A change on a device that reports it shows in Home Assistant within one read instead of at the next poll.
- A forged frame can make the hub read a device once more. The queue holds at most one pending read per device, so
  repeated frames cost at most one read at a time; the shown state still comes only from the hub's own reads.
- If a device repeats an unacknowledged write, each repetition queues a read. The queue bounds that cost, and the log
  shows it.
