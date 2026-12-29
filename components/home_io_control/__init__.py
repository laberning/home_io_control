## @file
## @brief ESPHome hub schema and code generation for Home IO Control.
## @ingroup hioc_codegen
##
## Defines the top-level ``home_io_control:`` schema (CONFIG_SCHEMA, FINAL_VALIDATE_SCHEMA)
## and the hub's to_code(). The parts it composes live in leaf modules that never import
## this file: hub_names.py (YAML keys, C++ handles), hub_validators.py (option tables and
## field validators), hub_automations.py (the management actions and the two triggers as ESPHome automations),
## oneway_controllers.py, hub_entities.py and lr1121_update_codegen.py.
## ESPHome requires the component's schema, to_code() and metadata to live here.

import esphome.codegen as cg
import esphome.config_validation as cv
from esphome import pins
from esphome.components import spi, uart
from esphome.components import time as time_component
from esphome.const import CONF_BUILD_FLAGS, CONF_ESPHOME, CONF_ID, CONF_UART_ID
from esphome.core import CORE

from . import tuning as tuning_module
from .hub_names import (
    CONF_ACCEPT_FOREIGN_PAIRING,
    CONF_ACCEPT_FOREIGN_PAIRING_SWITCH_ID,
    BRIDLE_DEFAULT_BAND,
    CONF_BRIDLE_BAND,
    CONF_BRIDLE_TRACE,
    CONF_BUSY_PIN,
    CONF_DIAGNOSTIC_PROBES,
    CONF_DIO0_PIN,
    CONF_DIO1_PIN,
    CONF_DIO4_PIN,
    CONF_DISCOVER_AND_PAIR_BUTTON,
    CONF_DRIVES,
    CONF_EXPOSED_SENDERS,
    CONF_FEM,
    CONF_FEM_EN_PIN,
    CONF_FEM_PA_PIN,
    CONF_COPROCESSOR_FIRMWARE_UPDATE,
    CONF_LR1121_FIRMWARE_UPDATE,
    CONF_NODE_ID,
    CONF_ONEWAY_CONTROLLERS,
    CONF_PA_PIN,
    CONF_RADIO_TYPE,
    CONF_RECOVER_ONEWAY_KEY,
    CONF_RECOVER_ONEWAY_KEY_SWITCH_ID,
    CONF_RST_PIN,
    CONF_SCAN_PAIRED_DEVICES_BUTTON,
    CONF_SYSTEM_KEY,
    CONF_TCXO_VOLTAGE,
    CONF_TIME_ID,
    CONF_TX_POWER,
    CONF_VFEM_PIN,
    IOHomeAcceptForeignPairingSwitch,
    IOHomeControlComponent,
    IOHomeRecoverOneWayKeySwitch,
    MIN_ESPHOME_VERSION,
)
from .hub_validators import (
    BRIDLE_BANDS,
    BRIDLE_TX_POWER_RANGE,
    FEM_PROFILES,
    FRAME_LOG_BUILD_FLAG,
    PA_PIN_OPTIONS,
    RADIO_TYPE_OPTIONS,
    SPI_RADIO_TYPES,
    TCXO_VOLTAGE_OPTIONS,
    bridle_held_log_lines,
    validate_fem,
    validate_radio_transport,
    validate_tx_power,
    validate_device_id,
    validate_node_id,
    validate_sensitive_system_key,
)
from .coprocessor_update_codegen import (
    COPROCESSOR_FIRMWARE_UPDATE_SCHEMA,
    create_coprocessor_firmware_update,
    validate_coprocessor_firmware_update,
)
from .lr1121_update_codegen import (
    LR1121_FIRMWARE_UPDATE_SCHEMA,
    create_lr1121_firmware_update,
    validate_lr1121_firmware_update,
)
from .oneway_controllers import (
    ONEWAY_CONTROLLER_SCHEMA,
    create_oneway_controller_entities,
    validate_oneway_controllers,
    oneway_controller_expression,
)
from .final_validation import final_validate
from .hub_automations import trigger_schema_entries, triggers_to_code
from .hub_entities import (
    create_device_event_sensor,
    create_discover_and_pair_button,
    create_hub_arming_switch,
    create_scan_paired_devices_button,
    inject_accept_foreign_pairing_switch_id,
    inject_device_event_sensor_id,
    inject_discover_and_pair_button_id,
    inject_discover_and_pair_result_sensor_id,
    inject_recover_oneway_key_switch_id,
    inject_scan_paired_devices_button_id,
)

# Re-exported for the platform modules (cover.py, platform_common.py, ...), which
# import these names from the package itself. IOHomeControlComponent and validate_device_id are
# re-exported too; this file already imports them above for its own use.
from .hub_names import (  # noqa: F401
    CONF_HOME_IO_CONTROL_ID,
    CONF_LOW_POWER,
    home_io_control_ns,
)
from .hub_validators import (  # noqa: F401
    device_type_expression,
    inherit_esphome_device,
    validate_device_type,
    validate_linked_remote_entry,
    validate_status_poll_interval,
)

# spi: the hub is an SPIDevice whatever its radio; loading it here (not requiring it) lets a
# `radio_type: bridle` config have no spi: bus.
AUTO_LOAD = [
    "spi",
    "binary_sensor",
    "button",
    "climate",
    "cover",
    "fan",
    "light",
    "lock",
    "number",
    "select",
    "sensor",
    "switch",
    "text_sensor",
    "water_heater",
]
MULTI_CONF = False


FINAL_VALIDATE_SCHEMA = final_validate


CONFIG_SCHEMA = cv.All(
    # First, so an ESPHome older than the component supports gets one message naming the minimum (ADR 0134).
    cv.require_esphome_version(*MIN_ESPHOME_VERSION),
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(IOHomeControlComponent),
            # Required for an SPI radio, optional for a co-processor (validate_radio_transport()).
            cv.Optional(CONF_RST_PIN): pins.internal_gpio_output_pin_schema,
            cv.Optional(CONF_DIO0_PIN): pins.internal_gpio_input_pin_schema,
            cv.Optional(CONF_DIO4_PIN): pins.internal_gpio_input_pin_schema,
            # The chip's IRQ line: SX1262's DIO1, or LR1121's DIO9
            cv.Optional(CONF_DIO1_PIN): pins.internal_gpio_input_pin_schema,
            cv.Optional(CONF_BUSY_PIN): pins.internal_gpio_input_pin_schema,
            cv.Required(CONF_NODE_ID): validate_node_id,
            cv.Required(CONF_SYSTEM_KEY): validate_sensitive_system_key,
            # No default: validate_tx_power() gives the SPI radios their 17 and leaves a co-processor's power
            # to the radio. The widest range any radio takes is checked here, the per-radio one there.
            cv.Optional(CONF_TX_POWER): cv.int_range(min=BRIDLE_TX_POWER_RANGE[0], max=22),
            cv.Optional(CONF_PA_PIN, default="BOOST"): cv.enum(
                PA_PIN_OPTIONS, upper=True
            ),
            cv.Required(CONF_RADIO_TYPE): cv.enum(RADIO_TYPE_OPTIONS, lower=True),
            cv.Optional(CONF_FEM_EN_PIN): pins.internal_gpio_output_pin_schema,
            cv.Optional(CONF_VFEM_PIN): pins.internal_gpio_output_pin_schema,
            cv.Optional(CONF_FEM_PA_PIN): pins.internal_gpio_output_pin_schema,
            cv.Optional(CONF_FEM, default="none"): cv.one_of(*FEM_PROFILES, lower=True),
            # No schema default, so that a co-processor (which has no TCXO to configure) can reject the key;
            # validate_radio_transport() gives an SPI radio its 1.8 V default.
            cv.Optional(CONF_TCXO_VOLTAGE): cv.enum(TCXO_VOLTAGE_OPTIONS, upper=True),
            # radio_type: bridle -- the co-processor's UART, the band it is asked for, message trace
            cv.Optional(CONF_UART_ID): cv.use_id(uart.UARTComponent),
            cv.Optional(CONF_BRIDLE_BAND): cv.one_of(*BRIDLE_BANDS, lower=True),
            cv.Optional(CONF_BRIDLE_TRACE): cv.boolean,
            cv.Optional(CONF_EXPOSED_SENDERS, default=[]): cv.ensure_list(
                validate_device_id
            ),
            cv.Optional(CONF_ACCEPT_FOREIGN_PAIRING, default=False): cv.boolean,
            cv.Optional(CONF_RECOVER_ONEWAY_KEY, default=False): cv.boolean,
            cv.Optional(CONF_SCAN_PAIRED_DEVICES_BUTTON, default=False): cv.boolean,
            cv.Optional(CONF_DISCOVER_AND_PAIR_BUTTON, default=False): cv.boolean,
            cv.Optional(CONF_ONEWAY_CONTROLLERS, default=[]): cv.ensure_list(
                ONEWAY_CONTROLLER_SCHEMA
            ),
            cv.Optional(CONF_DIAGNOSTIC_PROBES, default=False): cv.boolean,
            # The `time:` entry a heater's clock is set from (a climate entry's `sync_clock: true`, ADR 0144).
            cv.Optional(CONF_TIME_ID): cv.use_id(time_component.RealTimeClock),
            cv.Optional(CONF_LR1121_FIRMWARE_UPDATE): LR1121_FIRMWARE_UPDATE_SCHEMA,
            cv.Optional(CONF_COPROCESSOR_FIRMWARE_UPDATE): COPROCESSOR_FIRMWARE_UPDATE_SCHEMA,
            cv.Optional(tuning_module.CONF_TUNING): tuning_module.TUNING_CONFIG_SCHEMA,
            # on_action_result: and on_sender_event: (hub_automations.py)
            **trigger_schema_entries(),
        }
    )
    .extend(cv.COMPONENT_SCHEMA)
    .extend(spi.spi_device_schema(False, 8e6, "mode0")),
    inject_accept_foreign_pairing_switch_id,
    inject_recover_oneway_key_switch_id,
    inject_scan_paired_devices_button_id,
    inject_discover_and_pair_button_id,
    inject_discover_and_pair_result_sensor_id,
    inject_device_event_sensor_id,
    validate_oneway_controllers,
    validate_lr1121_firmware_update,
    validate_coprocessor_firmware_update,
    validate_radio_transport,
    validate_tx_power,
    validate_fem,
    tuning_module.validate_tuning_for_radio,
)


def _frame_log_enabled():
    """Whether the build asks for the frame log (`-DIOHOME_FRAME_LOG` among the `esphome: build_flags:`)."""
    return FRAME_LOG_BUILD_FLAG in CORE.config.get(CONF_ESPHOME, {}).get(CONF_BUILD_FLAGS, [])


async def _bridle_to_code(config, var):
    """The code only a `radio_type: bridle` build has: the Bridle sources, their held log and the link's settings."""
    # ESPHome compiles every .cpp of the component; the Bridle sources exist only in a build that asks for a
    # co-processor (their files include esphome/core/hal.h first, which is where this define becomes visible).
    cg.add_define("IOHOME_BRIDLE")
    # The driver writes its trace through the frame log's hold, and one hold must take the lines of a whole exchange:
    # build flags, so every translation unit sees the same size (a define would reach only those that include
    # esphome/core/defines.h first).
    cg.add_build_flag("-DIOHOME_HELD_LOG")
    cg.add_build_flag(f"-DIOHOME_HELD_LOG_LINES={bridle_held_log_lines(_frame_log_enabled())}")
    cg.add(var.set_uart_parent(await cg.get_variable(config[CONF_UART_ID])))
    cg.add(var.set_bridle_trace(config.get(CONF_BRIDLE_TRACE, False)))
    cg.add(var.set_bridle_band(config.get(CONF_BRIDLE_BAND, BRIDLE_DEFAULT_BAND)))
    if CONF_TX_POWER in config:
        cg.add(var.set_tx_power_dbm(config[CONF_TX_POWER]))


def _define_native_api_flags():
    """Set the native API build flags the hub's link needs, when `api:` is in the configuration.

    The management actions and the two events (native_api_link.cpp) are compiled behind these flags, so users need
    only a normal `api:` block, and a configuration without one builds without the native API (ADR 0137).
    ESPHome 2026.x additionally gates user-defined actions behind USE_API_USER_DEFINED_ACTIONS. Whether `api:` is
    there is read from CORE.loaded_integrations, which validation fills for the whole configuration before any
    to_code() runs, so the answer does not depend on whether the api component's own to_code() ran first.
    """
    if "api" not in CORE.loaded_integrations:
        return
    cg.add_define("USE_API_USER_DEFINED_ACTIONS")
    cg.add_define("USE_API_CUSTOM_SERVICES")
    cg.add_define("USE_API_HOMEASSISTANT_SERVICES")


async def to_code(config):
    _define_native_api_flags()
    # ESPHome compiles every .cpp of the component, so platform_cover.cpp, which restores a door's last state, is built
    # in a configuration without a cover too. ESPHome 2027.1 declares Cover::restore_state_() only behind this define
    # and sets it only when it registers a cover; earlier versions ignore it.
    cg.add_define("USE_COVER_PREFERENCES")

    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    if config[CONF_RADIO_TYPE] in SPI_RADIO_TYPES:
        await spi.register_spi_device(var, config)

    if CONF_RST_PIN in config:
        rst_pin = await cg.gpio_pin_expression(config[CONF_RST_PIN])
        cg.add(var.set_rst_pin(rst_pin))

    if CONF_DIO0_PIN in config:
        dio0_pin = await cg.gpio_pin_expression(config[CONF_DIO0_PIN])
        cg.add(var.set_dio0_pin(dio0_pin))

    if CONF_DIO4_PIN in config:
        dio4_pin = await cg.gpio_pin_expression(config[CONF_DIO4_PIN])
        cg.add(var.set_dio4_pin(dio4_pin))

    if CONF_DIO1_PIN in config:
        dio1_pin = await cg.gpio_pin_expression(config[CONF_DIO1_PIN])
        cg.add(var.set_dio1_pin(dio1_pin))

    if CONF_BUSY_PIN in config:
        busy_pin = await cg.gpio_pin_expression(config[CONF_BUSY_PIN])
        cg.add(var.set_busy_pin(busy_pin))

    if CONF_FEM_EN_PIN in config:
        fem_en_pin = await cg.gpio_pin_expression(config[CONF_FEM_EN_PIN])
        cg.add(var.set_fem_en_pin(fem_en_pin))

    if CONF_VFEM_PIN in config:
        vfem_pin = await cg.gpio_pin_expression(config[CONF_VFEM_PIN])
        cg.add(var.set_vfem_pin(vfem_pin))

    if CONF_FEM_PA_PIN in config:
        fem_pa_pin = await cg.gpio_pin_expression(config[CONF_FEM_PA_PIN])
        cg.add(var.set_fem_pa_pin(fem_pa_pin))

    cg.add(var.set_fem_profile(FEM_PROFILES[config[CONF_FEM]]))

    cg.add(var.set_node_id(config[CONF_NODE_ID]))
    cg.add(var.set_system_key(config[CONF_SYSTEM_KEY]))
    if config[CONF_RADIO_TYPE] in SPI_RADIO_TYPES:
        cg.add(var.set_tx_power(config[CONF_TX_POWER]))
    cg.add(var.set_pa_pin(config[CONF_PA_PIN]))

    cg.add(var.set_radio_type(config[CONF_RADIO_TYPE]))

    cg.add(var.set_tcxo_voltage(config.get(CONF_TCXO_VOLTAGE, TCXO_VOLTAGE_OPTIONS["1_8V"])))

    if config[CONF_RADIO_TYPE] == "bridle":
        await _bridle_to_code(config, var)

    for sender_id in config[CONF_EXPOSED_SENDERS]:
        cg.add(var.add_exposed_sender(sender_id))

    for identity in config[CONF_ONEWAY_CONTROLLERS]:
        cg.add(
            var.add_oneway_controller(
                oneway_controller_expression(identity, config[CONF_NODE_ID])
            )
        )
        for device_id in identity[CONF_DRIVES]:
            cg.add(var.add_oneway_driven_device(identity[CONF_NODE_ID], device_id))
        await create_oneway_controller_entities(identity, var)

    if config[CONF_ACCEPT_FOREIGN_PAIRING]:
        await create_hub_arming_switch(
            config,
            var,
            cls=IOHomeAcceptForeignPairingSwitch,
            id_key=CONF_ACCEPT_FOREIGN_PAIRING_SWITCH_ID,
            name="Recover System Key",
        )

    if config[CONF_RECOVER_ONEWAY_KEY]:
        await create_hub_arming_switch(
            config,
            var,
            cls=IOHomeRecoverOneWayKeySwitch,
            id_key=CONF_RECOVER_ONEWAY_KEY_SWITCH_ID,
            name="Recover 1W Controller Key",
        )

    if config[CONF_SCAN_PAIRED_DEVICES_BUTTON]:
        await create_scan_paired_devices_button(config, var)

    if config[CONF_DISCOVER_AND_PAIR_BUTTON]:
        await create_discover_and_pair_button(config, var)

    if CONF_TIME_ID in config:
        cg.add(var.set_time_source(await cg.get_variable(config[CONF_TIME_ID])))

    cg.add(var.set_diagnostic_probes_enabled(config[CONF_DIAGNOSTIC_PROBES]))
    if config[CONF_DIAGNOSTIC_PROBES]:
        await create_device_event_sensor(config, var)

    if CONF_LR1121_FIRMWARE_UPDATE in config:
        await create_lr1121_firmware_update(config, var)
    if CONF_COPROCESSOR_FIRMWARE_UPDATE in config:
        await create_coprocessor_firmware_update(config, var)

    await triggers_to_code(config, var)

    if tuning_module.CONF_TUNING in config:
        await tuning_module.to_code(
            config[tuning_module.CONF_TUNING], var, config[CONF_RADIO_TYPE], tuning_module.radio_profile(config)
        )
