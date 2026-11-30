## @file
## @brief The one place that declares and creates the ESPHome entities the component generates (ADR 0136).
## @ingroup hioc_codegen
##
## Companions of a device entity, the hub's own buttons, switches and text sensors, the tuning numbers and
## selects, the one-way controller entities and the LR1121 update entities are created by code, not written in
## YAML. Two steps hold for every one of them, and this module is where both live:
##
## - declare_generated_entity() runs during validation. It declares the entity's ID and, with `mqtt:` in the
##   configuration, the ID of its MQTT part, because ESPHome names IDs and counts components once, at the end of
##   validation (ADR 0009).
## - create_generated_entity() runs in to_code(). It runs the entity's ESPHome schema over the declared IDs, creates
##   the entity, registers it as a component and binds it to its parent.
##
## No other module runs an entity schema while the code is generated; tests/python/run_tests.py checks that.
## A leaf module: it imports no other module of this component.

from dataclasses import dataclass
from typing import Callable

import esphome.codegen as cg
import esphome.config_validation as cv
# Aliased so they cannot be mistaken for this package's own platform modules (see hub_names.py).
from esphome.components import binary_sensor as binary_sensor_component
from esphome.components import button as button_component
from esphome.components import cover as cover_component
from esphome.components import light as light_component
from esphome.components import number as number_component
from esphome.components import select as select_component
from esphome.components import sensor as sensor_component
from esphome.components import switch as switch_component
from esphome.components import text_sensor as text_sensor_component
from esphome.const import CONF_ID, CONF_MQTT_ID
from esphome.core import CORE, ID

## ESPHome's name of the option that makes an entity report its first value to its listeners.
CONF_TRIGGER_ON_INITIAL_STATE = "trigger_on_initial_state"

# === The entity kinds ===


@dataclass(frozen=True)
class EntityKind:
    """One kind of ESPHome entity the component generates.

    `base_class` is the ESPHome class every entity of the kind inherits from; `schema` builds the kind's ESPHome
    schema for an entity class. The schema carries the kind's MQTT part, so the MQTT class is never written down
    here.
    """

    name: str
    base_class: object
    schema: Callable


def _light_schema(entity_class):
    """The light schema; the type only decides the light's colour modes, which a lookup of its MQTT part ignores."""
    return light_component.light_schema(entity_class, light_component.LightType.BINARY)


## The nine kinds of entity the component generates. A new kind is a new row; a class of no row stops validation.
ENTITY_KINDS = (
    EntityKind("binary_sensor", binary_sensor_component.BinarySensor, binary_sensor_component.binary_sensor_schema),
    EntityKind("button", button_component.Button, button_component.button_schema),
    EntityKind("cover", cover_component.Cover, cover_component.cover_schema),
    EntityKind("light", light_component.LightState, _light_schema),
    EntityKind("number", number_component.Number, number_component.number_schema),
    EntityKind("select", select_component.Select, select_component.select_schema),
    EntityKind("sensor", sensor_component.Sensor, sensor_component.sensor_schema),
    EntityKind("switch", switch_component.Switch, switch_component.switch_schema),
    EntityKind("text_sensor", text_sensor_component.TextSensor, text_sensor_component.text_sensor_schema),
)


def entity_kind(entity_class):
    """The ENTITY_KINDS row whose ESPHome base class `entity_class` inherits from.

    @raises ValueError for a class of no listed kind: a programming error (a new kind needs its row), not a
            mistake in the user's configuration.
    """
    for kind in ENTITY_KINDS:
        if entity_class.inherits_from(kind.base_class):
            return kind
    raise ValueError(f"{entity_class} is of no entity kind in generated_entities.ENTITY_KINDS; add its kind there")


# === Declaring: validation time ===


def mqtt_id_key(id_key):
    """The config key the declared MQTT ID of the entity kept under `id_key` is kept under."""
    return f"{id_key}_mqtt"


def mqtt_loaded():
    """True when the configuration has `mqtt:`, so every ESPHome entity schema asks for an `mqtt_id`."""
    return "mqtt" in CORE.loaded_integrations


def declare_generated_entity(config, id_key, entity_id, entity_class):
    """Declare a generated entity's IDs during schema validation and keep them in `config`.

    The entity's ID, named `entity_id`, goes under `id_key`. With `mqtt:` loaded the ID of its MQTT part, named
    `<entity_id>_mqtt`, goes under mqtt_id_key(id_key); its class comes from ESPHome's own schema of the entity's
    kind. See the file header for why this cannot wait for to_code(). Returns `config`.
    """
    kind = entity_kind(entity_class)
    config[id_key] = ID(entity_id, is_declaration=True, type=entity_class)
    if mqtt_loaded():
        mqtt_class = kind.schema(entity_class).schema[CONF_MQTT_ID](None).type
        config[mqtt_id_key(id_key)] = ID(f"{entity_id}_mqtt", is_declaration=True, type=mqtt_class)
    return config


# === Creating: code generation time ===


async def create_generated_entity(config, id_key, parent, *, schema, new_entity, values, new_args=(), **new_kwargs):
    """Create one generated entity from the IDs declared under `id_key` in `config`; return it.

    The entity's ESPHome `schema`, extended with `cv.COMPONENT_SCHEMA`, runs over `{id, **values}` so the config
    carries the defaults that `new_entity()` and `register_component()` need. The declared MQTT ID is passed in, and
    an entity whose schema offers `trigger_on_initial_state` reports its first value (a binary sensor's MQTT part is
    a listener, and a reading that arrives after the broker connection would otherwise not be published until it
    changes). `new_entity` is the kind's `new_<kind>()` coroutine and receives `new_args` and `new_kwargs`; the
    entity is registered as a component and, when `parent` is given, bound to it with `set_parent()`. The caller
    adds its own setters to the returned entity.
    """
    entity_schema = schema.extend(cv.COMPONENT_SCHEMA)
    entity_values = {CONF_ID: config[id_key], **values}
    if mqtt_id_key(id_key) in config:
        entity_values[CONF_MQTT_ID] = config[mqtt_id_key(id_key)]
    if CONF_TRIGGER_ON_INITIAL_STATE in entity_schema.schema:
        entity_values.setdefault(CONF_TRIGGER_ON_INITIAL_STATE, True)
    entity_config = entity_schema(entity_values)
    entity = await new_entity(entity_config, *new_args, **new_kwargs)
    await cg.register_component(entity, entity_config)
    if parent is not None:
        cg.add(entity.set_parent(parent))
    return entity
