# ADR 0139: The first unconfirmed movement command after a reboot is re-sent too

<!-- doxygen-label: adr0139 -->

**Status:** Proposed, amends [ADR 0043](0043-an-unconfirmed-movement-command-is-resent-once-to-a-device-that-normally-confirms.md) · **Recorded:** 2026-11

## Context

[ADR 0043](0043-an-unconfirmed-movement-command-is-resent-once-to-a-device-that-normally-confirms.md) re-sends a
movement command (`CMD_EXECUTE`) once when the device challenged it and never closed the exchange, but only to a
device the hub has seen close an EXECUTE exchange with a reply since boot. It accepted one gap in return for
keeping no device list: "The first command to each device after a reboot is not protected."

That gap showed on a real installation. A Home Assistant schedule sent six automatic close commands to Somfy
roller-shutter motors back to back, about six hours after the hub had rebooted. None of the six motors had
received a command from the hub since the reboot. No hub log of the burst exists; the Home Assistant history
shows four covers reporting movement within seconds and two that never moved, with no issue shown on either. A
sensor that the firmware of that day turned off for every EXECUTE that ended accepted went off for all six within
1.5 s. Sent on its own the same evening, the same command to one of the two motors was challenged, closed with a
reply, and moved the shutter (hub log in pull request #273).

What happened on the air is inferred from that: all six motors challenged their command and counted as accepted,
and the two that stayed put never sent the closing reply. The one sent the command again did close it, so the
challenge answers to both were most likely lost in the burst, which is the fault ADR 0043 exists to repair. The
hub had not learned yet that the motors confirm.

A schedule is the case where this matters most. It sends many commands at once, often hours after an update or a
power cut rebooted the hub, and nobody watches the shutters when it runs.

## Options considered

- **Keep ADR 0043 as it is.** Rejected: the cost falls on the commands people rely on most and notice least.
- **Store which devices confirm.** Rejected for the same reason as in ADR 0043: the hub persists nothing it can
  learn again ([ADR 0018](0018-yaml-is-the-source-of-truth-hub-persists-nothing.md)).
- **Verify with the confirmation poll, then re-send.** Rejected for the reasons ADR 0043 gives: a per-command
  rule for "took effect", and a poll lost under the same conditions as the reply.
- **Treat a device nothing is known about as one that may confirm, and learn the opposite** (chosen).

## Decision

- **A device starts unknown.** Since boot it has neither closed an EXECUTE exchange with a reply
  (`IoDevice::confirms_execute`) nor left one unanswered (`IoDevice::left_execute_unanswered`).
- **An unknown device gets the re-send**, on the same terms as a device that confirms: a repeatable command
  only, at most once, after the longer gap, inside the exchange budget
  (`decisions::execute_target_may_confirm()`, `decisions::retry_after_unconfirmed_accept_is_safe()`).
- **Only an unanswered re-send marks the device** (`detail::record_exchange_outcome()`):
  `left_execute_unanswered` is set when the device is not known to confirm and the exchange sent its EXECUTE
  again (`ExchangeEngine::DebugInfo::execute_resent`) and still ended unconfirmed. It gets no re-send from then
  on, as before ADR 0139. An EXECUTE that had no re-send marks nothing: a favourite or vent command is never
  repeated, and a re-send can be skipped when it does not fit the exchange budget or finds no free channel. One
  lost reply there says nothing about the device and must not take the protection away from its next movement.
- **A reply wins.** Once the device closes an EXECUTE exchange, `confirms_execute` is set and the device gets
  the re-send again, whatever `left_execute_unanswered` says. Both flags live in RAM only.
- **A destination the hub has no record of** still gets no re-send.

## Consequences

- **The first command to each device after a reboot is protected** against a lost challenge answer, like every
  later one.
- **A device that never closes its EXECUTE exchanges gets one extra copy, once per boot**: about 1.3 s more of
  the blocked loop and one more exchange of airtime, on its first command. Every command this applies to names
  an absolute target, so the copy changes nothing on a device that already acted. For a `low_power` device the
  extra copy also repeats the long wake-up preamble, so its first command costs that much more.
- **A device that confirms but lost both copies of its first command** is marked as one that does not confirm,
  until its next reply. Until then its unconfirmed commands are not re-sent, which is the behaviour before this
  decision.
- **Proposed until shown on hardware**: a first command after a reboot whose closing reply is lost, and whether
  the re-send moves the motor. A burst of eleven first commands right after a reboot lost no reply and needed no
  re-send (log in pull request #273).
