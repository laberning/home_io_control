#!/usr/bin/env python3
"""Behavioural tests for the Home IO Control ESPHome codegen: what a YAML config is accepted or
rejected with, and the IDs validation declares.

Stdlib ``assert``-based, no pytest -- the same dependency-light convention as
``scripts/corpus/tests/run_tests.py``. It must run inside the ESPHome container, because the
modules under test import ``esphome.*``; ``make py-test`` does that, with the repo mounted
read-only so nothing can be written into the tree.

Three parts:

- **Unit cases** call the validators and ID injectors directly, with the component imported as
  ``esphome.components.home_io_control`` -- the name ESPHome itself gives an external component.
- **Fixture cases** run ``esphome config`` on every YAML under ``fixtures/``. A file whose first
  line is ``# expect: valid`` must validate; one starting ``# expect-error: <text>`` must fail
  with ``<text>`` in the output. These cover rejections that need a whole config (packages,
  final validation across components).
- **Coverage gate**: every function in ``components/home_io_control/*.py`` that raises
  ``cv.Invalid`` must be named by at least one case's ``covers``. A new validator therefore
  arrives with a test that shows its message, or this runner fails and names it.
"""

import ast
import asyncio
import contextlib
import difflib
import logging
import os
import subprocess
import sys
import traceback
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

REPO = Path(__file__).resolve().parents[2]
COMPONENT_DIR = REPO / "components" / "home_io_control"
FIXTURES = Path(__file__).resolve().parent / "fixtures"

# (name, function, covers)
UNIT_CASES = []


def case(*covers):
    """Register a unit case; `covers` names the `<module>.<function>` rejection paths it reaches."""

    def register(fn):
        UNIT_CASES.append((fn.__name__, fn, covers))
        return fn

    return register


def import_component():
    """Import the component the way ESPHome resolves an external component."""
    import esphome.components

    if str(COMPONENT_DIR.parent) not in esphome.components.__path__:
        esphome.components.__path__.append(str(COMPONENT_DIR.parent))
    import esphome.components.home_io_control as package

    return package


def optional_keys_of(platform):
    """platform_common.validate_optional_keys() of one platform, as a validator of an entry."""

    def validate(config):
        from esphome.components.home_io_control import platform_common as pc

        return pc.validate_optional_keys(config, platform=platform)

    return validate


# The capability cases of each platform: the entry's optional keys against the kind it declares.
climate_reading_keys = optional_keys_of("climate")
water_heater_keys = optional_keys_of("water_heater")
cover_keys = optional_keys_of("cover")
light_keys = optional_keys_of("light")


def expect_invalid(fn, value, fragment):
    """`fn(value)` raises cv.Invalid whose message contains `fragment`."""
    import esphome.config_validation as cv

    try:
        fn(value)
    except cv.Invalid as err:
        assert fragment in str(err), f"expected {fragment!r} in {str(err)!r}"
        return
    raise AssertionError(f"{fn.__name__}({value!r}) was accepted; expected rejection containing {fragment!r}")


@contextlib.contextmanager
def logged_messages(logger):
    """Collect the messages `logger` logs inside the `with` block, formatted, in order."""
    messages = []

    class Collect(logging.Handler):
        def emit(self, record):
            messages.append(record.getMessage())

    handler = Collect()
    logger.addHandler(handler)
    try:
        yield messages
    finally:
        logger.removeHandler(handler)


@contextlib.contextmanager
def mqtt_loaded(loaded=True):
    """Run the `with` block as a configuration with (or without) `mqtt:`: ESPHome's entity schemas ask for an
    `mqtt_id` exactly when "mqtt" is among CORE.loaded_integrations."""
    from esphome.core import CORE

    was_loaded = "mqtt" in CORE.loaded_integrations
    (CORE.loaded_integrations.add if loaded else CORE.loaded_integrations.discard)("mqtt")
    try:
        yield
    finally:
        (CORE.loaded_integrations.add if was_loaded else CORE.loaded_integrations.discard)("mqtt")


@contextlib.contextmanager
def capturing_generated_entities(created):
    """Replace the `new_<kind>()` coroutine of every entity the platform modules generate with one that records
    `{entity id: (creator name, validated entity config)}` in `created`, so the schema, IDs and names of the generated
    entities are checked without ESPHome's code generator. `cg.add()` and `cg.register_component()` do nothing."""
    from unittest import mock

    import esphome.codegen as cg
    from esphome.const import CONF_ID
    from esphome.components.home_io_control import generated_entities as ge
    from esphome.components.home_io_control import platform_common as pc

    real = ge.create_generated_entity

    async def recording(config, id_key, parent, *, new_entity, **kwargs):
        async def record(entity_config, *args, **new_kwargs):
            created[entity_config[CONF_ID].id] = (new_entity.__name__, entity_config)
            return mock.MagicMock()

        return await real(config, id_key, parent, new_entity=record, **kwargs)

    async def nothing(*args, **kwargs):
        return None

    with mock.patch.object(pc, "create_generated_entity", recording), mock.patch.object(
        cg, "add", lambda *_: None
    ), mock.patch.object(cg, "register_component", nothing):
        yield


# =============================================================================================
# Unit cases
# =============================================================================================


@case("tuning._hex_value")
def key_extraction_bytes_are_hex():
    import_component()
    from esphome.components.home_io_control import tuning as t

    multi_info = t._hex_value("key_extraction_multi_info", 2)
    assert multi_info(0xDC) == 0xDC
    assert multi_info("0xDD") == 0xDD
    assert multi_info("1c") == 0x1C
    type_word = t._hex_value("key_extraction_type_word", 4)
    assert type_word("01 80") == 0x0180
    assert type_word(0x0400) == 0x0400
    expect_invalid(multi_info, 0x100, "between 0x00 and 0xFF")
    expect_invalid(multi_info, "0x1DC", "between 0x00 and 0xFF")
    expect_invalid(multi_info, "DX", "must be a hex value")
    expect_invalid(multi_info, True, "must be a hex value")
    expect_invalid(type_word, -1, "between 0x00 and 0xFFFF")


@case("hub_validators.validate_node_id")
def node_id_is_three_hex_bytes():
    from esphome.components.home_io_control import hub_validators as v

    assert v.validate_node_id("C0FFEE") == "C0FFEE"
    expect_invalid(v.validate_node_id, "C0FFE", "exactly 6 hex characters")
    expect_invalid(v.validate_node_id, "C0FFEG", "valid hexadecimal")


@case("hub_validators.validate_system_key")
def system_key_is_sixteen_hex_bytes():
    from esphome.components.home_io_control import hub_validators as v

    key = "0123456789ABCDEF0123456789ABCDEF"
    assert v.validate_system_key(key) == key
    expect_invalid(v.validate_system_key, key[:-2], "exactly 32 hex characters")
    expect_invalid(v.validate_system_key, key[:-1] + "Z", "valid hexadecimal")


@case()
def hub_schema_names_the_minimum_esphome_version_on_an_older_one():
    import esphome.config_validation as cv

    package = import_component()
    year, month, patch = package.MIN_ESPHOME_VERSION
    version_check = package.CONFIG_SCHEMA.validators[0]
    assert version_check({}) == {}, "the pinned ESPHome is at least the minimum"
    real = cv.ESPHOME_VERSION
    cv.ESPHOME_VERSION = f"{year}.{month - 1}.9" if month > 1 else f"{year - 1}.12.9"
    try:
        expect_invalid(version_check, {}, f"{year}.{month}.{patch}")
    finally:
        cv.ESPHOME_VERSION = real


@case("hub_validators.validate_device_id")
def device_id_is_three_hex_bytes():
    from esphome.components.home_io_control import hub_validators as v

    assert v.validate_device_id("FEEB1E") == "FEEB1E"
    expect_invalid(v.validate_device_id, "FEEB1", "exactly 6 hex characters")
    expect_invalid(v.validate_device_id, "FEEB1X", "valid hexadecimal")


@case()
def companion_joins_its_parents_sub_device_unless_it_names_its_own():
    """A companion groups under the parent entity's ESPHome sub-device; a nested user companion
    that sets its own `device_id:` keeps it; without a parent sub-device the key stays absent."""
    from esphome.const import CONF_DEVICE_ID
    from esphome.components.home_io_control import hub_validators as v

    parent = {CONF_DEVICE_ID: "dev_parent"}
    assert v.inherit_esphome_device({}, parent) == {CONF_DEVICE_ID: "dev_parent"}
    own = {CONF_DEVICE_ID: "dev_own"}
    assert v.inherit_esphome_device(own, parent) == {CONF_DEVICE_ID: "dev_own"}
    assert v.inherit_esphome_device({}, {}) == {}


@case()
def nested_companion_blocks_inherit_the_parents_sub_device_before_validation():
    """The pre-validator copies the parent's raw `device_id:` into each listed nested block that has none, keeps a
    block's own, leaves the config alone without a parent sub-device, skips a value that is no mapping, and never
    changes the raw config in place."""
    from esphome.const import CONF_DEVICE_ID
    from esphome.components.home_io_control import hub_validators as v

    inherit = v.inherit_device_into_nested(("energy", "boost", "night_light"))
    raw = {CONF_DEVICE_ID: "dev_a", "energy": {"name": "E"}, "boost": {CONF_DEVICE_ID: "dev_own"}, "night_light": None}
    got = inherit(raw)
    assert got["energy"] == {"name": "E", CONF_DEVICE_ID: "dev_a"}, got
    assert got["boost"] == {CONF_DEVICE_ID: "dev_own"}, "a block's own device_id wins"
    assert got["night_light"] is None, "a value that is no mapping is skipped"
    assert "heating_source" not in got, "a key that is absent stays absent"
    assert raw["energy"] == {"name": "E"}, "the raw config is not changed"

    no_parent = {"energy": {"name": "E"}}
    assert inherit(no_parent) == {"energy": {"name": "E"}}, "no parent sub-device, no change"


@case()
def nested_companion_keys_are_the_mirrors_reading_keys_plus_the_platforms_own():
    """One list per platform: the reading keys of the mirror and the keys of the numbers, selects and switches that
    write a reading (`setting_key`; so a new reading is covered without code) plus the platform's extras."""
    from esphome.components.home_io_control import platform_common as pc

    water_heater_keys = pc.nested_companion_keys(pc.WATER_HEATER_PLATFORM, ("heating_source", "boost"))
    assert {"energy", "heat_pump_running", "electric_backup_running"} <= set(water_heater_keys), water_heater_keys
    assert water_heater_keys[-2:] == ("heating_source", "boost"), water_heater_keys
    climate_keys = set(pc.nested_companion_keys(pc.CLIMATE_PLATFORM))
    assert {
        "boost_duration_setting",
        "drying_duration_setting",
        "weather_condition",
        "weather_min_temperature",
        "weather_max_temperature",
    } <= climate_keys, climate_keys
    for platform in (pc.CLIMATE_PLATFORM, pc.WATER_HEATER_PLATFORM, pc.SENSOR_PLATFORM):
        assert set(pc.nested_companion_keys(platform)) == {
            entry["key"] for _, entry in pc._reading_keys(platform)
        } | {entry["setting_key"] for _, entry in pc._reading_setting_keys(platform)}, platform


@case("hub_validators.validate_device_type")
def device_type_takes_a_name_or_a_byte():
    from esphome.components.home_io_control import hub_validators as v

    assert v.validate_device_type("vertical_exterior_awning") == v.DEVICE_TYPE_OPTIONS["vertical_exterior_awning"]
    assert v.validate_device_type("electrical_heater") == 0x34
    assert v.validate_device_type("0x11") == 0x11
    assert v.validate_device_type(0x11) == 0x11
    # Node types are ten bits wide, so a remote controller (1023) is a legal raw value.
    assert v.validate_device_type("0x3FF") == 0x3FF
    # The two rejection sites: a string that is neither a name nor a number, and a value that is
    # neither a string nor an int. An out-of-range number is cv.int_range's own message.
    expect_invalid(v.validate_device_type, "awnig", "known name or an integer in the range 0..1023 (for example 0x11)")
    expect_invalid(v.validate_device_type, 1.5, "known name or an integer in the range 0..1023")
    expect_invalid(v.validate_device_type, 1024, "at most 1023")


@case("hub_validators._resolve_device_type_token")
def renamed_device_types_name_their_replacement():
    from esphome.components.home_io_control import hub_validators as v

    expect_invalid(v.validate_device_type, "awning", "use 'vertical_exterior_awning' instead")
    expect_invalid(v.validate_device_type, "blind", "use 'vertical_interior_blind' instead")
    expect_invalid(v.validate_device_type, "venetian_blind", "use 'interior_venetian_blind' instead")
    expect_invalid(v.validate_device_type, "dual_shutter", "use 'dual_roller_shutter' instead")
    expect_invalid(v.validate_device_type, "external_venetian_blind", "use 'exterior_venetian_blind' instead")
    expect_invalid(v.validate_device_type, "screen", "type 11 is a secure configuration device")
    expect_invalid(v.validate_device_type, "SCREEN", "'vertical_exterior_awning' or 'vertical_interior_blind'")
    # The class form of linked_remotes shares the resolver, so it gives the same migration message.
    expect_invalid(v.validate_linked_remote_entry, "class:awning", "use 'vertical_exterior_awning' instead")
    # Every renamed name has a replacement that is a current option (or the screen explanation).
    for old, message in v.RENAMED_DEVICE_TYPES.items():
        assert old not in v.DEVICE_TYPE_OPTIONS, old


@case("hub_validators.validate_manufacturer")
def manufacturer_takes_a_name_or_a_byte():
    from esphome.components.home_io_control import hub_validators as v

    assert v.validate_manufacturer("somfy") == v.MANUFACTURER_OPTIONS["somfy"]
    assert v.validate_manufacturer("0x02") == 0x02
    assert v.validate_manufacturer(0x02) == 0x02
    expect_invalid(v.validate_manufacturer, "somfi", "known name or an integer in the range 0..255 (for example 0x02)")
    expect_invalid(v.validate_manufacturer, 1.5, "known name or an integer in the range 0..255")
    expect_invalid(v.validate_manufacturer, 256, "at most 255")


@case("hub_validators.validate_radio_transport")
def radio_transport_keys_follow_the_radio_type():
    from esphome.components.home_io_control import hub_validators as v

    # Every radio type but the Bridle co-processor sits on the SPI bus; a new one has to be placed deliberately.
    assert set(v.RADIO_TYPE_OPTIONS) - set(v.SPI_RADIO_TYPES) == {"bridle"}
    with_cs = {"radio_type": "sx1262", "cs_pin": 8, "rst_pin": 12}
    assert v.validate_radio_transport(with_cs) is with_cs
    expect_invalid(v.validate_radio_transport, {"radio_type": "sx1262", "cs_pin": 8}, "radio_type: sx1262 needs rst_pin")
    expect_invalid(v.validate_radio_transport, {"radio_type": "lr1121"}, "radio_type: lr1121 is an SPI radio")
    # The two SX1276 drivers (ADR 0170) take the same pins and are checked alike.
    for radio in ("sx1276", "sx1276_software"):
        expect_invalid(v.validate_radio_transport, {"radio_type": radio}, f"radio_type: {radio} is an SPI radio")
        expect_invalid(v.validate_radio_transport, {"radio_type": radio, "cs_pin": 18}, f"radio_type: {radio} needs rst_pin")
        expect_invalid(
            v.validate_radio_transport, {"radio_type": radio, "cs_pin": 18, "uart_id": "u"}, "only applies to radio_type: bridle"
        )
        full = {"radio_type": radio, "cs_pin": 18, "rst_pin": 14}
        assert v.validate_radio_transport(full) is full
    expect_invalid(
        v.validate_radio_transport, {"radio_type": "sx1276", "cs_pin": 18, "uart_id": "u"}, "only applies to radio_type: bridle"
    )
    expect_invalid(v.validate_radio_transport, {"radio_type": "bridle"}, "radio_type: bridle needs uart_id")
    for key in ("cs_pin", "busy_pin", "dio0_pin", "dio1_pin", "dio4_pin", "tcxo_voltage"):
        expect_invalid(
            v.validate_radio_transport, {"radio_type": "bridle", "uart_id": "u", key: 1}, f"{key}: does not apply"
        )
    coprocessor = {"radio_type": "bridle", "uart_id": "u", "spi_id": "generated"}
    # The co-processor config has no rst_pin: validating it without raising checks that the reset line is optional.
    assert "spi_id" not in v.validate_radio_transport(coprocessor), "the generated spi_id is dropped"


@case()
def the_bridle_bands_are_the_two_the_host_has_a_profile_for():
    from esphome.components.home_io_control import hub_validators as v

    assert v.BRIDLE_BANDS == ("io_2g4", "io_868")
    assert v.BRIDLE_DEFAULT_BAND in v.BRIDLE_BANDS


@case("hub_validators.validate_tx_power")
def tx_power_is_per_radio():
    from esphome.components.home_io_control import hub_validators as v

    assert v.validate_tx_power({"radio_type": "sx1276"})["tx_power"] == 17, "the SPI default"
    assert v.validate_tx_power({"radio_type": "sx1276_software"})["tx_power"] == 17, "the same default and range"
    expect_invalid(
        v.validate_tx_power, {"radio_type": "sx1276_software", "tx_power": 23}, "outside 0..22 for radio_type: sx1276_software"
    )
    assert v.validate_tx_power({"radio_type": "sx1262", "tx_power": 3})["tx_power"] == 3
    expect_invalid(v.validate_tx_power, {"radio_type": "sx1262", "tx_power": -5}, "outside 0..22 for radio_type: sx1262")
    unset = v.validate_tx_power({"radio_type": "bridle"})
    assert "tx_power" not in unset, "a co-processor leaves the power to its radio"
    assert v.validate_tx_power({"radio_type": "bridle", "tx_power": -20})["tx_power"] == -20


@case()
def a_coprocessor_build_holds_the_trace_lines_and_those_of_the_frame_log_when_it_has_one():
    """36 held lines carry the trace of one exchange whose request the co-processor refuses once for a busy channel; a
    build with the frame log adds the frame log's own 12.
    radio_bridle_trace.cpp checks the number the build gets, exactly, against the C++ constants."""
    from esphome.components.home_io_control import hub_validators as v

    assert v.bridle_held_log_lines(frame_log_enabled=False) == 36
    assert v.bridle_held_log_lines(frame_log_enabled=True) == 48


@case("hub_validators.final_validate_no_oneway_on_io_2g4")
def one_way_transmit_is_refused_on_the_2g4_band_only():
    from esphome.components.home_io_control import hub_validators as v

    for band in ("io_2g4", None):  # the band defaults to 2.4 GHz
        cfg = {"radio_type": "bridle", "oneway_controllers": [{"node_id": "C0FFEE"}]}
        if band:
            cfg["bridle_band"] = band
        expect_invalid(v.final_validate_no_oneway_on_io_2g4, cfg, "oneway_controllers: is not available")
    expect_invalid(
        v.final_validate_no_oneway_on_io_2g4,
        {"radio_type": "bridle", "recover_oneway_key": True},
        "recover_oneway_key: is not available",
    )
    for ok in (
        {"radio_type": "bridle", "bridle_band": "io_868", "oneway_controllers": [{"node_id": "C0FFEE"}]},
        {"radio_type": "sx1262", "oneway_controllers": [{"node_id": "C0FFEE"}]},
        {"radio_type": "bridle", "oneway_controllers": [], "recover_oneway_key": False},
    ):
        assert v.final_validate_no_oneway_on_io_2g4(ok) is ok


@case("tuning.validate_tuning_for_radio")
def a_tuning_key_names_the_radio_and_band_it_applies_to():
    """A key the radio ignores on that band (a radio type and, for a co-processor, its band) is rejected with a message
    naming the key and the band, and has no entity ID there. The three SPI radios keep every key but the 2.4 GHz hop dwell,
    so what they accept does not change."""
    from esphome.components.home_io_control import tuning as t
    from esphome.core import ID

    spi = ("sx1276", "sx1276_software", "sx1262", "lr1121")
    assert set(t._APPLIES_TO) <= set(t.UI_NAMES) | set(t._LEGACY_PREAMBLE_KEYS), "a row names a tuning key"
    assert set(t._APPLIES_TO) <= set(t._NUMBER_PARAMS) | set(t._SELECT_OPTIONS) | set(t._LEGACY_PREAMBLE_KEYS)

    # What the 2.4 GHz co-processor ignores: the other chips' keys, and every preamble duration whose value cannot
    # change a train (ADR 0048). The set is spelled out so that a change is a decision.
    ignored_on_2g4 = {
        t.CONF_SX1262_RX_BANDWIDTH, t.CONF_SX1262_DISCOVERY_HOP_SLICE_MS, t.CONF_SX1262_POST_TX_SETTLE_US,
        t.CONF_SX1276_RX_BANDWIDTH, t.CONF_SX1276_DISCOVERY_HOP_SLICE_MS,
        t.CONF_LR1121_RX_BANDWIDTH, t.CONF_LR1121_POST_TX_SETTLE_US, t.CONF_LR1121_DISCOVERY_HOP_SLICE_MS,
        t.CONF_RESPONSE_PREAMBLE_MS, t.CONF_COLD_BROADCAST_REPLY_PREAMBLE_MS, t.CONF_START_PREAMBLE_MS,
        t.CONF_LOW_POWER_WAKE_MS, "low_power_wake_preamble", "normal_start_preamble", "cold_broadcast_reply_preamble",
        "pairing_discovery_preamble", "sx1262_response_preamble", "sx1276_response_preamble",
        "lr1121_response_preamble",
    }
    assert {k for k in t._APPLIES_TO if not t.key_applies(k, t.PROFILE_BRIDLE_2G4)} == ignored_on_2g4
    assert t.key_applies(t.CONF_IO2G4_HOP_DWELL_MS, t.PROFILE_BRIDLE_2G4)
    assert not t.key_applies(t.CONF_IO2G4_HOP_DWELL_MS, t.PROFILE_BRIDLE_868)
    # The 868 MHz co-processor reads two SX1262 keys and the preamble durations; the rest of the chips' keys it ignores.
    assert {k for k in t._APPLIES_TO if not t.key_applies(k, t.PROFILE_BRIDLE_868)} == {
        t.CONF_IO2G4_HOP_DWELL_MS, t.CONF_SX1262_POST_TX_SETTLE_US, t.CONF_SX1276_RX_BANDWIDTH,
        t.CONF_SX1276_DISCOVERY_HOP_SLICE_MS, t.CONF_LR1121_RX_BANDWIDTH, t.CONF_LR1121_POST_TX_SETTLE_US,
        t.CONF_LR1121_DISCOVERY_HOP_SLICE_MS, "sx1262_response_preamble", "sx1276_response_preamble",
        "lr1121_response_preamble",
    }
    for radio in spi:  # the SPI radios keep today's behaviour: everything but the 2.4 GHz key
        assert [k for k in t._APPLIES_TO if not t.key_applies(k, radio)] == [t.CONF_IO2G4_HOP_DWELL_MS], radio
    # Keys the hub reads whatever the radio are in no row and apply everywhere, also the key-extraction responder's
    # keys on 2.4 GHz, where that feature is refused: the table speaks of the radio only (ADR 0048).
    for key in (
        t.CONF_LBT_RSSI_THRESHOLD_DBM, t.CONF_EXCHANGE_START_RESPONSE_WAIT_MS, t.CONF_PAIRING_DISCOVERY_PREAMBLE_MS,
        t.CONF_KEY_EXTRACTION_TYPE_WORD, t.CONF_KEY_EXTRACTION_MULTI_INFO,
    ):
        assert all(t.key_applies(key, p) for p in t._EVERY_PROFILE), key

    assert t.radio_profile({"radio_type": "sx1262"}) == "sx1262"
    assert t.radio_profile({"radio_type": "sx1276_software"}) == t.PROFILE_SX1276_SOFTWARE
    # The two SX1276 drivers read the same options (ADR 0170): no key applies to one and not to the other.
    assert [k for k in t._APPLIES_TO if t.key_applies(k, t.PROFILE_SX1276) != t.key_applies(k, t.PROFILE_SX1276_SOFTWARE)] == []
    assert set(t._PROFILE_NAMES) == set(t._EVERY_PROFILE), "every profile has a name for the messages"
    assert t.radio_profile({"radio_type": "bridle"}) == t.PROFILE_BRIDLE_2G4, "the band defaults to 2.4 GHz"
    assert t.radio_profile({"radio_type": "bridle", "bridle_band": "io_868"}) == t.PROFILE_BRIDLE_868

    def block(radio, band=None, **keys):
        ids = {
            t._id_key(k): ID(f"home_io_control_{k}", is_declaration=True)
            for k in (t.CONF_IO2G4_HOP_DWELL_MS, t.CONF_LR1121_RX_BANDWIDTH, t.CONF_START_PREAMBLE_MS)
        }
        config = {"radio_type": radio, t.CONF_TUNING: {t.CONF_UI_CONTROLS: True, **ids, **keys}}
        if band:
            config["bridle_band"] = band
        return config

    expect_invalid(
        t.validate_tuning_for_radio,
        block("sx1262", **{t.CONF_IO2G4_HOP_DWELL_MS: 3}),
        "io2g4_hop_dwell_ms is ignored by the radio of radio_type: sx1262; it applies to radio_type: bridle with bridle_band: io_2g4 only",
    )
    expect_invalid(
        t.validate_tuning_for_radio,
        block("bridle", "io_2g4", **{t.CONF_START_PREAMBLE_MS: 10}),
        "start_preamble_ms is ignored by the radio of radio_type: bridle with bridle_band: io_2g4",
    )
    expect_invalid(
        t.validate_tuning_for_radio,
        block("bridle", "io_868", **{t.CONF_LR1121_RX_BANDWIDTH: "117.3"}),
        "lr1121_rx_bandwidth is ignored by the radio of radio_type: bridle with bridle_band: io_868",
    )
    on_sx = t.validate_tuning_for_radio(block("sx1262"))[t.CONF_TUNING]
    assert t._id_key(t.CONF_IO2G4_HOP_DWELL_MS) not in on_sx, "no entity ID, so no entity, on an SPI radio"
    assert t._id_key(t.CONF_LR1121_RX_BANDWIDTH) in on_sx and t._id_key(t.CONF_START_PREAMBLE_MS) in on_sx
    on_2g4 = t.validate_tuning_for_radio(block("bridle", "io_2g4", **{t.CONF_IO2G4_HOP_DWELL_MS: 3}))[t.CONF_TUNING]
    assert t._id_key(t.CONF_IO2G4_HOP_DWELL_MS) in on_2g4
    assert t._id_key(t.CONF_LR1121_RX_BANDWIDTH) not in on_2g4 and t._id_key(t.CONF_START_PREAMBLE_MS) not in on_2g4
    on_868 = t.validate_tuning_for_radio(block("bridle", "io_868"))[t.CONF_TUNING]
    assert t._id_key(t.CONF_START_PREAMBLE_MS) in on_868 and t._id_key(t.CONF_IO2G4_HOP_DWELL_MS) not in on_868
    no_tuning = {"radio_type": "sx1276"}
    assert t.validate_tuning_for_radio(no_tuning) is no_tuning


def opt_in_key(reading_name):
    """The YAML key that declares a reading, as the mirror names it."""
    from esphome.components.home_io_control import hub_validators as v

    return v.DEVICE_READINGS[reading_name]["opt_in_key"]


@case("hub_validators._validate_min_interval")
def poll_intervals_have_a_floor():
    from esphome.components.home_io_control import hub_validators as v

    assert v.validate_status_poll_interval("60s") is not None
    expect_invalid(v.validate_status_poll_interval, "100ms", "status_poll_interval must be at least 500ms")
    assert v.validate_reading_poll_interval("RAIN")("15min") is not None
    assert v.validate_reading_poll_interval("RAIN")("1min") is not None
    expect_invalid(v.validate_reading_poll_interval("RAIN"), "59s", "rain_sensor_poll_interval must be at least 60000ms")
    assert v.validate_reading_poll_interval("SUN_LEVEL")("30min") is not None
    assert v.validate_reading_poll_interval("SUN_LEVEL")("1min") is not None
    expect_invalid(v.validate_reading_poll_interval("SUN_LEVEL"), "59s", "sun_level_poll_interval must be at least 60000ms")
    assert v.validate_reading_poll_interval("BATTERY_LEVEL")("6h") is not None
    assert v.validate_reading_poll_interval("BATTERY_LEVEL")("1min") is not None
    expect_invalid(
        v.validate_reading_poll_interval("BATTERY_LEVEL"), "59s", "battery_level_poll_interval must be at least 60000ms"
    )
    # The keys come from the mirror's rows with a floor, and every such row is a cover reading's opt-in key.
    keys = {str(k) for k in v.reading_poll_interval_schema("cover")}
    assert keys == {"rain_sensor_poll_interval", "sun_level_poll_interval", "battery_level_poll_interval"}, keys
    assert v.validate_status_refresh_interval("15min") is not None
    assert v.validate_status_refresh_interval("1min") is not None
    expect_invalid(v.validate_status_refresh_interval, "59s", "status_refresh_interval must be at least 60000ms")


@case("hub_validators.validate_linked_remote_entry")
def linked_remote_entry_takes_a_class_or_an_address():
    from esphome.components.home_io_control import hub_validators as v

    assert v.validate_linked_remote_entry("class:vertical_exterior_awning") is not None
    assert v.validate_linked_remote_entry("class:0x14") is not None
    assert v.validate_linked_remote_entry("A1B2C3") is not None
    expect_invalid(v.validate_linked_remote_entry, "class:awnig", "Unknown device class 'awnig'")


def _kite_image(board="xiao-nrf52840", version="1.2.3", body=b"application", proto=(0, 11)):
    """A Bridle image file as a Kite release ships it (SPECIFICATION §3.3 layout)."""
    import hashlib

    header = bytearray(171)
    header[0:4] = b"BRIM"
    header[4] = 1
    header[5], header[6] = proto
    header[7:11] = len(body).to_bytes(4, "little")
    header[11:43] = hashlib.sha256(body).digest()
    header[43 : 43 + len(board)] = board.encode()
    header[75 : 75 + len(version)] = version.encode()
    return bytes(header) + body


@case("coprocessor_update_codegen.validate_kite_board")
def kite_board_is_one_of_the_release_environments():
    from esphome.components.home_io_control import coprocessor_update_codegen as b

    assert b.validate_kite_board("xiao_nrf52840_sx1262") == "xiao_nrf52840_sx1262"
    expect_invalid(b.validate_kite_board, "xiao_nrf52832", "unknown board")


@case("coprocessor_update_codegen.validate_kite_release")
def kite_release_is_a_version_tag():
    from esphome.components.home_io_control import coprocessor_update_codegen as b

    assert b.validate_kite_release("v1.2.3") == "v1.2.3"
    expect_invalid(b.validate_kite_release, "main", "not a Kite release tag")


@case("coprocessor_update_codegen._validate_one_source")
def coprocessor_update_needs_exactly_one_source():
    from esphome.components.home_io_control import coprocessor_update_codegen as b

    assert b._validate_one_source({"release": "v1.2.3"}) == {"release": "v1.2.3"}
    expect_invalid(b._validate_one_source, {"board": "xiao_nrf52840"}, "exactly one of release and file")
    expect_invalid(b._validate_one_source, {"release": "v1.2.3", "file": "a.image"}, "exactly one of release and file")


@case("coprocessor_update_codegen.validate_coprocessor_firmware_update")
def coprocessor_update_needs_a_bridle_radio():
    from esphome.components.home_io_control import coprocessor_update_codegen as b

    assert b.validate_coprocessor_firmware_update({"radio_type": "sx1276"}) == {"radio_type": "sx1276"}
    expect_invalid(b.validate_coprocessor_firmware_update, {"coprocessor_firmware_update": {}, "radio_type": "sx1276"},
                   "needs radio_type: bridle")


@case("coprocessor_update_codegen.create_coprocessor_firmware_update")
def coprocessor_image_errors_become_validation_errors():
    """A wrong image in to_code() is reported as a config error naming the block. A local file needs no network."""
    import tempfile

    import esphome.config_validation as cv
    from esphome.components.home_io_control import coprocessor_update_codegen as b
    from esphome.core import CORE

    original = CORE.config_path
    CORE.config_path = Path("/tmp/hioc-py-test/fixture.yaml")
    try:
        with tempfile.NamedTemporaryFile(suffix=".image") as image:
            image.write(_kite_image(board="itsybitsy-nrf52840"))
            image.flush()
            config = {"coprocessor_firmware_update": {"board": "xiao_nrf52840", "file": image.name}}
            try:
                asyncio.run(b.create_coprocessor_firmware_update(config, var=None))
                raise AssertionError("a wrong board was accepted")
            except cv.Invalid as err:
                assert str(err).startswith("coprocessor_firmware_update: the image is for board itsybitsy-nrf52840"), str(err)
        # An image whose firmware speaks another Bridle version than this hub is refused at build time.
        with tempfile.NamedTemporaryFile(suffix=".image") as image:
            from esphome.components.home_io_control import kite_firmware as _k

            image.write(_kite_image(proto=(_k.hub_protocol()[0], _k.hub_protocol()[1] + 1)))
            image.flush()
            config = {"coprocessor_firmware_update": {"board": "xiao_nrf52840", "file": image.name}}
            try:
                asyncio.run(b.create_coprocessor_firmware_update(config, var=None))
                raise AssertionError("an image of another protocol version was accepted")
            except cv.Invalid as err:
                assert "would refuse it" in str(err), str(err)
    finally:
        CORE.config_path = original


@case()
def kite_firmware_maps_boards_and_checks_images():
    import hashlib

    from esphome.components.home_io_control import kite_firmware as k

    # The names Kite's own board headers carry (src/boards/*.h), checked against the one mapping function.
    assert [k.board_name(e) for e in sorted(k.BOARD_ENVIRONMENTS)] == [
        "feather-nrf52840", "itsybitsy-nrf52840", "xiao-nrf52840", "xiao-nrf52840-sx1262"]
    image = k.read_image(_kite_image(), "xiao_nrf52840")
    assert (image.board, image.version, image.proto, image.body_bytes) == ("xiao-nrf52840", "1.2.3", (0, 11), 11)
    for bad, fragment in ((b"short", "no image header"), (_kite_image(board="other"), "needs xiao-nrf52840"),
                          (_kite_image()[:-1], "truncated"),
                          (_kite_image()[:-1] + b"X", "SHA-256 does not match")):
        try:
            k.read_image(bad, "xiao_nrf52840")
            raise AssertionError(f"accepted: {fragment}")
        except k.KiteFirmwareError as err:
            assert fragment in str(err), str(err)
    # A release: SHA256SUMS names the image, and the image must be the one it names.
    data = _kite_image()
    name = k.image_name("v1.2.3", "xiao_nrf52840")
    sums = f"{hashlib.sha256(data).hexdigest()}  {name}\n".encode()
    files = {k.asset_url("v1.2.3", "SHA256SUMS"): sums, k.asset_url("v1.2.3", name): data}
    assert k.fetch_release_image("v1.2.3", "xiao_nrf52840", lambda url, h=None: files[url]).version == "1.2.3"
    files[k.asset_url("v1.2.3", name)] = data + b"x"
    try:
        k.fetch_release_image("v1.2.3", "xiao_nrf52840", lambda url, h=None: files[url])
        raise AssertionError("a changed image was accepted")
    except k.KiteFirmwareError as err:
        assert "SHA-256" in str(err)
    header = k.render_header(k.read_image(data, "xiao_nrf52840"))
    # The hub's protocol is the one the C++ compiles with, and the host rule is the spec's (0.y: both numbers equal).
    major, minor = k.hub_protocol()
    assert k.version_accepted((major, minor), (major, minor)) and not k.version_accepted((0, 11), (0, 12))
    assert k.version_accepted((1, 2), (1, 5)) and not k.version_accepted((1, 2), (2, 2))
    k.check_protocol(k.read_image(_kite_image(proto=(major, minor)), "xiao_nrf52840"))
    try:
        k.check_protocol(k.read_image(_kite_image(proto=(major, minor + 1)), "xiao_nrf52840"))
        raise AssertionError("another protocol version was accepted")
    except k.KiteFirmwareError as err:
        assert "would refuse it" in str(err)
    assert "COPROCESSOR_FIRMWARE_IMAGE_SIZE = %d" % len(data) in header
    assert 'COPROCESSOR_FIRMWARE_IMAGE_VERSION = "1.2.3"' in header


@case("lr1121_update_codegen.validate_checksum_md5")
def checksum_md5_is_thirty_two_hex_characters():
    from esphome.components.home_io_control import lr1121_update_codegen as l

    md5 = "0123456789abcdef0123456789abcdef"
    assert l.validate_checksum_md5(md5.upper()) == md5
    expect_invalid(l.validate_checksum_md5, md5[:-1], "exactly 32 hex characters")
    expect_invalid(l.validate_checksum_md5, md5[:-1] + "x", "valid hexadecimal")


@case("lr1121_update_codegen.validate_lr1121_firmware_source")
def firmware_source_checks_shape_and_image_class():
    from esphome.components.home_io_control import lr1121_update_codegen as l

    base = "github://Lora-net/radio_firmware_images/lr1121"
    transceiver = f"{base}/transceiver/lr1121_transceiver_0104.bin"
    loader = f"{base}/loader/lr1121_loader_2101.bin"
    assert l.validate_lr1121_firmware_source(transceiver) == transceiver
    assert l.validate_lr1121_firmware_source(loader, expect_loader=True) == loader
    expect_invalid(l.validate_lr1121_firmware_source, "https://example.com/fw.bin", "expected github://")
    expect_invalid(l.validate_lr1121_firmware_source, loader, "only usable through the bootloader: sub-block")
    expect_invalid(lambda v: l.validate_lr1121_firmware_source(v, expect_loader=True), transceiver,
                   "bootloader: source must be a bootloader loader image")


@case("oneway_controllers._no_duplicate_enrollment_classes")
def enrollment_classes_reject_repeats():
    from esphome.components.home_io_control import oneway_controllers as o
    from esphome.components.home_io_control.hub_validators import DEVICE_TYPE_OPTIONS

    # Runs after each entry was resolved to its device-type byte; the message names it again.
    awning, shutter = DEVICE_TYPE_OPTIONS["vertical_exterior_awning"], DEVICE_TYPE_OPTIONS["roller_shutter"]
    assert o._no_duplicate_enrollment_classes([awning, shutter]) == [awning, shutter]
    expect_invalid(o._no_duplicate_enrollment_classes, [awning, awning], "'vertical_exterior_awning' more than once")
    expect_invalid(o._no_duplicate_enrollment_classes, [0xFE, 0xFE], "'0xfe' more than once")


@case()
def derived_oneway_node_id_is_stable_and_per_identity():
    from esphome.components.home_io_control import oneway_controllers as o

    first = o.derive_oneway_node_id("C0FFEE", "awning_remote")
    assert first == o.derive_oneway_node_id("C0FFEE", "awning_remote"), "must not change between builds"
    assert len(first) == 6 and int(first, 16) >= 0
    assert first != o.derive_oneway_node_id("C0FFEE", "screen_remote"), "identities must differ"
    assert first != o.derive_oneway_node_id("C0FFEF", "awning_remote"), "hubs must differ"


@case()
def oneway_invert_position_is_tri_state_in_codegen_and_warns_for_inverted_broadcast_all():
    """`invert_position:` is emitted as an empty optional when absent (the kind decides in C++),
    as true/false when present; an inverted kind on `execute_broadcast: all` without the key logs
    one warning, and setting the key (or a non-inverted kind) logs none."""
    from esphome.components.home_io_control import hub_names as n
    from esphome.components.home_io_control import oneway_controllers as o
    from esphome.components.home_io_control.hub_validators import DEVICE_TYPE_OPTIONS

    def identity(kind, broadcast, **extra):
        base = {
            "id": "remote",
            n.CONF_NODE_ID: "A11CE0",
            n.CONF_SYSTEM_KEY: "00112233445566778899AABBCCDDEEFF",
            n.CONF_MANUFACTURER: 0,
            n.CONF_IO_DEVICE_TYPE: DEVICE_TYPE_OPTIONS[kind],
            n.CONF_INITIAL_SEQUENCE: 0,
            n.CONF_EXECUTE_BROADCAST: broadcast,
            n.CONF_ENROLLMENT: False,
            n.CONF_COMMANDS: ["open"],
        }
        base.update(extra)
        return base

    def expression(**extra):
        return str(o.oneway_controller_expression(identity("horizontal_awning", "typed", **extra), "C0FFEE"))

    assert ".invert_override = {}" in expression()
    assert ".invert_override = true" in expression(**{n.CONF_INVERT_POSITION: True})
    assert ".invert_override = false" in expression(**{n.CONF_INVERT_POSITION: False})

    def warnings_for(entry):
        with logged_messages(o._LOGGER) as messages:
            o.validate_oneway_controllers(
                {
                    n.CONF_NODE_ID: "C0FFEE",
                    n.CONF_SYSTEM_KEY: "00112233445566778899AABBCCDDEEFF",
                    n.CONF_RADIO_TYPE: "sx1262",
                    n.CONF_ONEWAY_CONTROLLERS: [entry],
                }
            )
        return [m for m in messages if "mirrored" in m]

    assert len(warnings_for(identity("horizontal_awning", "all"))) == 1
    assert warnings_for(identity("horizontal_awning", "all", **{n.CONF_INVERT_POSITION: False})) == []
    assert warnings_for(identity("horizontal_awning", "typed")) == []
    assert warnings_for(identity("vertical_exterior_awning", "all")) == []


@case()
def oneway_drives_warns_when_a_typed_identity_drives_a_device_of_another_type():
    """A typed identity that drives a cover or a light of another declared type logs one warning naming both types
    and both remedies; the same type, `execute_broadcast: all`, a device without a declared type and the `unknown`
    type on either side log none, as the hub moves those devices at once."""
    from esphome import final_validate as fv
    from esphome.components.home_io_control import hub_names as n
    from esphome.components.home_io_control import oneway_controllers as o
    from esphome.components.home_io_control.hub_validators import DEVICE_TYPE_OPTIONS

    def warnings_for(identity_kind, broadcast, device_kind, domain="cover"):
        device = {"platform": "home_io_control", "name": "Patio", n.CONF_IO_DEVICE_ID: "30E1F2"}
        if device_kind is not None:
            device[n.CONF_IO_DEVICE_TYPE] = DEVICE_TYPE_OPTIONS[device_kind]
        identity = {
            "id": "patio_1w",
            n.CONF_IO_DEVICE_TYPE: DEVICE_TYPE_OPTIONS[identity_kind],
            n.CONF_EXECUTE_BROADCAST: broadcast,
            n.CONF_DRIVES: ["30E1F2"],
        }
        token = fv.full_config.set({domain: [device]})
        try:
            with logged_messages(o._LOGGER) as messages:
                o.final_validate_oneway_drives({n.CONF_ONEWAY_CONTROLLERS: [identity]})
        finally:
            fv.full_config.reset(token)
        return [m for m in messages if "after the read that follows" in m]

    messages = warnings_for("roller_shutter", "typed", "horizontal_awning")
    assert messages == [
        "oneway_controllers id 'patio_1w' addresses roller_shutter devices but drives 'Patio', a horizontal_awning: "
        "'Patio' shows the identity's commands only after the read that follows. Set execute_broadcast: all, or "
        "io_device_type: horizontal_awning on the identity"
    ], messages
    assert len(warnings_for("roller_shutter", "typed", "light", domain="light")) == 1, "a driven light is judged too"
    assert warnings_for("horizontal_awning", "typed", "horizontal_awning") == []
    assert warnings_for("roller_shutter", "all", "horizontal_awning") == []
    assert warnings_for("roller_shutter", "typed", None) == []
    assert warnings_for("roller_shutter", "typed", "unknown") == []
    assert warnings_for("unknown", "typed", "horizontal_awning") == []


@case()
def bridle_uart_without_an_rx_pull_up_logs_one_warning_and_a_pull_up_logs_none():
    """A Bridle `uart:` whose `rx_pin` sets no pull-up logs one warning that names the rule and the fix (the line floats
    while the co-processor resets, spec section 2.1); a pull-up, and a uart with no `rx_pin` to judge, log none. The
    config is never rejected for it: an external pull-up resistor is the user's case for ignoring the warning."""
    from esphome import final_validate as fv
    from esphome.components.home_io_control import hub_validators as hv

    class FullConfig:
        """The two lookups final_validate_bridle_uart() makes: where a UART id lives, and what is configured there."""

        def __init__(self, uart):
            self.uart = uart

        def get_path_for_id(self, _id):
            return ["uart", 0, "id"]

        def get_config_for_path(self, _path):
            return self.uart

    def warnings_for(rx_pin):
        uart = {"baud_rate": 1000000, "rx_buffer_size": 1024}
        if rx_pin is not None:
            uart["rx_pin"] = rx_pin
        config = {hv.CONF_RADIO_TYPE: "bridle", hv.CONF_UART_ID: "bridle_uart"}
        token = fv.full_config.set(FullConfig(uart))
        try:
            with logged_messages(hv._LOGGER) as messages:
                assert hv.final_validate_bridle_uart(config) is config
        finally:
            fv.full_config.reset(token)
        return [m for m in messages if "pull-up" in m]

    plain = {"number": 20, "mode": {"input": True, "output": False, "pullup": False}}
    pulled = {"number": 20, "mode": {"input": True, "output": False, "pullup": True}}
    messages = warnings_for(plain)
    assert len(messages) == 1, messages
    assert "Bridle specification section 2.1" in messages[0] and "pullup: true" in messages[0], messages
    assert warnings_for({"number": 20}) != [], "a pin with no mode says nothing about a pull-up"
    assert warnings_for(pulled) == []
    assert warnings_for(None) == []


@case()
def oneway_low_power_codegen_unset_and_false_are_four_short_copies_true_is_the_wake_up_shape():
    """`low_power:` unset and `false` both emit ALWAYS_ALIVE, `true` emits LOW_POWER, whatever the
    manufacturer (ADR 0122)."""
    from esphome.components.home_io_control import hub_names as n
    from esphome.components.home_io_control import oneway_controllers as o
    from esphome.components.home_io_control.hub_validators import DEVICE_TYPE_OPTIONS

    def expression(manufacturer, **extra):
        identity = {
            "id": "remote",
            n.CONF_NODE_ID: "A11CE0",
            n.CONF_SYSTEM_KEY: "00112233445566778899AABBCCDDEEFF",
            n.CONF_MANUFACTURER: manufacturer,
            n.CONF_IO_DEVICE_TYPE: DEVICE_TYPE_OPTIONS["roller_shutter"],
            n.CONF_INITIAL_SEQUENCE: 0,
            n.CONF_EXECUTE_BROADCAST: "typed",
            n.CONF_ENROLLMENT: False,
            n.CONF_COMMANDS: ["open"],
        }
        identity.update(extra)
        return str(o.oneway_controller_expression(identity, "C0FFEE"))

    always = ".power_class = esphome::home_io_control::OneWayPowerClass::ALWAYS_ALIVE"
    low = ".power_class = esphome::home_io_control::OneWayPowerClass::LOW_POWER"
    for manufacturer in (0x00, 0x01, 0x02, 0x7E):  # unset, VELUX, Somfy, one with no profile
        assert always in expression(manufacturer)
        assert always in expression(manufacturer, **{n.CONF_LOW_POWER: False})
        assert low in expression(manufacturer, **{n.CONF_LOW_POWER: True})


def _resolved_oneway(kind="horizontal_awning", radio_type="sx1262", manufacturer_explicit=True, **extra):
    """A `_ResolvedIdentity` for the one-way warning-rule cases, with the schema defaults filled."""
    from esphome.components.home_io_control import hub_names as n
    from esphome.components.home_io_control import oneway_controllers as o
    from esphome.components.home_io_control.hub_validators import DEVICE_TYPE_OPTIONS

    identity = {
        "id": "remote",
        n.CONF_NODE_ID: "A11CE0",
        n.CONF_SYSTEM_KEY: "00112233445566778899AABBCCDDEEFF",
        n.CONF_MANUFACTURER: 0,
        n.CONF_IO_DEVICE_TYPE: DEVICE_TYPE_OPTIONS[kind],
        n.CONF_EXECUTE_BROADCAST: "typed",
        n.CONF_ENROLLMENT: False,
        n.CONF_COMMANDS: ["open"],
    }
    identity.update(extra)
    return o._ResolvedIdentity(identity, radio_type, manufacturer_explicit)


@case()
def oneway_warning_for_an_unprofiled_manufacturer_needs_an_explicit_vendor_that_can_transmit():
    from esphome.components.home_io_control import hub_names as n
    from esphome.components.home_io_control import oneway_controllers as o
    from esphome.components.home_io_control.hub_validators import ONEWAY_WIRE_PROFILE_MANUFACTURERS

    assert o._warn_unprofiled_manufacturer(_resolved_oneway(**{n.CONF_MANUFACTURER: 0x7F})) == (
        "home_io_control: oneway_controllers 'remote' has manufacturer 0x7F, which has no "
        "1W wire profile -- using the Somfy-shaped defaults (ACEI 0x43). Set execute_acei: "
        "explicitly if that is wrong for your device."
    )
    assert o._warn_unprofiled_manufacturer(
        _resolved_oneway(**{n.CONF_MANUFACTURER: sorted(ONEWAY_WIRE_PROFILE_MANUFACTURERS)[0]})
    ) is None
    assert o._warn_unprofiled_manufacturer(
        _resolved_oneway(manufacturer_explicit=False, **{n.CONF_MANUFACTURER: 0x7F})
    ) is None
    assert o._warn_unprofiled_manufacturer(
        _resolved_oneway(**{n.CONF_MANUFACTURER: 0x7F, n.CONF_COMMANDS: []})
    ) is None


@case()
def oneway_warning_for_a_velux_interior_blind_names_the_default_sweep():
    from esphome.components.home_io_control import hub_names as n
    from esphome.components.home_io_control import oneway_controllers as o
    from esphome.components.home_io_control.hub_validators import MANUFACTURER_OPTIONS

    velux = {n.CONF_MANUFACTURER: MANUFACTURER_OPTIONS["velux"], n.CONF_ENROLLMENT: True}
    assert o._warn_velux_interior_blind_default_sweep(_resolved_oneway("vertical_interior_blind", **velux)) == (
        "home_io_control: oneway_controllers 'remote' is a VELUX vertical_interior_blind with "
        "enrollment: true, but "
        "enrollment_classes: is unset, so the enrollment 0x30 sweep uses the exterior-shading "
        "default roller_shutter/vertical_exterior_awning/dual_roller_shutter and ignores "
        "io_device_type. This device may enroll on other classes: set enrollment_classes: (a KLI "
        "312 interior blind uses [vertical_interior_blind, interior_venetian_blind]). To find "
        "yours, press Gear on the existing remote and use the classes named in its 'rx 1W "
        "remote ... (0x2E)' DEBUG log lines -- see 'Finding your enrollment classes' in the "
        "1W transmit docs."
    )
    assert "interior_venetian_blind" in o._warn_velux_interior_blind_default_sweep(
        _resolved_oneway("interior_venetian_blind", **velux)
    ).split("is a VELUX ")[1].split(" ")[0]
    assert o._warn_velux_interior_blind_default_sweep(_resolved_oneway("roller_shutter", **velux)) is None
    assert o._warn_velux_interior_blind_default_sweep(
        _resolved_oneway("vertical_interior_blind", **velux, **{n.CONF_ENROLLMENT_CLASSES: [1]})
    ) is None
    assert o._warn_velux_interior_blind_default_sweep(
        _resolved_oneway("vertical_interior_blind", **{n.CONF_MANUFACTURER: 0, n.CONF_ENROLLMENT: True})
    ) is None


@case()
def oneway_warning_for_an_inverted_kind_on_broadcast_all_unless_invert_position_is_set():
    from esphome.components.home_io_control import hub_names as n
    from esphome.components.home_io_control import oneway_controllers as o

    broadcast = {n.CONF_EXECUTE_BROADCAST: "all"}
    assert o._warn_inverted_kind_broadcast_all(_resolved_oneway(**broadcast)) == (
        "home_io_control: oneway_controllers 'remote' is an inverted device kind with "
        "execute_broadcast: all -- open/close are mirrored for every receiver of this "
        "broadcast; set invert_position explicitly if this identity also drives "
        "non-awning devices."
    )
    assert o._warn_inverted_kind_broadcast_all(_resolved_oneway(**broadcast, **{n.CONF_INVERT_POSITION: False})) is None
    assert o._warn_inverted_kind_broadcast_all(_resolved_oneway("vertical_exterior_awning", **broadcast)) is None
    assert o._warn_inverted_kind_broadcast_all(_resolved_oneway()) is None
    assert o._warn_inverted_kind_broadcast_all(_resolved_oneway(**broadcast, **{n.CONF_COMMANDS: []})) is None


@case()
def oneway_warning_for_enrollment_classes_applies_only_to_velux_enrollment():
    from esphome.components.home_io_control import hub_names as n
    from esphome.components.home_io_control import oneway_controllers as o
    from esphome.components.home_io_control.hub_validators import MANUFACTURER_OPTIONS

    velux = MANUFACTURER_OPTIONS["velux"]
    classes = {n.CONF_ENROLLMENT_CLASSES: [1]}
    assert o._warn_inert_enrollment_classes(_resolved_oneway(**classes, **{n.CONF_ENROLLMENT: True})) == (
        "home_io_control: oneway_controllers 'remote' sets enrollment_classes: but it only "
        "affects the VELUX enrollment gesture (needs manufacturer: velux AND "
        "enrollment: true) -- it is ignored here."
    )
    assert o._warn_inert_enrollment_classes(
        _resolved_oneway(**classes, **{n.CONF_MANUFACTURER: velux})
    ) is not None
    assert o._warn_inert_enrollment_classes(
        _resolved_oneway(**classes, **{n.CONF_MANUFACTURER: velux, n.CONF_ENROLLMENT: True})
    ) is None
    assert o._warn_inert_enrollment_classes(_resolved_oneway()) is None


@case()
def oneway_enrollment_without_an_explicit_manufacturer_has_a_problem_text():
    from esphome.components.home_io_control import hub_names as n
    from esphome.components.home_io_control import oneway_controllers as o

    assert o._enrollment_manufacturer_problem(
        _resolved_oneway(manufacturer_explicit=False, **{n.CONF_ENROLLMENT: True})
    ).startswith("oneway_controllers id 'remote' has enrollment: true but no manufacturer: set.")
    assert o._enrollment_manufacturer_problem(_resolved_oneway(**{n.CONF_ENROLLMENT: True})) is None
    assert o._enrollment_manufacturer_problem(_resolved_oneway(manufacturer_explicit=False)) is None


@case()
def oneway_identity_resolves_defaults_and_declares_entity_ids():
    from esphome.components.home_io_control import hub_names as n
    from esphome.components.home_io_control import oneway_controllers as o
    from esphome.const import CONF_ID

    hub = {n.CONF_NODE_ID: "C0FFEE", n.CONF_SYSTEM_KEY: "00112233445566778899AABBCCDDEEFF", n.CONF_RADIO_TYPE: "sx1262"}
    identity = {
        "id": "remote", n.CONF_COMMANDS: ["open", "close"], n.CONF_ENROLLMENT: True,
    }
    resolved = o._resolve_identity_defaults(identity, hub)
    assert resolved.identity[n.CONF_NODE_ID] == o.derive_oneway_node_id("C0FFEE", "remote")
    assert resolved.identity[n.CONF_NODE_ID_DERIVED] is True
    assert resolved.identity[n.CONF_SYSTEM_KEY] == hub[n.CONF_SYSTEM_KEY]
    assert resolved.identity[n.CONF_MANUFACTURER] == 0 and not resolved.manufacturer_explicit
    assert resolved.radio_type == "sx1262"

    o._inject_identity_entity_ids(identity)
    assert sorted(identity[n.CONF_BUTTON_IDS]) == ["close", "open"]
    assert identity[n.CONF_BUTTON_IDS]["open"][CONF_ID].id == "remote_open"
    assert identity[n.CONF_LAST_COMMAND_SENSOR_ID].id == "remote_last_1w_command"
    assert identity[n.CONF_ENROLL_BUTTON_ID].id == "remote_enroll"
    assert n.CONF_COVER_ENTITY_ID not in identity, "an identity without cover: declares no cover"

    identity[n.CONF_COVER] = "Awning"
    o._inject_identity_entity_ids(identity)
    assert identity[n.CONF_COVER_ENTITY_ID].id == "remote_cover", "declared at validation, not in to_code()"
    assert identity[n.CONF_COVER_ENTITY_ID].is_declaration


@case("oneway_controllers._no_duplicate_followed_remotes")
def followed_remotes_reject_repeats():
    from esphome.components.home_io_control import oneway_controllers as o

    assert o._no_duplicate_followed_remotes(["9D6085", "AABBCC"]) == ["9D6085", "AABBCC"]
    expect_invalid(o._no_duplicate_followed_remotes, ["9D6085", "9D6085"], "follows has '9D6085' more than once")


@case()
def oneway_cover_needs_a_cover_kind_and_follows_needs_a_cover():
    from esphome.components.home_io_control import hub_names as n
    from esphome.components.home_io_control import oneway_controllers as o

    awning = {n.CONF_COVER: "Awning", n.CONF_FOLLOWS: ["9D6085"]}
    assert o._cover_problem(_resolved_oneway("vertical_exterior_awning", **awning)) is None
    assert o._cover_problem(_resolved_oneway("horizontal_awning", **awning)) is None
    assert o._cover_problem(_resolved_oneway("garage_opener", **awning)) is None, "a named position of its own is enough"
    assert o._cover_problem(_resolved_oneway("light", **{n.CONF_FOLLOWS: []})) is None, "no cover: asks for nothing"
    assert o._cover_problem(_resolved_oneway(**{n.CONF_FOLLOWS: []})) is None

    problem = o._cover_problem(_resolved_oneway("light", **awning))
    assert problem.startswith("oneway_controllers id 'remote' has cover: but its io_device_type 'light' is not a cover kind")
    assert "has cover: but its io_device_type '0x7f'" in o._cover_problem(
        _resolved_oneway(**{n.CONF_IO_DEVICE_TYPE: 0x7F, n.CONF_COVER: "Awning"})
    ), "a raw node type has no capabilities and no cover"

    assert "has follows: but neither cover: nor light:" in o._entity_problem(
        _resolved_oneway("vertical_exterior_awning", **{n.CONF_FOLLOWS: ["9D6085"]})
    )
    assert o._entity_problem(_resolved_oneway("vertical_exterior_awning", **awning)) is None
    assert o._entity_problem(_resolved_oneway("light", **{n.CONF_LIGHT: "Lamp", n.CONF_FOLLOWS: ["9D6085"]})) is None, (
        "a light takes follows: too"
    )
    assert "has both cover: and light:" in o._entity_problem(
        _resolved_oneway("vertical_exterior_awning", **awning, **{n.CONF_LIGHT: "Lamp"})
    )


@case()
def oneway_travel_durations_need_both_keys_and_a_cover():
    from datetime import timedelta

    from esphome.components.home_io_control import hub_names as n
    from esphome.components.home_io_control import oneway_controllers as o

    durations = {n.CONF_OPEN_DURATION: timedelta(seconds=24), n.CONF_CLOSE_DURATION: timedelta(seconds=22)}
    cover = {n.CONF_COVER: "Awning"}
    assert o._cover_problem(_resolved_oneway("vertical_exterior_awning", **cover, **durations)) is None
    assert o._cover_problem(_resolved_oneway("vertical_exterior_awning", **cover)) is None, "no durations is the plain cover"
    assert o._cover_problem(_resolved_oneway("vertical_exterior_awning")) is None

    only_open = {n.CONF_OPEN_DURATION: timedelta(seconds=24)}
    assert "close_duration: is missing" in o._cover_problem(_resolved_oneway("vertical_exterior_awning", **cover, **only_open))
    only_close = {n.CONF_CLOSE_DURATION: timedelta(seconds=22)}
    assert "open_duration: is missing" in o._cover_problem(_resolved_oneway("vertical_exterior_awning", **cover, **only_close))
    assert "but no cover:" in o._cover_problem(_resolved_oneway("vertical_exterior_awning", **durations))


@case()
def oneway_tilt_with_position_needs_the_frame_way_and_a_kind_that_tilts():
    from datetime import timedelta

    from esphome.components.home_io_control import hub_names as n
    from esphome.components.home_io_control import oneway_controllers as o

    travel = {n.CONF_OPEN_DURATION: timedelta(seconds=24), n.CONF_CLOSE_DURATION: timedelta(seconds=22)}
    frame = {n.CONF_COVER: "Blind", n.CONF_SET_POSITION: "frame", **travel}
    assert o._tilt_with_position_problem(
        _resolved_oneway("exterior_venetian_blind", **frame, **{n.CONF_TILT_WITH_POSITION: True})
    ) is None
    assert o._tilt_with_position_problem(
        _resolved_oneway("exterior_venetian_blind", **frame, **{n.CONF_TILT_WITH_POSITION: False})
    ) is None, "off asks for nothing"
    assert o._tilt_with_position_problem(_resolved_oneway("vertical_exterior_awning", **frame)) is None, "default off"

    timed = {n.CONF_COVER: "Blind", n.CONF_SET_POSITION: "timed", **travel}
    assert "but not set_position: frame" in o._tilt_with_position_problem(
        _resolved_oneway("exterior_venetian_blind", **timed, **{n.CONF_TILT_WITH_POSITION: True})
    )
    assert "but not set_position: frame" in o._tilt_with_position_problem(
        _resolved_oneway("exterior_venetian_blind", **{n.CONF_COVER: "Blind", n.CONF_TILT_WITH_POSITION: True})
    ), "no way chosen is the timed way"
    assert "takes no one-way tilt" in o._tilt_with_position_problem(
        _resolved_oneway("vertical_exterior_awning", **frame, **{n.CONF_TILT_WITH_POSITION: True})
    )


@case()
def oneway_light_needs_a_light_kind_and_its_keys_need_the_light():
    from datetime import timedelta

    from esphome.components.home_io_control import hub_names as n
    from esphome.components.home_io_control import oneway_controllers as o

    fades = {n.CONF_ON_DURATION: timedelta(seconds=5), n.CONF_OFF_DURATION: timedelta(seconds=5)}
    light = {n.CONF_LIGHT: "Lamp"}
    dimmable = {n.CONF_DIMMABLE: True}
    assert o._entity_problem(_resolved_oneway("light", **light)) is None, "a binary light"
    assert o._entity_problem(_resolved_oneway("light", **light, **dimmable)) is None, "a slider with no fade times"
    assert o._entity_problem(_resolved_oneway("light", **light, **dimmable, **fades)) is None
    assert o._entity_problem(
        _resolved_oneway("light", **light, **dimmable, **fades, **{n.CONF_SET_POSITION: "frame"})
    ) is None
    assert o._entity_problem(_resolved_oneway("light")) is None, "no light: asks for nothing"

    assert "has light: but its io_device_type 'vertical_exterior_awning' is not a light kind" in o._entity_problem(
        _resolved_oneway("vertical_exterior_awning", **light)
    )
    for key, value in ((n.CONF_DIMMABLE, True), (n.CONF_ON_DURATION, timedelta(seconds=5)), (n.CONF_OFF_DURATION, timedelta(seconds=5))):
        assert f"has {key}: but no light:" in o._entity_problem(_resolved_oneway("light", **{key: value}))
    assert "off_duration: is missing" in o._entity_problem(
        _resolved_oneway("light", **light, **dimmable, **{n.CONF_ON_DURATION: timedelta(seconds=5)})
    )
    assert "on_duration: is missing" in o._entity_problem(
        _resolved_oneway("light", **light, **dimmable, **{n.CONF_OFF_DURATION: timedelta(seconds=5)})
    )
    assert "is not dimmable" in o._entity_problem(_resolved_oneway("light", **light, **fades))
    assert "has set_position: but no fade times" in o._entity_problem(
        _resolved_oneway("light", **light, **dimmable, **{n.CONF_SET_POSITION: "timed"})
    )
    assert "has set_position: but no travel times on a cover" in o._entity_problem(
        _resolved_oneway("vertical_exterior_awning", **{n.CONF_COVER: "Awning", n.CONF_SET_POSITION: "timed"})
    )
    assert o._entity_problem(
        _resolved_oneway(
            "vertical_exterior_awning",
            **{
                n.CONF_COVER: "Awning",
                n.CONF_SET_POSITION: "frame",
                n.CONF_OPEN_DURATION: timedelta(seconds=20),
                n.CONF_CLOSE_DURATION: timedelta(seconds=20),
            },
        )
    ) is None, "a cover's slider way with its travel times"
    assert "has set_position: but neither cover: nor light:" in o._entity_problem(
        _resolved_oneway("vertical_exterior_awning", **{n.CONF_SET_POSITION: "timed"})
    )


@case()
def oneway_light_entity_id_is_declared_at_validation_time():
    from esphome.components.home_io_control import hub_names as n
    from esphome.components.home_io_control import oneway_controllers as o

    identity = {
        "id": "lamp",
        n.CONF_COMMANDS: ["open"],
        n.CONF_ENROLLMENT: False,
        n.CONF_LIGHT: "Lamp",
    }
    o._inject_identity_entity_ids(identity)
    assert identity[n.CONF_LIGHT_ENTITY_ID].id == "lamp_light", "declared at validation, not in to_code()"
    assert identity[n.CONF_LIGHT_ENTITY_ID].is_declaration
    assert identity[n.CONF_LIGHT_STATE_ID].id == "lamp_light_state", "the LightState beside it is a component too"
    assert identity[n.CONF_LIGHT_STATE_ID].is_declaration
    assert n.CONF_LIGHT_GAMMA_TABLE_ID not in identity, "a binary light has no gamma table"

    identity = {**identity, n.CONF_DIMMABLE: True}
    o._inject_identity_entity_ids(identity)
    assert identity[n.CONF_LIGHT_GAMMA_TABLE_ID].id == "lamp_light_gamma_table", "a brightness light's gamma table"
    assert identity[n.CONF_LIGHT_GAMMA_TABLE_ID].is_declaration


@case()
def oneway_dimmable_light_declares_no_gamma_table_on_an_esphome_without_them():
    # ESPHome before 2026.9 has no light.GammaTable and no gamma_table_id key (issue #74).
    from esphome.components.home_io_control import hub_names as n
    from esphome.components.home_io_control import oneway_controllers as o

    identity = {
        "id": "lamp",
        n.CONF_COMMANDS: ["open"],
        n.CONF_ENROLLMENT: False,
        n.CONF_LIGHT: "Lamp",
        n.CONF_DIMMABLE: True,
    }
    real = o._light_has_gamma_table
    o._light_has_gamma_table = lambda: False
    try:
        o._inject_identity_entity_ids(identity)
    finally:
        o._light_has_gamma_table = real
    assert n.CONF_LIGHT_STATE_ID in identity, "the light itself is still declared"
    assert n.CONF_LIGHT_GAMMA_TABLE_ID not in identity, "no gamma table where ESPHome has none"


@case()
def oneway_light_kind_is_decided_by_the_light_capability_class():
    from esphome.components.home_io_control import hub_validators as v

    assert v.kind_is_light(v.DEVICE_TYPE_OPTIONS["light"])
    for kind in (*v.DEFAULT_COVER_DEVICE_CLASS, "lock", "on_off_switch", "electrical_heater", "exterior_heating"):
        assert not v.kind_is_light(v.DEVICE_TYPE_OPTIONS[kind]), kind
    assert not v.kind_is_light(0x7F), "a raw node type is no named light kind"


@case()
def oneway_cover_kind_is_decided_by_a_named_position_capability():
    from esphome.components.home_io_control import hub_validators as v

    # Every kind a two-way cover gives a device class is a cover kind here too, so a new cover row without a named
    # position fails this test instead of silently refusing `cover:` on its one-way identity.
    for kind in (*v.DEFAULT_COVER_DEVICE_CLASS, "bioclimatic_pergola"):
        assert v.kind_is_cover(v.DEVICE_TYPE_OPTIONS[kind]), kind
    for kind in ("light", "lock", "on_off_switch", "electrical_heater", "exterior_heating", "domestic_hot_water"):
        assert not v.kind_is_cover(v.DEVICE_TYPE_OPTIONS[kind]), kind


@case()
def tuning_enum_assignments_cover_every_enum_select_with_its_option_names():
    """Each enum select offers exactly the option names its assignment maps to a C++ enumerator,
    so a selectable option always generates code."""
    from esphome.components.home_io_control import tuning as t

    keys = [key for key, _field, _options in t._ENUM_ASSIGNMENTS]
    assert len(keys) == len(set(keys)), "an enum key is assigned twice"
    for key, field, options in t._ENUM_ASSIGNMENTS:
        assert t._SELECT_OPTIONS[key] == list(options), f"{key}: select options differ from the assignment table"
        assert field == key, f"{key}: the C++ field is named after the YAML key"
    enum_selects = set(t._SELECT_OPTIONS) - set(t._BOOL_PARAMS) - {
        t.CONF_PAIRING_DISCOVERY_COMMANDS, t.CONF_PAIRING_DISCOVERY_DESTINATION, t.CONF_PAIRING_DISCOVERY_PAYLOAD,
    }
    assert enum_selects == set(keys), f"enum selects without an assignment: {sorted(enum_selects - set(keys))}"


@case()
def hub_entity_ids_are_declared_at_validation_time():
    """ESPHome 2026.x sizes its component vector from IDs known at the end of validation, so the
    hub-flag entities must get their IDs here, under names derived from the hub ID."""
    from esphome.const import CONF_ID
    from esphome.core import ID
    from esphome.components.home_io_control import hub_entities as e
    from esphome.components.home_io_control import hub_names as n

    injectors = [
        (e.inject_accept_foreign_pairing_switch_id, n.CONF_ACCEPT_FOREIGN_PAIRING,
         n.CONF_ACCEPT_FOREIGN_PAIRING_SWITCH_ID, "accept_foreign_pairing_switch"),
        (e.inject_recover_oneway_key_switch_id, n.CONF_RECOVER_ONEWAY_KEY,
         n.CONF_RECOVER_ONEWAY_KEY_SWITCH_ID, "recover_oneway_key_switch"),
        (e.inject_scan_paired_devices_button_id, n.CONF_SCAN_PAIRED_DEVICES_BUTTON,
         n.CONF_SCAN_PAIRED_DEVICES_BUTTON_ID, "scan_paired_devices_button"),
        (e.inject_discover_and_pair_button_id, n.CONF_DISCOVER_AND_PAIR_BUTTON,
         n.CONF_DISCOVER_AND_PAIR_BUTTON_ID, "discover_and_pair_button"),
        (e.inject_discover_and_pair_result_sensor_id, n.CONF_DISCOVER_AND_PAIR_BUTTON,
         n.CONF_DISCOVER_AND_PAIR_RESULT_SENSOR_ID, "pairing_result_sensor"),
        (e.inject_device_event_sensor_id, n.CONF_DIAGNOSTIC_PROBES,
         n.CONF_DEVICE_EVENT_SENSOR_ID, "device_event_sensor"),
    ]
    for inject, flag, id_key, suffix in injectors:
        explicit = inject({CONF_ID: ID("my_hub", is_declaration=True), flag: True})
        assert explicit[id_key].id == f"my_hub_{suffix}", explicit[id_key].id
        assert explicit[id_key].is_declaration
        # An auto-generated hub ID is still unresolved (None) at this point.
        auto = inject({CONF_ID: ID(None, is_declaration=True), flag: True})
        assert auto[id_key].id == f"home_io_control_{suffix}", auto[id_key].id
        off = inject({CONF_ID: ID("my_hub", is_declaration=True), flag: False})
        assert id_key not in off, f"{suffix} declared although its flag is off"


@case()
def heater_window_companions_are_declared_at_validation_time():
    """The window sensor and detection switch of a heater that has them get their IDs while the
    schema validates (ESPHome 2026.x sizes its component vector from the IDs known by then); a
    heater kind without them, or one declared without a type, gets none."""
    from esphome.const import CONF_ID, CONF_NAME
    from esphome.core import ID
    from esphome.components.home_io_control import climate as c
    from esphome.components.home_io_control import hub_validators as v

    def config(device_type=None, subtype=None):
        cfg = {CONF_ID: ID("living", is_declaration=True), CONF_NAME: "Living"}
        if device_type is not None:
            cfg["io_device_type"] = device_type
        if subtype is not None:
            cfg["io_subtype"] = subtype
        return cfg

    heater = v.DEVICE_TYPE_OPTIONS["electrical_heater"]
    with_window = c._inject_companion_ids(config(heater, 1))
    assert with_window["_window_sensor_id"].id == "living_window_sensor"
    assert with_window["_window_sensor_id"].is_declaration
    assert with_window["_window_detection_switch_id"].id == "living_window_detection_switch"
    # Each companion is declared as the class of the entity that shows its reading.
    assert str(with_window["_window_sensor_id"].type).endswith("IOHomeDeviceReadingBinarySensor")
    assert str(with_window["_window_detection_switch_id"].type).endswith("IOHomeHeaterSettingSwitch")
    towel = config(heater, 1)
    towel["io_model"] = "towel_dryer"
    for cfg in (
        config(heater, 0),
        config(heater),
        config(),
        config(v.DEVICE_TYPE_OPTIONS["roller_shutter"], 1),
        towel,
    ):
        out = c._inject_companion_ids(cfg)
        assert "_window_sensor_id" not in out, cfg
        assert "_window_detection_switch_id" not in out, cfg


@case("platform_common.validate_optional_keys")
def heating_level_is_accepted_only_where_the_heater_reports_a_level():
    """`heating_level:` passes on a plain heater and a towel dryer (the REPORTS_HEATING_LEVEL capability of their
    rows). On a radiator, a heater with a light and a pilot-wire interface, from which the hub reads no level, it is
    refused with a hint to remove it; on another device type and on an entry with no declared type it is
    refused with the kind to declare."""
    import esphome.config_validation as cv
    from esphome.components.home_io_control import hub_validators as v
    from esphome.components.home_io_control import platform_common as pc

    key = "heating_level"
    heater = v.DEVICE_TYPE_OPTIONS["electrical_heater"]
    plain = {"io_device_type": heater, "io_subtype": 0}
    pilot_wire = {**plain, "io_model": "pilot_wire_interface"}
    dryer = {"io_device_type": heater, "io_subtype": 1, "io_model": "towel_dryer"}
    radiator = {"io_device_type": heater, "io_subtype": 1}
    with_light = {**radiator, "io_model": "heater_with_light"}
    for kind in (plain, dryer, {"io_device_type": heater}):
        cfg = {**kind, key: {}}
        assert climate_reading_keys(cfg) is cfg, kind
    untouched = dict(radiator)
    assert climate_reading_keys(untouched) is untouched
    for kind in (radiator, with_light, pilot_wire):
        try:
            climate_reading_keys({**kind, key: {}})
        except cv.Invalid as err:
            assert "heating_level is not available on electrical_heater" in str(err), str(err)
            assert "the hub reads no heating level from this heater" in str(err) and "remove heating_level:" in str(err), str(err)
        else:
            raise AssertionError(f"accepted heating_level on {kind}")
    for kind in ({"io_device_type": v.DEVICE_TYPE_OPTIONS["heat_pump"]}, {"io_device_type": v.DEVICE_TYPE_OPTIONS["heating_temperature_interface"]}, {}):
        try:
            climate_reading_keys({**kind, key: {}})
        except cv.Invalid as err:
            assert "heating_level needs io_device_type: electrical_heater, io_subtype: 0 and no io_model" in str(err), str(err)
            assert "io_subtype: 1 and io_model: towel_dryer" in str(err), str(err)
        else:
            raise AssertionError(f"accepted heating_level on {kind}")


@case()
def reading_keys_are_accepted_only_on_a_kind_with_their_capability():
    """`central_heating_mode:` passes on a towel dryer (the CENTRAL_HEATING_MODE capability of its row);
    `occupancy_detection:` passes on a radiator and a heater with a light (OCCUPANCY), `occupancy:` on those and on a
    towel dryer (ROOM_OCCUPANCY, a presence sensor of its own); `energy:` passes
    on a radiator, a towel dryer and a heater with a light (ENERGY_METER); `remaining_time:`, `boost_duration:` and
    `drying_duration:` pass on a towel dryer only (RUN_TIMERS), and so do the numbers that write them
    (`boost_duration_setting:`, `drying_duration_setting:`); `weather_condition:`, `weather_min_temperature:` and
    `weather_max_temperature:` pass on a towel dryer only (WEATHER_DISPLAY), and so do `humidity:`,
    `room_temperature:` and `light_level:` (ROOM_SENSORS). Each is refused
    on every other heater kind, another device and an entry with no declared type, with a message naming the
    kind to declare; an entry without the keys is untouched."""
    import esphome.config_validation as cv
    from esphome.components.home_io_control import hub_validators as v
    from esphome.components.home_io_control import platform_common as pc

    heater = v.DEVICE_TYPE_OPTIONS["electrical_heater"]
    heat_pump = v.DEVICE_TYPE_OPTIONS["heat_pump"]
    radiator = {"io_device_type": heater, "io_subtype": 1}
    dryer = {**radiator, "io_model": "towel_dryer"}
    with_light = {**radiator, "io_model": "heater_with_light"}
    pilot_wire = {"io_device_type": heater, "io_subtype": 0, "io_model": "pilot_wire_interface"}
    plain = {"io_device_type": heater, "io_subtype": 0}
    pump = {"io_device_type": heat_pump}

    untouched = dict(radiator)
    assert climate_reading_keys(untouched) is untouched

    accepted = {
        "central_heating_mode": (dryer,),
        "occupancy_detection": (radiator, with_light),
        "occupancy": (radiator, with_light, dryer),
        "energy": (radiator, dryer, with_light),
        "remaining_time": (dryer,),
        "boost_duration": (dryer,),
        "drying_duration": (dryer,),
        "boost_duration_setting": (dryer,),
        "drying_duration_setting": (dryer,),
        "weather_condition": (dryer,),
        "weather_min_temperature": (dryer,),
        "weather_max_temperature": (dryer,),
        "humidity": (dryer,),
        "room_temperature": (dryer,),
        "light_level": (dryer,),
        "heating_level": (plain, dryer),
    }
    refused = {
        "central_heating_mode": (radiator, with_light, plain, pilot_wire, pump, {}),
        "occupancy_detection": (dryer, plain, pilot_wire, pump, {}),
        "occupancy": (plain, pilot_wire, pump, {}),
        "energy": (plain, pilot_wire, pump, {}),
        "remaining_time": (radiator, with_light, plain, pilot_wire, pump, {}),
        "boost_duration": (radiator, with_light, plain, pilot_wire, pump, {}),
        "drying_duration": (radiator, with_light, plain, pilot_wire, pump, {}),
        "boost_duration_setting": (radiator, with_light, plain, pilot_wire, pump, {}),
        "drying_duration_setting": (radiator, with_light, plain, pilot_wire, pump, {}),
        "weather_condition": (radiator, with_light, plain, pilot_wire, pump, {}),
        "weather_min_temperature": (radiator, with_light, plain, pilot_wire, pump, {}),
        "weather_max_temperature": (radiator, with_light, plain, pilot_wire, pump, {}),
        "humidity": (radiator, with_light, plain, pilot_wire, pump, {}),
        "room_temperature": (radiator, with_light, plain, pilot_wire, pump, {}),
        "light_level": (radiator, with_light, plain, pilot_wire, pump, {}),
        "heating_level": (radiator, with_light, pilot_wire, pump, {}),
    }
    hint = {
        "central_heating_mode": "io_model: towel_dryer",
        "occupancy_detection": "io_model: heater_with_light",
        "occupancy": "io_model: heater_with_light",
        "energy": "io_model: towel_dryer or io_model: heater_with_light",
        "remaining_time": "io_model: towel_dryer",
        "boost_duration": "io_model: towel_dryer",
        "drying_duration": "io_model: towel_dryer",
        "boost_duration_setting": "io_model: towel_dryer",
        "drying_duration_setting": "io_model: towel_dryer",
        "weather_condition": "io_model: towel_dryer",
        "weather_min_temperature": "io_model: towel_dryer",
        "weather_max_temperature": "io_model: towel_dryer",
        "humidity": "io_model: towel_dryer",
        "room_temperature": "io_model: towel_dryer",
        "light_level": "io_model: towel_dryer",
        # A radiator, a heater with a light and a pilot-wire interface are told to drop the key; the others what to
        # declare.
        "heating_level": "heating_level",
    }
    for key, kinds in accepted.items():
        for kind in kinds:
            cfg = {**kind, key: {}}
            assert climate_reading_keys(cfg) is cfg, (key, kind)
    for key, kinds in refused.items():
        for kind in kinds:
            cfg = {**kind, key: {}}
            try:
                climate_reading_keys(cfg)
            except cv.Invalid as err:
                assert hint[key] in str(err) and str(err).startswith(key), (key, kind, str(err))
            else:
                raise AssertionError(f"accepted {key} on {kind}")


@case()
def a_key_two_readings_share_is_bound_to_the_reading_of_the_declared_kind():
    """`occupancy:` shows the radiator's presence register (OCCUPANCY) and the towel dryer's own sensor
    (ROOM_OCCUPANCY): the emitted code asks the hub to read the reading of the declared kind, and a water heater's
    `energy:` stays the one reading its two models' rows share."""
    import asyncio

    import esphome.codegen as cg
    from esphome.components.home_io_control import hub_validators as v
    from esphome.components.home_io_control import platform_common as pc

    heater = v.DEVICE_TYPE_OPTIONS["electrical_heater"]
    radiator = {"io_device_type": heater, "io_subtype": 1}
    dryer = {**radiator, "io_model": "towel_dryer"}
    with_light = {**radiator, "io_model": "heater_with_light"}
    guelma = {"io_device_type": v.DEVICE_TYPE_OPTIONS["domestic_hot_water"], "io_subtype": 0, "io_model": "electric_water_heater"}

    class Recorder:
        def __init__(self):
            self.readings = []

        def add_device_reading(self, reading):
            self.readings.append(str(reading).split("::")[-1])

    class Entity:
        def __init__(self, bound):
            self.bound = bound

        def set_reading(self, reading):
            self.bound.append(str(reading).split("::")[-1])

    async def emit(kind, key, platform):
        recorder, bound = Recorder(), []
        original_add, original_create = cg.add, pc.create_user_companion

        async def create_entity(*args, **kwargs):
            return Entity(bound)

        cg.add = lambda expression: None
        pc.create_user_companion = create_entity
        try:
            await pc.reading_keys_to_code(recorder, None, {**kind, key: {}}, platform)
        finally:
            cg.add, pc.create_user_companion = original_add, original_create
        return recorder.readings, bound

    for kind, reading in ((radiator, "OCCUPANCY"), (with_light, "OCCUPANCY"), (dryer, "ROOM_OCCUPANCY")):
        assert asyncio.run(emit(kind, "occupancy", pc.CLIMATE_PLATFORM)) == ([reading], [reading]), kind
    assert asyncio.run(emit({}, "occupancy", pc.CLIMATE_PLATFORM)) == (["OCCUPANCY"], ["OCCUPANCY"]), "no declared kind"
    assert asyncio.run(emit(dryer, "occupancy_detection", pc.CLIMATE_PLATFORM)) == (
        ["OCCUPANCY_DETECTION"],
        ["OCCUPANCY_DETECTION"],
    ), "a key of one reading is unaffected"
    # A water heater's energy is one reading in C++, a row of its own per model in the mirror.
    assert asyncio.run(emit(guelma, "energy", pc.WATER_HEATER_PLATFORM))[1] == ["HOT_WATER_ENERGY"]


@case()
def a_writable_reading_gets_a_number_beside_its_sensor_and_both_ask_the_hub_for_the_register():
    """`boost_duration_setting:` and `drying_duration_setting:` build the number that writes the reading, bound to
    the reading the sensor key shows; the hub is asked to poll its register, and an entity declared next to the
    sensor shows the same reading."""
    import asyncio

    import esphome.codegen as cg
    from esphome.components.home_io_control import hub_validators as v
    from esphome.components.home_io_control import platform_common as pc

    dryer = {
        "io_device_type": v.DEVICE_TYPE_OPTIONS["electrical_heater"],
        "io_subtype": 1,
        "io_model": "towel_dryer",
    }

    class Recorder:
        def __init__(self):
            self.readings = []

        def add_device_reading(self, reading):
            self.readings.append(str(reading).split("::")[-1])

    class Entity:
        def __init__(self, bound):
            self.bound = bound

        def set_reading(self, reading):
            self.bound.append(str(reading).split("::")[-1])

    async def emit(config):
        recorder, bound, creators = Recorder(), [], []
        original_add, original_create = cg.add, pc.create_user_companion

        async def create_entity(*args, new_entity, **kwargs):
            creators.append(new_entity)
            return Entity(bound)

        cg.add = lambda expression: None
        pc.create_user_companion = create_entity
        try:
            await pc.reading_keys_to_code(recorder, None, config, pc.CLIMATE_PLATFORM)
        finally:
            cg.add, pc.create_user_companion = original_add, original_create
        return recorder.readings, bound, creators

    for key, reading, low, high in (
        ("boost_duration_setting", "BOOST_DURATION", 1, 60),
        ("drying_duration_setting", "DRYING_DURATION", 1, 120),
    ):
        readings, bound, creators = asyncio.run(emit({**dryer, key: {}}))
        assert (readings, bound) == ([reading], [reading]), key
        # The number is made with the range of the mirror, in whole units.
        assert [c.keywords for c in creators] == [{"min_value": low, "max_value": high, "step": 1}], key
    readings, bound, _ = asyncio.run(emit({**dryer, "boost_duration": {}, "boost_duration_setting": {}}))
    assert bound == ["BOOST_DURATION", "BOOST_DURATION"], "the sensor and the number show one reading"
    assert asyncio.run(emit(dryer))[:2] == ([], []), "no key, no entity"


@case()
def the_weather_display_gets_two_numbers_and_a_select_that_each_ask_the_hub_for_their_own_register():
    """`weather_min_temperature:` and `weather_max_temperature:` build a number over the whole degrees of a signed byte,
    `weather_condition:` a select over the icon names of the mirror, each bound to its own reading with the hub asked
    to poll its register; none needs a sensor key beside it, and a key alone writes only its own register."""
    import asyncio

    import esphome.codegen as cg
    from esphome.components.home_io_control import hub_validators as v
    from esphome.components.home_io_control import platform_common as pc

    dryer = {
        "io_device_type": v.DEVICE_TYPE_OPTIONS["electrical_heater"],
        "io_subtype": 1,
        "io_model": "towel_dryer",
    }

    class Recorder:
        def __init__(self):
            self.readings = []

        def add_device_reading(self, reading):
            self.readings.append(str(reading).split("::")[-1])

    class Entity:
        def __init__(self, bound):
            self.bound = bound

        def set_reading(self, reading):
            self.bound.append(str(reading).split("::")[-1])

    async def emit(config):
        recorder, bound, creators = Recorder(), [], []
        original_add, original_create = cg.add, pc.create_user_companion

        async def create_entity(*args, new_entity, **kwargs):
            creators.append(new_entity)
            return Entity(bound)

        cg.add = lambda expression: None
        pc.create_user_companion = create_entity
        try:
            await pc.reading_keys_to_code(recorder, None, config, pc.CLIMATE_PLATFORM)
        finally:
            cg.add, pc.create_user_companion = original_add, original_create
        return recorder.readings, bound, creators

    for key, reading in (
        ("weather_min_temperature", "WEATHER_MIN_TEMPERATURE"),
        ("weather_max_temperature", "WEATHER_MAX_TEMPERATURE"),
    ):
        readings, bound, creators = asyncio.run(emit({**dryer, key: {}}))
        assert (readings, bound) == ([reading], [reading]), key
        assert [c.keywords for c in creators] == [{"min_value": -128, "max_value": 127, "step": 1}], key
    readings, bound, creators = asyncio.run(emit({**dryer, "weather_condition": {}}))
    assert (readings, bound) == (["WEATHER_CONDITION"], ["WEATHER_CONDITION"])
    from esphome.components import select

    assert [(c.func, c.keywords) for c in creators] == [
        (
            select.new_select,
            {
                "options": [
                    "none",
                    "sun",
                    "sun_cloud",
                    "cloud",
                    "sun_cloud_snow",
                    "sun_cloud_lightning",
                    "cloud_rain",
                    "sun_cloud_rain",
                    "cloud_storm",
                    "cloud_snow",
                    "frost",
                ]
            },
        )
    ], "the select offers the mirror's icon names in the order of their codes"
    readings, bound, _ = asyncio.run(
        emit(
            {
                **dryer,
                "weather_condition": {},
                "weather_min_temperature": {},
                "weather_max_temperature": {},
            }
        )
    )
    assert sorted(readings) == sorted(bound) == [
        "WEATHER_CONDITION",
        "WEATHER_MAX_TEMPERATURE",
        "WEATHER_MIN_TEMPERATURE",
    ], "each entity is bound to its own register"
    assert asyncio.run(emit({**dryer, "weather_condition": {}}))[0] == ["WEATHER_CONDITION"], "a key writes only its own"


@case("platform_common.validate_optional_keys")
def the_water_heaters_reading_keys_need_a_water_heater_and_are_not_a_heaters():
    """`energy:`, `heat_pump_running:` and `electric_backup_running:` pass on a domestic hot water heater and are
    refused on any other kind, with the kind to declare; the heater's `energy:` is a key of the climate platform only,
    so a water heater's entry is judged by the water heater's row, and the generic reading entities show them."""
    import esphome.config_validation as cv
    from esphome.components.home_io_control import hub_validators as v
    from esphome.components.home_io_control import platform_common as pc
    from esphome.components.home_io_control import water_heater as wh

    water_heater = {"io_device_type": v.DEVICE_TYPE_OPTIONS["domestic_hot_water"]}
    shutter = {"io_device_type": v.DEVICE_TYPE_OPTIONS["roller_shutter"]}
    for key in ("energy", "heat_pump_running", "electric_backup_running"):
        cfg = {**water_heater, key: {}}
        assert pc.validate_optional_keys(cfg, platform=pc.WATER_HEATER_PLATFORM) is cfg, key
        try:
            pc.validate_optional_keys({**shutter, key: {}}, platform=pc.WATER_HEATER_PLATFORM)
        except cv.Invalid as err:
            # Each key names the kinds that carry its reading's capability: any domestic hot water heater for
            # `energy:`, those with the Calypso's registers for `heat_pump_running:`.
            assert str(err).startswith(f"{key} needs io_device_type: domestic_hot_water, io_subtype: 0 and "), str(err)
        else:
            raise AssertionError(f"accepted {key} on a roller shutter")
    # The climate platform does not take the water heater's keys, and the water heater platform not the heater's.
    heater_only = {**water_heater, "occupancy": {}}
    assert pc.validate_optional_keys(heater_only, platform=pc.WATER_HEATER_PLATFORM) is heater_only
    assert pc.validate_optional_keys({**water_heater, "heat_pump_running": {}}, platform=pc.CLIMATE_PLATFORM)
    # The schema builds the generic reading entities from the mirror.
    entries = {str(key): validator for key, validator in wh.CONFIG_SCHEMA.validators[1].schema.items()}
    for key, entity_class in (
        ("energy", "IOHomeDeviceReadingSensor"),
        ("heat_pump_running", "IOHomeDeviceReadingBinarySensor"),
        ("electric_backup_running", "IOHomeDeviceReadingBinarySensor"),
        ("heating_source", "IOHomeDhwHeatingSourceSensor"),
        ("absence_start", "IOHomeDhwAbsenceDateSensor"),
        ("absence_end", "IOHomeDhwAbsenceDateSensor"),
        ("clock_difference", "IOHomeDhwClockDifferenceSensor"),
        ("heating_slots", "IOHomeHeatingSlotsText"),
        ("boost", "IOHomeDhwBoostSwitch"),
    ):
        checked = entries[key]({"name": f"Class of {key}"})
        assert str(checked["id"].type).split("::")[-1] == entity_class, (key, checked["id"].type)


@case()
def an_electric_storage_water_heater_takes_its_own_keys_and_the_energy_but_not_the_heat_pumps():
    """`heating_power:`, `showers_available:` and `showers_target:` pass on `io_model: electric_water_heater` and are
    refused without it, with the model to declare; `energy:` passes on both models, and the heat pump's running
    sensors are refused on the electric model."""
    import esphome.config_validation as cv
    from esphome.components.home_io_control import hub_validators as v
    from esphome.components.home_io_control import platform_common as pc

    calypso = {"io_device_type": v.DEVICE_TYPE_OPTIONS["domestic_hot_water"]}
    guelma = {**calypso, "io_subtype": 0, "io_model": "electric_water_heater"}
    for key in ("heating_power", "showers_available", "showers_target", "energy"):
        cfg = {**guelma, key: {}}
        assert pc.validate_optional_keys(cfg, platform=pc.WATER_HEATER_PLATFORM) is cfg, key
    cfg = {**calypso, "energy": {}}
    assert pc.validate_optional_keys(cfg, platform=pc.WATER_HEATER_PLATFORM) is cfg
    for key in ("heating_power", "showers_available", "showers_target"):
        try:
            pc.validate_optional_keys({**calypso, key: {}}, platform=pc.WATER_HEATER_PLATFORM)
        except cv.Invalid as err:
            assert "io_model: electric_water_heater" in str(err), str(err)
        else:
            raise AssertionError(f"accepted {key} without the electric model")
    for key in ("heat_pump_running", "electric_backup_running"):
        try:
            pc.validate_optional_keys({**guelma, key: {}}, platform=pc.WATER_HEATER_PLATFORM)
        except cv.Invalid:
            pass
        else:
            raise AssertionError(f"accepted {key} on the electric model")


@case()
def the_calypso_models_take_their_own_probe_and_hours_keys_and_the_heat_pump_flag_follows_the_model():
    """`heat_pump_hours:`, `electric_backup_hours:` and `air_temperature:` pass on the normal Calypso entry and on
    `io_model: calypso_split`; `evaporator_temperature:` passes on the normal entry only and `top_temperature:` on the
    split only, each refused elsewhere with the kind to declare; the Explorer V4 and the electric storage heater take
    none of the five; `tank_size:` passes on every heat-pump heater and `anti_legionella:` on the electric storage
    heater too; `heating:` passes on every heater with the Calypso's register map and not on the electric
    storage heater; `heat_pump_running:` and `heating_source:` are refused on the split and still pass on the
    Calypso and the Explorer V4."""
    import esphome.config_validation as cv
    from esphome.components.home_io_control import hub_validators as v
    from esphome.components.home_io_control import platform_common as pc

    calypso = {"io_device_type": v.DEVICE_TYPE_OPTIONS["domestic_hot_water"], "io_subtype": 0}
    split = {**calypso, "io_model": "calypso_split"}
    explorer = {**calypso, "io_model": "explorer_v4"}
    electric = {**calypso, "io_model": "electric_water_heater"}
    accepted = {
        "water_temperature": (calypso, split, explorer, electric),
        "air_temperature": (calypso, split),
        "heat_pump_hours": (calypso, split),
        "electric_backup_hours": (calypso, split),
        "evaporator_temperature": (calypso,),
        "top_temperature": (split,),
        "tank_size": (calypso, split, explorer),
        "anti_legionella": (calypso, split, explorer, electric),
    }
    refused = {
        # the kinds to refuse, and the declaration the message names
        "water_temperature": ((), ""),  # accepted on every kind: nothing to refuse
        "air_temperature": ((explorer, electric), "io_model: calypso_split"),
        "heat_pump_hours": ((explorer, electric), "io_model: calypso_split"),
        "electric_backup_hours": ((explorer, electric), "io_model: calypso_split"),
        "evaporator_temperature": ((split, explorer, electric), "no io_model"),
        "top_temperature": ((calypso, explorer, electric), "io_model: calypso_split"),
        "tank_size": ((electric,), "io_model: explorer_v4"),
        "anti_legionella": ((), ""),  # accepted on every kind: nothing to refuse
    }
    assert set(accepted) == set(refused)
    for key, kinds in accepted.items():
        for kind in kinds:
            cfg = {**kind, key: {}}
            assert pc.validate_optional_keys(cfg, platform=pc.WATER_HEATER_PLATFORM) is cfg, (key, kind)
    for key, (kinds, declare) in refused.items():
        for kind in kinds:
            try:
                pc.validate_optional_keys({**kind, key: {}}, platform=pc.WATER_HEATER_PLATFORM)
            except cv.Invalid as err:
                assert declare in str(err) and str(err).startswith(key), (key, kind, str(err))
            else:
                raise AssertionError(f"accepted {key} on {kind}")
    for kind in (calypso, explorer, split):
        cfg = {**kind, "heating": {}}
        assert pc.validate_optional_keys(cfg, platform=pc.WATER_HEATER_PLATFORM) is cfg, kind
    cfg = {**split, "electric_backup_running": {}, "energy": {}}
    assert pc.validate_optional_keys(cfg, platform=pc.WATER_HEATER_PLATFORM) is cfg
    try:
        pc.validate_optional_keys({**electric, "heating": {}}, platform=pc.WATER_HEATER_PLATFORM)
    except cv.Invalid:
        pass
    else:
        raise AssertionError("accepted heating on the electric storage heater")
    for kind in (calypso, explorer):
        cfg = {**kind, "heat_pump_running": {}, "heating_source": {}}
        assert pc.validate_optional_keys(cfg, platform=pc.WATER_HEATER_PLATFORM) is cfg
        assert water_heater_keys(cfg) is cfg
    assert water_heater_keys(split) is split, "no heating_source key, nothing to refuse"


@case()
def a_water_heaters_optional_keys_ask_the_hub_to_read_their_registers():
    """The water heater platform asks the hub for the registers of `evaporator_temperature:` and `heat_pump_hours:`, as
    the climate platform does for its opt-in keys: the optional readings are read only where declared."""
    import asyncio

    import esphome.codegen as cg
    from esphome.components.home_io_control import hub_validators as v
    from esphome.components.home_io_control import platform_common as pc

    calypso = {"io_device_type": v.DEVICE_TYPE_OPTIONS["domestic_hot_water"], "io_subtype": 0}

    class Recorder:
        def __init__(self):
            self.readings = []

        def add_device_reading(self, reading):
            self.readings.append(str(reading).split("::")[-1])

    class Entity:
        def set_reading(self, reading):
            pass

    async def emit(key):
        recorder = Recorder()
        original_add, original_create = cg.add, pc.create_user_companion

        async def create_entity(*args, **kwargs):
            return Entity()

        cg.add = lambda expression: None
        pc.create_user_companion = create_entity
        try:
            await pc.reading_keys_to_code(recorder, None, {**calypso, key: {}}, pc.WATER_HEATER_PLATFORM)
        finally:
            cg.add, pc.create_user_companion = original_add, original_create
        return recorder.readings

    assert asyncio.run(emit("evaporator_temperature")) == ["HOT_WATER_EVAPORATOR_TEMPERATURE"]
    assert asyncio.run(emit("heat_pump_hours")) == ["HOT_WATER_HEAT_PUMP_HOURS"]


@case("platform_common.validate_optional_keys")
def the_card_probe_top_passes_only_on_a_kind_with_a_top_probe_and_main_on_every_water_heater():
    """`current_temperature_probe: main` passes on every water heater; `top` passes on the Calypso Split V2 and is
    refused on the normal Calypso entry, the Explorer V4 and the electric storage heater, with a message that names
    the kind to declare and says the others have the main probe only (ADR 0163)."""
    import esphome.config_validation as cv
    from esphome.components.home_io_control import hub_validators as v

    calypso = {"io_device_type": v.DEVICE_TYPE_OPTIONS["domestic_hot_water"], "io_subtype": 0}
    split = {**calypso, "io_model": "calypso_split"}
    explorer = {**calypso, "io_model": "explorer_v4"}
    electric = {**calypso, "io_model": "electric_water_heater"}
    key = "current_temperature_probe"
    for kind in (calypso, split, explorer, electric):
        cfg = {**kind, key: "main"}
        assert water_heater_keys(cfg) is cfg, kind
    cfg = {**split, key: "top"}
    assert water_heater_keys(cfg) is cfg
    for kind in (calypso, explorer, electric):
        try:
            water_heater_keys({**kind, key: "top"})
        except cv.Invalid as err:
            assert "io_model: calypso_split" in str(err) and "main probe only" in str(err), str(err)
            assert str(err).startswith("current_temperature_probe: top"), str(err)
        else:
            raise AssertionError(f"accepted a top probe on {kind}")


@case()
def the_card_probe_names_a_reading_of_the_mirror_and_the_schema_defaults_to_main():
    """Each probe name of `current_temperature_probe:` names a reading of the mirror that a water heater reads, the
    top probe's with the capability the kind needs; the schema offers `main` and `top`, `main` by default."""
    from esphome.components.home_io_control import hub_validators as v
    from esphome.components.home_io_control import water_heater as wh
    from esphome.components.home_io_control.optional_keys import optional_keys

    assert set(wh.CURRENT_TEMPERATURE_PROBES) == {"main", "top"}
    for name, reading in wh.CURRENT_TEMPERATURE_PROBES.items():
        assert v.DEVICE_READINGS[reading]["platform"] == "water_heater", name
    # The key's row asks for the capability of the reading the top probe shows; the main probe needs none.
    allow = optional_keys()[("water_heater", "current_temperature_probe")].allow
    assert allow.active_values == ("top",)
    assert allow.requires == (v.DEVICE_READINGS[wh.CURRENT_TEMPERATURE_PROBES["top"]]["feature"],)
    markers = {str(k): (k, validator) for k, validator in wh.CONFIG_SCHEMA.validators[1].schema.items()}
    marker, validator = markers["current_temperature_probe"]
    assert marker.default() == "main"
    assert validator("TOP") == "top" and validator("main") == "main"
    expect_invalid(validator, "bottom", "main")


@case()
def a_water_heater_with_the_top_probe_as_its_card_asks_the_hub_for_it_and_the_default_asks_for_nothing():
    """`current_temperature_probe: top` binds the entity's card to the top reading and asks the hub to read it, though
    no `top_temperature:` sensor is declared; the default emits nothing (ADR 0163)."""
    import esphome.codegen as cg
    from esphome.components.home_io_control import water_heater as wh

    emitted = []
    original_add = cg.add
    cg.add = lambda expression: emitted.append(str(expression))

    class Recorder:
        def __getattr__(self, name):
            return lambda *args: f"{name}({', '.join(str(a).split('::')[-1] for a in args)})"

    try:
        wh.current_temperature_probe_to_code(Recorder(), {wh.CONF_CURRENT_TEMPERATURE_PROBE: "main"})
        assert emitted == []
        wh.current_temperature_probe_to_code(Recorder(), {wh.CONF_CURRENT_TEMPERATURE_PROBE: "top"})
        assert emitted == [
            "set_current_temperature_reading(HOT_WATER_TOP_TEMPERATURE)",
            "add_device_reading(HOT_WATER_TOP_TEMPERATURE)",
        ]
    finally:
        cg.add = original_add


@case("platform_common.validate_optional_keys")
def a_water_heaters_heating_slots_pass_only_on_the_heat_pump_kinds_with_them():
    """`heating_slots:` passes on the Calypso, the Calypso Split and the Explorer V4 (HOT_WATER_HEATING_PROGRAM, ADR 0168)
    and is refused on the electric storage water heater and on a roller shutter, with the kinds to declare. An entry
    without the key passes everywhere. The text entity needs ESPHome's `text` component, which loads only when the key
    is used."""
    import esphome.config_validation as cv
    from esphome.components.home_io_control import hub_validators as v
    from esphome.components.home_io_control import water_heater as wh

    calypso = {"io_device_type": v.DEVICE_TYPE_OPTIONS["domestic_hot_water"], "io_subtype": 0}
    for kind in (calypso, {**calypso, "io_model": "calypso_split"}, {**calypso, "io_model": "explorer_v4"}):
        cfg = {**kind, "heating_slots": {}}
        assert water_heater_keys(cfg) is cfg, kind
    for kind in (
        {**calypso, "io_model": "electric_water_heater"},
        {"io_device_type": v.DEVICE_TYPE_OPTIONS["roller_shutter"]},
    ):
        try:
            water_heater_keys({**kind, "heating_slots": {}})
        except cv.Invalid as err:
            assert "heating_slots needs io_device_type: domestic_hot_water, io_subtype: 0 and either" in str(err), err
            assert "io_model: calypso_split" in str(err), err
        else:
            raise AssertionError(f"accepted heating_slots on {kind}")
        plain = dict(kind)
        assert water_heater_keys(plain) is plain
    assert wh.AUTO_LOAD({"heating_slots": {}}) == ["text"]
    assert wh.AUTO_LOAD(calypso) == []
    assert "text" in wh.AUTO_LOAD({}), "the tooling's probe for the largest set"


@case("platform_common.validate_optional_keys")
def a_water_heaters_clock_keys_pass_only_on_the_kinds_with_a_clock():
    """`sync_clock: true` passes on a water heater with a clock the hub may write: `io_model: electric_water_heater`
    (HOT_WATER_CLOCK, ADR 0162), and the Calypso, the Calypso Split and the Explorer V4 (HOT_WATER_READABLE_CLOCK, ADR
    0164). `clock_difference:` passes on the three whose clock can be read and is refused on the electric one. Both are
    refused on a kind without a clock, with the models to declare; `sync_clock: false` passes everywhere."""
    import esphome.config_validation as cv
    from esphome.components.home_io_control import hub_validators as v

    calypso = {"io_device_type": v.DEVICE_TYPE_OPTIONS["domestic_hot_water"], "io_subtype": 0}
    electric = {**calypso, "io_model": "electric_water_heater"}
    readable = (calypso, {**calypso, "io_model": "calypso_split"}, {**calypso, "io_model": "explorer_v4"})
    for kind in (electric, *readable):
        cfg = {**kind, "sync_clock": True}
        assert water_heater_keys(cfg) is cfg, kind
    for kind in readable:
        cfg = {**kind, "clock_difference": {}}
        assert water_heater_keys(cfg) is cfg, kind

    def refused(cfg, text):
        try:
            water_heater_keys(cfg)
        except cv.Invalid as err:
            assert text in str(err), err
        else:
            raise AssertionError(f"accepted {cfg}")

    refused({**electric, "clock_difference": {}}, "clock_difference needs io_device_type: domestic_hot_water, io_subtype: 0 and either no io_model, io_model: explorer_v4 or io_model: calypso_split")
    shutter = {"io_device_type": v.DEVICE_TYPE_OPTIONS["roller_shutter"]}
    refused({**shutter, "sync_clock": True}, "io_model: calypso_split or io_model: electric_water_heater")
    refused({**shutter, "clock_difference": {}}, "io_model: explorer_v4 or io_model: calypso_split")
    off = {**shutter, "sync_clock": False}
    assert water_heater_keys(off) is off


@case("platform_common.validate_optional_keys")
def the_absence_dates_pass_only_on_a_heater_with_the_away_flag():
    """`absence_start:` and `absence_end:` pass on `io_model: electric_water_heater`, whose away flag says when a dated
    absence is held (ADR 0161), and are refused on a Calypso, which has no such flag."""
    import esphome.config_validation as cv
    from esphome.components.home_io_control import hub_validators as v

    calypso = {"io_device_type": v.DEVICE_TYPE_OPTIONS["domestic_hot_water"], "io_subtype": 0}
    electric = {**calypso, "io_model": "electric_water_heater"}
    for key in ("absence_start", "absence_end"):
        cfg = {**electric, key: {}}
        assert water_heater_keys(cfg) is cfg
        try:
            water_heater_keys({**calypso, key: {}})
        except cv.Invalid as err:
            assert key in str(err.path) or key in str(err), err
        else:
            raise AssertionError(f"accepted {key} on a Calypso")
    assert water_heater_keys(calypso) is calypso, "no date key, nothing to refuse"


@case()
def every_reading_with_a_key_builds_its_entity_and_names_what_to_declare():
    """The reading mirror drives the climate keys: each reading with a key has an entity kind, a capability the
    features list knows and a hint to give where the capability is missing, and the schema offers exactly those keys;
    a reading without a key has no entity kind to build."""
    from esphome.components.home_io_control import hub_validators as v
    from esphome.components.home_io_control import platform_common as pc

    keyed = {name: entry for name, entry in v.DEVICE_READINGS.items() if entry["key"] is not None}
    assert {entry["key"] for entry in keyed.values()} == {
        "central_heating_mode",
        "occupancy_detection",
        "occupancy",
        "energy",
        "remaining_time",
        "boost_duration",
        "drying_duration",
        "humidity",
        "room_temperature",
        "light_level",
        "heating_level",
        "heat_pump_running",
        "electric_backup_running",
        "heating_energy",
        "hot_water_energy",
        "total_energy",
        "cooling_energy",
        "outdoor_temperature",
        "hot_water_comfort_target",
        "hot_water_eco_target",
        "heating_power",
        "showers_available",
        "showers_target",
        "temperature",
        "heating_target",
        "comfort_target",
        "eco_target",
        "hot_water_target",
        "gas_total_energy",
        "gas_heating_energy",
        "gas_hot_water_energy",
        "heating_period",
        "error_code",
        "hot_water",
        "hot_water_boost",
        "heating",
        "water_temperature",
        "top_temperature",
        "air_temperature",
        "evaporator_temperature",
        "heat_pump_hours",
        "electric_backup_hours",
        "override",
        "hot_water_volume",
        "fault_code",
        "second_temperature",
        "anti_legionella",
        "tank_size",
        "override_time_left",
    }
    # A key belongs to one platform: the heater's `energy:` and the water heater's are two rows of two platforms. Two
    # rows of one platform share a key as the rows of one reading for two models (a water heater's energy, read under
    # the Calypso's register map and the Guelma's) or as two readings of kinds apart (`occupancy:`, a radiator's
    # presence and a towel dryer's own sensor, or the hot-water targets of an Atlantic heat pump and boiler). They build
    # the same entity under the key, and no kind has the capabilities of two of them, so the declared kind binds the
    # key to one row (platform_common._reading_of_key()). A row may also offer the entity that writes the reading, under
    # its own "setting_key" (the boiler's number beside its sensor), so the setting fields are not compared.
    by_platform_key = {}
    for name, entry in keyed.items():
        by_platform_key.setdefault((entry["platform"], entry["key"]), []).append(entry)
    for platform_key, entries in by_platform_key.items():
        entity = [
            {k: e[k] for k in e if k not in ("feature", "registers", "reading") and not k.startswith("setting_")}
            for e in entries
        ]
        assert all(e == entity[0] for e in entity), platform_key
        assert len({e["feature"] for e in entries}) == len(entries), platform_key
        for kind, features in v.DEVICE_FEATURES.items():
            assert len(features & {e["feature"] for e in entries}) <= 1, (platform_key, kind)
    water_heater_features = set().union(*(f for f in v.DEVICE_FEATURES.values() if "WATER_HEATER" in f))
    water_heater_features -= set().union(*(f for f in v.DEVICE_FEATURES.values() if "WATER_HEATER" not in f))
    for name, entry in v.DEVICE_READINGS.items():
        assert entry["feature"] in v.FEATURES or entry["feature"] is None, name
        assert entry["platform"] in ("climate", "water_heater", "sensor", "cover"), name
        # The `sensor:` platform's readings are data objects, and the length of a boiler's override, which the hub keeps
        # and reads from nowhere (ADR 0173).
        kept_length = entry["source"] == "derived" and entry.get("setting_kept", False) and not entry["registers"]
        assert (entry["platform"] == "sensor") == (entry["source"] == "data_object" or kept_length), name
        # The water heater's capability, or one only water heater kinds carry (a member of a capability group built on
        # it, such as HOT_WATER_TARGET_20_62), so a model's own member needs no edit here.
        assert (entry["platform"] == "water_heater") == (entry["feature"] in water_heater_features), name
        # A cover's reading is declared by a key of the cover, not by a capability of its kind.
        assert (entry["platform"] == "cover") == ("opt_in_key" in entry), name
        if "opt_in_key" in entry:
            assert entry["feature"] is None and entry["key"] is None and "companion" in entry, name
        assert entry["source"] in (
            "register",
            "derived",
            "data_object",
            "status",
            "status_parameter",
            "event",
            "limitation",
            "status_battery",
        ), name
        # A data object, an event, a limitation and a status reply are read without a register of the poll, and
        # a cover's derived flag needs none.
        assert bool(entry["registers"]) == (
            entry["source"] in ("register", "derived") and entry["platform"] != "cover" and not kept_length
        ), name
        if entry["source"] == "data_object":
            assert entry["update_interval_ms"] >= v.MIN_DEVICE_READING_INTERVAL_MS, name
        if entry["key"] is not None:
            assert entry["entity"] in ("sensor", "binary_sensor", "switch", "text_sensor"), name
            assert entry["feature"] in v.FEATURES, name
            assert "companion" not in entry, f"{name} has a key and a companion"
        else:
            # A reading without a key builds an entity only as a companion (every device of the capability gets it).
            assert (entry["entity"] is not None) == ("companion" in entry), name
        if "companion" in entry:
            assert entry["entity"] in ("sensor", "binary_sensor", "switch", "text_sensor"), name
            assert entry["companion_id"] and (entry["feature"] in v.FEATURES or "opt_in_key" in entry), name
    # A reading that can be written may also name the key of the entity that writes it: a number, with the range it
    # offers, or a switch.
    settings = {name: entry for name, entry in v.DEVICE_READINGS.items() if "setting_key" in entry}
    assert {entry["setting_key"] for entry in settings.values()} == {
        "boost_duration_setting",
        "drying_duration_setting",
        "weather_condition",
        "weather_min_temperature",
        "weather_max_temperature",
        # An Atlantic boiler's settings (issue #281): its data objects are the `sensor:` platform's.
        "comfort_target_setting",
        "eco_target_setting",
        "heating_mode",
        "hot_water_comfort_target_setting",
        "hot_water_eco_target_setting",
        "hot_water_mode",
        "override_target",
        # A heat-pump water heater's (ADR 0168).
        "operating_range",
        "override_duration",
    }
    for name, entry in settings.items():
        assert entry["platform"] in ("climate", "sensor", "water_heater") and entry["feature"] in v.FEATURES, name
        # A setting of a data object is read on a schedule, and the entity that shows it is read at its interval.
        kept_length = entry["source"] == "derived" and entry.get("setting_kept", False)
        assert (entry["source"] == "data_object" or kept_length) == (entry["platform"] == "sensor"), name
        assert entry["setting_entity"] in ("number", "select", "switch"), name
        if entry["key"] is None:
            # A reading only its own entity shows: no sensor key beside it, and nothing else builds for it.
            assert entry["entity"] is None and "companion" not in entry, name
        else:
            assert entry["setting_key"] != entry["key"], name
        if entry["setting_entity"] == "number":
            assert entry["entity"] in ("sensor", None), f"{name}: the number is beside a sensor, or alone"
            assert entry["setting_min"] < entry["setting_max"], name
            assert entry["unit"] and entry["device_class"], name
        elif entry["setting_entity"] == "select":
            options = entry["setting_options"]
            assert len(options) == len(set(options)) > 1 and all(isinstance(o, str) and o for o in options), name
            assert "setting_min" not in entry and "setting_max" not in entry, f"{name}: a select has no range"
        else:
            assert "setting_min" not in entry and "setting_max" not in entry, f"{name}: a switch has no range"
            assert "setting_options" not in entry, f"{name}: a switch has no options"
    for platform in ("climate", "water_heater", "cover", "sensor"):
        schema_keys = {str(key) for key in pc.reading_keys_schema(platform)}
        assert schema_keys == {entry["key"] for entry in keyed.values() if entry["platform"] == platform} | {
            entry["setting_key"] for entry in settings.values() if entry["platform"] == platform
        }, platform
    assert {str(key) for key in pc.reading_keys_schema(pc.WATER_HEATER_PLATFORM)} == {
        "energy",
        "heating",
        "heat_pump_running",
        "electric_backup_running",
        "water_temperature",
        "top_temperature",
        "air_temperature",
        "evaporator_temperature",
        "heat_pump_hours",
        "electric_backup_hours",
        "heating_power",
        "showers_available",
        "showers_target",
        "hot_water_volume",
        "fault_code",
        "second_temperature",
        "anti_legionella",
        "tank_size",
        # The select that writes a heat-pump water heater's range (ADR 0168), a setting key with no sensor beside it.
        "operating_range",
    }
    # The data-object readings in production are the Atlantic heat pump's (issue #244) and the boiler's (issue #281).
    assert {str(key) for key in pc.reading_keys_schema(pc.SENSOR_PLATFORM)} == {
        "heating_energy",
        "hot_water_energy",
        "total_energy",
        "cooling_energy",
        "outdoor_temperature",
        "hot_water_comfort_target",
        "hot_water_eco_target",
        "temperature",
        "heating_target",
        "comfort_target",
        "eco_target",
        "hot_water_target",
        "gas_total_energy",
        "gas_heating_energy",
        "gas_hot_water_energy",
        "heating_period",
        "error_code",
        "hot_water",
        "hot_water_boost",
        "heating",
        "override",
        "override_time_left",
        # The entities that write the boiler's settings, beside the sensors that show them.
        "comfort_target_setting",
        "eco_target_setting",
        "heating_mode",
        "hot_water_comfort_target_setting",
        "hot_water_eco_target_setting",
        "hot_water_mode",
        "override_target",
        "override_duration",
    }
    # The companions are the window sensor and the detection switch, named and IDed from the mirror.
    companions = {
        name: entry
        for name, entry in v.DEVICE_READINGS.items()
        if "companion" in entry and entry["platform"] == "climate"
    }
    assert {name: (entry["companion"], entry["companion_id"]) for name, entry in companions.items()} == {
        "WINDOW_OPEN": ("Window", "window_sensor"),
        "OPEN_WINDOW_DETECTION": ("Open Window Detection", "window_detection_switch"),
    }
    assert companions["OPEN_WINDOW_DETECTION"]["disabled_by_default"] is True
    assert companions["WINDOW_OPEN"]["device_class"] == "window"
    try:
        pc._reading_entity_schema({"key": "x", "entity": None})
    except ValueError:
        pass
    else:
        raise AssertionError("a reading with a key and no entity kind must not build a schema")


@case()
def a_setting_key_never_equals_a_reading_key_of_its_platform():
    """The key of a number or select that writes a reading is never the key of a sensor of the same platform: the
    schema holds one entity schema per key, so a shared word would build both entities. The hot-water targets show
    that on both Atlantic kinds: the plain keys are the read-only sensors, the `_setting` keys the boiler's numbers."""
    from esphome.components.home_io_control import hub_validators as v
    from esphome.components.home_io_control import platform_common as pc

    for platform in {entry["platform"] for entry in v.DEVICE_READINGS.values()}:
        reading_keys = {entry["key"] for _, entry in pc._reading_keys(platform)}
        setting_keys = {entry["setting_key"] for _, entry in pc._reading_setting_keys(platform)}
        assert not reading_keys & setting_keys, (platform, reading_keys & setting_keys)
    # The plain key is the sensor of the declared kind's own reading, never a number.
    for preset in ("comfort", "eco"):
        for subtype, kind in ((1, "HEAT_PUMP"), (2, "BOILER")):
            config = {"io_device_type": v.DEVICE_TYPE_OPTIONS["heat_pump"], "io_subtype": subtype}
            reading, entry = pc._reading_of_key(config, pc.SENSOR_PLATFORM, f"hot_water_{preset}_target")
            assert reading == f"{kind}_HOT_WATER_{preset.upper()}_TARGET", (preset, subtype, reading)
            assert entry["entity"] == "sensor", (preset, subtype)
    boiler_numbers = {
        entry["setting_key"]: entry["setting_entity"]
        for entry in v.DEVICE_READINGS.values()
        if entry["feature"] == "BOILER_TEMPERATURES" and "setting_key" in entry
    }
    assert boiler_numbers["hot_water_comfort_target_setting"] == "number"
    assert boiler_numbers["hot_water_eco_target_setting"] == "number"
    assert "hot_water_comfort_target" not in boiler_numbers and "hot_water_eco_target" not in boiler_numbers


@case()
def the_sensor_platform_never_offers_a_heater_companion_or_status_reading():
    """`sensor:` offers the keys of data-object readings only, whatever the mirror holds: no heater register, derived or
    status reading (the heating level) is a key of it, and no companion (the window sensor, the detection switch) is.
    The data-object readings of the mirror (an Atlantic heat pump's and boiler's) and their setting keys are exactly what
    it offers."""
    from esphome.components.home_io_control import hub_validators as v
    from esphome.components.home_io_control import platform_common as pc
    from esphome.components.home_io_control import sensor as sensor_platform

    offered = {str(key) for key in pc.reading_keys_schema(pc.SENSOR_PLATFORM)}
    data_object_keys = {
        key
        for entry in v.DEVICE_READINGS.values()
        if entry["platform"] == "sensor"
        for key in (entry["key"], entry.get("setting_key"))
        if key is not None
    }
    # A key belongs to one platform, so a word may name a data object on `sensor:` and a register reading elsewhere
    # (`heating:`, a boiler's heating switch and whether a water heater heats); only the other keys are heater-only.
    heater_keys = {
        entry["key"]
        for entry in v.DEVICE_READINGS.values()
        if entry["key"] is not None and entry["source"] != "data_object"
    } - data_object_keys
    assert heater_keys, "the mirror has register, derived and status readings with keys"
    assert not offered & heater_keys, offered
    assert offered == data_object_keys, offered
    assert not pc._reading_companions(pc.SENSOR_PLATFORM)
    schema_keys = {str(key) for key in entry_schema(sensor_platform.CONFIG_SCHEMA.schema).schema}
    assert not schema_keys & heater_keys, schema_keys
    assert "heating_level" not in schema_keys


def with_data_object_reading(body):
    """Run `body(sensor_module)` with the energy reading mirrored as a data-object reading, the first kind the
    `sensor:` platform offers, on a heater kind whose capability the tests below exercise. The mirror is restored
    afterwards, and the platform schema is built after the change."""
    from esphome.components.home_io_control import hub_validators as v
    from esphome.components.home_io_control import sensor as sensor_platform

    original = v.DEVICE_READINGS["ENERGY_TOTAL"]
    v.DEVICE_READINGS["ENERGY_TOTAL"] = {
        "feature": "ENERGY_METER",
        "source": "data_object",
        "platform": "sensor",
        "registers": (),
        "key": "energy",
        "entity": "sensor",
        "unit": "kWh",
        "accuracy": 0,
        "device_class": "energy",
        "state_class": "total_increasing",
        "update_interval_ms": 3600000,
    }
    try:
        return body(sensor_platform)
    finally:
        v.DEVICE_READINGS["ENERGY_TOTAL"] = original


_SENSOR_ENTRIES = []


def sensor_entry(**extra):
    """The user-visible keys of a `sensor:` entry for a heater that counts its energy (a radiator). Every call gives
    the entry and its energy key a name of their own: ESPHome rejects a name used twice in one process."""
    _SENSOR_ENTRIES.append(None)
    number = len(_SENSOR_ENTRIES)
    if "energy" in extra:
        extra = {**extra, "energy": {"name": f"Energy {number}"}}
    return {
        "name": f"Counter {number}",
        "io_device_id": "ABC123",
        "io_device_type": "electrical_heater",
        "io_subtype": 1,
        **extra,
    }


@case("platform_common.validate_optional_keys")
def a_sensor_only_device_takes_the_numeric_readings_of_its_kind_from_the_mirror():
    """The `sensor:` platform declares a device with no other main entity: it offers the data-object readings'
    keys, takes an update_interval, hides its own entity and accepts a key only where the kind has the capability."""
    import esphome.config_validation as cv
    from esphome.const import CONF_INTERNAL

    def body(sensor_platform):
        schema = sensor_platform._config_schema()
        entry = {"energy": {"name": "Energy"}, "update_interval": "1h"}
        checked = schema(sensor_entry(**entry))
        assert checked[CONF_INTERNAL] is True, "the declaration entity shows nothing"
        assert checked["update_interval"].total_milliseconds == 3600000
        assert "energy" in checked
        # A device without the reading's capability is told what to declare.
        try:
            schema({**sensor_entry(**entry), "io_device_type": "roller_shutter", "io_subtype": 0})
        except cv.Invalid as err:
            assert "energy needs io_device_type: electrical_heater, io_subtype: 1 and either" in str(err), str(err)
        else:
            raise AssertionError("a roller shutter has no energy counter")
        # A kind that is declared nowhere offers no key at all.
        undeclared = {key: value for key, value in sensor_entry(**entry).items() if not key.startswith("io_s")}
        del undeclared["io_device_type"]
        try:
            schema(undeclared)
        except cv.Invalid:
            pass
        else:
            raise AssertionError("an undeclared kind must not take a reading key")
        # A reading that is a data object is not offered to a climate entry, which reads heater registers.
        from esphome.components.home_io_control import platform_common as pc

        assert "energy" not in {str(key) for key in pc.reading_keys_schema(pc.CLIMATE_PLATFORM)}

    with_data_object_reading(body)


@case()
def the_water_heater_offers_its_companion_keys_with_their_home_assistant_metadata():
    """The water heater's opt-in entities keep their keys, units, accuracy, device and state classes: `energy:` in
    kWh with three decimals for the energy dashboard, the two running binary sensors, and the heating-source text
    sensor and boost switch with no metadata of their own."""
    from esphome.components.home_io_control import water_heater as wh

    entries = {str(key): validator for key, validator in wh.CONFIG_SCHEMA.validators[1].schema.items()}
    expected = {
        "energy": {
            "unit_of_measurement": "kWh",
            "accuracy_decimals": 3,
            "device_class": "energy",
            "state_class": "total_increasing",
        },
        "heating": {"device_class": "running"},
        "heat_pump_running": {"device_class": "running"},
        "electric_backup_running": {"device_class": "running"},
        "water_temperature": {
            "unit_of_measurement": "°C",
            "accuracy_decimals": 1,
            "device_class": "temperature",
            "state_class": "measurement",
        },
        "top_temperature": {
            "unit_of_measurement": "°C",
            "accuracy_decimals": 1,
            "device_class": "temperature",
            "state_class": "measurement",
        },
        "air_temperature": {
            "unit_of_measurement": "°C",
            "accuracy_decimals": 1,
            "device_class": "temperature",
            "state_class": "measurement",
        },
        "evaporator_temperature": {
            "unit_of_measurement": "°C",
            "accuracy_decimals": 1,
            "device_class": "temperature",
            "state_class": "measurement",
        },
        "tank_size": {"unit_of_measurement": "L", "accuracy_decimals": 0, "entity_category": "diagnostic"},
        "anti_legionella": {"accuracy_decimals": 0, "entity_category": "diagnostic"},
        "heat_pump_hours": {
            "unit_of_measurement": "h",
            "accuracy_decimals": 0,
            "device_class": "duration",
            "state_class": "total_increasing",
        },
        "electric_backup_hours": {
            "unit_of_measurement": "h",
            "accuracy_decimals": 0,
            "device_class": "duration",
            "state_class": "total_increasing",
        },
        "heating_source": {},
        "absence_start": {},
        "absence_end": {},
        "clock_difference": {
            "unit_of_measurement": "s",
            "accuracy_decimals": 0,
            "device_class": "duration",
            "entity_category": "diagnostic",
        },
        "heating_slots": {},
        "boost": {"restore_mode": "DISABLED"},
    }
    for key, metadata in expected.items():
        assert key in entries, f"the water_heater platform lost its {key} key"
        checked = entries[key]({"name": f"Water heater {key}"})
        for field, value in metadata.items():
            assert checked.get(field) == value, (key, field, checked.get(field))
    for key in (
        "energy",
        "heat_pump_running",
        "electric_backup_running",
        "heating_source",
        "absence_start",
        "absence_end",
        "clock_difference",
        "heating_slots",
        "operating_range",
        "boost",
    ):
        assert key in {str(k) for k in entries}, key
    assert {"min_temperature", "max_temperature", "heating_level", "occupancy"}.isdisjoint(entries), (
        "no heater key belongs on a water heater"
    )


@case("hub_validators._validate_min_interval")
def a_data_object_reading_is_read_no_more_often_than_every_five_minutes():
    import esphome.config_validation as cv
    from esphome.components.home_io_control import hub_validators as v

    assert v.validate_device_reading_interval("5min").total_milliseconds == 300000
    expect_invalid(v.validate_device_reading_interval, "4min", "update_interval must be at least 300000ms")


@case()
def a_reading_key_asks_for_its_data_object_read_with_the_mirrors_default_interval():
    """The code the platform emits for a reading names the mirror's default interval; the entry's update_interval
    reaches the entity on its own, as ESPHome's set_update_interval()."""
    import asyncio

    import esphome.codegen as cg
    from esphome.components.home_io_control import platform_common as pc

    class Recorder:
        def __init__(self):
            self.calls = []

        def add_scheduled_reading(self, reading, interval_ms):
            self.calls.append(interval_ms)

    class Entity:
        def set_reading(self, reading):
            return None

    async def emit():
        recorder = Recorder()
        original_add, original_create = cg.add, pc.create_user_companion

        async def create_entity(*args, **kwargs):
            return Entity()

        cg.add = lambda expression: None
        pc.create_user_companion = create_entity
        try:
            await pc.reading_keys_to_code(recorder, None, {"energy": {}}, pc.SENSOR_PLATFORM)
        finally:
            cg.add, pc.create_user_companion = original_add, original_create
        return recorder.calls

    def body(_sensor_platform):
        assert asyncio.run(emit()) == [3600000], "the mirror's default"

    with_data_object_reading(body)


@case()
def a_setting_key_alone_schedules_the_read_its_write_waits_for():
    """The comfort and eco targets of an Atlantic unit are written only after they were read (ADR 0168), so an entry
    with the number alone, without the sensor, still has its zone's entry read; with both keys it is read once."""
    from unittest import mock

    import esphome.codegen as cg
    from esphome.components.home_io_control import hub_validators
    from esphome.components.home_io_control import platform_common as pc

    def scheduled(subtype, zone, *keys):
        calls = []
        var = mock.MagicMock()
        var.add_scheduled_reading = lambda reading, interval_ms: calls.append((str(reading), interval_ms))

        async def create_entity(*args, **kwargs):
            return mock.MagicMock()

        kind = {"io_device_type": hub_validators.DEVICE_TYPE_OPTIONS["heat_pump"], "io_subtype": subtype}
        config = {**kind, **{key: {} for key in keys}}
        with mock.patch.object(cg, "add", lambda *_: None), mock.patch.object(
            pc, "create_user_companion", create_entity
        ):
            asyncio.run(pc.reading_keys_to_code(var, None, config, pc.SENSOR_PLATFORM, zone=zone))
        return calls

    for preset in ("comfort", "eco"):
        for subtype, zone in ((1, 1), (1, 2), (2, 1)):
            for keys in ((f"{preset}_target_setting",), (f"{preset}_target", f"{preset}_target_setting")):
                calls = scheduled(subtype, zone, *keys)
                assert len(calls) == 1, (subtype, zone, keys, calls)
                reading, interval_ms = calls[0]
                assert f"ATLANTIC_{preset.upper()}_TARGET" in reading, reading
                assert (", 2)" in reading) == (zone == 2), (zone, reading)
                assert interval_ms == 3600000, interval_ms


@case()
def cover_named_position_buttons_follow_the_declared_kind():
    """A cover gets one companion button per named position its declared kind has, with the entity
    ids and names Home Assistant already knows; a kind without the capability, a raw type with no row
    (including the ventilation point, which is not a cover) and a cover with no declared type get none."""
    from esphome.const import CONF_ID, CONF_NAME
    from esphome.core import ID
    from esphome.components.home_io_control import cover as c
    from esphome.components.home_io_control import hub_validators as v

    def config(device_type=None, subtype=None):
        cfg = {CONF_ID: ID("living", is_declaration=True), CONF_NAME: "Living"}
        if device_type is not None:
            cfg["io_device_type"] = device_type
        if subtype is not None:
            cfg["io_subtype"] = subtype
        return cfg

    def buttons(device_type=None, subtype=None):
        out = c._inject_companion_ids(config(device_type, subtype))
        return {key for key, (config_key, *_rest) in c.NAMED_POSITION_BUTTONS.items() if config_key in out}

    types = v.DEVICE_TYPE_OPTIONS
    assert buttons(types["roller_shutter"]) == {"FAVORITE"}
    assert buttons(types["window_opener"]) == {"FAVORITE", "VENT"}
    assert buttons(types["window_opener"], 58) == {"FAVORITE", "VENT"}, "named positions survive subtype 58"
    assert buttons(types["garage_opener"]) == {"PARTIAL"}, "a garage opener refuses the favourite (issue #163)"
    assert buttons(types["garage_opener"], 58) == {"PARTIAL"}, "5/58 inherits its family's partial position"
    assert buttons(types["gate_opener"]) == {"FAVORITE", "PEDESTRIAN"}
    assert buttons(types["gate_opener"], 58) == {"FAVORITE", "PEDESTRIAN"}, "7/58 inherits its family's buttons"
    assert buttons(types["swinging_shutter"], 58) == {"FAVORITE"}, "24/58 inherits its family's favourite"
    assert buttons(types["light"]) == set()
    assert buttons(types["unknown"]) == set()
    assert buttons() == set(), "a cover with no declared type gets none"
    assert buttons(0x14) == set(), "a raw ventilation point is not a cover and has no ventilation button"

    assert set(c.NAMED_POSITION_BUTTONS) == set(v.NAMED_POSITION_FEATURES)
    for key in c.NAMED_POSITION_BUTTONS:
        getattr(c.CoverCommand, key)  # every key names a CoverCommand value

    # Home Assistant entity ids and names depend on these.
    out = c._inject_companion_ids(config(types["window_opener"]))
    assert out[c.CONF_FAVORITE_BUTTON_ID].id == "living_favorite_button"
    assert out[c.CONF_VENT_BUTTON_ID].id == "living_vent_button"
    assert out[c.CONF_FAVORITE_BUTTON_ID].is_declaration
    assert c.NAMED_POSITION_BUTTONS["FAVORITE"][2] == "Favorite Position"
    assert c.NAMED_POSITION_BUTTONS["VENT"][2] == "Ventilation Position"

    # The experimental positions: pinned ids and names, disabled until the user enables them.
    out = c._inject_companion_ids(config(types["garage_opener"]))
    assert out[c.CONF_PARTIAL_BUTTON_ID].id == "living_partial_button"
    assert c.CONF_PEDESTRIAN_BUTTON_ID not in out and c.CONF_FAVORITE_BUTTON_ID not in out
    out = c._inject_companion_ids(config(types["gate_opener"]))
    assert out[c.CONF_PEDESTRIAN_BUTTON_ID].id == "living_pedestrian_button"
    assert c.CONF_PARTIAL_BUTTON_ID not in out
    assert c.NAMED_POSITION_BUTTONS["PARTIAL"][2] == "Partial Position"
    assert c.NAMED_POSITION_BUTTONS["PEDESTRIAN"][2] == "Pedestrian Position"
    for key in ("FAVORITE", "VENT"):
        assert c.NAMED_POSITION_BUTTONS[key][3] is False
    for key in ("PARTIAL", "PEDESTRIAN"):
        assert c.NAMED_POSITION_BUTTONS[key][3] is True, "experimental buttons start disabled"
    assert not buttons(types["roller_shutter"]) & {"PARTIAL", "PEDESTRIAN"}


@case()
def cover_travel_speed_declares_its_select_and_names_the_cpp_options():
    """`travel_speed:` adds the Travel Speed select and `silent:` the Silent Operation switch, never both;
    the select's options are the names travel_speed_name() publishes in C++, in enum order."""
    from esphome.const import CONF_ID, CONF_NAME
    from esphome.core import ID
    from esphome.components.home_io_control import cover as c

    def config(**extra):
        cfg = {CONF_ID: ID("living", is_declaration=True), CONF_NAME: "Living"}
        cfg.update(extra)
        return cfg

    out = c._inject_companion_ids(config(**{c.CONF_TRAVEL_SPEED: "default"}))
    # Home Assistant entity ids and names depend on these.
    assert out[c.CONF_TRAVEL_SPEED_SELECT_ID].id == "living_travel_speed_select"
    assert out[c.CONF_TRAVEL_SPEED_SELECT_ID].is_declaration
    assert c.CONF_SILENT_SWITCH_ID not in out
    assert c.travel_speed_select_name(out) == "Living Travel Speed"

    out = c._inject_companion_ids(config(**{c.CONF_SILENT: False}))
    assert out[c.CONF_SILENT_SWITCH_ID].id == "living_silent_switch"
    assert c.CONF_TRAVEL_SPEED_SELECT_ID not in out

    out = c._inject_companion_ids(config())
    assert c.CONF_TRAVEL_SPEED_SELECT_ID not in out and c.CONF_SILENT_SWITCH_ID not in out

    # tests/proto/proto_commands_test.cpp pins the same three names on the C++ side.
    assert list(c.TRAVEL_SPEEDS) == ["default", "silent", "fast"]
    assert [str(value) for value in c.TRAVEL_SPEEDS.values()] == [
        "home_io_control::TravelSpeed::MOTOR_DEFAULT",
        "home_io_control::TravelSpeed::SILENT",
        "home_io_control::TravelSpeed::FAST",
    ]


@case()
def cover_opt_in_companions_are_declared_only_with_their_key():
    """Each opt-in cover companion exists only when its key is set (`battery:` when true), under the id
    suffix Home Assistant entity ids are built from; the keys are the ones the reading mirror names."""
    from esphome.const import CONF_ID, CONF_NAME
    from esphome.core import ID
    from esphome.components.home_io_control import cover as c
    from esphome.components.home_io_control import hub_validators as v
    from esphome.components.home_io_control import platform_common as pc

    def declared(**extra):
        cfg = {CONF_ID: ID("living", is_declaration=True), CONF_NAME: "Living", **extra}
        return c._inject_companion_ids(cfg)

    # The mirror's opt-in keys are the cover's own keys.
    opt_in_keys = {entry["opt_in_key"] for entry in v.DEVICE_READINGS.values() if "opt_in_key" in entry}
    assert opt_in_keys == {
        opt_in_key("RAIN"),
        opt_in_key("SUN_LEVEL"),
        opt_in_key("BATTERY_LEVEL"),
        c.CONF_BATTERY,
    }
    opt_ins = {
        "_rain_sensor_id": ("living_rain_sensor", {opt_in_key("RAIN"): 1}),
        "_sun_level_sensor_id": ("living_sun_level_sensor", {opt_in_key("SUN_LEVEL"): 1}),
        "_battery_level_sensor_id": ("living_battery_level_sensor", {opt_in_key("BATTERY_LEVEL"): 1}),
        "_battery_low_sensor_id": ("living_battery_low_sensor", {c.CONF_BATTERY: True}),
        "_battery_sensor_id": ("living_battery_sensor", {c.CONF_BATTERY: True}),
    }
    # The id keys are the ones the mirror's companions are declared under.
    assert {pc._reading_companion_id_key(entry) for _, entry in pc._reading_opt_ins(pc.COVER_PLATFORM)} == set(opt_ins)
    bare = declared()
    for id_key, (expected_id, extra) in opt_ins.items():
        assert id_key not in bare
        out = declared(**extra)
        assert out[id_key].id == expected_id and out[id_key].is_declaration
    # `battery: false` is a key that is present but declares nothing.
    off = declared(**{c.CONF_BATTERY: False})
    assert "_battery_low_sensor_id" not in off and "_battery_sensor_id" not in off


@case()
def a_cover_schedules_the_readings_its_interval_keys_declare_and_asks_nothing_for_the_battery():
    """`reading_schedules_to_code()` gives the hub one scheduled reading per interval key of the cover, with the key's
    interval; `battery:` declares readings of the status reply, which are read by no schedule."""
    from unittest import mock

    import esphome.codegen as cg
    import esphome.config_validation as cv
    from esphome.components.home_io_control import platform_common as pc

    class Recorder:
        def __init__(self):
            self.calls = []

        def add_scheduled_reading(self, reading, interval_ms):
            self.calls.append((str(reading).split("::")[-1], interval_ms))

    def schedules(config):
        recorder = Recorder()
        with mock.patch.object(cg, "add", lambda *_: None):
            pc.reading_schedules_to_code(recorder, config, pc.COVER_PLATFORM)
        return recorder.calls

    minutes = cv.positive_time_period_milliseconds
    assert schedules({}) == []
    assert schedules({"battery": True}) == []
    assert schedules(
        {
            "rain_sensor_poll_interval": minutes("15min"),
            "sun_level_poll_interval": minutes("30min"),
            "battery_level_poll_interval": minutes("6h"),
            "battery": True,
        }
    ) == [("RAIN", 900000), ("SUN_LEVEL", 1800000), ("BATTERY_LEVEL", 21600000)]


@case()
def a_cover_with_automation_lock_lets_the_hub_read_the_motors_lock_and_one_without_does_not():
    """`automation_lock: true` emits `set_automation_lock_read(true)` on the cover next to the sensor it creates
    (ADR 0156); `false` and an absent key emit neither."""
    from unittest import mock

    import esphome.codegen as cg
    from esphome.components import cover as cover_platform
    from esphome.components.home_io_control import cover as c
    from esphome.components.home_io_control import platform_common as pc
    from esphome.const import CONF_ID, CONF_NAME
    from esphome.core import ID

    async def anything(*args, **kwargs):
        return mock.MagicMock()

    def generated(**extra):
        """The cover variable `to_code()` configured, and the entities it created."""
        var = mock.MagicMock()
        created = {}

        async def new_cover(*args, **kwargs):
            return var

        config = {
            CONF_ID: ID("living", is_declaration=True),
            CONF_NAME: "Living",
            pc.CONF_HOME_IO_CONTROL_ID: ID("hub"),
            pc.CONF_IO_DEVICE_ID: "ABC123",
            c.CONF_OPTIMISTIC_STATE: True,
            **extra,
        }
        config = c._inject_companion_ids(config)
        with capturing_generated_entities(created), mock.patch.object(cg, "get_variable", anything), mock.patch.object(
            cover_platform, "new_cover", new_cover
        ), mock.patch.object(c, "wire_device_binding", anything), mock.patch.object(c, "create_companion_sensors", anything):
            asyncio.run(c.to_code(config))
        return var, created

    var, created = generated(**{c.CONF_AUTOMATION_LOCK: True})
    var.set_automation_lock_read.assert_called_once_with(True)
    assert "living_automation_lock_sensor" in created
    for extra in ({}, {c.CONF_AUTOMATION_LOCK: False}):
        var, created = generated(**extra)
        var.set_automation_lock_read.assert_not_called()
        assert "living_automation_lock_sensor" not in created


@case()
def cover_opt_in_entities_are_created_with_their_names_ids_and_home_assistant_metadata():
    """The rain, sun level, battery level and battery entities of a cover keep their entity names, IDs, classes,
    units, categories and default visibility, whichever way the code builds them. The companions are captured where
    every one is created (platform_common.create_companion), with the cover's own wiring mocked."""
    from unittest import mock

    import esphome.codegen as cg
    import esphome.config_validation as cv
    from esphome.components import cover as cover_platform
    from esphome.components.home_io_control import cover as c
    from esphome.components.home_io_control import platform_common as pc
    from esphome.const import CONF_ID, CONF_NAME
    from esphome.core import ID

    created = {}

    async def anything(*args, **kwargs):
        return mock.MagicMock()

    config = {
        CONF_ID: ID("living", is_declaration=True),
        CONF_NAME: "Living",
        pc.CONF_HOME_IO_CONTROL_ID: ID("hub"),
        pc.CONF_IO_DEVICE_ID: "ABC123",
        c.CONF_OPTIMISTIC_STATE: True,
        opt_in_key("RAIN"): cv.positive_time_period_milliseconds("15min"),
        opt_in_key("SUN_LEVEL"): cv.positive_time_period_milliseconds("30min"),
        opt_in_key("BATTERY_LEVEL"): cv.positive_time_period_milliseconds("6h"),
        c.CONF_BATTERY: True,
    }
    config = c._inject_companion_ids(config)
    with capturing_generated_entities(created), mock.patch.object(cg, "get_variable", anything), mock.patch.object(
        cover_platform, "new_cover", anything
    ), mock.patch.object(c, "wire_device_binding", anything), mock.patch.object(c, "create_companion_sensors", anything):
        asyncio.run(c.to_code(config))

    fields = (
        "name",
        "device_class",
        "unit_of_measurement",
        "accuracy_decimals",
        "state_class",
        "entity_category",
        "icon",
        "disabled_by_default",
    )
    expected = {
        "living_rain_sensor": ("new_binary_sensor", {"name": "Living Rain sensor", "device_class": "moisture"}),
        "living_sun_level_sensor": (
            "new_sensor",
            {
                "name": "Living Sun level",
                "device_class": "illuminance",
                "unit_of_measurement": "lx",
                "accuracy_decimals": 0,
                "state_class": "measurement",
                "icon": "mdi:white-balance-sunny",
            },
        ),
        "living_battery_level_sensor": (
            "new_sensor",
            {
                "name": "Living Battery level",
                "device_class": "battery",
                "unit_of_measurement": "%",
                "accuracy_decimals": 0,
                "state_class": "measurement",
            },
        ),
        "living_battery_low_sensor": (
            "new_binary_sensor",
            {"name": "Living Battery Low", "device_class": "battery", "entity_category": "diagnostic"},
        ),
        "living_battery_sensor": (
            "new_text_sensor",
            {
                "name": "Living Battery",
                "entity_category": "diagnostic",
                "icon": "mdi:battery",
                "disabled_by_default": True,
            },
        ),
    }
    assert set(created) >= set(expected), sorted(created)
    for entity_id, (creator, metadata) in expected.items():
        creator_name, entity_config = created[entity_id]
        assert creator_name == creator, (entity_id, creator_name)
        got = {field: entity_config[field] for field in fields if field in entity_config}
        got.pop("disabled_by_default", None) if not got.get("disabled_by_default") else None
        assert got == metadata, (entity_id, got, metadata)


@case()
def nameless_entities_on_different_sub_devices_get_companions_with_the_same_names():
    """Two covers with `name: ""`, each on its own ESPHome sub-device (the grouping the docs advise), both get a
    "Favorite Position" button: ESPHome's duplicate-name check counts a name once per sub-device, so the companion is
    validated with its parent's `device_id:`. The same name twice on one device is still refused."""
    import esphome.config_validation as cv
    from esphome.components import button
    from esphome.components.home_io_control import platform_common as pc
    from esphome.const import CONF_DEVICE_ID, CONF_ID, CONF_NAME
    from esphome.core import CORE, ID
    from esphome.core.config import Device

    created = {}

    def nameless_cover(cover_id, device):
        return {
            CONF_ID: ID(cover_id, is_declaration=True),
            CONF_NAME: "",
            "io_device_id": "FEEB1E",
            CONF_DEVICE_ID: ID(device, is_declaration=False, type=Device),
            "_favorite_button_id": ID(f"{cover_id}_favorite_button", is_declaration=True),
        }

    def create(config):
        return pc.create_companion(
            config,
            None,
            schema=button.button_schema(button.Button),
            new_entity=button.new_button,
            id_key="_favorite_button_id",
            name=pc.companion_entity_name(config, "Favorite Position"),
        )

    saved_unique_ids = dict(CORE.unique_ids)
    CORE.unique_ids.clear()
    try:
        with capturing_generated_entities(created):
            asyncio.run(create(nameless_cover("living", "living_device")))
            asyncio.run(create(nameless_cover("office", "office_device")))
            bound = [config for _, config in created.values()]
            assert [c[CONF_DEVICE_ID].id for c in bound] == ["living_device", "office_device"], bound
            assert [c[CONF_NAME] for c in bound] == ["Favorite Position", "Favorite Position"], bound
            try:
                asyncio.run(create(nameless_cover("kitchen", "office_device")))
            except cv.Invalid as err:
                assert "Duplicate button entity" in str(err), err
            else:
                raise AssertionError("a second Favorite Position on one sub-device must still be refused")
    finally:
        CORE.unique_ids.clear()
        CORE.unique_ids.update(saved_unique_ids)


@case()
def cover_gets_its_kinds_default_device_class():
    """A declared kind gets its Home Assistant class unless the YAML sets one (even ""); a cover with
    no declared type, or a kind with no default, gets none. The table is checked against the cover
    kinds, ESPHome's classes and the table on the cover docs page."""
    import re
    from esphome.const import CONF_DEVICE_CLASS
    from esphome.components.cover import DEVICE_CLASSES
    from esphome.components.home_io_control import cover as c
    from esphome.components.home_io_control import hub_validators as v

    types = v.DEVICE_TYPE_OPTIONS

    def classed(device_type=None, **extra):
        cfg = dict(extra)
        if device_type is not None:
            cfg["io_device_type"] = device_type
        return c._default_device_class(cfg).get(CONF_DEVICE_CLASS)

    assert classed(types["garage_opener"]) == "garage"
    assert classed(types["garage_opener"], device_class="door") == "door", "an explicit class wins"
    assert classed(types["garage_opener"], device_class="") == "", "an explicit empty class is kept"
    assert classed() is None, "no declared type, no class"
    assert classed(types["bioclimatic_pergola"]) is None
    assert classed(0x14) is None, "a raw type with no name has no default"

    for kind, device_class in v.DEFAULT_COVER_DEVICE_CLASS.items():
        assert kind in types, kind
        assert "LEVELS" in v.DEVICE_FEATURES.get(kind, frozenset()), f"{kind} is not a cover kind"
        assert device_class in DEVICE_CLASSES, device_class

    # The docs table is the same mapping, one row per class with the kinds that share it.
    page = (REPO / "docs" / "configuration" / "cover.md").read_text(encoding="utf-8")
    section = page.split("## Home Assistant device class", 1)[1].split("\n## ", 1)[0]
    documented = {}
    for kinds, device_class in re.findall(r"^\|\s*(`[^|]+`)\s*\|\s*`([a-z]+)`\s*\|$", section, re.M):
        for kind in re.findall(r"`([a-z_]+)`", kinds):
            documented[kind] = device_class
    assert documented == v.DEFAULT_COVER_DEVICE_CLASS, "docs/configuration/cover.md device class table"


@case()
def oneway_cover_gets_its_kinds_default_device_class():
    """A one-way identity's cover gets the class of the identity's kind from the same table as a two-way cover;
    an explicit `device_class:` wins (even ""), and a kind with no default gets none."""
    from esphome.const import CONF_DEVICE_CLASS
    from esphome.components.home_io_control import hub_names as n
    from esphome.components.home_io_control import oneway_controllers as o
    from esphome.components.home_io_control import hub_validators as v

    def device_class(kind, **extra):
        identity = {n.CONF_IO_DEVICE_TYPE: v.DEVICE_TYPE_OPTIONS[kind], **extra}
        return o._cover_device_class(identity).get(CONF_DEVICE_CLASS)

    assert device_class("horizontal_awning") == v.DEFAULT_COVER_DEVICE_CLASS["horizontal_awning"]
    assert device_class("roller_shutter") == "shutter"
    assert device_class("roller_shutter", device_class="blind") == "blind", "an explicit class wins"
    assert device_class("roller_shutter", device_class="") == "", "an explicit empty class is kept"
    assert device_class("bioclimatic_pergola") is None, "a kind with no default gets none"
    for kind, expected in v.DEFAULT_COVER_DEVICE_CLASS.items():
        assert device_class(kind) == expected, kind


@case()
def every_key_holding_a_secret_is_masked_in_the_config_dump():
    """Every system_key the component accepts (hub, device-bound entity, 1W controller) is marked
    cv.sensitive, so `esphome config` and the dashboard mask it. ESPHome's substring fallback that
    hid unmarked `*_key` fields goes away in 2026.12.0; an unmarked key would then print in clear."""
    import esphome.config_validation as cv
    from esphome.yaml_util import SensitiveStr

    from esphome.components.home_io_control import hub_names as n
    from esphome.components.home_io_control import oneway_controllers as o
    from esphome.components.home_io_control import platform_common as p

    def validator_for(schema, key):
        return next(v for k, v in schema.items() if str(k) == key)

    key = "0123456789ABCDEF0123456789ABCDEF"
    for label, schema in (
        ("device-bound entity", p.platform_schema_extension()),
        ("1W controller", o.ONEWAY_CONTROLLER_SCHEMA.schema),
    ):
        validator = validator_for(schema, n.CONF_SYSTEM_KEY)
        assert isinstance(validator, cv.SensitiveValidator), f"{label}: system_key is not cv.sensitive"
        assert isinstance(validator(key), SensitiveStr), label

    # The hub schema is a cv.All() chain: the ESPHome version check, then the schema that holds the keys.
    import esphome.components.home_io_control as hub
    hub_schema = hub.CONFIG_SCHEMA.validators[1].schema
    assert isinstance(validator_for(hub_schema, n.CONF_SYSTEM_KEY), cv.SensitiveValidator), "hub"


@case("platform_common.validate_optional_keys")
def keys_a_kind_cannot_use_are_rejected_when_the_config_is_built():
    """`silent:` and `travel_speed:` need a kind that takes a travel-speed parameter; `dimmable: true`
    needs a light that is not on/off only. A config that declares no kind, or a kind with the feature,
    passes."""
    import esphome.config_validation as cv
    from esphome.components.home_io_control import cover as c
    from esphome.components.home_io_control import hub_validators as v
    from esphome.components.home_io_control import light as l

    t = v.DEVICE_TYPE_OPTIONS

    def silent(device_type=None, subtype=None, key=c.CONF_SILENT, value=True):
        cfg = {key: value}
        if device_type is not None:
            cfg["io_device_type"] = t[device_type]
        if subtype is not None:
            cfg["io_subtype"] = subtype
        return cfg

    def speed(device_type=None, subtype=None):
        return silent(device_type, subtype, key=c.CONF_TRAVEL_SPEED, value="default")

    assert cover_keys(silent()) == silent(), "no declared kind: nothing says what the device takes"
    assert cover_keys(speed()) == speed()
    cover_keys(silent("roller_shutter"))
    cover_keys(silent("exterior_venetian_blind"))
    cover_keys(speed("window_opener"))
    cover_keys({"io_device_type": t["garage_opener"]})  # neither key declared
    kinds = (
        ("interior_venetian_blind", None),
        ("dual_roller_shutter", None),
        ("garage_opener", None),
        ("garage_opener", 58),
        ("gate_opener", 58),
        ("swinging_shutter", 58),
    )
    for kind in kinds:
        try:
            cover_keys(silent(*kind))
            raise AssertionError(f"silent was accepted on {kind}")
        except cv.Invalid as err:
            assert "remove silent:" in str(err) and "travel-speed" in str(err), str(err)
        try:
            cover_keys(speed(*kind))
            raise AssertionError(f"travel_speed was accepted on {kind}")
        except cv.Invalid as err:
            assert "remove travel_speed:" in str(err) and "travel-speed" in str(err), str(err)

    def dimmable(device_type, subtype=None, value=True):
        cfg = {l.CONF_DIMMABLE: value, "io_device_type": t[device_type]}
        if subtype is not None:
            cfg["io_subtype"] = subtype
        return cfg

    light_keys(dimmable("light"))  # 6/0: `dimmable:` decides, the Izymo dims
    light_keys(dimmable("light", 1))
    light_keys(dimmable("light", 58, value=False))
    try:
        light_keys(dimmable("light", 58))
        raise AssertionError("dimmable was accepted on an on/off-only light")
    except cv.Invalid as err:
        assert "remove dimmable:" in str(err) and "on/off only" in str(err), str(err)


@case()
def device_features_fall_back_like_the_cpp_lookup():
    """The Python mirror answers the exact row, else the main-parameter-only variant at subtype 58,
    else the type's row; a node type YAML has no name for has no row."""
    from esphome.components.home_io_control import hub_validators as v

    t = v.DEVICE_TYPE_OPTIONS
    roller = v.device_features(t["roller_shutter"])
    assert v.device_features(t["roller_shutter"], 9) == roller, "an unnamed subtype takes the type row"
    assert v.device_features(t["roller_shutter"], 58) == {"MAIN_PARAMETER_ONLY", "FAVORITE"}
    assert "TILT" not in v.device_features(t["interior_venetian_blind"], 58)
    assert "ONEWAY_TILT" in v.device_features(t["exterior_venetian_blind"])
    assert "ONEWAY_TILT" not in v.device_features(t["exterior_venetian_blind"], 58), "sent in a functional parameter"
    # VELUX KLF 200 API specification, Appendix 2: types 1 and 13 take the short position frame, type 10 has no slat.
    assert "TILT" in v.device_features(t["interior_venetian_blind"])
    for short_frame in ("interior_venetian_blind", "dual_roller_shutter"):
        assert "EXTENDED_POSITION_FRAME" not in v.device_features(t[short_frame]), short_frame
    assert "TILT" not in v.device_features(t["vertical_interior_blind"])
    assert "VENT" in v.device_features(t["window_opener"], 58)
    # Lights, switches and locks have no speed to choose, so they never take the speed block.
    for binary_kind in ("light", "on_off_switch", "lock"):
        assert v.device_features(t[binary_kind]) == frozenset(), binary_kind
        assert "EXTENDED_POSITION_FRAME" not in v.device_features(t[binary_kind], 1), binary_kind
    assert v.device_features(t["light"], 1) == {"LEVELS"}
    assert v.device_features(t["electrical_heater"], 1) == {"WINDOW_COMPANIONS", "OCCUPANCY", "ENERGY_METER", "HEATER_CLOCK"}
    assert v.device_features(t["electrical_heater"], 0) == {"REPORTS_HEATING_LEVEL"}
    assert v.device_features(0x14) == frozenset(), "a raw type with no name has no capabilities"
    assert v.device_features(0x14, 58) == {"MAIN_PARAMETER_ONLY"}


@case()
def the_mirror_names_only_real_capabilities_and_a_misspelt_name_is_refused():
    """Every capability the mirror lists is in FEATURES, the helpers refuse a name that is not, and the
    experimental status is never a capability."""
    from esphome.components.home_io_control import hub_validators as v
    from esphome.components.home_io_control import platform_common as p

    assert len(set(v.FEATURES)) == len(v.FEATURES)
    assert "EXPERIMENTAL" not in v.FEATURES
    for key, names in v.DEVICE_FEATURES.items():
        assert names <= set(v.FEATURES), f"{key} names {sorted(names - set(v.FEATURES))}"
    assert set(v.NAMED_POSITION_FEATURES.values()) <= set(v.FEATURES)
    for bad in (lambda: p.has_feature("LEVLES"), lambda: v.check_feature_name("experimental")):
        try:
            bad()
            raise AssertionError("a misspelt capability name was accepted")
        except ValueError:
            pass
    assert p.declared_has_feature({"io_device_type": v.DEVICE_TYPE_OPTIONS["roller_shutter"]}, "LEVELS")
    assert not p.declared_has_feature({}, "LEVELS"), "no declared kind has no capability"


@case()
def a_model_row_is_offered_only_by_its_kind_and_replaces_its_word():
    """A model (io_model:) is a row below one (io_device_type, io_subtype): the mirror lists it there
    only, its word replaces the kind's, a model the kind does not offer falls back to the kind, and
    the codegen reads the value from the entry."""
    from esphome.components.home_io_control import hub_validators as v
    from esphome.components.home_io_control import platform_common as p

    t = v.DEVICE_TYPE_OPTIONS
    towel = v.DEVICE_MODEL_OPTIONS["towel_dryer"]
    assert towel == 1
    assert v.device_models(t["electrical_heater"], 1) == ["heater_with_light", "towel_dryer"]
    assert v.device_models(t["electrical_heater"], 0) == ["pilot_wire_interface"]
    assert v.device_models(t["domestic_hot_water"], 0) == ["calypso_split", "electric_water_heater", "explorer_v4"]
    electric = v.DEVICE_MODEL_OPTIONS["electric_water_heater"]
    assert v.device_features(t["domestic_hot_water"], 0, electric) == {
        "WATER_HEATER", "HOT_WATER_TARGET_SHOWER_STEPS", "HOT_WATER_BOOST_FLAG", "HOT_WATER_AWAY_FLAG",
        "HOT_WATER_REGISTERS_GUELMA", "HOT_WATER_CLOCK"}
    explorer = v.DEVICE_MODEL_OPTIONS["explorer_v4"]
    assert v.device_features(t["domestic_hot_water"], 0, explorer) == {
        "WATER_HEATER", "HOT_WATER_TARGET_20_70", "HOT_WATER_BOOST_FP16_INVERTED", "HOT_WATER_AWAY_MAIN_PARAMETER",
        "HOT_WATER_REGISTERS_CALYPSO", "HOT_WATER_REPORTS_HEAT_PUMP", "HOT_WATER_OPERATING_MODE_WORD",
        "HOT_WATER_READABLE_CLOCK", "HOT_WATER_HEATING_PROGRAM"}
    split = v.DEVICE_MODEL_OPTIONS["calypso_split"]
    assert v.device_features(t["domestic_hot_water"], 0, split) == {
        "WATER_HEATER", "HOT_WATER_TARGET_STATUS_STEPS", "HOT_WATER_BOOST_FP16", "HOT_WATER_AWAY_FP16",
        "HOT_WATER_REGISTERS_CALYPSO", "HOT_WATER_HOURS_AND_AIR", "HOT_WATER_TOP_PROBE", "HOT_WATER_OPERATING_MODE_WORD",
        "HOT_WATER_READABLE_CLOCK", "HOT_WATER_HEATING_PROGRAM", "HOT_WATER_HEAT_PUMP_FIRST_BYTE",
        "HOT_WATER_FIRST_SLOT_TO_12_HOURS"}
    assert v.device_models(t["roller_shutter"]) == []
    assert v.device_models(0x14, 1) == [], "a raw type with no name has no models"
    assert "WINDOW_COMPANIONS" not in v.device_features(t["electrical_heater"], 1, towel)
    assert v.device_features(t["electrical_heater"], 1) == {"WINDOW_COMPANIONS", "OCCUPANCY", "ENERGY_METER", "HEATER_CLOCK"}, "no model: the radiator"
    assert v.device_features(t["roller_shutter"], 0, towel) == v.device_features(t["roller_shutter"])
    assert not v.kind_is_experimental(t["electrical_heater"], 1)
    assert p.config_model({"io_model": "towel_dryer"}) == towel
    assert p.config_model({}) == 0
    assert v.validate_device_model_name(" Towel_Dryer ") == "towel_dryer"
    entry = {"io_device_type": t["electrical_heater"], "io_subtype": 1, "io_model": "towel_dryer"}
    assert p.validate_device_model(entry) is entry, "a post-validator returns its config"
    assert p._kind_label(t["electrical_heater"], 1, "towel_dryer") == (
        "electrical_heater (io_subtype 1, io_model towel_dryer)"
    )


@case()
def experimental_kinds_are_marked_in_the_mirror_and_warned_about_once_at_config_time():
    """An experimental kind (no capture or report confirms it on a real device) is in
    EXPERIMENTAL_KINDS, apart from the capabilities; declaring one logs one warning that names the kind
    and the reporting page, and a confirmed kind, a declared kind of a confirmed type and a config with
    no kind log nothing."""
    from esphome.components.home_io_control import hub_validators as v
    from esphome.components.home_io_control import platform_common as p

    t = v.DEVICE_TYPE_OPTIONS
    assert isinstance(v.EXPERIMENTAL_KINDS, frozenset)
    assert v.kind_is_experimental(t["swinging_shutter"], 58)
    assert not v.kind_is_experimental(t["gate_opener"], 58), "7/58 is reported working by issue #244"
    assert v.kind_is_experimental(t["light"], 1)
    assert v.kind_is_experimental(t["lock"], 1), "a row with no capability is marked by the flag alone"
    assert not v.kind_is_experimental(t["heat_pump"], 1), "22/1 is confirmed by issue #244"
    assert not v.kind_is_experimental(t["heat_pump"], 2), "22/2 is confirmed by issue #281"
    assert not v.kind_is_experimental(t["garage_opener"], 58), "5/58 is confirmed by issue #163"
    assert not v.kind_is_experimental(t["gate_opener"])
    assert not v.kind_is_experimental(t["sliding_window"], 9), "a subtype with no row behaves like its type"
    assert not v.kind_is_experimental(0x14), "a raw type with no name"
    for unflagged in ("interior_venetian_blind", "vertical_interior_blind", "dual_roller_shutter"):
        assert not v.kind_is_experimental(t[unflagged]), f"{unflagged}: its behaviour is experimental, not its identity"

    def warnings_for(config):
        with logged_messages(p._LOGGER) as messages:
            assert p.warn_if_experimental_kind(config) is config, "a post-validator returns its config"
        return messages

    messages = warnings_for({"io_device_type": t["swinging_shutter"], "io_subtype": 58})
    assert len(messages) == 1, messages
    assert "swinging_shutter (io_subtype 58)" in messages[0]
    assert "not yet confirmed on a real device" in messages[0]
    assert "contributing.html#reporting-unsupported-devices" in messages[0]
    assert len(warnings_for({"io_device_type": t["light"], "io_subtype": 2})) == 1

    assert warnings_for({"io_device_type": t["garage_opener"], "io_subtype": 58}) == []
    assert warnings_for({"io_device_type": t["roller_shutter"]}) == []
    assert warnings_for({}) == [], "no declared kind: nothing says what the device is"


@case()
def a_device_that_declares_no_low_power_emits_no_low_power_setter():
    """`low_power:` is optional: an undeclared device leaves the hub to apply the band's default (ADR 0132),
    so codegen emits `set_low_power()` only when the YAML wrote the key, a written `false` included."""
    import asyncio

    from esphome import codegen as cg
    from esphome.components.home_io_control import platform_common as pc

    class Recorder:
        """Records the names of the setters called on it; every call returns a harmless value."""

        def __init__(self):
            self.calls = []

        def __getattr__(self, name):
            def call(*args):
                self.calls.append((name, args))

            return call

    def emitted(config):
        recorder = Recorder()
        original_add = cg.add
        cg.add = lambda expression: None
        try:
            asyncio.run(pc.wire_device_binding(recorder, recorder, {pc.CONF_IO_DEVICE_ID: "ABC123", **config}))
        finally:
            cg.add = original_add
        return [name for name, _ in recorder.calls]

    assert "set_low_power" not in emitted({})
    assert "set_low_power" in emitted({pc.CONF_LOW_POWER: False})
    assert "set_low_power" in emitted({pc.CONF_LOW_POWER: True})


@case()
def lbt_max_retries_is_accepted_with_a_warning_and_generates_no_code():
    """`lbt_max_retries` is retired (ADR 0096): the tuning block still accepts it within its old range
    and logs one warning naming the replacement key; a value outside the range is still reported,
    and the key never reaches the generated tuning assignments."""
    import esphome.config_validation as cv
    from esphome.components.home_io_control import tuning as t

    with logged_messages(t._LOGGER) as messages:
        assert t.TUNING_SCHEMA({t.CONF_LBT_MAX_RETRIES: 3})[t.CONF_LBT_MAX_RETRIES] == 3
        try:
            t.TUNING_SCHEMA({t.CONF_LBT_MAX_RETRIES: 11})
            raise AssertionError("an out-of-range lbt_max_retries was accepted")
        except cv.Invalid:
            pass
    assert len(messages) == 1, messages
    assert "'lbt_max_retries:' is deprecated and has no effect" in messages[0]
    assert "lbt_force_when_busy: true" in messages[0]
    assert t.CONF_LBT_MAX_RETRIES not in t._NUMBER_PARAMS, "a deprecated key must not get a number entity"
    assert t.CONF_LBT_FORCE_WHEN_BUSY in t._BOOL_PARAMS, "the replacement key is a plain boolean tuning key"


@case()
def preamble_durations_take_fractional_milliseconds_inside_their_range():
    """Every preamble is a duration in ms (ADR 0097): the number entity and the YAML key share one
    range, a value inside it keeps its fraction, and one outside it is reported."""
    import esphome.config_validation as cv
    from esphome.components.home_io_control import tuning as t

    expected = {
        t.CONF_RESPONSE_PREAMBLE_MS: (1.5, 70, 0.5),
        t.CONF_START_PREAMBLE_MS: (1.5, 70, 0.5),
        t.CONF_COLD_BROADCAST_REPLY_PREAMBLE_MS: (1.5, 70, 0.5),
        t.CONF_PAIRING_DISCOVERY_PREAMBLE_MS: (1.5, 300, 0.5),
        t.CONF_LOW_POWER_WAKE_MS: (300, 1000, 5),
    }
    for key, (low, high, step) in expected.items():
        assert t._NUMBER_PARAMS[key] == (low, high, step, "ms"), (key, t._NUMBER_PARAMS[key])
    assert t.TUNING_SCHEMA({t.CONF_RESPONSE_PREAMBLE_MS: 3.5})[t.CONF_RESPONSE_PREAMBLE_MS] == 3.5
    assert t.TUNING_SCHEMA({t.CONF_LOW_POWER_WAKE_MS: 600})[t.CONF_LOW_POWER_WAKE_MS] == 600
    for key, value in ((t.CONF_RESPONSE_PREAMBLE_MS, 1.0), (t.CONF_START_PREAMBLE_MS, 71), (t.CONF_LOW_POWER_WAKE_MS, 299)):
        try:
            t.TUNING_SCHEMA({key: value})
        except cv.Invalid:
            continue
        raise AssertionError(f"{key}: {value} is outside its range and was accepted")
    for old_key in t._LEGACY_PREAMBLE_KEYS:
        assert old_key not in t._NUMBER_PARAMS, f"the deprecated {old_key} must not get a number entity"


@case()
def deprecated_preamble_byte_keys_warn_once_and_reach_codegen_unconverted():
    """Each old byte key is accepted within its old range, warns once naming its replacement, and
    is handed to C++ as bytes (setup() converts it for the radio); a response key of another radio
    is accepted and warned about but never emitted."""
    import esphome.config_validation as cv
    from esphome.components.home_io_control import tuning as t

    legacy = {
        "low_power_wake_preamble": (2048, "low_power_wake_ms"),
        "normal_start_preamble": (48, "start_preamble_ms"),
        "sx1262_response_preamble": (12, "response_preamble_ms"),
        "sx1276_response_preamble": (12, "response_preamble_ms"),
        "lr1121_response_preamble": (12, "response_preamble_ms"),
        "cold_broadcast_reply_preamble": (80, "cold_broadcast_reply_preamble_ms"),
        "pairing_discovery_preamble": (64, "pairing_discovery_preamble_ms"),
    }
    assert set(legacy) == set(t._LEGACY_PREAMBLE_KEYS), "every deprecated key is covered here"
    for old_key, (value, new_key) in legacy.items():
        with logged_messages(t._LOGGER) as messages:
            assert t.TUNING_SCHEMA({old_key: value})[old_key] == value
        assert len(messages) == 1, (old_key, messages)
        assert f"'{old_key}:' is deprecated" in messages[0]
        assert f"'{new_key}:'" in messages[0], messages[0]
        low, high = t._LEGACY_PREAMBLE_KEYS[old_key][:2]
        try:
            t.TUNING_SCHEMA({old_key: high + 1})
        except cv.Invalid:
            pass
        else:
            raise AssertionError(f"{old_key}: {high + 1} is above its old byte range and was accepted")

    everything = {old_key: value for old_key, (value, _new) in legacy.items()}
    assert t._legacy_preamble_assignments(everything, "sx1276") == [
        ("legacy_preamble_bytes.low_power_wake", 2048),
        ("legacy_preamble_bytes.start", 48),
        ("legacy_preamble_bytes.response", 12),
        ("legacy_preamble_bytes.cold_broadcast_reply", 80),
        ("legacy_preamble_bytes.discovery", 64),
    ]
    assert t._legacy_preamble_assignments({"sx1262_response_preamble": 20}, "sx1276") == []
    assert t._legacy_preamble_assignments({"lr1121_response_preamble": 20}, "lr1121") == [
        ("legacy_preamble_bytes.response", 20)
    ]
    assert t._legacy_preamble_assignments({}, "sx1262") == []


@case("tuning._refuse_old_and_new_preamble_keys")
def a_byte_key_together_with_its_duration_key_is_refused():
    """Setting the old byte key and the duration key that replaces it is ambiguous and refused,
    naming the key to remove; the same keys for different preambles are fine."""
    import esphome.config_validation as cv
    from esphome.components.home_io_control import tuning as t

    for old_key, (_lo, _hi, new_key, _field, _radio) in t._LEGACY_PREAMBLE_KEYS.items():
        try:
            t._refuse_old_and_new_preamble_keys({old_key: 20, new_key: 10})
        except cv.Invalid as err:
            assert old_key in str(err) and new_key in str(err), str(err)
        else:
            raise AssertionError(f"{old_key} together with {new_key} was accepted")
    ok = {"normal_start_preamble": 48, t.CONF_LOW_POWER_WAKE_MS: 600}
    assert t._refuse_old_and_new_preamble_keys(ok) is ok


@case()
def silent_key_still_works_and_warns_once_with_the_exact_travel_speed_replacement():
    """`silent:` is deprecated: a cover that declares it is still valid and logs one warning that
    gives the travel_speed: value matching its boolean (false is fast, not default) and says the
    switch becomes a select. A cover without the key logs nothing."""
    from esphome.components.home_io_control import cover as c
    from esphome.components.home_io_control import platform_common as p
    from esphome.core import ID

    validator = p.deprecated_key(c.CONF_SILENT, c._silent_replacement)

    def warnings_for(config):
        with logged_messages(p._LOGGER) as messages:
            assert validator(config) is config, "a warn-only validator returns its config unchanged"
        return messages

    def cover(**keys):
        return {"name": "Kitchen", "id": ID("kitchen", is_declaration=True), **keys}

    messages = warnings_for(cover(silent=True))
    assert len(messages) == 1, messages
    assert "'Kitchen' uses 'silent:'" in messages[0]
    assert "will become a config error" in messages[0]
    assert "'silent: true' with 'travel_speed: silent'" in messages[0]
    assert "'Kitchen Silent Operation' switch" in messages[0]
    assert "'Kitchen Travel Speed' select" in messages[0]

    messages = warnings_for(cover(silent=False))
    assert "'silent: false' with 'travel_speed: fast'" in messages[0], messages

    assert warnings_for(cover(travel_speed="silent")) == []
    assert warnings_for(cover()) == []


@case("platform_common.require_kind_with")
def a_platform_that_needs_a_capability_refuses_a_kind_without_it():
    """require_kind_with() names the subject, the kind and what to do; it passes when the config declares no kind or
    the kind has the capability."""
    import esphome.config_validation as cv
    from esphome.components.home_io_control import hub_validators as v
    from esphome.components.home_io_control import platform_common as p

    t = v.DEVICE_TYPE_OPTIONS
    gate = ("the water_heater platform", "WATER_HEATER", "it drives a domestic hot water heater")

    p.require_kind_with({}, *gate)  # no declared kind: nothing says what it is
    p.require_kind_with({"io_device_type": t["domestic_hot_water"]}, *gate)
    try:
        p.require_kind_with({"io_device_type": t["roller_shutter"], "io_subtype": 1}, *gate)
        raise AssertionError("the water heater platform was accepted on a roller shutter")
    except cv.Invalid as err:
        assert str(err) == (
            "the water_heater platform is not available on roller_shutter (io_subtype 1): "
            "it drives a domestic hot water heater"
        ), str(err)


# === Optional keys: the table, the check and what it accepts ===

# The kinds the acceptance record covers: the entry declares no kind, or one of every named type with a subtype of the
# rows (0, 1, 2) and of the main-parameter-only variant (58) and every model those offer, or a type YAML has no name for.
ACCEPTANCE_SUBTYPES = (0, 1, 2, 58)
ACCEPTANCE_RECORD = Path(__file__).resolve().parent / "optional_key_acceptance.txt"
# The values each key is tried with; a flag in both states, an interval and a block as one value each.
ACCEPTANCE_VALUES = {
    "sync_clock": [True, False],
    "dimmable": [True, False],
    "battery": [True, False],
    "automation_lock": [True, False],
    "silent": [True, False],
    "travel_speed": ["fast"],
    "invert_position": [True, False],
    "optimistic_state": [True, False],
    "rain_sensor_poll_interval": ["interval"],
    "sun_level_poll_interval": ["interval"],
    "battery_level_poll_interval": ["interval"],
    "status_refresh_interval": ["interval"],
    "update_interval": ["interval"],
    "min_temperature": [-10.0],
    "max_temperature": [30.0],
    "current_temperature_probe": ["main", "top"],
}
# The defaults the platform schema puts into every validated entry.
ACCEPTANCE_DEFAULTS = {
    "climate": {"sync_clock": False, "optimistic_state": True},
    "water_heater": {"sync_clock": False, "current_temperature_probe": "main", "optimistic_state": True},
    "light": {"dimmable": False},
    "cover": {"optimistic_state": True},
    "sensor": {"optimistic_state": True},
}


def acceptance_kinds():
    """[(label, io_device_type value, io_subtype, io_model)] of the kinds of the acceptance record, the entry that
    declares none first."""
    from esphome.components.home_io_control import hub_validators as v

    kinds = [("undeclared", None, None, None)]
    for name, value in v.DEVICE_TYPE_OPTIONS.items():
        for subtype in ACCEPTANCE_SUBTYPES:
            for model in [None, *v.device_models(value, subtype)]:
                kinds.append((f"{name}/{subtype}" + (f"/{model}" if model else ""), value, subtype, model))
    kinds.append(("0x30/0", 0x30, 0, None))
    return kinds


def acceptance_record():
    """One line for each optional key and value: `platform key = value: any | only <kinds> | all but <kinds>`, the kinds
    the checks of the platform let the key through on (ADR 0166's table is what decides). The record is compared to
    the file next to this script; a difference is an intended change of what a key accepts, or a bug."""
    import esphome.config_validation as cv
    from esphome.components.home_io_control import platform_common as pc
    from esphome.components.home_io_control import water_heater as wh
    from esphome.components.home_io_control.optional_keys import optional_keys

    kinds = acceptance_kinds()

    def accepts(platform, key, value, kind):
        label, device_type, subtype, model = kind
        config = {"name": "Test", "io_device_id": "0x010203", **ACCEPTANCE_DEFAULTS[platform], key: value}
        if device_type is not None:
            config["io_device_type"] = device_type
            config["io_subtype"] = subtype
            if model is not None:
                config["io_model"] = model
        try:
            if platform == "water_heater":
                config = wh._validate_water_heater_kind(config)
            config = pc.validate_device_model(config)
            pc.validate_optional_keys(config, platform=platform)
        except cv.Invalid:
            return False
        return True

    lines = []
    for (platform, key), _row in optional_keys().items():
        for value in ACCEPTANCE_VALUES.get(key, [{}]):
            given = cv.positive_time_period_milliseconds("1h") if value == "interval" else value
            allowed = [kind[0] for kind in kinds if accepts(platform, key, given, kind)]
            if len(allowed) == len(kinds):
                verdict = "any"
            elif len(allowed) <= len(kinds) / 2:
                verdict = "only " + ", ".join(allowed)
            else:
                verdict = "all but " + ", ".join(kind[0] for kind in kinds if kind[0] not in allowed)
            shown = "entity" if value == {} else value if value == "interval" else repr(value)
            lines.append(f"{platform} {key} = {shown}: {verdict}")
    return lines


@case("platform_common.validate_optional_keys")
def every_optional_key_is_accepted_on_the_kinds_it_was_before_the_table():
    """Every optional key of every platform, tried against every kind (type, subtype, model, and no declared type),
    is accepted and refused as the hand-written checks did before the table (the record next to this script was taken
    from them). Sun level and battery level intervals pass on any cover."""
    expected = ACCEPTANCE_RECORD.read_text().splitlines()
    actual = acceptance_record()
    changed = list(difflib.unified_diff(expected, actual, ACCEPTANCE_RECORD.name, "now", n=0, lineterm=""))
    assert not changed, "keys accept other kinds than recorded:\n" + "\n".join(changed)
    assert "cover sun_level_poll_interval = interval: any" in actual
    assert "cover battery_level_poll_interval = interval: any" in actual


@case()
def the_tables_of_the_kinds_and_the_optional_keys_import_without_esphome():
    """The leaf modules read by a script on the host import with ESPHome blocked: they are the capability tables and the
    table of optional keys, which a generator reads."""
    code = (
        "import sys, types\n"
        "sys.modules['esphome'] = None\n"
        f"package = types.ModuleType('hioc'); package.__path__ = [{str(COMPONENT_DIR)!r}]; sys.modules['hioc'] = package\n"
        "from hioc import device_tables, optional_keys\n"
        "assert optional_keys.optional_keys() and device_tables.DEVICE_FEATURES\n"
    )
    result = subprocess.run([sys.executable, "-I", "-c", code], capture_output=True, text=True, check=False)
    assert result.returncode == 0, result.stderr


# === Optional keys: the suggested YAML ===


def suggested_platform(name, subtype):
    """The platform that drives a kind of DEVICE_FEATURES, or None when none has an optional key for it. The type table
    in C++ is the authority (device_platform_name()); this is the small mapping the test needs to place a kind."""
    from esphome.components.home_io_control import hub_validators as v

    if name in ("electrical_heater", "heating_temperature_interface") or (name == "heat_pump" and subtype == 0):
        return "climate"
    if name == "heat_pump":
        return "sensor"
    if name == "domestic_hot_water":
        return "water_heater"
    value = v.DEVICE_TYPE_OPTIONS[name]
    if v.kind_is_light(value):
        return "light"
    if v.kind_is_cover(value):
        return "cover"
    return None


def suggested_yaml_entries():
    """{platform: [entry text]}: for every kind of the type table that has a platform, the block as it is printed (its
    active lines) and the block with every option the suggested YAML offers the kind, switched on by taking the line as
    it is printed (optional_keys.render_line()) without the comment sign. A kind with models is declared once for each
    model, since a user keeps the lines of one."""
    from esphome.components.home_io_control import hub_validators as v
    from esphome.components.home_io_control import optional_keys as ok
    from esphome.components.home_io_control.device_tables import device_max_zone

    entries = {}
    for number, label in enumerate(v.DEVICE_FEATURES):
        parts = label.split("/")
        name = parts[0]
        subtype = int(parts[1]) if len(parts) > 1 else 0
        model = parts[2] if len(parts) > 2 else None
        platform = suggested_platform(name, subtype)
        if platform is None:
            continue
        features = v.device_features(
            v.DEVICE_TYPE_OPTIONS[name], subtype, v.DEVICE_MODEL_OPTIONS[model] if model else 0
        )
        low_power = platform == "cover"
        rows = ok.offered_rows(platform, features, low_power)
        for tag, base, shown in (
            ("Plain", 0xAA0000, [row for row in rows if row.shown == ok.SHOWN_ACTIVE]),
            ("Full", 0xAB0000, rows),
        ):
            lines = [
                f'    name: "{tag} {number}"',
                f'    io_device_id: "{base + number:06X}"',
                f'    io_device_type: "{name}"',
                f"    io_subtype: {subtype}",
            ]
            if model:
                lines.append(f"    io_model: {model}")
            if low_power:
                lines.append("    low_power: true")
            # Every example names its entity the same ("Energy"); the entries share one hub here, so each gets a prefix.
            def line(row, prefix):
                return ok.render_line(row).replace('{name: "', f'{{name: "{prefix} ')

            lines += ["    " + line(row, f"K{number}") for row in shown if not row.zoned]
            # The keys of a zone stand in the `zones:` list, one item for each zone of the kind.
            items = []
            for zone in range(1, device_max_zone(v.DEVICE_TYPE_OPTIONS[name], subtype) + 1):
                zoned = [row for row in shown if row.zoned and (zone == 1 or row.further_zones)]
                if zoned:
                    items.append(f"      - zone: {zone}")
                    items += ["        " + line(row, f"K{number} Z{zone}") for row in zoned]
            if items:
                lines += ["    zones:", *items]
            entries.setdefault(platform, []).append("  - platform: home_io_control\n" + "\n".join(lines))
    return entries


@case()
def every_line_a_suggested_yaml_offers_is_valid_once_its_comment_sign_is_removed():
    """The block a pairing or a scan prints for each kind of the type table, as printed and with every option switched on,
    passes the platforms' own schemas and the hub's checks. It is the one run: the keys that exclude each other (silent and
    travel_speed) are never both offered, and only travel_speed is."""
    import tempfile

    entries = suggested_yaml_entries()
    assert {"climate", "water_heater", "cover", "light", "sensor"} <= set(entries), sorted(entries)
    text = "\n".join(
        [
            "esphome:",
            "  name: suggested",
            "packages:",
            f"  board: !include {REPO}/config/boards/heltec-v3.yaml",
            "wifi:",
            '  ssid: "fixture"',
            '  password: "fixture-password"',
            "api:",
            "external_components:",
            "  - source:",
            "      type: local",
            f"      path: {COMPONENT_DIR.parent}",
            "time:",
            "  - platform: homeassistant",
            "    id: house_time",
            "home_io_control:",
            "  node_id: C0FFEE",
            "  system_key: 0123456789ABCDEF0123456789ABCDEF",
            "  time_id: house_time",
        ]
        + [f"{platform}:\n" + "\n".join(blocks) for platform, blocks in entries.items()]
    )
    with tempfile.TemporaryDirectory() as workdir:
        path = Path(workdir) / "suggested.yaml"
        path.write_text(text + "\n", encoding="utf-8")
        result = subprocess.run(
            [sys.executable, "-m", "esphome", "config", str(path)],
            capture_output=True,
            text=True,
            cwd=workdir,
            timeout=600,
            check=False,
        )
    output = result.stdout + result.stderr
    assert result.returncode == 0 and "Configuration is valid!" in output, output[-4000:]


def entry_schema(config_schema):
    """The schema of the entry's keys among the validators of a platform's CONFIG_SCHEMA."""
    return next(part for part in config_schema.validators if hasattr(part, "schema"))


def optional_key_schema_keys():
    """{platform: (the keys of its schema, the keys ESPHome's own entity schema and the component add)}."""
    import esphome.config_validation as cv
    from esphome.components import climate, cover, light, sensor, water_heater
    from esphome.components.home_io_control import climate as hc
    from esphome.components.home_io_control import cover as hcov
    from esphome.components.home_io_control import light as hl
    from esphome.components.home_io_control import sensor as hs
    from esphome.components.home_io_control import sensor_zones as sz
    from esphome.components.home_io_control import water_heater as hw

    def keys(schema):
        return {str(key) for key in schema.schema}

    component = keys(cv.COMPONENT_SCHEMA)
    # The `sensor:` platform writes the keys of a zone inside an item of `zones:`; its number is no optional key.
    zone_keys = keys(sz.zone_item_schema(climate.climate_schema(hs.IOHomeBoilerClimate))) - {"zone"}
    return {
        "climate": (keys(hc.CONFIG_SCHEMA.validators[1]), keys(climate.climate_schema(hc.IOHomeClimate)) | component),
        "water_heater": (
            keys(hw.CONFIG_SCHEMA.validators[1]),
            keys(water_heater.water_heater_schema(hw.IOHomeWaterHeater)) | component,
        ),
        "cover": (keys(hcov.CONFIG_SCHEMA.validators[0]), keys(cover.cover_schema(hcov.IOHomeCover)) | component),
        "sensor": (
            keys(entry_schema(hs.CONFIG_SCHEMA.schema)) | zone_keys,
            keys(sensor.sensor_schema(hs.IOHomeDeviceSensor)) | component,
        ),
        "light": (
            keys(hl.light_schema(light.LightType.BRIGHTNESS_ONLY)),
            keys(light.light_schema(hl.IOHomeLight, light.LightType.BRIGHTNESS_ONLY)) | component,
        ),
    }


@case()
def every_optional_key_of_a_platform_schema_is_a_row_of_the_table_or_a_general_key():
    """A key a platform schema adds to ESPHome's entity schema is a row of the table of optional keys or a general key
    with a reason (the shared device keys, a removed key); a row names a key of its platform's schema. A new key with
    neither fails here, so its capability is decided when it is added."""
    from esphome.components.home_io_control.optional_keys import GENERAL_KEYS, optional_keys

    rows = optional_keys()
    schemas = optional_key_schema_keys()
    for platform, (schema_keys, esphome_keys) in schemas.items():
        ours = schema_keys - esphome_keys
        named = {key for (row_platform, key) in rows if row_platform == platform}
        undecided = ours - named - set(GENERAL_KEYS)
        assert not undecided, f"{platform}: {sorted(undecided)} are in the schema but neither rows nor general keys"
        unknown = named - schema_keys
        assert not unknown, f"{platform}: rows of {sorted(unknown)} name no key of the schema"
    assert all(GENERAL_KEYS.values()), "a general key needs its reason"
    unused = set(GENERAL_KEYS) - set().union(*(schema_keys for schema_keys, _ in schemas.values()))
    assert not unused, f"general keys {sorted(unused)} are in no schema"


@case()
def a_row_offers_a_key_only_where_validation_allows_it_and_names_only_known_capabilities():
    """For every row and every kind, what a suggested YAML offers is a subset of what validation allows, a row's
    capabilities are names of the capability table that some kind carries, and its vocabulary is the table's."""
    from esphome.components.home_io_control import hub_validators as v
    from esphome.components.home_io_control.optional_keys import (
        SHOWN_ACTIVE,
        SHOWN_COMMENT,
        condition_holds,
        kinds_with,
        offered,
        optional_keys,
    )

    kinds = [(frozenset(), False)] + [
        (v.device_features(v.DEVICE_TYPE_OPTIONS[name], sub, v.DEVICE_MODEL_OPTIONS.get(model, 0)), True)
        for name, sub, model in (
            (key.split("/")[0], int(key.split("/")[1]) if "/" in key else 0, key.split("/")[2] if key.count("/") > 1 else None)
            for key in v.DEVICE_FEATURES
        )
    ]
    for row in optional_keys().values():
        where = f"{row.platform} {row.key}"
        assert row.shown in (SHOWN_ACTIVE, SHOWN_COMMENT), where
        for condition in (row.allow, row.offer):
            if condition is None:
                continue
            for capability in (*condition.requires, *([condition.forbids] if condition.forbids else [])):
                v.check_feature_name(capability)
            if condition.requires:
                assert kinds_with(condition.requires), f"{where}: no kind has {condition.requires}"
        for features, declared in kinds:
            for low_power in (False, True):
                if offered(row, features, declared, low_power):
                    assert condition_holds(row.allow, features, declared), (where, sorted(features))
    # The readings of a cover that only the RS100 Solar model or only a battery device offers.
    rows = optional_keys()
    for key in ("sun_level_poll_interval", "battery_level_poll_interval"):
        assert rows[("cover", key)].offer.requires == ("SUN_AND_BATTERY_LEVEL",), key
        assert condition_holds(rows[("cover", key)].allow, frozenset(), True), f"{key} stays valid without the model"
    assert [key for key, names in v.DEVICE_FEATURES.items() if "SUN_AND_BATTERY_LEVEL" in names] == [
        "vertical_exterior_awning/0/rs100_solar"
    ]
    assert rows[("cover", "battery")].offer.low_power


@case()
def a_condition_reads_the_capabilities_the_declaration_the_value_and_low_power():
    """The one condition: required capabilities (any of them), a forbidden one, a refusal without a declared kind, the
    values it is active on, low power and never."""
    from esphome.components.home_io_control.optional_keys import Condition, condition_applies, condition_holds

    need = Condition(requires=("A", "B"), declared_type=True)
    assert condition_holds(need, frozenset({"B"}), True)
    assert not condition_holds(need, frozenset({"C"}), True)
    assert not condition_holds(need, frozenset(), False), "nothing declared, and the key refuses that"
    assert condition_holds(Condition(requires=("A",)), frozenset(), False), "nothing declared, and the key lets it pass"
    assert not condition_holds(Condition(requires=("A",)), frozenset(), True)
    forbid = Condition(forbids="X")
    assert condition_holds(forbid, frozenset({"A"}), True) and not condition_holds(forbid, frozenset({"X"}), True)
    assert condition_holds(forbid, frozenset({"X"}), False), "a forbidden capability of no declared kind"
    assert not condition_holds(Condition(low_power=True), frozenset(), True)
    assert condition_holds(Condition(low_power=True), frozenset(), True, low_power=True)
    assert not condition_holds(Condition(never=True), frozenset({"A"}), True, low_power=True)
    flag = Condition(active_values=(True,))
    assert condition_applies(flag, True) and not condition_applies(flag, False)
    assert condition_applies(Condition(), False), "present: it applies whatever the value"


@case()
def the_kinds_a_message_names_are_derived_from_the_capability_table():
    """The kinds a refused key names come from DEVICE_FEATURES: one kind, several kinds of one type and models of one
    kind each read as a sentence naming io_device_type, io_subtype and io_model, and the sentence lists exactly the
    kinds whose row has the capability."""
    from esphome.components.home_io_control.optional_keys import describe_kinds, kinds_with, needs_sentence, optional_keys

    rows = optional_keys()

    def sentence(platform, key, value=None):
        return needs_sentence(rows[(platform, key)], value)

    # One kind, a type with no other kinds, a kind carried by one model, by several models, and by several types of rows.
    assert sentence("climate", "min_temperature") == (
        "min_temperature needs io_device_type: heating_temperature_interface; a heat pump uses a fixed range"
    )
    assert sentence("climate", "night_light") == (
        "night_light needs io_device_type: electrical_heater, io_subtype: 1 and io_model: heater_with_light"
    )
    assert sentence("water_heater", "evaporator_temperature") == (
        "evaporator_temperature needs io_device_type: domestic_hot_water, io_subtype: 0 and no io_model"
    )
    assert sentence("water_heater", "heat_pump_running") == (
        "heat_pump_running needs io_device_type: domestic_hot_water, io_subtype: 0 and either no io_model, "
        "io_model: explorer_v4 or io_model: calypso_split"
    )
    assert sentence("water_heater", "energy") == (
        "energy needs io_device_type: domestic_hot_water, io_subtype: 0 and either no io_model, io_model: explorer_v4, "
        "io_model: calypso_split or io_model: electric_water_heater"
    )
    assert sentence("sensor", "temperature") == (
        "temperature needs io_device_type: heat_pump, io_subtype: 1; or io_device_type: heat_pump, io_subtype: 2"
    )
    assert sentence("water_heater", "current_temperature_probe", "top").startswith("current_temperature_probe: top needs ")
    assert describe_kinds([("heat_pump", 1, None)]) == "io_device_type: heat_pump, io_subtype: 1"
    # A refusal on a declared kind also says what to do when that declaration is right.
    from esphome.components.home_io_control.device_tables import DEVICE_TYPE_OPTIONS

    split = {"io_device_type": DEVICE_TYPE_OPTIONS["domestic_hot_water"], "io_subtype": 0, "io_model": "calypso_split"}
    expect_invalid(
        water_heater_keys,
        {**split, "evaporator_temperature": {}},
        "io_subtype: 0 and no io_model. If your device is the declared domestic_hot_water (io_model calypso_split), "
        "remove evaporator_temperature:",
    )
    # Each sentence names every kind that has the capability, and no kind that has none.
    for row in rows.values():
        if row.allow.requires and not row.remove_hint:
            text = needs_sentence(row, True)
            for type_name, subtype, model in kinds_with(row.allow.requires):
                assert f"io_device_type: {type_name}" in text, (row.key, type_name)
                assert model is None or f"io_model: {model}" in text, (row.key, model)


def _raise_firmware_error(**_kwargs):
    from esphome.components.home_io_control import lr1121_firmware

    raise lr1121_firmware.Lr1121FirmwareError("checksum mismatch")


@case("lr1121_update_codegen.create_lr1121_firmware_update",
      "lr1121_update_codegen._create_lr1121_bootloader_update")
def firmware_fetch_errors_become_validation_errors():
    """A fetch/verify failure in to_code() is reported as a config error naming the block, not as
    a traceback. The fetch is replaced, so this needs no network."""
    import esphome.config_validation as cv
    from esphome.const import CONF_SOURCE
    from esphome.core import CORE
    from esphome.components.home_io_control import lr1121_firmware
    from esphome.components.home_io_control import lr1121_update_codegen as l
    from esphome.components.home_io_control import hub_names as n

    original_config_path = CORE.config_path
    CORE.config_path = Path("/tmp/hioc-py-test/fixture.yaml")
    original = lr1121_firmware.fetch_and_verify
    lr1121_firmware.fetch_and_verify = _raise_firmware_error
    try:
        config = {n.CONF_LR1121_FIRMWARE_UPDATE: {CONF_SOURCE: "github://o/r/transceiver.bin"}}
        try:
            asyncio.run(l.create_lr1121_firmware_update(config, var=None))
            raise AssertionError("fetch failure was not reported")
        except cv.Invalid as err:
            assert str(err).startswith("lr1121_firmware_update: checksum mismatch"), str(err)
        try:
            asyncio.run(l._create_lr1121_bootloader_update({CONF_SOURCE: "github://o/r/loader.bin"}, config,
                                                            var=None, cache_dir=Path("/tmp/hioc-py-test")))
            raise AssertionError("fetch failure was not reported")
        except cv.Invalid as err:
            assert str(err).startswith("lr1121_firmware_update.bootloader: checksum mismatch"), str(err)
    finally:
        lr1121_firmware.fetch_and_verify = original
        CORE.config_path = original_config_path


@case()
def a_generated_entity_declares_its_mqtt_part_from_esphomes_schema_only_with_mqtt():
    """declare_generated_entity() declares the entity's ID, and with `mqtt:` the ID `<entity>_mqtt` of its MQTT part,
    whose class is the one ESPHome's schema of the entity's kind names. Every kind the component generates has a
    row, and a class of no kind is a programming error."""
    import esphome.codegen as cg
    from esphome.components import binary_sensor, button, cover, light, number, select, sensor, switch, text_sensor
    from esphome.components.home_io_control import generated_entities as ge

    expected_mqtt_classes = [
        (binary_sensor.BinarySensor, "mqtt::MQTTBinarySensorComponent"),
        (button.Button, "mqtt::MQTTButtonComponent"),
        (cover.Cover, "mqtt::MQTTCoverComponent"),
        (light.LightState, "mqtt::MQTTJSONLightComponent"),
        (number.Number, "mqtt::MQTTNumberComponent"),
        (select.Select, "mqtt::MQTTSelectComponent"),
        (sensor.Sensor, "mqtt::MQTTSensorComponent"),
        (switch.Switch, "mqtt::MQTTSwitchComponent"),
        (text_sensor.TextSensor, "mqtt::MQTTTextSensor"),
    ]
    assert [kind.base_class for kind in ge.ENTITY_KINDS] == [base for base, _ in expected_mqtt_classes]
    for base_class, mqtt_class in expected_mqtt_classes:
        entity_class = cg.esphome_ns.class_("Mine", base_class, cg.Component)
        with mqtt_loaded(False):
            plain = ge.declare_generated_entity({}, "_id", "mine", entity_class)
        assert plain["_id"].id == "mine" and plain["_id"].is_declaration and plain["_id"].type is entity_class
        assert ge.mqtt_id_key("_id") not in plain, "no mqtt part is declared without mqtt:"
        with mqtt_loaded():
            declared = ge.declare_generated_entity({}, "_id", "mine", entity_class)
        part = declared[ge.mqtt_id_key("_id")]
        assert part.id == "mine_mqtt" and part.is_declaration, part
        assert str(part.type) == mqtt_class, (str(part.type), mqtt_class)

    try:
        ge.declare_generated_entity({}, "_id", "mine", cg.esphome_ns.class_("Other", cg.Component))
    except ValueError as err:
        assert "Other" in str(err) and "ENTITY_KINDS" in str(err), err
    else:
        raise AssertionError("a class of no entity kind was accepted")


@case()
def the_companions_of_a_device_entity_declare_an_mqtt_part_with_mqtt():
    """platform_common declares the companion's ID, and with `mqtt:` its MQTT part, under the same base name."""
    from esphome.components.home_io_control import hub_names as n
    from esphome.components.home_io_control import platform_common as pc
    from esphome.const import CONF_ID, CONF_NAME
    from esphome.core import ID

    specs = (("_rssi_id", "rssi_sensor", pc.IOHomeRssiSensor, None),)
    config = {CONF_ID: ID("living", is_declaration=True), CONF_NAME: "Living"}
    with mqtt_loaded(False):
        assert "_rssi_id_mqtt" not in pc.inject_companion_ids(dict(config), specs, CONF_ID)
    with mqtt_loaded():
        declared = pc.inject_companion_ids(dict(config), specs, CONF_ID)
    assert declared["_rssi_id"].id == "living_rssi_sensor"
    assert declared["_rssi_id_mqtt"].id == "living_rssi_sensor_mqtt"


@case()
def the_hub_entities_declare_an_mqtt_part_with_mqtt():
    from esphome.const import CONF_ID
    from esphome.core import ID
    from esphome.components.home_io_control import hub_entities as e
    from esphome.components.home_io_control import hub_names as n

    config = {CONF_ID: ID("my_hub", is_declaration=True), n.CONF_SCAN_PAIRED_DEVICES_BUTTON: True}
    with mqtt_loaded():
        declared = e.inject_scan_paired_devices_button_id(dict(config))
    assert declared[n.CONF_SCAN_PAIRED_DEVICES_BUTTON_ID].id == "my_hub_scan_paired_devices_button"
    assert declared[n.CONF_SCAN_PAIRED_DEVICES_BUTTON_ID + "_mqtt"].id == "my_hub_scan_paired_devices_button_mqtt"


@case()
def the_tuning_entities_declare_an_mqtt_part_with_mqtt():
    from esphome.components.home_io_control import tuning as t

    key = next(iter(t._NUMBER_PARAMS))
    with mqtt_loaded(False):
        assert t._id_key(key) + "_mqtt" not in t._inject_tuning_companion_ids({t.CONF_UI_CONTROLS: True})
    with mqtt_loaded():
        declared = t._inject_tuning_companion_ids({t.CONF_UI_CONTROLS: True})
        assert t._inject_tuning_companion_ids({t.CONF_UI_CONTROLS: False}) == {t.CONF_UI_CONTROLS: False}
    assert declared[t._id_key(key)].id == f"home_io_control_{key}"
    assert declared[t._id_key(key) + "_mqtt"].id == f"home_io_control_{key}_mqtt"
    select_key = next(iter(t._SELECT_OPTIONS))
    assert declared[t._id_key(select_key) + "_mqtt"].id == f"home_io_control_{select_key}_mqtt"


@case()
def the_oneway_controller_entities_declare_an_mqtt_part_with_mqtt():
    """Each entity of an identity gets one; the light's output, which is no entity, does not."""
    from esphome.components.home_io_control import hub_names as n
    from esphome.components.home_io_control import oneway_controllers as o
    from esphome.const import CONF_ID

    identity = {
        "id": "remote", n.CONF_COMMANDS: ["open"], n.CONF_ENROLLMENT: True, n.CONF_COVER: "Awning", n.CONF_LIGHT: "Lamp",
    }
    with mqtt_loaded():
        o._inject_identity_entity_ids(identity)
    assert sorted(identity[n.CONF_BUTTON_IDS]) == ["open"], "the command keys hold nothing but commands"
    assert identity[n.CONF_BUTTON_IDS]["open"][CONF_ID + "_mqtt"].id == "remote_open_mqtt"
    assert identity[n.CONF_LAST_COMMAND_SENSOR_ID + "_mqtt"].id == "remote_last_1w_command_mqtt"
    assert identity[n.CONF_ENROLL_BUTTON_ID + "_mqtt"].id == "remote_enroll_mqtt"
    assert identity[n.CONF_COVER_ENTITY_ID + "_mqtt"].id == "remote_cover_mqtt"
    assert identity[n.CONF_LIGHT_STATE_ID + "_mqtt"].id == "remote_light_state_mqtt"
    assert n.CONF_LIGHT_ENTITY_ID + "_mqtt" not in identity, "the light output is no entity"


@case()
def the_lr1121_update_entities_declare_an_mqtt_part_with_mqtt():
    from esphome.const import CONF_ID, CONF_SOURCE
    from esphome.core import ID
    from esphome.components.home_io_control import hub_names as n
    from esphome.components.home_io_control import lr1121_update_codegen as u

    source = "github://Lora-net/radio_firmware_images/lr1121/transceiver/lr1121_transceiver_0104.bin"
    config = {
        CONF_ID: ID("my_hub", is_declaration=True),
        n.CONF_RADIO_TYPE: "lr1121",
        n.CONF_BUSY_PIN: {},
        n.CONF_LR1121_FIRMWARE_UPDATE: {CONF_SOURCE: source},
    }
    with mqtt_loaded():
        declared = u.validate_lr1121_firmware_update(dict(config))
    assert declared[n.CONF_LR1121_FIRMWARE_UPDATE_BUTTON_ID].id == "my_hub_lr1121_firmware_update_button"
    assert declared[n.CONF_LR1121_FIRMWARE_UPDATE_BUTTON_ID + "_mqtt"].id == "my_hub_lr1121_firmware_update_button_mqtt"


# The `<kind>_schema()` factories of the entities the component generates: ESPHome's schemas that carry an
# entity's MQTT part. Building one is fine anywhere; running one is generated_entities.py's job.
ENTITY_SCHEMA_FACTORIES = (
    "binary_sensor_schema", "button_schema", "cover_schema", "light_schema", "number_schema", "select_schema",
    "sensor_schema", "switch_schema", "text_sensor_schema",
)


def entity_schemas_run_by_codegen(component_dir=COMPONENT_DIR):
    """{`<module>.<function>`} of every code-generation function (an `async def`, the only functions that run while
    the code is generated) outside generated_entities.py that runs an entity schema itself: calls the result of an
    entity `<kind>_schema()` factory or of `.extend()`, or a local variable or parameter named like a schema. Such a
    function creates an entity that generated_entities.create_generated_entity() would give its MQTT part and its
    first state."""
    found = set()
    for path in sorted(Path(component_dir).glob("*.py")):
        if path.stem == "generated_entities":
            continue
        tree = ast.parse(path.read_text(encoding="utf-8"))
        for node in ast.walk(tree):
            if not isinstance(node, ast.AsyncFunctionDef):
                continue
            local_names = {n.id for n in ast.walk(node) if isinstance(n, ast.Name) and isinstance(n.ctx, ast.Store)}
            local_names |= {arg.arg for arg in ast.walk(node.args) if isinstance(arg, ast.arg)}
            for call in (n for n in ast.walk(node) if isinstance(n, ast.Call)):
                func = call.func
                runs_a_built_schema = isinstance(func, ast.Call) and (
                    (isinstance(func.func, ast.Attribute) and func.func.attr in ENTITY_SCHEMA_FACTORIES + ("extend",))
                    or (isinstance(func.func, ast.Name) and func.func.id in ENTITY_SCHEMA_FACTORIES)
                )
                runs_a_schema_variable = isinstance(func, ast.Name) and func.id.endswith("schema") and func.id in local_names
                if runs_a_built_schema or runs_a_schema_variable:
                    found.add(f"{path.stem}.{node.name}")
    return found


@case()
def only_the_shared_module_runs_an_entity_schema_during_code_generation():
    """No codegen module but generated_entities.py runs an entity schema in a function that code generation reaches:
    a fifth or sixth copy of the create steps would miss the MQTT part and the first state of its entities."""
    found = entity_schemas_run_by_codegen()
    assert not found, (
        f"these functions run an entity schema themselves; create the entity with "
        f"generated_entities.create_generated_entity(): {sorted(found)}"
    )


@case()
def the_schema_gate_finds_each_way_a_codegen_function_runs_an_entity_schema():
    """The gate above flags the shapes the codegen modules used before the shared module (a built schema called, an
    `.extend()` result called, a local schema or a schema parameter called), and leaves alone a validation-time
    function and a codegen function that only hands a schema on."""
    import tempfile

    sample = """
async def built(config):
    return button.button_schema(Cls)(config)
async def extended(schema, config):
    return schema.extend(cv.COMPONENT_SCHEMA)(config)
async def local(config):
    light_schema = light.light_schema(Cls, kind)
    return light_schema(config)
async def parameter(entity_schema, config):
    return entity_schema(config)
async def hands_on(config, schema):
    return await create_generated_entity(config, "_id", None, schema=schema)
def validates(config):
    return button.button_schema(Cls)(config)
"""
    with tempfile.TemporaryDirectory() as workdir:
        (Path(workdir) / "sample.py").write_text(sample, encoding="utf-8")
        (Path(workdir) / "generated_entities.py").write_text(sample, encoding="utf-8")
        found = entity_schemas_run_by_codegen(workdir)
    assert found == {"sample.built", "sample.extended", "sample.local", "sample.parameter"}, sorted(found)


# =============================================================================================
# Generated-code cases
# =============================================================================================

MQTT_TEST_CONFIG = REPO / "config" / "tests" / "test-esp32-mqtt.yaml"
MQTT_NO_API_TEST_CONFIG = REPO / "config" / "tests" / "test-esp32-mqtt-no-api.yaml"


def generated_main_cpp(config, workdir):
    """The `main.cpp` ESPHome generates for `config` (a dict), with `esphome compile --only-generate`.

    The repository is mounted read-only here, so the YAML and ESPHome's build folder live in `workdir`; the
    component is found through `external_components`. The YAML sits in `workdir/tests/` next to a copy of
    `config/examples/`, where the test configs' `!include ../examples/...` finds it. A failed generation raises with
    ESPHome's output.
    """
    import shutil

    from esphome import yaml_util

    config = dict(config)
    config["external_components"] = [{"source": {"type": "local", "path": str(COMPONENT_DIR.parent)}}]
    shutil.copytree(REPO / "config" / "examples", Path(workdir) / "examples")
    config_dir = Path(workdir) / "tests"
    config_dir.mkdir(exist_ok=True)
    path = config_dir / "generated.yaml"
    path.write_text(yaml_util.dump(config, show_secrets=True), encoding="utf-8")
    result = subprocess.run(
        [sys.executable, "-m", "esphome", "compile", "--only-generate", str(path)],
        capture_output=True,
        text=True,
        cwd=config_dir,
        timeout=300,
        check=False,
    )
    if result.returncode != 0:
        raise AssertionError(f"code generation failed:\n{(result.stdout + result.stderr)[-2500:]}")
    return next(Path(workdir).glob("tests/.esphome/build/*/src/main.cpp")).read_text(encoding="utf-8")


def generated_defines(workdir):
    """The defines ESPHome generated for the build `generated_main_cpp()` made in `workdir`, as a set of names."""
    import re

    defines = next(Path(workdir).glob("tests/.esphome/build/*/src/esphome/core/defines.h")).read_text(encoding="utf-8")
    return set(re.findall(r"^#define (\w+)", defines, re.MULTILINE))


# The entity kinds of the generated code that have no MQTT part in ESPHome. A reason is checked against ESPHome's own
# schema (see the case below), never assumed: a kind ESPHome later gives an MQTT part must then be created with one.
KINDS_WITHOUT_MQTT_PART = {
    "water_heater": "the water heater schema has no mqtt_id",
}


def assert_every_entity_reports_over_mqtt(main_cpp, label):
    """Every entity the generated `main.cpp` registers has an MQTT part, and every binary sensor the component
    generates reports its first value. Fails naming the kind, the counts and the entities concerned.

    The component names the MQTT part of an entity it generates `<entity>_mqtt` (generated_entities.py), so a part
    with that name marks a generated entity; entities the user writes in YAML get ESPHome's own auto-named parts.
    """
    import re

    from esphome.components.home_io_control import generated_entities as ge

    kinds = [kind.name for kind in ge.ENTITY_KINDS] + list(KINDS_WITHOUT_MQTT_PART)
    registered = {kind: [] for kind in kinds}
    # ESPHome registers an entity as `App.register_<kind>(var, ...)` up to 2026.11 and as
    # `esphome::Application::configure_<kind>(var, ...)` from 2026.12; both name the kind and the entity.
    for kind, entity in re.findall(r"(?:App\.register|Application::configure)_(\w+)\((\w+),", main_cpp):
        if kind in registered:
            registered[kind].append(entity)
    mqtt_part = {entity: part for part, entity in re.findall(r"new\((\w+)\) mqtt::MQTT\w+\((\w+)\);", main_cpp)}

    problems = []
    for kind, entities in registered.items():
        assert entities or kind in KINDS_WITHOUT_MQTT_PART, f"{label}: the config has no {kind} entity at all"
        if kind in KINDS_WITHOUT_MQTT_PART:
            continue
        missing = [entity for entity in entities if entity not in mqtt_part]
        if missing:
            problems.append(f"{kind}: {len(entities)} registered, {len(entities) - len(missing)} with an MQTT part; "
                            f"without: {missing}")
    assert not problems, f"{label}: entities without an MQTT part:\n" + "\n".join(problems)

    generated_binary_sensors = [e for e in registered["binary_sensor"] if mqtt_part[e] == f"{e}_mqtt"]
    assert generated_binary_sensors, f"{label}: the config generates no binary sensor"
    silent = [e for e in generated_binary_sensors if f"{e}->set_trigger_on_initial_state(true);" not in main_cpp]
    assert not silent, f"{label}: generated binary sensors that do not report their first value: {silent}"


def lr1121_variant(config, workdir):
    """`config` on an LR1121 board, with the radio firmware update and bootloader rewrite, offline.

    The images come from a cache the test fills: lr1121_update_codegen.py reads the cache before it asks the network.
    """
    import hashlib

    from esphome.components.home_io_control import lr1121_firmware
    from esphome.components.home_io_control import lr1121_update_codegen as update

    config = dict(config)
    config["esp32"] = {"variant": "esp32s3", "framework": {"type": "esp-idf"}}
    config["spi"] = {"clk_pin": 5, "mosi_pin": 6, "miso_pin": 3}
    hub = {key: value for key, value in config["home_io_control"].items() if key not in ("cs_pin", "rst_pin", "dio0_pin")}
    hub.update(cs_pin=7, rst_pin=8, busy_pin=34, dio1_pin=33, radio_type="lr1121")
    transceiver = "github://Lora-net/radio_firmware_images/lr1121/transceiver/lr1121_transceiver_0104.bin"
    loader = "github://Lora-net/radio_firmware_images/lr1121/loader/lr1121_loader_2100.bin"
    hub["lr1121_firmware_update"] = {"source": transceiver, "bootloader": {"source": loader}}
    config["home_io_control"] = hub

    cache = Path(workdir) / "tests" / ".esphome" / "lr1121_firmware_cache"
    cache.mkdir(parents=True)  # the config folder of generated_main_cpp() is workdir/tests
    image = bytes(range(64))
    digest = hashlib.md5(image).hexdigest()  # noqa: S324 -- the sidecar format of the image repository
    for source in (transceiver, loader):
        url = lr1121_firmware.resolve_raw_url(*lr1121_firmware.parse_github_source(source))
        update.firmware_cache_path(cache, url + ".md5").write_text(digest + "\n", encoding="utf-8")
        update.firmware_cache_path(cache, url, digest).write_bytes(image)
    return config


@case()
def every_generated_entity_is_reported_over_mqtt_in_the_generated_code():
    """With `mqtt:` in the configuration, the code generated for every entity the component creates (companions,
    hub entities, tuning entities, one-way controller entities, LR1121 update entities) has an MQTT part, and every
    generated binary sensor reports its first value, so a reading that arrives after the broker connection (the rain
    sensor's first poll) is published. Run on an SX1276 board and on an LR1121 board, whose tuning entities and update
    entities differ."""
    import tempfile

    from esphome import yaml_util
    from esphome.components import water_heater
    from esphome.const import CONF_MQTT_ID

    for kind, reason in KINDS_WITHOUT_MQTT_PART.items():
        with mqtt_loaded():
            schema = water_heater.water_heater_schema(water_heater.WaterHeater).schema
        assert CONF_MQTT_ID not in schema, f"{kind} has an MQTT part now; remove it from KINDS_WITHOUT_MQTT_PART ({reason})"

    config = yaml_util.load_yaml(MQTT_TEST_CONFIG)
    variants = (
        ("sx1276", lambda workdir: config, ("home_io_control_discover_and_pair_button_mqtt", "awning_remote_open_mqtt")),
        (
            "lr1121",
            lambda workdir: lr1121_variant(config, workdir),
            ("home_io_control_lr1121_firmware_update_button_mqtt", "home_io_control_lr1121_bootloader_switch_mqtt"),
        ),
    )
    for label, make_config, named_parts in variants:
        with tempfile.TemporaryDirectory() as workdir:
            main_cpp = generated_main_cpp(make_config(workdir), workdir)
            assert_every_entity_reports_over_mqtt(main_cpp, label)
            for part in named_parts:
                assert f"new({part}) mqtt::" in main_cpp, f"{label}: no MQTT part {part}"


NATIVE_API_FLAGS = {"USE_API_USER_DEFINED_ACTIONS", "USE_API_CUSTOM_SERVICES", "USE_API_HOMEASSISTANT_SERVICES"}


@case()
def a_configuration_without_api_generates_code_that_reports_over_mqtt_without_the_native_api_flags():
    """A hub configured with `mqtt:` and no `api:` generates code (every generated entity has its MQTT part, every
    generated binary sensor reports its first value) and defines none of the native API flags, so the link to Home
    Assistant compiles to its empty form; the same hub with `api:` gets USE_API and the three flags the link needs."""
    import tempfile

    from esphome import yaml_util

    for label, path, expected_flags in (
        ("without api:", MQTT_NO_API_TEST_CONFIG, set()),
        ("with api:", MQTT_TEST_CONFIG, NATIVE_API_FLAGS | {"USE_API"}),
    ):
        with tempfile.TemporaryDirectory() as workdir:
            config = yaml_util.load_yaml(path)
            assert ("api" in config) == bool(expected_flags), f"{label}: {path.name} is not the config it should be"
            main_cpp = generated_main_cpp(config, workdir)
            assert_every_entity_reports_over_mqtt(main_cpp, label)
            flags = generated_defines(workdir) & (NATIVE_API_FLAGS | {"USE_API"})
            assert flags == expected_flags, f"{label}: native API defines {sorted(flags)}, expected {sorted(expected_flags)}"
            assert ("api::" in main_cpp) == bool(expected_flags), f"{label}: the generated code and the config disagree on the API"


@case()
def a_configuration_without_a_cover_still_defines_the_cover_preferences():
    """platform_cover.cpp is compiled in every build and calls Cover::restore_state_(), which ESPHome 2027.1 declares
    only behind USE_COVER_PREFERENCES; ESPHome itself sets that define only when a cover is registered."""
    import tempfile

    from esphome import yaml_util

    path = REPO / "config" / "tests" / "test-esp32-lr1121.yaml"
    with tempfile.TemporaryDirectory() as workdir:
        config = yaml_util.load_yaml(path)
        assert "cover" not in config, f"{path.name} is not the config it should be"
        main_cpp = generated_main_cpp(config, workdir)
        assert "IOHomeCover" not in main_cpp, f"{path.name} generates a cover"
        assert "USE_COVER_PREFERENCES" in generated_defines(workdir)


@case()
def the_example_wiring_generates_every_action_and_both_triggers_with_and_without_api():
    """The MQTT test configs include config/examples/mqtt-actions.yaml, and the code generated for them holds one
    automation action for every action that is not a probe and one automation of each trigger, with `api:` and
    without it. A configuration that uses none of the new keys generates no automation class of the component."""
    import re
    import tempfile

    from esphome import yaml_util

    import_component()
    from esphome.components.home_io_control import hub_validators as v

    wired = {name for name, (_, probe_only) in v.MANAGEMENT_ACTIONS.items() if not probe_only}
    for label, path in (("without api:", MQTT_NO_API_TEST_CONFIG), ("with api:", MQTT_TEST_CONFIG)):
        with tempfile.TemporaryDirectory() as workdir:
            main_cpp = generated_main_cpp(yaml_util.load_yaml(path), workdir)
        started = set(re.findall(r'home_io_control::ManagementAction<[^>]*>\(\w+, "(\w+)"\)', main_cpp))
        assert wired <= started, f"{label}: actions without a generated automation action: {sorted(wired - started)}"
        for trigger in ("ActionResultTrigger", "SenderEventTrigger"):
            assert f"home_io_control::{trigger}(" in main_cpp, f"{label}: no {trigger} is generated"

    plain = yaml_util.load_yaml(REPO / "config" / "tests" / "test-esp32-esp-idf.yaml")
    with tempfile.TemporaryDirectory() as workdir:
        main_cpp = generated_main_cpp(plain, workdir)
    for name in ("ManagementAction", "ActionResultTrigger", "SenderEventTrigger"):
        assert name not in main_cpp, f"a configuration without the new keys generates {name}"


@case()
def a_generated_entity_without_an_mqtt_part_or_first_state_is_reported_by_kind_and_name():
    """The check of the generated code names what is wrong: a registered entity without an MQTT part, with its kind
    and counts, and a generated binary sensor that does not report its first value."""
    good = (
        "  new(rain_sensor) X();\n  rain_sensor->set_trigger_on_initial_state(true);\n"
        "  new(rain_sensor_mqtt) mqtt::MQTTBinarySensorComponent(rain_sensor);\n"
        "  App.register_binary_sensor(rain_sensor, ESPHOME_PSTR(\"Rain\"), 1, 0);\n"
    )
    kinds = "".join(
        f"  new({kind}_mqtt) mqtt::MQTTX({kind});\n  App.register_{kind}({kind}, ESPHOME_PSTR(\"x\"), 1, 0);\n"
        for kind in ("button", "cover", "light", "number", "select", "sensor", "switch", "text_sensor")
    )
    assert_every_entity_reports_over_mqtt(good + kinds, "good")

    # Both registration forms are read: the one up to ESPHome 2026.11 and the one from 2026.12.
    for form, registration in (
        ("App.register", "  App.register_button(flash_button, ESPHOME_PSTR(\"Flash\"), 1, 0);\n"),
        ("Application::configure", "  esphome::Application::configure_button(flash_button, ESPHOME_PSTR(\"Flash\"), 1, 0);\n"),
    ):
        try:
            assert_every_entity_reports_over_mqtt(good + kinds + registration, "bad")
        except AssertionError as err:
            assert "button: 2 registered, 1 with an MQTT part; without: ['flash_button']" in str(err), (form, err)
        else:
            raise AssertionError(f"an entity without an MQTT part was accepted ({form})")

    try:
        assert_every_entity_reports_over_mqtt((good + kinds).replace("rain_sensor->set_trigger_on_initial_state(true);", ""), "bad")
    except AssertionError as err:
        assert "do not report their first value: ['rain_sensor']" in str(err), err
    else:
        raise AssertionError("a generated binary sensor without its first state was accepted")


STARTER_SOURCE_LINE = "  - source: github://laberning/home_io_control\n"


@case()
def every_starter_config_validates_with_the_example_secrets_against_the_working_tree():
    """Each starter in config/examples/, copied next to the example secrets with its GitHub source swapped for this
    tree's `components/`, passes `esphome config`. The swap is the only difference from the file a newcomer copies, so
    a starter that stops validating (a renamed key, a new required key, a secret the example file lacks) fails here."""
    import shutil
    import tempfile

    starters = sorted(path for path in (REPO / "config" / "examples").glob("*.yaml") if path.name != "mqtt-actions.yaml")
    assert len(starters) == 9, f"expected one starter per 868 MHz SPI board package, found {[p.name for p in starters]}"
    local_source = f"  - source:\n      type: local\n      path: {COMPONENT_DIR.parent}\n"
    for starter in starters:
        text = starter.read_text(encoding="utf-8")
        assert STARTER_SOURCE_LINE in text, f"{starter.name}: no GitHub component source to swap"
        with tempfile.TemporaryDirectory() as workdir:
            (Path(workdir) / starter.name).write_text(text.replace(STARTER_SOURCE_LINE, local_source), encoding="utf-8")
            shutil.copy(REPO / "config" / "examples" / "secrets.yaml.example", Path(workdir) / "secrets.yaml")
            result = subprocess.run(
                [sys.executable, "-m", "esphome", "config", starter.name],
                capture_output=True,
                text=True,
                cwd=workdir,
                timeout=300,
                check=False,
            )
        output = result.stdout + result.stderr
        assert result.returncode == 0 and "Configuration is valid!" in output, f"{starter.name}:\n{output[-2000:]}"


# =============================================================================================
# Fixture cases
@case()
def sync_clock_is_accepted_on_a_register_heater_kind_and_false_everywhere():
    """`sync_clock: true` passes on a radiator, a towel dryer and a heater with a light (the HEATER_CLOCK capability of
    their rows); it is refused on a plain heater, a pilot-wire interface, a heat pump, another device and an entry
    with no declared kind, with a message that names the key and the kind to declare. `sync_clock: false`, and an
    entry without the key, pass on every kind and are returned untouched. (The fixtures reach the same rejections
    through `esphome config`.)"""
    from esphome.components.home_io_control import hub_validators as v

    heater = v.DEVICE_TYPE_OPTIONS["electrical_heater"]
    radiator = {"io_device_type": heater, "io_subtype": 1}
    dryer = {**radiator, "io_model": "towel_dryer"}
    with_light = {**radiator, "io_model": "heater_with_light"}
    plain = {"io_device_type": heater, "io_subtype": 0}
    pilot_wire = {**plain, "io_model": "pilot_wire_interface"}
    pump = {"io_device_type": v.DEVICE_TYPE_OPTIONS["heat_pump"]}
    water = {"io_device_type": v.DEVICE_TYPE_OPTIONS["domestic_hot_water"]}

    for kind in (radiator, dryer, with_light):
        cfg = {**kind, "sync_clock": True}
        assert climate_reading_keys(cfg) is cfg, kind
    for kind in (radiator, dryer, with_light, plain, pilot_wire, pump, water, {}):
        for cfg in ({**kind, "sync_clock": False}, dict(kind)):
            assert climate_reading_keys(cfg) is cfg, (kind, cfg)
    for kind in (plain, pilot_wire, pump, water, {}):
        expect_invalid(
            climate_reading_keys,
            {**kind, "sync_clock": True},
            "sync_clock needs io_device_type: electrical_heater, io_subtype: 1 and either no io_model",
        )


@case()
def the_time_source_and_the_clock_opt_in_generate_their_calls_only_where_declared():
    """With `time_id:` on the hub and `sync_clock: true` on one climate and one water heater entry, the generated code
    hands the time source to the hub (`set_time_source(...)`) and sets the opt-in on those two entities alone
    (`set_sync_clock(true)`, although the configuration has other entries of both platforms), and the water heater with
    a `clock_difference:` sensor asks to show it (`set_show_clock_difference(true)`); the same configuration without
    the `time:` entry, `time_id:`, `sync_clock:` and `clock_difference:` generates none of the calls."""
    import re
    import tempfile

    from esphome import yaml_util

    config = yaml_util.load_yaml(REPO / "config" / "tests" / "test-esp32-esp-idf.yaml")
    for platform in ("climate", "water_heater"):
        assert len(config[platform]) > 1, f"the configuration has {platform} entries without the key"
        assert sum(1 for entry in config[platform] if entry.get("sync_clock")) == 1, platform
    with tempfile.TemporaryDirectory() as workdir:
        main_cpp = generated_main_cpp(config, workdir)
    assert re.search(r"\bset_time_source\(test_time\);", main_cpp), "the time source is not handed to the hub"
    opt_ins = re.findall(r"\bset_sync_clock\(true\);", main_cpp)
    assert len(opt_ins) == 2, "one climate and one water heater ask for their clock"
    assert len(re.findall(r"\bset_show_clock_difference\(true\);", main_cpp)) == 1, "one water heater shows it"

    config = yaml_util.load_yaml(REPO / "config" / "tests" / "test-esp32-esp-idf.yaml")
    config.pop("time")
    config["home_io_control"].pop("time_id")
    for entry in (*config["climate"], *config["water_heater"]):
        entry.pop("sync_clock", None)
        entry.pop("clock_difference", None)
    with tempfile.TemporaryDirectory() as workdir:
        main_cpp = generated_main_cpp(config, workdir)
    assert "set_time_source" not in main_cpp and "set_sync_clock" not in main_cpp, "no time source, no calls"
    assert "set_show_clock_difference" not in main_cpp, "no time source, no clock difference"


# =============================================================================================


# === Zones (sensor_zones.py) ===

ZONED_UNIT_FLAT = {
    "name": "Heat pump",
    "io_device_id": "ABC123",
    "io_device_type": "heat_pump",
    "io_subtype": 1,
    "zone_temperature": {"name": "Zone temperature"},
    "zone_2_heating_target": {"name": "Zone 2 heating target"},
    "total_energy": {"name": "Total energy"},
}


@case("sensor_zones.convert_flat_zone_keys")
def the_older_zone_keys_become_a_zones_list_and_log_one_warning_that_shows_it():
    """The keys on the entry itself move into `zones:` by zone, the other keys stay, and one warning shows the list."""
    from esphome.components.home_io_control import sensor_zones

    written = dict(ZONED_UNIT_FLAT)
    with logged_messages(sensor_zones._LOGGER) as messages:
        converted = sensor_zones.convert_flat_zone_keys(written)
    assert written == ZONED_UNIT_FLAT, "the config as written is not changed"
    assert converted["zones"] == [
        {"zone": 1, "temperature": {"name": "Zone temperature"}},
        {"zone": 2, "heating_target": {"name": "Zone 2 heating target"}},
    ]
    assert "zone_temperature" not in converted and converted["total_energy"] == {"name": "Total energy"}
    assert len(messages) == 1, messages
    for part in ("'Heat pump'", "zone_temperature:, zone_2_heating_target:", "deprecated", "zones:", "- zone: 2",
                 "name: Zone 2 heating target"):
        assert part in messages[0], (part, messages[0])
    with logged_messages(sensor_zones._LOGGER) as messages:
        assert sensor_zones.convert_flat_zone_keys(converted) is converted
    assert not messages, "the new form logs nothing"


@case("sensor_zones.convert_flat_zone_keys", "sensor_zones._check_flat_keys_fit_the_kind")
def every_older_zone_key_is_refused_next_to_zones_and_on_a_kind_without_it():
    from esphome.components.home_io_control import sensor_zones

    boiler = {"io_device_id": "ABC123", "io_device_type": "heat_pump", "io_subtype": 2}
    keys = sensor_zones._flat_zone_keys()
    assert {"zone_temperature", "heating_target", "climate", "comfort_target_setting", "override",
            "zone_2_temperature", "zone_2_heating_target"} <= set(keys)
    assert "temperature" not in keys and "hot_water_target" not in keys
    for key, (zone, _) in keys.items():
        expect_invalid(sensor_zones.convert_flat_zone_keys, {**boiler, key: {}, "zones": []}, "both describe")
        expect_invalid(sensor_zones.convert_flat_zone_keys, {"io_device_id": "ABC123", key: {}}, f"{key} needs ")
        if zone > 1:
            expect_invalid(sensor_zones.convert_flat_zone_keys, {**boiler, key: {}}, f"{key} needs ")


@case()
def an_error_inside_a_moved_block_is_reported_at_the_key_the_user_wrote():
    """ESPHome shows the entry as written with the error at its path, so a path into the converted `zones:` would leave
    "expected a dictionary" without saying of what."""
    import esphome.config_validation as cv
    from esphome.components.home_io_control import sensor_zones

    schema = sensor_zones.accept_flat_zone_keys(
        cv.Schema(
            {cv.Required("zones"): [{cv.Required("zone"): int, cv.Optional("temperature"): {cv.Optional("name"): str}}]},
            extra=cv.ALLOW_EXTRA,
        )
    )
    kind = {"io_device_type": "heat_pump", "io_subtype": 1}

    def path_of(entry):
        try:
            schema({**kind, **entry})
        except cv.Invalid as err:
            return [str(part) for part in err.path]
        raise AssertionError("accepted")

    assert path_of({"zone_2_temperature": "text"}) == ["zone_2_temperature"]
    assert path_of({"zone_temperature": {"name": "a"}, "zone_2_temperature": {"name": 5}}) == [
        "zone_2_temperature",
        "name",
    ]
    assert path_of({"zones": [{"zone": 2, "temperature": "text"}]}) == ["zones", "0", "temperature"]


@case("sensor_zones.validate_zones")
def a_key_known_for_zone_1_only_is_refused_in_a_further_zone():
    """No kind of the table reaches this today; the mirror without a distance stands for the one that will."""
    from esphome.components.home_io_control import sensor_zones
    from esphome.components.home_io_control.device_tables import DEVICE_READINGS

    pump = {"io_device_type": 0x16, "io_subtype": 1,
            "zones": [{"zone": 1, "temperature": {}}, {"zone": 2, "temperature": {}}]}
    assert sensor_zones.validate_zones(pump) is pump
    entry = DEVICE_READINGS["ATLANTIC_ZONE_TEMPERATURE"]
    distance = entry.pop("zone_distance")
    try:
        expect_invalid(sensor_zones.validate_zones, pump, "temperature is only available in zone 1")
    finally:
        entry["zone_distance"] = distance


@case()
def the_blocks_of_a_zone_take_their_sub_device_from_the_block_the_item_or_the_entry():
    from esphome.components.home_io_control import sensor_zones

    config = sensor_zones.inherit_device_into_zones(
        {
            "device_id": "entry",
            "zones": [
                {"zone": 1, "temperature": {"name": "a"}, "heating_target": {"name": "b", "device_id": "own"}},
                {"zone": 2, "device_id": "item", "temperature": {"name": "c"}},
            ],
        }
    )
    first, second = config["zones"]
    assert first["temperature"]["device_id"] == "entry" and first["heating_target"]["device_id"] == "own"
    assert second["temperature"]["device_id"] == "item"
    assert "device_id" not in first and "device_id" not in second


@case()
def the_older_and_the_new_form_of_a_unit_generate_the_same_code():
    """Same names, same sub-device, same IDs and calls, so the entities and what they restored stay."""
    import tempfile

    from esphome import yaml_util

    def blocks(*names):
        return {name: {"name": f"Unit {name}"} for name in names}

    heat_pump = {"io_device_id": "ABC123", "io_device_type": "heat_pump", "io_subtype": 1, "name": "Heat pump"}
    boiler = {"io_device_id": "ABC124", "io_device_type": "heat_pump", "io_subtype": 2, "name": "Boiler",
              "device_id": "unit"}
    zone_keys = ("heating_target", "comfort_target_setting", "eco_target", "heating_mode", "override",
                 "override_target", "override_duration")
    flat = [
        {"platform": "home_io_control", **heat_pump, "zone_temperature": {"name": "Zone temperature"},
         "zone_2_temperature": {"name": "Zone 2 temperature"}},
        {"platform": "home_io_control", **boiler, **blocks(*zone_keys, "gas_total_energy"),
         "climate": {"name": "Zone"}},
    ]
    listed = [
        {"platform": "home_io_control", **heat_pump,
         "zones": [{"zone": 1, "temperature": {"name": "Zone temperature"}},
                   {"zone": 2, "temperature": {"name": "Zone 2 temperature"}}]},
        {"platform": "home_io_control", **boiler, **blocks("gas_total_energy"),
         "zones": [{"zone": 1, **blocks(*zone_keys), "climate": {"name": "Zone"}}]},
    ]

    generated = []
    for entries in (flat, listed):
        with tempfile.TemporaryDirectory() as workdir:
            board = yaml_util.load_yaml(REPO / "config" / "boards" / "heltec-v3.yaml")
            config = {
                **board,
                "esphome": {"name": "zones", "devices": [{"id": "unit", "name": "Unit", "relation": "via"}]},
                "wifi": {"ssid": "fixture", "password": "fixture-password"},
                "api": {},
                "home_io_control": {
                    **board["home_io_control"],
                    "node_id": "C0FFEE",
                    "system_key": "0123456789ABCDEF0123456789ABCDEF",
                },
                "sensor": entries,
            }
            main_cpp = generated_main_cpp(config, workdir)
            code = main_cpp[main_cpp.index("AUTO GENERATED CODE BEGIN"):]
            generated.append([line for line in code.splitlines() if not line.strip().startswith("//")])
    old, new = generated
    assert old == new, "\n".join(sorted(set(old) ^ set(new))[:20])
    text = "\n".join(new)
    for part in ("ReadingRef(home_io_control::DeviceReading::ATLANTIC_ZONE_TEMPERATURE, 2)",
                 "set_reading(home_io_control::DeviceReading::ATLANTIC_ZONE_TEMPERATURE)",
                 "DeviceReading::BOILER_HEATING_MODE"):
        assert part in text, part


def load_fixtures():
    """[(path, expected_error_or_None, covers)] for every fixture YAML (files starting with `_`
    are shared includes, not fixtures)."""
    fixtures = []
    for path in sorted(FIXTURES.glob("*/*.yaml")):
        if path.name.startswith("_"):
            continue
        lines = path.read_text(encoding="utf-8").splitlines()
        first = lines[0] if lines else ""
        if first == "# expect: valid":
            expected = None
        elif first.startswith("# expect-error: "):
            expected = first[len("# expect-error: "):]
        else:
            raise SystemExit(f"{path}: first line must be '# expect: valid' or '# expect-error: <text>'")
        covers = ()
        if len(lines) > 1 and lines[1].startswith("# covers: "):
            covers = tuple(c.strip() for c in lines[1][len("# covers: "):].split(","))
        if (expected is None) != (path.parent.name == "valid"):
            raise SystemExit(f"{path}: valid fixtures live in valid/, rejections in invalid/")
        fixtures.append((path, expected, covers))
    return fixtures


def run_fixture(fixture):
    path, expected, _ = fixture
    result = subprocess.run(
        [sys.executable, "-m", "esphome", "config", str(path)],
        capture_output=True,
        text=True,
        cwd=path.parent,
        timeout=120,
        check=False,
    )
    output = result.stdout + result.stderr
    if expected is None:
        if result.returncode != 0 or "Configuration is valid!" not in output:
            return f"expected valid, got exit {result.returncode}:\n{output[-2000:]}"
        return None
    if result.returncode == 0:
        return f"expected rejection containing {expected!r}, but the config validated"
    # ESPHome indents the message under its config path; compare on whitespace-normalised text.
    # The failing config is echoed back too, so an expected text must be message wording, never
    # a value that also appears in the YAML.
    if " ".join(expected.split()) not in " ".join(output.split()):
        return f"rejected, but without {expected!r}:\n{output[-2000:]}"
    return None


# =============================================================================================
# Coverage gate
# =============================================================================================


def raising_functions():
    """{`<module>.<top-level function>`} for every top-level function that raises cv.Invalid
    (a raise inside a nested function counts for its enclosing top-level function)."""
    found = set()
    for path in sorted(COMPONENT_DIR.glob("*.py")):
        tree = ast.parse(path.read_text(encoding="utf-8"))
        for node in tree.body:
            if not isinstance(node, (ast.FunctionDef, ast.AsyncFunctionDef)):
                continue
            for sub in ast.walk(node):
                if isinstance(sub, ast.Raise) and sub.exc is not None:
                    target = sub.exc.func if isinstance(sub.exc, ast.Call) else sub.exc
                    if isinstance(target, ast.Attribute) and target.attr == "Invalid":
                        found.add(f"{path.stem}.{node.name}")
    return found


# =============================================================================================


def main():
    import_component()
    failures = []
    claimed = set()  # every path some case says it covers, whether that case passed or not

    for name, fn, covers in UNIT_CASES:
        claimed.update(covers)
        try:
            fn()
        except Exception:  # noqa: BLE001 -- report every failing case, not just the first
            failures.append(f"unit {name}:\n{traceback.format_exc()}")

    fixtures = load_fixtures()
    with ThreadPoolExecutor(max_workers=os.cpu_count() or 4) as pool:
        for fixture, problem in zip(fixtures, pool.map(run_fixture, fixtures)):
            claimed.update(fixture[2])
            if problem is not None:
                failures.append(f"fixture {fixture[0].relative_to(FIXTURES)}: {problem}")

    # A path claimed only by a failing case is reported through that case's failure above.
    needed = raising_functions()
    unknown = claimed - needed
    if unknown:
        failures.append(f"covers names no function raising cv.Invalid: {sorted(unknown)}")
    uncovered = needed - claimed
    if uncovered:
        failures.append(
            "no case covers these rejection paths (add a unit case or an invalid/ fixture "
            f"with '# covers: <module>.<function>'): {sorted(uncovered)}"
        )

    total = len(UNIT_CASES) + len(fixtures) + 1
    if failures:
        for failure in failures:
            print(f"FAIL {failure}\n", file=sys.stderr)
        print(f"run_tests.py: {len(failures)} FAILED of {total}", file=sys.stderr)
        return 1
    print(f"run_tests.py: OK ({len(UNIT_CASES)} unit, {len(fixtures)} fixture, "
          f"{len(needed)} rejection paths covered)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
