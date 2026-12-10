# ADR 0140: A move at automation priority is an action of its own

<!-- doxygen-label: adr0140 -->

**Status:** Accepted, amended by [ADR 0156](0156-the-hub-asks-a-covers-motor-whether-automations-are-locked.md) (the hub now asks the motor for the lock) · **Recorded:** 2026-11

## Context

A command carries its priority in the ACEI byte. The hub sends a cover's moves at level 3, the level of a user's
command. A device that something has locked at a higher priority refuses a command at a lower one with
`PRIORITY_LOCKED`. The corpus shows it on a Somfy motor behind a wired Smoove Uno io A/M switch
(`somfy_smoove_am_exchange_priority_lock_sx1262`): with the switch on M a STOP at level 7 is refused with `FE 38`, at
level 2 it is taken. The status in the reply to a taken command is the same on A and on M, so the lock shows only in the answer to a
level-7 command.

That is what an automation needs. A sun or time schedule should leave a cover alone while someone has it on manual, and
the press of a button in the dashboard should still move it. The same cover entity receives both, and nothing in a
Home Assistant call tells the hub which one it is.

## Options considered

- **A YAML option that sends all of a cover's moves at level 7.** Rejected: the dashboard's move would be refused on
  manual too, although the user asked for it.
- **Poll the lock with a STOP at level 7.** Rejected: it spends air time on every cover for a state that matters only
  when an automation moves it, and a STOP stops a cover the hub does not know is moving.
- **A separate action for the automation's move** (chosen).

## Decision

- **`set_position_automatic` is a native API action** that moves a cover at level 7. The entity's own moves keep
  level 3.
- **The hub sends nothing to learn the lock.** `automation_lock: true` generates an Automation Locked binary sensor fed
  by the answers to that action and by heard flips of an A/M switch in the cover's `linked_remotes`.
- **The sensor says that automations are refused, not why.** A refusal at level 7 does not name what holds the lock: an
  A/M switch, a wind or rain sensor, or another controller. The corpus holds a refusal with no switch mentioned
  (`tilt_cover_exchange_priority_locked_error`). So the name is neutral.
- **Only a closed exchange says something** (`decisions::automation_lock_after()`): a reply frees the lock, a refusal
  for its priority sets it, and everything else keeps it. A device that challenged a command and never closed the
  exchange may never have had the hub's answer, so it neither moved nor refused.

## Consequences

- **An automation has to call the action.** One that uses `cover.set_cover_position` keeps moving a locked cover.
- **The sensor can be out of date**: it changes with the next answer or heard flip, and it has no state before the
  first one.
- **The level-7 position move is derived from the captured STOP.** It differs from the hub's normal move in the
  priority byte only.
- **One more operation in the queue**, and it is never merged with a tilt move, because the merged frame would go out
  at the normal priority.
