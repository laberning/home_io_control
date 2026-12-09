# ADR 0142: A write names the readings it changes, and a queued step can carry a condition

<!-- doxygen-label: adr0142 -->

**Status:** Accepted, amends [ADR 0110](0110-a-device-values-row-says-how-it-is-written-too.md) and [ADR 0141](0141-radio-work-is-never-nested-and-a-heater-write-is-a-queued-request.md); amended by [ADR 0143](0143-no-entity-runs-radio-work.md) (every step is reported at two moments; a report carries no reason and names the entity that asked, and an entity counts its open requests instead of keeping their tickets) · **Recorded:** 2026-11

## Context

[ADR 0141](0141-radio-work-is-never-nested-and-a-heater-write-is-a-queued-request.md) made a heater
write a queued request of steps that the heater controller runs and reports. Moving the water
heater entity onto it showed three things the request and the value rows could not say.

**A write can change another reading.** A water heater chooses its own target in automatic mode
and holds its manual one otherwise, so writing the mode changes the target. The hub therefore
reads the target right after a mode write.
[ADR 0110](0110-a-device-values-row-says-how-it-is-written-too.md) lets a row say how its value is
written and has the hub read the row's own read side again afterwards, and nothing more. The read
of the target lived in a function of its own, which the controller had to reach by treating the
mode as a special case next to the one door for writing a value.

**A step can depend on the steps before it.** A water heater takes no target while it is away or
in automatic mode, and whether it is in automatic mode is only known after the mode step of the
same request has run. A request of unconditional steps cannot say that; the entity used to decide
it between two blocking writes.

**An entity followed only its latest request.** Two requests of one entity can wait in the queue,
because a newer request replaces a waiting one only when it writes everything the waiting one
writes. An entity that remembers one ticket and what it asked for loses the reports of the other.

## Decision

1. **A row's write side may name the readings its write changes.** After an accepted write the hub
   reads the row's own read side again, as before, and then the read side of each reading the row
   names. A write side still carries no read-back of its own: it names readings, and each of those
   is read the way its own row says. The water heater's mode names its target. Every value is
   written through the one door, with no reading treated specially. A named reading that comes
   through a data transfer (ADR 0152) is read only when the device has a schedule for it: with no
   entity to show it, the read would only hold the device's transport and refuse the next write.
2. **A step of a queued request may carry a condition.** The heater controller judges it right
   before the step, on what the earlier steps stored, with a pure function. A step whose condition
   fails is not sent, is logged, and is reported as not sent with its reason. The one condition so
   far: a water heater's target is sent only while the heater takes one, which it does not while
   away (the request's own away step, or else what the heater reports) or in automatic mode.
3. **A report carries the step it is about, and an entity follows every request of its own.** A
   step report names what was written and its value, so the entity shows a commanded value from the
   report and keeps no copy of what it asked for. An entity follows each of its requests from the
   ticket it got until that request is done or dropped.

```mermaid
flowchart LR
    S["step: write mode"] --> W["write the value<br/><i>the one door</i>"]
    W --> R1["read the mode's own row again"]
    R1 --> R2["read each reading the row names<br/><i>the target</i>"]
    R2 --> C{"next step's condition<br/><i>does the heater take a target now?</i>"}
    C -->|yes| T["step: write target"]
    C -.->|no| N["not sent, logged,<br/>reported with its reason"]
```

## Consequences

- The frames of a water heater command do not change: the same writes and the same reads, in the
  same order. What changes is where the rule is written.
- A new value whose write changes another reading is one more name in its row, with no new code in
  the controller.
- A new condition is a new value of the condition and a pure function with its own tests. The
  queue does not know conditions; it only carries them.
- An entity needs no memory of its requests beyond their tickets, and two quick commands of one
  entity are both followed to their end.
- A request that is replaced in the queue is reported as dropped; an entity that follows several
  requests drops that one and keeps the others.
