## @file
## @brief Shared ESPHome codegen for IO-Homecontrol device-bound platforms.
## @ingroup hioc_codegen
##
## The cover, light, switch, lock, fan, climate and water_heater platforms all bind an ESPHome entity to a hub
## device: the same config keys, the same auto-generated companion diagnostic sensors
## (device name, active issue, RSSI, last contact, exchange failures, unconfirmed exchanges,
## last commanded by, last command source), and the same to_code() wiring (set_parent /
## set_device_id / device type / subtype / poll interval / linked remotes). This module is the
## single home for that shared logic so a change lands in one place instead of in each — platform
## files call one
## inject_companion_sensor_ids() post-validator and one create_companion_sensors()
## to_code() helper. Any other device-bound companion (a button, switch, select or extra sensor)
## is declared by a platform table through inject_companion_ids() and created with
## create_companion(); the platform files keep their tables, schema arguments and extra setters.

import functools
import logging

import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.components import binary_sensor, number, select, sensor, switch, text_sensor
from esphome.const import (
    CONF_DISABLED_BY_DEFAULT,
    CONF_ID,
    CONF_NAME,
    ENTITY_CATEGORY_CONFIG,
    ENTITY_CATEGORY_DIAGNOSTIC,
    STATE_CLASS_MEASUREMENT,
    STATE_CLASS_TOTAL_INCREASING,
)
from esphome.components.sensor import DEVICE_CLASS_SIGNAL_STRENGTH

from . import (
    home_io_control_ns,
    IOHomeControlComponent,
    CONF_HOME_IO_CONTROL_ID,
    CONF_LOW_POWER,
    device_type_expression,
    inherit_esphome_device,
    validate_device_id,
    validate_device_type,
    validate_linked_remote_entry,
    validate_status_poll_interval,
)
from .generated_entities import create_generated_entity, declare_generated_entity
from .hub_names import (
    CONF_IO_DEVICE_ID,
    CONF_IO_DEVICE_TYPE,
    CONF_LINKED_REMOTES,
    CONF_OPTIMISTIC_STATE,
    CONF_SYSTEM_KEY,
)
from .hub_validators import (
    DEVICE_MODEL_OPTIONS,
    DEVICE_READINGS,
    READING_REMOVE_HINTS,
    check_feature_name,
    device_features,
    device_model_expression,
    device_models,
    device_type_name,
    kind_is_experimental,
    type_offers_feature,
    validate_device_model_name,
    validate_sensitive_system_key,
)
from .optional_keys import condition_applies, condition_holds, keys_of, needs_sentence

_LOGGER = logging.getLogger(__name__)

# The published page that tells a user how to report a device; the anchor is the one the docs site
# generates for the "Reporting unsupported devices" heading of the contributing page.
REPORTING_DEVICES_URL = (
    "https://laberning.github.io/home_io_control/contributing.html#reporting-unsupported-devices"
)

# Shared YAML config keys used by every device-bound platform (CONF_IO_DEVICE_ID and
# CONF_LINKED_REMOTES come from hub_names.py).
CONF_DEVICE_TYPE = CONF_IO_DEVICE_TYPE
CONF_SUBTYPE = "io_subtype"
# A product model below io_device_type / io_subtype, for products that report the same wire type but
# need different handling (ADR 0067). Only a few (type, subtype) offer one (hub_validators.device_models()).
CONF_MODEL = "io_model"
CONF_STATUS_POLL_INTERVAL = "status_poll_interval"

# Internal config key for the companion device-name sensor ID (injected by post-validator).
CONF_DEVICE_NAME_SENSOR_ID = "_device_name_sensor_id"
# Internal config key for the companion active-issue sensor ID (injected by post-validator).
CONF_ACTIVE_ISSUE_SENSOR_ID = "_active_issue_sensor_id"
# Internal config keys for the companion link-health sensor IDs (injected by post-validator).
CONF_RSSI_SENSOR_ID = "_rssi_sensor_id"
CONF_LAST_CONTACT_SENSOR_ID = "_last_contact_sensor_id"
CONF_EXCHANGE_FAILURES_SENSOR_ID = "_exchange_failures_sensor_id"
CONF_UNCONFIRMED_EXCHANGES_SENSOR_ID = "_unconfirmed_exchanges_sensor_id"
# Internal config keys for the companion last-command sensor IDs (injected by post-validator).
CONF_LAST_COMMANDED_BY_SENSOR_ID = "_last_commanded_by_sensor_id"
CONF_LAST_COMMAND_SOURCE_SENSOR_ID = "_last_command_source_sensor_id"

IOHomeDeviceNameTextSensor = home_io_control_ns.class_(
    "IOHomeDeviceNameTextSensor", text_sensor.TextSensor, cg.Component
)
IOHomeActiveIssueTextSensor = home_io_control_ns.class_(
    "IOHomeActiveIssueTextSensor", text_sensor.TextSensor, cg.Component
)
# The generic entities that show a named device reading (platform_device_readings.h) and the heater setting switch
# (platform_climate_controls.h), and the readings they are named after (device_readings.h DeviceReading).
IOHomeDeviceReadingSensor = home_io_control_ns.class_(
    "IOHomeDeviceReadingSensor", sensor.Sensor, cg.Component
)
IOHomeDeviceReadingBinarySensor = home_io_control_ns.class_(
    "IOHomeDeviceReadingBinarySensor", binary_sensor.BinarySensor, cg.Component
)
IOHomeDeviceReadingTextSensor = home_io_control_ns.class_(
    "IOHomeDeviceReadingTextSensor", text_sensor.TextSensor, cg.Component
)
IOHomeHeaterSettingSwitch = home_io_control_ns.class_(
    "IOHomeHeaterSettingSwitch", switch.Switch, cg.Component
)
IOHomeHeaterSettingNumber = home_io_control_ns.class_(
    "IOHomeHeaterSettingNumber", number.Number, cg.Component
)
IOHomeRunLengthNumber = home_io_control_ns.class_(
    "IOHomeRunLengthNumber", IOHomeHeaterSettingNumber
)
IOHomeHeaterSettingSelect = home_io_control_ns.class_(
    "IOHomeHeaterSettingSelect", select.Select, cg.Component
)
DeviceReading = home_io_control_ns.enum("DeviceReading", is_class=True)
# The address of a reading of a zone above 1 (device_readings.h).
ReadingRef = home_io_control_ns.class_("ReadingRef")

IOHomeRssiSensor = home_io_control_ns.class_("IOHomeRssiSensor", sensor.Sensor, cg.Component)
IOHomeLastContactSensor = home_io_control_ns.class_(
    "IOHomeLastContactSensor", sensor.Sensor, cg.Component
)
IOHomeExchangeFailuresSensor = home_io_control_ns.class_(
    "IOHomeExchangeFailuresSensor", sensor.Sensor, cg.Component
)
IOHomeUnconfirmedExchangesSensor = home_io_control_ns.class_(
    "IOHomeUnconfirmedExchangesSensor", sensor.Sensor, cg.Component
)
IOHomeLastCommandedByTextSensor = home_io_control_ns.class_(
    "IOHomeLastCommandedByTextSensor", text_sensor.TextSensor, cg.Component
)
IOHomeLastCommandSourceTextSensor = home_io_control_ns.class_(
    "IOHomeLastCommandSourceTextSensor", text_sensor.TextSensor, cg.Component
)


# (id key, ID suffix, codegen class, condition) of every auto-generated companion sensor. The
# condition is None: they exist for every device-bound entity.
_COMPANION_SENSOR_IDS = (
    (CONF_DEVICE_NAME_SENSOR_ID, "device_name_sensor", IOHomeDeviceNameTextSensor, None),
    (CONF_ACTIVE_ISSUE_SENSOR_ID, "active_issue_sensor", IOHomeActiveIssueTextSensor, None),
    (CONF_RSSI_SENSOR_ID, "rssi_sensor", IOHomeRssiSensor, None),
    (CONF_LAST_CONTACT_SENSOR_ID, "last_contact_sensor", IOHomeLastContactSensor, None),
    (
        CONF_EXCHANGE_FAILURES_SENSOR_ID,
        "exchange_failures_sensor",
        IOHomeExchangeFailuresSensor,
        None,
    ),
    (
        CONF_UNCONFIRMED_EXCHANGES_SENSOR_ID,
        "unconfirmed_exchanges_sensor",
        IOHomeUnconfirmedExchangesSensor,
        None,
    ),
    (
        CONF_LAST_COMMANDED_BY_SENSOR_ID,
        "last_commanded_by_sensor",
        IOHomeLastCommandedByTextSensor,
        None,
    ),
    (
        CONF_LAST_COMMAND_SOURCE_SENSOR_ID,
        "last_command_source_sensor",
        IOHomeLastCommandSourceTextSensor,
        None,
    ),
)


def companion_entity_name(config, suffix):
    """Derive a companion entity's name from the parent entity name and a suffix."""
    base_name = config.get(CONF_NAME, "")
    if base_name:
        return f"{base_name} {suffix}"
    return suffix


def companion_id_base(config, parent_id_key):
    """Return the shared ID prefix for a platform's companion entity IDs.

    ESPHome 2026.x sizes its runtime component vector (StaticVector) from the number of
    component IDs known at the end of schema validation — before to_code() runs.  If
    companion entities are only created inside to_code(), their IDs are not counted and
    the StaticVector overflows at runtime, silently dropping later components whose
    setup() then never executes.  Companion IDs must therefore be declared during
    validation, and they all share the prefix returned here.

    ``parent_id_key`` differs per platform: light reads the entity ID from
    CONF_OUTPUT_ID, while cover, switch and lock read it from CONF_ID. Falls back to the
    entity's CONF_ID (the sibling LightState, for light) when parent_id_key's own field wasn't
    manually set, then to a sanitized form of the entity name. Raises cv.Invalid when neither an
    explicit id: nor a non-empty name: is available to derive a unique prefix from — reachable via
    the `name: ""`/`name: None` device-name idiom (see validate_entity_name()) without an id:.
    """
    from esphome.helpers import sanitize

    parent_id = config[parent_id_key]
    if parent_id.id:
        return parent_id.id
    # Light's parent_id_key is CONF_OUTPUT_ID (the LightOutput), which has no YAML-settable id:
    # of its own — a user's `id:` lands on CONF_ID (the sibling LightState) instead. Check that
    # before giving up, so an explicit id: still anchors the empty-name idiom on a light. This is
    # a no-op for cover/switch/lock, where parent_id_key already *is* CONF_ID.
    if parent_id_key != CONF_ID:
        sibling_id = config.get(CONF_ID)
        if sibling_id is not None and sibling_id.id:
            return sibling_id.id
    # When no explicit id: is given, ESPHome auto-generates it after validation.
    # At this point .id may still be None, so derive from the entity name instead.
    if not config[CONF_NAME]:
        # An empty name is ESPHome's device-name idiom (see esphome/core/entity_helpers.py's
        # get_base_entity_object_id() — the entity then displays as just the sub-device's name).
        # Without an explicit id: to fall back on, every such entity on the same platform would
        # sanitize down to the same empty prefix and collide on companion IDs like
        # "_favorite_button"/"_device_name_sensor" instead of failing loudly.
        #
        # The message names both spellings: validate_entity_name() has already normalized
        # `name: None`/`name: none` to "" by now, so a user who wrote the literal would otherwise
        # be told their name is "empty" without that word appearing anywhere in their YAML.
        raise cv.Invalid(
            'An entity using the device-name idiom — name: "", or the YAML literal name: None / '
            "name: none, which normalize to the same empty name — must also declare an explicit "
            "id:, otherwise its companion entity IDs cannot be derived uniquely."
        )
    return sanitize(config[CONF_NAME]).lower()


def has_feature(feature):
    """Condition for a companion spec: the declared kind has the capability named `feature`.

    A config that declares no io_device_type has no capabilities, so the companion is not created
    (see declared_features()). A name that is no capability raises ValueError when the spec is built.
    """
    check_feature_name(feature)

    def condition(config):
        return declared_has_feature(config, feature)

    return condition


def inject_companion_ids(config, specs, parent_id_key):
    """Declare a platform's companion entity IDs during schema validation.

    ``specs`` is a tuple of ``(id key, ID suffix, codegen class, condition)``; each row whose
    condition holds puts an ``ID`` declared as ``<base>_<suffix>`` under ``config[id key]``, where
    ``<base>`` is companion_id_base(). The condition is ``None`` (always), a config key that must be
    present, or a function of the config (has_feature(), or e.g. a boolean option). The platform
    creates the entity from the same id key in to_code(), see create_companion(). See
    companion_id_base() for why the IDs must be declared at validation time; the declaration (the entity's ID and,
    with `mqtt:`, that of its MQTT part) is declare_generated_entity()'s.
    """
    base = companion_id_base(config, parent_id_key)
    for id_key, id_suffix, entity_class, condition in specs:
        if condition is None:
            wanted = True
        elif callable(condition):
            wanted = condition(config)
        else:
            wanted = condition in config
        if wanted:
            declare_generated_entity(config, id_key, f"{base}_{id_suffix}", entity_class)
    return config


def inject_companion_sensor_ids(config, parent_id_key):
    """Declare every auto-generated companion sensor ID during schema validation.

    Shared post-validator body for every device-bound platform: inject_companion_ids() over
    _COMPANION_SENSOR_IDS.
    """
    return inject_companion_ids(config, _COMPANION_SENSOR_IDS, parent_id_key)


def validate_entity_name(value):
    """Validate a device-bound platform's `name:`, keeping it required but honoring ESPHome's
    device-name idiom (`name: ""` or the YAML literal `name: None`/`none` — both mean "this
    entity displays as just its sub-device's name", see companion_id_base()'s empty-name path).

    ENTITY_BASE_SCHEMA's own Optional(CONF_NAME) validator (`esphome.config_validation
    ._validate_entity_name`) never runs for these platforms — platform_schema_extension()
    overrides that key with a Required one — so its None -> "" conversion, its NAME_MAX_LENGTH
    check, and its '/' handling all have to be reapplied here. Delegating rather than
    reimplementing keeps `name: ""` / `name: None` behaving exactly as they do in every other
    ESPHome component, including upstream's own asymmetry: `name: None` additionally requires
    `esphome: friendly_name:` to be set (matching Home Assistant's own null-name convention),
    while `name: ""` does not.
    """
    # Private, but it is the only place these rules live; a vendored copy would silently drift.
    value = cv._validate_entity_name(value)
    # `_entity_base_validator` normally turns a None result into "" for us, but it only runs for
    # schemas that did not override CONF_NAME the way platform_schema_extension() does.
    return "" if value is None else value


def platform_schema_extension():
    """Return the shared schema keys every device-bound platform extends with."""
    return {
        cv.Required(CONF_NAME): validate_entity_name,
        cv.GenerateID(CONF_HOME_IO_CONTROL_ID): cv.use_id(IOHomeControlComponent),
        cv.Required(CONF_IO_DEVICE_ID): validate_device_id,
        cv.Optional(CONF_DEVICE_TYPE): validate_device_type,
        cv.Optional(CONF_SUBTYPE): cv.int_range(min=0, max=63),
        cv.Optional(CONF_MODEL): validate_device_model_name,
        cv.Optional(CONF_LINKED_REMOTES): cv.ensure_list(validate_linked_remote_entry),
        cv.Optional(CONF_STATUS_POLL_INTERVAL): validate_status_poll_interval,
        cv.Optional(CONF_LOW_POWER): cv.boolean,
        # A key this one device keeps of its own, for a device that does not share the hub's
        # (ADR 0053). Same validator as the hub's system_key; `!secret` works as for any string.
        # cv.sensitive, as on the hub and the 1W controllers, so `esphome config` and the
        # dashboard mask the key instead of printing it.
        cv.Optional(CONF_SYSTEM_KEY): validate_sensitive_system_key,
    }


def config_model(config):
    """The DEVICE_MODEL_OPTIONS value of the entry's io_model:, 0 when it declares none."""
    return DEVICE_MODEL_OPTIONS.get(config.get(CONF_MODEL), 0)


def _kind_label(device_type, subtype, model=None):
    """The declared kind as a user wrote it: the io_device_type name (or hex value) and, when set,
    io_subtype and io_model."""
    name = device_type_name(device_type) or f"0x{device_type:02X}"
    details = []
    if subtype != 0:
        details.append(f"io_subtype {subtype}")
    if model is not None:
        details.append(f"io_model {model}")
    return f"{name} ({', '.join(details)})" if details else name


def validate_device_model(config):
    """Accept io_model: only where the declared io_device_type / io_subtype offers that model.

    A post-validator for every device-bound platform. A model is a row below a (type, subtype)
    (ADR 0067), so it means nothing without both keys; the error names the models the declared kind
    offers, or says it offers none.
    """
    if CONF_MODEL not in config:
        return config
    model = config[CONF_MODEL]
    if CONF_DEVICE_TYPE not in config or CONF_SUBTYPE not in config:
        raise cv.Invalid(
            f"io_model: {model} needs io_device_type and io_subtype: a model is a product below a "
            "device type and subtype",
            path=[CONF_MODEL],
        )
    device_type = config[CONF_DEVICE_TYPE]
    subtype = config[CONF_SUBTYPE]
    offered = device_models(device_type, subtype)
    if model not in offered:
        choices = f"it offers: {', '.join(offered)}" if offered else "it has no models"
        raise cv.Invalid(
            f"io_model: {model} is not a model of {_kind_label(device_type, subtype)}; {choices}",
            path=[CONF_MODEL],
        )
    return config


def warn_if_experimental_kind(config):
    """Warn, without rejecting, that the declared kind is not yet confirmed on a real device.

    A post-validator for every device-bound platform. The config is legal and still transmits, so
    this logs one warning (the pattern of the other warn-only validators) that names the kind and
    points at the page for reporting a result. A config that declares no kind passes silently.
    """
    if CONF_DEVICE_TYPE in config:
        device_type = config[CONF_DEVICE_TYPE]
        subtype = config.get(CONF_SUBTYPE, 0)
        if kind_is_experimental(device_type, subtype):
            _LOGGER.warning(
                "home_io_control: %s is not yet confirmed on a real device, so it may not behave as "
                "described. If you try it, please report the result: %s",
                _kind_label(device_type, subtype, config.get(CONF_MODEL)),
                REPORTING_DEVICES_URL,
            )
    return config


def deprecated_key(key, replacement):
    """Build a post-validator that warns, without rejecting, about a key that is being retired.

    The first stage of retiring a key: the config stays legal and behaves as before, and one
    warning names the entity, says the key will become a config error, and gives the replacement.
    The second stage swaps this validator for one that raises cv.Invalid with the same replacement.

    @param key The YAML key being retired.
    @param replacement Called with the validated config when the key is present; returns the
        sentence(s) saying what to write instead and what changes in Home Assistant.
    """

    def validator(config):
        if key in config:
            _LOGGER.warning(
                "home_io_control: '%s' uses '%s:', which is deprecated and will become a config "
                "error. %s",
                config.get(CONF_NAME) or config[CONF_ID].id or "this entity",
                key,
                replacement(config),
            )
        return config

    return validator


def declared_features(config):
    """The capabilities (a frozenset of names) of the kind an entry declares (io_device_type,
    io_subtype, io_model).

    Empty when the entry declares no io_device_type: nothing at validation time says what the device
    is, so it has no feature a validator may rely on.
    """
    if CONF_DEVICE_TYPE not in config:
        return frozenset()
    return device_features(config[CONF_DEVICE_TYPE], config.get(CONF_SUBTYPE, 0), config_model(config))


def declared_has_feature(config, feature):
    """True when the kind an entry declares has the capability named `feature` (see declared_features())."""
    return check_feature_name(feature) in declared_features(config)


# A heater's or a water heater's state moves over minutes and its poll costs one radio exchange per register,
# so these platforms raise the status_poll_interval floor well above the cover floor
# (hub_names.MIN_STATUS_POLL_INTERVAL_MS). Without the key the hub polls them every five minutes.
MIN_REGISTER_POLL_INTERVAL_MS = 60000


def optimistic_state_schema():
    """The `optimistic_state:` key of the platforms that can show a requested value ahead of the device's answer (cover,
    climate, water_heater, sensor): optional, on by default. wire_device_binding() hands it to the entity, which keeps
    it with the device record, so it holds for every entity of that device."""
    return {cv.Optional(CONF_OPTIMISTIC_STATE, default=True): cv.boolean}


def validate_register_poll_interval(config, platform):
    """Raise the status_poll_interval floor to one minute on a platform whose poll reads registers.

    A post-validator for climate and water_heater, bound to the platform name with functools.partial so the
    message says which one. The key itself is accepted by the shared platform schema.
    """
    interval = config.get(CONF_STATUS_POLL_INTERVAL)
    if interval is not None and interval.total_milliseconds < MIN_REGISTER_POLL_INTERVAL_MS:
        raise cv.Invalid(
            f"status_poll_interval must be at least {MIN_REGISTER_POLL_INTERVAL_MS}ms for the "
            f"{platform} platform: its poll is one radio exchange per register",
            path=[CONF_STATUS_POLL_INTERVAL],
        )
    return config


def require_kind_with(config, subject, feature, reason):
    """Reject a config whose declared kind lacks the capability ``feature``, for a platform that cannot work without it.

    Only fires when the config declares ``io_device_type``: without a kind nothing says what the device can do, and a
    platform that needs one checks for it first. ``subject`` is what is refused (named in the message) and ``reason``
    says what to do about it. The capabilities that optional keys need are rows of optional_keys.py, checked by
    validate_optional_keys().
    """
    if CONF_DEVICE_TYPE not in config or check_feature_name(feature) in declared_features(config):
        return
    label = _kind_label(config[CONF_DEVICE_TYPE], config.get(CONF_SUBTYPE, 0), config.get(CONF_MODEL))
    raise cv.Invalid(f"{subject} is not available on {label}: {reason}")


async def wire_device_binding(var, parent, config):
    """Emit the shared to_code() wiring that binds an entity to its hub device.

    Covers set_parent / set_device_id, the optional device type / subtype / model / status
    poll interval / low-power class, and the linked-remotes registration loop —
    identical across every device-bound platform.
    """
    cg.add(var.set_parent(parent))
    cg.add(var.set_device_id(config[CONF_IO_DEVICE_ID]))

    if CONF_DEVICE_TYPE in config:
        cg.add(var.set_device_type(device_type_expression(config[CONF_DEVICE_TYPE])))
    if CONF_SUBTYPE in config:
        cg.add(var.set_subtype(config[CONF_SUBTYPE]))
    if CONF_MODEL in config:
        cg.add(var.set_device_model(device_model_expression(config_model(config))))
    if CONF_STATUS_POLL_INTERVAL in config:
        cg.add(
            var.set_status_poll_interval(
                config[CONF_STATUS_POLL_INTERVAL].total_milliseconds
            )
        )
    if CONF_LOW_POWER in config:
        cg.add(var.set_low_power(config[CONF_LOW_POWER]))
    if CONF_SYSTEM_KEY in config:
        cg.add(var.set_system_key(config[CONF_SYSTEM_KEY]))
    if CONF_OPTIMISTIC_STATE in config:
        cg.add(var.set_optimistic_state(config[CONF_OPTIMISTIC_STATE]))

    if CONF_LINKED_REMOTES in config:
        for remote_id in config[CONF_LINKED_REMOTES]:
            if remote_id.startswith("class:"):
                # validate_linked_remote_entry() already normalized this to 'class:0x<HH>'.
                type_value = int(remote_id.split(":", 1)[1], 16)
                cg.add(
                    parent.add_linked_remote_class(
                        device_type_expression(type_value),
                        config[CONF_IO_DEVICE_ID],
                    )
                )
            else:
                cg.add(parent.add_linked_remote(remote_id, config[CONF_IO_DEVICE_ID]))


async def create_companion(
    config, parent, *, schema, new_entity, id_key, name, overrides=None, **new_kwargs
):
    """Create one device-bound companion entity and return it, so a caller can add its own setters.

    The entity is built by create_generated_entity() from the platform's schema for its kind (``schema``, e.g.
    ``sensor.sensor_schema(IOHomeRssiSensor, ...)``) over ``{name, **overrides}`` and the IDs inject_companion_ids()
    declared under ``id_key`` in ``config``. It joins the parent's ESPHome sub-device and is bound to the hub
    (``set_parent``, ``set_device_id``). ``new_entity`` is the platform's ``new_<kind>()`` coroutine and receives
    ``new_kwargs`` (the select's options).

    The parent's sub-device is copied in before the schema runs: the schema includes ESPHome's
    duplicate-name check, which counts a name once per sub-device, so a companion checked without
    it would collide with the same companion of a nameless entity on another sub-device.
    """
    entity = await create_generated_entity(
        config,
        id_key,
        parent,
        schema=schema,
        new_entity=new_entity,
        values=inherit_esphome_device({CONF_NAME: name, **(overrides or {})}, config),
        **new_kwargs,
    )
    cg.add(entity.set_device_id(config[CONF_IO_DEVICE_ID]))
    return entity


async def create_user_companion(config, parent, *, new_entity, entity_config):
    """Create one device-bound companion whose config the user's YAML already supplied.

    For opt-in companions declared as nested schemas of the platform (the water heater's energy
    sensor, ...): they carry their own ID, name and options, so only the shared binding of
    create_companion() applies. Its ESPHome sub-device is already in ``entity_config``: the platform's
    inherit_device_into_nested() pre-validator copied the parent's (or the block's own was kept), so the
    duplicate-name check saw it.
    """
    entity = await new_entity(entity_config)
    await cg.register_component(entity, entity_config)
    cg.add(entity.set_parent(parent))
    cg.add(entity.set_device_id(config[CONF_IO_DEVICE_ID]))
    return entity


# === Device readings ===
#
# The mirror DEVICE_READINGS says, for every reading, what the codegen builds and how it is declared. A reading with a
# YAML key is an optional entity of a main entity: the climate entity takes the heater's, the water heater the water
# heater's, the `sensor:` platform the data objects' (the mirror's "platform" says which). Each key is an entity of its
# own that shows the reading; on a heater it costs the hub a read of the reading's registers at every poll (a scheduled
# transfer read of its data object, or nothing for a status reading or a water heater's reading, which its poll reads
# anyway) and only some kinds have them, so it needs the capability of its row. A reading with a companion is an entity every device
# with the capability gets, named after the main entity. The table drives the schema, the capability check, the IDs
# and the code, so a new reading is a row there and in C++, never new codegen.

# The platforms that offer readings (the mirror's "platform" of a reading). A key or a companion belongs to one platform
# only: the heater's `energy:` key is the climate platform's, the water heater's the water_heater platform's.
CLIMATE_PLATFORM = "climate"
WATER_HEATER_PLATFORM = "water_heater"
SENSOR_PLATFORM = "sensor"
COVER_PLATFORM = "cover"
LIGHT_PLATFORM = "light"

# The platforms whose entities ask the hub to read a reading (`add_device_reading()`): a heater and a water heater poll
# the optional registers their YAML declares. A `sensor:` entry reads its data objects on a schedule, so it does not ask.
PLATFORMS_THAT_ASK_FOR_REGISTER_READS = (CLIMATE_PLATFORM, WATER_HEATER_PLATFORM)

# The mirror's source kinds whose value arrives in a status reply: a platform asks the hub for nothing for these.
STATUS_READING_SOURCES = ("status", "status_parameter", "status_battery")

# The mirror's source kinds the hub reads on a schedule (C++ reading_is_scheduled()): the platform names the interval.
SCHEDULED_READING_SOURCES = ("data_object", "event", "limitation")

# The class of the entity that shows a reading, by the mirror's entity kind.
_READING_ENTITY_CLASSES = {
    "sensor": IOHomeDeviceReadingSensor,
    "binary_sensor": IOHomeDeviceReadingBinarySensor,
    "switch": IOHomeHeaterSettingSwitch,
    "text_sensor": IOHomeDeviceReadingTextSensor,
}
_READING_ENTITY_CREATORS = {
    "sensor": sensor.new_sensor,
    "binary_sensor": binary_sensor.new_binary_sensor,
    "switch": switch.new_switch,
    "text_sensor": text_sensor.new_text_sensor,
}


def _reading_keys(platform, zoned=None):
    """[(reading name, mirror entry)] of every reading a main entity of `platform` declares by a YAML key, in table
    order, one per key. A reading whose rows differ by model (a water heater's energy) has one entry per row under the
    same key; the first is the one named after the reading's enumerator, and it stands for the key."""
    keys = {}
    for name, entry in DEVICE_READINGS.items():
        if entry["key"] is not None and entry["platform"] == platform and _in_scope(entry, zoned):
            keys.setdefault(entry["key"], (name, entry))
    return list(keys.values())


def _reading_of_key(config, platform, key):
    """(DeviceReading enumerator name, mirror entry) the `key` of an entry shows: the row of `platform` under that key
    whose capability the declared kind has, else the first. Two readings may share a key (`occupancy:` shows a
    radiator's presence and a towel dryer's), and a reading's rows for two models share its enumerator (the mirror
    entry's "reading"), so the kind decides which reading the entity is bound to."""
    rows = [
        (name, entry)
        for name, entry in DEVICE_READINGS.items()
        if entry["key"] == key and entry["platform"] == platform
    ]
    name, entry = next(
        ((name, entry) for name, entry in rows if declared_has_feature(config, entry["feature"])), rows[0]
    )
    return entry.get("reading", name), entry


def _in_scope(entry, zoned):
    """Whether a mirror entry is one of the readings asked for: `zoned` True for the ones written inside an item of
    `zones:`, False for the ones of the entry itself, None for all."""
    return zoned is None or entry.get("zoned", False) == zoned


def _reading_setting_keys(platform, zoned=None):
    """[(reading name, mirror entry)] of every reading of `platform` that an entity can write (the mirror's
    "setting_key" and "setting_entity", a number or a select; the reading's write row: ADR 0110, or the
    register's own write rule), in table order."""
    return [
        (name, entry)
        for name, entry in DEVICE_READINGS.items()
        if "setting_key" in entry and entry["platform"] == platform and _in_scope(entry, zoned)
    ]


def _reading_companions(platform):
    """[(reading name, mirror entry)] of every reading an entity of `platform` is made for without a key, in table
    order."""
    return [
        (name, entry)
        for name, entry in DEVICE_READINGS.items()
        if "companion" in entry and entry["platform"] == platform
    ]


def _reading_opt_ins(platform):
    """[(reading name, mirror entry)] of every reading of `platform` that a YAML key of the main entity declares by
    its presence (the mirror's "opt_in_key"), in table order."""
    return [
        (name, entry)
        for name, entry in DEVICE_READINGS.items()
        if "opt_in_key" in entry and entry["platform"] == platform
    ]


def _opt_in_declared(config, entry):
    """True when the key that declares a reading is set: present, and not `false` (a `battery: false` declares
    nothing)."""
    value = config.get(entry["opt_in_key"])
    return value is not None and value is not False


def _reading_entity_schema(entry):
    """The schema of the entity that shows a reading: its kind and Home Assistant metadata come from the mirror."""
    display = {
        argument: entry[field]
        for field, argument in (
            ("unit", "unit_of_measurement"),
            ("accuracy", "accuracy_decimals"),
            ("device_class", "device_class"),
            ("state_class", "state_class"),
            ("icon", "icon"),
            ("entity_category", "entity_category"),
        )
        if field in entry
    }
    kind = entry["entity"]
    entity_class = _READING_ENTITY_CLASSES.get(kind)
    if entity_class is None:
        raise ValueError(f"a reading with an entity needs an entity kind, not {kind!r}")
    if kind == "sensor":
        schema = sensor.sensor_schema(entity_class, **display)
    elif kind == "binary_sensor":
        schema = binary_sensor.binary_sensor_schema(entity_class, **display)
    elif kind == "text_sensor":
        schema = text_sensor.text_sensor_schema(entity_class, **display)
    else:
        schema = _setting_switch_schema()
    return schema.extend(cv.COMPONENT_SCHEMA)


def _setting_switch_schema():
    """The schema of a switch that writes a heater setting: a config entity that restores nothing (restore mode
    DISABLED), so it shows what the device reports, never a restored guess."""
    return switch.switch_schema(
        IOHomeHeaterSettingSwitch,
        default_restore_mode="DISABLED",
        entity_category=ENTITY_CATEGORY_CONFIG,
    )


def _setting_entity_schema(entry):
    """The schema of the entity that writes a reading (the entry's "setting_entity"): a select, or a number in the
    entry's unit over the range it names, both config entities like the heater's setting switches. A number the
    entry marks "setting_kept" is a setting the hub keeps (IOHomeRunLengthNumber, ADR 0153)."""
    if entry["setting_entity"] == "select":
        return select.select_schema(
            IOHomeHeaterSettingSelect, entity_category=ENTITY_CATEGORY_CONFIG
        ).extend(cv.COMPONENT_SCHEMA)
    return number.number_schema(
        IOHomeRunLengthNumber if entry.get("setting_kept") else IOHomeHeaterSettingNumber,
        unit_of_measurement=entry["unit"],
        device_class=entry["device_class"],
        entity_category=ENTITY_CATEGORY_CONFIG,
    ).extend(cv.COMPONENT_SCHEMA)


def _setting_entity_creator(entry):
    """The function that builds the entity that writes a reading: a select over the entry's options, or a number
    over the entry's range with the entry's step (`setting_step`, whole units unless it says another)."""
    if entry["setting_entity"] == "select":
        return functools.partial(select.new_select, options=list(entry["setting_options"]))
    return functools.partial(
        number.new_number,
        min_value=entry["setting_min"],
        max_value=entry["setting_max"],
        step=entry.get("setting_step", 1),
    )


def nested_companion_keys(platform, extra=()):
    """The YAML keys of a platform's nested companion blocks: its reading keys and the setting keys of its writable
    readings (the mirror's, so a new reading is covered without code here) plus the platform's own nested keys
    `extra`. The input of the platform's inherit_device_into_nested() pre-validator."""
    return (
        tuple(entry["key"] for _, entry in _reading_keys(platform))
        + tuple(entry["setting_key"] for _, entry in _reading_setting_keys(platform))
        + tuple(extra)
    )


def reading_keys_schema(platform, zoned=None):
    """The optional YAML keys of the readings a platform offers, `{cv.Optional(key): entity schema}`, to splice into
    a main entity's schema. `platform` is the mirror's platform of the readings (CLIMATE_PLATFORM, WATER_HEATER_PLATFORM,
    SENSOR_PLATFORM). A writable reading adds the key of the number or select that writes it (`setting_key`). The entity IDs are
    declared by the schemas' own GenerateID. `zoned` picks the keys as in _reading_keys()."""
    schemas = {
        cv.Optional(entry["key"]): _reading_entity_schema(entry) for _, entry in _reading_keys(platform, zoned)
    }
    schemas.update(
        {
            cv.Optional(entry["setting_key"]): _setting_entity_schema(entry)
            for _, entry in _reading_setting_keys(platform, zoned)
        }
    )
    return schemas


def _refusal_message(config, row, value):
    """What to tell a user whose kind cannot use the key of ``row``: a hint to remove it, or the kinds to declare.

    A row with a ``remove_hint`` (a restriction, or a capability too widespread to list) says that. A capability with
    a READING_REMOVE_HINTS entry says it too when the declared type has the capability on other kinds, so the type is
    right and the key is not for this kind. Every other refusal names the kinds to declare, derived from the
    capability table (optional_keys.needs_sentence()), and, where the entry declares a kind, says to remove the key if
    that declaration is right: a config never changes its kind to get a key.
    """
    remove_hint = row.remove_hint
    if not remove_hint and row.allow.requires:
        capability = row.allow.requires[0]
        if type_offers_feature(config.get(CONF_DEVICE_TYPE), capability):
            remove_hint = READING_REMOVE_HINTS.get(capability, "")
    if not remove_hint and CONF_DEVICE_TYPE not in config:
        return needs_sentence(row, value)
    label = _kind_label(config[CONF_DEVICE_TYPE], config.get(CONF_SUBTYPE, 0), config.get(CONF_MODEL))
    if remove_hint:
        return f"{row.key} is not available on {label}: {remove_hint.format(key=row.key)}"
    return f"{needs_sentence(row, value)}. If your device is the declared {label}, remove {row.key}:"


def validate_optional_keys(config, platform):
    """Accept each optional key of a platform only on a kind its row allows (optional_keys.py).

    A post-validator for every device-bound platform that has such keys. A key whose condition needs a capability
    is refused when no io_device_type is declared if its row says so: the registers would otherwise be read from a
    device nothing says has them. A row that applies to some values only (``sync_clock: true``) lets the others pass.
    Exclusive keys, value ranges and checks that need the whole configuration are not here.
    """
    for row in keys_of(platform):
        if row.key not in config or not condition_applies(row.allow, config[row.key]):
            continue
        if not condition_holds(row.allow, declared_features(config), CONF_DEVICE_TYPE in config):
            raise cv.Invalid(_refusal_message(config, row, config[row.key]), path=[row.key])
    return config


def inject_reading_companion_ids(config, parent_id_key, platform):
    """Declare the IDs of the companion entities of the readings a device has, during schema validation.

    One entity per reading whose mirror entry has a companion and whose capability the declared kind has
    (has_feature()): a kind with no declared type gets none. A reading with an "opt_in_key" has the companion when
    that key is set, whatever the kind. The ID is ``<base>_<companion_id>``, under the config key
    ``_<companion_id>_id``, and its type is the class of the entity kind. See companion_id_base() for why this is
    done at validation time and inject_companion_ids() for the declaration.
    """
    specs = tuple(
        (
            _reading_companion_id_key(entry),
            entry["companion_id"],
            _READING_ENTITY_CLASSES[entry["entity"]],
            functools.partial(_opt_in_declared, entry=entry) if "opt_in_key" in entry else has_feature(entry["feature"]),
        )
        for _, entry in _reading_companions(platform)
    )
    return inject_companion_ids(config, specs, parent_id_key)


def _reading_companion_id_key(entry):
    """The config key the declared ID of a reading's companion is kept under."""
    return f"_{entry['companion_id']}_id"


async def reading_companions_to_code(config, parent, platform):
    """Create the companion entities declared by inject_reading_companion_ids(), named after the main entity and
    bound to the reading they show."""
    for name, entry in _reading_companions(platform):
        id_key = _reading_companion_id_key(entry)
        if id_key not in config:
            continue
        overrides = {CONF_DISABLED_BY_DEFAULT: True} if entry.get("disabled_by_default") else None
        companion = await create_companion(
            config,
            parent,
            schema=_reading_entity_schema(entry),
            new_entity=_READING_ENTITY_CREATORS[entry["entity"]],
            id_key=id_key,
            name=companion_entity_name(config, entry["companion"]),
            overrides=overrides,
        )
        cg.add(companion.set_reading(getattr(DeviceReading, name)))


async def reading_keys_to_code(var, parent, config, platform, zone=None):
    """Emit the code for the reading keys a main entity of `platform` declares.

    For each key present the main entity asks the hub to poll the reading's registers (`add_device_reading()`, on the
    platforms that ask: PLATFORMS_THAT_ASK_FOR_REGISTER_READS), or to read its data object on a schedule
    (`add_scheduled_reading()`, with the reading's default interval, which the entry's `update_interval:` replaces on
    the entity), and the entity that shows the reading is created, named after it. A status reading (the heating level)
    is read by the status read, so the hub is asked nothing.

    @param zone None for the keys of the entry itself. A zone number for the keys of one item of `zones:`, with `config`
        that item's keys on top of the entry's; the readings are then those of that zone.
    """
    zoned = zone is not None

    def address(reading_name):
        reading = getattr(DeviceReading, reading_name)
        # Zone 1 is the reading itself.
        return reading if zone in (None, 1) else ReadingRef(reading, zone)

    scheduled = set()  # a reading shown by a key and written by a setting entity is scheduled once

    def schedule_data_object(reading_name, scheduled_entry):
        if reading_name not in scheduled:
            scheduled.add(reading_name)
            cg.add(
                var.add_scheduled_reading(address(reading_name), scheduled_entry["update_interval_ms"])
            )

    for _, key_entry in _reading_keys(platform, zoned):
        key = key_entry["key"]
        if key not in config:
            continue
        name, entry = _reading_of_key(config, platform, key)
        reading = address(name)
        if entry["source"] == "data_object":
            schedule_data_object(name, entry)
        elif entry["source"] not in STATUS_READING_SOURCES and platform in PLATFORMS_THAT_ASK_FOR_REGISTER_READS:
            cg.add(var.add_device_reading(reading))
        entity = await create_user_companion(
            config,
            parent,
            new_entity=_READING_ENTITY_CREATORS[entry["entity"]],
            entity_config=config[key],
        )
        cg.add(entity.set_reading(reading))
    for name, entry in _reading_setting_keys(platform, zoned):
        if entry["setting_key"] not in config:
            continue
        reading = address(name)
        # The entity shows the reading it writes, so the hub reads it like the sensor's: a data object on its schedule,
        # a register at every poll. A length only the hub keeps is read from nowhere.
        if entry["source"] == "data_object":
            schedule_data_object(name, entry)
        elif entry["registers"]:
            cg.add(var.add_device_reading(reading))
        entity = await create_user_companion(
            config,
            parent,
            new_entity=_setting_entity_creator(entry),
            entity_config=config[entry["setting_key"]],
        )
        cg.add(entity.set_reading(reading))


def reading_schedules_to_code(var, config, platform):
    """Emit the schedule of every reading a main entity of `platform` declares by an opt-in key and the hub reads on a
    schedule (an event or a limitation): `add_scheduled_reading()` with the interval the key holds. A reading of the
    status reply (the battery) is asked of the hub for nothing."""
    for name, entry in _reading_opt_ins(platform):
        if entry["source"] in SCHEDULED_READING_SOURCES and _opt_in_declared(config, entry):
            cg.add(
                var.add_scheduled_reading(
                    getattr(DeviceReading, name), config[entry["opt_in_key"]].total_milliseconds
                )
            )


async def _create_diagnostic_text_sensor(config, parent, id_key, suffix, disabled_by_default):
    """Create one companion diagnostic `text_sensor:`."""
    await create_companion(
        config,
        parent,
        schema=text_sensor.text_sensor_schema(
            config[id_key].type, entity_category=ENTITY_CATEGORY_DIAGNOSTIC
        ),
        new_entity=text_sensor.new_text_sensor,
        id_key=id_key,
        name=companion_entity_name(config, suffix),
        overrides={CONF_DISABLED_BY_DEFAULT: disabled_by_default},
    )


async def _create_link_health_sensor(config, parent, id_key, suffix, **sensor_kwargs):
    """Create one link-health `sensor:` companion.

    All of them (RSSI, Last Contact, Exchange Failures, Unconfirmed Exchanges) are numeric,
    diagnostic, and disabled by default (noise control); only the name and sensor-specific schema keys
    (unit/device_class/state_class/accuracy_decimals) differ between them, so those are the
    only things each call in create_companion_sensors() supplies.
    """
    await create_companion(
        config,
        parent,
        schema=sensor.sensor_schema(
            config[id_key].type, entity_category=ENTITY_CATEGORY_DIAGNOSTIC, **sensor_kwargs
        ),
        new_entity=sensor.new_sensor,
        id_key=id_key,
        name=companion_entity_name(config, suffix),
        overrides={CONF_DISABLED_BY_DEFAULT: True},
    )


async def create_companion_sensors(config, parent):
    """Create and register every auto-generated companion diagnostic sensor.

    Single to_code() entry point for the device-bound platforms (the counterpart of
    inject_companion_sensor_ids()), so adding a companion touches this module only:

    - Device Name: disabled by default (clutter control).
    - Active Issue: the one enabled-by-default companion — it is the headline diagnostic
      value that turns a silently-ignored command into a self-explained one (e.g. a
      wind/rain lockout), so users should see it without an opt-in step. Empty except while
      an issue is outstanding (a refusal, a derived rain limitation, or a radio that stopped
      responding); see IOHomeActiveIssueTextSensor.
    - RSSI / Last Contact / Exchange Failures: numeric link-health diagnostics, disabled by
      default (noise control). Last Contact publishes seconds since the last frame from the
      device (an age, not a Home Assistant timestamp) and keeps counting up between frames via
      its own heartbeat; see IOHomeLastContactSensor.
    - Last Commanded By / Last Command Source: who/what last commanded the device, disabled by
      default (noise control). Free — decoded from bytes already present in every status reply,
      no extra radio traffic; see IOHomeLastCommandedByTextSensor.
    """
    await _create_diagnostic_text_sensor(
        config, parent, CONF_DEVICE_NAME_SENSOR_ID, "Device Name", disabled_by_default=True
    )
    await _create_diagnostic_text_sensor(
        config, parent, CONF_ACTIVE_ISSUE_SENSOR_ID, "Active Issue", disabled_by_default=False
    )
    await _create_link_health_sensor(
        config,
        parent,
        CONF_RSSI_SENSOR_ID,
        "RSSI",
        unit_of_measurement="dBm",
        device_class=DEVICE_CLASS_SIGNAL_STRENGTH,
        state_class=STATE_CLASS_MEASUREMENT,
        accuracy_decimals=0,
    )
    await _create_link_health_sensor(
        config,
        parent,
        CONF_LAST_CONTACT_SENSOR_ID,
        "Last Contact",
        unit_of_measurement="s",
        state_class=STATE_CLASS_MEASUREMENT,
        accuracy_decimals=0,
    )
    await _create_link_health_sensor(
        config,
        parent,
        CONF_EXCHANGE_FAILURES_SENSOR_ID,
        "Exchange Failures",
        state_class=STATE_CLASS_TOTAL_INCREASING,
        accuracy_decimals=0,
    )
    await _create_link_health_sensor(
        config,
        parent,
        CONF_UNCONFIRMED_EXCHANGES_SENSOR_ID,
        "Unconfirmed Exchanges",
        state_class=STATE_CLASS_TOTAL_INCREASING,
        accuracy_decimals=0,
    )
    await _create_diagnostic_text_sensor(
        config, parent, CONF_LAST_COMMANDED_BY_SENSOR_ID, "Last Commanded By", disabled_by_default=True
    )
    await _create_diagnostic_text_sensor(
        config, parent, CONF_LAST_COMMAND_SOURCE_SENSOR_ID, "Last Command Source", disabled_by_default=True
    )
