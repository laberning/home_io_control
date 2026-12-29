# Using the hub with FHEM
<!-- doxygen-label: fhem -->

FHEM shows and drives your devices over MQTT, with its built-in `MQTT2_SERVER` and `MQTT2_DEVICE`
modules. The example on this page is a VELUX roof window with a rain sensor; a shutter or an awning
works the same way, without the rain sensor and the rain action.

The GitHub user [kabanett](https://github.com/kabanett) runs a VELUX roof window this way and kindly
put together the FHEM guide and the working configuration that this page is based on; thank you.

## What you need

- A paired device that the hub controls. To get there without Home Assistant, follow
  [the roller shutter example](example-roller-shutter.md#without-home-assistant).
- For the rain reading, [`rain_sensor_poll_interval:`](configuration/cover.md#polling-for-rain) in
  the window's `cover:` entry.
- A running `MQTT2_SERVER` in FHEM.

## Step 1: connect the hub to FHEM's broker

Point `mqtt:` at your FHEM host:

```yaml
mqtt:
  broker: 192.168.1.10        # your FHEM host
  username: !secret mqtt_user
  password: !secret mqtt_password
  topic_prefix: io-homecontrol
  discovery: false            # the definition below names every topic itself
  reboot_timeout: 0s          # keep running while FHEM is off
```

If you keep `api:` without Home Assistant, for example to read the log over the network, set
`reboot_timeout: 0s` there too. [Adding MQTT](mqtt.md#adding-mqtt) says why.

**Check:** the hub's log shows `Connected` from `mqtt`. FHEM shows the hub's `status` in step 2.

## Step 2: add the device to FHEM

FHEM usually creates an `MQTT2_DEVICE` for the hub on its own when the hub connects. The hub's client ID
is in its `DEF` line. The ID is the hub's name and MAC address, and FHEM writes every `-` in it as `_`:
`velux-io-001122334455` becomes `velux_io_001122334455`. Use the form with `_`.

If FHEM has created that device, copy its definition as a backup and use it: put its name in place of
`Roof_Window` and leave out the `defmod` line.

Replace these parts of the definition, then paste it into FHEM's Raw definition editor:

| In the example | Replace it with |
|---|---|
| `velux_io_001122334455` | The hub's client ID, in every line |
| `io-homecontrol` | The `topic_prefix:` of step 1 |
| `roof_window` | The cover's name as it stands in its topics: in lower case, with `_` for spaces and special characters. The hub's log lists the topics at start |

```text
defmod Roof_Window MQTT2_DEVICE velux_io_001122334455
attr Roof_Window autocreate 0
attr Roof_Window readingList velux_io_001122334455:io-homecontrol/status:.* status\
  velux_io_001122334455:io-homecontrol/cover/roof_window/state:.* state\
  velux_io_001122334455:io-homecontrol/cover/roof_window/position/state:.* pct\
  velux_io_001122334455:io-homecontrol/binary_sensor/roof_window_rain_sensor/state:.* rain_sensor\
  velux_io_001122334455:io-homecontrol/sensor/roof_window_last_commanded_by/state:.* last_commanded_by
attr Roof_Window setList open:noArg io-homecontrol/cover/roof_window/command OPEN\
  close:noArg io-homecontrol/cover/roof_window/command CLOSE\
  stop:noArg io-homecontrol/cover/roof_window/command STOP\
  pct:slider,0,1,100 io-homecontrol/cover/roof_window/position/command $EVTPART1
attr Roof_Window webCmd open:stop:close:pct
```

`autocreate 0` matters: without it FHEM adds the hub's other topics to the list by itself, and values
such as the signal strength overwrite the reading `state`. The definition is shortened from the working
one, with that line added, and has not been run in this form.

**Check:** `list Roof_Window` shows these readings:

| Reading | Meaning |
|---|---|
| `status` | `online` or `offline`: whether the hub is connected to the broker |
| `state` | `opening`, `closing`, `open` (also partly open) or `closed`. After a `set`, FHEM shows the command's name until the hub reports |
| `pct` | The position: 0 is closed, 100 is fully open |
| `rain_sensor` | `ON` for rain, `OFF` for dry |
| `last_commanded_by` | The node ID of the controller that last commanded the window, with `(this hub)` after the hub's own |

The rain sensor's first value can take a minute after the hub starts. A missing reading does not
mean that it is dry. If a value reaches the broker and not FHEM, compare the client ID and the whole
topic with the line in `readingList`.

## Step 3: move the window

Keep the opening clear and the window in sight, and choose dry weather: in rain this
window refuses to open.

```text
set Roof_Window open
set Roof_Window stop
set Roof_Window pct 50
set Roof_Window close
```

**Check:** the window follows, and `pct` agrees with where it stands.

## Step 4: add the hub's actions

This step is optional. The hub's actions, such as opening a window in the rain or scanning for paired
devices, reach MQTT through an example file. Include it as
[Hub actions and events over MQTT](mqtt.md#hub-actions-and-events-over-mqtt) shows, with the prefix
of step 1:

```yaml
substitutions:
  topic_prefix: io-homecontrol

packages:
  mqtt_actions: !include mqtt-actions.yaml
```

Then open the device in the Raw definition editor again. Put a `\` at the end of the last line of
`readingList` and add this line below it:

```text
  velux_io_001122334455:io-homecontrol/action_result:.* { json2nameValue($EVENT) }
```

Do the same at the end of `setList`, with the device's `io_device_id` in place of `6544C6`:

```text
  openInRain:noArg io-homecontrol/action/open_in_rain_device {"device_id":"6544C6"}
```

> [!WARNING]
> `openInRain` opens the window while it rains. Use it only while you watch the window and where
> water cannot do damage, and keep it out of `webCmd`. Never publish a command or an action with the
> retain flag: the broker would send it again at every reconnect, and the window would open again.

**Check:** after an action, the readings `action`, `success` and `message` hold its result. Then look
at `pct` for what the window did.

- `action_result` carries the result of every action of the hub. With several devices in FHEM, put its
  line into one of them only.
- A field that a later result leaves out keeps its old value in FHEM. Compare the time stamps.

## Step 5: make it look nice

This step is optional too. Three more lines, pasted into the Raw definition editor below the others,
change how the window looks in FHEM. They are adapted from kabanett's definition and have not been run
in this form.

```text
attr Roof_Window userReadings commanded_by:last_commanded_by:.* { my $v = ReadingsVal($name,"last_commanded_by","");; my %names = ("C0FFEE" => "FHEM", "CC0003" => "KLR 200", "DD0004" => "Hand remote");; $v =~ s/\s.*$//;; $names{$v} // $v }
attr Roof_Window stateFormat state pct % Rain: rain_sensor
attr Roof_Window cmdIcon open:control_arrow_up stop:control_x close:control_arrow_down
```

- **`userReadings`** adds the reading `commanded_by`, which names the controller that last commanded the
  window. Replace `C0FFEE` with the hub's `node_id:` and the other two with your own remotes. To find
  the ID of a remote, move the window with it and look at `last_commanded_by`. A controller that is not in
  the list shows its ID.
- **`stateFormat`** shows a line such as `closed 0 % Rain: OFF` instead of the state alone. Leave out
  `Rain: rain_sensor` for a device without a rain sensor.
- **`cmdIcon`** puts arrows on the open and close buttons and a cross on the stop button.

**Check:** move the window once with a remote. `commanded_by` shows the name you gave it.

## See also

- [Using the hub over MQTT](mqtt.md)
- [Actions](configuration/actions.md)
- [VELUX CVP flat roof window](devices/velux-cvp.md)
