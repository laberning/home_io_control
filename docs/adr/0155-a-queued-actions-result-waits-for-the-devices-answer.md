# ADR 0155: A queued action's result waits for the device's answer

<!-- doxygen-label: adr0155 -->

**Status:** Accepted, amends [ADR 0137](0137-the-native-api-is-an-optional-link-behind-one-collaborator.md) and [ADR 0138](0138-actions-and-events-are-also-reached-from-the-devices-own-automations.md) · **Recorded:** 2026-12

## Context

A hub action publishes one result through the hub's events, which reach Home Assistant and the `on_action_result:`
trigger (ADR 0137, ADR 0138). Most actions run their radio work at once, so their result says what the device did.
Five do not: `force_open_device`, `open_in_rain_device`, `set_position_automatic`, `set_favorite_position` and
`clear_favorite_position` queue a command and answer "queued" before the device has seen it. An automation that waits
for the result cannot tell a window that kept its rain lock from one that opened.

The operation queue already hands out tickets for one-way commands and heater writes and reports them by ticket
([ADR 0141](0141-radio-work-is-never-nested-and-a-heater-write-is-a-queued-request.md),
[ADR 0143](0143-no-entity-runs-radio-work.md)). Cover operations carry none.

## Decision

- **Every action call publishes exactly one result**, and it says what is known when it is published. A refusal
  before anything is queued is published at once, as before.
- **A queued action's result waits for the device's answer.** The queue gives the cover operations a ticket from the
  same counter; the operation reports its outcome by ticket when it finishes (taken, unconfirmed, limited, refused with
  the result code, no answer, not sent), and an operation removed from the queue without running reports that it was
  dropped. The action's result is published from that report: `success` when the device took the command,
  `verified` only for an answered exchange, the result code of a refusal.
- **A device that kept to a limit of its own did not take the command.** A normal reply to an `EXECUTE` that carries
  result code 9 (parameter limitation adjustment) is an outcome of its own, "limited": the device answered, so it is
  no refusal, and it did not do what the command asked, so the result has `success: false` and `verified: false`. The
  result carries the code under the number a refusal uses for it (`0x48`), so both kinds of reply name one table.
  Only code 9 does this: a reply with code 10 says the device adjusted a value and ran the command. For everything
  but the action's result a limited reply counts as a reply: the cover entity's path, the automation lock (the
  device accepted the priority) and a heater write see it as taken. `open_in_rain_device` sends no move after an
  allowance that the window answered this way.
- **One mechanism serves every queued action.** Tickets, one report type, and one place in `ManagementActions` that
  turns a report into the result; a new action that queues work names its operation and gets the rest.
- **No new event kind.** The late result travels the same way as every other result.
- Entities keep their own state path; the tickets do not change how a cover entity shows a command.

## Consequences

- An automation can react to a refusal and to a device that kept to its limit. A VELUX INTEGRA CVP 060090 window
  under its rain protection answers an open at raised priority with a normal reply that carries result code 9 and
  stays closed ([issue #272](https://github.com/laberning/home_io_control/issues/272)); `force_open_device` then
  reports `success: false` with that code.
- A queued action's result arrives when the command has run, usually a second or two after the call, later if the
  queue is busy. Nothing survives a reboot, so a result promised before a reboot is not published after it.
- `ManagementActions` holds the results of queued actions until their reports arrive; an operation that never runs
  still answers, as dropped.

## Considered options

- **Two results per call (queued, then the device's answer).** Rejected: an automation would have to tell the two
  apart, and "one call, one result" is simpler to use and to test.
- **Per-action callbacks.** Rejected: five copies of the same wiring, and every future queued action would add one.
