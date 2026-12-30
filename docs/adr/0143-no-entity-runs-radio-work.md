# ADR 0143: No entity runs radio work

<!-- doxygen-label: adr0143 -->

**Status:** Accepted, amends [ADR 0083](0083-heating-and-hot-water-live-in-their-own-collaborator.md), [ADR 0141](0141-radio-work-is-never-nested-and-a-heater-write-is-a-queued-request.md) and [ADR 0142](0142-a-write-names-the-readings-it-changes-and-a-queued-step-can-carry-a-condition.md); amended by [ADR 0178](0178-a-command-to-a-unit-with-busy-thermostats-waits-in-the-queue-and-is-tried-again.md), [ADR 0179](0179-a-heater-entity-shows-a-requested-value-until-the-device-answers.md) · **Recorded:** 2026-11

## Context

[ADR 0141](0141-radio-work-is-never-nested-and-a-heater-write-is-a-queued-request.md) made a heater
write a queued request that the heater controller runs, and moved the heater's simple controls and
the water heater onto it. One entity still sent by itself: the climate entity. For every field of a
call (mode, custom preset, preset, target) it asked the heater what it runs, planned the write from
the answer, sent it, updated its card at the moment the heater accepted, and decided what to show
after the read-back. The two calls it used were the last methods of the heating port that block on
the radio, kept "for the entities that still call them".

Its sequence differs from a simple write in three ways. The write is planned from what the heater
answers, so it cannot be decided when the call arrives. The entity needs two moments of a write:
when the heater accepted it, before the read-back, and when the write is over. And each field is
read back before the next one is planned, because the next plan rests on what this one stored.

## Decision

1. **A climate field is a step of a queued request.** The step carries what the user asked for: a
   mode, a preset or a target. It carries no plan. One call is one request with up to four steps, in
   the order mode, custom preset, preset, target. A mode carries the target the card shows at the
   call; a custom preset is carried as the profile's own entry, which lives as long as the firmware.
2. **The heater controller runs a climate step as one sequence:** the read of what the heater runs
   where the request needs it, the plan (the pure planning function, on what the hub then knows of
   the device), the write, the read-back, and the read of the temperature in force where the write
   started the programme. The next step starts when this one is over. The plan is made with the
   device record's profile, and the report carries that profile with the plan, so the card applies
   the command with the profile whose presets the plan names.
3. **A request that plans no write sends nothing.** The controller logs why, and reports the step as
   not sent. The card stays as it was.
4. **Every step is reported at two moments, whatever its kind:** when its write was accepted or not,
   and when it is over. The first carries the step and, for a climate step, the plan made for it and
   the profile it was made with, so the entity updates its card from the command exactly then. An
   entity uses the moments it needs.
5. **A report says what happened, not why.** The controller logs the reason a step was not sent; the
   report carries none.
6. **Queued writes of one device keep their order.** A newer request replaces a waiting one only
   when that one is the device's last waiting write and the newer one writes everything it writes;
   two climate steps write the same thing when they set the same field, and a custom preset and a
   standard preset are two fields. Any other request is queued behind the ones that wait. A step
   whose effect depends on the steps before it (a target that is planned from the mode, a water
   heater's target after its mode) therefore meets the state the user left for it. This replaces the
   rule of [ADR 0141](0141-radio-work-is-never-nested-and-a-heater-write-is-a-queued-request.md),
   which put the newer request in the place of any waiting one it covered.
7. **A report names the entity that asked.** A request carries who queued it, and every report of
   that request carries it back. An entity takes the reports that are its own and counts its
   requests that are not over yet; it keeps no list of them, so no number of waiting requests is too
   many.
8. **The heating port has no method that runs radio work.** An entity can ask for a write, follow
   its reports, and read facts the hub already holds. The `heating_control` action keeps running
   inside the action, which holds the radio by itself, and calls the controller's functions.

```mermaid
flowchart LR
    E["climate entity<br/><i>fields as steps of one request</i>"] --> R["read what the heater runs"]
    R --> P["plan<br/><i>pure</i>"]
    P --> W["write"]
    W --> B["read back,<br/>temperature in force"]
    W -.->|"accepted: card from the command"| E2["climate entity"]
    B -.->|"over, then done: publish"| E2
    P -.->|"no write: logged, reported not sent"| E2
```

## Consequences

- An entity has one way of sending a device command: it queues, and the hub sends when the radio
  is free. A new entity cannot send by itself, because the port offers nothing to send with. The
  hub's methods that run an exchange at once (setting a position, switching a light, a switch or a
  lock, reading a status, a reading or a name, pairing, pulling a key, the recorded exchange of the
  `read_object` probe, the one-way transmitter) are not public: the operation queue's dispatcher
  and the calls the hub builds for its collaborators are their only callers, and the queued forms
  (`queue_*`, `send_oneway_*`) are the public way in. The hub has no `send_heating_command()` and
  no `read_heating_register()`; the `heating_control` action calls the heater controller through
  the hub's calls. A compile-time test holds each direct method out of the public part, and a
  second test lists every public method of the hub with what it may do (set up from the
  configuration, read, change state, queue, start radio work behind the busy question, bench
  tooling) and fails for one that is not listed.
- The management actions hold no pointer to the hub. The hub hands them a struct of calls
  (`ManagementActionsHub`), as it does the heater controller, the transfer reader and the probes,
  and the include check keeps `management_actions.cpp` away from `hub_core.h`. An action that
  needs an exchange's result for its own result event (the rename's read-back, `heating_control`,
  `pair_device`, `pull_key`, the `read_object` probe) runs it through these calls inside the
  action, which is its own radio work and is not refused as nested.
- A YAML lambda that calls one of the direct methods stops compiling, with the compiler naming the
  method. These calls were never documented. Each has a queued form or an action to use instead:
  `queue_set_device_position()` and its siblings for a command, `queue_request_device_status()`,
  `queue_request_device_reading()` and `queue_request_device_name()` for a read,
  `queue_discover_and_pair()` for pairing, `send_oneway_*()` for a 1W command, and the actions
  `pair_device`, `pull_key`, `heating_control` and `oneway_set_sequence` for the rest.
  `get_radio()` and `set_radio_test_mode()` stay public as bench tooling for a hub whose loop is
  suspended (the loopback and bench configurations); they are not a device command.
- The refusal of [ADR 0141](0141-radio-work-is-never-nested-and-a-heater-write-is-a-queued-request.md)
  stays as the net for the calls the hub makes itself and for an action's own exchanges.
- The frames a climate command sends do not change: the same reads and writes in the same order
  for every profile, held by the frame-sequence suite, which was extended on the earlier code for
  every branch of the climate write path before any of it moved. This holds as long as the device
  record holds the kind the entity declares; where a pairing replaced it, the plan follows the
  record.
- Two quick changes of the same value send only the last when nothing else of that device waits
  after the first; otherwise both are sent, in the order they were given.
- Home Assistant shows the previous values for the moment between a command and the heater's
  acceptance, as for the other heater entities.
- The climate entity keeps its card and the pure functions that say what the card shows. It holds
  no radio sequence, and its tests need no radio.
- A refused exchange can no longer come from an entity. The refusal of
  [ADR 0141](0141-radio-work-is-never-nested-and-a-heater-write-is-a-queued-request.md) stays as the
  net under everything else that can ask for an exchange.
