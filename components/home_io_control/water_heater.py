## @file
## @brief ESPHome water_heater platform schema and code generation.
## @ingroup hioc_codegen
##
## Binds an ESPHome water_heater entity to a domestic hot water heater (io_device_type: domestic_hot_water),
## with opt-in companions: energy (kWh, for the energy dashboard), whether it heats, heat pump running and electric
## backup running, the heating slots text and the operating range select of a heat-pump water heater (ADR 0168), and on
## an Atlantic Calypso Split V2 the top-of-tank and inlet air temperatures and the operating hours, which are readings of DEVICE_READINGS (hub_validators.py) built by platform_common.py like a heater's, and a
## heating-source text sensor and a boost switch, which combine or write several values and keep their own classes. Boost
## and away travel in the heater's operating-mode word; both are confirmed on an Atlantic Calypso Connecté
## (issue #198). The heater is polled (default every five minutes);
## `status_poll_interval` sets the cadence, with the same one-minute floor as climate. Shared device-binding
## logic lives in platform_common.py; only the water heater's entity and companions are built here.
##
## The kind is required: the codegen checks it carries the WATER_HEATER capability, so a config can never
## send the water heater's register frames to another device.

import functools

import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.components import sensor, switch, text, text_sensor, water_heater
from esphome.const import CONF_ID, DEVICE_CLASS_DURATION, ENTITY_CATEGORY_DIAGNOSTIC, UNIT_SECOND

from . import home_io_control_ns
from .hub_names import CONF_CLOCK_DIFFERENCE, CONF_HEATING_SLOTS, CONF_SYNC_CLOCK
from .hub_validators import READING_FEATURE_HINTS, inherit_device_into_nested
from .platform_common import (
    DeviceReading,
    WATER_HEATER_PLATFORM,
    create_companion_sensors,
    create_user_companion,
    declared_has_feature,
    inject_companion_sensor_ids,
    nested_companion_keys,
    platform_schema_extension,
    reading_keys_schema,
    reading_keys_to_code,
    require_feature,
    refuse_key_the_kind_lacks,
    validate_device_model,
    validate_reading_keys,
    validate_register_poll_interval,
    warn_if_experimental_kind,
    wire_device_binding,
    CONF_DEVICE_TYPE,
    CONF_HOME_IO_CONTROL_ID,
)

DEPENDENCIES = ["home_io_control"]

# The longest text the heating slots entity takes: `HH:MM-HH:MM, HH:MM-HH:MM` is 24 characters, with room for spaces.
HEATING_SLOTS_TEXT_MAX_LENGTH = 40


def AUTO_LOAD(config=None):
    """Load ESPHome's `text` component only where an entry declares `heating_slots:`.

    The entity is a `text`, which nothing else in this component needs, so a config without the key does not compile
    the component in. A falsy config is ESPHome's tooling probe for the largest set of components, which includes it.
    """
    return ["text"] if not config or CONF_HEATING_SLOTS in config else []


IOHomeWaterHeater = home_io_control_ns.class_("IOHomeWaterHeater", water_heater.WaterHeater, cg.Component)
IOHomeDhwHeatingSourceSensor = home_io_control_ns.class_(
    "IOHomeDhwHeatingSourceSensor", text_sensor.TextSensor, cg.Component
)
IOHomeDhwAbsenceDateSensor = home_io_control_ns.class_(
    "IOHomeDhwAbsenceDateSensor", text_sensor.TextSensor, cg.Component
)
IOHomeDhwClockDifferenceSensor = home_io_control_ns.class_(
    "IOHomeDhwClockDifferenceSensor", sensor.Sensor, cg.Component
)
IOHomeDhwBoostSwitch = home_io_control_ns.class_("IOHomeDhwBoostSwitch", switch.Switch, cg.Component)
IOHomeHeatingSlotsText = home_io_control_ns.class_("IOHomeHeatingSlotsText", text.Text, cg.Component)

CONF_HEATING_SOURCE = "heating_source"
CONF_BOOST = "boost"
CONF_ABSENCE_START = "absence_start"
CONF_ABSENCE_END = "absence_end"
CONF_CURRENT_TEMPERATURE_PROBE = "current_temperature_probe"

# The probes the card can show (ADR 0163): name -> (the reading the card shows, the capability the kind needs, None on
# every water heater). The names say what a probe is for the hub, not where it sits in the tank.
CURRENT_TEMPERATURE_PROBES = {
    "main": ("HOT_WATER_TEMPERATURE", None),
    "top": ("HOT_WATER_TOP_TEMPERATURE", "HOT_WATER_TOP_PROBE"),
}


def _validate_water_heater_kind(config):
    """Require io_device_type, and a kind that is read and commanded as a water heater.

    The water heater's frames (family-0x00 register reads, the mode write, a target EXECUTE) go only to a
    device whose kind carries the WATER_HEATER capability, so the kind must be known at codegen time.
    """
    if CONF_DEVICE_TYPE not in config:
        raise cv.Invalid(
            "io_device_type is required on the water_heater platform: set io_device_type: domestic_hot_water",
            path=[CONF_DEVICE_TYPE],
        )
    require_feature(
        config,
        "the water_heater platform",
        True,
        required="WATER_HEATER",
        reason="it drives a domestic hot water heater (io_device_type: domestic_hot_water)",
    )
    return config


def _validate_current_temperature_probe_kind(config):
    """Accept `current_temperature_probe:` only where the kind has that probe (ADR 0163): `main` on every water
    heater, `top` on a kind with the top probe. The message says which kind to declare, and that the other heaters have
    the main probe only."""
    probe = config[CONF_CURRENT_TEMPERATURE_PROBE]
    feature = CURRENT_TEMPERATURE_PROBES[probe][1]
    if feature is not None and not declared_has_feature(config, feature):
        raise cv.Invalid(
            f"{CONF_CURRENT_TEMPERATURE_PROBE}: {probe} needs {READING_FEATURE_HINTS[feature]}; "
            "every other water heater has the main probe only",
            path=[CONF_CURRENT_TEMPERATURE_PROBE],
        )
    return config


def _validate_heating_source_kind(config):
    """Accept `heating_source:` only on a heater that reports its heat pump: the text sensor names the source from the
    heat pump and element flags, so a heater without the heat pump flag has nothing to name it from."""
    if CONF_HEATING_SOURCE in config and not declared_has_feature(config, "HOT_WATER_REPORTS_HEAT_PUMP"):
        refuse_key_the_kind_lacks(config, CONF_HEATING_SOURCE, "HOT_WATER_REPORTS_HEAT_PUMP")
    return config


def _validate_absence_dates_kind(config):
    """Accept `absence_start:` and `absence_end:` only on a heater that has the away flag: the dates are read only
    while the flag says an absence is held (ADR 0161)."""
    for key in (CONF_ABSENCE_START, CONF_ABSENCE_END):
        if key in config and not declared_has_feature(config, "HOT_WATER_AWAY_FLAG"):
            raise cv.Invalid(
                f"{key} needs a heater that holds a dated absence: declare io_model: electric_water_heater",
                path=[key],
            )
    return config


def _validate_clock_keys_kind(config):
    """Accept `sync_clock: true` and `clock_difference:` only on a water heater with a clock (ADR 0162, ADR 0164).

    `sync_clock: true` needs a clock the hub may write: the electric storage water heater's (HOT_WATER_CLOCK, written
    blind) or a heat-pump water heater's (HOT_WATER_READABLE_CLOCK). `clock_difference:` needs a clock that can be read,
    so only the latter. `sync_clock: false` is accepted everywhere; that the hub has a time source is a check of the
    whole YAML (final_validation.py).
    """
    readable = declared_has_feature(config, "HOT_WATER_READABLE_CLOCK")
    if config.get(CONF_SYNC_CLOCK) and not (readable or declared_has_feature(config, "HOT_WATER_CLOCK")):
        raise cv.Invalid(
            "sync_clock needs a water heater with a clock: leave io_model out for a Calypso, or declare "
            "io_model: calypso_split, explorer_v4 or electric_water_heater",
            path=[CONF_SYNC_CLOCK],
        )
    if CONF_CLOCK_DIFFERENCE in config and not readable:
        raise cv.Invalid(
            "clock_difference needs a water heater whose clock can be read: leave io_model out for a Calypso, or "
            "declare io_model: calypso_split or explorer_v4",
            path=[CONF_CLOCK_DIFFERENCE],
        )
    return config


def _validate_heating_slots_kind(config):
    """Accept `heating_slots:` only on a heat-pump water heater that has the two heating slots (ADR 0168): the hub reads
    and writes register 0x000B only where the kind carries HOT_WATER_HEATING_PROGRAM. `operating_range:` is the same
    capability's select, checked with the other setting keys (validate_reading_keys)."""
    if CONF_HEATING_SLOTS in config and not declared_has_feature(config, "HOT_WATER_HEATING_PROGRAM"):
        raise cv.Invalid(
            f"{CONF_HEATING_SLOTS} needs {READING_FEATURE_HINTS['HOT_WATER_HEATING_PROGRAM']}",
            path=[CONF_HEATING_SLOTS],
        )
    return config


def _inject_companion_ids(config):
    """Declare the auto-generated companion IDs during validation (ESPHome 2026.x StaticVector sizing).

    The opt-in companions (the reading entities, the heating-source sensor and the boost switch) are schemas of their
    own, whose IDs are declared by their GenerateID.
    """
    return inject_companion_sensor_ids(config, CONF_ID)


CONFIG_SCHEMA = cv.All(
    # First: the nested blocks need the sub-device before their schemas' duplicate-name check runs.
    inherit_device_into_nested(
        nested_companion_keys(
            WATER_HEATER_PLATFORM,
            (
                CONF_HEATING_SOURCE,
                CONF_ABSENCE_START,
                CONF_ABSENCE_END,
                CONF_CLOCK_DIFFERENCE,
                CONF_HEATING_SLOTS,
                CONF_BOOST,
            ),
        )
    ),
    water_heater.water_heater_schema(IOHomeWaterHeater)
    .extend(platform_schema_extension())
    .extend(
        {
            # The energy and the two running sensors: readings of the mirror, with its units and classes.
            **reading_keys_schema(WATER_HEATER_PLATFORM),
            cv.Optional(CONF_HEATING_SOURCE): text_sensor.text_sensor_schema(IOHomeDhwHeatingSourceSensor).extend(
                cv.COMPONENT_SCHEMA
            ),
            # The probe whose temperature the card shows; every probe is also a sensor of its own (ADR 0163).
            cv.Optional(CONF_CURRENT_TEMPERATURE_PROBE, default="main"): cv.one_of(
                *CURRENT_TEMPERATURE_PROBES, lower=True
            ),
            # Set the heater's clock from the hub's time source: read first and set when off on a heater whose clock can
            # be read, written each hour on one that cannot (ADR 0162, ADR 0164).
            cv.Optional(CONF_SYNC_CLOCK, default=False): cv.boolean,
            # How far the heater's clock is from the hub's time source, in seconds; never writes (ADR 0164).
            cv.Optional(CONF_CLOCK_DIFFERENCE): sensor.sensor_schema(
                IOHomeDhwClockDifferenceSensor,
                unit_of_measurement=UNIT_SECOND,
                accuracy_decimals=0,
                device_class=DEVICE_CLASS_DURATION,
                entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
            ).extend(cv.COMPONENT_SCHEMA),
            # The heater's two daily heating slots as one text, read and written together (ADR 0168).
            cv.Optional(CONF_HEATING_SLOTS): text.text_schema(IOHomeHeatingSlotsText, mode="TEXT").extend(
                cv.COMPONENT_SCHEMA
            ),
            # The dates of a dated absence, empty while none is held (ADR 0161).
            cv.Optional(CONF_ABSENCE_START): text_sensor.text_sensor_schema(IOHomeDhwAbsenceDateSensor).extend(
                cv.COMPONENT_SCHEMA
            ),
            cv.Optional(CONF_ABSENCE_END): text_sensor.text_sensor_schema(IOHomeDhwAbsenceDateSensor).extend(
                cv.COMPONENT_SCHEMA
            ),
            # Restore mode DISABLED: the switch shows what the heater reports and never writes at boot, so a
            # reboot cannot end a running boost.
            cv.Optional(CONF_BOOST): switch.switch_schema(
                IOHomeDhwBoostSwitch, default_restore_mode="DISABLED"
            ).extend(cv.COMPONENT_SCHEMA),
        }
    )
    .extend(cv.COMPONENT_SCHEMA),
    _validate_water_heater_kind,
    functools.partial(validate_reading_keys, platform=WATER_HEATER_PLATFORM),
    _validate_current_temperature_probe_kind,
    _validate_heating_source_kind,
    _validate_absence_dates_kind,
    _validate_clock_keys_kind,
    _validate_heating_slots_kind,
    functools.partial(validate_register_poll_interval, platform="water_heater"),
    validate_device_model,
    warn_if_experimental_kind,
    _inject_companion_ids,
)


def current_temperature_probe_to_code(var, config):
    """Bind the card to the probe the YAML names. The main probe is the entity's own default; another probe is an
    optional register the hub reads only when asked, so the entity asks for it as well (ADR 0163)."""
    reading_name = CURRENT_TEMPERATURE_PROBES[config[CONF_CURRENT_TEMPERATURE_PROBE]][0]
    if reading_name != CURRENT_TEMPERATURE_PROBES["main"][0]:
        reading = getattr(DeviceReading, reading_name)
        cg.add(var.set_current_temperature_reading(reading))
        cg.add(var.add_device_reading(reading))


async def to_code(config):
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    await water_heater.register_water_heater(var, config)

    parent = await cg.get_variable(config[CONF_HOME_IO_CONTROL_ID])
    await wire_device_binding(var, parent, config)
    await create_companion_sensors(config, parent)

    await reading_keys_to_code(var, parent, config, WATER_HEATER_PLATFORM)

    current_temperature_probe_to_code(var, config)

    if config[CONF_SYNC_CLOCK]:
        cg.add(var.set_sync_clock(True))

    if CONF_CLOCK_DIFFERENCE in config:
        cg.add(var.set_show_clock_difference(True))
        await create_user_companion(
            config, parent, new_entity=sensor.new_sensor, entity_config=config[CONF_CLOCK_DIFFERENCE]
        )

    if CONF_HEATING_SLOTS in config:
        await create_user_companion(
            config,
            parent,
            new_entity=functools.partial(text.new_text, max_length=HEATING_SLOTS_TEXT_MAX_LENGTH),
            entity_config=config[CONF_HEATING_SLOTS],
        )

    if CONF_HEATING_SOURCE in config:
        await create_user_companion(
            config,
            parent,
            new_entity=text_sensor.new_text_sensor,
            entity_config=config[CONF_HEATING_SOURCE],
        )

    for key, end in ((CONF_ABSENCE_START, False), (CONF_ABSENCE_END, True)):
        if key in config:
            date_sensor = await create_user_companion(
                config, parent, new_entity=text_sensor.new_text_sensor, entity_config=config[key]
            )
            cg.add(date_sensor.set_end(end))

    if CONF_BOOST in config:
        await create_user_companion(
            config, parent, new_entity=switch.new_switch, entity_config=config[CONF_BOOST]
        )
