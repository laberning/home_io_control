# Using the hub over MQTT
<!-- doxygen-label: mqtt -->

A home automation system other than Home Assistant, such as FHEM, openHAB or ioBroker, can reach
the hub over MQTT. ESPHome's own [`mqtt:` block](https://esphome.io/components/mqtt.html) publishes
every entity of the hub to your broker and takes commands from it, so the covers, lights, sensors
and buttons you declare work there as they do in Home Assistant.

## Adding MQTT

Add `mqtt:` to the configuration. `api:` is optional: leave it out when no Home Assistant adopts
the hub, or keep it next to `mqtt:` when one does. [What needs `api:`](#what-needs-api) says what a
hub without it offers.

```yaml
mqtt:
  broker: 192.168.1.10
  username: !secret mqtt_user
  password: !secret mqtt_password
```

Nothing in `mqtt:` is specific to this component; the topics are the ones ESPHome documents for
each entity kind. Every entity of the hub has an MQTT part, the ones you write in YAML and the ones
the component creates for them: the diagnostic sensors of a device, the favorite and ventilation position
buttons, the Discover & Pair and Scan Paired Devices buttons, the arming switches, the radio tuning
numbers and selects, the entities of a [one-way controller](configuration/oneway-transmit.md) and
the [LR1121 update](lr1121-firmware.md) controls.

The exception is the [water heater](configuration/water-heater.md) entity: ESPHome publishes no
MQTT part for a `water_heater:`, so the entity itself, with its target temperature, modes and
presets, is not on the broker. Its companion sensors, switches and other entities are, and so is
everything else the hub creates for the same device. A water heater is controlled from a system
other than Home Assistant through those entities, or through the Home Assistant card when you also
run `api:`. The `climate:`, `fan:` and `lock:` entities have an MQTT part like the other kinds.

ESPHome restarts a hub that has had no connection for 15 minutes, for `mqtt:` as well as for `api:`.
Set `reboot_timeout: 0s` in a block whose other side is not always there, such as an `api:` block
that no Home Assistant connects to, or a broker that is switched off at times.

## Using api: and mqtt: together

Use both when Home Assistant adopts the hub through `api:` and another system reads the same
entities over MQTT. Switch MQTT discovery off then, or Home Assistant also discovers every entity
a second time through its MQTT integration:

```yaml
mqtt:
  broker: 192.168.1.10
  discovery: false
```

Leave discovery on when Home Assistant is not in the setup and you want your MQTT integration to
find the entities.

## First values

A binary sensor the component creates for a device, such as a roof window's rain sensor or a
heater's window sensor, reports its first value to MQTT, also when it arrives after the connection
to the broker. The rain sensor shows the case: the hub reads it a minute after start, and the broker
gets that first reading when it arrives, not only when the state changes. Sensors and text sensors
always publish their first value.

A binary sensor you write in YAML is ESPHome's to configure, also when it sits inside a device
entry, such as a climate's `occupancy:` or a water heater's `heat_pump_running:`. Add
`trigger_on_initial_state: true` to it so its first value reaches the broker. Its own `on_state`
automations then run on the first value too.

## Hub actions and events over MQTT

The hub actions (rename, identify, pair a device, pull a key, scan paired devices and the others)
and the two events, an action's result and a remote's press, are ESPHome automations, so they work
over MQTT with or without `api:`. The repository ships one example that connects every action and
both events to MQTT topics:
[`config/examples/mqtt-actions.yaml`](https://github.com/laberning/home_io_control/blob/main/config/examples/mqtt-actions.yaml).
It is an example to include and change, not an interface of the component: the topics and the
payload format are its own. The test builds compile it with and without `api:`.

Include it as a package next to your own `mqtt:` and `home_io_control:` blocks, and set the first
part of its topics with the substitution `topic_prefix`:

```yaml
substitutions:
  topic_prefix: hub/patio

packages:
  mqtt_actions: !include mqtt-actions.yaml
```

Copy the file next to your configuration first. Then:

- **Start an action** by publishing a JSON object to `<topic_prefix>/action/<action name>`. Its keys
  are the arguments of the [Home Assistant action](configuration/actions.md) of the same name. A
  value is a JSON string, number or boolean (`"position": 40` and `"position": "40"` do the same).
  Send every argument: a missing key reaches the action as the text `null`, which it refuses or,
  for `new_name`, uses as the name.

  ```text
  hub/patio/action/rename_device
  {"device_id": "FEEB1E", "new_name": "Patio Awning"}
  ```

  Publish it **without the retain flag**. A broker sends a retained message again at every
  reconnect, and the hub would then run the action again, such as opening a window in the rain.

- **Read the result** of every action on `<topic_prefix>/action_result`, a JSON object with the
  fields of the [result event](configuration/actions.md#result-events): `action`, `device_id`,
  `success`, `verified`, `message` and the optional ones.
- **Read a remote's press** on `<topic_prefix>/sender_event`, a JSON object with the fields of the
  [sender event](configuration/remotes.md#event-data), for every remote listed in
  [`exposed_senders:`](configuration/remotes.md#configuring-exposed-senders). A remote that is not
  listed is never published.

Two blocks of the example show its whole shape. The first starts an action from a message, the
second publishes every result:

```yaml
mqtt:
  on_json_message:
    - topic: ${topic_prefix}/action/pull_key
      then:
        - home_io_control.pull_key:
            controller_id: !lambda 'return x["controller_id"].as<std::string>();'

home_io_control:
  on_action_result:
    - mqtt.publish_json:
        topic: ${topic_prefix}/action_result
        payload: !lambda |-
          for (const auto &field : data)
            root[field.first] = field.second;
```

The example wires every action except the probe actions of
[Diagnostic probes](diagnostic-probes.md); add a block of the same form when you use them. How an action works in a configuration of your own, with fixed or computed arguments, is on
the [actions page](configuration/actions.md#calling-an-action-from-the-devices-own-automations), and
the triggers' variables are listed there and on the
[remotes page](configuration/remotes.md#reacting-to-a-press-in-the-devices-own-automations).

## Connecting FHEM

FHEM reads and controls the hub with its own `MQTT2_SERVER` and `MQTT2_DEVICE` modules. This
definition shows a cover's state, position and rain sensor and gives it buttons, a position slider
and one hub action. Replace `velux_io` with the client name FHEM shows for the hub, `roof_window` with
the name in the entity's topics, and `6544C6` with the device's ID. `io-homecontrol` is the
first part of every topic. Set it in two places: `topic_prefix:` under `mqtt:` for the entities, which
is the hub's `esphome: name:` by default, and the substitution `topic_prefix` of the example wiring for
the action and its result.

```text
defmod Roof_Window MQTT2_DEVICE velux_io
attr Roof_Window readingList velux_io:io-homecontrol/cover/roof_window/state:.* state\
  velux_io:io-homecontrol/cover/roof_window/position/state:.* pct\
  velux_io:io-homecontrol/binary_sensor/roof_window_rain_sensor/state:.* rain_sensor\
  velux_io:io-homecontrol/action_result:.* { json2nameValue($EVENT) }
attr Roof_Window setList open:noArg io-homecontrol/cover/roof_window/command OPEN\
  close:noArg io-homecontrol/cover/roof_window/command CLOSE\
  stop:noArg io-homecontrol/cover/roof_window/command STOP\
  pct:slider,0,1,100 io-homecontrol/cover/roof_window/position/command $EVTPART1\
  openInRain:noArg io-homecontrol/action/open_in_rain_device {"device_id":"6544C6"}
```

The last line of each list needs the [example wiring](#hub-actions-and-events-over-mqtt). The
definition is shortened from a working installation and has not been run in this short form.
[The owner's full version](https://github.com/laberning/home_io_control/issues/272#issuecomment-8122752188),
with icons and the name of the remote that moved the window, is a ZIP file in issue #272.

## What needs api:

A hub without `api:` builds and runs, and logs once at start that the Home Assistant actions and
events are not available. Only the Home Assistant side needs `api:`: the `esphome.<node>_<action>`
actions that Home Assistant calls and the events it receives. The hub's actions and events stay
available to the device's own automations, as
[above](#hub-actions-and-events-over-mqtt). The result of every action and every remote press is
written to the device log in either case.

Entities that start the same operations, such as the Discover & Pair and Scan Paired Devices
buttons, work over MQTT; their command topics are in
[Where the buttons are](getting-started.md#where-the-buttons-are). The result of a pairing attempt
is also published by the Last Pairing Result text sensor.

## What is tested

The test builds compile a configuration with `mqtt:` that holds every kind of entity the component
creates, with and without `api:`, and the example wiring of the
[hub actions and events](#hub-actions-and-events-over-mqtt). A reporter drives a VELUX roof window
from FHEM over MQTT, with `api:` next to it, and ran two hub actions (`scan_paired_devices` and
`open_in_rain_device`) through a reduced copy of that example wiring: the actions started from an MQTT message and their results
reached FHEM
([issue #272](https://github.com/laberning/home_io_control/issues/272)). openHAB and ioBroker are
not tried.
