## @file
## @brief The optional YAML keys of the device-bound platforms as one table, free of ESPHome imports.
## @ingroup hioc_codegen
##
## One row per optional key (platform, key, an example value, whether a suggested YAML shows it as an active line or a
## comment, and one condition). The condition says which device kinds may use the key; validation
## (``platform_common.validate_optional_keys()``) and the suggested YAML read the same condition, and the sentence that
## tells a user which kind to declare is derived from the capability table (``kinds_with()``), never written by hand
## (ADR 0166). The rows of the readings come from DEVICE_READINGS and are not written again. Exclusive keys, value
## ranges and checks that need the whole configuration stay with the platform that owns them.
##
## The module imports nothing from ESPHome, so a script on the host can read it.

from dataclasses import dataclass

from .device_tables import DEVICE_FEATURES, DEVICE_READINGS

# === The condition ===


@dataclass(frozen=True)
class Condition:
    """Which device kinds a key is for. A kind is a set of capability names (``device_features()``) and whether the
    entry declares an ``io_device_type`` at all.

    The same class says what validation allows and what a suggested YAML offers. ``active_values``, ``declared_type``,
    ``requires`` and ``forbids`` decide what is allowed; ``low_power`` and ``never`` only narrow what is offered.
    """

    ## The kind needs at least one of these capabilities.
    requires: tuple = ()
    ## The kind must not have this capability.
    forbids: str | None = None
    ## The key is refused when the entry declares no ``io_device_type``: nothing says what the device is.
    declared_type: bool = False
    ## The condition applies only when the key's value is one of these (``(True,)`` for a flag that is on). None: it
    ## applies whenever the key is present.
    active_values: tuple | None = None
    ## Offered only for a device that reports low power (a battery or solar device).
    low_power: bool = False
    ## Never offered, whatever the kind.
    never: bool = False


def condition_holds(condition, features, declared, low_power=False):
    """True when a kind meets ``condition``.

    @param features The capability names of the kind (an empty set when nothing is declared).
    @param declared True when the entry declares an ``io_device_type``.
    @param low_power True when the device reports low power; only a condition that asks for it looks at it.
    """
    if condition.never or (condition.low_power and not low_power):
        return False
    if not declared:
        return not condition.declared_type
    if condition.requires and not features.intersection(condition.requires):
        return False
    return condition.forbids is None or condition.forbids not in features


def condition_applies(condition, value):
    """True when a key with ``value`` is subject to ``condition``: always, or only for the values it is active on."""
    return condition.active_values is None or value in condition.active_values


# === The rows ===

SHOWN_ACTIVE = "active"
SHOWN_COMMENT = "comment"


@dataclass(frozen=True)
class OptionalKey:
    """One optional YAML key of a platform."""

    ## The platform (``climate``, ``water_heater``, ``cover``, ``light`` or ``sensor``).
    platform: str
    ## The YAML key.
    key: str
    ## The value a suggested YAML shows, as data (a scalar, or a mapping for an entity's block).
    example: object
    ## ``SHOWN_ACTIVE`` or ``SHOWN_COMMENT``: how a suggested YAML shows the key.
    shown: str
    ## What validation allows.
    allow: Condition = Condition()
    ## What a suggested YAML offers beyond ``allow``; None offers the key wherever it is allowed.
    offer: Condition | None = None
    ## What to do on a declared kind the key is refused on, for a key whose capability is carried by too many kinds to
    ## list or is a restriction (``{key}`` stands for the key). Empty: the message names the kinds to declare.
    remove_hint: str = ""
    ## A reason added to the message that names the kinds to declare.
    note: str = ""


def offered(row, features, declared, low_power=False):
    """True when a suggested YAML offers ``row`` for a kind: the key is allowed there and the row's own narrowing
    holds. A row can only narrow what is offered, never widen it."""
    return condition_holds(row.allow, features, declared) and (
        row.offer is None or condition_holds(row.offer, features, declared, low_power)
    )


# The keys that need a capability and are not readings. A key with no condition is allowed on every device of its
# platform. Keys that are shown only as a comment cost the owner a decision: an entity, a radio read or a time source.
_HAND_ROWS = (
    OptionalKey("climate", "min_temperature", -40.0, SHOWN_COMMENT,
                Condition(requires=("TEMPERATURE_RANGE",), declared_type=True),
                note="a heat pump uses a fixed range"),
    OptionalKey("climate", "max_temperature", 80.0, SHOWN_COMMENT,
                Condition(requires=("TEMPERATURE_RANGE",), declared_type=True),
                note="a heat pump uses a fixed range"),
    OptionalKey("climate", "sync_clock", True, SHOWN_COMMENT,
                Condition(requires=("HEATER_CLOCK",), declared_type=True, active_values=(True,))),
    OptionalKey("climate", "night_light", {"name": "Night Light"}, SHOWN_COMMENT,
                Condition(requires=("NIGHT_LIGHT",), declared_type=True)),
    OptionalKey("water_heater", "heating_source", {"name": "Heating Source"}, SHOWN_COMMENT,
                Condition(requires=("HOT_WATER_REPORTS_HEAT_PUMP",), declared_type=True)),
    OptionalKey("water_heater", "current_temperature_probe", "top", SHOWN_COMMENT,
                Condition(requires=("HOT_WATER_TOP_PROBE",), declared_type=True, active_values=("top",)),
                note="every other water heater has the main probe only"),
    OptionalKey("water_heater", "sync_clock", True, SHOWN_COMMENT,
                Condition(requires=("HOT_WATER_READABLE_CLOCK", "HOT_WATER_CLOCK"), declared_type=True,
                          active_values=(True,))),
    OptionalKey("water_heater", "clock_difference", {"name": "Clock Difference"}, SHOWN_COMMENT,
                Condition(requires=("HOT_WATER_READABLE_CLOCK",), declared_type=True)),
    OptionalKey("water_heater", "heating_slots", {"name": "Heating Slots"}, SHOWN_COMMENT,
                Condition(requires=("HOT_WATER_HEATING_PROGRAM",), declared_type=True)),
    OptionalKey("water_heater", "absence_start", {"name": "Absence Start"}, SHOWN_COMMENT,
                Condition(requires=("HOT_WATER_AWAY_FLAG",), declared_type=True)),
    OptionalKey("water_heater", "absence_end", {"name": "Absence End"}, SHOWN_COMMENT,
                Condition(requires=("HOT_WATER_AWAY_FLAG",), declared_type=True)),
    OptionalKey("water_heater", "boost", {"name": "Boost"}, SHOWN_COMMENT),
    OptionalKey("cover", "silent", True, SHOWN_COMMENT,
                Condition(requires=("EXTENDED_POSITION_FRAME",)),
                remove_hint="this device takes no travel-speed parameter; remove {key}:"),
    OptionalKey("cover", "travel_speed", "fast", SHOWN_COMMENT,
                Condition(requires=("EXTENDED_POSITION_FRAME",)),
                remove_hint="this device takes no travel-speed parameter; remove {key}:"),
    OptionalKey("cover", "invert_position", True, SHOWN_COMMENT),
    OptionalKey("cover", "status_refresh_interval", "1h", SHOWN_COMMENT),
    OptionalKey("cover", "automation_lock", True, SHOWN_COMMENT),
    OptionalKey("cover", "optimistic_state", True, SHOWN_COMMENT),
    OptionalKey("light", "dimmable", True, SHOWN_COMMENT,
                Condition(forbids="MAIN_PARAMETER_ONLY", active_values=(True,)),
                remove_hint="this light is on/off only (KLF 200 Appendix 2); remove {key}:"),
    OptionalKey("sensor", "update_interval", "1h", SHOWN_COMMENT),
)

# The keys every device-bound platform takes, whatever the device, and keys that are no longer valid: they are no
# optional key of a device kind, so they have no row. The coverage test names a platform key that is neither here nor
# in the table.
GENERAL_KEYS = {
    "name": "every entity has one",
    "home_io_control_id": "the hub the entity belongs to, found by ESPHome",
    "io_device_id": "the device's address, which the entity is for",
    "io_device_type": "declares the kind; the keys of the table read it",
    "io_subtype": "declares the kind; the keys of the table read it",
    "io_model": "declares the kind; the keys of the table read it",
    "linked_remotes": "the remotes that control the device; any device may have them",
    "status_poll_interval": "how often any device is polled",
    "low_power": "tells the hub a device sleeps; any device may",
    "system_key": "a key this one device keeps of its own; any device may",
    "central_heating_mode_switch": "a removed key, refused by its own message",
}


# An example poll interval of a reading that is read on a schedule: above the floor of every such reading.
READING_INTERVAL_EXAMPLE = "1h"


def _title(key):
    """A display name for the example block of a reading's entity: ``room_temperature`` -> ``Room Temperature``."""
    return key.replace("_", " ").title()


def _offer_of(entry):
    """The offer condition a reading's row asks for (``offer`` of DEVICE_READINGS): "never" or "low_power"; None for
    none."""
    kind = entry.get("offer")
    if kind is None:
        return None
    return {"never": Condition(never=True), "low_power": Condition(low_power=True)}[kind]


def _reading_rows():
    """The rows of the readings: a reading's key, the key of the entity that writes it and the key that declares it by
    presence, each from DEVICE_READINGS. A key several readings share has one row that needs any of their
    capabilities."""
    keys = {}
    for entry in DEVICE_READINGS.values():
        feature = entry["feature"]
        platform = entry["platform"]
        for field in ("key", "setting_key", "opt_in_key"):
            key = entry.get(field)
            if key is None:
                continue
            slot = keys.setdefault((platform, key), {"requires": [], "entry": entry, "field": field})
            if feature is not None and feature not in slot["requires"]:
                slot["requires"].append(feature)
    rows = {}
    for (platform, key), slot in keys.items():
        entry = slot["entry"]
        if slot["field"] == "opt_in_key":
            example = READING_INTERVAL_EXAMPLE if "min_interval_ms" in entry else True
        else:
            example = {"name": _title(key)}
        rows[(platform, key)] = OptionalKey(
            platform, key, example, SHOWN_COMMENT,
            Condition(requires=tuple(slot["requires"]), declared_type=bool(slot["requires"])),
            _offer_of(entry),
        )
    return rows


def optional_keys():
    """Every optional key as ``{(platform, key): OptionalKey}``: the rows of the readings, read from DEVICE_READINGS at
    each call so a table changed in a test is followed, then the hand-written rows."""
    rows = _reading_rows()
    for row in _HAND_ROWS:
        if (row.platform, row.key) in rows:
            raise ValueError(f"{row.platform} {row.key} is a row of DEVICE_READINGS and of the hand-written rows")
        rows[(row.platform, row.key)] = row
    return rows


def keys_of(platform):
    """The rows of one platform, in table order."""
    return [row for row in optional_keys().values() if row.platform == platform]


# === Which kinds a capability belongs to ===


def _split_kind(row_name):
    """(io_device_type name, subtype, model name or None) of a DEVICE_FEATURES key."""
    parts = row_name.split("/")
    return parts[0], int(parts[1]) if len(parts) > 1 else 0, parts[2] if len(parts) > 2 else None


def kinds_with(capabilities):
    """The kinds (io_device_type name, io_subtype, io_model name or None) whose row carries any of ``capabilities``, in
    table order. A row is one kind; a subtype or model with no row of its own is no kind here."""
    wanted = set(capabilities)
    return [_split_kind(name) for name, features in DEVICE_FEATURES.items() if wanted.intersection(features)]


def _type_has_several_kinds(type_name):
    """True when ``type_name`` has a subtype or a model row besides its own, so a declaration needs ``io_subtype``."""
    return any(name.startswith(type_name + "/") for name in DEVICE_FEATURES)


def _list_or(items):
    """``a``, ``a or b``, ``a, b or c``."""
    return items[0] if len(items) == 1 else ", ".join(items[:-1]) + " or " + items[-1]


def _describe_group(type_name, subtype, models, bare):
    """What to declare for the kinds of one (io_device_type, io_subtype): the type and subtype, then the model.

    @param models The io_model names with the capability.
    @param bare True when the kind without an io_model has it.
    """
    head = f"io_device_type: {type_name}"
    if subtype != 0 or _type_has_several_kinds(type_name):
        head += f", io_subtype: {subtype}"
    if not models:
        # The kind without a model is the only one; say so where the type has models, so none is declared by mistake.
        has_models_below = any(name.startswith(f"{type_name}/{subtype}/") for name in DEVICE_FEATURES)
        return f"{head} and no io_model" if has_models_below else head
    choices = (["no io_model"] if bare else []) + [f"io_model: {model}" for model in models]
    if len(choices) == 1:
        return f"{head} and {choices[0]}"
    return f"{head} and either {_list_or(choices)}"


def describe_kinds(kinds):
    """The declarations that make a config one of ``kinds``, as a sentence part: one clause for each (type, subtype),
    joined by ``; or``. Names ``io_device_type``, ``io_subtype`` and ``io_model``, the keys a user sets."""
    groups = {}
    for type_name, subtype, model in kinds:
        group = groups.setdefault((type_name, subtype), {"models": [], "bare": False})
        if model is None:
            group["bare"] = True
        else:
            group["models"].append(model)
    return "; or ".join(
        _describe_group(type_name, subtype, group["models"], group["bare"])
        for (type_name, subtype), group in groups.items()
    )


def needs_sentence(row, value=None):
    """What to tell a user whose kind cannot use ``row``'s key: the key, the kinds to declare and the row's note.

    @param value The key's value, named when the row applies to some values only (``current_temperature_probe: top``).
    """
    kinds = kinds_with(row.allow.requires)
    if not kinds:
        raise ValueError(f"no kind has {row.allow.requires} that {row.platform} {row.key} needs")
    subject = row.key if row.allow.active_values is None or isinstance(value, bool) else f"{row.key}: {value}"
    text = f"{subject} needs {describe_kinds(kinds)}"
    return f"{text}; {row.note}" if row.note else text
