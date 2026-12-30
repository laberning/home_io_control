## @file
## @brief The `zones:` list of a `sensor:` entry: its schema, its checks and the older keys it replaces (ADR 0176).
## @ingroup hioc_codegen
##
## A heating or cooling unit with zones is one entry. Each item of `zones:` names a zone and holds that zone's readings,
## settings and `climate:` card; values of the whole unit stay on the entry. Which readings belong to a zone is the
## mirror's "zoned", how many zones a kind has is ZONE_LIMITS (both in device_tables.py).
##
## The older form writes zone 1's keys on the entry itself and names zone 2's `zone_2_temperature:` and
## `zone_2_heating_target:`. It is rewritten into `zones:` before the schema runs, by accept_flat_zone_keys, so everything
## after it knows one form. Retiring the older form means removing the section "The older form" (ADR 0069).

import copy
import dataclasses
import logging

import esphome.config_validation as cv
from esphome import yaml_util
from esphome.const import CONF_DEVICE_ID, CONF_NAME

from .device_tables import DEVICE_FEATURES, DEVICE_MODEL_OPTIONS, DEVICE_READINGS, device_features, device_max_zone
from .hub_names import CONF_IO_DEVICE_ID, CONF_IO_DEVICE_TYPE
from .hub_validators import inherit_device_into_nested, validate_device_type
from .optional_keys import describe_kinds, kinds_with, optional_keys
from .platform_common import (
    CONF_MODEL,
    CONF_SUBTYPE,
    SENSOR_PLATFORM,
    _kind_label,
    _reading_keys,
    _reading_setting_keys,
    reading_keys_schema,
    validate_optional_keys,
)

_LOGGER = logging.getLogger(__name__)

CONF_ZONES = "zones"
CONF_ZONE = "zone"
CONF_CLIMATE = "climate"

# The keys that say which kind of device an entry is for, and the device they are read from.
_DEVICE_KEYS = (CONF_IO_DEVICE_ID, CONF_IO_DEVICE_TYPE, CONF_SUBTYPE, CONF_MODEL)


def zone_block_keys():
    """The keys of an item of `zones:` that hold an entity's block."""
    return (
        tuple(entry["key"] for _, entry in _reading_keys(SENSOR_PLATFORM, zoned=True))
        + tuple(entry["setting_key"] for _, entry in _reading_setting_keys(SENSOR_PLATFORM, zoned=True))
        + (CONF_CLIMATE,)
    )


def zone_item_schema(climate_schema):
    """The schema of one item of `zones:`: the zone's number and its readings, settings and card.

    @param climate_schema The schema of a zone's `climate:` block.
    """
    return cv.Schema(
        {
            cv.Required(CONF_ZONE): cv.int_range(min=1),
            cv.Optional(CONF_CLIMATE): climate_schema,
            **reading_keys_schema(SENSOR_PLATFORM, zoned=True),
        }
    )


def zones_schema(climate_schema):
    """The schema of the `zones:` key: a list of at least one zone (zone_item_schema())."""
    return cv.All(cv.ensure_list(zone_item_schema(climate_schema)), cv.Length(min=1))


def inherit_device_into_zones(config):
    """Pre-validator: give each entity block of a zone its sub-device: the block's own, else the item's, else the
    entry's. An item's `device_id:` is used up here. See inherit_device_into_nested() for why this runs before the
    schema."""
    zones = config.get(CONF_ZONES)
    if not isinstance(zones, (list, dict)):
        return config
    give_blocks = inherit_device_into_nested(zone_block_keys())
    items = []
    for item in zones if isinstance(zones, list) else [zones]:
        if isinstance(item, dict):
            device = item.get(CONF_DEVICE_ID, config.get(CONF_DEVICE_ID))
            if device is not None:
                item = copy.copy(item)
                item[CONF_DEVICE_ID] = device
                item = give_blocks(item)
                del item[CONF_DEVICE_ID]
        items.append(item)
    result = copy.copy(config)
    result[CONF_ZONES] = items
    return result


# === Checks ===


def _zone_count_words(max_zone):
    return "zone 1 only" if max_zone == 1 else f"zones 1 to {max_zone}"


def _kinds_with_zone(capabilities, zone):
    """The kinds (as kinds_with() gives them) that have a capability of `capabilities` and a zone `zone`."""
    return [
        (type_name, subtype, model)
        for type_name, subtype, model in kinds_with(capabilities)
        if device_max_zone(validate_device_type(type_name), subtype) >= zone
    ]


def _zoned_capabilities():
    """The capabilities that gate a reading of a zone."""
    return tuple(
        sorted(
            {
                entry["feature"]
                for entry in DEVICE_READINGS.values()
                if entry["platform"] == SENSOR_PLATFORM and entry.get("zoned")
            }
        )
    )


def _known_beyond_zone_one(key):
    """Whether an item of a zone above 1 may hold `key`."""
    row = optional_keys().get((SENSOR_PLATFORM, key))
    return row is None or row.further_zones


def validate_zones(config):
    """Accept `zones:` on a kind that has them, each zone once and not above the kind's highest, and in each zone only
    the keys the kind has for it."""
    if CONF_ZONES not in config:
        return config
    declared = CONF_IO_DEVICE_TYPE in config
    max_zone = device_max_zone(config[CONF_IO_DEVICE_TYPE], config.get(CONF_SUBTYPE, 0)) if declared else 0
    label = (
        _kind_label(config[CONF_IO_DEVICE_TYPE], config.get(CONF_SUBTYPE, 0), config.get(CONF_MODEL))
        if declared
        else None
    )
    if max_zone == 0:
        text = f"{CONF_ZONES} needs {describe_kinds(_kinds_with_zone(_zoned_capabilities(), 1))}"
        if declared:
            text += f". If your device is the declared {label}, remove {CONF_ZONES}:"
        raise cv.Invalid(text, path=[CONF_ZONES])
    device = {key: config[key] for key in _DEVICE_KEYS if key in config}
    seen = set()
    for index, item in enumerate(config[CONF_ZONES]):
        zone = item[CONF_ZONE]
        path = [CONF_ZONES, index]
        if zone in seen:
            raise cv.Invalid(
                f"zone {zone} is listed twice: list each zone once, with all of its keys", path=path + [CONF_ZONE]
            )
        seen.add(zone)
        if zone > max_zone:
            raise cv.Invalid(
                f"zone {zone} is not available on {label}: it has {_zone_count_words(max_zone)}",
                path=path + [CONF_ZONE],
            )
        try:
            validate_optional_keys({**device, **item}, SENSOR_PLATFORM)
        except cv.Invalid as err:
            err.prepend(path)
            raise
        for key in item:
            if zone > 1 and key != CONF_ZONE and not _known_beyond_zone_one(key):
                raise cv.Invalid(f"{key} is only available in zone 1", path=path + [key])
    return config


# === The older form ===


def _flat_zone_keys():
    """{key on the entry itself: (zone, key inside the zone)} of the older form."""
    keys = {}
    for entry in DEVICE_READINGS.values():
        if entry["platform"] != SENSOR_PLATFORM or not entry.get("zoned"):
            continue
        if entry["key"] is not None:
            keys[entry.get("flat_key", entry["key"])] = (1, entry["key"])
        if "setting_key" in entry:
            keys[entry["setting_key"]] = (1, entry["setting_key"])
    keys[CONF_CLIMATE] = (1, CONF_CLIMATE)
    keys["zone_2_temperature"] = (2, "temperature")
    keys["zone_2_heating_target"] = (2, "heating_target")
    return keys


def _kind_as_written(config):
    """(io_device_type, io_subtype) of an entry the schema has not seen yet; (None, 0) for an entry that declares no
    type, None where the schema is going to refuse the declaration itself."""
    if CONF_IO_DEVICE_TYPE not in config:
        return None, 0
    try:
        return validate_device_type(config[CONF_IO_DEVICE_TYPE]), cv.int_(config.get(CONF_SUBTYPE, 0))
    except cv.Invalid:
        return None


def _check_flat_keys_fit_the_kind(config, flat):
    """Refuse an older key on a kind that has no such zone or reading, naming the key as the user wrote it."""
    kind = _kind_as_written(config)
    if kind is None:
        return
    device_type, subtype = kind
    model = DEVICE_MODEL_OPTIONS.get(str(config.get(CONF_MODEL, "")).strip().lower(), 0)
    features = device_features(device_type, subtype, model) if device_type is not None else frozenset()
    max_zone = device_max_zone(device_type, subtype) if device_type is not None else 0
    rows = optional_keys()
    for key, (zone, inner) in flat.items():
        row = rows[(SENSOR_PLATFORM, inner)]
        if max_zone >= zone and features.intersection(row.allow.requires):
            continue
        kinds = _kinds_with_zone(row.allow.requires, zone)
        text = f"{key} needs {describe_kinds(kinds)}"
        if device_type is not None:
            text += f". If your device is the declared {_kind_label(device_type, subtype)}, remove {key}:"
        raise cv.Invalid(text, path=[key])


def convert_flat_zone_keys(config):
    """Pre-validator, on the config as written: move the keys of the older form into `zones:` and log the list to write
    instead. An entry that has both forms is refused."""
    if not isinstance(config, dict):
        return config
    flat = {key: where for key, where in _flat_zone_keys().items() if key in config}
    if not flat:
        return config
    named = ", ".join(f"{key}:" for key in flat)
    if CONF_ZONES in config:
        raise cv.Invalid(
            f"{CONF_ZONES}: and {named} both describe the entry's zones: move {named} into {CONF_ZONES}:",
            path=[next(iter(flat))],
        )
    _check_flat_keys_fit_the_kind(config, flat)
    zones = {}
    for key, (zone, inner) in flat.items():
        zones.setdefault(zone, {CONF_ZONE: zone})[inner] = config[key]
    result = copy.copy(config)
    for key in flat:
        del result[key]
    result[CONF_ZONES] = [zones[zone] for zone in sorted(zones)]
    _LOGGER.warning(
        "home_io_control: '%s' uses %s on the entry itself, which is deprecated and will become a config error. "
        "Write this instead; the entities stay the same:\n%s",
        config.get(CONF_NAME) or config.get(CONF_IO_DEVICE_ID) or "this entity",
        named,
        yaml_util.dump({CONF_ZONES: result[CONF_ZONES]}),
    )
    return result


def accept_flat_zone_keys(schema):
    """Wrap an entry's schema so that it also takes the older form (convert_flat_zone_keys()). An error inside a block
    that was moved is reported at the key the user wrote, since the entry shown with it has no `zones:`."""

    def validator(config):
        converted = convert_flat_zone_keys(config)
        if converted is config:
            return schema(config)
        written = {where: key for key, where in _flat_zone_keys().items() if key in config}
        try:
            return schema(converted)
        except cv.Invalid as err:
            for part in getattr(err, "errors", [err]):
                path = part.path
                if len(path) >= 3 and path[0] == CONF_ZONES:
                    zone = converted[CONF_ZONES][path[1]][CONF_ZONE]
                    path[:3] = [written.get((zone, path[2]), path[2])]
            raise

    # The wrapped schema, for whoever lists the keys an entry takes (the coverage tests do).
    validator.schema = schema
    return validator
