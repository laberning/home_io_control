# Key extraction
<!-- doxygen-label: key_extraction -->

**Key extraction is the route to take when you already own a working IO-Homecontrol hub** — a
Somfy TaHoma, Connexoon or Connectivity Kit, a VELUX KLF 200, KLR 100, KLR 200, KLR 300 or KIG 300, and similar. The
component emulates an unpaired device so that hub pairs *to it* and hands over its
`node_id`/`system_key`. Your devices never leave their paired state, and once you hold the key,
[Scan Paired Devices](scan-paired-devices.md) lists every one of them at once.

It is also the answer when Discover & Pair finds nothing. A device that already holds a hub's key
has nothing left to respond to a discovery with, so tuning discovery parameters cannot help.

**This needs a hub that runs its own "add a device" wizard.** A 1W-only wall switch or remote — a
VELUX KLI, a Somfy Smoove — never runs one, has no key-exchange role to answer, and is not a valid
target for this feature. If the only control in the installation is one of those, this is not your
route; see [Hubs you can take a key from](supported-devices.md#hubs-you-can-take-a-key-from) for
the hubs confirmed to work as an extraction source.

> **⚠️ Use only on a hub and network you own or are authorized to modify** — see the project
> [Disclaimer](../README.md#disclaimer--license).

## How it works

Moving an existing installation to this component means obtaining that installation's key. Without
this feature you would have to reset a device and sniff its re-pairing with a separate radio. With
it, the ESP32 poses as a new shutter: your existing hub runs its ordinary "add a device" wizard,
pairs to the ESP32 exactly as it would to a real actuator, and in doing so transmits its `node_id`
and `system_key`. The hub prints both as a ready-to-paste YAML block.

```yaml
home_io_control:
  # ... radio pins, node_id, system_key as usual ...
  accept_foreign_pairing: true
```

- `accept_foreign_pairing` (Optional, boolean, default `false`): When `true`, creates the
  **"Recover System Key"** switch entity on the hub.

The switch always boots off (`restore_mode: ALWAYS_OFF`), so a reboot can never leave it armed.

## Workflow

1. Flash with `accept_foreign_pairing: true` in your `home_io_control:` block.
2. Turn the **Recover System Key** switch on
   ([where the buttons are](getting-started.md#where-the-buttons-are)). The hub arms for
   **10 minutes** and logs the throwaway node ID it will advertise.
3. Put your **existing** hub into its own "add device" mode, the same way you would pair a new
   shutter to it. On a Somfy TaHoma or Connectivity Kit the wizard's choice of control point
   matters: a "Smoove"-type control point makes the hub send a real discovery broadcast at once,
   while "remote control" makes it wait to *receive* a key instead, which this feature cannot
   answer. If the switch stays armed with nothing in the log, cancel and re-add the product with a
   different control-point choice before concluding the extraction failed (issue #27). On a VELUX
   KLF 200, press **SEARCH FOR PRODUCTS** on the Products page of its web interface, and press it
   again while the switch is armed if it reports "No product was found" (issue #195).
   When the controller searches for one device type only, as some Atlantic heaters do in their
   connectivity menu (issue #199), the hub answers as that type. No key has been extracted this way
   yet.
4. Watch the ESPHome log. Within a few seconds of the hub's discovery you get a clearly delimited
   block with your installation's real `node_id` and `system_key`.
5. Leave the switch alone until it turns itself off. Some hubs (the VELUX KLR200 and KLR300, confirmed) follow
   the key exchange with a node verification round, which checks that the new device holds the key.
   The switch therefore keeps listening for up to one more minute after the key is printed. A hub that sends nothing further
   leaves that minute unused.
6. If nothing happens within 10 minutes, the switch turns itself off and the log says whether any
   pairing attempt was seen at all and, if a partial one was, which phase it reached.
7. Copy the printed `node_id`/`system_key` into your YAML, replacing the values you made up, and
   reflash.
8. Press **Scan Paired Devices**, or call the `scan_paired_devices` action — see
   [Scan Paired Devices](scan-paired-devices.md). Every device that trusts the recovered key answers
   with a ready-to-paste snippet, so nothing has to be paired.

## Pulling the key from a controller you name

Key extraction needs a hub that runs its own "add a device" wizard. A controller that instead
shares its key from a mode you start on it, a remote's "copy system" function for one, can be asked
for the key directly. Call the [`pull_key`](configuration/actions.md#pull_key) action with the
controller's node ID. The hub sends no discovery and asks that one node for its key. A key it
proves is printed once in the device log with its check value, and nothing is registered.

The node ID is not on the controller's label. Press a button on the controller and read it from
the device log: the hub names every controller it overhears with `Heard a request from`, each one
at most once in ten minutes.

This route is confirmed on hardware only for nodes that hand over their key when asked. A remote in
its key-sharing mode is untested.

## Known limitations

- **The recovered key is not verified for you.** Nothing reads it back, so control a device with
  it before you rely on it. If it turns out to be wrong, please report it: that points at an
  assumption in the decoding that needs fixing.
- **Expect the occasional retry.** The exchange sometimes needs a second attempt at the key step,
  and on SX1262 boards a slower transmit-to-receive turnaround makes that a little more likely.
  Give it a few more seconds before deciding it has failed. If the whole attempt times out, start
  it again; a repeat from the same hub works without toggling the switch off and on.
- **Some hubs may ignore the pretend device's reply.** By default the pretend device is a roller
  shutter that says it sleeps, which the VELUX KLR 200, KLF 200 and a TaHoma accept. If your hub
  keeps searching and never takes it, change the type or the flags byte the reply carries with
  [`key_extraction_type_word` and `key_extraction_multi_info`](configuration/tuning.md#key_extraction_type_word-and-key_extraction_multi_info)
  and try again.
- **Your existing hub now lists a device that will never answer it.** After a successful run the
  hub believes it added a new actuator and may show one in its app. Nothing here can remove that
  entry from the hub's side; delete it through the hub's own app when you are done.

## See also

- [Hub actions](configuration/actions.md#pull_key) — `pull_key`, the pull from a controller you name
- [Pairing](pairing.md) — Discover & Pair, and Scan Paired Devices once you hold the key
- [Hubs you can take a key from](supported-devices.md#hubs-you-can-take-a-key-from) — which hubs are confirmed as extraction sources
