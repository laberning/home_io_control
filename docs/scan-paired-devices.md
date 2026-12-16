# Scan Paired Devices
<!-- doxygen-label: scan_paired_devices -->

A scan lists every device that holds a system key of your hub, whether or not you have an entity
for it. Each device you have no entity for answers with a ready-to-paste block, and nothing is
paired.

## When to use this

- **After [key extraction](key-extraction.md)**, to bring up a whole installation at once.
- **After a pairing that ended in `key_exchange_failed`**, to see whether the device took the key
  anyway.
- **To check which devices hold your key**, for example after you lost a YAML entry.

It cannot pair a new device. A device in pairing mode holds no key yet and stays silent to a scan:
use [Discover & Pair](pairing.md#discover--pair) for that.

## What you need

The scan is a hub action, always available, and a button when the hub block asks for one:

```yaml
home_io_control:
  # ... radio pins, node_id, system_key ...
  scan_paired_devices_button: true
```

## Steps

1. Press **Scan Paired Devices**
   ([where the buttons are](getting-started.md#where-the-buttons-are)), or call the action. It
   takes no fields and is named `esphome.<node_name>_scan_paired_devices`; for a config with
   `name: hioc-heltec-v2`:

```yaml
action: esphome.hioc_heltec_v2_scan_paired_devices
```

2. Read the report in the log. Below the block of each unknown device it lists the options of that kind as
   comment lines ([how to use them](pairing.md)). After the roll-call the hub asks each unknown device
   that gets a block for its stored name (the block's `name:`) and, for a kind that has models, its product
   number, so a recognised product such as a Somfy RS100 Solar io already has its
   [`io_model:`](pairing.md) line. The `message` of the
   `esphome.home_io_control_action_result` event, which also reaches `on_action_result:`, is the same
   report without these comments.
3. Paste the block of each unknown device into your YAML, check its name, and reflash.

In the device's own automations the action is
[`home_io_control.scan_paired_devices`](configuration/actions.md#calling-an-action-from-the-devices-own-automations).

## What you should see

A scan takes about 13 seconds and blocks the hub for that long, plus a few seconds for each unknown device it asks for its name. ESPHome logs an "operation took a
long time" warning on every run; that is expected.

```
Roll-call: 2 devices detected (1 known, 1 unknown)
Known:
  30E1F2: horizontal awning (0x10/0) rssi=-52dBm manufacturer=Somfy turnaround=40ms power_save=always_alive [known]
Unknown:
  415CE4: light (0x06/0) rssi=-61dBm manufacturer=Somfy turnaround=40ms power_save=always_alive [unknown]
    Paste this into your YAML to register it:
  light:
  - platform: home_io_control
    name: "My Device"
    io_device_id: "415CE4"
    io_device_type: "light"
    io_subtype: 0
```

- Responders are grouped into a `Known:` section (already in your YAML) and an `Unknown:` section.
  A section without devices is left out.
- Each line names the device as `<type>, <subtype>`; the
  [node types table](device-types.md#node-types-and-subtypes) lists them. A responder whose type
  no platform drives gets `not supported yet` in place of the block.
- Two devices of the same type are told apart by their address. If a vendor app shows a device URL
  such as `io://1234-5678-9012/3463792`, its last number is the address in decimal: `3463792` is
  `34DA70` (issue #313).
- `rssi=n/a` means the radio could not take the signal strength from that reply.
- A `hint:` line on a known device means its own report disagrees with your YAML: its power class
  with your `low_power:`, or the key it answered under with your `system_key:`. Follow the hint. It
  proposes a YAML edit and changes nothing itself.
- Hearing nothing is a valid result. The result event's `success` is `true` whenever the scan went
  out, and its `device_id` is always empty.

## If a device is missing

- **Press again.** One scan can miss an answer, and a scan has no side effects.
- **A resting solar or battery Somfy motor may not answer a scan.** No such motor has been seen
  answering one at rest, although its status reads work (issue #187). Write its entity by hand.
- **Write the entity by hand** when a device never turns up. All you need is its `io_device_id`:
  [Finding a device's address](contributing.md#finding-a-devices-address) shows how to read it
  from the log while the device's own hub or remote operates it. Pick `io_device_type` from
  [Named device types](device-types.md#named-device-types) to match what the device is.

## Limits

- **At most 24 devices are listed per scan.** If more answer, the report says so with a
  `NOTE: more than 24 devices answered; the list below is truncated.` line.
- **An unknown responder is almost never an intruder.** It usually is a device you paired earlier
  whose YAML entry was never saved. The reply proves only that the device once received your
  system key.
- **The questions to unknown devices have a time limit.** The hub asks a device its name first, and
  a device that does not answer it is asked nothing more. Each question gets at most two tries. The
  hub stops starting on further devices after 30 seconds of questions, so a scan of 24 silent
  devices takes about a minute in all, and a device that answers every question costs up to eight
  seconds; the devices it did not ask keep the block without a name and a model.
- **Do not call it from a tight automation loop.** A scan puts roughly 1.9 seconds of traffic on
  air, most of it the long wake-up preambles for sleeping devices
  ([`low_power_wake_ms`](configuration/tuning.md#low_power_wake_ms)).

## Devices with a key of their own

A device that keeps a key of its own (the [`system_key`](configuration/index.md) option on its
entity) answers only a scan made with that key. The scan therefore runs once with the hub's key and
once more for every different per-device key, and logs
`Roll-call with key check value ABC123 (n registered devices)` before each run. Each extra key
lengthens the scan.

- A device found under a per-device key shows `key=ABC123` on its line: the key's check value,
  never the key.
- An unknown device found that way gets a block with its `system_key:` in the **device log only**,
  inside a `DEVICE KEY BELOW -- DO NOT SHARE IT` block. Move the key into `secrets.yaml` before you
  post the log anywhere. The result event carries the same report without the key.

## Making a scan shorter

Sleeping solar and battery devices need a long wake-up call that a mains-powered device ignores, so
the hub calls each power class in turn on every radio channel: a low-power pass first, then the
always-alive pass. An installation with no solar or battery devices can skip the low-power pass:
[`scan_power_classes: always_alive`](configuration/tuning.md#scan_power_classes) gives a scan of
about 6 seconds. The same key can call one class alone, to tell which class a missing device belongs to.

## The Scan Paired Devices button

- The button defaults to the `config` entity category.
- There is no companion result sensor. Output goes to the log, to the
  `esphome.home_io_control_action_result` event and to `on_action_result:`, exactly like the action.
- The button shows as pending in Home Assistant for the duration of the scan.
- A press is ignored if a radio exchange is already in flight. That can only happen from an ESPHome
  automation pressing the button inside another entity's callback, never from a press in Home
  Assistant or over MQTT. The result event still fires with `success: false`, so an automation sees the
  rejection.

## See also

- [Key extraction](key-extraction.md): how to obtain the key of an existing installation
- [Pairing](pairing.md): Discover & Pair, for a device no hub has claimed
- [Hub actions](configuration/actions.md): the action's result event
- [A device is missing from the scan](troubleshooting.md#a-device-is-missing-from-the-scan): the
  same steps, reached from the symptom
