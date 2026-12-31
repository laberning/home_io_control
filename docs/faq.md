# FAQ
<!-- doxygen-label: faq -->

## Do I need a Somfy or VELUX hub for this to work?

No. This component *is* the hub — it talks to your devices directly over the radio. You only need
an existing hub if your devices are already paired to one and you want to keep them that way, in
which case [key extraction](key-extraction.md) borrows its key rather than replacing it.

## Will it work with my device?

Probably, if it is a device from an IO-Homecontrol alliance member. The protocol is
shared, so an unlisted device has a good chance of working with `io_device_type` set to
the closest match. [Supported devices](supported-devices.md) lists everything anyone has reported.

## Does it work in the US, or anywhere outside Europe?

It depends on the radio band of your devices. VELUX products sold outside Europe speak
IO-Homecontrol on 2.4 GHz. Support for them is experimental and needs a second board next to the
ESP32: [Controlling 2.4 GHz devices](2-4-ghz.md) says how to tell which variant you have, and
[Hardware for 2.4 GHz](hardware-2-4-ghz.md) what to buy. No other manufacturer is known to use the 2.4 GHz variant, so do not buy hardware for a
Somfy motor bought in North America: nothing is known that would make it work this way.

## Can I use it without Home Assistant?

Yes. ESPHome's own `mqtt:` block publishes every entity of the hub to your broker and takes commands
from it, so a system such as FHEM, openHAB or ioBroker can use the hub, and `api:` is optional. The
[hub actions](configuration/actions.md) and the remote-press events are available through ESPHome
automations, and [Using the hub over MQTT](mqtt.md) has an example that connects them to MQTT topics.
One reporter drives a VELUX roof window from FHEM this way; [What is tested](mqtt.md#what-is-tested)
has the details. The water heater entity is the one entity that is not on the broker:
[Adding MQTT](mqtt.md#adding-mqtt) says what that means.

## Do I download or clone the repository?

No. ESPHome downloads the component from GitHub itself when you build, because your config contains
`- source: github://laberning/home_io_control`. You write one device YAML and one
`secrets.yaml`; [Setting up ESPHome](setup.md) says where they are, and
[Getting started](getting-started.md#start-from-a-starter-config) gives a starter config for
each board. The repository's own `config/` folder holds the developer's working files, which need
files next to them that you do not have.

## Do I need to install Git?

Only on macOS or Linux, and only with the ESPHome desktop app or the `esphome` command line.
ESPHome downloads this component from GitHub with [Git](https://git-scm.com/downloads), and on
these systems both use the Git installed on your computer. Install Git before your first build.
The desktop app looks for Git only when it starts, and shows a notification when it finds none,
so restart it after you install Git. The ESPHome app in Home Assistant OS, ESPHome's Docker
container and the desktop app on Windows bring their own Git.
Without Git the build stops with `git is not installed`; see
[The first build fails](troubleshooting.md#the-first-build-fails).

## A guide tells me to use files that are not in the repository. What now?

Use the starter config of your board from
[config/examples/](https://github.com/laberning/home_io_control/tree/main/config/examples). A file
such as `common/base.yaml` is not part of this project: it comes from someone else's own layout,
or an AI assistant invented it. If a build stops with `Error reading file`, see
[The first build fails](troubleshooting.md#the-first-build-fails).

## Is my change overwritten when ESPHome refreshes the component?

Not your device YAML: ESPHome never touches it. The refresh replaces only its own downloaded copy
of the component, at most once a day. Keep every change in your device YAML and never edit the
downloaded copy. A fix to the component arrives with a rebuild;
[Getting started](getting-started.md) shows how to fetch it immediately.

## Which board should I buy?

For devices on 868 MHz, which is everything sold in Europe, many boards work. A Heltec WiFi LoRa 32 V3
is a good place to start: it is the most common board in user reports. If you want a certain display, a
case or a network cable, [Hardware for 868 MHz](hardware.md) goes through the questions.
Boards with a CC1101 or an SX1268 radio do not work. For VELUX products sold outside Europe, see
[Hardware for 2.4 GHz](hardware-2-4-ghz.md).

## Can I move the hub to another board?

Yes. Flash the new board with the same `node_id` and `system_key`, and the devices need no new
pairing: a device trusts the key, not the board (issue #270). Do not run both boards at the same
time with the same `node_id`. One-way identities are the exception: their counters live on the old
board, so read
[What is stored on the device](configuration/oneway-transmit.md#what-is-stored-on-the-device) first.

## Discover & Pair finds nothing. What now?

Usually one of two things: the device already holds a hub's key, so it cannot answer a discovery
at all, or the pairing gesture missed the device's short window. Read
[The device is never found](troubleshooting.md#the-device-is-never-found) before changing any radio
settings.

## Do I have to reset my devices to use this?

No, and you generally should not. If you own the hub that currently controls them,
[key extraction](key-extraction.md) recovers its key with every device left paired exactly as it
is.

## What does my cover show before its first report?

Fully open. Until its first status reply the hub knows no position, and the cover counts as fully
open; the real position follows with the first answered status read or the first move. See
[Position and state](configuration/cover.md#position-and-state).

## Can it control a device that only works with a remote?

Yes, one-way (1W). The hub sends the commands a remote sends, after you enroll it into the device,
and nothing is confirmed because a 1W device never replies. See
[Enrolling the hub as a 1W remote](oneway-enrollment.md).

## My wall remote moves the device but the entity does not follow.

Add the remote to that entity's `linked_remotes:`. The hub then overhears the press and polls the
device for its new position. See [Linked remotes](configuration/remotes.md#linked-remotes).

## Is my system key safe in the frame logs?

Yes. Key-transfer payloads are always masked in frame logs (`[N bytes masked]`), and turning frame
logging on does not change that. A key appears in clear text only in the blocks the log marks for it: the one a successful key
extraction prints, the block for a device that hands over a key of its own, and the block a
recovered 1W controller key prints. Leave those blocks
out when you attach logs to an issue: see
[Reporting unsupported devices](contributing.md#reporting-unsupported-devices).

## How do I report a device that does not work?

Open an issue with the board, radio, YAML, and the log around the attempt. A failure report is as
useful as a success — several entries in the device matrix started as failures. The full checklist
is in [Contributing](contributing.md#reporting-unsupported-devices).
