# Updating the co-processor firmware
<!-- doxygen-label: coprocessor_firmware_update -->

A hub with `radio_type: bridle` talks to a radio co-processor. This page shows how to replace the co-processor's
firmware (Kite) from the hub, over the UART wires, without a USB cable. Do not unplug the co-processor or the hub while an
update runs. If one is cut off, start the update again: the co-processor keeps its update loader, which takes the image again.

## What you need first

- A co-processor whose Kite firmware has the update loader. Kite versions from the release that introduced the loader onward
  ship it in their `.uf2` file. A co-processor with older firmware, or with no loader, needs **one** install over USB first
  (double-tap its reset button and drag the release's `.uf2` onto the drive that appears). After that, updates need no
  cable.
- The `coprocessor_firmware_update:` block in the hub's configuration. It names the board and the Kite release that the hub
  carries, so the hub itself holds the firmware it can install.

## Carrying a firmware in the hub

```yaml
home_io_control:
  radio_type: bridle
  # ...
  coprocessor_firmware_update:
    board: xiao_nrf52840
    release: v0.12.0   # the newest Kite release, see github.com/laberning/kite/releases
```

Set `release:` to the newest tag on [Kite's releases page](https://github.com/laberning/kite/releases). If the
build says that release speaks another Bridle version, the hub and Kite are a release apart: update the hub to its
newest release, or, until one speaks that version, set the newest Kite release that the build accepts.

The build downloads the release's image for your board and checks it against the release's `SHA256SUMS`, checks the
image's own header against the board and the Bridle protocol this hub speaks, caches the download and embeds it in the hub's firmware. A wrong sum, a missing
file, an image for another board or an image whose firmware speaks another Bridle version than this hub fails the
build with a message that names the cause. To carry a build of your own,
set `file:` to a Kite `.image` file instead of `release:`:

```yaml
  coprocessor_firmware_update:
    board: xiao_nrf52840
    file: kite-custom.image
```

Set exactly one of `release:` and `file:`. See the [configuration reference](configuration/index.md) for the keys.

## Moving to a Kite release with a new Bridle version

Hub and co-processor have to speak the same Bridle version. When a Kite release moves to a new Bridle version, the hub
release that speaks it refuses the co-processor's older firmware, and an older hub refuses the new firmware: the
sensor shows `protocol refused by this hub (update to … available)` and the radio stays down. Update in this order:

1. Update the hub first, with the new Kite release in its `coprocessor_firmware_update:` block. The build checks that
   the release speaks the hub's Bridle version. The co-processor, still on its older firmware, shows as refused.
2. Press **Update Co-processor Firmware** twice, as [Updating](#updating) describes. The hub sends a refused co-processor
   into its loader, whose messages stay the same across Bridle versions, and installs the new firmware from there. The
   radio comes back when the new firmware runs.

Updating the co-processor first, over USB, leaves the older hub refusing it, so the hub cannot reach its radio until the
hub is updated too.

Before the first update, check that the hub's UART `rx_pin` has the pull-up that
[Configure the hub](2-4-ghz.md#configure-the-hub) shows. The loader announces itself with one message that a noise byte on
a floating line can spoil. The hub then asks again with `hello` and the update goes on, and the pull-up spares it that wait.

## Updating

The block adds a text sensor, **Co-processor Firmware**, and a button, **Update Co-processor Firmware**.

1. Read the sensor. It shows the version the co-processor runs and whether the carried image differs, for example
   `0.3.1 (update to 0.4.0 available)`.
2. Press the button. The hub logs that it waits for a second press.
3. Press it again within 15 seconds. The hub sends the co-processor into its loader, transfers and verifies the image, and
   starts the new firmware. The radio is down for the length of the transfer, about half a minute.

The hub reports the result like every hub result: in the log, and through
[`on_action_result:`](configuration/actions.md#reacting-to-a-result) with the action name `update_coprocessor_firmware`.
A press is ignored while the hub is busy with the radio.

## When the radio is out

The sensor and the log say so when the co-processor cannot work as a radio, and what fixes it:

- **The co-processor runs its update loader and holds no valid firmware** (an update that was cut off). Press the button
  twice to send the carried image.
- **The co-processor's firmware speaks a protocol this hub does not accept** (for example after a manual flash of a newer
  Kite). The hub still offers the update: it asks the co-processor to enter its loader without reading anything else of the
  firmware. A firmware without a loader answers with an error, and the hub reports that the co-processor needs one install over
  USB.
- **The image is for another board.** The build refuses it. At update time the hub compares the image's board with the
  one the co-processor states, and the loader checks it once more.

While the radio is out no command reaches a device, and every device's Active Issue sensor shows
`RADIO_STOPPED_RESPONDING`; they recover when the update has finished, without a reboot.
