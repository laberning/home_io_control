# Pairing an Atlantic, Thermor or Sauter heater
<!-- doxygen-label: pairing_heaters -->

A connected radiator or towel dryer of the Atlantic group joins the hub from its own menu. The
heater hands over a key of its own, and the hub prints a ready-to-paste block that holds it. A
heater on a Cozytouch bridge stays on that bridge.

> **⚠️ Use only on a hub and network you own or are authorised to modify** — see the project
> [Disclaimer](../README.md#disclaimer--license).

## When to use this

- **You own a connected radiator or towel dryer** sold as Atlantic, Thermor or Sauter, with a
  connectivity entry in its menu. The heaters that have been tried are in
  [Heating and hot water](supported-devices.md#heating-and-hot-water).
- **The heater is in the Cozytouch app, or in no app at all.** Both work. Every heater of one
  Cozytouch installation hands over the same key, the key of that installation. A heater that is
  on no bridge has a key of its own.

It is not the route in these cases:

- **A pilot-wire interface.** Its own pairing does not work with the hub. It runs on the key of
  its Cozytouch installation, which a radiator of the same installation hands over: see
  [Thermor Interface Cozytouch](devices/thermor-pilot-wire-interface.md).
- **A water heater, a boiler or a heat pump.** Each has its own page under
  [Supported devices](supported-devices.md#device-pages).

[Key extraction](key-extraction.md) from a Cozytouch bridge is the other way to the installation's
key, and it suits a water heater whose menu offers no pairing while it is on the bridge. It worked
for one owner with two water heaters (issue #313) and for another with one (issue #310); a third
bridge found the hub and sent no key (issue #222).

## What you need

- The hub flashed with `discover_and_pair_button: true`, which the starter configs set.
- The ESPHome log open at `DEBUG` level.
- The heater's menu in reach. Pair one heater at a time.

## Steps

1. Open the pairing entry of the heater's menu. The table below gives the path for the models
   that have been tried; the menus are in French. The heater shows that it waits.
2. Press **Discover & Pair** on the hub
   ([where the buttons are](getting-started.md#where-the-buttons-are)). Press it once per attempt:
   a press made while an attempt runs is ignored, and the log says so.
3. Read the log. Between the lines `DEVICE KEY RECEIVED -- DO NOT SHARE IT` and
   `END OF DEVICE KEY REPORT` it prints a `climate:` block for the heater that includes its
   `system_key:`.
4. Put the key into `secrets.yaml`, paste the block under `climate:`, replace the key with
   `!secret ...`, and give the entity a name. Add the `io_model:` the heater's page names.
5. Flash the hub.

| Heater | Menu path | `io_model:` to add |
|---|---|---|
| [Atlantic AGILIA IO](devices/atlantic-agilia-io.md) | **Paramètres** → **Connectivité** → **Connexion** | none |
| [Thermor EMOTION 3 H](devices/thermor-emotion-3h.md) | **Paramètres** → **Connectivité** → **Connexion** | none |
| [Atlantic Adelis](devices/atlantic-adelis.md) | **Paramètres** → **Connectivité** → **Connexion** | `towel_dryer` |
| [Sauter Hekla](devices/sauter-hekla.md) | **Menu expert** → **Paramétrages** → **Connectivité** → **Envoyer clé** | `heater_with_light` |

The printed block looks like this:

```
  climate:
  - platform: home_io_control
    name: "My Device"
    io_device_id: "B6BDFC"
    io_device_type: "electrical_heater"
    io_subtype: 1
    system_key: "<32 hex characters>"
```

## What you should see

- The pairing takes a few seconds, or about 15 to 20 seconds when the hub has to search for the
  heater with a roll-call.
- The heater reports that a device was added.
- Until you reboot, the hub already controls the heater with the pulled key. After a reboot it
  needs the `system_key:` in your YAML.
- The key appears in the device log only. The Last Pairing Result sensor and the action results
  show the key's check value at most, so it is safe to share those. Remove the key from any log
  you post.
- Pairing the same heater again before you flash prints its block again.

## The other heaters of the same Cozytouch installation

A heater paired with a Cozytouch bridge holds the key of that installation, so every heater on it
hands over the same key. Pair one heater. For each of the others you need only its address and the
same `system_key:`:

1. Set `logger: level: DEBUG`.
2. Change that heater in the Cozytouch app.
3. Read the heater's address from the hub's `io_capture` log lines: the bridge's frames to the
   heater carry it as `dst=`.
4. Write a `climate:` entry with that `io_device_id` and the same `system_key:`.

Pairing reads the heater's key and leaves it unchanged, so the heater stays controllable from the
Cozytouch app.

## If it does not work

- **The log prints the key and no block** (`outcome=key_received`). The hub did not reach the
  heater. Run Discover & Pair again with the heater in its pairing entry, or put the key into a
  `climate:` entry's `system_key:`, flash, and press **Scan Paired Devices**. A heater answers only
  some roll-call requests, so repeat the scan if it finds nothing.
- **The attempt ends as `hub_key_returned`.** The heater already holds the hub's own key, and the
  hub did not reach it. Press **Scan Paired Devices**, and again if nothing answers. A heater that
  holds the hub's key gets a block without `system_key:`.
- **Nothing answers at all.** Bring the board closer for the pairing. One towel dryer did not pair
  at a received level of about -85 dBm and paired after the board was moved closer (issue #262).
- **The heater searches by itself and never takes the hub's answer.** An Atlantic Tatou does this
  on **Recevoir la clé**. An SX1262 board has taken its key from **Envoyer la clé** instead, with
  settings of its own and not on every try: see
  [Atlantic Tatou](devices/atlantic-tatou.md).
- **Any other outcome:** see
  [Diagnosing a failed pairing attempt](pairing.md#diagnosing-a-failed-pairing-attempt).

## Limits

- **A connectivity reset on the heater changes its key and its address.** The existing entry stops
  working: pair the heater again and replace the entry with the new block.
- **Each heater on no bridge has its own key.** Give every such heater its own entry with its own
  `system_key:`.

## How it works

In its pairing entry the heater answers discovery as a remote controller and refuses a key from
the hub. With [`pairing_key_transfer: auto`](configuration/tuning.md#pairing_key_transfer), the
default, the hub asks for the heater's key instead. After the heater proves the key, the hub reads
the address after the one that answered, where the heater itself usually sits, and runs a roll-call
under the key when that read gets no answer.

## See also

- [Heaters and water heaters in Home Assistant](heating.md): what the card of each heater kind offers
- [Heating and climate](configuration/climate.md): every option of the `climate:` entity
- [Pairing](pairing.md): the route for other devices that no hub has claimed
