# Linked remotes and sender events
<!-- doxygen-label: cfg_remotes -->

The hub hears the one-way (1W) remotes and sensors of your installation. **Linked remotes** keep
an entity's state fresh when someone presses a wall switch, and **sender events** turn a press
into a trigger for your automations. Both only listen; [Sending 1W commands](oneway-transmit.md) is
the transmit side.

| You want | Key | Where |
|---|---|---|
| The cover in Home Assistant to follow a press on its remote | `linked_remotes:` on the entity | [Linked remotes](#linked-remotes) |
| An automation to run when a button is pressed or a sensor fires | `exposed_senders:` on the hub | [Sender events](#sender-events-remote-buttons-and-sensors) |

The hub's own one-way identities do not use `linked_remotes`: a device follows them through
[`drives:`](oneway-transmit.md#following-a-device-the-identity-drives).

## Linked remotes

Wall switches, handheld remotes and wind sensors send 1W commands. A 1W remote does not address one
device: it broadcasts to a class of devices, such as all awnings. The hub therefore cannot tell
which of your devices a remote controls, so you name the link in the YAML.

### Why link a remote?

Without `linked_remotes`, when someone presses a wall remote, the device moves and the hub does not learn of it until its next command or status refresh. With `linked_remotes` configured, the hub overhears the remote's radio traffic and immediately polls the device for its new position (with a configurable poll interval).

### Finding your remote's node ID

1. Set the logger to DEBUG level in your YAML:

```yaml
logger:
  level: DEBUG
```

2. Flash the firmware and open the serial log or ESPHome logs.

3. Press a button on the physical remote.

4. Look for a log line like:

```
[D][home_io_control] rx 1W remote 9D6085 dst-class=all: EXECUTE(0x00) CLOSE originator=user_remote priority=user_high
```

5. The 6-character hex ID after `1W remote` is your remote's node ID — in this example, `9D6085`.

**Notes:**
- Each button press may produce multiple log lines (a CMD 0x20 beacon and a CMD 0x00 execute). The source ID is the same on all of them — use either one.
- Wind and rain sensors also show up with `originator=wind_sensor` or `originator=rain_sensor`. These can be linked the same way if you want the hub to react to sensor-triggered movements.
- If you have multiple remotes, press each one separately and note which ID appears for each.
- Devices nearby on the same frequency will also appear in the log. If you're unsure which ID belongs to your remote, press the button a few times and look for the ID that consistently appears at the same time.

### Configuring linked remotes

Add the remote's node ID to the `linked_remotes` list on the entity it controls:

```yaml
cover:
  - platform: home_io_control
    name: "Patio Awning"
    io_device_id: "30E1F2"
    io_device_type: "vertical_exterior_awning"
    linked_remotes:
      - "9D6085"
```

Multiple remotes can be linked to the same device, and the same remote can be linked to multiple devices if it controls more than one:

```yaml
cover:
  - platform: home_io_control
    name: "Patio Awning"
    io_device_id: "30E1F2"
    linked_remotes:
      - "9D6085"
      - "A0A9A1"

  - platform: home_io_control
    name: "Bedroom Shutter"
    io_device_id: "054E17"
    linked_remotes:
      - "9D6085"
```

### Linking by device class

Instead of (or alongside) individual remote node IDs, a `linked_remotes` entry can be `class:<device_type>`, matching how 1W remotes actually address a device — a typed broadcast such as "all awnings" rather than a single node. This links *every* typed broadcast targeting that class to the device, without enumerating each remote's node ID:

```yaml
cover:
  - platform: home_io_control
    name: "Patio Awning"
    io_device_id: "30E1F2"
    io_device_type: "vertical_exterior_awning"
    linked_remotes:
      - "class:vertical_exterior_awning"
```

`<device_type>` accepts the same named values as `io_device_type` — see the [named device types table](../device-types.md#named-device-types) for the full list (e.g. `vertical_exterior_awning`, `roller_shutter`, `interior_venetian_blind`) — or a raw hex ID such as `class:0x14` for a type without a named alias yet. Bare node-ID entries, named `class:` entries, and raw-hex `class:` entries can all be mixed freely in the same list, and a device linked both ways (by ID and by class) is only updated once per press — the class form is purely a convenience for "any remote that presses this device's type," it does not change how bare node IDs behave.

### Optimistic state

By default (`optimistic_state: true`), a linked remote's press — like a command to the entity — shows the requested direction immediately, before the confirming poll arrives. The prediction never overwrites the device's last reported values, and the poll supersedes it with real data. Set `optimistic_state: false` to fall back to polling only.

Notes:
- **A failed command reverts the prediction.** If the command never reaches the device — a silent timeout, or an explicit refusal such as `LIMITATION_BY_WIND` — the entity drops the assumed movement and goes back to the last position the device actually reported, instead of animating indefinitely. A linked-remote press has no such failure to detect and is only ever settled by the follow-up poll.
- **Tilt-only commands are not optimistic.** Setting only a tilt value (no position) queues the command normally but does not show an optimistic state change, since tilt has no equivalent "direction" concept in the cover UI. A combined position+tilt command *does* apply the optimistic position target.
- **Class-linked devices are safety-filtered.** When a typed broadcast (e.g. "all awnings") also fans out to `class:`-linked devices, a device is only optimistically moved if its own declared `io_device_type` matches the broadcast's target type — it is never skipped for polling, only for the optimistic nudge. This prevents an "all awnings" press from optimistically moving a device you've linked to that class but declared as a different type.

### Which frames are followed by a read

After a frame from a linked remote the hub reads the linked devices, whatever the frame is: a press with a command, a Somfy My press, the frames a remote sends during a hold, and every frame the hub does not know, because any of them can have moved the device. The one exception is a report that carries a measured value and moves nothing. Today that is the room-temperature report of a Somfy Amy 1 Modes io wall switch with temperature feedback switched on (command `0x80`, data `D1 7F 01 0F` and two value bytes). The hub logs it and leaves the linked devices alone, so a battery-powered shutter is not woken for every report. The report still counts as remote activity, so background polls wait out the quiet period as after any other frame. A new frame joins the exception only when public evidence shows it moves nothing ([ADR 0080](../adr/0080-linked-remote-activity-is-followed-by-an-opt-in-catch-up-read.md)).

### When a press is missed

The radio cannot listen while the hub transmits, so a remote press that falls inside the hub's own
transmission is lost. A remote frame the hub hears while it waits for a device's reply is kept and
handled as soon as that exchange ends, like any other press. The hub does not start a request while
it hears a remote on the channel: it waits and tries another channel, so the hub's own transmission
does not cover a remote's press, and a press that arrives during that wait is handled like any other ([Channel access](tuning.md#lbt_rssi_threshold_dbm--lbt_force_when_busy)). A press can
still be missed when it begins while the hub is already transmitting: the hub polls the linked devices
for a while after a press, and a second press on another remote a few seconds later can fall into the
hub's own transmissions. Then the device does not move, because the remote's frame never reached it,
and the entity keeps its old state until the next press the hub hears, a command to the entity, or
another controller's traffic to the device. Low-power devices make it likelier, because each wake-up
preamble keeps the transmitter busy for about half a second. See
[issue #209](https://github.com/laberning/home_io_control/issues/209). On a cover,
`status_refresh_interval` limits how long the old state can stay: see
[Refreshing the status at rest](cover.md#refreshing-the-status-at-rest). Two tuning parameters
act on the press itself: `remote_activity_catchup_poll_ms` reads every linked device after the
hub's polls that followed a press (a device that does not answer is read once more), and `remote_activity_poll_delay_ms` delays those polls; see
[Polls after a linked-remote press](tuning.md#polls-after-a-linked-remote-press--in-detail).

### What the decoded log tells you

| Field | Meaning |
|-------|---------|
| `1W remote XXXXXX` | The remote's 6-character node ID |
| `dst-class=all` / `dst-class=vertical_exterior_awning` | The broadcast device-type class the frame is addressed to. Remotes often send the same press to a class and to `all`, so this does not tell you what the remote drives |
| `EXECUTE(0x00) CLOSE` | The command: OPEN, CLOSE, STOP, FAVORITE, VENT, a numeric position, a dim step such as `DIM UP 2` (see [Dim steps](#dim-steps)), or a slat tilt such as `TILT +7%` (see [Tilt steps](#tilt-steps)) |
| `originator=user_remote` | Who triggered the command (user, wind sensor, rain sensor, timer, etc.). Missing when the frame carries no originator and no priority |
| `priority=user_high` | The ACEI priority level of the command. Missing together with `originator` |
| `(linked → 30E1F2)` | Shown when the remote is already configured — confirms the link is active |


## Sender events (remote buttons and sensors)

Every decoded 1W transmission is logged at DEBUG, whatever the configuration. Additionally, senders on the `exposed_senders` allowlist fire an `esphome.home_io_control_sender_event` event to Home Assistant and run [`on_sender_event:`](#reacting-to-a-press-in-the-devices-own-automations) on the device, so you can trigger automations directly from a physical remote press — including a remote that doesn't control any device you own an entity for (e.g. a spare remote you want to repurpose as a trigger).

"Sender" is deliberately not "remote": handheld/wall remotes and wind/rain sensors use the exact same 1W broadcast mechanism and the same node-ID addressing — a wind sensor is another device that broadcasts a command (e.g. "close due to wind") with `originator=wind_sensor` instead of `originator=user_remote`. From the radio's perspective they're indistinguishable except for that one payload byte, so `exposed_senders` (like `linked_remotes`) works identically for either: a wind or rain sensor's node ID can go in this list the same way a handheld remote's can.

### Why this is opt-in

1W frames are unencrypted broadcasts to a type-class address (e.g., "all awning devices") — there is no ownership marker on the radio protocol. Your hub can overhear a neighbour's remote (or sensor) as easily as your own if it's in range. Firing an event for every overheard transmission could mean your automations see a neighbour's button presses, so `exposed_senders` defaults to an **empty list**: nothing fires an event until you explicitly add its node ID.

This is a separate mechanism from `linked_remotes` (which drives optimistic status polling for a device you own):

- A sender can be in `exposed_senders` without being linked to any device — useful for a remote or sensor you want purely as a trigger.
- A sender can be linked to a device without being in `exposed_senders` — linking still triggers a status poll, but the transmission does **not** fire an event.
- A sender can be in both lists at once.

### Configuring exposed senders

Find the sender's node ID the same way as for `linked_remotes` (the same log line works for a wind/rain sensor's node ID too), then add it to the hub-level `exposed_senders` list:

<!-- board-pinout: heltec-v2 -->
```yaml
home_io_control:
  cs_pin: 18
  rst_pin: 14
  dio0_pin: 26
  radio_type: sx1276
  node_id: "C0FFEE"
  system_key: "00112233445566778899AABBCCDDEEFF"
  exposed_senders:
    - "9D6085"
```

### Event data

The event is a Home Assistant event, so it needs `api:` and a connected client. The same press also runs
[`on_sender_event:`](#reacting-to-a-press-in-the-devices-own-automations) on the device, with or without `api:`.

| Field | Meaning |
|-------|---------|
| `remote_id` | The sender's 6-character node ID |
| `target_class` | Address classification: `unicast`, `broadcast_all`, `broadcast_type`, `discovery`, or `unknown_broadcast` |
| `target_type` | The broadcast device-type class the sender addresses (e.g. `vertical_exterior_awning`, or `unknown` for an all-devices broadcast) |
| `cmd` | The command name and hex code, e.g. `execute(0x00)` |
| `intent` | The decoded command: `OPEN`, `CLOSE`, `STOP`, `FAVORITE`, `VENT`, a numeric position, a dim step such as `DIM UP 2` (see [Dim steps](#dim-steps)), or a slat tilt such as `TILT +7%` (see [Tilt steps](#tilt-steps)) |
| `originator` | Who triggered the command (`user_remote`, `wind_sensor`, `rain_sensor`, `timer`, etc.). The key is missing when the frame carries none, as the UP press of a VELUX 3UR B01 does |
| `acei_level` | The ACEI priority level of the command. Missing together with `originator` |
| `linked` | `"true"` if this sender is also in some entity's `linked_remotes` list, `"false"` otherwise |
| `am_state` | Only on the frame an auto/manual (A/M) wall switch sends when its slider is flipped: `auto`, `manual`, or `unknown` for a state byte not seen before. Every other frame, an ordinary STOP press included, has no `am_state` key. See [Auto/manual switches](#automanual-switches) |

### Dim steps

The wheel of a Somfy Situo 5 Variation A/M io Pure II sends one frame per turn, and the intent names the direction and the number of detents: `DIM UP 1` is one click up, `DIM DOWN 4` is four clicks down in one frame. On a Somfy LIGHT VAR io dimmer one detent changes the brightness by 5 %, so `DIM UP 4` raises it by 20 % (issue #304). The frame names no position, so a linked light keeps its shown level when the hub hears a step and shows the new level after the read that follows.

### Tilt steps

A remote that tilts the slats of a venetian blind sends the tilt in the frame's third functional parameter. The wheel of a Somfy Situo 5 Variation io sends one frame per turn with the main parameter "current position" and a step in that parameter, and the intent names the step on the scale Home Assistant uses, where 100 % is open: `TILT +7%` turns the slats 7 points toward open, `TILT -56%` 56 points toward closed. A tenth shows only when it is not zero. A frame that sets an absolute angle reads `TILT 40%`, and a frame that also moves the blind keeps its command in front (`CLOSE TILT -7%`). A STOP of the same remote carries "current" in that parameter and stays `STOP`.

The text assumes a blind whose third parameter is the slat orientation, as for exterior venetian blinds; the same parameter means the travel speed on an interior venetian blind. A linked cover of an exterior venetian blind adjusts the tilt it shows by the step once it knows a tilt, as [Tilting the slats](oneway-transmit.md#tilting-the-slats) describes; before that, and on any other kind, a step leaves the shown state as it is (a closed cover stays closed, and a cover with travel times stops its estimate where it is, because the blind stops to turn the slats). A linked two-way device is read after the frame as after any other. Captures: `tests/corpus/captures/oneway/somfy_situo_5_variation_oneway_venetian_blind_wheel_sx1262.yaml` and, from another remote with a step of 8 points, `tests/corpus/captures/statuspoll/tilt_cover_statuspoll_linked_remote_triggers.yaml`.

One click toward more light reads `TILT +7%` on a Somfy Situo 5 Variation io with exterior venetian blinds ([pull request #306](https://github.com/laberning/home_io_control/pull/306)). If a turn that opens your slats reads `TILT -7%`, report it in an issue with the log line.

### Auto/manual switches

A Somfy Smoove 1 A/M io wall switch reports a flip of its A/M slider on the air: an `EXECUTE` STOP to all devices
with ACEI `0x5B` and a trailer `FF <state> FF` after the parameters, `55` for auto and `00` for manual, followed by an
`IDENTIFY(0x1E)` that carries no state. The hub decodes that frame, logs it as `... STOP ... am_state=manual(0x00)`,
and adds `am_state` to the sender event, so an automation can hold the switch's state in a helper:

```yaml
automation:
  - alias: "Office blind - follow the A/M switch"
    triggers:
      - trigger: event
        event_type: esphome.home_io_control_sender_event
        event_data: { remote_id: "09E9A1" }
    conditions: "{{ trigger.event.data.am_state in ['auto', 'manual'] }}"
    actions:
      - action: "input_boolean.turn_{{ 'on' if trigger.event.data.am_state == 'manual' else 'off' }}"
        target: { entity_id: input_boolean.office_blind_manual }
```

What to know:

- **Only the flip carries the state.** The switch's up and down presses are the same in A and in M, so a flip the
  hub did not hear stays wrong until the next flip.
- **A wired switch sends nothing.** A Smoove Uno io wired to the motor puts no frame on the air, so the hub cannot
  hear its flips; a cover with `automation_lock: true` asks its motor instead, up to an hour late.
- **A cover can show the lock.** With `automation_lock: true` a cover's [Automation Locked](cover.md#automation-lock)
  sensor follows the flips of a switch in its `linked_remotes`, the motor's answers to moves at automation priority and
  the motor's own answer to the hub's lock read.

Evidence: `tests/corpus/captures/oneway/somfy_smoove_am_oneway_switch_to_auto_sx1262.yaml`,
`tests/corpus/captures/oneway/somfy_smoove_am_oneway_switch_to_manual_sx1262.yaml`,
`tests/corpus/captures/oneway/somfy_smoove_am_oneway_open_in_both_modes_sx1262.yaml`,
`tests/corpus/captures/oneway/somfy_smoove_am_oneway_identify_after_switch_sx1262.yaml`.

### Verifying the event fires

Before wiring up an automation, confirm the event actually reaches Home Assistant:

1. In Home Assistant, go to **Developer Tools → Events**.
2. Under "Listen to events", type `esphome.home_io_control_sender_event` and click **Start listening**.
3. Press the physical remote button (or trigger the sensor). If everything is configured correctly, the event and its full data payload appear in that panel within a second or two.
4. Leave that panel open while iterating on `exposed_senders`: after each config change and reflash, press the remote again and watch the panel.

If nothing appears, check the ESPHome DEBUG log (`logger: level: DEBUG`) for one of these lines, logged right after the `rx 1W remote ...` decode line:

| Log line | Meaning |
|----------|---------|
| `Firing esphome.home_io_control_sender_event for sender XXXXXX` | The event was sent — if Developer Tools still shows nothing, check the Home Assistant API connection instead (`api:` block, encryption key, network). |
| `1W sender XXXXXX has intent but is not in exposed_senders, skipping ...` | The sender ID isn't on the allowlist (or doesn't match — check exact casing/value). |
| `1W sender XXXXXX has intent but the API is not connected, skipping ...` | Home Assistant hasn't got an active connection to this device yet, and no `on_sender_event:` is configured. |
| `1W sender XXXXXX has intent but this build has no api:, skipping ...` | The configuration has no `api:` and no `on_sender_event:`, so nothing would receive the event. |
| *(no line at all, only the `rx 1W remote ...` decode)* | This particular frame carried no decodable command intent — see below. |

**Not every button press fires the event.** Frames decoded as `CMD_EXECUTE` or `CMD_ACTIVATE_MODE` carry a command intent (`OPEN`/`CLOSE`/`STOP`/etc.), and so does one `WRITE_PRIVATE(0x20)` frame: the UP press of a VELUX 3UR B01, which the hub reads as `OPEN` (`tests/corpus/captures/oneway/velux_3ur_b01_oneway_up_write_private_sx1262.yaml`). Other 1W traffic from the same remote — for example any other `WRITE_PRIVATE(0x20)` frame, which some remotes send as part of the same button press — is still DEBUG-logged but never fires the event, because there is nothing decodable to put in `intent`. If you only ever see `WRITE_PRIVATE` lines without an intent and never an `EXECUTE` line for a press that should have moved something, the `EXECUTE` frame itself was likely never received (radio timing/contention), not silently dropped by this component.

**Each press is one event.** A remote sends every press several times, and the hub counts the copies as one press by the rolling number each copy carries, so two quick presses of the same button fire two events, even 200 ms apart. A held button on a Somfy Smoove sends a command when you press it and a stop when you release it, and fires two events (for example `OPEN`, then `STOP`); in `tests/corpus/captures/oneway/somfy_smoove_oneway_hold_to_dim_sx1276.yaml` the stream of `WRITE_PRIVATE` frames between the two carries no command and fires nothing. Frames whose rolling number the hub does not read, such as those `WRITE_PRIVATE` frames, count as one press when sender, command, destination and the next two seconds match. A sensor that sends one trigger to several device classes gives each class its own rolling number; within two seconds those frames still fire one event, because they carry the same command.

### Reacting to a press in the device's own automations

`on_sender_event:` on the `home_io_control:` block runs an ESPHome automation for every press the
event above is sent for. The same allowlist applies: a remote that is not in `exposed_senders:` never
runs it. It runs with or without `api:` and whether or not a Home Assistant client is connected,
which makes it the way to use a remote's press from a system other than Home Assistant, for example
by publishing it over MQTT ([Using the hub over MQTT](../mqtt.md#hub-actions-and-events-over-mqtt)).
The automation gets these variables:

| Variable | Type | Meaning |
|---|---|---|
| `data` | map of text | Every field of the [event data](#event-data), under the same names |
| `remote_id` | text | The sender's 6-character node ID |
| `intent` | text | The decoded command: `OPEN`, `CLOSE`, `STOP`, `FAVORITE`, `VENT`, a numeric position, a dim step such as `DIM UP 2` (see [Dim steps](#dim-steps)), or a slat tilt such as `TILT +7%` (see [Tilt steps](#tilt-steps)) |

```yaml
home_io_control:
  # radio, node_id and system_key as usual
  exposed_senders:
    - "9D6085"
  on_sender_event:
    - logger.log:
        format: "%s pressed %s (linked: %s)"
        args: ['remote_id.c_str()', 'intent.c_str()', 'data["linked"].c_str()']
```

A field the event adds later appears in `data` without any change to the variables.

An action you start here, such as `home_io_control.identify_device:`, runs at once and the hub waits
for it to finish; see [Starting an action from a trigger](actions.md#starting-an-action-from-a-trigger).

### Showing a remote as an event entity

ESPHome's template `event:` entity turns the presses of one remote into an entity of the device. It
appears in Home Assistant, and over MQTT when the configuration has `mqtt:`, with the pressed button as
its event type, so a press can start an automation by entity and shows in the device's history. Fire
it from `on_sender_event:`:

```yaml
event:
  - platform: template
    id: awning_remote_buttons
    name: "Awning remote"
    device_class: button
    event_types: [OPEN, CLOSE, STOP, FAVORITE]

home_io_control:
  # radio, node_id and system_key as usual
  exposed_senders:
    - "9D6085"
  on_sender_event:
    - if:
        condition:
          lambda: |-
            return remote_id == "9D6085" &&
                   (intent == "OPEN" || intent == "CLOSE" || intent == "STOP" || intent == "FAVORITE");
        then:
          - event.trigger:
              id: awning_remote_buttons
              event_type: !lambda 'return intent;'
```

The condition checks the remote, so each remote gets its own entity. It also checks the button,
because the entity accepts only the types in `event_types:` and logs an error for any other. Add `VENT` to both
lists for a remote that sends it. A press that sets a numeric position has no fixed name; read it from
`intent` in the automation instead.

### Example automation

```yaml
automation:
  - alias: "Awning remote pressed"
    trigger:
      - platform: event
        event_type: esphome.home_io_control_sender_event
        event_data:
          remote_id: "9D6085"
    action:
      - action: notify.mobile_app
        data:
          message: "Awning remote: {{ trigger.event.data.intent }}"
```


## See also

- [Sending 1W commands](oneway-transmit.md) — the transmit side
- [Covers](cover.md) — `optimistic_state` on a per-cover basis
- [Named device types](../device-types.md#named-device-types) — what `class:` accepts
