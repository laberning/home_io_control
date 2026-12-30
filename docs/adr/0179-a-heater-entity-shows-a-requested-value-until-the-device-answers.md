# ADR 0179: A heater entity shows a requested value until the device answers

<!-- doxygen-label: adr0179 -->

**Status:** Accepted, amends [ADR 0054](0054-heaters-are-read-back-over-the-private-register-protocol.md) and [ADR 0143](0143-no-entity-runs-radio-work.md) · **Recorded:** 2026-12

## Context

A cover shows a command at once and takes it back when the command fails
([ADR 0030](0030-predictions-are-kept-apart-from-observations.md)). A heater entity shows it only when the heater accepted
the write or after the read-back ([ADR 0054](0054-heaters-are-read-back-over-the-private-register-protocol.md) point 3).
Home Assistant puts a control back to the reported state, so the old value returns for a moment after every change, and a
user presses again. A command to a unit with busy thermostats can wait for up to 10 s
([ADR 0178](0178-a-command-to-a-unit-with-busy-thermostats-waits-in-the-queue-and-is-tried-again.md)), which makes that
moment long.

ADR 0054 rejected a prediction because a heater that answers no reads would keep it on screen. The queue now reports the
end of every step to the entity that asked ([ADR 0143](0143-no-entity-runs-radio-work.md)), so a failed write can take its
value back.

## Decision

1. **An entity shows what was asked in the same loop pass as the command.** The requested value stands beside the confirmed
   one, a field at a time, with the request it belongs to.
2. **It lives in the entity.** The device record, the sensors, the guards and the plan of a write know only what the device
   said. One value travels with a command: a mode that carries a target carries the one the card shows
   ([ADR 0143](0143-no-entity-runs-radio-work.md) point 1), which is the requested one while there is one. With the
   confirmed one, a mode chosen right after a new target would undo that target.
3. **A step that was not accepted takes the value back.** The entity shows the last confirmed value again, or none if
   nothing was read yet. A switch or a select cannot be set back to no value in ESPHome, so it takes no requested value
   until its setting was read once.
4. **After the acceptance, the first reading of that field ends it,** whatever the reading says. A reading that began
   before the acceptance does not, and neither does an update of another field of the device. The reading is the one the
   entity shows: while a heater's programme runs, a new comfort target ends with the next temperature in force, not with
   the comfort setpoint. An answer that the field has no value now is a reading too. A requested value that the confirmed
   one equals at the acceptance ends then: a heater that was never read takes an accepted command as confirmed
   ([ADR 0054](0054-heaters-are-read-back-over-the-private-register-protocol.md)), and a requested value that stayed
   would hide what a later command makes of the same field.
5. **A newer command takes the place of an older one.** The end of the older request then changes nothing.
6. **Only what was asked is shown.** The room temperature, the heating action and the values a mode brings with it are
   never guessed.
7. **`optimistic_state: false` switches it off,** as on a cover, for the whole entry with all its zones. The entities then
   behave as ADR 0054 and ADR 0143 say.

## Consequences

- A failed command is two state changes in Home Assistant, the requested value and the way back. An automation that
  triggers on a state change sees both.
- A heater that accepts a write and then answers no read keeps the requested value until its next reading. It accepted
  the value, so this is the better guess, as for a cover.
- Two entities that show the same value can differ until the read-back.
- When a new target is not accepted and a mode chosen after it is, the mode has carried that target: the card shows the
  old target until the status read that follows the command.
- The frames do not change, with the one exception of point 2: a mode chosen while a newer target still waits or has not
  been read back sends that target.

## Considered options

- **A prediction in the device record, as for covers.** Rejected: every heating field would need one, and the sensors and
  guards that read the record would have to tell the two apart.
- **Showing the value only where a command can wait.** Rejected: the same card would behave differently from one heater to
  the next.
- **Taking the value back only when a read-back fails.** Rejected: a write that was never sent has no read-back.
