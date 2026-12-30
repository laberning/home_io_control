# Architecture overview
<!-- doxygen-label: arch_overview -->

This page is a map of the component for a contributor: the layers, the parts of each layer, the flows that cross them and the rules that keep them apart. Each part has one short entry here. Its contract is in the Doxygen comment of its class or file, and the reasons are in the [decision records](adr/README.md). A new part gets one entry of at most 40 words, with the link to its decision record. [Where a change goes](#where-a-change-goes) says which parts a new device command, reading, hub action or radio driver touches.

## Layers

The component has five layers. An arrow is an include direction in use, and `make include-graph` keeps the lower layers from including upward: the wire protocol includes only itself, device knowledge only the wire protocol and itself, and a radio file only the wire protocol, other radio files and three chip-neutral support headers ([Layering rules](#layering-rules), rule 7). The entity platforms never reach `hub_core.h`; they use the controller through its ports. Tuning is a part of the controller layer with its own Doxygen group.

```mermaid
flowchart LR
    I["ESPHome integration<br/><i>entities, codegen</i>"] -->|"ports"| C["Controller<br/><i>hub, collaborators</i>"]
    I --> D["Devices<br/><i>device_*</i>"]
    C --> D
    C --> R["Radio drivers<br/><i>radio_*</i>"]
    C --> P["Wire protocol<br/><i>proto_*</i>"]
    I --> P
    D --> P
    R --> P
    R -.->|"three support headers"| C
```

## Protocol layer

The [protocol layer](https://laberning.github.io/home_io_control/group__hioc__protocol.html) is the wire protocol: frame container, crypto, command builders, codecs, timing and constants. It names no chip and holds no device table. It is told apart from device knowledge by file prefix, `proto_*` against `device_*`, and a `proto_*` file includes no `device_*` header ([ADR 0158](adr/0158-device-knowledge-is-a-layer-above-the-wire-protocol.md)).

| Part | What it owns | Decision |
|---|---|---|
| `proto_frame.h` | The frame container and its serialization; re-exports nothing. | |
| `proto_sizes.h`, `proto_constants.h` | Frame and crypto sizes; command ids, result codes and enumerations. | |
| `proto_timing.h` | Chip-neutral protocol timing only. | |
| `proto_band.h` | `IoBand`, the band a radio carries the protocol on, returned by `RadioDriver::band()`; and `ChannelSet`, a subset of the three channels. | [ADR 0132](adr/0132-a-radio-describes-its-band-and-the-hubs-rules-read-it.md) |
| `proto_rssi.h` | The one value that stands for "no signal strength". | [ADR 0112](adr/0112-a-frames-rssi-is-its-own-or-unknown.md) |
| `proto_device_kinds.h` | The plain enumerations both layers name (`DeviceType`, `DeviceModel`, `DeviceCapabilityClass`, `CoverCommand`) and `is_known_device_type()`. | |
| `proto_main_parameters.h` | The main-parameter values an EXECUTE carries. | |
| `proto_commands.h`, `proto_crypto.h` | The command builders, which take a transfer allowlist from the caller, and the cryptographic helpers. | |
| `proto_codecs.h` | Device-name, address-classification and 1W-frame codecs. | |
| `proto_value_codecs.h` | `ValueCodec`, the one vocabulary of value encodings, with `decode_value()` and its inverse `encode_value()`. | [ADR 0101](adr/0101-device-readings-are-one-named-table-with-sources-and-one-codec-vocabulary.md) |
| `proto_private_registers.h` | The transport of the private register protocol (request header, read request, echo check) that the heater register tables build on. | [ADR 0054](adr/0054-heaters-are-read-back-over-the-private-register-protocol.md) |

## Device layer

The [device layer](https://laberning.github.io/home_io_control/group__hioc__devices.html) holds what the component knows about devices, built on the wire protocol: which kinds exist, what each can do, which readings it has and how heaters are driven. A `device_*` file includes only `proto_*` and `device_*` headers. Every "what can this device do" decision reads the capability set of its type table row through `device_features()`, never a type number ([ADR 0059](adr/0059-device-capabilities-come-from-the-type-table.md)).

| Part | What it owns | Decision |
|---|---|---|
| `device_types.h` | The one node-type and subtype table that names, entity class, platform and behaviour flags are read from, with the named-position table (`NAMED_POSITIONS`) and the `EXPERIMENTAL` flag. | [ADR 0052](adr/0052-device-types-follow-the-io-node-type-and-subtype-table.md) |
| `device_features.h` | The capabilities a row carries: `DeviceFeature` and the set type `DeviceFeatures`. | [ADR 0098](adr/0098-device-capabilities-are-a-named-set.md) |
| `device_model.h` | The name lookups, the runtime device record `IoDevice` and `decode_discovery_response()`, which builds a record from a discovery answer. | |
| `DeviceRegistry` | The device table and its callbacks; `resolve_device_features()` runs whenever a record is stored or learns its type. | [ADR 0052](adr/0052-device-types-follow-the-io-node-type-and-subtype-table.md) |
| `device_readings.h` | The one table of named readings (`DeviceReading`): the capability each needs, the source of its value, when a poll reads it and how it is written. | [ADR 0101](adr/0101-device-readings-are-one-named-table-with-sources-and-one-codec-vocabulary.md), [ADR 0106](adr/0106-a-water-heaters-values-are-readings-of-the-same-table.md), [ADR 0110](adr/0110-a-device-values-row-says-how-it-is-written-too.md) |
| `device_heating.h` | The register table of heaters and water heaters (`DEVICE_REGISTERS`); each row is also the register's write rule. | [ADR 0105](adr/0105-every-device-value-write-is-judged-by-one-rule-per-register.md) |
| `device_heating_profiles.h` | What a climate card offers per heater kind and how it is commanded and polled, with the pure `plan_heating_write()` and the card functions `reduce_heating_card()` and `command_heating_card()`. | [ADR 0055](adr/0055-a-climate-entitys-traits-come-from-the-devices-heating-profile.md) |
| `device_dhw.h` | The wire facts of a hot water heater that are not registers: the status read, the operating-mode word and the target scale. | [ADR 0068](adr/0068-a-domestic-hot-water-device-is-a-water-heater.md), [ADR 0081](adr/0081-a-water-heaters-boost-and-away-travel-in-the-operating-mode-word.md) |
| `device_heating_slots.h` | A heat-pump water heater's two heating slots: the eight bytes of their register, their text form and the limits a write keeps; no device record, no radio. | [ADR 0168](adr/0168-a-water-heaters-two-heating-slots-are-written-together-after-a-read.md) |
| `device_heater_clock.h` | A heater's clock value in the eight bytes of a clock register, the register of each readable kind and the signed distance of two clocks; no time source. | [ADR 0144](adr/0144-the-hub-keeps-a-register-heaters-clock-in-step-with-an-optional-time-source.md), [ADR 0164](adr/0164-a-heat-pump-water-heaters-clock-is-read-before-it-is-set.md) |
| `device_transfer_tables.h` | The recipes and the write table that say which objects of which device a transfer may read and write. | [ADR 0152](adr/0152-an-atlantic-appliances-data-transport-writes-the-entries-of-a-write-table.md) |
| `device_products.h` | The product table: which model a device is, from its product number, its model name or a register that holds a value; each row names its evidence and leads to a model only. | [ADR 0167](adr/0167-a-device-suggests-its-model-and-the-yaml-declares-it.md) |
| `device_yaml_snippet.h` | The ready-to-paste ESPHome YAML for a device and the platform each kind maps to: a short block, or a full one with each option of the kind as a comment, written line by line. | [ADR 0166](adr/0166-optional-yaml-keys-are-one-table-that-validation-and-the-suggested-yaml-read.md) |
| `device_optional_keys.h` | Generated from the table of optional keys: one row for each line the printed block can offer and the capabilities that gate it. | [ADR 0166](adr/0166-optional-yaml-keys-are-one-table-that-validation-and-the-suggested-yaml-read.md) |

## Radio driver layer

The [radio driver layer](https://laberning.github.io/home_io_control/group__hioc__radio.html) turns frames into radio transmissions. Everything above it uses the `RadioDriver` interface; chip-specific values stay in the driver. Nothing polls a driver: it tells the hub when its state changes.

| Part | What it owns | Decision |
|---|---|---|
| `RadioDriver` | The driver interface in `radio_interface.h`, with `RadioTxConfig`, `TxResult` and `RadioCaptureInfo`, and `ByteStreamAccess`, the serial counterpart of `SpiAccess`. | [ADR 0044](adr/0044-chip-neutral-transmit-intent-wake-level-idle-scanning-and-air-time.md) |
| `RadioStateListener` | The one notification of a driver: called when `is_failed()` or `firmware_info()` changes, once per step. The hub only sets a flag; `loop()` reports a failed or recovered radio and runs the callbacks of `HubControlPort::add_radio_state_callback()`. | |
| `RadioSX1276` | The SX1276 driver, which frames in hardware. | |
| `RadioSX1276Software`, `Sx1276Chip` | The SX1276 driver that frames in software on the shared driver base, and the chip access (registers, FIFO, modes, RSSI latch) it shares with `RadioSX1276`. | [ADR 0170](adr/0170-the-sx1276-has-a-second-driver-that-frames-in-software.md) |
| `RadioSX1262`, `RadioLR1121` | The SX1262 and LR1121 drivers, which share the software PHY and its driver base. | |
| `radio_soft_phy.h` | The software PHY: UART bit-encoding for TX, a decode probe with CRC check for RX. | |
| `SoftPhyDriverBase` | The IRQ-driven RX/TX flow every software-PHY driver derives from. | |
| `RadioBridle` | The driver for a radio co-processor behind a UART, over `ByteStreamAccess`; compiled only under `IOHOME_BRIDLE`. | [ADR 0047](adr/0047-home-io-control-drives-a-bridle-co-processor-as-one-more-radio-driver.md) |
| `BridlePhy` | The band half of a Bridle radio: `Io2g4Phy` for 2.4 GHz, `Io868GfskPhy` for 868 MHz. | [ADR 0048](adr/0048-io-868-over-bridle.md) |
| `UartByteStream` | The byte stream over an ESPHome UART in `uart_byte_stream.h`. | |
| `radio_bridle_update.h` | The pure rules of a firmware update over a Bridle link. | [ADR 0150](adr/0150-the-hub-updates-its-bridle-coprocessor-through-the-loader.md) |
| `radio_preamble_hold.h` | The renewable idle preamble hold every driver uses. | [ADR 0086](adr/0086-the-idle-receiver-keeps-the-loop-running-so-its-channel-scan-follows-the-protocol-dwell.md) |
| `radio_lr1121_firmware_updater.h` | The LR1121 bootloader-mode SPI transport. | |

## Controller layer

The [controller layer](https://laberning.github.io/home_io_control/group__hioc__hub.html) is `IOHomeControlComponent`, the hub, and its collaborators. The hub owns setup, the loop and the operation queue; each collaborator owns one concern ([ADR 0004](adr/0004-hub-collaborator-decomposition.md)), and most hold no hub pointer and get the calls they need injected. The hub is split by concern into `hub_core.cpp` (lifecycle and loop), `hub_operations.cpp` (queued operation dispatch), `hub_status.cpp` (status application and poll tracking), `hub_receive.cpp` (routing of a received packet and other controllers' frames), `hub_oneway_follow.cpp` (following of one-way remotes and the sender event) and `hub_pairing.cpp` (a thin wrapper around `PairingEngine`).

| Part | What it owns | Decision |
|---|---|---|
| `ExchangeEngine` | Authenticated exchanges, the one `listen()` primitive every radio wait runs through, `run_attempts()`, and `open_session()` for callers with their own wait loops. | [ADR 0133](adr/0133-pairing-and-the-key-pull-open-their-sessions-through-channel-access.md) |
| `PairingEngine` | Discovery and pairing, with `KeyPull` (asks a device for its key and has it prove it) and `KeyHolderSearch` (finds the devices that hold a key). | |
| `KeyExtractionResponder` | The "Recover System Key" responder, the device-role mirror of `PairingEngine`, driven by the pure rules in `pairing_responder.h`; confirmed against a VELUX KLR 200 and a Somfy TaHoma ([Key extraction](key-extraction.md)). | [ADR 0012](adr/0012-key-extraction-responder-for-owned-devices.md) |
| `ManagementActions` | The action table and `run()`, the one function that starts an action; owns `DiagnosticProbes`. | [ADR 0006](adr/0006-management-actions-as-native-api-actions.md), [ADR 0072](adr/0072-diagnostic-probes-are-their-own-collaborator.md) |
| `ActuatorController` | Commands to covers, lights, locks, fans and switches, and the status and name reads. | [ADR 0157](adr/0157-commands-to-actuators-live-in-their-own-collaborator.md) |
| `DeviceReadingPoller` | The scheduled readings of a device and the schedule entries they run on. | [ADR 0157](adr/0157-commands-to-actuators-live-in-their-own-collaborator.md) |
| `AutomationLockTracker` | Whether a cover's automations are locked, and the priority-level read that asks the motor. | [ADR 0156](adr/0156-the-hub-asks-a-covers-motor-whether-automations-are-locked.md), [ADR 0157](adr/0157-commands-to-actuators-live-in-their-own-collaborator.md) |
| `HeaterController` | Heating and hot water: register and level writes, `run_write()` for a queued request, the regular polls. | [ADR 0083](adr/0083-heating-and-hot-water-live-in-their-own-collaborator.md) |
| `TransferReader` | Queued, non-blocking reads of device data objects, one at a time, driving the pure `TransferSession`. | [ADR 0099](adr/0099-scheduled-transfer-reads-use-one-session-and-a-queued-reader.md), [ADR 0108](adr/0108-a-scheduled-read-is-in-flight-once-and-waits-only-for-its-own-device.md) |
| `OperationQueue` | Pending-operation coalescing and order: every device command starts here, and a control operation runs ahead of a poll. | [ADR 0004](adr/0004-hub-collaborator-decomposition.md), [ADR 0013](adr/0013-blocking-exchange-on-the-esphome-loop.md) |
| `StatusPollPolicy` | Per-device poll scheduling and failure backoff. | |
| `PeriodicPollPolicy` | The schedule and miss counter of each opt-in periodic poll, keyed by device and reading. | [ADR 0107](adr/0107-a-covers-periodic-readings-and-battery-state-are-reading-rows-on-one-schedule.md) |
| `roll_call.h` | The keyed roll-call sweep that Scan Paired Devices runs once per distinct key. | |
| `PairingTelemetry` | The per-attempt pairing event recorder; `pairing_advisor.h` turns an attempt into diagnostics. | |
| `OneWayTransmitter` | 1W command bursts; the one radio-driving collaborator that awaits nothing. | [ADR 0025](adr/0025-persist-monotonic-counters-as-the-only-exception-to-0018.md) |
| `OnewayKeyAdoption` | Receive-only adoption of a 1W controller key. | |
| `OneWayReceiver` | The state of overheard 1W frames: burst window, duplicate filter, gesture sighting, sender allowlist. | |
| `DeviceEventLog` | The count, text and subscribers behind the "Last Device Event" sensor. | |
| `HubEvents` | The one exit for an action result and a remote press; `hub_event_fields.h` holds the field names. | [ADR 0137](adr/0137-the-native-api-is-an-optional-link-behind-one-collaborator.md) |
| `NativeApiLink` | The only code that names the native API; empty in a build without `api:`. | [ADR 0137](adr/0137-the-native-api-is-an-optional-link-behind-one-collaborator.md) |
| `automation.h` | `ManagementAction`, `ActionResultTrigger` and `SenderEventTrigger`, the automation side of actions and events. | [ADR 0138](adr/0138-actions-and-events-are-also-reached-from-the-devices-own-automations.md) |
| `Lr1121FirmwareUpdateController` | The LR1121 flash orchestration, compile-gated. | |
| `decisions_*.h` | The pure frame-classification and planning helpers, one header per concern, in namespace `decisions`, tested without radio or timing. | |

## Tuning

The [tuning group](https://laberning.github.io/home_io_control/group__hioc__tuning.html) is a sub-group of the controller layer. It holds the runtime `TuningConfig`, the table-driven `tuning_registry` ([ADR 0015](adr/0015-table-driven-tuning-registry-with-a-sync-gate.md)) and the optional Home Assistant number and select entities, `tuning_entities.h`, which keep their own constructor-injected parent so that `hub_core.h` stays out of their header.

## ESPHome integration layer

The [ESPHome integration layer](https://laberning.github.io/home_io_control/group__hioc__entities.html) holds the runtime entities and the Python schema and codegen modules that expose the component to ESPHome. Entities reach the hub only through the three ports of `hub_ports.h`: `HubDevicePort` for the device-bound entities, `HubHeatingPort` for the climate and water heater entities, which has no method that runs radio work, and `HubControlPort` for the hub-level entities and the automation classes ([ADR 0084](adr/0084-entities-reach-the-hub-only-through-ports.md)).

| Part | What it owns | Decision |
|---|---|---|
| `platform_entity_base.h` | Three mixins: `DeviceBoundEntity` for main entities, `DeviceBoundCompanion` for per-device companions, `HubBoundEntity` for hub-level controls. They hold port pointers, never the hub. | [ADR 0084](adr/0084-entities-reach-the-hub-only-through-ports.md) |
| `platform_*.h` | The entity classes, from `IOHomeCover` to `IOHomeWaterHeater`, and the generic reading entities of `platform_device_readings.h`. | |
| `platform_oneway_entities.h` | `IOHomeOneWayCover` and `IOHomeOneWayLight`, the assumed-state entities of a one-way identity, which follow its own commands and the presses of the remotes under `follows:`. | [ADR 0117](adr/0117-a-one-way-controller-can-show-an-assumed-state-cover.md), [ADR 0128](adr/0128-a-one-way-light-shows-an-estimated-level-and-a-slider-value-is-a-timed-stop-or-a-position-frame.md) |
| `platform_common.py` | Shared device-binding codegen: the companion table (`inject_companion_ids()`, `create_companion()`), the reading entities of a `DEVICE_READINGS` row (`reading_keys_schema()`, `reading_keys_to_code()`, `reading_companions_to_code()`) and the capability checks (`has_feature()`, `validate_optional_keys()`, `require_kind_with()`, `warn_if_experimental_kind()`). | [ADR 0098](adr/0098-device-capabilities-are-a-named-set.md), [ADR 0104](adr/0104-a-heaters-poll-reads-what-its-reading-rows-select.md) |
| `sensor_zones.py` | The `zones:` list of a `sensor:` entry: its schema, the zone checks, and the conversion of the deprecated flat zone keys with its warning. | [ADR 0176](adr/0176-a-unit-with-zones-lists-them-in-one-entry-and-a-reading-is-addressed-by-its-zone.md) |
| `generated_entities.py` | `declare_generated_entity()` and `create_generated_entity()`, the one place a generated entity is declared and created. | [ADR 0136](adr/0136-a-generated-entity-declares-every-id-it-needs-and-is-created-in-one-place.md) |
| `device_tables.py` | The device-kind and capability tables the codegen reads instead of the C++, with the lookups over them, free of ESPHome imports: `DEVICE_FEATURES`, `DEVICE_READINGS`, `DEVICE_TYPE_OPTIONS`; sync tests keep them equal. | [ADR 0098](adr/0098-device-capabilities-are-a-named-set.md), [ADR 0166](adr/0166-optional-yaml-keys-are-one-table-that-validation-and-the-suggested-yaml-read.md) |
| `optional_keys.py` | One row for each optional YAML key of a platform with the one condition that validation and the suggested YAML read, and the derived sentence naming the kinds a key needs; no ESPHome imports. | [ADR 0166](adr/0166-optional-yaml-keys-are-one-table-that-validation-and-the-suggested-yaml-read.md) |
| `hub_validators.py` | The option tables and field validators of the hub block, the mirrors `MANUFACTURER_OPTIONS`, `MANAGEMENT_ACTIONS` and `HUB_EVENTS` (sync tests keep them equal), and the re-export of `device_tables.py`. | [ADR 0138](adr/0138-actions-and-events-are-also-reached-from-the-devices-own-automations.md) |
| `sensor.py`, `final_validation.py` | The `sensor:` entry that declares a device with no other main entity, and the whole-YAML check that every device has one main entity. | |
| `hub_automations.py` | The generated automation actions and triggers. | [ADR 0138](adr/0138-actions-and-events-are-also-reached-from-the-devices-own-automations.md) |

## Where a change goes

- **A device kind or capability:** a row of the type table in `device_types.h`, its row in the `DEVICE_FEATURES` mirror of `device_tables.py` (an unconfirmed kind also in `EXPERIMENTAL_KINDS`) and its row in the node-type table of [Device types](device-types.md). A new capability is one `DeviceFeature` enumerator, the rows that carry it and its name in `FEATURES`. `tests/sync/device_features_sync_test.cpp` and `tests/sync/docs_node_type_table_sync_test.cpp` check the mirror and the docs table ([ADR 0059](adr/0059-device-capabilities-come-from-the-type-table.md), [ADR 0098](adr/0098-device-capabilities-are-a-named-set.md)).
- **A unit with zones:** the zone limit in the type table, the scope and distance of the reading rows and their mirror ([Adding a unit with zones](contributing.md#adding-a-unit-with-zones)).
- **An optional YAML key:** a row of `optional_keys.py` (a reading's key comes from its `DEVICE_READINGS` row); the check and the message follow ([Adding an optional YAML key](contributing.md#adding-an-optional-yaml-key), [ADR 0166](adr/0166-optional-yaml-keys-are-one-table-that-validation-and-the-suggested-yaml-read.md)).
- **A device reading:** rows of `device_readings.h` and of its mirror `DEVICE_READINGS`, never new entity code. The steps are in [Adding a device reading](contributing.md#adding-a-device-reading).
- **A device command:** a `queue_*` method of a port in `hub_ports.h` that queues a `PendingOperationType` in the `OperationQueue`, its case in `hub_operations.cpp`, the command in `ActuatorController`, and the hub's override in the public-surface tests (last item). A heater setting is a step of a `HeaterWriteRequest` instead ([ADR 0141](adr/0141-radio-work-is-never-nested-and-a-heater-write-is-a-queued-request.md)). A pure frame check goes into the `decisions_*.h` header of its concern.
- **A hub action:** a row of the action table in `ManagementActions`, its row in the `MANAGEMENT_ACTIONS` mirror, its section in [Hub actions](configuration/actions.md) and its block in `config/examples/mqtt-actions.yaml`; `tests/sync/management_actions_sync_test.cpp` checks all four ([ADR 0138](adr/0138-actions-and-events-are-also-reached-from-the-devices-own-automations.md)).
- **A radio driver:** a `RadioDriver` implementation in its own `radio_*` files with its chip constants and a scripted-SPI test double, its user-tunable defaults in `tuning_config.h`, its `radio_type` value in `RADIO_TYPE_OPTIONS` of `hub_validators.py` (and in `SPI_RADIO_TYPES` for a chip on the SPI bus), and its construction in `hub_core.cpp` `setup()`, the only place that names a driver class.
- **A public method of the hub:** its row, with what it may do, in `tests/sync/hub_public_surface_sync_test.cpp`. A method that runs an exchange at once stays out of the public part, and `tests/hub/hub_public_surface_test.cpp` gets a check that holds it there ([ADR 0143](adr/0143-no-entity-runs-radio-work.md)).

## Design decisions

The reasons behind the choices on this page, with the options considered and their trade-offs, are in the decision records. Start there for why something is built the way it is.

<!-- doxygen-subpages -->
- [Architecture Decision Records](adr/README.md)
<!-- /doxygen-subpages -->

## Layering rules

These invariants keep the layers independent; changes preserve them.

1. The protocol layer is radio-agnostic: no chip names, chip registers or driver behavior in `proto_*` files, in code or in comments. `proto_timing.h` holds only chip-neutral protocol timing.
2. The controller layer is chip-agnostic: hub and engine code reaches the radio only through `RadioDriver` virtuals such as `response_preamble()`, `hop_dwell_ms()`, `has_fast_tx_rx_turnaround()`, `run_idle_scan()`, `tx_air_time_us()` and `apply_tuning()`. Chip-specific behavior belongs in a driver override, not in an `if (chip == …)` branch; `chip_name()` is for logging only.
3. A transmission is described in chip-neutral terms on `RadioTxConfig`: its channel, preamble length, clear-channel threshold ([ADR 0045](adr/0045-listen-before-talk-is-part-of-sending.md)) and wake-up level (`TxWake`), so a driver never infers intent from a preamble length. Every preamble is set as a duration, and each driver converts it with `preamble_bits_per_byte()` ([ADR 0097](adr/0097-every-preamble-is-set-as-a-duration-the-same-on-every-radio.md)). The driver states how long a transmission takes and how a channel reading is taken (`measure_channel_level()`, `cca_settle_us()`), and an attempt without a reading fails ([ADR 0135](adr/0135-a-radio-may-have-no-reading-and-an-attempt-without-one-fails.md)). So a request's channel access reads the same on every chip ([ADR 0096](adr/0096-the-hubs-requests-take-a-free-channel-and-are-never-forced-onto-a-busy-one.md)), and the engine starts a try only if it ends inside the exchange budget ([ADR 0044](adr/0044-chip-neutral-transmit-intent-wake-level-idle-scanning-and-air-time.md)).
4. Chip-specific constants live in the driver header (`radio_sx1276_chip.h` for both SX1276 drivers, `radio_sx1262.h`, `radio_lr1121.h`) or, when they are user-tunable defaults, next to their `TuningConfig` fields in `tuning_config.h`.
5. The composition root is `hub_core.cpp` `setup()`: the only place that names concrete driver classes, selected by the required `radio_type` YAML field (`sx1276`, `sx1276_software`, `sx1262`, `lr1121` or `bridle`, which builds `RadioBridle` over a `UartByteStream` with the profile `bridle_band` names). A co-processor has no SPI bus, so `setup()` registers the SPI device only when there is one, and a configuration without a co-processor compiles none of the Bridle code ([ADR 0047](adr/0047-home-io-control-drives-a-bridle-co-processor-as-one-more-radio-driver.md), [ADR 0048](adr/0048-io-868-over-bridle.md)).
6. Only the hub's own `hub_*.cpp` files include the hub's private `hub_internal.h`; collaborators and entities use `log_helpers.h` and `entity_helpers.h`. Only the hub's own files and the tuning entities reach `hub_core.h`, directly or through another header: the entity platforms (`platform_*`) use the hub only through `hub_ports.h` ([ADR 0084](adr/0084-entities-reach-the-hub-only-through-ports.md)), and the management actions reach it through `ManagementActionsHub`. Only `native_api_link.h` and `native_api_link.cpp` include an ESPHome API header or name `api::` ([ADR 0137](adr/0137-the-native-api-is-an-optional-link-behind-one-collaborator.md)).
7. Protocol files include only protocol headers. Radio files include only protocol and radio headers and the chip-neutral `tuning_config.h`, `log_frame.h` and `redaction.h`. The wire protocol reaches no `device_*` header, directly or through another header, and device knowledge includes only `proto_*` and `device_*` headers ([ADR 0158](adr/0158-device-knowledge-is-a-layer-above-the-wire-protocol.md)). `make unit-test` also compares the symbol tables of the built objects: a `proto_*` or `radio_*` object that uses a function or variable a `device_*` file defines out of line fails, even when no include shows it.
8. `make include-graph` (part of `make lint`) fails on a break of rules 6 and 7. Its lists in `scripts/check-include-graph.py` are the one place to widen them, each entry with its reason: `HUB_CORE_ALLOWLIST` for the files that reach `hub_core.h`, `RADIO_EXTRA_HEADERS` for the radio support headers. The native API rule has no list: a file that needs the API is a sign that the link should offer it.
9. Doxygen follows the layering: an abstract interface (`RadioDriver`, a protocol header) is documented in contract terms, and the chip-specific why (measured values, validated workarounds) goes on the driver override or on the constant in the driver or tuning header. Every new source file starts with `@file`, `@brief` and an `@ingroup` naming a group of `doxygen_groups.h`, and a new part gets its entry on this page.

## Request flow

1. A YAML declaration is validated by the Python modules of [Python Code Generation](https://laberning.github.io/home_io_control/group__hioc__codegen.html).
2. ESPHome codegen wires the declarations to runtime C++ objects: `IOHomeControlComponent`, the entities such as `IOHomeCover`, `IOHomeLight`, `IOHomeLock`, `IOHomeSwitch`, `IOHomeFan`, `IOHomeClimate` and `IOHomeWaterHeater`, and the generated companions. Hub-level options such as `home_io_control.discover_and_pair_button: true` create their own entities, for example `IOHomeDiscoverButton`, and compile to nothing when the option is absent.
3. Entities call into the hub through the port methods of `hub_ports.h` (`HubDevicePort`, `HubHeatingPort`, `HubControlPort`), documented in [Controller Layer](https://laberning.github.io/home_io_control/group__hioc__hub.html).
4. The hub and its collaborators build protocol frames with the helpers of [Protocol Layer](https://laberning.github.io/home_io_control/group__hioc__protocol.html) and send them, through the `ExchangeEngine`, to a concrete backend of [Radio Driver Layer](https://laberning.github.io/home_io_control/group__hioc__radio.html).
5. Replies, passive updates and authenticated inbound messages are parsed through the same protocol layer and merged into the shared device registry before the entity callbacks publish state to Home Assistant.

## Idle receive

While nothing else runs, the hub listens for one-way remotes and for reports a device sends on its own, and moves the receiver across the three hop channels. The channel changes every 2.7 ms (`HOP_TIME_US`), the dwell a short start preamble is sized for, so a remote's copies are heard whichever channel it uses.

The hop runs from the component's `loop()`, which ESPHome runs only every 16 to 30 ms unless a component asks for more, so the hub holds a continuous-loop request (`HighFrequencyLoopRequester`) while its radio is set up and has not failed, decided by `decisions::wants_continuous_loop()` ([ADR 0086](adr/0086-the-idle-receiver-keeps-the-loop-running-so-its-channel-scan-follows-the-protocol-dwell.md)). The cost is that the ESP32's loop task runs without sleeping between passes.

A frame arriving, or a start preamble whose sync word is still to come, holds the channel. The preamble hold is one short slice that the receiver renews while the preamble is detected again, up to a bound that covers a wake-up preamble (`PreambleHold` in [radio_preamble_hold.h](../components/home_io_control/radio_preamble_hold.h), used by every driver). A radio that scans by itself ([ADR 0044](adr/0044-chip-neutral-transmit-intent-wake-level-idle-scanning-and-air-time.md)) is not hopped from the host. Exchanges, discovery and the key-extraction listen keep their own blocking waits.

## One-way send path

A 1W command comes from a generated button, the `oneway_set_position`, `oneway_set_tilt` and `oneway_set_position_and_tilt` actions, an Enroll press or the `oneway_remove_controller` action. Each enters the `OperationQueue` as a one-way operation keyed by the controller identity ([ADR 0013](adr/0013-blocking-exchange-on-the-esphome-loop.md)). At the queue front, `hub_operations.cpp` runs it through `IOHomeControlComponent::execute_oneway_()`, which marks the radio busy for the whole send and records it as 1W activity, so background polls back off for the hub's own burst as they do for a remote's.

`OneWayTransmitter` does the rest and awaits nothing. It resolves the identity, reserves one sequence in the flash-backed `OneWaySequenceStore`, and has the `proto_commands` builders make and sign the frame. `send_burst()` sends the same frame four times on channel 2; `oneway_burst_copy_shape()` gives each copy its preamble and low-power flag from the identity's power class. Every copy goes through `ExchangeEngine::transmit_frame()` and so gets the listen-before-talk check of any start frame.

The burst blocks the loop and feeds the watchdog before each copy. It takes about 0.1 s (four short copies) or about 0.6 s (one wake-up copy, three short ones), the same on every radio. A report callback, fired once per command, feeds the "Last 1W Command" sensor and the one-way light and cover; the operation queue gives each command a ticket that its report carries. The enrollment gestures are sequences of such bursts: two for the Somfy gesture, six for the VELUX one.

## One piece of radio work at a time

Every radio exchange blocks the ESPHome loop ([ADR 0013](adr/0013-blocking-exchange-on-the-esphome-loop.md)), and an automation can still run in the middle of one: on a log line the exchange writes, on a sensor value it publishes, or on the result of a hub action. What such an automation starts must not open a second exchange inside the first.

`IOHomeControlComponent::send_and_receive_()`, where every hub exchange starts, asks `radio_work_running()` first (the hub's busy state, or a hub action's own radio work) and refuses when the answer is yes: nothing is sent, the exchange ends as `ExchangeOutcome::REFUSED`, and one error line names the device. Nothing reaches that check in normal operation, so it is a safety net. `exchange_and_record_()` ends a refused exchange as a failed one without touching the device's link health or counters, because the device was never asked ([ADR 0141](adr/0141-radio-work-is-never-nested-and-a-heater-write-is-a-queued-request.md)).

Radio work starts from outside the hub in two ways only: a command is queued (`queue_*`, `send_oneway_*`, `queue_heater_write()`), or a hub action starts through `ManagementActions::run()`, which is refused while radio work runs. An action's own calls into the hub's exchange path are its work and are not refused; the hub marks itself busy for each. The hub's methods that run an exchange at once are not public. The actions reach the few they need through `ManagementActionsHub`, a struct of calls that holds no hub pointer ([ADR 0143](adr/0143-no-entity-runs-radio-work.md)). `tests/hub/hub_public_surface_test.cpp` holds each of those methods out of the public part of the hub, and `tests/sync/hub_public_surface_sync_test.cpp` lists every public method with what it may do.

## Heater write path

A heater entity does not run a radio exchange from its control handler. It builds a `HeaterWriteRequest`, the device and the steps to write, and hands it to `HubHeatingPort::queue_heater_write()`, which returns a ticket at once. The request enters the `OperationQueue` as a `HEATER_WRITE`, a control operation that runs ahead of waiting polls. A newer request replaces the device's last waiting request only when it writes everything that one writes; any other request queues behind it, so the writes of one device keep their order.

A write to a unit whose commands wait stays queued while its data transport is busy, and holds the later writes of that unit only; it goes back into the queue when the unit answers busy ([ADR 0178](adr/0178-a-command-to-a-unit-with-busy-thermostats-waits-in-the-queue-and-is-tried-again.md)). The behaviour is untested on hardware.

When the radio is free the hub's loop pops the operation and `HeaterController::run_write()` writes the steps in order: a register through `send_heating_command()`, a reading through `write_value()` ([ADR 0142](adr/0142-a-write-names-the-readings-it-changes-and-a-queued-step-can-carry-a-condition.md)). It then reads back the acknowledged register steps and reports through the hub's heater write report subscription, with the ticket and the origin of the request.

Every step is reported twice: when the heater accepted the write or did not, and when the step is over after its read-back. A third report says the request is over. An entity takes the reports of its own origin and counts its open requests with `HeaterWriteFollower`. It shows a requested value at once and lets the reports and readings end it ([ADR 0179](adr/0179-a-heater-entity-shows-a-requested-value-until-the-device-answers.md)). The water heater queues up to three steps (mode, away, target), and its target step carries the condition that the heater takes a target now, judged by `water_heater_takes_target()`.

The climate entity queues up to four steps, each carrying what the user asked for and no plan ([ADR 0143](adr/0143-no-entity-runs-radio-work.md)). `run_write()` runs a climate step as one sequence: the read of what the heater runs, `plan_heating_write()` on what the hub then knows, the write and its read-back. A request that plans no write is logged with the reason and reported as not sent. The `heating_control` action runs inside the action and calls the controller's register functions.

A towel dryer's boost and drying lengths are the one setting the hub keeps for a device with no readable place for it ([ADR 0153](adr/0153-a-towel-dryers-run-length-is-a-setting-the-hub-keeps.md)). The `IOHomeRunLengthNumber` entity saves it through ESPHome's preferences and hands it to the hub at boot with `HubHeatingPort::set_run_length()`. After `run_write()` has written a preset that names a run-length reading and the read-back shows the run on (`timed_run_is_on()`), it writes the held length inside the same request.

```mermaid
flowchart LR
    E["heater entity<br/><i>builds a request</i>"] --> Q["OperationQueue<br/><i>HEATER_WRITE, ticket</i>"]
    Q --> C["HeaterController::run_write()<br/><i>writes, reads back</i>"]
    C --> X["hub exchange<br/><i>refuses while radio work runs</i>"]
    C -.->|"report by origin"| E
    C -.->|"readings"| E
```

## Home Assistant action surface

Hub-level operations that should not become permanent entities are hub actions, such as `rename_device`, `scan_paired_devices` and `heating_control`; [Hub actions](configuration/actions.md) lists them all with their fields. Home Assistant reaches them through ESPHome's native API, which is optional ([ADR 0006](adr/0006-management-actions-as-native-api-actions.md), [ADR 0137](adr/0137-the-native-api-is-an-optional-link-behind-one-collaborator.md)). The diagnostic probe actions `probe_device` and `probe_sweep` are offered only with `home_io_control.diagnostic_probes: true`, and without it the probe operation itself refuses them, so every caller gets the same failed result.

They are one table in `ManagementActions` that names no API type: each row has the action's name, its argument names, whether it needs `diagnostic_probes: true`, and a call that takes the arguments as strings and returns the result. `run()` is the only way an action starts: it finds the row, checks the argument count, calls it and publishes the result once. For an action that only queues its command for a cover, such as `force_open_device`, the result is published when the queued operation has finished and the hub has reported it by ticket as a `CoverOperationReport` ([ADR 0155](adr/0155-a-queued-actions-result-waits-for-the-devices-answer.md)).

`NativeApiLink` registers every row with Home Assistant through one descriptor class, so adding an action is one row in the table. The same table is the source of the automation actions `home_io_control.<action>`: `hub_automations.py` registers one per row of its mirror `MANAGEMENT_ACTIONS`, and a sync test keeps the mirror, the actions page and the example wiring file equal to the table ([ADR 0138](adr/0138-actions-and-events-are-also-reached-from-the-devices-own-automations.md)).

`IOHomeControlComponent` starts the registration through its `NativeApiLink` collaborator. Every result leaves through `HubEvents`; the link sends it as `esphome.home_io_control_action_result`, and the same exit carries a remote press as `esphome.home_io_control_sender_event`. The component enables the native API compile-time flags itself when `api:` is in the configuration, so user YAML needs only a normal `api:` block. Without `api:` the link is empty, the hub logs once at start that actions and events are not available, and results and presses are still logged.

The device's own automations are the second way in and out, with or without `api:`: an automation action calls `run()` through the control port, and `on_action_result:` and `on_sender_event:` are listeners on `HubEvents`. The remote-press allowlist sits in front of the exit, so a sender that is not in `exposed_senders:` reaches neither the event nor the trigger ([ADR 0016](adr/0016-sender-events-are-opt-in-by-allowlist.md)).

```mermaid
flowchart LR
    HA["Home Assistant action"] --> L["NativeApiLink"]
    AU["automation action"] --> R
    L --> R["ManagementActions::run()"]
    R --> E["HubEvents"]
    P["Remote press"] --> E
    E --> L
    E --> TR["on_action_result,<br/>on_sender_event"]
    L --> EV["Home Assistant event"]
```

How to call each action from Home Assistant, with its fields and result event, is in [Hub actions](configuration/actions.md), and how to call them from the device's own automations is in [Calling an action from the device's own automations](configuration/actions.md#calling-an-action-from-the-devices-own-automations).

## Device-name flows

The device-name feature has separate read and write paths that share the same cached UTF-8 registry field.

### Read path

1. Every device-bound entity (cover, light, lock, switch, fan, climate, water heater) generates a companion diagnostic text sensor.
2. That sensor schedules a boot-time `GET_NAME` request through the hub's normal queued-operation path. The hub drops it for a low-power device it sends no status read.
3. `CMD_GET_NAME_RESP` is decoded from Latin-1 wire bytes into cached UTF-8 text in the shared `IoDevice` record.
4. The same device callback fan-out used by the primary entities updates the generated text sensor in Home Assistant.
5. Name-request failures are isolated from movement/status behaviour; unsupported devices keep an empty cached name.

### Write path

1. Home Assistant calls the node-scoped native API action `esphome.<node_name>_rename_device`, or an automation runs `home_io_control.rename_device`; both start it through `ManagementActions::run()`.
2. `ManagementActions` validates the supplied IO-Homecontrol device ID and normalizes the requested UTF-8 name into the protocol's fixed Latin-1 payload.
3. `ManagementActions` sends an authenticated `CMD_SET_NAME` exchange through the shared `ExchangeEngine`, like the other management operations.
4. A successful acknowledgement triggers an immediate `GET_NAME` readback, which the hub runs through `ManagementActionsHub`, so the cached `IoDevice.name` field stays authoritative.
5. `run()` publishes the result once through `HubEvents`, with success, verification and any decoded device refusal; the native API link sends it as `esphome.home_io_control_action_result`, so an automation can react without always-visible helper entities.

## Main source anchors

The anchors are grouped by layer. Each entry names the file and what it holds; the contract is in the file's Doxygen comment.

### Controller files

- Hub entry point: `IOHomeControlComponent` in [hub_core.h](../components/home_io_control/hub_core.h)
- Authenticated exchange engine: [exchange_engine.h](../components/home_io_control/exchange_engine.h). It logs nothing while it waits for a reply it provoked, and the frame log is held across the exchange ([ADR 0111](adr/0111-nothing-is-logged-while-the-hub-waits-for-a-reply-it-provoked.md)).
- Frame log and its hold, `FrameLogHoldScope`, which every other transmit-then-wait step uses; a new engine or step that waits for a provoked reply holds the same way: [log_frame.h](../components/home_io_control/log_frame.h)
- Transmit observer (every sent frame and listen-before-talk deferral, reported from the engine's single TX path): [transmit_observer.h](../components/home_io_control/transmit_observer.h)
- Overheard-frame observer (a parsed frame a wait ignores as unrelated, reported to the hub, which keeps the one-way ones): [overheard_frame_observer.h](../components/home_io_control/overheard_frame_observer.h)
- Pairing engine: [pairing_engine.h](../components/home_io_control/pairing_engine.h)
- Key pull (ask a device for its key and have it prove it holds it): [pairing_key_pull.h](../components/home_io_control/pairing_key_pull.h)
- Key-holder search (heater probe, roll-call under a key, registration): [pairing_key_holders.h](../components/home_io_control/pairing_key_holders.h)
- Identity step (a paired or scanned device asked for its product number and its name, so the printed block can name its model; it only suggests): [identity_step.h](../components/home_io_control/identity_step.h), with its bounds in [decisions_identity.h](../components/home_io_control/decisions_identity.h) ([ADR 0167](adr/0167-a-device-suggests-its-model-and-the-yaml-declares-it.md))
- Steps the pairing parts share: [pairing_steps.h](../components/home_io_control/pairing_steps.h)
- Key-extraction responder (device-role pairing mirror, pure rules): [pairing_responder.h](../components/home_io_control/pairing_responder.h); impure half (arming, throwaway node ID, auto-off, result log): [key_extraction_responder.h](../components/home_io_control/key_extraction_responder.h)
- Exchange and auth state types: [hub_exchange.h](../components/home_io_control/hub_exchange.h); pairing state types: [hub_pairing.h](../components/home_io_control/hub_pairing.h)
- Status payload layout: [hub_status_layout.h](../components/home_io_control/hub_status_layout.h)
- Pairing telemetry recorder: [pairing_telemetry.h](../components/home_io_control/pairing_telemetry.h); pairing traffic advisor: [pairing_advisor.h](../components/home_io_control/pairing_advisor.h)
- Key-material redaction helpers: [redaction.h](../components/home_io_control/redaction.h)
- Quiet level of the idle channels and the busy limit learned from it ([ADR 0096](adr/0096-the-hubs-requests-take-a-free-channel-and-are-never-forced-onto-a-busy-one.md)): [channel_quiet_level.h](../components/home_io_control/channel_quiet_level.h)
- Pure decision helpers, one header per concern, in namespace `decisions`, with no umbrella header (every includer names the headers it uses):
  - Reply classification inside an exchange, device-event and subscription answers: [decisions_exchange.h](../components/home_io_control/decisions_exchange.h)
  - Channel access of a request: the channels it may use, the back-off, the access time, whether silence is evidence ([ADR 0096](adr/0096-the-hubs-requests-take-a-free-channel-and-are-never-forced-onto-a-busy-one.md), [ADR 0132](adr/0132-a-radio-describes-its-band-and-the-hubs-rules-read-it.md), [ADR 0133](adr/0133-pairing-and-the-key-pull-open-their-sessions-through-channel-access.md)): [decisions_channel.h](../components/home_io_control/decisions_channel.h)
  - Attempt plans, retry safety, the poll backoff ladder, the low-power wake belief: [decisions_attempts.h](../components/home_io_control/decisions_attempts.h)
  - Pairing discovery and key-step classification, the key-pull and key-verify replies: [decisions_pairing.h](../components/home_io_control/decisions_pairing.h)
  - One-way duplicate filter, background-poll deferral, the pairing-gesture shape, the assumed-state cover and its travel estimate ([ADR 0127](adr/0127-a-one-way-cover-shows-a-position-from-its-travel-time.md)): [decisions_oneway.h](../components/home_io_control/decisions_oneway.h)
  - Automation lock of a cover ([ADR 0156](adr/0156-the-hub-asks-a-covers-motor-whether-automations-are-locked.md)): [decisions_automation_lock.h](../components/home_io_control/decisions_automation_lock.h)
  - Rain rules, execution state, stopped reports, overheard commands, poll timer ids, the heater model check: [decisions_status.h](../components/home_io_control/decisions_status.h)
  - A register answer that repeats the reply before it ([ADR 0104](adr/0104-a-heaters-poll-reads-what-its-reading-rows-select.md)): [decisions_registers.h](../components/home_io_control/decisions_registers.h)
  - A write to a unit whose data transport other controllers use: run, wait or give up ([ADR 0178](adr/0178-a-command-to-a-unit-with-busy-thermostats-waits-in-the-queue-and-is-tried-again.md)): [decisions_transport.h](../components/home_io_control/decisions_transport.h)
  - Keeping a register heater's clock in step ([ADR 0144](adr/0144-the-hub-keeps-a-register-heaters-clock-in-step-with-an-optional-time-source.md)): [decisions_clock.h](../components/home_io_control/decisions_clock.h)
- One-way wire profiles per manufacturer (`ONEWAY_WIRE_PROFILES`, checked against the codegen's list by a sync test): [oneway_controller.h](../components/home_io_control/oneway_controller.h)
- Hub log and format helpers: [log_helpers.h](../components/home_io_control/log_helpers.h); conversions and device bookkeeping shared by hub, collaborators and entities: [entity_helpers.h](../components/home_io_control/entity_helpers.h)
- Device registry: [device_registry.h](../components/home_io_control/device_registry.h)
- Operation queue: [operation_queue.h](../components/home_io_control/operation_queue.h); the data of a heater write request and its reports: [heater_write_request.h](../components/home_io_control/heater_write_request.h); the report of a queued cover operation: [cover_operation_report.h](../components/home_io_control/cover_operation_report.h)
- Status poll policy: [status_poll_policy.h](../components/home_io_control/status_poll_policy.h); periodic poll policy: [periodic_poll_policy.h](../components/home_io_control/periodic_poll_policy.h)
- One-way receive state: [oneway_receiver.h](../components/home_io_control/oneway_receiver.h); device event log: [last_device_event.h](../components/home_io_control/last_device_event.h)
- Management actions (the action table, `run()` and `ManagementActionsHub`): [management_actions.h](../components/home_io_control/management_actions.h), with the shared result type in [management_helpers.h](../components/home_io_control/management_helpers.h)
- Hub events and the field names and builders of their maps: [hub_events.h](../components/home_io_control/hub_events.h), [hub_event_fields.h](../components/home_io_control/hub_event_fields.h)
- Native API link: [native_api_link.h](../components/home_io_control/native_api_link.h)
- Automation actions and triggers (`home_io_control.<action>`, `on_action_result:`, `on_sender_event:`; the Python side is [hub_automations.py](../components/home_io_control/hub_automations.py)): [automation.h](../components/home_io_control/automation.h)
- Commands to actuators: [actuator_controller.h](../components/home_io_control/actuator_controller.h); its hub-free test double is `tests/support/actuator_controller_fixture.h`
- Scheduled device readings: [reading_poller.h](../components/home_io_control/reading_poller.h); its test double is `tests/support/device_reading_poller_fixture.h`
- Automation lock of a cover: [automation_lock_tracker.h](../components/home_io_control/automation_lock_tracker.h); its test double is `tests/support/automation_lock_tracker_fixture.h`
- Heating and hot water (the status decoders are in `heater_controller_status.cpp`): [heater_controller.h](../components/home_io_control/heater_controller.h); its test double is `tests/support/heater_controller_fixture.h`
- Diagnostic probes (probe table, `probe_device`, `probe_sweep`, the `read_object` transfer): [diagnostic_probes.h](../components/home_io_control/diagnostic_probes.h)
- Data-transport reads (the pure session of one read and the queued reader): [transfer_session.h](../components/home_io_control/transfer_session.h), [transfer_reader.h](../components/home_io_control/transfer_reader.h)
- Data-transport writes (the pure session of one write, run by the heater controller): [transfer_write_session.h](../components/home_io_control/transfer_write_session.h)
- Injected hub capabilities for collaborators that hold no hub pointer: [hub_hooks.h](../components/home_io_control/hub_hooks.h)
- Keyed roll-call sweep and the reports built from it: [roll_call.h](../components/home_io_control/roll_call.h)
- One-way transmit: [oneway_transmitter.h](../components/home_io_control/oneway_transmitter.h), [oneway_sequence_store.h](../components/home_io_control/oneway_sequence_store.h); receive-only key adoption: [oneway_key_adoption.h](../components/home_io_control/oneway_key_adoption.h)
- LR1121 firmware update (compile-gated): [lr1121_firmware_update_controller.h](../components/home_io_control/lr1121_firmware_update_controller.h) orchestrates, [lr1121_firmware_decisions.h](../components/home_io_control/lr1121_firmware_decisions.h) holds the pure acceptance rules
- Bridle co-processor update (compile-gated by `IOHOME_COPROCESSOR_FIRMWARE_UPDATE`): [coprocessor_firmware_update_controller.h](../components/home_io_control/coprocessor_firmware_update_controller.h) with the two-press confirmation, built by `coprocessor_update_codegen.py` and `kite_firmware.py`, the download shared in `firmware_fetch.py`

### Radio driver files

- Radio abstraction (`RadioDriver`, `RadioTxConfig`, `TxResult`, `ByteStreamAccess`, and `RadioCaptureInfo`, whose RSSI is the frame's own level or unknown, [ADR 0112](adr/0112-a-frames-rssi-is-its-own-or-unknown.md)): [radio_interface.h](../components/home_io_control/radio_interface.h)
- SX1276 driver: [radio_sx1276.h](../components/home_io_control/radio_sx1276.h)
- SX1276 driver with software framing: [radio_sx1276_software.h](../components/home_io_control/radio_sx1276_software.h), chip access in [radio_sx1276_chip.h](../components/home_io_control/radio_sx1276_chip.h)
- SX1262 driver: [radio_sx1262.h](../components/home_io_control/radio_sx1262.h)
- LR1121 driver: [radio_lr1121.h](../components/home_io_control/radio_lr1121.h)
- Software PHY for chips without hardware IoHomeOn framing: [radio_soft_phy.h](../components/home_io_control/radio_soft_phy.h); its shared driver flow: [radio_soft_phy_driver_base.h](../components/home_io_control/radio_soft_phy_driver_base.h)
- Bridle wire codec (compiled only under `IOHOME_BRIDLE`): [radio_bridle_codec.h](../components/home_io_control/radio_bridle_codec.h)
- Byte stream over an ESPHome UART (the only file that includes ESPHome's UART headers): [uart_byte_stream.h](../components/home_io_control/uart_byte_stream.h)
- Bridle radio driver, `RadioBridle`: [radio_bridle.h](../components/home_io_control/radio_bridle.h); its PHY profile interface: [radio_bridle_phy.h](../components/home_io_control/radio_bridle_phy.h)
- 2.4 GHz PHY profile and band (`IO_2G4_BAND`): [radio_io2g4_phy.h](../components/home_io_control/radio_io2g4_phy.h); 868 MHz PHY profile on a `gfsk_raw` radio: [radio_io868_gfsk_phy.h](../components/home_io_control/radio_io868_gfsk_phy.h)
- Bridle trace lines, written through the frame log's hold: [radio_bridle_trace.h](../components/home_io_control/radio_bridle_trace.h)
- Bridle firmware update ([ADR 0150](adr/0150-the-hub-updates-its-bridle-coprocessor-through-the-loader.md)): pure rules in [radio_bridle_update.h](../components/home_io_control/radio_bridle_update.h), the operation in `radio_bridle_update.cpp`
- Bridle codes (message types, params, error codes), the generated header of a [Bridle](https://github.com/laberning/bridle/blob/bridle-v0.12.0/README.md) release, updated only by `scripts/bridle-update.sh`: `radio_bridle_protocol.h`
- Renewable idle preamble hold: [radio_preamble_hold.h](../components/home_io_control/radio_preamble_hold.h); preemption-safe poll helper for blocking radio waits: [radio_poll.h](../components/home_io_control/radio_poll.h)

### Protocol and device files

- Protocol frame model: [proto_frame.h](../components/home_io_control/proto_frame.h)
- Device capabilities: [device_features.h](../components/home_io_control/device_features.h); the rows, the lookup and the named-position table: [device_types.h](../components/home_io_control/device_types.h); the Python mirror is `FEATURES`, `DEVICE_FEATURES` and `EXPERIMENTAL_KINDS` in [device_tables.py](../components/home_io_control/device_tables.py).
- Device kinds: [proto_device_kinds.h](../components/home_io_control/proto_device_kinds.h); the runtime device record and the name lookups: [device_model.h](../components/home_io_control/device_model.h)
- Ready-to-paste device YAML: [device_yaml_snippet.h](../components/home_io_control/device_yaml_snippet.h)
- Private register transport: [proto_private_registers.h](../components/home_io_control/proto_private_registers.h)
- A heater's clock: [device_heater_clock.h](../components/home_io_control/device_heater_clock.h). The hub gets the local time through one seam, `IOHomeControlComponent::set_time_source()`, which the generated code instantiates with the `time:` entry named by `time_id:`; no component file includes ESPHome's time component ([ADR 0144](adr/0144-the-hub-keeps-a-register-heaters-clock-in-step-with-an-optional-time-source.md)).
- Value codecs: [proto_value_codecs.h](../components/home_io_control/proto_value_codecs.h)
- Device readings: [device_readings.h](../components/home_io_control/device_readings.h); the Python mirror is `DEVICE_READINGS` in [device_tables.py](../components/home_io_control/device_tables.py); the generic entities that show a reading: [platform_device_readings.h](../components/home_io_control/platform_device_readings.h). The values live in the device record's reading store, `IoDevice::reading_values` in [device_model.h](../components/home_io_control/device_model.h), and only `store_reading()`, `clear_reading()`, `mark_reading_absent()` and `ask_reading()` write it.
- Domestic hot water wire facts: [device_dhw.h](../components/home_io_control/device_dhw.h); its registers are rows of [device_heating.h](../components/home_io_control/device_heating.h)

### Tuning and integration files

- Runtime tuning config: [tuning_config.h](../components/home_io_control/tuning_config.h); parameter registry: [tuning_registry.h](../components/home_io_control/tuning_registry.h); number and select entities: [tuning_entities.h](../components/home_io_control/tuning_entities.h)
- Hub ports (the three interfaces the entities reach the hub through): [hub_ports.h](../components/home_io_control/hub_ports.h)
- Shared entity mixins: [platform_entity_base.h](../components/home_io_control/platform_entity_base.h)
- Sensor-only device entry: [platform_device_sensor.h](../components/home_io_control/platform_device_sensor.h); codegen in [sensor.py](../components/home_io_control/sensor.py); the whole-YAML checks in [final_validation.py](../components/home_io_control/final_validation.py)
- Water heater entity, its heating-source sensor and its boost switch: [platform_water_heater.h](../components/home_io_control/platform_water_heater.h); codegen in [water_heater.py](../components/home_io_control/water_heater.py)
- ESPHome hub schema and `to_code()`: [__init__.py](../components/home_io_control/__init__.py)
- Hub YAML keys and generated C++ handles: [hub_names.py](../components/home_io_control/hub_names.py)
- Hub option tables and field validators, and the mirrors `MANAGEMENT_ACTIONS` and `HUB_EVENTS`: [hub_validators.py](../components/home_io_control/hub_validators.py); the device-kind tables: [device_tables.py](../components/home_io_control/device_tables.py); the optional keys: [optional_keys.py](../components/home_io_control/optional_keys.py)
- 1W controller identities: [oneway_controllers.py](../components/home_io_control/oneway_controllers.py)
- Hub-flag entities (arming switches, pairing and scan buttons): [hub_entities.py](../components/home_io_control/hub_entities.py)
- LR1121 firmware-update codegen: [lr1121_update_codegen.py](../components/home_io_control/lr1121_update_codegen.py)
- Shared platform codegen: [platform_common.py](../components/home_io_control/platform_common.py)
- Declaring and creating the entities the codegen generates: [generated_entities.py](../components/home_io_control/generated_entities.py)

## Test corpus

A versioned corpus of real captured IO-Homecontrol frames lives at `tests/corpus/captures/<phase>/<id>.yaml`, one YAML file per scenario, with `filename == id` and `id = <subject>_<phase>[_<scenario>][_<chip>]`. The naming convention and the contribution workflow are in `tests/corpus/README.md`; the closed phase vocabulary and the registered subject set are in `scripts/corpus/naming.py`.

`scripts/corpus/build.py` renders the YAML captures into a git-ignored C++ fixture header (`build/corpus/corpus_generated.h`) before every host test build, so the YAML is the single source of truth and no generated file is committed. `scripts/corpus/ingest.py` scaffolds new captures from pasted on-air logs and re-keys own-hardware captures with `--rekey`, so no real system key is ever committed. `scripts/corpus/validate.py` (`make corpus-validate`, part of `make lint`) enforces the schema, CRC and CTRL0 self-consistency, the cryptographic promises, the naming convention, and that every capture path cited across the tree resolves.

The `tests/corpus/corpus_*_test.cpp` host suites replay the corpus through the real protocol, crypto, codec, decision and exchange code: frame parsing (`corpus_frame_test.cpp`), crypto (`corpus_crypto_test.cpp`), decoding (`corpus_decode_test.cpp`), classification (`corpus_classification_test.cpp`), exchanges (`corpus_exchange_replay_test.cpp`), pairing (`corpus_pairing_replay_test.cpp`) and whole moves through the status poll policy (`corpus_move_replay_test.cpp`), next to suites for one device family or rule each. An issue-derived capture becomes a permanent regression fixture the day it is ingested.

## Navigation notes

- The generated Doxygen UI places groups under **Topics**. In this project, those topics represent the architecture layers above.
- The user documentation starts at the [documentation index](index.md); this page is the bridge into the API reference.
