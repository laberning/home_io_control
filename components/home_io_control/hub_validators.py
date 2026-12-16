## @file
## @brief Field validators and option tables for the ``home_io_control:`` hub block.
## @ingroup hioc_codegen
##
## Radio type, PA pin, TCXO voltage and FEM profile tables (``validate_radio_transport`` checks
## that an SPI radio has its chip-select pin and a Bridle co-processor its UART, ``validate_tx_power`` the
## per-radio power range, ``validate_fem`` a profile's required pins and TX-power ceiling; the UART speed and
## the 2.4 GHz one-way refusal of a Bridle co-processor are final-validation checks), the manufacturer
## table, and the validators for node IDs, system keys, device IDs, linked remotes and
## status-poll intervals that the hub schema and the platform modules share.
##
## MANUFACTURER_OPTIONS, PA_PIN_OPTIONS, TCXO_VOLTAGE_OPTIONS, FEM_TX_POWER_MAX_QUIET, MANAGEMENT_ACTIONS and
## HUB_EVENTS mirror C++ tables; the ``tests/sync/`` host tests and ``make yaml-emitter-sync`` read them from this file
## by name. The device-kind and capability tables (DEVICE_TYPE_OPTIONS, DEVICE_MODEL_OPTIONS, DEVICE_FEATURES,
## DEVICE_READINGS and the rest) live in device_tables.py, which this module re-exports.

import copy
import logging

import esphome.codegen as cg
import esphome.config_validation as cv
import esphome.final_validate as fv
from esphome.components.spi import CONF_SPI_ID
from esphome.const import (
    CONF_BAUD_RATE,
    CONF_CS_PIN,
    CONF_DEFAULT_TRANSITION_LENGTH,
    CONF_DEVICE_ID,
    CONF_ID,
    CONF_NAME,
    CONF_MODE,
    CONF_PLATFORM,
    CONF_PULLUP,
    CONF_RX_BUFFER_SIZE,
    CONF_RX_PIN,
    CONF_UART_ID,
    DEVICE_CLASS_AWNING,
    DEVICE_CLASS_BLIND,
    DEVICE_CLASS_CURTAIN,
    DEVICE_CLASS_DOOR,
    DEVICE_CLASS_GARAGE,
    DEVICE_CLASS_GATE,
    DEVICE_CLASS_SHADE,
    DEVICE_CLASS_SHUTTER,
    DEVICE_CLASS_WINDOW,
)

# The tables and lookups moved to device_tables.py (no ESPHome imports); re-exported here, where the codegen finds them.
from .device_tables import (  # noqa: F401
    DEVICE_FEATURES,
    DEVICE_MODEL_OPTIONS,
    DEVICE_READINGS,
    DEVICE_TYPE_MAX,
    DEVICE_TYPE_OPTIONS,
    EXPERIMENTAL_KINDS,
    FEATURES,
    LIGHT_KINDS,
    MIN_READING_POLL_INTERVAL_MS,
    NAMED_POSITION_FEATURES,
    READING_REMOVE_HINTS,
    SUBTYPE_MAIN_PARAMETER_ONLY,
    check_feature_name,
    device_features,
    device_models,
    device_type_name,
    kind_is_cover,
    kind_is_experimental,
    kind_is_light,
    type_offers_feature,
)
from .hub_names import (
    BRIDLE_DEFAULT_BAND,
    CONF_BRIDLE_BAND,
    CONF_BUSY_PIN,
    CONF_DIO0_PIN,
    CONF_DIO1_PIN,
    CONF_DIO4_PIN,
    CONF_FEM,
    CONF_FEM_EN_PIN,
    CONF_FEM_PA_PIN,
    CONF_IO_DEVICE_ID,
    CONF_ONEWAY_CONTROLLERS,
    CONF_RADIO_TYPE,
    CONF_RECOVER_ONEWAY_KEY,
    CONF_RST_PIN,
    CONF_TCXO_VOLTAGE,
    CONF_TX_POWER,
    CONF_VFEM_PIN,
    DEVICE_BOUND_DOMAINS,
    MIN_STATUS_POLL_INTERVAL_MS,
    MIN_DEVICE_READING_INTERVAL_MS,
    MIN_STATUS_REFRESH_INTERVAL_MS,
    home_io_control_ns,
)

_LOGGER = logging.getLogger(__name__)


PA_PIN_OPTIONS = {
    "BOOST": 0x80,
    "RFO": 0x00,
}

# `sx1276` and `sx1276_software` are the same chip with two drivers (ADR 0170): `sx1276` lets the chip's own
# io-homecontrol mode frame the characters, `sx1276_software` frames them in software.
RADIO_TYPE_OPTIONS = {
    "sx1276": "sx1276",
    "sx1276_software": "sx1276_software",
    "sx1262": "sx1262",
    "lr1121": "lr1121",
    "bridle": "bridle",
}

# Radio types whose chip sits on the SPI bus, so the hub registers as an SPI device for them and
# needs its chip-select pin. A radio reached some other way (`bridle`: a co-processor behind a
# UART) is left out of this set.
SPI_RADIO_TYPES = frozenset({"sx1276", "sx1276_software", "sx1262", "lr1121"})

# `bridle_band` values: the PHY profile asked of a Bridle co-processor.
BRIDLE_BANDS = ("io_2g4", "io_868")

# UART speeds a Bridle co-processor is spoken to at: the spec's 1 Mbaud by default, and the lower rates
# the spec allows a port to offer as a build option (both sides must be set to the same rate, which the
# protocol cannot negotiate, or the co-processor answers nothing).
BRIDLE_BAUD_RATE = 1000000
BRIDLE_REDUCED_BAUD_RATES = (115200, 230400, 460800, 921600)
BRIDLE_BAUD_RATES = (*BRIDLE_REDUCED_BAUD_RATES, BRIDLE_BAUD_RATE)
# The slowest link a 2.4 GHz band may use (Bridle specification section 2.1): another controller's wake train
# puts a frame on the air every millisecond, and each one reaches the hub as an rx_start and an rx_frame event,
# about 36 bytes, which 230400 baud cannot carry in a millisecond, so the co-processor's event queue overflows.
BRIDLE_802154_MIN_BAUD_RATE = 460800
# Receive buffer that holds a burst of frames between two loop() passes at 1 Mbaud (100 bytes/ms).
BRIDLE_MIN_RX_BUFFER = 1024

# Held-log lines a co-processor build keeps per exchange (mirrors TRACE_HELD_LINES in radio_bridle_trace.h and
# FRAME_LOG_OWN_HELD_LINES in log_frame.h; radio_bridle_trace.cpp checks the sum exactly at compile time). The
# trace's lines come on top of the frame log's own, which only a build with `-DIOHOME_FRAME_LOG` has.
BRIDLE_TRACE_HELD_LINES = 36
FRAME_LOG_OWN_HELD_LINES = 12
FRAME_LOG_BUILD_FLAG = "-DIOHOME_FRAME_LOG"

# The `tx_power` range of the SPI radios (unchanged) and of a co-processor (dBm, as the protocol's s8 and
# real 2.4 GHz radios allow; the co-processor clamps it to its radio and reports what it applied).
SPI_TX_POWER_RANGE = (0, 22)
SPI_TX_POWER_DEFAULT = 17
BRIDLE_TX_POWER_RANGE = (-40, 22)

# 0-based voltage enum shared verbatim by the SX1262 SetDIO3AsTCXOCtrl and LR1121 SetTcxoMode
# commands (0x00 = 1.6 V .. 0x07 = 3.3 V; Semtech SX1261/2 datasheet Table 13-35). Both drivers
# pass the generated integer straight through to the chip. The YAML strings ("1_8V" etc.) are
# unchanged, so this is not a user-visible config change. "NONE" (0xFF) is a sentinel for boards
# with a bare crystal instead of a TCXO: the driver skips the DIO3/TCXO programming entirely.
TCXO_VOLTAGE_OPTIONS = {
    "1_6V": 0x00,
    "1_7V": 0x01,
    "1_8V": 0x02,
    "2_2V": 0x03,
    "2_4V": 0x04,
    "2_7V": 0x05,
    "3_0V": 0x06,
    "3_3V": 0x07,
    "NONE": 0xFF,
}

# The TCXO voltage of an SPI radio that sets none: the chips' 1.8 V, validated the way a YAML value is.
TCXO_VOLTAGE_DEFAULT = cv.enum(TCXO_VOLTAGE_OPTIONS, upper=True)("1_8V")

# Which RF front-end part is fitted (ADR 0035). Part names, not board names -- board names
# belong to config/boards/heltec-v4-*.yaml. "Part", not "chip": gc1109/kct8103l are each a single
# bare FEM IC, but xy16p35 names an RF module with no single chip inside it independently
# identifiable as "the FEM chip" from anything published -- see FEM_REQUIRED_PINS' own comment and
# radio_interface.h's FemProfile doc block for the fuller explanation. Validated with cv.one_of
# (not cv.enum) so config[CONF_FEM] stays a plain string usable in ordinary Python comparisons in
# validate_fem() below; the mapping to the generated C++ enum happens explicitly in to_code(),
# same pattern as ONEWAY_COMMANDS.
FemProfile = home_io_control_ns.enum("FemProfile", is_class=True)
FEM_PROFILES = {
    "none": FemProfile.NONE,
    "gc1109": FemProfile.GC1109,      # Heltec WiFi LoRa 32 V4.2
    "kct8103l": FemProfile.KCT8103L,  # Heltec WiFi LoRa 32 V4.3 / V4 R8
    "xy16p35": FemProfile.XY16P35,    # LilyGO T-Beam 1W SX1262
}

# Config keys a `fem:` profile actually drives. Every profile requires vfem_pin (the FEM/module
# power enable) and fem_pa_pin (the mode pin whose active-during-TX level is profile-dependent --
# see FemProfile's own doc comment in radio_interface.h). fem_en_pin (CSD, a secondary chip-enable
# some front-end parts expose) is required only where the part actually has one: GC1109 and
# KCT8103L do, XY16P35 does not (LilyGO's own datasheet names only "LDO EN" and "LNA Ctrl" --
# no third pin).
# `fem:` never supplies the GPIO numbers themselves; those always come from the board's own
# config/boards/*.yaml, exactly like every other radio pin in this schema.
FEM_REQUIRED_PINS = {
    "gc1109": (CONF_VFEM_PIN, CONF_FEM_EN_PIN, CONF_FEM_PA_PIN),
    "kct8103l": (CONF_VFEM_PIN, CONF_FEM_EN_PIN, CONF_FEM_PA_PIN),
    "xy16p35": (CONF_VFEM_PIN, CONF_FEM_PA_PIN),
}

# Highest tx_power setting whose estimated antenna-port power still stays at or under the
# 868 MHz SRD ERP limit (+14 dBm); validate_fem() warns on anything above it. Derived from the
# same low-drive net-gain figures as SX1262_FEM_GAIN_*_DB in radio_sx1262.cpp (GC1109 ~+11 dB ->
# 14 dBm at tx_power 3, 15 dBm at 4; KCT8103L ~+13 dB -> 14 dBm at tx_power 1, 15 dBm at 2;
# XY16P35 ~+14 dB (measured; the PA's own nominal spec is +12dB) -> 14 dBm at tx_power 0, 15 dBm
# at 1). Kept here by hand since Python and C++ share no header; the driver's own boot-time
# ESP_LOGW carries the authoritative per-tx_power estimate and its uncertainty.
FEM_TX_POWER_MAX_QUIET = {
    "gc1109": 3,
    "kct8103l": 1,
    "xy16p35": 0,
}


# Keys that belong to a chip on the SPI bus (or to a front-end around one) and mean nothing to a
# co-processor behind a UART. `pa_pin` and `fem` carry schema defaults, so only the keys without
# one can be rejected by their presence.
_BRIDLE_REJECTED_KEYS = (CONF_CS_PIN, CONF_BUSY_PIN, CONF_DIO0_PIN, CONF_DIO1_PIN, CONF_DIO4_PIN, CONF_TCXO_VOLTAGE)


def validate_radio_transport(config):
    """Require the keys of the way the radio is reached. The schema takes them all as optional
    (``spi.spi_device_schema(False, ...)``, ``uart_id``) so that the requirement follows
    ``radio_type`` here, in one place, rather than being hard-wired into the schema for every radio.

    An SPI radio needs its chip-select pin and its reset pin. A Bridle co-processor needs the UART it
    is wired to and takes none of the chip keys; its reset line is optional, because the host can ask
    it to answer over the UART alone.
    """
    radio_type = config[CONF_RADIO_TYPE]
    if radio_type in SPI_RADIO_TYPES:
        if CONF_UART_ID in config:
            raise cv.Invalid(
                f"uart_id: only applies to radio_type: bridle, not {radio_type}", path=[CONF_UART_ID]
            )
        if CONF_CS_PIN not in config:
            raise cv.Invalid(
                f"radio_type: {radio_type} is an SPI radio and needs cs_pin: (its chip-select GPIO); "
                "a board package in config/boards/ sets it for you",
                path=[CONF_CS_PIN],
            )
        if CONF_RST_PIN not in config:
            raise cv.Invalid(
                f"radio_type: {radio_type} needs rst_pin: (the GPIO wired to the chip's reset input); "
                "a board package in config/boards/ sets it for you",
                path=[CONF_RST_PIN],
            )
        config.setdefault(CONF_TCXO_VOLTAGE, TCXO_VOLTAGE_DEFAULT)
        return config

    if CONF_UART_ID not in config:
        raise cv.Invalid(
            "radio_type: bridle needs uart_id: (the uart: block the co-processor is wired to)",
            path=[CONF_UART_ID],
        )
    for key in _BRIDLE_REJECTED_KEYS:
        if key in config:
            raise cv.Invalid(
                f"{key}: does not apply to radio_type: bridle -- the radio is a co-processor behind "
                "the UART, and its board settings belong to its firmware",
                path=[key],
            )
    # spi_device_schema() generates an spi_id whatever the radio; without an spi: bus it would fail
    # validation, and a UART radio registers no SPI device.
    config.pop(CONF_SPI_ID, None)
    return config


def validate_tx_power(config):
    """Give ``tx_power`` its per-radio default and range. The SPI radios keep their 0..22 range and
    default 17 (a PA setting whose meaning differs per chip); a co-processor takes any dBm value the
    protocol allows and, when it is unset, leaves the power to the radio, which knows its own
    maximum. Runs before ``validate_fem``, which reads the filled-in value."""
    radio_type = config[CONF_RADIO_TYPE]
    if radio_type not in SPI_RADIO_TYPES:
        return config
    power = config.get(CONF_TX_POWER, SPI_TX_POWER_DEFAULT)
    low, high = SPI_TX_POWER_RANGE
    if not low <= power <= high:
        raise cv.Invalid(
            f"tx_power: {power} is outside {low}..{high} for radio_type: {radio_type}", path=[CONF_TX_POWER]
        )
    config[CONF_TX_POWER] = power
    return config


def final_validate_bridle_uart(config):
    """Check the UART a Bridle co-processor is wired to, which only the whole config can show:
    a rate the co-processor can be built for (1 Mbaud unless it is built for a lower one), at least
    BRIDLE_802154_MIN_BAUD_RATE for the 2.4 GHz band, and a receive buffer that holds the frames of a
    burst between two loop() passes. A `rx_pin` without a pull-up only gets a warning: an external pull-up
    resistor is invisible to the config."""
    if config[CONF_RADIO_TYPE] != "bridle":
        return config
    full_config = fv.full_config.get()
    uart_path = full_config.get_path_for_id(config[CONF_UART_ID])[:-1]
    uart_config = full_config.get_config_for_path(uart_path)
    baud = uart_config[CONF_BAUD_RATE]
    if baud not in BRIDLE_BAUD_RATES:
        raise cv.Invalid(
            f"the UART for radio_type: bridle must run at {BRIDLE_BAUD_RATE} baud (or "
            f"one of {', '.join(str(rate) for rate in BRIDLE_REDUCED_BAUD_RATES)} for a co-processor built "
            f"for it), not {baud}",
            path=[CONF_UART_ID],
        )
    if config.get(CONF_BRIDLE_BAND, BRIDLE_DEFAULT_BAND) == "io_2g4" and baud < BRIDLE_802154_MIN_BAUD_RATE:
        raise cv.Invalid(
            f"bridle_band io_2g4 needs the UART at {BRIDLE_802154_MIN_BAUD_RATE} baud or more, not {baud}: "
            "another controller's wake train sends a frame every millisecond, and a slower link cannot pass "
            "them on, so the co-processor drops frames",
            path=[CONF_UART_ID],
        )
    if baud != BRIDLE_BAUD_RATE:
        _LOGGER.warning(
            "uart at %d baud: the Bridle co-processor must be built for that speed, or it answers nothing",
            baud,
        )
    rx_pin = uart_config.get(CONF_RX_PIN)
    if rx_pin is not None and not rx_pin.get(CONF_MODE, {}).get(CONF_PULLUP, False):
        _LOGGER.warning(
            "uart rx_pin without a pull-up: the co-processor's TX pin floats while it resets or boots, and a "
            "floating line reads as noise bytes (Bridle specification section 2.1). Set the pin as "
            "`rx_pin: {number: %s, mode: {input: true, pullup: true}}`. A pull-up that an earlier build set "
            "survives an OTA update, so power-cycle the board after the change",
            rx_pin.get("number"),
        )
    if uart_config.get(CONF_RX_BUFFER_SIZE, 0) < BRIDLE_MIN_RX_BUFFER:
        _LOGGER.warning(
            "uart rx_buffer_size below %d bytes: at %d baud a loop() pass can leave more than that "
            "unread, and frames are lost. Set rx_buffer_size: %d on the uart",
            BRIDLE_MIN_RX_BUFFER,
            baud,
            BRIDLE_MIN_RX_BUFFER,
        )
    return config


def final_validate_no_oneway_on_io_2g4(config):
    """Refuse one-way transmit on the 2.4 GHz band.

    No one-way frame has ever been seen on 2.4 GHz, so `oneway_controllers:` and
    `recover_oneway_key:` would transmit frames no receiver there is known to act on. A clear
    configuration error is better than a command that silently does nothing. Receiving one-way
    frames (`linked_remotes:`, `exposed_senders:`) stays allowed.
    """
    if config[CONF_RADIO_TYPE] != "bridle" or config.get(CONF_BRIDLE_BAND, BRIDLE_DEFAULT_BAND) != "io_2g4":
        return config
    for key in (CONF_ONEWAY_CONTROLLERS, CONF_RECOVER_ONEWAY_KEY):
        if config.get(key):
            raise cv.Invalid(
                f"{key}: is not available with bridle_band io_2g4: one-way frames have never been seen "
                "on 2.4 GHz, so a one-way command would go out and nothing would act on it. "
                "Remove it, or use a 868 MHz radio for one-way devices",
                path=[key],
            )
    return config


def bridle_held_log_lines(frame_log_enabled):
    """The `IOHOME_HELD_LOG_LINES` a co-processor build needs: the trace's lines of one exchange, and the frame log's
    own when the build has the frame log (the hold buffer is shared; log_frame.h, radio_bridle_trace.h)."""
    return BRIDLE_TRACE_HELD_LINES + (FRAME_LOG_OWN_HELD_LINES if frame_log_enabled else 0)


def validate_fem(config):
    """Cross-key validation for `fem:` (ADR 0035): which front-end part's control behaviour the
    SX1262 driver applies to fem_pa_pin (and, for the two parts that have one, fem_en_pin), never
    which GPIO numbers to use for them -- those are always the board package's job, the same as
    every other radio pin. Requires radio_type: sx1262 (the raw FEM pins are silently ignored on
    every other chip -- select_and_construct_radio_() only ever hands them to RadioSX1262 -- so a
    mismatched radio_type would configure hardware the driver never drives), and that every pin
    this profile's behaviour needs is actually present, naming exactly which is missing rather
    than leaving the driver to silently no-op on a null pin. Also warns when tx_power looks likely
    to push this FEM's antenna-port power over a typical 868 MHz SRD limit -- radio_sx1262.cpp's
    own init() logs the actual per-part estimate this warning can only gesture at without knowing
    the front-end part's exact gain table here too.
    """
    profile = config[CONF_FEM]
    if profile == "none":
        return config

    if config[CONF_RADIO_TYPE] != "sx1262":
        raise cv.Invalid(
            f"fem: {profile} requires radio_type: sx1262 -- the front-end module pins are only "
            "wired to the SX1262 driver"
        )

    missing = [key for key in FEM_REQUIRED_PINS[profile] if key not in config]
    if missing:
        raise cv.Invalid(
            f"fem: {profile} requires {', '.join(missing)} to be set -- see "
            "docs/hardware.md#front-end-module-fem-support for what your board needs"
        )

    if config[CONF_TX_POWER] > FEM_TX_POWER_MAX_QUIET[profile]:
        _LOGGER.warning(
            "fem: %s together with tx_power: %d -- a front-end module turns tx_power into a "
            "much larger antenna-port power than the bare SX1262 would radiate, and at this "
            "setting the estimate is likely over a typical 868 MHz SRD ERP limit (+14 dBm). The "
            "driver logs its own per-profile estimate (and its uncertainty) at boot -- check it, "
            "and prefer tx_power: %d or lower (what this profile's own board package ships) "
            "until you have measured the actual radiated power for your board",
            profile,
            config[CONF_TX_POWER],
            FEM_TX_POWER_MAX_QUIET[profile],
        )

    return config


# The Home Assistant device class a cover of each declared kind gets when its YAML sets no
# `device_class:` (cover.py injects it; an explicit value, including "", wins). Python-only: no C++
# code reads a device class. A kind whose class would be a guess has no entry.
DEFAULT_COVER_DEVICE_CLASS = {
    "garage_opener": DEVICE_CLASS_GARAGE,
    "gate_opener": DEVICE_CLASS_GATE,
    "rolling_door_opener": DEVICE_CLASS_DOOR,
    "window_opener": DEVICE_CLASS_WINDOW,
    "sliding_window": DEVICE_CLASS_WINDOW,
    "roller_shutter": DEVICE_CLASS_SHUTTER,
    "dual_roller_shutter": DEVICE_CLASS_SHUTTER,
    "swinging_shutter": DEVICE_CLASS_SHUTTER,
    "interior_venetian_blind": DEVICE_CLASS_BLIND,
    "exterior_venetian_blind": DEVICE_CLASS_BLIND,
    "louvre_blind": DEVICE_CLASS_BLIND,
    "vertical_interior_blind": DEVICE_CLASS_SHADE,
    "curtain_track": DEVICE_CLASS_CURTAIN,
    "horizontal_awning": DEVICE_CLASS_AWNING,
    "vertical_exterior_awning": DEVICE_CLASS_AWNING,
}


def default_cover_device_class(device_type):
    """The Home Assistant device class a cover of @p device_type gets when it sets no `device_class:`, or None.

    One rule for the two-way cover (cover.py) and the one-way cover of an identity (oneway_controllers.py).
    """
    return DEFAULT_COVER_DEVICE_CLASS.get(device_type_name(device_type))




# ESPHome's light_schema() defaults to a 1 s transition, which fades a brightness change client-side by
# calling write_state() repeatedly over that window. Here each write_state() is a radio exchange (about
# 300 ms), so a fade becomes a stream of superseding commands, and each device reply can restart it: on real
# hardware (the Izymo dimmer) it looped indefinitely. Every brightness light of this component extends its
# schema with this, so changes apply at once unless the YAML asks for a fade.
INSTANT_LIGHT_TRANSITION = {
    cv.Optional(CONF_DEFAULT_TRANSITION_LENGTH, default="0s"): cv.positive_time_period_milliseconds
}




# Device-type names that were renamed. Each maps to the message the validator raises, so a config
# that still uses one fails with the name to switch to rather than a generic "unknown name".
RENAMED_DEVICE_TYPES = {
    "screen": (
        "device type 'screen' no longer exists: type 11 is a secure configuration device, not an "
        "actuator. Use the type Scan Paired Devices reports for your device, usually "
        "'vertical_exterior_awning' or 'vertical_interior_blind'"
    ),
    "blind": "device type 'blind' was renamed: use 'vertical_interior_blind' instead",
    "venetian_blind": "device type 'venetian_blind' was renamed: use 'interior_venetian_blind' instead",
    "awning": "device type 'awning' was renamed: use 'vertical_exterior_awning' instead",
    "dual_shutter": "device type 'dual_shutter' was renamed: use 'dual_roller_shutter' instead",
    "external_venetian_blind": (
        "device type 'external_venetian_blind' was renamed: use 'exterior_venetian_blind' instead"
    ),
}


# Mirrors proto_constants.h's MANUFACTURER_* constants (IO-Homecontrol alliance-assigned IDs) --
# lowercased versions of those constant names, so a name typo'd here is easy to spot against the
# C++ source. Not every possible byte has a name (MANUFACTURER_ID_MAX=12); an identity whose real
# manufacturer isn't in this table still works via the raw-integer escape hatch every caller of
# _resolve_named_or_raw_token() below shares.
MANUFACTURER_OPTIONS = {
    "velux": 0x01,
    "somfy": 0x02,
    "honeywell": 0x03,
    "hormann": 0x04,
    "assa_abloy": 0x05,
    "niko": 0x06,
    "window_master": 0x07,
    "renson": 0x08,
    "ciat": 0x09,
    "secuyou": 0x0A,
    "overkiz": 0x0B,
    "atlantic_group": 0x0C,
}

# Manufacturers for which oneway_controller.h's ONEWAY_WIRE_PROFILES has a real 1W wire profile, by their
# MANUFACTURER_OPTIONS name. tests/sync/oneway_wire_profile_sync_test.cpp checks this tuple against that
# table. Literals only: the sync test parses this file and reads no expressions.
ONEWAY_WIRE_PROFILE_MANUFACTURER_NAMES = ("somfy", "velux")
ONEWAY_WIRE_PROFILE_MANUFACTURERS = {MANUFACTURER_OPTIONS[name] for name in ONEWAY_WIRE_PROFILE_MANUFACTURER_NAMES}


def _resolve_named_or_raw_token(token, options, max_value=0xFF):
    """Resolve a lowercase, stripped token (a name from `options`, or a raw int/hex string) to
    an integer 0-`max_value`.

    Shared "named value, else raw integer" acceptance rule: validate_device_type()/
    validate_linked_remote_entry() (DEVICE_TYPE_OPTIONS) and validate_manufacturer()
    (MANUFACTURER_OPTIONS) are the same shape of small, protocol-defined enum with an escape
    hatch for values this project hasn't named yet, so the lookup lives here once.
    @raises ValueError if token is neither a known name nor a parseable integer.
    @raises cv.Invalid if token parses as an integer but is out of range.
    """
    if token in options:
        return options[token]
    return cv.int_range(min=0, max=max_value)(int(token, 0))


def _resolve_device_type_token(token):
    """Resolve a lowercase, stripped device-type token (name or raw int/hex string) to 0-1023.

    Single source of truth for the "named value from DEVICE_TYPE_OPTIONS, else raw integer"
    acceptance rule shared by validate_device_type() (io_device_type) and
    validate_linked_remote_entry() (the class:<device_type> linked-remotes form) — both accept
    the exact same set of device-type spellings, so the lookup lives here once.
    @raises ValueError if token is neither a known name nor a parseable integer.
    @raises cv.Invalid if token is a renamed device-type name (naming the new one), or parses as an
    integer but is out of range 0-1023.
    """
    if token in RENAMED_DEVICE_TYPES:
        raise cv.Invalid(RENAMED_DEVICE_TYPES[token])
    return _resolve_named_or_raw_token(token, DEVICE_TYPE_OPTIONS, DEVICE_TYPE_MAX)


def validate_device_type(value):
    """Validate io_device_type as a named string or integer 0-1023."""
    if isinstance(value, int):
        return cv.int_range(min=0, max=DEVICE_TYPE_MAX)(value)

    if isinstance(value, str):
        normalized = cv.string_strict(value).strip().lower()
        try:
            return _resolve_device_type_token(normalized)
        except ValueError as err:
            raise cv.Invalid(
                "Device type must be a known name or an integer in the range 0..1023 (for example 0x11)"
            ) from err

    raise cv.Invalid(
        "Device type must be a known name or an integer in the range 0..1023"
    )


def validate_manufacturer(value):
    """Validate manufacturer as a named string (MANUFACTURER_OPTIONS) or integer 0-255.

    Mirrors validate_device_type() exactly (same "name, else raw integer" shape via
    _resolve_named_or_raw_token()) — a manufacturer ID is the same kind of small,
    protocol-defined enum, it just has no linked_remotes-style second caller.
    """
    if isinstance(value, int):
        return cv.int_range(min=0, max=0xFF)(value)

    if isinstance(value, str):
        normalized = cv.string_strict(value).strip().lower()
        try:
            return _resolve_named_or_raw_token(normalized, MANUFACTURER_OPTIONS)
        except ValueError as err:
            raise cv.Invalid(
                "manufacturer must be a known name or an integer in the range 0..255 (for example 0x02)"
            ) from err

    raise cv.Invalid("manufacturer must be a known name or an integer in the range 0..255")


def device_type_expression(value):
    """Generate a C++ static_cast expression for a validated device type."""
    return cg.RawExpression(
        f"static_cast<esphome::home_io_control::DeviceType>(0x{value:02X})"
    )


def device_model_expression(value):
    """Generate a C++ static_cast expression for a validated DEVICE_MODEL_OPTIONS value."""
    return cg.RawExpression(f"static_cast<esphome::home_io_control::DeviceModel>({value})")


def validate_device_model_name(value):
    """Validate io_model as one of the DEVICE_MODEL_OPTIONS names (lowercase).

    Whether the declared io_device_type / io_subtype offers the model is
    platform_common.validate_device_model()'s job: it needs the whole entry.
    """
    normalized = cv.string_strict(value).strip().lower()
    if normalized not in DEVICE_MODEL_OPTIONS:
        raise cv.Invalid(
            f"Unknown io_model '{value}'; known models: {', '.join(sorted(DEVICE_MODEL_OPTIONS))}"
        )
    return normalized


def validate_node_id(value):
    """Validate node_id as exactly 6 hex characters (3 bytes)."""
    value = cv.string_strict(value).upper()
    if len(value) != 6:
        raise cv.Invalid("Node ID must be exactly 6 hex characters (3 bytes)")
    try:
        int(value, 16)
    except ValueError:
        raise cv.Invalid("Node ID must be valid hexadecimal")
    return value


def validate_system_key(value):
    """Validate system_key as exactly 32 hex characters (16 bytes)."""
    value = cv.string_strict(value).upper()
    if len(value) != 32:
        raise cv.Invalid("System key must be exactly 32 hex characters (16 bytes)")
    try:
        int(value, 16)
    except ValueError:
        raise cv.Invalid("System key must be valid hexadecimal")
    return value


# The system key as a schema takes it: validated, and masked by `esphome config` and the dashboard (cv.sensitive).
# ESPHome before 2026.6.0 has no cv.sensitive; there the plain validator stands in, so the component's modules still
# import and the hub schema's version check (MIN_ESPHOME_VERSION) reports the minimum instead of an AttributeError.
validate_sensitive_system_key = (
    cv.sensitive(validate_system_key) if hasattr(cv, "sensitive") else validate_system_key
)


def declared_device_entries(full_config):
    """Yield (domain, entry, owner name) for every `platform: home_io_control` entry of a device-bound domain.

    The domains in DEVICE_BOUND_DOMAINS are shared with every other component that provides such a platform, and
    those entries have nothing to do with this component, so only ours are yielded. The owner name (the entry's
    name, else its ID) is what a whole-YAML check prints to point at the entry.
    """
    for domain in DEVICE_BOUND_DOMAINS:
        for entry in full_config.get(domain, []):
            if not isinstance(entry, dict) or entry.get(CONF_PLATFORM) != "home_io_control":
                continue
            yield domain, entry, entry.get(CONF_NAME) or entry.get(CONF_ID) or "<unnamed>"


def validate_device_id(value):
    """Validate io_device_id as exactly 6 hex characters (3 bytes)."""
    value = cv.string_strict(value).upper()
    if len(value) != 6:
        raise cv.Invalid("Device ID must be exactly 6 hex characters (3 bytes)")
    try:
        int(value, 16)
    except ValueError:
        raise cv.Invalid("Device ID must be valid hexadecimal")
    return value


def inherit_esphome_device(companion_config, parent_config):
    """Group a companion entity under its parent entity's ESPHome sub-device (YAML `device_id:`),
    unless the companion names its own.

    Lives here, a leaf module, so any platform module can import it without the whole
    platform-schema module; platform_common.py re-exports it for the platform files.

    A companion's config (a diagnostic sensor, a cover command button, a water heater's energy
    sensor, the heater's night light, ...) comes from its own entity schema, which has no
    `device_id:` default, so without this it would land on ESPHome's main device. A companion the
    user configures as a nested schema may set `device_id:` itself; that choice is kept.
    esphome.core.entity_helpers.setup_entity() reads the key with `config.get(CONF_DEVICE_ID)`, a
    truthiness check, so a parent without a sub-device leaves the key absent rather than None.

    Deliberately not called anywhere for the hub-level dynamic entities (1W identity buttons/
    sensors, the arming switches, LR1121 firmware controls, tuning numbers/selects): none of their
    parent configs carry a `device_id:` schema slot, since those entities aren't attached to a
    single cover/light/switch/lock to inherit one from. `device_id:` grouping is scoped to the
    device-bound platforms; hub-level entities always live on ESPHome's main device.

    Companions the user declares as nested blocks of the parent get the sub-device earlier, in
    validation, from inherit_device_into_nested(): their entity schema's duplicate-name check has
    to see it. This function serves the companions the code generates.
    """
    if CONF_DEVICE_ID in companion_config:
        return companion_config
    if (esphome_device_id := parent_config.get(CONF_DEVICE_ID)) is not None:
        companion_config[CONF_DEVICE_ID] = esphome_device_id
    return companion_config


def inherit_device_into_nested(keys):
    """Pre-validator factory: give the nested companion blocks `keys` of a platform entry its sub-device.

    Each of `keys` whose raw value is a mapping without a `device_id:` of its own gets a copy of the
    parent's raw `device_id:` (the sub-device's id string; ESPHome's `use_id` resolves it later, as for
    any entity). It runs first in the platform's `cv.All`, before the nested entity schemas and their
    duplicate-name check, which counts a name once per sub-device: a nested block checked without its
    parent's sub-device would collide with the same-named block of a parent on another sub-device, and
    miss a real duplicate on one sub-device. A block's own `device_id:` wins. A parent without a
    `device_id:` and a value that is not a mapping leave the config unchanged; it raises nothing.
    The raw config is copied, never changed in place.
    """

    def validator(config):
        parent_device = config.get(CONF_DEVICE_ID)
        if parent_device is None:
            return config
        result = copy.copy(config)
        for key in keys:
            block = config.get(key)
            if isinstance(block, dict) and CONF_DEVICE_ID not in block:
                block = copy.copy(block)
                block[CONF_DEVICE_ID] = parent_device
                result[key] = block
        return result

    return validator


def validate_linked_remote_entry(value):
    """Validate a linked_remotes entry: either a device ID or 'class:<device_type>'.

    The class form matches how 1W remotes address a typed broadcast (e.g. "all awnings")
    rather than a single node, so one entry can cover many same-type devices without
    enumerating each one. Shares _resolve_device_type_token() with validate_device_type()
    so a type without a named YAML alias yet (e.g. discovered via pairing) can still be
    class-linked. Normalized to 'class:0x<HH>' (uppercase hex) so wire_device_binding() can
    parse the type directly without a second DEVICE_TYPE_OPTIONS lookup; bare device IDs are
    validated exactly as before and behave identically.
    """
    if isinstance(value, str) and value.lower().startswith("class:"):
        type_token = value.split(":", 1)[1].strip().lower()
        try:
            type_value = _resolve_device_type_token(type_token)
        except ValueError as err:
            raise cv.Invalid(
                f"Unknown device class '{type_token}' in linked_remotes; expected one of: "
                + ", ".join(sorted(DEVICE_TYPE_OPTIONS))
                + ", or a raw integer such as 0x14"
            ) from err
        return f"class:0x{type_value:02X}"
    return validate_device_id(value)


def _validate_min_interval(value, minimum_ms, key):
    """Parse a time period and reject anything shorter than minimum_ms, naming the key."""
    value = cv.positive_time_period_milliseconds(value)
    if value.total_milliseconds < minimum_ms:
        raise cv.Invalid(f"{key} must be at least {minimum_ms}ms")
    return value


def validate_status_poll_interval(value):
    """Validate status_poll_interval is at least MIN_STATUS_POLL_INTERVAL_MS."""
    return _validate_min_interval(
        value, MIN_STATUS_POLL_INTERVAL_MS, "status_poll_interval"
    )


def validate_reading_poll_interval(reading_name):
    """Return the validator of a reading's poll interval key: its `opt_in_key` and floor in DEVICE_READINGS."""
    row = DEVICE_READINGS[reading_name]
    key = row["opt_in_key"]
    minimum_ms = row["min_interval_ms"]

    def validate(value):
        return _validate_min_interval(value, minimum_ms, key)

    return validate


def reading_poll_interval_schema(platform):
    """The optional poll interval keys of a platform's scheduled readings, from the DEVICE_READINGS rows."""
    return {
        cv.Optional(row["opt_in_key"]): validate_reading_poll_interval(name)
        for name, row in DEVICE_READINGS.items()
        if row["platform"] == platform and "min_interval_ms" in row
    }


def validate_device_reading_interval(value):
    """Validate a data-object reading's update_interval is at least MIN_DEVICE_READING_INTERVAL_MS."""
    return _validate_min_interval(
        value, MIN_DEVICE_READING_INTERVAL_MS, "update_interval"
    )


def validate_status_refresh_interval(value):
    """Validate status_refresh_interval is at least MIN_STATUS_REFRESH_INTERVAL_MS."""
    return _validate_min_interval(
        value, MIN_STATUS_REFRESH_INTERVAL_MS, "status_refresh_interval"
    )


# === Management actions and hub events (mirrors of the C++ tables) ===
#
# Every management action of ManagementActions::actions() (management_actions.cpp), in table order: the action's name,
# its argument names (each a string, in the order the operation takes them) and whether Home Assistant is offered it
# only with `diagnostic_probes: true`. hub_automations.py registers one automation action per row. One row per line,
# literals only: tests/sync/management_actions_sync_test.cpp parses this file and reads no expressions.
MANAGEMENT_ACTIONS = {
    "rename_device": (("device_id", "new_name"), False),
    "identify_device": (("device_id",), False),
    "identify_device_for": (("device_id", "seconds"), False),
    "force_open_device": (("device_id",), False),
    "scan_paired_devices": ((), False),
    "oneway_set_position": (("controller_id", "position"), False),
    "oneway_set_tilt": (("controller_id", "tilt"), False),
    "oneway_set_position_and_tilt": (("controller_id", "position", "tilt"), False),
    "oneway_remove_controller": (("controller_id",), False),
    "oneway_set_sequence": (("controller_id", "sequence", "allow_lower"), False),
    "heating_control": (("device_id", "function", "value"), False),
    "pair_device": (("device_id",), False),
    "pull_key": (("controller_id",), False),
    "set_position_automatic": (("device_id", "position"), False),
    "set_favorite_position": (("device_id", "position"), False),
    "clear_favorite_position": (("device_id",), False),
    "open_in_rain_device": (("device_id",), False),
    "set_away_from_until": (("device_id", "from", "until"), False),
    "probe_device": (("device_id", "probe", "index"), True),
    "probe_sweep": (("device_id", "probe", "first_index", "last_index"), True),
}

# The hub's triggers (HUB_TRIGGER_ROWS in automation.h): the YAML key, the C++ event kind and the event fields handed to
# the automation as named variables besides `data`. The trigger class is the kind's name in camel case plus "Trigger".
HUB_EVENTS = {
    "on_action_result": ("ACTION_RESULT", ("action", "device_id", "success")),
    "on_sender_event": ("SENDER_EVENT", ("remote_id", "intent")),
}

# The named variables that are booleans; every other one is a string. Python only: the C++ trigger class fixes the type.
BOOLEAN_EVENT_VARIABLES = frozenset({"success"})
