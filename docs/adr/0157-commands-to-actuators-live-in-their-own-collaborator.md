# ADR 0157: Commands to actuators live in their own collaborator

<!-- doxygen-label: adr0157 -->

**Status:** Accepted · **Recorded:** 2026-12

Amends [ADR 0004](0004-hub-collaborator-decomposition.md) (the collaborator list gains
`ActuatorController`, `DeviceReadingPoller` and `AutomationLockTracker`). [ADR 0083](0083-heating-and-hot-water-live-in-their-own-collaborator.md) stands:
a heater's EXECUTE still runs through the shared execute path, which now belongs to this collaborator.

## Context

Heating and hot water left the hub class with ADR 0083. The commands to every other device stayed:
position, stop, named positions, tilt, favourite positions, the rain override, the move at automation
priority, and the on, off and level commands of lights, fans, switches and locks. They share one execute
path, which sends the command, withdraws the entity's prediction when the device does not take it, and
arms the read that confirms it. Each new cover function added methods to the hub class, and its
operations file became the most-changed file of the component. A test of one command needed a whole hub.

## Decision

1. **`ActuatorController` owns the execute path and the commands built on it**, for covers, lights,
   fans, switches and locks, and the status read and name read of those devices. It lives in
   `actuator_controller.*`, outside the `hub_*` files, so the include graph keeps it away from
   `hub_core.h` and `hub_internal.h`.
2. **The cut follows the execute path, not the device kind.** All five kinds send their commands through
   it, and so does a heater's EXECUTE, which `HeaterController` reaches through the hub as before.
3. **It holds no hub pointer.** The hub hands it the node id, the initialised flag, the device registry,
   the status poll policy, the tuning values and a small set of injected calls: run an exchange and
   apply its answer, open the status poll tracking of a device, arm the read that confirms a command,
   back off a failed poll, and note the answer to a move at automation priority.
4. **The hub keeps the queue, the dispatch and the exchange bookkeeping.** A command still starts from
   the operation queue (ADR 0141, ADR 0143); the hub's dispatch calls the collaborator. A status read is
   routed by the hub: a heater's goes to `HeaterController`, every other to `ActuatorController`.

5. **`DeviceReadingPoller` owns the scheduled readings.** What a device reports on a schedule, and the
   schedule entries of those readings, are a second collaborator in `device_reading_poller.*`: reading
   one reading of the reading table by its source (a data object, an event or a limitation), folding the
   answer into the device record, counting a miss, dropping a value that has gone stale, and ending the poll
   of a reading the device refuses. It is separate from `ActuatorController` because it owns other state, the
   reading schedule entries, and has no prediction to roll back. It holds no hub pointer either: the hub
   hands it the schedule, a call that runs the exchange with the shared bookkeeping, one that queues a status
   read and one that starts a transfer read. The hub keeps the loop that finds the due readings and their
   queue entry.
6. **`AutomationLockTracker` owns the automation lock of covers.** The state of the Automation Locked sensor, the
   priority-level read of [ADR 0156](0156-the-hub-asks-a-covers-motor-whether-automations-are-locked.md) and the
   schedule of that read are a third collaborator in `automation_lock_tracker.*`, because three paths change the
   state (the answer to a move at automation priority, a heard A/M switch and the read) and share the sets that say
   which covers ended their reads. It holds no hub pointer: the hub hands it the registry, the schedule and one
   exchange call. The answer to a move at automation priority reaches it through the actuator controller's injected
   call, a heard switch through the hub's receive path.

## Consequences

- A command for a cover or another actuator is added and tested in the collaborator and its test
  fixture, without a hub object.
- No frame on air and no cadence changes. A test records the request of every command kind through the
  queue and holds across the move.
- The checks a command and the hub's queue entries share (whether a device takes a position, a tilt or
  a status read) live in `entity_helpers.h`, which both may include.
- A new kind of scheduled reading is added and tested in `DeviceReadingPoller` and its test fixture, without a hub
  object. The result of an exchange (`RequestResult`) is a type of `hub_exchange.h`, which both may include.
- The hub wires one more struct of injected calls for each collaborator.

## Considered options

- **A collaborator for covers only.** Rejected: the execute path would stay in the hub or be shared
  across two owners, because lights, fans, switches, locks and a heater's EXECUTE use it too.
- **Leave the commands in the hub.** Rejected: the hub class keeps growing with every device function,
  and its commands stay testable only through a whole hub.
