## @file
## @brief The device-kind and capability tables of the codegen, free of ESPHome imports.
## @ingroup hioc_codegen
##
## DEVICE_TYPE_OPTIONS, DEVICE_MODEL_OPTIONS, FEATURES, DEVICE_FEATURES (with EXPERIMENTAL_KINDS, LIGHT_KINDS and
## NAMED_POSITION_FEATURES) and DEVICE_READINGS mirror C++ tables, and the functions that answer "what can this kind do"
## from them. The module imports nothing from ESPHome, so a script on the host can read the tables; hub_validators.py
## re-exports every name, which is how the codegen reaches them. The ``tests/sync/`` host tests and
## ``make yaml-emitter-sync`` read the tables from this file by name.

# Shortest poll interval of a cover's scheduled reading (rain, sun level, battery level): the `min_interval_ms` of
# their DEVICE_READINGS rows.
MIN_READING_POLL_INTERVAL_MS = 60000

# The wire carries the node type in ten bits (0..1023). The names below are the types a YAML entity
# can declare; the table that names every node type and subtype is device_types.cpp, and
# tests/sync/device_type_sync_test.cpp keeps the two in step.
DEVICE_TYPE_MAX = 0x3FF

DEVICE_TYPE_OPTIONS = {
    "unknown": 0x00,
    "interior_venetian_blind": 0x01,
    "roller_shutter": 0x02,
    "vertical_exterior_awning": 0x03,
    "window_opener": 0x04,
    "garage_opener": 0x05,
    "light": 0x06,
    "gate_opener": 0x07,
    "rolling_door_opener": 0x08,
    "lock": 0x09,
    "vertical_interior_blind": 0x0A,
    "dual_roller_shutter": 0x0D,
    "heating_temperature_interface": 0x0E,
    "on_off_switch": 0x0F,
    "horizontal_awning": 0x10,
    "exterior_venetian_blind": 0x11,
    "louvre_blind": 0x12,
    "curtain_track": 0x13,
    "exterior_heating": 0x15,
    "heat_pump": 0x16,
    "intrusion_alarm": 0x17,
    "swinging_shutter": 0x18,
    "sliding_window": 0x1B,
    "bioclimatic_pergola": 0x1D,
    "domestic_hot_water": 0x33,
    "electrical_heater": 0x34,
}


# === Device capabilities ===
#
# Python's mirror of the capability set each node-type table row carries (device_features.h,
# device_types.cpp), so the codegen can decide which companions and keys a declared kind has. A
# capability is its name; the codegen asks for a name (platform_common.has_feature(), validate_optional_keys()).
# The C++ table is authoritative; tests/sync/device_features_sync_test.cpp checks the names against the
# C++ enumeration and the set of every (type, subtype) row. Literals only: the sync test parses this
# file and reads no expressions.

# Every capability, in the order of the C++ enumeration DeviceFeature.
FEATURES = (
    "MAIN_PARAMETER_ONLY",
    "LEVELS",
    "TILT",
    "FAVORITE",
    "VENT",
    "PARTIAL",
    "PEDESTRIAN",
    "EXTENDED_POSITION_FRAME",
    "WINDOW_COMPANIONS",
    "INVERTED",
    "WATER_HEATER",
    "NIGHT_LIGHT",
    "TEMPERATURE_RANGE",
    "CENTRAL_HEATING_MODE",
    "OCCUPANCY",
    "ROOM_OCCUPANCY",
    "ROOM_SENSORS",
    "WEATHER_DISPLAY",
    "HEATER_CLOCK",
    "ENERGY_METER",
    "RUN_TIMERS",
    "REPORTS_HEATING_LEVEL",
    "NO_STATUS_READ",
    "HEAT_PUMP_ENERGY",
    "HEAT_PUMP_OUTDOOR_TEMPERATURE",
    "HEAT_PUMP_HOT_WATER_PRESETS",
    "ATLANTIC_TEMPERATURES",
    "ATLANTIC_HEATING_PRESETS",
    "BOILER_TEMPERATURES",
    "BOILER_ENERGY",
    "HOT_WATER_TARGET_20_62",
    "HOT_WATER_BOOST_FP16",
    "HOT_WATER_AWAY_FP16",
    "HOT_WATER_REGISTERS_CALYPSO",
    "HOT_WATER_OPERATING_MODE_WORD",
    "HOT_WATER_TARGET_20_70",
    "HOT_WATER_BOOST_FP16_INVERTED",
    "HOT_WATER_AWAY_MAIN_PARAMETER",
    "HOT_WATER_REGISTERS_GUELMA",
    "HOT_WATER_TARGET_SHOWER_STEPS",
    "HOT_WATER_BOOST_FLAG",
    "HOT_WATER_AWAY_FLAG",
    "HOT_WATER_REPORTS_HEAT_PUMP",
    "HOT_WATER_HOURS_AND_AIR",
    "HOT_WATER_TOP_PROBE",
    "HOT_WATER_EVAPORATOR_PROBE",
    "HOT_WATER_TARGET_STATUS_STEPS",
    "RAIN_OVERRIDE",
    "ONEWAY_TILT",
    "HOT_WATER_CLOCK",
    "HOT_WATER_READABLE_CLOCK",
    "HOT_WATER_HEATING_PROGRAM",
    "SUN_AND_BATTERY_LEVEL",
    "HOT_WATER_HEAT_PUMP_FIRST_BYTE",
    "HOT_WATER_FIRST_SLOT_TO_12_HOURS",
    "COMMANDS_WAIT_FOR_TRANSPORT",
)

# Python's mirror of the table of named device readings (device_readings.cpp), by the enumerator name of DeviceReading:
# the capability a device needs ("feature"), where the value comes from ("source": "register" for one private register
# of a heater or a water heater, or a part of one, "derived" for a value worked out from other readings, "data_object"
# for a slice of a data object read on a schedule, "status" for the main parameter of a status reply, "status_parameter"
# for a functional parameter of one, "event" for the data of a device event answered to a subscription sent on a
# schedule, "limitation" for the answer to a limitation read sent on a schedule, "status_battery" for the battery byte
# of a status reply), the platform that offers the reading's YAML key or companion ("platform": "climate",
# "water_heater", "sensor" or "cover"), the registers the hub's poll reads for it ("registers", by DeviceRegister
# enumerator name; none for a data object, an event, a limitation or a status reply), and what the codegen builds for
# it: the entity kind ("sensor", "binary_sensor", "switch" or "text_sensor"; the C++ value kind decides which fits; a
# "setting_key" entity is built beside it), the Home Assistant metadata of the entity ("unit", "accuracy",
# "device_class", "state_class") and how it is declared: the YAML "key" under the main entity (None where no key
# declares it), or, for an entity every device of the capability gets without asking, a "companion" (the suffix of its
# name after the main entity's), its "companion_id" (the suffix of its ID, after the main entity's) and, optionally,
# "disabled_by_default". The optional "icon" and "entity_category" complete the entity's metadata. An entry that is not
# named after its own enumerator (a model's row of a reading that another entry names first) says which in "reading". A
# reading that can be written (a towel dryer's durations, ADR 0110) can also name a "setting_key": the YAML key of the
# entity that writes it, whose kind "setting_entity" names: a "number", with its range ("setting_min", "setting_max";
# the optional "setting_step" is 1, whole units, unless the entry says another) and the entry's "unit" and
# "device_class", and, with "setting_kept": True, a number that is a setting the hub keeps (IOHomeRunLengthNumber, ADR
# 0153: it shows the value the user set, saved in flash, not the register), or a "select" for a named reading, with its
# "setting_options" (the names the C++ row's value_name gives, each one the row's value_for_name knows, except the names
# a "setting_read_only_options" lists: states the reading can show that the entity never writes). A setting entity needs
# no "key": a reading that only the entity that writes it shows has "key": None. A reading has a key or a companion,
# never both. An optional "offer" narrows where a suggested YAML offers the reading's YAML key: "never" for a key that no
# kind has yet, "low_power" for a key that is for a device that reports low power, or the name of a capability that
# the kind must have (a rain poll is for a window with a rain sensor); it never widens what is allowed. A
# cover's reading has an "opt_in_key" instead of a capability: the YAML key of the cover whose presence
# (and, for `battery`, a true value) declares the reading and creates its companion; where the reading is read on a
# schedule ("event" or "limitation"), the key's value is the interval. A reading with a key or a companion is offered by
# its platform only, so the two "energy" keys (a heater's and a water heater's) are two rows on two platforms. A
# "data_object" reading is on the `sensor:` platform; it also carries "update_interval_ms", the interval its YAML key
# reads at when the entry sets none. The recipe, offset, byte range and codec of a data object, and the value names of a
# named reading, are C++ only. tests/sync/device_features_sync_test.cpp checks names, capabilities, source kinds and
# registers against the C++ table, the platform against the row's capability and source kind, and each entity kind
# against the C++ value kind; the other entity fields are Python-only, since C++ never needs them. One entry per line:
# the sync test parses this file and reads no expressions.
# A reading each zone of a unit has a value of its own of carries "zoned": its key is written inside an item of the
# entry's `zones:` list. "zone_distance" is how far apart the entries of two zones are; a zoned reading without it is
# known for zone 1 only. "flat_key" is the key on the entry itself that is being retired, where it differs from "key".
DEVICE_READINGS = {
    "CENTRAL_HEATING_MODE": {"feature": "CENTRAL_HEATING_MODE", "source": "register", "platform": "climate", "registers": ("CENTRAL_HEATING_MODE",), "key": "central_heating_mode", "entity": "binary_sensor"},
    "OCCUPANCY_DETECTION": {"feature": "OCCUPANCY", "source": "register", "platform": "climate", "registers": ("OCCUPANCY_DETECTION",), "key": "occupancy_detection", "entity": "switch"},
    "OCCUPANCY": {"feature": "OCCUPANCY", "source": "register", "platform": "climate", "registers": ("PRESENCE",), "key": "occupancy", "entity": "binary_sensor", "device_class": "occupancy"},
    "OPEN_WINDOW_DETECTION": {"feature": "WINDOW_COMPANIONS", "source": "register", "platform": "climate", "registers": ("OPEN_WINDOW_DETECTION",), "key": None, "entity": "switch", "companion": "Open Window Detection", "companion_id": "window_detection_switch", "disabled_by_default": True},
    "ENERGY_TOTAL": {"feature": "ENERGY_METER", "source": "register", "platform": "climate", "registers": ("ENERGY_TOTAL",), "key": "energy", "entity": "sensor", "unit": "kWh", "accuracy": 0, "device_class": "energy", "state_class": "total_increasing"},
    "BOOST_DURATION": {"feature": "RUN_TIMERS", "source": "register", "platform": "climate", "registers": ("BOOST_DURATION",), "key": "boost_duration", "entity": "sensor", "unit": "min", "accuracy": 0, "device_class": "duration", "setting_key": "boost_duration_setting", "setting_entity": "number", "setting_min": 1, "setting_max": 60, "setting_kept": True},
    "BOOST_DURATION_LIMIT": {"feature": "RUN_TIMERS", "source": "register", "platform": "climate", "registers": ("BOOST_DURATION",), "key": None, "entity": None},
    "DRYING_DURATION": {"feature": "RUN_TIMERS", "source": "register", "platform": "climate", "registers": ("DRYING_DURATION",), "key": "drying_duration", "entity": "sensor", "unit": "min", "accuracy": 0, "device_class": "duration", "setting_key": "drying_duration_setting", "setting_entity": "number", "setting_min": 1, "setting_max": 120, "setting_kept": True},
    "DRYING_DURATION_LIMIT": {"feature": "RUN_TIMERS", "source": "register", "platform": "climate", "registers": ("DRYING_DURATION",), "key": None, "entity": None},
    "ROOM_OCCUPANCY": {"feature": "ROOM_OCCUPANCY", "source": "register", "platform": "climate", "registers": ("ROOM_OCCUPANCY",), "key": "occupancy", "entity": "binary_sensor", "device_class": "occupancy"},
    "ROOM_HUMIDITY": {"feature": "ROOM_SENSORS", "source": "register", "platform": "climate", "registers": ("ROOM_SENSORS",), "key": "humidity", "entity": "sensor", "unit": "%", "accuracy": 1, "device_class": "humidity", "state_class": "measurement"},
    "ROOM_SENSOR_TEMPERATURE": {"feature": "ROOM_SENSORS", "source": "register", "platform": "climate", "registers": ("ROOM_SENSORS",), "key": "room_temperature", "entity": "sensor", "unit": "°C", "accuracy": 1, "device_class": "temperature", "state_class": "measurement"},
    "ROOM_LIGHT_LEVEL": {"feature": "ROOM_SENSORS", "source": "register", "platform": "climate", "registers": ("ROOM_SENSORS",), "key": "light_level", "entity": "sensor", "accuracy": 0, "state_class": "measurement"},
    "WEATHER_CONDITION": {"feature": "WEATHER_DISPLAY", "source": "register", "platform": "climate", "registers": ("WEATHER_CONDITION",), "key": None, "entity": None, "setting_key": "weather_condition", "setting_entity": "select", "setting_options": ("none", "sun", "sun_cloud", "cloud", "sun_cloud_snow", "sun_cloud_lightning", "cloud_rain", "sun_cloud_rain", "cloud_storm", "cloud_snow", "frost")},
    "WEATHER_MIN_TEMPERATURE": {"feature": "WEATHER_DISPLAY", "source": "register", "platform": "climate", "registers": ("WEATHER_MIN_TEMPERATURE",), "key": None, "entity": None, "unit": "°C", "device_class": "temperature", "setting_key": "weather_min_temperature", "setting_entity": "number", "setting_min": -128, "setting_max": 127},
    "WEATHER_MAX_TEMPERATURE": {"feature": "WEATHER_DISPLAY", "source": "register", "platform": "climate", "registers": ("WEATHER_MAX_TEMPERATURE",), "key": None, "entity": None, "unit": "°C", "device_class": "temperature", "setting_key": "weather_max_temperature", "setting_entity": "number", "setting_min": -128, "setting_max": 127},
    "BOOST_REMAINING": {"feature": "RUN_TIMERS", "source": "register", "platform": "climate", "registers": ("BOOST_REMAINING",), "key": None, "entity": None},
    "DRYING_REMAINING": {"feature": "RUN_TIMERS", "source": "register", "platform": "climate", "registers": ("DRYING_REMAINING",), "key": None, "entity": None},
    "REMAINING_TIME": {"feature": "RUN_TIMERS", "source": "derived", "platform": "climate", "registers": ("BOOST_REMAINING", "DRYING_REMAINING"), "key": "remaining_time", "entity": "sensor", "unit": "min", "accuracy": 0, "device_class": "duration", "state_class": "measurement"},
    "ROOM_TEMPERATURE": {"feature": None, "source": "register", "platform": "climate", "registers": ("ROOM_TEMPERATURE",), "key": None, "entity": None},
    "SETPOINT": {"feature": None, "source": "register", "platform": "climate", "registers": ("COMFORT_SETPOINT",), "key": None, "entity": None},
    "MAX_SETPOINT": {"feature": None, "source": "register", "platform": "climate", "registers": ("MAX_SETPOINT",), "key": None, "entity": None},
    "MODE": {"feature": None, "source": "register", "platform": "climate", "registers": ("OPERATING_MODE",), "key": None, "entity": None},
    "REGULATOR_STATE": {"feature": None, "source": "register", "platform": "climate", "registers": ("REGULATOR_STATE",), "key": None, "entity": None},
    "WINDOW_OPEN": {"feature": "WINDOW_COMPANIONS", "source": "register", "platform": "climate", "registers": ("WINDOW_OPEN",), "key": None, "entity": "binary_sensor", "device_class": "window", "companion": "Window", "companion_id": "window_sensor"},
    "TOWEL_MODE": {"feature": None, "source": "register", "platform": "climate", "registers": ("TOWEL_MODE",), "key": None, "entity": None},
    "TEMPORARY_STATE": {"feature": None, "source": "register", "platform": "climate", "registers": ("TEMPORARY_STATE",), "key": None, "entity": None},
    "WORKING_RATE": {"feature": None, "source": "register", "platform": "climate", "registers": ("WORKING_RATE",), "key": None, "entity": None},
    "TOWEL_TEMPERATURE_IN_FORCE": {"feature": None, "source": "register", "platform": "climate", "registers": ("TOWEL_TEMPERATURE_IN_FORCE",), "key": None, "entity": None},
    "TEMPERATURE_IN_FORCE": {"feature": None, "source": "register", "platform": "climate", "registers": ("TEMPERATURE_IN_FORCE",), "key": None, "entity": None},
    "DEROGATED_SETPOINT": {"feature": None, "source": "register", "platform": "climate", "registers": ("DEROGATED_SETPOINT",), "key": None, "entity": None},
    "NIGHT_LIGHT": {"feature": "NIGHT_LIGHT", "source": "register", "platform": "climate", "registers": ("NIGHT_LIGHT",), "key": None, "entity": None},
    "NIGHT_LIGHT_BRIGHTNESS": {"feature": "NIGHT_LIGHT", "source": "register", "platform": "climate", "registers": ("NIGHT_LIGHT_BRIGHTNESS",), "key": None, "entity": None},
    "HEATING_LEVEL": {"feature": "REPORTS_HEATING_LEVEL", "source": "status", "platform": "climate", "registers": (), "key": "heating_level", "entity": "text_sensor"},
    "STATUS_SETPOINT": {"feature": None, "source": "status", "platform": "climate", "registers": (), "key": None, "entity": None},
    "STATUS_ROOM_TEMPERATURE": {"feature": None, "source": "status", "platform": "climate", "registers": (), "key": None, "entity": None},
    "HOT_WATER_TEMPERATURE": {"feature": "HOT_WATER_REGISTERS_CALYPSO", "source": "register", "platform": "water_heater", "registers": ("DHW_WATER_TEMPERATURE",), "key": "water_temperature", "entity": "sensor", "unit": "°C", "accuracy": 1, "device_class": "temperature", "state_class": "measurement"},
    "HOT_WATER_MODE": {"feature": "HOT_WATER_REGISTERS_CALYPSO", "source": "register", "platform": "water_heater", "registers": ("DHW_MODE",), "key": None, "entity": None},
    "HOT_WATER_HEATING": {"feature": "HOT_WATER_REGISTERS_CALYPSO", "source": "derived", "platform": "water_heater", "registers": ("DHW_HEATING",), "key": "heating", "entity": "binary_sensor", "device_class": "running"},
    "HOT_WATER_ELECTRIC_BACKUP": {"feature": "HOT_WATER_REGISTERS_CALYPSO", "source": "register", "platform": "water_heater", "registers": ("DHW_HEATING",), "key": "electric_backup_running", "entity": "binary_sensor", "device_class": "running"},
    "HOT_WATER_HEAT_PUMP": {"feature": "HOT_WATER_REGISTERS_CALYPSO", "source": "derived", "platform": "water_heater", "registers": ("DHW_HEATING",), "key": "heat_pump_running", "entity": "binary_sensor", "device_class": "running"},
    "HOT_WATER_HEATING_FIRST_BYTE": {"feature": "HOT_WATER_REGISTERS_CALYPSO", "source": "register", "platform": "water_heater", "registers": ("DHW_HEATING",), "key": None, "entity": None},
    "HOT_WATER_HEAT_PUMP_BYTES": {"feature": "HOT_WATER_REPORTS_HEAT_PUMP", "source": "register", "platform": "water_heater", "registers": ("DHW_HEATING",), "key": None, "entity": None},
    "HOT_WATER_BOOST_DURATION": {"feature": "HOT_WATER_REGISTERS_CALYPSO", "source": "register", "platform": "water_heater", "registers": ("DHW_BOOST_DURATION",), "key": None, "entity": None},
    "HOT_WATER_AWAY_DURATION": {"feature": "HOT_WATER_REGISTERS_CALYPSO", "source": "register", "platform": "water_heater", "registers": ("DHW_AWAY_DURATION",), "key": None, "entity": None},
    "HOT_WATER_ENERGY": {"feature": "HOT_WATER_REGISTERS_CALYPSO", "source": "register", "platform": "water_heater", "registers": ("DHW_ENERGY",), "key": "energy", "entity": "sensor", "unit": "kWh", "accuracy": 3, "device_class": "energy", "state_class": "total_increasing"},
    "HOT_WATER_TOP_TEMPERATURE": {"feature": "HOT_WATER_TOP_PROBE", "source": "register", "platform": "water_heater", "registers": ("DHW_TOP_TEMPERATURE",), "key": "top_temperature", "entity": "sensor", "unit": "°C", "accuracy": 1, "device_class": "temperature", "state_class": "measurement"},
    "HOT_WATER_AIR_TEMPERATURE": {"feature": "HOT_WATER_HOURS_AND_AIR", "source": "register", "platform": "water_heater", "registers": ("DHW_AIR_TEMPERATURE",), "key": "air_temperature", "entity": "sensor", "unit": "°C", "accuracy": 1, "device_class": "temperature", "state_class": "measurement"},
    "HOT_WATER_HEAT_PUMP_HOURS": {"feature": "HOT_WATER_HOURS_AND_AIR", "source": "register", "platform": "water_heater", "registers": ("DHW_OPERATING_HOURS",), "key": "heat_pump_hours", "entity": "sensor", "unit": "h", "accuracy": 0, "device_class": "duration", "state_class": "total_increasing"},
    "HOT_WATER_ELECTRIC_BACKUP_HOURS": {"feature": "HOT_WATER_HOURS_AND_AIR", "source": "register", "platform": "water_heater", "registers": ("DHW_OPERATING_HOURS",), "key": "electric_backup_hours", "entity": "sensor", "unit": "h", "accuracy": 0, "device_class": "duration", "state_class": "total_increasing"},
    "HOT_WATER_EVAPORATOR_TEMPERATURE": {"feature": "HOT_WATER_EVAPORATOR_PROBE", "source": "register", "platform": "water_heater", "registers": ("DHW_EVAPORATOR_TEMPERATURE",), "key": "evaporator_temperature", "entity": "sensor", "unit": "°C", "accuracy": 1, "device_class": "temperature", "state_class": "measurement"},
    "HOT_WATER_OPERATING_RANGE": {"feature": "HOT_WATER_HEATING_PROGRAM", "source": "register", "platform": "water_heater", "registers": ("DHW_OPERATING_RANGE",), "key": None, "entity": None, "setting_key": "operating_range", "setting_entity": "select", "setting_options": ("off_peak", "time_slots", "element_off_peak", "element_time_slots", "around_the_clock")},
    "HOT_WATER_BRAND": {"feature": "HOT_WATER_REGISTERS_CALYPSO", "source": "register", "platform": "water_heater", "registers": ("DHW_BRAND",), "key": None, "entity": None},
    "HOT_WATER_TARGET": {"feature": "HOT_WATER_TARGET_20_62", "source": "status", "platform": "water_heater", "registers": (), "key": None, "entity": None},
    "HOT_WATER_TARGET_20_70": {"feature": "HOT_WATER_TARGET_20_70", "source": "status", "platform": "water_heater", "registers": (), "key": None, "entity": None},
    "HOT_WATER_TARGET_STATUS_STEPS": {"feature": "HOT_WATER_TARGET_STATUS_STEPS", "source": "status", "platform": "water_heater", "registers": (), "key": None, "entity": None},
    "HOT_WATER_CAPABILITIES": {"feature": "HOT_WATER_OPERATING_MODE_WORD", "source": "status_parameter", "platform": "water_heater", "registers": (), "key": None, "entity": None},
    "HOT_WATER_BOOST": {"feature": "HOT_WATER_BOOST_FP16", "source": "status_parameter", "platform": "water_heater", "registers": (), "key": None, "entity": None},
    "HOT_WATER_BOOST_FP16_INVERTED": {"feature": "HOT_WATER_BOOST_FP16_INVERTED", "source": "status_parameter", "platform": "water_heater", "registers": (), "key": None, "entity": None},
    "HOT_WATER_AWAY": {"feature": "HOT_WATER_AWAY_FP16", "source": "status_parameter", "platform": "water_heater", "registers": (), "key": None, "entity": None},
    "HOT_WATER_AWAY_MAIN_PARAMETER": {"feature": "HOT_WATER_AWAY_MAIN_PARAMETER", "source": "status", "platform": "water_heater", "registers": (), "key": None, "entity": None},
    "HOT_WATER_TEMPERATURE_GUELMA": {"reading": "HOT_WATER_TEMPERATURE", "feature": "HOT_WATER_REGISTERS_GUELMA", "source": "register", "platform": "water_heater", "registers": ("DHW_WATER_TEMPERATURE",), "key": "water_temperature", "entity": "sensor", "unit": "°C", "accuracy": 1, "device_class": "temperature", "state_class": "measurement"},
    "HOT_WATER_MODE_GUELMA": {"feature": "HOT_WATER_REGISTERS_GUELMA", "source": "register", "platform": "water_heater", "registers": ("DHW_MODE",), "key": None, "entity": None},
    "HOT_WATER_TARGET_SHOWER_STEPS": {"feature": "HOT_WATER_TARGET_SHOWER_STEPS", "source": "register", "platform": "water_heater", "registers": ("DHW_ACTIVE_TARGET",), "key": None, "entity": None},
    "HOT_WATER_BOOST_FLAG": {"feature": "HOT_WATER_BOOST_FLAG", "source": "register", "platform": "water_heater", "registers": ("DHW_BOOST_FLAG",), "key": None, "entity": None},
    "HOT_WATER_AWAY_FLAG": {"feature": "HOT_WATER_AWAY_FLAG", "source": "register", "platform": "water_heater", "registers": ("DHW_AWAY_FLAG",), "key": None, "entity": None},
    "HOT_WATER_SHOWERS_AVAILABLE": {"feature": "HOT_WATER_REGISTERS_GUELMA", "source": "register", "platform": "water_heater", "registers": ("DHW_SHOWERS_AVAILABLE",), "key": "showers_available", "entity": "sensor", "accuracy": 0, "state_class": "measurement"},
    "HOT_WATER_SHOWERS_TARGET": {"feature": "HOT_WATER_REGISTERS_GUELMA", "source": "register", "platform": "water_heater", "registers": ("DHW_TARGET_SHOWERS",), "key": "showers_target", "entity": "sensor", "accuracy": 0, "state_class": "measurement"},
    "HOT_WATER_SHOWERS_LOWEST": {"feature": "HOT_WATER_TARGET_SHOWER_STEPS", "source": "register", "platform": "water_heater", "registers": ("DHW_SHOWER_RANGE",), "key": None, "entity": None},
    "HOT_WATER_SHOWERS_HIGHEST": {"feature": "HOT_WATER_TARGET_SHOWER_STEPS", "source": "register", "platform": "water_heater", "registers": ("DHW_SHOWER_RANGE",), "key": None, "entity": None},
    "HOT_WATER_HEATING_POWER": {"feature": "HOT_WATER_REGISTERS_GUELMA", "source": "register", "platform": "water_heater", "registers": ("DHW_HEATING_POWER",), "key": "heating_power", "entity": "sensor", "unit": "W", "accuracy": 0, "device_class": "power", "state_class": "measurement"},
    "HOT_WATER_ENERGY_GUELMA": {"reading": "HOT_WATER_ENERGY", "feature": "HOT_WATER_REGISTERS_GUELMA", "source": "register", "platform": "water_heater", "registers": ("DHW_ENERGY",), "key": "energy", "entity": "sensor", "unit": "kWh", "accuracy": 3, "device_class": "energy", "state_class": "total_increasing"},
    "RAIN": {"feature": None, "source": "limitation", "platform": "cover", "registers": (), "key": None, "opt_in_key": "rain_sensor_poll_interval", "min_interval_ms": MIN_READING_POLL_INTERVAL_MS, "entity": "binary_sensor", "device_class": "moisture", "companion": "Rain sensor", "companion_id": "rain_sensor", "offer": "RAIN_OVERRIDE"},
    "SUN_LEVEL": {"feature": None, "source": "event", "platform": "cover", "registers": (), "key": None, "opt_in_key": "sun_level_poll_interval", "min_interval_ms": MIN_READING_POLL_INTERVAL_MS, "entity": "sensor", "unit": "lx", "accuracy": 0, "device_class": "illuminance", "state_class": "measurement", "icon": "mdi:white-balance-sunny", "companion": "Sun level", "companion_id": "sun_level_sensor", "offer": "SUN_AND_BATTERY_LEVEL"},
    "BATTERY_LEVEL": {"feature": None, "source": "event", "platform": "cover", "registers": (), "key": None, "opt_in_key": "battery_level_poll_interval", "min_interval_ms": MIN_READING_POLL_INTERVAL_MS, "entity": "sensor", "unit": "%", "accuracy": 0, "device_class": "battery", "state_class": "measurement", "companion": "Battery level", "companion_id": "battery_level_sensor", "offer": "SUN_AND_BATTERY_LEVEL"},
    "BATTERY_STATE": {"feature": None, "source": "status_battery", "platform": "cover", "registers": (), "key": None, "opt_in_key": "battery", "entity": "text_sensor", "entity_category": "diagnostic", "icon": "mdi:battery", "companion": "Battery", "companion_id": "battery_sensor", "disabled_by_default": True, "offer": "low_power"},
    "BATTERY_LOW": {"feature": None, "source": "derived", "platform": "cover", "registers": (), "key": None, "opt_in_key": "battery", "entity": "binary_sensor", "device_class": "battery", "entity_category": "diagnostic", "companion": "Battery Low", "companion_id": "battery_low_sensor"},
    "HEAT_PUMP_HEATING_ENERGY": {"feature": "HEAT_PUMP_ENERGY", "source": "data_object", "platform": "sensor", "registers": (), "key": "heating_energy", "entity": "sensor", "unit": "kWh", "accuracy": 0, "device_class": "energy", "state_class": "total_increasing", "update_interval_ms": 3600000},
    "HEAT_PUMP_HOT_WATER_ENERGY": {"feature": "HEAT_PUMP_ENERGY", "source": "data_object", "platform": "sensor", "registers": (), "key": "hot_water_energy", "entity": "sensor", "unit": "kWh", "accuracy": 0, "device_class": "energy", "state_class": "total_increasing", "update_interval_ms": 3600000},
    "HEAT_PUMP_TOTAL_ENERGY": {"feature": "HEAT_PUMP_ENERGY", "source": "data_object", "platform": "sensor", "registers": (), "key": "total_energy", "entity": "sensor", "unit": "kWh", "accuracy": 0, "device_class": "energy", "state_class": "total_increasing", "update_interval_ms": 3600000},
    "HEAT_PUMP_COOLING_ENERGY": {"feature": "HEAT_PUMP_ENERGY", "source": "data_object", "platform": "sensor", "registers": (), "key": "cooling_energy", "entity": "sensor", "unit": "kWh", "accuracy": 0, "device_class": "energy", "state_class": "total_increasing", "update_interval_ms": 3600000},
    "HEAT_PUMP_OUTDOOR_TEMPERATURE": {"feature": "HEAT_PUMP_OUTDOOR_TEMPERATURE", "source": "data_object", "platform": "sensor", "registers": (), "key": "outdoor_temperature", "entity": "sensor", "unit": "°C", "accuracy": 1, "device_class": "temperature", "state_class": "measurement", "update_interval_ms": 600000},
    "HEAT_PUMP_HOT_WATER_COMFORT_TARGET": {"feature": "HEAT_PUMP_HOT_WATER_PRESETS", "source": "data_object", "platform": "sensor", "registers": (), "key": "hot_water_comfort_target", "entity": "sensor", "unit": "°C", "accuracy": 0, "device_class": "temperature", "state_class": "measurement", "update_interval_ms": 3600000},
    "HEAT_PUMP_HOT_WATER_ECO_TARGET": {"feature": "HEAT_PUMP_HOT_WATER_PRESETS", "source": "data_object", "platform": "sensor", "registers": (), "key": "hot_water_eco_target", "entity": "sensor", "unit": "°C", "accuracy": 0, "device_class": "temperature", "state_class": "measurement", "update_interval_ms": 3600000},
    "ATLANTIC_ZONE_TEMPERATURE": {"feature": "ATLANTIC_TEMPERATURES", "source": "data_object", "platform": "sensor", "registers": (), "key": "temperature", "flat_key": "zone_temperature", "entity": "sensor", "unit": "°C", "accuracy": 1, "device_class": "temperature", "state_class": "measurement", "update_interval_ms": 600000, "zoned": True, "zone_distance": 1},
    "ATLANTIC_HEATING_TARGET": {"feature": "ATLANTIC_TEMPERATURES", "source": "data_object", "platform": "sensor", "registers": (), "key": "heating_target", "entity": "sensor", "unit": "°C", "accuracy": 1, "device_class": "temperature", "state_class": "measurement", "update_interval_ms": 600000, "zoned": True, "zone_distance": 1},
    "ATLANTIC_COMFORT_TARGET": {"feature": "ATLANTIC_HEATING_PRESETS", "source": "data_object", "platform": "sensor", "registers": (), "key": "comfort_target", "entity": "sensor", "unit": "°C", "accuracy": 1, "device_class": "temperature", "state_class": "measurement", "update_interval_ms": 3600000, "setting_key": "comfort_target_setting", "setting_entity": "number", "setting_min": 5.0, "setting_max": 35.0, "setting_step": 0.5, "zoned": True, "zone_distance": 1},
    "ATLANTIC_ECO_TARGET": {"feature": "ATLANTIC_HEATING_PRESETS", "source": "data_object", "platform": "sensor", "registers": (), "key": "eco_target", "entity": "sensor", "unit": "°C", "accuracy": 1, "device_class": "temperature", "state_class": "measurement", "update_interval_ms": 3600000, "setting_key": "eco_target_setting", "setting_entity": "number", "setting_min": 5.0, "setting_max": 35.0, "setting_step": 0.5, "zoned": True, "zone_distance": 1},
    "ATLANTIC_HOT_WATER_TARGET": {"feature": "ATLANTIC_TEMPERATURES", "source": "data_object", "platform": "sensor", "registers": (), "key": "hot_water_target", "entity": "sensor", "unit": "°C", "accuracy": 0, "device_class": "temperature", "state_class": "measurement", "update_interval_ms": 3600000},
    "BOILER_HEATING_MODE": {"feature": "BOILER_TEMPERATURES", "source": "data_object", "platform": "sensor", "registers": (), "key": None, "entity": None, "update_interval_ms": 600000, "setting_key": "heating_mode", "setting_entity": "select", "setting_options": ("comfort", "eco", "scheduling", "stop", "other"), "setting_read_only_options": ("other",), "zoned": True, "zone_distance": 1},
    "BOILER_HOT_WATER_COMFORT_TARGET": {"feature": "BOILER_TEMPERATURES", "source": "data_object", "platform": "sensor", "registers": (), "key": "hot_water_comfort_target", "entity": "sensor", "unit": "°C", "accuracy": 0, "device_class": "temperature", "state_class": "measurement", "update_interval_ms": 3600000, "setting_key": "hot_water_comfort_target_setting", "setting_entity": "number", "setting_min": 30.0, "setting_max": 65.0, "setting_step": 1},
    "BOILER_HOT_WATER_ECO_TARGET": {"feature": "BOILER_TEMPERATURES", "source": "data_object", "platform": "sensor", "registers": (), "key": "hot_water_eco_target", "entity": "sensor", "unit": "°C", "accuracy": 0, "device_class": "temperature", "state_class": "measurement", "update_interval_ms": 3600000, "setting_key": "hot_water_eco_target_setting", "setting_entity": "number", "setting_min": 30.0, "setting_max": 65.0, "setting_step": 1},
    "BOILER_TOTAL_ENERGY": {"feature": "BOILER_ENERGY", "source": "data_object", "platform": "sensor", "registers": (), "key": "gas_total_energy", "entity": "sensor", "unit": "kWh", "accuracy": 0, "device_class": "energy", "state_class": "total_increasing", "update_interval_ms": 3600000},
    "BOILER_HEATING_ENERGY": {"feature": "BOILER_ENERGY", "source": "data_object", "platform": "sensor", "registers": (), "key": "gas_heating_energy", "entity": "sensor", "unit": "kWh", "accuracy": 0, "device_class": "energy", "state_class": "total_increasing", "update_interval_ms": 3600000},
    "BOILER_HOT_WATER_ENERGY": {"feature": "BOILER_ENERGY", "source": "data_object", "platform": "sensor", "registers": (), "key": "gas_hot_water_energy", "entity": "sensor", "unit": "kWh", "accuracy": 0, "device_class": "energy", "state_class": "total_increasing", "update_interval_ms": 3600000},
    "BOILER_HEATING_PERIOD": {"feature": "BOILER_TEMPERATURES", "source": "data_object", "platform": "sensor", "registers": (), "key": "heating_period", "entity": "text_sensor", "update_interval_ms": 600000, "zoned": True},
    "BOILER_ERROR_CODE": {"feature": "BOILER_TEMPERATURES", "source": "data_object", "platform": "sensor", "registers": (), "key": "error_code", "entity": "sensor", "accuracy": 0, "entity_category": "diagnostic", "update_interval_ms": 600000},
    "BOILER_HOT_WATER_MODE": {"feature": "BOILER_TEMPERATURES", "source": "data_object", "platform": "sensor", "registers": (), "key": None, "entity": None, "update_interval_ms": 3600000, "setting_key": "hot_water_mode", "setting_entity": "select", "setting_options": ("comfort", "scheduling", "stop", "eco", "other"), "setting_read_only_options": ("other",)},
    "BOILER_HOT_WATER": {"feature": "BOILER_TEMPERATURES", "source": "data_object", "platform": "sensor", "registers": (), "key": "hot_water", "entity": "switch", "update_interval_ms": 3600000},
    "BOILER_HOT_WATER_BOOST": {"feature": "BOILER_TEMPERATURES", "source": "data_object", "platform": "sensor", "registers": (), "key": "hot_water_boost", "entity": "switch", "update_interval_ms": 600000},
    "BOILER_HEATING": {"feature": "BOILER_TEMPERATURES", "source": "data_object", "platform": "sensor", "registers": (), "key": "heating", "entity": "switch", "update_interval_ms": 600000, "zoned": True, "zone_distance": 1},
    "BOILER_OVERRIDE_TARGET": {"feature": "BOILER_TEMPERATURES", "source": "data_object", "platform": "sensor", "registers": (), "key": None, "entity": None, "unit": "°C", "device_class": "temperature", "update_interval_ms": 3600000, "setting_key": "override_target", "setting_entity": "number", "setting_min": 5.0, "setting_max": 35.0, "setting_step": 0.5, "zoned": True, "zone_distance": 1},
    "BOILER_OVERRIDE": {"feature": "BOILER_TEMPERATURES", "source": "data_object", "platform": "sensor", "registers": (), "key": "override", "entity": "switch", "update_interval_ms": 600000, "zoned": True},
    "BOILER_ZONE_COUNT": {"feature": "BOILER_TEMPERATURES", "source": "data_object", "platform": "sensor", "registers": (), "key": None, "entity": None, "update_interval_ms": 86400000},
    "BOILER_OVERRIDE_TIME_LEFT": {"feature": "BOILER_TEMPERATURES", "source": "data_object", "platform": "sensor", "registers": (), "key": "override_time_left", "entity": "sensor", "unit": "min", "accuracy": 0, "device_class": "duration", "state_class": "measurement", "update_interval_ms": 600000, "zoned": True},
    "BOILER_OVERRIDE_DURATION": {"feature": "BOILER_TEMPERATURES", "source": "derived", "platform": "sensor", "registers": (), "key": None, "entity": None, "unit": "h", "device_class": "duration", "setting_key": "override_duration", "setting_entity": "number", "setting_min": 1, "setting_max": 24, "setting_kept": True, "zoned": True},
    "HOT_WATER_VOLUME": {"feature": "HOT_WATER_REGISTERS_GUELMA", "source": "register", "platform": "water_heater", "registers": ("DHW_HOT_WATER_VOLUME",), "key": "hot_water_volume", "entity": "sensor", "unit": "L", "accuracy": 0, "device_class": "volume_storage", "state_class": "measurement"},
    "HOT_WATER_FAULT_CODE": {"feature": "HOT_WATER_REGISTERS_GUELMA", "source": "register", "platform": "water_heater", "registers": ("DHW_FAULT",), "key": "fault_code", "entity": "sensor", "accuracy": 0, "entity_category": "diagnostic"},
    "HOT_WATER_SECOND_TEMPERATURE": {"feature": "HOT_WATER_REGISTERS_GUELMA", "source": "register", "platform": "water_heater", "registers": ("DHW_SECOND_TEMPERATURE",), "key": "second_temperature", "entity": "sensor", "unit": "°C", "accuracy": 1, "device_class": "temperature", "state_class": "measurement"},
    "HOT_WATER_ANTI_LEGIONELLA": {"feature": "HOT_WATER_REGISTERS_GUELMA", "source": "register", "platform": "water_heater", "registers": ("DHW_ANTI_LEGIONELLA",), "key": "anti_legionella", "entity": "sensor", "accuracy": 0, "entity_category": "diagnostic"},
    "HOT_WATER_ANTI_LEGIONELLA_CALYPSO": {"reading": "HOT_WATER_ANTI_LEGIONELLA", "feature": "HOT_WATER_REGISTERS_CALYPSO", "source": "register", "platform": "water_heater", "registers": ("DHW_ANTI_LEGIONELLA",), "key": "anti_legionella", "entity": "sensor", "accuracy": 0, "entity_category": "diagnostic"},
    "HOT_WATER_TANK_SIZE": {"feature": "HOT_WATER_REGISTERS_CALYPSO", "source": "register", "platform": "water_heater", "registers": ("DHW_TANK_SIZE",), "key": "tank_size", "entity": "sensor", "unit": "L", "accuracy": 0, "entity_category": "diagnostic"},
}

# What to do when a key of DEVICE_READINGS is used on a kind of a device type that has the capability on other kinds,
# by capability: the declared kind is the right type, so the user is told to drop the key instead of what to declare.
READING_REMOVE_HINTS = {
    "REPORTS_HEATING_LEVEL": "the hub reads no heating level from this heater; remove {key}:",
}

# The models a (type, subtype) can have below it (proto_device_kinds.h DeviceModel, the model rows of
# device_types.cpp), by their YAML io_model: name. Values mirror the C++ enum;
# tests/sync/device_features_sync_test.cpp checks them. Which (type, subtype) offers a model is the
# "<name>/<subtype>/<model>" key of DEVICE_FEATURES.
DEVICE_MODEL_OPTIONS = {
    "towel_dryer": 1,
    "heater_with_light": 2,
    "pilot_wire_interface": 3,
    "explorer_v4": 4,
    "electric_water_heater": 5,
    "calypso_split": 6,
    "rs100_solar": 7,
}

# The capabilities of each row whose type has a YAML name, keyed "<name>" for subtype 0,
# "<name>/<subtype>" for a subtype row and "<name>/<subtype>/<model>" for a model row. A row with no
# capability is left out, except a subtype row under a type that has capabilities (without its explicit
# empty set the lookup would give it the type's capabilities) and a model row (it is how the codegen
# knows the model is offered).
DEVICE_FEATURES = {
    "interior_venetian_blind": frozenset({"LEVELS", "TILT", "FAVORITE"}),
    "roller_shutter": frozenset({"LEVELS", "FAVORITE", "EXTENDED_POSITION_FRAME"}),
    "roller_shutter/1": frozenset({"LEVELS", "FAVORITE", "EXTENDED_POSITION_FRAME"}),
    "roller_shutter/2": frozenset({"LEVELS", "FAVORITE", "EXTENDED_POSITION_FRAME"}),
    "vertical_exterior_awning": frozenset({"LEVELS", "FAVORITE", "EXTENDED_POSITION_FRAME"}),
    "vertical_exterior_awning/0/rs100_solar": frozenset({"LEVELS", "FAVORITE", "EXTENDED_POSITION_FRAME", "SUN_AND_BATTERY_LEVEL"}),
    "window_opener": frozenset({"LEVELS", "FAVORITE", "VENT", "EXTENDED_POSITION_FRAME"}),
    "window_opener/1": frozenset({"LEVELS", "FAVORITE", "VENT", "EXTENDED_POSITION_FRAME", "RAIN_OVERRIDE"}),
    "garage_opener": frozenset({"MAIN_PARAMETER_ONLY", "LEVELS", "PARTIAL"}),
    "garage_opener/58": frozenset({"MAIN_PARAMETER_ONLY", "PARTIAL"}),
    "light/1": frozenset({"LEVELS"}),
    "light/2": frozenset({"LEVELS"}),
    "light/58": frozenset({"MAIN_PARAMETER_ONLY"}),
    "gate_opener": frozenset({"LEVELS", "FAVORITE", "PEDESTRIAN", "EXTENDED_POSITION_FRAME"}),
    "gate_opener/58": frozenset({"MAIN_PARAMETER_ONLY", "FAVORITE", "PEDESTRIAN"}),
    "rolling_door_opener": frozenset({"LEVELS", "FAVORITE", "EXTENDED_POSITION_FRAME"}),
    "vertical_interior_blind": frozenset({"LEVELS", "FAVORITE", "EXTENDED_POSITION_FRAME"}),
    "dual_roller_shutter": frozenset({"LEVELS", "FAVORITE"}),
    "horizontal_awning": frozenset({"LEVELS", "FAVORITE", "EXTENDED_POSITION_FRAME", "INVERTED"}),
    "horizontal_awning/1": frozenset({"LEVELS", "FAVORITE", "EXTENDED_POSITION_FRAME", "INVERTED"}),
    "exterior_venetian_blind": frozenset({"LEVELS", "TILT", "FAVORITE", "EXTENDED_POSITION_FRAME", "ONEWAY_TILT"}),
    "louvre_blind": frozenset({"LEVELS", "TILT", "FAVORITE", "EXTENDED_POSITION_FRAME"}),
    "curtain_track": frozenset({"LEVELS", "FAVORITE", "EXTENDED_POSITION_FRAME"}),
    "heating_temperature_interface": frozenset({"TEMPERATURE_RANGE"}),
    "exterior_heating": frozenset({"MAIN_PARAMETER_ONLY", "LEVELS"}),
    "exterior_heating/58": frozenset({"MAIN_PARAMETER_ONLY"}),
    "swinging_shutter": frozenset({"LEVELS", "FAVORITE", "EXTENDED_POSITION_FRAME"}),
    "swinging_shutter/1": frozenset({"LEVELS", "FAVORITE", "EXTENDED_POSITION_FRAME"}),
    "swinging_shutter/58": frozenset({"MAIN_PARAMETER_ONLY", "FAVORITE"}),
    "sliding_window": frozenset({"LEVELS", "FAVORITE", "EXTENDED_POSITION_FRAME"}),
    "sliding_window/1": frozenset({"LEVELS", "FAVORITE", "EXTENDED_POSITION_FRAME"}),
    "bioclimatic_pergola": frozenset({"LEVELS", "FAVORITE", "EXTENDED_POSITION_FRAME"}),
    "domestic_hot_water": frozenset({"WATER_HEATER", "HOT_WATER_TARGET_20_62", "HOT_WATER_BOOST_FP16", "HOT_WATER_AWAY_FP16", "HOT_WATER_REGISTERS_CALYPSO", "HOT_WATER_REPORTS_HEAT_PUMP", "HOT_WATER_OPERATING_MODE_WORD", "HOT_WATER_HOURS_AND_AIR", "HOT_WATER_EVAPORATOR_PROBE", "HOT_WATER_READABLE_CLOCK", "HOT_WATER_HEATING_PROGRAM"}),
    "domestic_hot_water/0/explorer_v4": frozenset({"WATER_HEATER", "HOT_WATER_TARGET_20_70", "HOT_WATER_BOOST_FP16_INVERTED", "HOT_WATER_AWAY_MAIN_PARAMETER", "HOT_WATER_REGISTERS_CALYPSO", "HOT_WATER_REPORTS_HEAT_PUMP", "HOT_WATER_OPERATING_MODE_WORD", "HOT_WATER_READABLE_CLOCK", "HOT_WATER_HEATING_PROGRAM"}),
    "domestic_hot_water/0/calypso_split": frozenset({"WATER_HEATER", "HOT_WATER_TARGET_STATUS_STEPS", "HOT_WATER_BOOST_FP16", "HOT_WATER_AWAY_FP16", "HOT_WATER_REGISTERS_CALYPSO", "HOT_WATER_HOURS_AND_AIR", "HOT_WATER_TOP_PROBE", "HOT_WATER_OPERATING_MODE_WORD", "HOT_WATER_READABLE_CLOCK", "HOT_WATER_HEATING_PROGRAM", "HOT_WATER_HEAT_PUMP_FIRST_BYTE", "HOT_WATER_FIRST_SLOT_TO_12_HOURS"}),
    "domestic_hot_water/0/electric_water_heater": frozenset({"WATER_HEATER", "HOT_WATER_TARGET_SHOWER_STEPS", "HOT_WATER_BOOST_FLAG", "HOT_WATER_AWAY_FLAG", "HOT_WATER_REGISTERS_GUELMA", "HOT_WATER_CLOCK"}),
    "electrical_heater": frozenset({"REPORTS_HEATING_LEVEL"}),
    "electrical_heater/1": frozenset({"WINDOW_COMPANIONS", "OCCUPANCY", "ENERGY_METER", "HEATER_CLOCK"}),
    "electrical_heater/1/towel_dryer": frozenset({"CENTRAL_HEATING_MODE", "ENERGY_METER", "RUN_TIMERS", "REPORTS_HEATING_LEVEL", "ROOM_OCCUPANCY", "ROOM_SENSORS", "WEATHER_DISPLAY", "HEATER_CLOCK"}),
    "electrical_heater/1/heater_with_light": frozenset({"WINDOW_COMPANIONS", "NIGHT_LIGHT", "OCCUPANCY", "ENERGY_METER", "HEATER_CLOCK"}),
    "electrical_heater/0/pilot_wire_interface": frozenset({"NO_STATUS_READ"}),
    "heat_pump/1": frozenset({"HEAT_PUMP_ENERGY", "HEAT_PUMP_OUTDOOR_TEMPERATURE", "HEAT_PUMP_HOT_WATER_PRESETS", "ATLANTIC_TEMPERATURES", "ATLANTIC_HEATING_PRESETS", "COMMANDS_WAIT_FOR_TRANSPORT", "NO_STATUS_READ"}),
    "heat_pump/2": frozenset({"ATLANTIC_TEMPERATURES", "ATLANTIC_HEATING_PRESETS", "BOILER_TEMPERATURES", "BOILER_ENERGY", "COMMANDS_WAIT_FOR_TRANSPORT", "NO_STATUS_READ"}),
}

# The highest zone a unit of a kind has, keyed like DEVICE_FEATURES (device_types.h DeviceTypeInfo::max_zone, ADR
# 0176). A kind that is not listed has no zones.
ZONE_LIMITS = {
    "heat_pump/1": 2,
    "heat_pump/2": 1,
}

# The kinds no capture or report has confirmed on a real device (device_type_flags::EXPERIMENTAL in
# device_types.h), keyed like DEVICE_FEATURES but without models. The flag names its row only: a
# subtype without a row of its own does not inherit its type's.
EXPERIMENTAL_KINDS = frozenset(
    {
        "light/1",
        "light/2",
        "lock/1",
        "lock/2",
        "swinging_shutter/58",
        "sliding_window/1",
    }
)

# The rows whose capability class is LIGHT (DeviceCapabilityClass in proto_device_kinds.h), keyed like
# EXPERIMENTAL_KINDS. A one-way identity of such a kind may show a light (ADR 0128); kind_is_light() reads it.
LIGHT_KINDS = frozenset(
    {
        "light",
        "light/1",
        "light/2",
        "light/58",
    }
)

# The named positions (device_types.h NAMED_POSITIONS), keyed by the CoverCommand name
# cover_command_name() returns, with the capability a device needs for each. Each companion button of
# cover.py is created from the capability here.
NAMED_POSITION_FEATURES = {
    "FAVORITE": "FAVORITE",
    "VENT": "VENT",
    "PEDESTRIAN": "PEDESTRIAN",
    "PARTIAL": "PARTIAL",
}

# Subtype that marks a device taking the main parameter only, on any node type.
SUBTYPE_MAIN_PARAMETER_ONLY = 58

_DEVICE_TYPE_NAMES = {value: name for name, value in DEVICE_TYPE_OPTIONS.items()}


def device_type_name(device_type):
    """The io_device_type name of a node type value, or None for one YAML has no name for."""
    return _DEVICE_TYPE_NAMES.get(device_type)


_DEVICE_MODEL_NAMES = {value: name for name, value in DEVICE_MODEL_OPTIONS.items()}


def device_models(device_type, subtype=0):
    """The io_model names (io_device_type value, io_subtype) offers, sorted; empty for most kinds."""
    name = device_type_name(device_type)
    if name is None:
        return []
    prefix = f"{name}/{subtype}/"
    return sorted(key[len(prefix):] for key in DEVICE_FEATURES if key.startswith(prefix))


def type_offers_feature(device_type, feature):
    """True when some kind of the node type (a subtype row or a model row of ``DEVICE_FEATURES``) has the capability
    ``feature``; False for a node type YAML has no name for."""
    name = device_type_name(device_type)
    return name is not None and any(
        key.split("/")[0] == name and feature in features for key, features in DEVICE_FEATURES.items()
    )


def check_feature_name(name):
    """Return ``name`` when it is a capability in FEATURES; raise ValueError for a misspelt one."""
    if name not in FEATURES:
        raise ValueError(f"unknown device capability {name!r}")
    return name


def device_features(device_type, subtype=0, model=0):
    """The capabilities of (io_device_type value, io_subtype, io_model value) as a frozenset of names,
    as the C++ device_features() answers.

    The model row; else the exact row; else, for subtype 58, the main-parameter-only variant of the
    type's row (of no capabilities when the type has none); else the type's own row. A node type YAML
    has no name for (a raw value) has no row here, so it has no capabilities beyond the subtype-58
    rule. ``model`` is a DEVICE_MODEL_OPTIONS value, 0 for none; codegen passes the config's model
    through platform_common.config_model().
    """
    name = device_type_name(device_type)
    model_name = _DEVICE_MODEL_NAMES.get(model)
    if name is not None and model_name is not None:
        model_row = DEVICE_FEATURES.get(f"{name}/{subtype}/{model_name}")
        if model_row is not None:
            return model_row
    if name is not None:
        exact = DEVICE_FEATURES.get(name if subtype == 0 else f"{name}/{subtype}")
        if exact is not None:
            return exact
    base = DEVICE_FEATURES.get(name, frozenset()) if name is not None else frozenset()
    if subtype == SUBTYPE_MAIN_PARAMETER_ONLY:
        return (base - {"LEVELS", "TILT", "ONEWAY_TILT", "EXTENDED_POSITION_FRAME"}) | {"MAIN_PARAMETER_ONLY"}
    return base


def device_max_zone(device_type, subtype=0):
    """The highest zone of (io_device_type value, io_subtype), 0 for a kind without zones."""
    name = device_type_name(device_type)
    return ZONE_LIMITS.get(name if subtype == 0 else f"{name}/{subtype}", 0)


def kind_is_cover(device_type):
    """True when the node type is a cover kind: it has a named position (favourite, ventilation, partial or
    pedestrian), the capability every shutter, awning, blind, window, door and gate row carries and no light,
    heater or sensor row does. Decided from ``device_features()`` like every capability question, never from a type
    number."""
    features = device_features(device_type)
    return any(feature in features for feature in NAMED_POSITION_FEATURES.values())


def kind_is_light(device_type):
    """True when the node type is a light kind: its row's capability class is LIGHT. Read from LIGHT_KINDS, the mirror
    of the C++ class, never from a type number; a one-way identity names no subtype, so the type's own row decides."""
    return device_type_name(device_type) in LIGHT_KINDS


def kind_is_experimental(device_type, subtype=0):
    """True when no capture or report has confirmed (io_device_type value, io_subtype) on a real device.

    Reads EXPERIMENTAL_KINDS, which names exact rows only: a subtype with no row of its own never
    inherits the marker from its type row, as C++ device_is_experimental().
    """
    name = device_type_name(device_type)
    if name is None:
        return False
    return (name if subtype == 0 else f"{name}/{subtype}") in EXPERIMENTAL_KINDS
