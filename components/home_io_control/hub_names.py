## @file
## @brief Shared vocabulary of the Home IO Control codegen: YAML keys and generated C++ handles.
## @ingroup hioc_codegen
##
## The ``CONF_*`` keys of the ``home_io_control:`` block and its ``oneway_controllers:`` /
## ``lr1121_firmware_update:`` sub-blocks (tuning.py keeps the ``tuning:`` keys), the
## ``home_io_control`` C++ namespace, and the class/enum handles of the hub and of the
## hub-level entities it generates. The other codegen modules import from here; this
## module imports none of them.

import esphome.codegen as cg
from esphome.components import spi
# Aliased: this package has its own switch.py/button.py platform submodules, so the real ESPHome
# components are always imported under names that cannot be mistaken for them. In the package's
# __init__.py an unaliased `switch`/`button` would even be overwritten: __init__.py's namespace IS
# the package object, the slot ESPHome's loader binds `esphome.components.home_io_control.switch`
# into when it imports our platform file, so whichever import ran last would silently win.
from esphome.components import button as button_component
from esphome.components import cover as cover_component
from esphome.components import light as light_component
from esphome.components import switch as switch_component
from esphome.components import text_sensor as text_sensor_component


CONF_HOME_IO_CONTROL_ID = "home_io_control_id"
CONF_RST_PIN = "rst_pin"
CONF_DIO0_PIN = "dio0_pin"
CONF_DIO4_PIN = "dio4_pin"
CONF_DIO1_PIN = "dio1_pin"
CONF_BUSY_PIN = "busy_pin"
CONF_NODE_ID = "node_id"
CONF_SYSTEM_KEY = "system_key"
CONF_TX_POWER = "tx_power"
CONF_PA_PIN = "pa_pin"
CONF_RADIO_TYPE = "radio_type"
# The band a `radio_type: bridle` co-processor is asked for (its PHY profile), and whether every Bridle
# message is logged as a trace line (the recording format of session replay).
CONF_BRIDLE_BAND = "bridle_band"
BRIDLE_DEFAULT_BAND = "io_2g4"
CONF_BRIDLE_TRACE = "bridle_trace"
CONF_FEM_EN_PIN = "fem_en_pin"
CONF_VFEM_PIN = "vfem_pin"
CONF_FEM_PA_PIN = "fem_pa_pin"
# Which RF front-end part fem_pa_pin (and, for the parts that have one, fem_en_pin) is wired to
# (ADR 0035) -- selects the driver's per-transmission switching behaviour and which pins that
# behaviour requires; never supplies a pin number itself. See FEM_REQUIRED_PINS in hub_validators.py.
# ("Part", not "chip" -- see FEM_PROFILES' own comment there for why.)
CONF_FEM = "fem"
CONF_TCXO_VOLTAGE = "tcxo_voltage"
CONF_EXPOSED_SENDERS = "exposed_senders"
CONF_ACCEPT_FOREIGN_PAIRING = "accept_foreign_pairing"
CONF_RECOVER_ONEWAY_KEY = "recover_oneway_key"
CONF_SCAN_PAIRED_DEVICES_BUTTON = "scan_paired_devices_button"
CONF_DISCOVER_AND_PAIR_BUTTON = "discover_and_pair_button"
CONF_ONEWAY_CONTROLLERS = "oneway_controllers"
# Internal marker recording that an identity's node_id was derived rather than configured, so
# validation errors and the boot log can say which it was.
CONF_NODE_ID_DERIVED = "_node_id_derived"
CONF_MANUFACTURER = "manufacturer"
# Config keys every device-bound platform entry carries. Named CONF_IO_DEVICE_ID (not
# CONF_DEVICE_ID) to stay distinct from ESPHome's own sub-device `device_id:`. They live here, not
# in platform_common.py, because platform_common imports from this package, whose modules import
# this one, so the dependency cannot run the other way.
CONF_IO_DEVICE_ID = "io_device_id"
CONF_LINKED_REMOTES = "linked_remotes"
CONF_IO_DEVICE_TYPE = "io_device_type"
# The ESPHome platform domains whose entries bind to a hub device and so carry an io_device_id: or
# a linked_remotes: entry. button:/number:/select:/text_sensor: are either not device-bound or, for
# this component, hub-level only. sensor: is device-bound only through the `platform: home_io_control`
# entry that declares a device with no other main entity (sensor.py); the companion sensors are not
# entries of the user's YAML.
DEVICE_BOUND_DOMAINS = ("cover", "light", "lock", "switch", "fan", "climate", "water_heater", "sensor")
CONF_INITIAL_SEQUENCE = "initial_sequence"
CONF_COMMANDS = "commands"
# The devices a 1W identity drives: the hub follows its own commands on them like a linked remote's press
# (ADR 0116).
CONF_DRIVES = "drives"
# Per-identity 1W wire overrides (ADR 0031). execute_acei: overrides the manufacturer-derived
# ACEI byte for CMD_EXECUTE; execute_broadcast: all|typed picks the all-devices (00 00 3F) vs
# typed-class destination — a handheld-remote-vs-class-bound axis, not a vendor axis.
CONF_EXECUTE_ACEI = "execute_acei"
CONF_EXECUTE_FP1 = "execute_fp1"
CONF_EXECUTE_BROADCAST = "execute_broadcast"
# The build flag for this identity's "Enroll 1W Controller" button. Presence/absence is the whole
# gate -- adding or removing this line and reflashing is the enrollment feature's entire
# lifecycle, same shape as accept_foreign_pairing/recover_oneway_key.
CONF_ENROLLMENT = "enrollment"
# Removed option (ADR 0124). The name stays so ONEWAY_CONTROLLER_SCHEMA can reject the key with a
# message that says it was removed.
CONF_ENROLLMENT_WITH_MAC = "enrollment_with_mac"
# Override for the device classes a VELUX enrollment 0x30 sweep targets. Unset -> the manufacturer
# profile's list (velux: {roller_shutter, vertical_exterior_awning, dual_roller_shutter}). Ignored by the somfy gesture.
# See resolve_oneway_wire_profile() / effective_enrollment_classes() (oneway_controller.h), ADR 0032.
CONF_ENROLLMENT_CLASSES = "enrollment_classes"
# Same YAML key as platform_common.py's per-device 2W low_power (ADR 0029). On a 1W identity unset
# and `false` give four short copies for every manufacturer, `true` the wake-up copy first (ADR 0122,
# shapes in ADR 0038). One definition, shared: platform_common.py imports this constant rather than
# keeping its own copy. See ONEWAY_CONTROLLER_SCHEMA's own comment on this key.
CONF_LOW_POWER = "low_power"
# Shared by the cover platform (2W display inversion) and the 1W controller identity (wire
# mirroring of OPEN/CLOSE/position). Defined here because platform modules and hub modules both
# import from this leaf, and the yaml-emitter sync check resolves hub key constants from it.
CONF_INVERT_POSITION = "invert_position"
# A 1W identity's assumed-state cover entity (ADR 0117): `cover:` is its name, `follows:` the remotes whose presses
# move its state.
CONF_COVER = "cover"
CONF_FOLLOWS = "follows"
# The time a full run of that cover takes each way (ADR 0127); both or neither, and only with `cover:`.
CONF_OPEN_DURATION = "open_duration"
CONF_CLOSE_DURATION = "close_duration"
# A 1W identity's assumed-state light entity (ADR 0128): `light:` is its name, `dimmable:` gives it a brightness slider
# (also the key of the two-way light platform), `on_duration:` / `off_duration:` the fade time each way, and
# `set_position:` how a slider value reaches the device ("timed" or "frame"; also a cover's with its travel times).
CONF_LIGHT = "light"
CONF_DIMMABLE = "dimmable"
CONF_ON_DURATION = "on_duration"
CONF_OFF_DURATION = "off_duration"
CONF_SET_POSITION = "set_position"
# A 1W cover's option to send its known slat tilt along with a position strictly between the ends (needs
# `set_position: frame` and a kind that tilts).
CONF_TILT_WITH_POSITION = "tilt_with_position"
# Injected at schema time, never user-supplied: the generated buttons' IDs (one dict per command, see
# oneway_controllers._inject_identity_entity_ids()) and the identity's diagnostic sensor ID (ADR 0009).
CONF_BUTTON_IDS = "button_ids"
CONF_LAST_COMMAND_SENSOR_ID = "last_command_sensor_id"
CONF_COVER_ENTITY_ID = "cover_entity_id"
CONF_LIGHT_ENTITY_ID = "light_entity_id"
# The light output has a LightState beside it, a component too, which ESPHome sizes from the IDs declared at validation.
CONF_LIGHT_STATE_ID = "light_state_id"
# A brightness light also names the gamma table the light core builds (unused: the output sends the linear value).
CONF_LIGHT_GAMMA_TABLE_ID = "light_gamma_table_id"
# Only present when enrollment: true (ADR 0009 -- an ID created late in to_code() is silently
# dropped at runtime).
CONF_ENROLL_BUTTON_ID = "_enroll_button_id"
CONF_DIAGNOSTIC_PROBES = "diagnostic_probes"
# The `time:` entry the hub reads the local time from, and the climate key that asks for a heater's clock to be set
# from it (ADR 0144), and the water heater key that shows how far its clock is from it (ADR 0164).
CONF_TIME_ID = "time_id"
CONF_SYNC_CLOCK = "sync_clock"
CONF_CLOCK_DIFFERENCE = "clock_difference"
CONF_HEATING_SLOTS = "heating_slots"
CONF_LR1121_FIRMWARE_UPDATE = "lr1121_firmware_update"
CONF_COPROCESSOR_FIRMWARE_UPDATE = "coprocessor_firmware_update"
CONF_BOARD = "board"
CONF_RELEASE = "release"
CONF_FILE = "file"
# Internal config keys of the co-processor update's companion entity IDs (injected at validation time, as above).
CONF_COPROCESSOR_FIRMWARE_UPDATE_BUTTON_ID = "_coprocessor_firmware_update_button_id"
CONF_COPROCESSOR_FIRMWARE_SENSOR_ID = "_coprocessor_firmware_sensor_id"
CONF_LR1121_BOOTLOADER = "bootloader"
CONF_CHECKSUM_MD5 = "checksum_md5"
CONF_TARGET_VERSION = "target_version"
# The oldest ESPHome the component builds with (ADR 0134): the hub's schema rejects an older one with a message naming
# it, and `make firmware-test-minimum` compiles against it.
MIN_ESPHOME_VERSION = (2026, 6, 0)
MIN_STATUS_POLL_INTERVAL_MS = 500
# Shortest poll interval of a cover's scheduled reading (rain, sun level, battery level): the `min_interval_ms` of
# their DEVICE_READINGS rows.
MIN_READING_POLL_INTERVAL_MS = 60000
MIN_STATUS_REFRESH_INTERVAL_MS = 60000
# Shortest update_interval of a data-object reading; the hub raises a shorter one to the same value
# (DEVICE_READING_MIN_INTERVAL_MS in periodic_poll_policy.h).
MIN_DEVICE_READING_INTERVAL_MS = 300000

# Internal config key for the "Recover System Key" companion switch ID (injected by
# post-validator, same pattern as tuning.py's companion entity IDs — ESPHome 2026.x sizes the
# runtime component vector from IDs known at the end of schema validation, so a companion
# entity created only in to_code() would silently drop; see tuning.py::_inject_tuning_companion_ids
# for the fuller rationale).
CONF_ACCEPT_FOREIGN_PAIRING_SWITCH_ID = "_accept_foreign_pairing_switch_id"
# Internal config key for the "Recover 1W Controller Key" companion switch ID (injected by
# post-validator; same rationale as CONF_ACCEPT_FOREIGN_PAIRING_SWITCH_ID above).
CONF_RECOVER_ONEWAY_KEY_SWITCH_ID = "_recover_oneway_key_switch_id"
# Internal config key for the "Flash LR1121 Radio Firmware" companion button ID (injected by
# post-validator; same rationale as CONF_ACCEPT_FOREIGN_PAIRING_SWITCH_ID above).
CONF_LR1121_FIRMWARE_UPDATE_BUTTON_ID = "_lr1121_firmware_update_button_id"
# Internal config key for the "Scan Paired Devices" companion button ID (injected by
# post-validator; same rationale as CONF_ACCEPT_FOREIGN_PAIRING_SWITCH_ID above).
CONF_SCAN_PAIRED_DEVICES_BUTTON_ID = "_scan_paired_devices_button_id"
# Internal config key for the "Discover & Pair" button ID (injected by post-validator; same
# rationale as CONF_ACCEPT_FOREIGN_PAIRING_SWITCH_ID above).
CONF_DISCOVER_AND_PAIR_BUTTON_ID = "_discover_and_pair_button_id"
# Internal config key for the "Last Pairing Result" companion sensor ID that ships with the button
# above (injected by the same post-validator, gated on the same flag).
CONF_DISCOVER_AND_PAIR_RESULT_SENSOR_ID = "_discover_and_pair_result_sensor_id"
# Internal config key for the "Last Device Event" diagnostic sensor ID (injected by post-validator,
# gated on `diagnostic_probes: true`; same rationale as CONF_ACCEPT_FOREIGN_PAIRING_SWITCH_ID above).
CONF_DEVICE_EVENT_SENSOR_ID = "_device_event_sensor_id"
# Internal config key for the "Allow LR1121 Bootloader Rewrite (Irreversible)" companion switch ID
# (injected by post-validator; same rationale as CONF_ACCEPT_FOREIGN_PAIRING_SWITCH_ID above --
# only present when lr1121_firmware_update.bootloader: is configured).
CONF_LR1121_BOOTLOADER_SWITCH_ID = "_lr1121_bootloader_switch_id"

home_io_control_ns = cg.esphome_ns.namespace("home_io_control")
IOHomeControlComponent = home_io_control_ns.class_(
    "IOHomeControlComponent", cg.Component, spi.SPIDevice
)
# Hub-level "Recover System Key" switch (key extraction, key_extraction_responder.cpp /
# platform_hub_controls.h). Deliberately NOT exposed via a `switch:` platform entry: earlier
# revisions dispatched on the presence/absence of `io_device_id` within switch.py, which meant an
# ordinary device-bound switch missing `io_device_id` by mistake would silently become this
# security-sensitive switch instead of failing validation. Gating it behind this boolean (created
# dynamically, like the `tuning:` UI controls) makes that class of mistake structurally
# impossible: there is no shared schema for the two to be confused under.
IOHomeAcceptForeignPairingSwitch = home_io_control_ns.class_(
    "IOHomeAcceptForeignPairingSwitch", switch_component.Switch, cg.Component
)
# Hub-level "Recover 1W Controller Key" switch (key adoption, oneway_key_adoption.cpp /
# platform_hub_controls.h). Same dynamically-created, hub-bound shape and rationale as the switch
# above. Independent of accept_foreign_pairing — the two arm different listeners (2W pairing
# responder vs. 1W add-controller broadcast).
IOHomeRecoverOneWayKeySwitch = home_io_control_ns.class_(
    "IOHomeRecoverOneWayKeySwitch", switch_component.Switch, cg.Component
)
# Hub-level "Flash LR1121 Radio Firmware" button (lr1121_firmware_update_controller.cpp /
# platform_lr1121_controls.h). Same "created dynamically from a home_io_control: sub-block, not a
# device-bound platform entry" shape as the switch above — there is no `io_device_id` to bind this
# to, it targets the hub's own radio.
IOHomeLr1121FirmwareUpdateButton = home_io_control_ns.class_(
    "IOHomeLr1121FirmwareUpdateButton", button_component.Button, cg.Component
)
# Hub-level "Update Co-processor Firmware" button and "Co-processor Firmware" text sensor
# (coprocessor_firmware_update_controller.cpp / platform_coprocessor_update_controls.h), created from the
# `coprocessor_firmware_update:` sub-block like the LR1121 button.
IOHomeCoprocessorFirmwareUpdateButton = home_io_control_ns.class_(
    "IOHomeCoprocessorFirmwareUpdateButton", button_component.Button, cg.Component
)
IOHomeCoprocessorFirmwareTextSensor = home_io_control_ns.class_(
    "IOHomeCoprocessorFirmwareTextSensor", text_sensor_component.TextSensor, cg.Component
)
# Hub-level "Scan Paired Devices" button (management_actions.cpp / platform_hub_controls.h). An
# additional trigger for the already-registered `scan_paired_devices` native API action, which is
# unchanged. Same "created dynamically from the home_io_control: block" shape as the entities
# above -- there is no `io_device_id` to bind a roll-call to.
IOHomeScanPairedDevicesButton = home_io_control_ns.class_(
    "IOHomeScanPairedDevicesButton", button_component.Button, cg.Component
)
# Hub-level "Discover & Pair" button and its companion "Last Pairing Result" diagnostic sensor
# (platform_hub_controls.h). Created from `home_io_control.discover_and_pair_button: true`, the
# same shape as the entity above.
IOHomeDiscoverButton = home_io_control_ns.class_(
    "IOHomeDiscoverButton", button_component.Button, cg.Component
)
IOHomePairingResultTextSensor = home_io_control_ns.class_(
    "IOHomePairingResultTextSensor", text_sensor_component.TextSensor, cg.Component
)
# Hub-level diagnostic text sensor showing the last recorded device event (platform_hub_controls.h).
IOHomeDeviceEventTextSensor = home_io_control_ns.class_(
    "IOHomeDeviceEventTextSensor", text_sensor_component.TextSensor, cg.Component
)
# Generated 1W command buttons and their per-identity diagnostic sensor
# (platform_oneway_entities.h). Created from the `oneway_controllers:` block, never a `button:`
# entry, for the same reason as the switch above.
IOHomeOneWayCommandButton = home_io_control_ns.class_(
    "IOHomeOneWayCommandButton", button_component.Button, cg.Component
)
IOHomeOneWayLastCommandTextSensor = home_io_control_ns.class_(
    "IOHomeOneWayLastCommandTextSensor", text_sensor_component.TextSensor, cg.Component
)
# Generated 1W cover (platform_oneway_entities.h), one per identity with `cover:`; created from the hub block like the
# buttons above, not from a `cover:` platform entry (its schema is the device-bound one).
IOHomeOneWayCover = home_io_control_ns.class_(
    "IOHomeOneWayCover", cover_component.Cover, cg.Component
)
# Generated 1W light (platform_oneway_entities.h), one per identity with `light:`; created from the hub block like the
# cover above.
IOHomeOneWayLight = home_io_control_ns.class_(
    "IOHomeOneWayLight", light_component.LightOutput, cg.Component
)
# The pure slider rule lives in namespace `decisions` (decisions_oneway.h).
OneWaySliderWay = home_io_control_ns.namespace("decisions").enum("OneWaySliderWay", is_class=True)
# Generated 1W enrollment button (platform_oneway_entities.h), one per identity with
# `enrollment: true`. Same "created from the hub block, never a `button:` entry" reasoning as
# IOHomeOneWayCommandButton above -- see that class's comment.
IOHomeOneWayEnrollButton = home_io_control_ns.class_(
    "IOHomeOneWayEnrollButton", button_component.Button, cg.Component
)
OneWayButtonAction = home_io_control_ns.enum("OneWayButtonAction", is_class=True)


# Hub-level "Allow LR1121 Bootloader Rewrite (Irreversible)" arming switch
# (lr1121_firmware_update_controller.cpp / platform_lr1121_controls.h). Same dynamically-created,
# hub-bound shape as the two entities above; created only when lr1121_firmware_update.bootloader:
# is configured (see _create_lr1121_bootloader_update()).
IOHomeLr1121BootloaderRewriteSwitch = home_io_control_ns.class_(
    "IOHomeLr1121BootloaderRewriteSwitch", switch_component.Switch, cg.Component
)
