# ADR 0136: A generated entity declares every ID it needs, and is created in one place

<!-- doxygen-label: adr0136 -->

**Status:** Accepted, amends [ADR 0009](0009-companion-entity-ids-declared-at-schema-time.md) · **Recorded:** 2026-11

## Context

[ADR 0009](0009-companion-entity-ids-declared-at-schema-time.md) declares the ID of every entity the
component generates while the configuration is validated, because ESPHome names IDs and counts
components once, at the end of validation. It covers one ID per entity.

An entity can need more than one. With `mqtt:` in the configuration, ESPHome's schema of every
entity kind adds an `mqtt_id`: the ID of the component that publishes the entity to the broker. The
component runs that schema only while the code is generated, so the `mqtt_id` is born after the IDs
were named and counted. It has no name and is not counted, and the build stops with "Component ID
was not declared to inherit from Component". Every generated entity is affected: the companions of a
device entity, the hub's own buttons, switches and text sensors, the tuning entities, the one-way
controller entities and the LR1121 update entities
([issue #272](https://github.com/laberning/home_io_control/issues/272)). No test configuration had
an `mqtt:` block, so nothing showed it.

Those five groups of entities are built by five codegen modules. Each repeated the same steps: run
the entity's schema over a small dictionary, create the entity, register it as a component, bind it
to the hub. A rule that has to hold for every generated entity had five homes.

The same report showed a second gap. ESPHome's binary sensor passes its first value to its listeners
only when `trigger_on_initial_state` is set, and the MQTT part is a listener. A value that arrives
after the broker connection is therefore not published until it changes. A user can set the option
on a binary sensor they write; a generated one gives them no place to do so.

## Considered options

1. **A hand-kept list of MQTT classes**, one per entity kind, used to declare the extra ID next to
   each companion ID. It fixes the entities of today. It is a second copy of a table ESPHome owns,
   and it has to be repeated in every module that generates entities.
2. **Validate each generated entity's whole configuration during validation** and keep the result in
   the parent's configuration. ESPHome would then find every ID itself. It moves the entity's name,
   options and sub-device handling into the validators of every platform, a large change to tables
   that work.
3. **One function declares the IDs, and reads the MQTT class from ESPHome's own schema.** The entity
   tables keep their shape.

## Decision

Option 3. One codegen module, `generated_entities.py`, owns both halves of a generated entity:

- **Declaring.** `declare_generated_entity()` declares the entity's ID during validation, and with
  `mqtt` loaded also the ID of its MQTT part, named `<entity id>_mqtt`. The class of that part is read
  from ESPHome's schema of the entity's kind, never written down here. The kind is found from the
  entity's class through one list of the ESPHome entity kinds the component generates. A class of no
  listed kind is a programming error and stops validation.
- **Creating.** `create_generated_entity()` runs the entity's schema, hands it the declared IDs,
  creates the entity, registers it as a component and binds it to its parent. Every module that
  generates entities calls it and builds no entity configuration itself.

A generated entity whose schema offers `trigger_on_initial_state` gets it set. The decision is taken
from what the schema offers, not from a list of entity kinds.

```mermaid
flowchart TB
    T["Entity tables of the five codegen modules"]
    D["declare_generated_entity()<br/><i>entity ID, and the MQTT ID with mqtt:</i>"]
    F(["IDs named, components counted"])
    C["create_generated_entity()<br/><i>schema takes the declared IDs</i>"]
    E["Entity and its MQTT part registered"]

    T --> D --> F --> C --> E
```

Entities the user writes in YAML, including nested ones such as a water heater's sensors, are
validated by ESPHome as a whole and need none of this.

## Consequences

- A configuration with `mqtt:` builds, and every generated entity is published to the broker.
- A new generated entity cannot miss the rule: there is one way to declare it and one way to create
  it. The codegen tests fail when a module runs an entity schema during code generation by itself.
- A new entity *kind* (one the component has not generated before) needs one row in the list of
  kinds. Forgetting it stops validation with the class name.
- The codegen tests generate the code of a configuration with `mqtt:` and compare, per entity kind,
  the number of entities with the number of MQTT parts. A configuration with `mqtt:` is compiled with
  the other test configurations.
- The names of the MQTT IDs follow the entity IDs, which are stable; they appear only in generated
  code.
- Generated binary sensors report their first value to every listener. They carry no user
  automations, so nothing else observes the difference.
- A further ID that ESPHome's entity schemas may add for another integration is handled in the same
  function, the same way.
