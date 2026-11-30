# Using the hub over MQTT
<!-- doxygen-label: mqtt -->

A home automation system other than Home Assistant, such as FHEM, openHAB or ioBroker, can reach
the hub over MQTT. ESPHome's own [`mqtt:` block](https://esphome.io/components/mqtt.html) publishes
every entity of the hub to your broker and takes commands from it, so the covers, lights, sensors
and buttons you declare work there as they do in Home Assistant.

The test builds compile a configuration with `mqtt:` that holds every kind of entity the component
creates, with and without `api:`. A reporter drives a VELUX roof window from FHEM over MQTT, with
`api:` next to it ([issue #272](https://github.com/laberning/home_io_control/issues/272)); openHAB
and ioBroker are not tried yet.

## Adding MQTT

Add `mqtt:` to the configuration. `api:` is optional: leave it out when no Home Assistant adopts
the hub, or keep it next to `mqtt:` when one does. [What needs `api:`](#what-needs-api) says what a
hub without it does not offer.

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

## What needs api:

A hub without `api:` builds and runs, and logs once at start that the Home Assistant actions and
events are not available. These work only with `api:`:

- The [hub actions](configuration/actions.md) (rename, identify, pair a device, pull a key, scan
  paired devices and the others) and their results.
- The [sender events](configuration/remotes.md#sender-events-remote-buttons-and-sensors) of a
  remote's button presses.

A hub without `api:` cannot pull a key, pair a device by its ID or rename a device. The result of
every action and every remote press is written to the device log in either case.

Entities that start the same operations, such as the Discover & Pair and Scan Paired Devices
buttons, work over MQTT. The result of a pairing attempt is also published by the Last Pairing
Result text sensor.
