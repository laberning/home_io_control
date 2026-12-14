# Key extraction
<!-- doxygen-label: key_extraction -->

Key extraction takes the node ID and the system key from a vendor hub you already own. Your devices
stay paired as they are, and once the hub holds the key,
[Scan Paired Devices](scan-paired-devices.md) lists every one of them.

> **⚠️ Use only on a hub and network you own or are authorised to modify** — see the project
> [Disclaimer](../README.md#disclaimer--license).

## When to use this

- **A vendor hub controls your devices today**, and that hub runs its own "add a device" wizard.
  [Hubs you can take a key from](supported-devices.md#hubs-you-can-take-a-key-from) lists the hubs
  that have been tried, with the status of each.
- **Discover & Pair finds nothing** for a device that such a hub controls. A device that holds a
  hub's key does not answer discovery, and no radio tuning changes that.

It is not the route in these cases:

- **The only control is a one-way (1W) wall switch or remote**, such as a VELUX KLI or a Somfy
  Smoove. These run no wizard and hold no two-way key. Use [Pairing](pairing.md).
- **A radiator or towel dryer of the Atlantic group** (Atlantic, Thermor, Sauter). It hands over a
  key from its own menu, which is the surer way: see
  [Pairing an Atlantic, Thermor or Sauter heater](pairing-heaters.md). A Cozytouch bridge gave its
  key in one of two reports, so it is worth a try for a device without such a menu entry.
- **A controller that shares its key from a mode you start on it**, such as a remote's "copy
  system" function: see [Pulling the key from a controller you name](#pulling-the-key-from-a-controller-you-name).

## What you need

- The hub flashed with `accept_foreign_pairing: true`, which the starter configs set. It creates
  the **Recover System Key** switch:

```yaml
home_io_control:
  # ... radio pins, node_id, system_key as usual ...
  accept_foreign_pairing: true
```

- Access to the vendor hub's app, web interface or menu, to start its "add a device" wizard.
- The ESPHome log open at `DEBUG` level: the key is printed there.

## Steps

1. Turn the **Recover System Key** switch on
   ([where the buttons are](getting-started.md#where-the-buttons-are)). The hub arms for
   10 minutes and logs the throwaway node ID it advertises.
2. Start the vendor hub's "add a device" wizard, the same way you would add a new shutter to it.
   The table below says what to choose on each hub.
3. Watch the ESPHome log. Within a few seconds of the vendor hub's search it prints a clearly
   delimited block with your installation's `node_id` and `system_key`.
4. Leave the switch alone until it turns itself off. It keeps listening for up to one more minute,
   because some vendor hubs check the new device once more after the key; the VELUX KLR 200 and
   KLR 300 do.
5. Copy the printed `node_id` into your device YAML and the `system_key` into `secrets.yaml`,
   replacing the values you made up, and reflash.
6. Press **Scan Paired Devices**. Every device that holds the key answers with a ready-to-paste
   block: see [Scan Paired Devices](scan-paired-devices.md).
7. Cancel the wizard on the vendor hub if it still waits, and delete the product it added. That
   product is your hub's throwaway ID and never answers.

| Vendor hub | What to do in step 2 | If the log stays empty |
|---|---|---|
| Somfy TaHoma Switch, Somfy Connectivity Kit | Add a product and choose a Smoove-type control point | With "remote control" as the control point the hub waits to receive a key and sends nothing. Cancel and add the product again with the other choice (issue #27) |
| VELUX KLR 200, VELUX KLR 100 | "Register product" | Repeat while the switch is armed |
| VELUX KLR 300 | "Search for new products" | Repeat while the switch is armed |
| VELUX KLF 200 | **SEARCH FOR PRODUCTS** on the Products page of its web interface | Press it again while the switch is armed when it reports "No product was found" (issue #195). COPY PRODUCTS is not a route |
| Atlantic Cozytouch bridge | Start adding a new device in the Cozytouch app | Two bridges sent their key within seconds (issues #313 and #310); another found the hub and sent none (issue #222). The bridge of issue #310 lost its cloud connection a few minutes after a power cycle. It then never searched, and the app reported a failed pairing all the same. Restart the bridge, wait until the app shows it online, and repeat at once. If that fails, use the [heater's own menu](pairing-heaters.md) |
| VELUX KIG 300 | Not recorded: use its way of adding a product | One extraction succeeded and one stalled, so repeat it |

## What you should see

- The switch turns on and the log names the throwaway node ID.
- The log prints the key block once, between two marker lines. Treat it like a password and remove
  it from any log you post.
- The switch turns itself off: up to a minute after the key, or after 10 minutes without one. In
  the second case the log says whether a pairing attempt was seen and which phase it reached.
- After the reflash, a scan lists your devices.

The switch always boots off, so a reboot never leaves it armed.

## If it does not work

- **Nothing in the log while the switch is armed.** The vendor hub did not search. Check the
  table above for its wizard, and repeat the search.
- **The attempt times out part-way.** Start it again; a repeat from the same vendor hub works
  without turning the switch off and on. The exchange sometimes needs a second attempt at the key
  step, a little more often on SX1262 boards.
- **The vendor hub keeps searching and never takes the hub's reply.** The hub answers as a roller
  shutter that sleeps, which the VELUX KLR 200, the KLF 200 and a TaHoma accept. Change the type or
  the flags byte of the reply with
  [`key_extraction_type_word` and `key_extraction_multi_info`](configuration/tuning.md#key_extraction_type_word-and-key_extraction_multi_info)
  and try again. A controller that searches for one device type only, as some Atlantic heaters do
  in their connectivity menu, gets an answer of that type; no key has been extracted this way
  (issue #199).
- **A scan after the reflash lists nothing.** Press Scan Paired Devices again, and read
  [If a device is missing](scan-paired-devices.md#if-a-device-is-missing).

## Limits

- **The key is not verified for you.** Nothing reads it back, so control a device with it before
  you rely on it. If it turns out to be wrong, please report it.
- **Your hub now speaks as the vendor hub.** It uses the vendor hub's node ID and key. While the
  vendor hub stays powered, a device sends its own status reports to that shared address and the
  vendor hub acknowledges them first, so the hub logs `auth_failed` for such a report and does not
  apply it. Your commands are not affected: their reply carries the new state (issue #295). One
  reporter had trouble running a KLF 200 and the hub side by side (issue #98).
- **The vendor hub lists a device that never answers.** Delete it in the vendor hub's own app.
- **A key recovered from a 1W remote is not this key.** A remote's own key drives the device
  one-way; the device rejects it for two-way commands (issue #27).

## Pulling the key from a controller you name

> **⚠️ Use only on a controller and network you own or are authorised to modify** — see the project
> [Disclaimer](../README.md#disclaimer--license).

A controller that shares its key from a mode you start on it can be asked for the key directly.
Call the [`pull_key`](configuration/actions.md#pull_key) action with the controller's node ID. The
hub sends no discovery and asks that one node for its key. A key it proves is printed once in the
device log with its check value, and nothing is registered.

The node ID is not on the controller's label. Press a button on the controller and read it from
the device log: the hub names every controller it overhears with `Heard a request from`, each one
at most once in ten minutes.

This route is confirmed on hardware only for nodes that hand over their key when asked. A remote in
its key-sharing mode is untested.

## How it works

The hub poses as a new, unpaired shutter. The vendor hub runs its ordinary wizard, pairs to the hub
as it would to a real device, and in doing so transmits its node ID and system key.

- `accept_foreign_pairing` (Optional, boolean, default `false`): creates the **Recover System Key**
  switch on the hub.

## See also

- [Scan Paired Devices](scan-paired-devices.md): listing the devices once you hold the key
- [Hubs you can take a key from](supported-devices.md#hubs-you-can-take-a-key-from): which vendor hubs have been tried
- [Hub actions](configuration/actions.md#pull_key): `pull_key`, the pull from a controller you name
- [Pairing](pairing.md): the route for a device that no hub has claimed
