# ADR 0137: The native API is an optional link behind one collaborator

<!-- doxygen-label: adr0137 -->

**Status:** Accepted, amends [ADR 0006](0006-management-actions-as-native-api-actions.md) · amended by [ADR 0155](0155-a-queued-actions-result-waits-for-the-devices-answer.md) · **Recorded:** 2026-11

## Context

[ADR 0006](0006-management-actions-as-native-api-actions.md) exposes the hub-level operations as
native API actions and reports their results as an event. It made the native API a requirement:
the component depended on `api:`, the hub inherited the API's device class, and the build flags of
the API were always set. A configuration that reaches the hub over MQTT from a system other than
Home Assistant still had to carry the API ([issue #272](https://github.com/laberning/home_io_control/issues/272)).

The API had also grown into three places. The hub class inherited from it. The file that holds the
management operations held the adapter classes that register an action with the API server, and
its list of actions was written in the API's request type. Results and remote-press events
([ADR 0016](0016-sender-events-are-opt-in-by-allowlist.md)) were each sent from their own place,
straight to the API. Each operation had a wrapper that ran it and published its result, and three
one-way actions built and published their result themselves.

Making the API optional by guarding these places would have spread conditional compilation over
the hub, and a second way of starting actions or receiving events would have had to copy the list
of actions and the two sending places.

## Considered options

1. **Compile guards around the existing code.** Smallest change. The hub and the management
   operations stay written in API terms, and the next link repeats their structure.
2. **One collaborator owns the API; actions and events get one neutral entry and one neutral exit.**

## Decision

Option 2.

- **One way in.** `ManagementActions` describes its actions in one table that names no API type:
  the action's name, its argument names, whether it exists only with `diagnostic_probes: true`, and
  a call that takes the arguments as strings and returns the result. `run(name, args)` is the only
  place that starts an action: it finds the row, checks the argument count and the probe option,
  calls it and publishes the result. No operation publishes its own result.
- **One way out.** `HubEvents` is the hub's exit for an action result and a remote press. The hub
  emits an event kind with its fields once; listeners receive it. The field names are constants in
  one header, and each event's fields are built by one pure function.
- **One link.** `NativeApiLink` is the only code that includes or names the native API. It registers
  every row of the table as a Home Assistant action whose call is `run()`, and listens on
  `HubEvents`, sending an event while a client is connected. Without the API in the build it is
  empty: it reports that it is not available and does nothing.
- **Optional.** The component no longer depends on `api:`. Its build flags are set only when `api:`
  is in the configuration. The hub does not inherit from the API.

```mermaid
flowchart LR
    HA["Home Assistant action"] --> L["NativeApiLink<br/><i>only user of the API,<br/>empty without api:</i>"]
    L --> R["ManagementActions::run()<br/><i>one table of actions</i>"]
    R --> E["HubEvents<br/><i>one exit per event</i>"]
    S["Remote press<br/><i>allowlist, ADR 0016</i>"] --> E
    E --> L
    L --> EV["Home Assistant event"]
```

With `api:` nothing changes for a user: the same action names and arguments, the same two events
with the same fields, nothing sent while no client is connected, and the probe actions registered
only with `diagnostic_probes: true`. The allowlist of ADR 0016 stays in front of the remote-press
event.

## Consequences

- A configuration without `api:` builds. Until another link exists, such a hub can start a
  management action only where an entity does it (the Scan Paired Devices button), and nothing
  receives a result or a remote press; the result of an action is still logged. The hub says so
  once, when its radio has started.
- A further link (one that starts actions or receives events by another route) is a second caller of
  `run()` and a second listener. It adds no list of actions and no sending place, and the existing
  link is not changed for it.
- The include check allows only the link to reach the API headers, so the API cannot grow back into
  the hub or the operations.
- The host tests run every row of the table through the API and through `run()` and compare the
  results, so a new action is covered without a new test. The fast check also builds and links the
  whole component without the API's flags and tests the empty link there.
- The host build defines the API's flags as before; without them the link compiles to its empty
  form and the action tests would cover less than they appear to.
