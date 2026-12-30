# ADR 0178: A command to a unit with busy thermostats waits in the queue and is tried again

<!-- doxygen-label: adr0178 -->

**Status:** Accepted, amends [ADR 0099](0099-scheduled-transfer-reads-use-one-session-and-a-queued-reader.md), [ADR 0143](0143-no-entity-runs-radio-work.md) and [ADR 0152](0152-an-atlantic-appliances-data-transport-writes-the-entries-of-a-write-table.md) · **Recorded:** 2026-12

## Context

A write to an Atlantic appliance is refused while another controller used its data transport in the last 15 s (ADR 0152).
A ducted air conditioner with a thermostat in every room is reported to be within 15 s of a foreign frame for over 85 % of
the time while somebody uses a thermostat ([issue #339](https://github.com/laberning/home_io_control/issues/339)). A
command would be refused at the moment people use the unit. The same report shows a way through: the unit answered status 6
(busy) to other controllers 17 times, and each got through on a later try within 1.2 s. The reporter's own build waits
1.5 s and tries again.

ADR 0152 rejected holding a refused write, because a write that runs many seconds later surprises more than a refusal.
A short, bounded wait does not have that problem.

## Decision

1. **The device kind says that its commands wait.** It is a capability of the type table, not a YAML option. The two times
   are named constants: 1.5 s without a foreign frame, and 10 s from the moment the command first had to wait.
2. **Waiting happens in the operation queue.** The entry is held in its place and the loop goes on, so commands to other
   devices run. A held entry also holds the later writes of its own device, which keeps their order (ADR 0143).
3. **A declined open is tried again.** When the unit answers the open with status 6, the entry goes back to its place with
   the step it stopped at. A step whose data block went out is never sent again, acknowledged or not. A request that has
   run a step is not replaced by a newer one.
4. **After 10 s the hub gives up.** The step is reported as not sent, with one log line that names the reason.
   A write whose time is over still runs once if the transport is free at that moment, and one that only waits for a read
   of the hub itself waits for its end, so several settings changed together do not fail on each other.
5. **The read-back of such a command uses the short time** and is repeated until a value arrives, at most as often as the
   entry of the write table says and never more than four times.
6. **An Atlantic heat pump (subtype 1) has the capability too.** Its two room thermostats each write every 93 s
   ([issue #244](https://github.com/laberning/home_io_control/issues/244)), and no write to it has been confirmed with
   the long time. The boiler keeps the long time, which its writes are confirmed with.
7. **Everything else stays.** Scheduled reads wait for 15 s of quiet. Device kinds without the capability refuse a write
   as ADR 0152 says.

## Consequences

- While other controllers keep the unit busy, a command takes effect up to 10 s after it first had to wait, or fails
  with a reason. Behind the hub's own writes and reads of the unit it can take longer.
- A shorter quiet time can meet another controller's session. The unit then answers status 6, which is what point 3
  handles.
- The times rest on one reporter's installation. The behaviour is experimental until it is confirmed on that hardware with
  this component.

## Considered options

- **The short time for every Atlantic appliance.** Rejected for now: nobody has reported a refused command on a
  boiler, and its writes are confirmed with the long one.
- **Retrying inside the write.** Rejected: it would block the loop, and with it every other device, for up to 10 s.
- **A YAML option for the time.** Rejected: the right value is a property of the unit, and a user cannot measure it.
