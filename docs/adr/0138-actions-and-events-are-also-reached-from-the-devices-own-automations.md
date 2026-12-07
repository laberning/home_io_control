# ADR 0138: Actions and events are also reached from the device's own automations

<!-- doxygen-label: adr0138 -->

**Status:** Accepted, amends [ADR 0006](0006-management-actions-as-native-api-actions.md) and [ADR 0016](0016-sender-events-are-opt-in-by-allowlist.md) · amended by [ADR 0155](0155-a-queued-actions-result-waits-for-the-devices-answer.md) · **Recorded:** 2026-11

## Context

[ADR 0006](0006-management-actions-as-native-api-actions.md) makes the hub-level operations native
API actions and reports their results as a Home Assistant event.
[ADR 0016](0016-sender-events-are-opt-in-by-allowlist.md) reports the press of an allowlisted
remote as a Home Assistant event. Both therefore exist only for Home Assistant. A hub reached over
MQTT from another home automation system can neither rename a device, pair one by its ID or pull a
key, nor learn that a remote was pressed
([issue #272](https://github.com/laberning/home_io_control/issues/272)).

[ADR 0137](0137-the-native-api-is-an-optional-link-behind-one-collaborator.md) prepared the ground:
every action starts through one function from one table, and every result and remote press leaves
through one exit that listeners attach to. The native API is one caller and one listener.

## Considered options

1. **Fixed MQTT topics built into the component**: a command topic per action and a state topic
   per event. Nothing for the user to write. It is a second public interface with its own names,
   payload format and compatibility promise, and it serves MQTT only.
2. **ESPHome automation actions and triggers.** The user connects them to MQTT, or to anything else
   the device offers, with ESPHome's own automations.

## Decision

Option 2.

- **Actions.** Every management action is also an ESPHome automation action named
  `home_io_control.<action>`, with the same argument names as the Home Assistant action. Arguments
  are strings, fixed or computed, and are parsed and checked by the same code. The automation
  action calls the one function that starts an action; it adds no checks of its own. The probe
  actions exist in YAML regardless of `diagnostic_probes:` and are refused when they run without
  it, by the probes' own check.
- **Events.** The hub has two triggers, `on_action_result:` and `on_sender_event:`. Each is a
  listener on the hub's event exit and hands the automation `data`, the map of all fields exactly
  as the Home Assistant event carries them, plus the few fields most automations test as named
  variables. They run whether or not a Home Assistant client is connected, and in a build without
  the native API.
- **The allowlist is unchanged.** `on_sender_event:` runs only for a sender named in
  `exposed_senders`, for the reason ADR 0016 gives; the check sits in front of the event exit, so
  no listener can bypass it.
- **An example, not an interface.** The repository ships one example file that connects every
  action and both events to MQTT topics, for users to include and change. Its topic names are the
  example's, not a promise of the component.

```mermaid
flowchart LR
    HA["Home Assistant action"] --> R["one function<br/>starts every action"]
    AU["automation action<br/><i>home_io_control.&lt;action&gt;</i>"] --> R
    R --> X["event exit"]
    S["remote press<br/><i>allowlist first</i>"] --> X
    X --> EV["Home Assistant event"]
    X --> TR["on_action_result:<br/>on_sender_event:"]
```

The Python list of actions that the automation actions are generated from mirrors the C++ table
and is checked against it.

## Consequences

- A hub without `api:` offers every management action and both events. With `api:` nothing changes
  for Home Assistant, and both ways work side by side.
- The two ways cannot drift apart unnoticed: the host tests run every action of the table once as
  a Home Assistant action and once as an automation action and compare the results, and compare
  what the Home Assistant event and the trigger receive for every event kind. A new action or event
  kind is covered without a new test.
- A new field of an event appears in `data` without changing a trigger's variables. A field that
  should become a named variable is a change to the trigger and to users' automations that name it.
- A new action is a row in the C++ table and a row in the Python mirror; the sync test fails when
  one is missing. The same test requires the action's section in the actions page and its block in
  the example file.
- An automation can run in the middle of a radio exchange, for example one attached to a log line
  or to an entity state the exchange publishes. Radio work blocks the loop and cannot be nested
  ([ADR 0013](0013-blocking-exchange-on-the-esphome-loop.md)), so the one function that starts an
  action refuses it while an exchange or another action is running, with a result that says so.
  The triggers themselves run with no exchange in progress: an action started from
  `on_sender_event:` or `on_action_result:` runs.
- An `on_action_result:` automation that starts an action for every result never stops; it has to
  test which action the result belongs to. The actions page says so.
- MQTT users write, or include, the automations that connect topics to actions. That is the cost of
  not owning a topic layout.
