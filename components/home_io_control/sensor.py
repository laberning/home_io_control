## @file
## @brief ESPHome sensor platform schema and code generation: the entry that declares a sensor-only device.
## @ingroup hioc_codegen
##
## A device that keeps its values in data objects (a heat pump's energy counters) has no cover, light or climate
## entry to declare it. This platform is its entry: `platform: home_io_control` with an `io_device_id:` and the
## reading keys its kind offers (the numeric readings of DEVICE_READINGS in hub_validators.py whose platform is `sensor`,
## through platform_common.reading_keys_schema()), read every `update_interval`. The entry's own sensor shows
## nothing and is marked internal; Home Assistant sees the readings and the companion diagnostics. The readings,
## settings and card of a zone are written in an item of `zones:` (sensor_zones.py, ADR 0176). A zone of an Atlantic
## boiler also takes `climate:`, its card (IOHomeBoilerClimate, ADR 0172); its row in optional_keys.py says which kind
## takes it.
## Shared device-binding logic lives in platform_common.py; only sensor-specific construction stays here.

import functools

import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.components import climate, sensor
from esphome.const import CONF_ID, CONF_INTERNAL, CONF_UPDATE_INTERVAL

from . import home_io_control_ns
from .hub_validators import DEVICE_READINGS, inherit_device_into_nested, validate_device_reading_interval
from .platform_common import (
    SENSOR_PLATFORM,
    DeviceReading,
    create_companion_sensors,
    create_user_companion,
    inject_companion_sensor_ids,
    nested_companion_keys,
    platform_schema_extension,
    reading_keys_schema,
    reading_keys_to_code,
    ReadingRef,
    validate_device_model,
    validate_optional_keys,
    warn_if_experimental_kind,
    wire_device_binding,
    optimistic_state_schema,
    CONF_HOME_IO_CONTROL_ID,
)
from .sensor_zones import (
    CONF_CLIMATE,
    CONF_ZONE,
    CONF_ZONES,
    accept_flat_zone_keys,
    inherit_device_into_zones,
    validate_zones,
    zones_schema,
)

DEPENDENCIES = ["home_io_control"]

IOHomeDeviceSensor = home_io_control_ns.class_("IOHomeDeviceSensor", sensor.Sensor, cg.Component)
IOHomeBoilerClimate = home_io_control_ns.class_("IOHomeBoilerClimate", climate.Climate, cg.Component)

# The readings the boiler's card shows (IOHomeBoilerClimate::on_device_update_()), and the zone count that guards the
# override its target starts, read whether or not a key shows them.
BOILER_CLIMATE_READINGS = (
    "ATLANTIC_ZONE_TEMPERATURE",
    "ATLANTIC_HEATING_TARGET",
    "BOILER_HEATING_MODE",
    "BOILER_ZONE_COUNT",
)


def _inject_companion_ids(config):
    return inject_companion_sensor_ids(config, CONF_ID)


def _hide_declaration_entity(config):
    """Mark the entry's own sensor internal: it only declares the device and never has a state to show."""
    config[CONF_INTERNAL] = True
    return config


def _config_schema():
    """The platform schema. A function so a test can build it after changing the reading mirror."""
    entry = cv.All(
        # The nested blocks need the sub-device before their schemas' duplicate-name check runs.
        inherit_device_into_nested(nested_companion_keys(SENSOR_PLATFORM)),
        inherit_device_into_zones,
        sensor.sensor_schema(IOHomeDeviceSensor)
        .extend(platform_schema_extension())
        .extend(
            {
                # Whether the zones' cards and the settings show what was asked before the unit answers (ADR 0179).
                **optimistic_state_schema(),
                # How often every reading of the entry is read; each reading has a default of its own.
                cv.Optional(CONF_UPDATE_INTERVAL): validate_device_reading_interval,
                cv.Optional(CONF_ZONES): zones_schema(
                    climate.climate_schema(IOHomeBoilerClimate).extend(cv.COMPONENT_SCHEMA)
                ),
                **reading_keys_schema(SENSOR_PLATFORM, zoned=False),
            }
        )
        .extend(cv.COMPONENT_SCHEMA),
        validate_device_model,
        functools.partial(validate_optional_keys, platform=SENSOR_PLATFORM),
        validate_zones,
        _hide_declaration_entity,
        warn_if_experimental_kind,
        _inject_companion_ids,
    )
    # Around the rest, on the config as written: the older keys of a zone move into `zones:`.
    return accept_flat_zone_keys(entry)


CONFIG_SCHEMA = _config_schema()


async def to_code(config):
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    await sensor.register_sensor(var, config)

    parent = await cg.get_variable(config[CONF_HOME_IO_CONTROL_ID])
    await wire_device_binding(var, parent, config)
    await create_companion_sensors(config, parent)

    # An update_interval: key reaches the entity as set_update_interval(), which register_component() emits.
    await reading_keys_to_code(var, parent, config, SENSOR_PLATFORM)
    for item in config.get(CONF_ZONES, ()):
        await _zone_to_code(var, parent, config, item)


async def _zone_to_code(var, parent, config, item):
    """Emit the code of one item of `zones:`: its readings and settings, and its card."""
    zone = item[CONF_ZONE]
    await reading_keys_to_code(var, parent, {**config, **item}, SENSOR_PLATFORM, zone=zone)
    # The override's write is guarded by the boiler's zone count, which no key shows.
    if "override" in item:
        cg.add(var.add_scheduled_reading(DeviceReading.BOILER_ZONE_COUNT, DEVICE_READINGS["BOILER_ZONE_COUNT"]["update_interval_ms"]))
    if CONF_CLIMATE in item:
        # The hub keeps one poll per reading and zone, also when a key of the zone asks for the same one.
        for name in BOILER_CLIMATE_READINGS:
            reading = getattr(DeviceReading, name)
            if zone > 1 and DEVICE_READINGS[name].get("zoned"):
                reading = ReadingRef(reading, zone)
            cg.add(var.add_scheduled_reading(reading, DEVICE_READINGS[name]["update_interval_ms"]))
        card = await create_user_companion(
            config, parent, new_entity=climate.new_climate, entity_config=item[CONF_CLIMATE]
        )
        if zone > 1:
            cg.add(card.set_zone(zone))
