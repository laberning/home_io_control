# ADR 0141: Radio work is never nested, and a heater write is a queued request

<!-- doxygen-label: adr0141 -->

**Status:** Accepted, amends [ADR 0013](0013-blocking-exchange-on-the-esphome-loop.md) and [ADR 0083](0083-heating-and-hot-water-live-in-their-own-collaborator.md); amended by [ADR 0142](0142-a-write-names-the-readings-it-changes-and-a-queued-step-can-carry-a-condition.md) (a step may carry a condition; a report carries its step); amended by [ADR 0143](0143-no-entity-runs-radio-work.md) (the last blocking methods leave the heating port; a newer request replaces only the device's last waiting write); the refusal's ending revised in place (a fault of the hub that ends as a failed exchange, handled in one place) · **Recorded:** 2026-11

## Context

[ADR 0013](0013-blocking-exchange-on-the-esphome-loop.md) runs every radio exchange as blocking
work on the ESPHome loop and names the operation queue as the concurrency model: one piece of radio
work at a time, started from the loop.

Two things did not follow that model.

**Nothing enforced it.** The rule held because every caller happened to start between two loop
passes. An ESPHome automation can run in the middle of an exchange: on a log line the exchange
writes, on a sensor value it publishes, or on the result of a hub action that was refused. Code
reached from such an automation started a second exchange inside the first.
[ADR 0138](0138-actions-and-events-are-also-reached-from-the-devices-own-automations.md) closed
this for the hub actions with a check in the one function that starts them. The exchange itself had
no such check.

**Heater entities did not use the queue.** A cover, light, switch or lock entity hands its command
to the queue, and the hub sends it when the radio is free. A heater or water heater entity called a
blocking method of the heating port from its own control handler and wrote the whole radio sequence
there: the read before a write, the write, the read-back and what to show after each
([ADR 0083](0083-heating-and-hot-water-live-in-their-own-collaborator.md) restates this from the
time heaters were write-only). So the hub had two ways of sending a device command, the second one
outside the queue's order and priority, and reachable from an automation inside an exchange.

## Considered options

1. **Refuse an exchange while one runs.** One check. A heater write from such an automation is
   dropped. The second way of sending stays.
2. **Run the entity's sequence on the next loop pass.** Nothing is dropped. The second way of
   sending stays, still outside the queue.
3. **Queue the entity's sequence as a callable.** All radio work then starts from the queue. The
   radio sequence stays written in the entity.
4. **Queue a request; the heater controller runs it.** The entity says what is wanted, as data.
   The collaborator that already owns the heater's reads and polls runs the sequence and reports.

## Decision

Option 1 as a rule of the hub, and option 4 as the way a heater is written to.

- **Radio work is never nested.** The hub answers one question, "is radio work running": its busy
  state, or a hub action in progress. The function every hub exchange starts from asks it and
  refuses when the answer is yes: nothing is sent, and one error line is logged. It restores the
  busy state it found. The hub actions and the LR1121 radio firmware update button ask the same
  question.
- **A refusal is a fault of the hub, handled in one place.** Radio work starts in three ways only.
  The loop runs a queued operation while the hub is not busy. A timer step of a running transfer
  read asks the same busy state first. A hub action calls into the hub, and an action is itself
  refused while radio work runs ([ADR 0143](0143-no-entity-runs-radio-work.md)). So no exchange is
  refused in normal operation, and the check is a safety net. When it does catch one, the hub's
  shared exchange bookkeeping ends it as a failed exchange before it counts anything: no exchange
  failure and no link health is charged to the device. Every caller then treats it like an exchange
  that got no answer, which includes the caller's own retry or poll backoff; no caller has an ending
  of its own for a refusal.
- **A heater write is a queued request.** The request is data: the device and the steps to write.
  A step names what it writes, a register of a heater or a reading of a water heater written
  through its row ([ADR 0110](0110-a-device-values-row-says-how-it-is-written-too.md)),
  and its value. It is a queue operation in the band of the control commands, ahead of waiting
  polls, and carries a ticket. A newer request that writes everything a waiting request of the same
  device writes replaces it in its place in the queue; one that writes only part of it is queued
  behind it, so nothing asked is lost. A waiting poll of that device is kept, because a heater's
  poll reads registers the write's read-back does not cover.
- **The heater controller runs it and reports.** `HeaterController` sends the steps in order through
  the functions the direct calls use, which log a step the heater did not acknowledge, then reads
  back each acknowledged register step marked for it, the step written last first. It reports each
  step's outcome by ticket and then that the request is done; a request that could not run reports
  its steps as not sent and is done; a request replaced in the queue is reported as dropped, so no
  entity waits for it. The entity updates what it shows from the reports and from the device's
  readings.
- **A value is shown once the heater accepted it,** as before. The entity's call returns at once,
  and the value appears when the queued write has run.

```mermaid
flowchart LR
    E["heater entity<br/><i>builds a request</i>"] --> Q["operation queue<br/><i>write request, ticket</i>"]
    Q --> C["HeaterController<br/><i>runs the steps</i>"]
    C --> X["hub exchange<br/><i>refuses while one runs</i>"]
    C -.->|"report by ticket"| E
    C -.->|"readings"| E
```

## Consequences

- An automation that runs inside an exchange cannot start a second one, whatever it calls. A queued
  command it gives is sent afterwards.
- A refused exchange in a log is a defect to report, and it reads to its caller like silence: a
  write that was refused is reported as not acknowledged.
- A heater write waits its turn like a cover command, ahead of polls, and two quick changes of the
  same value send only the last.
- Home Assistant shows the previous value for the moment between a command and the heater's
  acceptance, where the entity's call blocked for that time before.
- The entities that queue their writes hold no radio sequence: it is tested once, at the
  controller, and the entity tests need no radio.
- The blocking methods of the heating port remain for the entities that still call them, behind the
  refusal above. An entity that moves to the queue stops calling them.
- A host suite records, for every heater entity, the frames a command sends and the states the
  entity publishes, and holds across this change without edits: the same frames in the same order.
  A second test sets every kind of device entity from inside a running exchange and requires that
  no frame is sent inside it.
