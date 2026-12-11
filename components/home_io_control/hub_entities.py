## @file
## @brief Hub-level entities created from boolean flags in the ``home_io_control:`` block.
## @ingroup hioc_codegen
##
## Declares their IDs during validation (ADR 0009: an ID first created in to_code() is
## silently dropped at runtime) and creates them in to_code(), both through generated_entities.py:
## the foreign-pairing and 1W-key-recovery arming switches, the Scan Paired Devices button, and the
## Discover & Pair button with its Last Pairing Result sensor, and (with diagnostic_probes) the Last
## Device Event sensor.
##
## They are options of the hub block, not `switch:` or `button:` platform entries, so none can be mistaken for a
## device-bound IOHomeSwitch or IOHomeCoverCommandButton, and each compiles to nothing when its option is absent.

# Aliased so they cannot be mistaken for this package's own platform modules (see hub_names.py).
from esphome.components import button as button_component
from esphome.components import switch as switch_component
from esphome.components import text_sensor as text_sensor_component
from esphome.const import (
    CONF_ID,
    CONF_NAME,
    ENTITY_CATEGORY_CONFIG,
    ENTITY_CATEGORY_DIAGNOSTIC,
)

from .generated_entities import create_generated_entity, declare_generated_entity
from .hub_names import (
    CONF_ACCEPT_FOREIGN_PAIRING,
    CONF_ACCEPT_FOREIGN_PAIRING_SWITCH_ID,
    CONF_DEVICE_EVENT_SENSOR_ID,
    CONF_DIAGNOSTIC_PROBES,
    CONF_DISCOVER_AND_PAIR_BUTTON,
    CONF_DISCOVER_AND_PAIR_BUTTON_ID,
    CONF_DISCOVER_AND_PAIR_RESULT_SENSOR_ID,
    CONF_RECOVER_ONEWAY_KEY,
    CONF_RECOVER_ONEWAY_KEY_SWITCH_ID,
    CONF_SCAN_PAIRED_DEVICES_BUTTON,
    CONF_SCAN_PAIRED_DEVICES_BUTTON_ID,
    IOHomeAcceptForeignPairingSwitch,
    IOHomeDeviceEventTextSensor,
    IOHomeDiscoverButton,
    IOHomePairingResultTextSensor,
    IOHomeRecoverOneWayKeySwitch,
    IOHomeScanPairedDevicesButton,
)


def _inject_hub_entity_id(config, *, flag_key, id_key, suffix, cls):
    """Shared body for the hub-level entities gated by a bare boolean flag in the
    `home_io_control:` block (accept_foreign_pairing, recover_oneway_key,
    scan_paired_devices_button, discover_and_pair_button): declare the entity's ID during
    validation, under the `{hub_id}_{suffix}` name, only when its flag is set. See
    companion_id_base() in platform_common.py for why this must happen at validation time rather
    than in to_code().
    """
    if not config[flag_key]:
        return config
    parent_id = config[CONF_ID]
    base = parent_id.id if parent_id.id else "home_io_control"
    return declare_generated_entity(config, id_key, f"{base}_{suffix}", cls)


def inject_accept_foreign_pairing_switch_id(config):
    return _inject_hub_entity_id(
        config,
        flag_key=CONF_ACCEPT_FOREIGN_PAIRING,
        id_key=CONF_ACCEPT_FOREIGN_PAIRING_SWITCH_ID,
        suffix="accept_foreign_pairing_switch",
        cls=IOHomeAcceptForeignPairingSwitch,
    )


def inject_recover_oneway_key_switch_id(config):
    return _inject_hub_entity_id(
        config,
        flag_key=CONF_RECOVER_ONEWAY_KEY,
        id_key=CONF_RECOVER_ONEWAY_KEY_SWITCH_ID,
        suffix="recover_oneway_key_switch",
        cls=IOHomeRecoverOneWayKeySwitch,
    )


def inject_scan_paired_devices_button_id(config):
    return _inject_hub_entity_id(
        config,
        flag_key=CONF_SCAN_PAIRED_DEVICES_BUTTON,
        id_key=CONF_SCAN_PAIRED_DEVICES_BUTTON_ID,
        suffix="scan_paired_devices_button",
        cls=IOHomeScanPairedDevicesButton,
    )


def inject_discover_and_pair_button_id(config):
    return _inject_hub_entity_id(
        config,
        flag_key=CONF_DISCOVER_AND_PAIR_BUTTON,
        id_key=CONF_DISCOVER_AND_PAIR_BUTTON_ID,
        suffix="discover_and_pair_button",
        cls=IOHomeDiscoverButton,
    )


def inject_discover_and_pair_result_sensor_id(config):
    """Second ID off the same flag: the button always ships with its "Last Pairing Result" sensor,
    so both IDs are gated on CONF_DISCOVER_AND_PAIR_BUTTON. _inject_hub_entity_id() already no-ops
    when the flag is false, so no extra guard is needed here.
    """
    return _inject_hub_entity_id(
        config,
        flag_key=CONF_DISCOVER_AND_PAIR_BUTTON,
        id_key=CONF_DISCOVER_AND_PAIR_RESULT_SENSOR_ID,
        suffix="pairing_result_sensor",
        cls=IOHomePairingResultTextSensor,
    )


def inject_device_event_sensor_id(config):
    """The "Last Device Event" sensor exists only with `diagnostic_probes: true`: it shows what the
    device-event recorder saw, and that recorder is a diagnostic tool of the probe build.
    """
    return _inject_hub_entity_id(
        config,
        flag_key=CONF_DIAGNOSTIC_PROBES,
        id_key=CONF_DEVICE_EVENT_SENSOR_ID,
        suffix="device_event_sensor",
        cls=IOHomeDeviceEventTextSensor,
    )


async def _create_hub_entity(config, id_key, schema, new_entity, name, var):
    """Create one hub-level entity from its declared ID and a fixed name, bound to the hub."""
    return await create_generated_entity(
        config, id_key, var, schema=schema, new_entity=new_entity, values={CONF_NAME: name}
    )


async def create_hub_arming_switch(config, var, *, cls, id_key, name):
    """Create a hub-level arming switch (key extraction or key adoption).

    ALWAYS_OFF is a security property, not a UX default: every switch built here arms a window
    (foreign-key extraction or 1W key adoption) that must never come back armed after a reboot.
    """
    schema = switch_component.switch_schema(
        cls,
        default_restore_mode="ALWAYS_OFF",  # never auto-arm after a reboot
        entity_category=ENTITY_CATEGORY_CONFIG,
    )
    await _create_hub_entity(config, id_key, schema, switch_component.new_switch, name, var)


async def create_scan_paired_devices_button(config, var):
    """Create the hub-level "Scan Paired Devices" button.

    The `scan_paired_devices` native API action is registered independently in C++
    (ManagementActions::register_actions()) and is unaffected by this key -- the button is an extra
    trigger onto the same method, not a replacement.
    """
    schema = button_component.button_schema(IOHomeScanPairedDevicesButton, entity_category=ENTITY_CATEGORY_CONFIG)
    await _create_hub_entity(
        config, CONF_SCAN_PAIRED_DEVICES_BUTTON_ID, schema, button_component.new_button, "Scan Paired Devices", var
    )


async def create_discover_and_pair_button(config, var):
    """Create the hub-level "Discover & Pair" button and its "Last Pairing Result" sensor.

    The two are always created together: the sensor is the only place a pairing attempt's
    machine-readable outcome ever appears, so a button without it would be a button whose result
    you cannot read.

    inherit_esphome_device() is deliberately NOT called: the hub's own config has no `device_id:`
    slot for these to inherit -- see that function's docstring.
    """
    button_schema = button_component.button_schema(IOHomeDiscoverButton, entity_category=ENTITY_CATEGORY_CONFIG)
    await _create_hub_entity(
        config, CONF_DISCOVER_AND_PAIR_BUTTON_ID, button_schema, button_component.new_button, "Discover & Pair", var
    )
    sensor_schema = text_sensor_component.text_sensor_schema(
        IOHomePairingResultTextSensor, entity_category=ENTITY_CATEGORY_DIAGNOSTIC
    )
    await _create_hub_entity(
        config,
        CONF_DISCOVER_AND_PAIR_RESULT_SENSOR_ID,
        sensor_schema,
        text_sensor_component.new_text_sensor,
        "Last Pairing Result",
        var,
    )


async def create_device_event_sensor(config, var):
    """Create the hub-level "Last Device Event" diagnostic text sensor.

    The value is `#<n> t=<uptime s> <SRC> <cmd> <payload hex>`; the counter makes a repeated
    identical report a new state, which Home Assistant's history needs.
    """
    sensor_schema = text_sensor_component.text_sensor_schema(
        IOHomeDeviceEventTextSensor,
        entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
        icon="mdi:radio-tower",
    )
    await _create_hub_entity(
        config,
        CONF_DEVICE_EVENT_SENSOR_ID,
        sensor_schema,
        text_sensor_component.new_text_sensor,
        "Last Device Event",
        var,
    )
