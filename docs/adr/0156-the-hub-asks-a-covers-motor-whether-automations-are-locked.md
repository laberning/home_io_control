# ADR 0156: The hub asks a cover's motor whether automations are locked

<!-- doxygen-label: adr0156 -->

**Status:** Accepted, amends [ADR 0140](0140-a-move-at-automation-priority-is-an-action-of-its-own.md) (its point "the hub sends nothing to learn the lock") · **Recorded:** 2026-12

## Context

The Automation Locked sensor of [ADR 0140](0140-a-move-at-automation-priority-is-an-action-of-its-own.md) follows the
answers to `set_position_automatic` and heard flips of a linked A/M switch. Two states stay wrong with that. After a
restart the sensor is unknown until an automation moves the cover. And a lock that ends without a frame the hub hears,
such as a wired A/M switch set back to A, keeps the sensor on: an automation that leaves a locked cover alone never
sends the move that would clear it.

A device can be asked. A request with command `0x19` and one data byte, a priority level, is answered with command
`0x1A` when the device holds a lock at that level and with the error reply `FE 05` when it holds none:

- Two Somfy motors locked by their A/M switch on M answered level 7 with `0x1A` and level 2 with `FE 05`, and with the
  switch on A both levels with `FE 05`
  ([PR #268](https://github.com/laberning/home_io_control/pull/268)).
- A Somfy awning and a Somfy dimmer with no lock answered every level with `FE 05`
  (corpus `somfy_awning_probe_priority_level_sx1262`, `somfy_izymo_dimmer_probe_priority_level_sx1262`).
- A Somfy awning and a Somfy dimmer locked at the levels 4 to 7 for 150 seconds answered `0x1A` at 4, 5, 6 and 7 and
  `FE 05` at 2 and 3, and `FE 05` at level 7 again once the time had run out or the lock was released
  (corpus `somfy_awning_probe_priority_level_locked_sx1262`, `somfy_izymo_dimmer_probe_priority_level_locked_sx1262`).
  Both refused a STOP at level 7 with `FE 38` while locked. A hub with this read turned the awning's sensor off after
  a boot with no lock, on after a boot during the lock, and off again at the next hourly read.

None of these requests moved a device or changed what it did afterwards. Level 7 is the level
`set_position_automatic` moves at, so the answer at level 7 says what that action's next move would meet.

ADR 0140 rejected a poll of the lock for two reasons: a STOP at level 7 as the probe would stop a cover the hub does
not know is moving, and a poll of every cover spends air time on a state that matters only when an automation moves
it. The request above is a read, and the schedule below asks an unlocked cover once per boot.

## Decision

- **A cover with `automation_lock: true` is asked `0x19` at level 7.** No other device is asked. The option is the
  opt-in for the read as it is for the sensor.
- **The answer sets the sensor.** A `0x1A` with data turns it on; `FE 05` turns it off. The newest observation of
  level 7 counts, whichever it is: a read, the answer to an automatic move, or a heard A/M flip.
- **The data of the `0x1A` answer is not read.** What holds the lock and for how long is outside this record.
- **When the hub asks:** once after boot, at the random first delay of the periodic polls; then once an hour, with
  their jitter, while the sensor is on. An unlocked cover is not asked again. A cover that did not answer the boot read
  stays on the hourly read until it answers or the reads end as below. The hour weighs air time against
  staleness: a low-power cover is woken for each read, and the end of a lock is seen at most an hour late.
- **A device that does not know the request is left alone.** `FE 08` (command unknown) or `FE 40` (priority service
  not supported) ends the reads for that cover until the next boot, with one warning, as
  [ADR 0146](0146-a-reading-poll-stops-when-the-device-answers-command-unknown.md) does for a reading. Three
  unanswered reads with no answer since boot end them too.
- **A contradiction ends the reads.** If a read says free and the next automatic move is refused for its priority, the
  hub logs that once and stops asking that cover until the next boot. Refusals and flips then feed the sensor as in
  ADR 0140.
- **`AutomationLockTracker` keeps the lock and the read.** It is the one place that sets the sensor's state and sends
  this read, in `automation_lock_tracker.*`. Like the collaborators of
  [ADR 0157](0157-commands-to-actuators-live-in-their-own-collaborator.md) it holds no hub pointer: the hub hands it the
  device registry, the schedule of the reads and one call that runs the exchange with the shared bookkeeping, and keeps
  the queue entry of a due read.
- **The answers are not faults.** An error reply to this request does not become the device's last result and raises
  no Active Issue.

## Consequences

- The sensor is right some seconds after boot and turns off by itself within an hour of a lock's end.
- `automation_lock: true` now makes the hub transmit: one short exchange per boot, and one per hour while the cover is
  locked. On a low-power cover each is a wake-up exchange out of its hourly air-time budget.
- A lock that begins while the sensor is off is still seen only at the next automatic move, a heard A/M flip or the
  next boot.
- A device that answered `0x1A` while it takes level-7 moves would keep the sensor on; no such device is on record,
  and the hub cannot detect it without moving the cover.
- The read is confirmed on Somfy devices only, and for locks set by a switch or a controller. A lock held by a wind
  or rain sensor has not been read, so the docs mark the read experimental.

## Options considered

- **Ask the levels 2, 3, 4 and 7 in turn.** Rejected for the sensor: a lock is held per level (the VELUX KLF 200 API
  specification v3.18, tables 167 to 169, describes a lock as set level by level, and the two locked captures above show the
  answers follow that), so only level 7 answers for an automation's move, and the other levels cost three more wake-ups on a low-power cover.
- **A list of cover types that are asked.** Rejected: the option is set per cover, and a device that does not know
  the request ends its own reads.
- **Read after every refused automatic move.** Rejected: the refusal already says level 7 is locked.
- **No periodic read.** Rejected: a lock without an end time would never end for the sensor.
