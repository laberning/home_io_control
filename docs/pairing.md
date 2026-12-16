# Pairing
<!-- doxygen-label: pairing -->

Getting a device onto your hub. Picking the right route first saves more time than anything else on
this page.

## Which route should I use?

| Your situation | Route |
|---|---|
| A vendor hub controls the device today: one of the [hubs you can take a key from](supported-devices.md#hubs-you-can-take-a-key-from) | [Key extraction](key-extraction.md), then [Scan Paired Devices](scan-paired-devices.md). A factory reset instead drops each device from that hub, one by one |
| The device is new or factory reset, or only wall remotes have ever driven it | [Discover & Pair](#discover--pair), on this page |
| The device is a connected radiator or towel dryer sold as Atlantic, Thermor or Sauter | Discover & Pair from the heater's own menu: [Pairing an Atlantic, Thermor or Sauter heater](pairing-heaters.md) |
| A VELUX blind, awning or shutter with only its wall switch | Discover & Pair after a Gear press on the wall switch, and 1W enrollment if the product never answers: [VELUX INTEGRA](devices/velux-integra.md) |
| The device only takes one-way (1W) commands, or never answers Discover & Pair while a 1W remote still drives it | [Enrolling the hub as a 1W remote](oneway-enrollment.md): the hub joins as one more remote, with open, close and stop and no position feedback |
| A vendor hub holds the device, you would rather not take that hub's key, and you can open the device's own pairing window | [Pairing a device by address](#pairing-a-device-by-address) |
| A hub that the device belonged to is gone | Factory reset the device as its manual describes, register its local remote again if it has one, then Discover & Pair |
| A controller shares its key when you start a mode on it, and you know its node ID | [`pull_key`](configuration/actions.md#pull_key) |

```mermaid
flowchart TD
    A[Does a vendor hub with its own<br/>add-a-device wizard control<br/>the device today?<br/>Not a 1W wall switch or remote] -->|Yes| B[Use key extraction]
    B --> K{Would you rather not<br/>take that hub's key, and can<br/>you open the device's<br/>pairing window?}
    K -->|Yes| L[Pair it by address]
    A -->|No| C[Has a hub ever<br/>controlled the device?]
    C -->|No: it is new, or only ever<br/>driven by 1W remotes<br/>or wall switches| D[Use Discover &amp; Pair]
    C -->|Yes, a hub I<br/>no longer have| E[Factory reset it as its<br/>manual describes, then<br/>register its local remote<br/>again, if it has one]
    E --> D
    D --> F{Does it answer?}
    F -->|Yes| I[Copy the ready-to-paste<br/>block from the log]
    F -->|No, and its remote<br/>still drives it| J[Use 1W enrollment]
    F -->|No| G[See The device is<br/>never found in<br/>Troubleshooting]
    B --> H[Then press Scan Paired Devices<br/>to list everything on the key]
```

A wall remote does not claim a device the way a hub does: a shutter driven by several wall remotes
and never by a hub is unclaimed. A device that holds a hub's key does not answer discovery, and no
radio tuning changes that.

## Discover & Pair

### When to use this

For a device that no hub has claimed: new, factory reset, or only ever driven by wall remotes.

### What you need

- The hub flashed with `discover_and_pair_button: true`, which the starter configs set:

```yaml
home_io_control:
  # ...
  discover_and_pair_button: true
```

  It adds the **Discover & Pair** button and the **Last Pairing Result** sensor, the
  machine-readable outcome of the most recent attempt.
- The ESPHome log open at `DEBUG` level.
- A way to put the device into pairing mode. The device's page under
  [Supported devices](supported-devices.md) or its manual names the gesture.

### Steps

1. Put exactly **one** device into pairing mode.
   - **A device with a reachable PROG button of its own:** usually a 2 second press of that button.
   - **A device whose button is out of reach**, such as a motor inside a tube or a pergola, or a
     receiver with no button: hold PROG on a remote **already registered to that device** for about
     2 seconds, and **let go at the first jog** (or blink). Holding on longer can remove the remote.
     Straight after a power cut, it can factory reset the device.
   - If one remote drives several devices, power the others down first. A single PROG press puts
     every device registered to that remote into pairing mode at once.
   - Give each attempt **one** PROG press. On a remote that is already registered, a PROG press is
     also the add/remove step, so pressing it again while the device is still in pairing mode can
     close the window the first press opened.
2. Press **Discover & Pair** straight away ([where the buttons are](getting-started.md#where-the-buttons-are)).
   Some devices close their pairing window after a few seconds.
3. Watch the ESPHome log. On success it prints a ready-to-paste block with `io_device_id`,
   `io_device_type` and `io_subtype`, followed by the options the device's kind offers as comment lines.
4. Paste the block into your YAML and check the name, which is the one stored in the device if it has one.
   Keep the type as printed, also a raw numeric type such as `0x11`.
5. Reflash. The entity appears, and the hub starts reading the device's status.

### What you should see

- **Expect a few goes.** The hub sends discovery three times per press, and two or three presses
  are still common because the timing between PROG and the button matters. Press PROG again and
  repeat before you change any setting.
- Below the lines the device needs, the block lists every option its kind offers as a comment, with
  an example value. Remove the `# ` of a line to use it. A line that ends in
  `needs time_id: on the hub` also needs a `time:` source on the hub.
- Right after pairing, the hub asks the device for its stored name, and for a kind that has models
  also for its product number, and for a towel dryer's kind whether its mode register holds a
  value. The block uses the name as `name:`, so a device that has one needs no renaming. The characters
  ESPHome would read as a substitution or a template (`$` and the `%` of `<%`) are left out of the
  name, and `My Device` stands in when the device gives no name or one of only spaces. A question the
  device does not answer costs a few seconds and leaves the block as below: pairing never fails
  because of this step.
- A product the hub recognises gets an active `io_model:` line, and the block lists that model's
  options. Today that is the Somfy RS100 Solar io, by its product number
  ([`io_model: rs100_solar`](devices/somfy-rs100.md)), a towel dryer such as the
  [Atlantic Adelis](devices/atlantic-adelis.md), by a mode register that a radiator does not hold, and the
  [Atlantic Calypso Split V2](devices/atlantic-calypso-split.md), by its reference. The wall-mounted
  [Calypso V2](devices/atlantic-calypso.md#the-wall-mounted-calypso-v2) is recognised too and gets no
  `io_model:` line, because it is the plain product; its block lists its own options and no models.
  The hub only suggests the model: the entity follows the line in your YAML. Check that it names your
  product.
- Other kinds have several models, and the hub does not recognise yours. Their block lists
  the [`io_model:`](configuration/index.md#options-every-entity-shares) values: uncomment yours, or
  none when your product is not listed. A line such as `Only with io_model: towel_dryer` heads the
  options that need that choice; the options above the first such line work for every model.
- **A product number the hub does not know is logged** with a request to report it. Open a
  [GitHub issue](contributing.md#reporting-unsupported-devices) with the number from the line
  `answered product number "…", which this hub does not know`, the product's name and its kind,
  so the product can be recognised. An empty number is a normal answer and is not logged.
- A device that reports itself as low-power gets `low_power: true` in its block, and a low-power
  cover also gets `battery: true`, so its battery level shows up without editing.
- When the log says the type is unsupported or the discovery reply was incomplete, it prints no
  block. Follow its guidance and
  [report the device](contributing.md#reporting-unsupported-devices) with the raw type and
  subtype, the device model and the pairing log.

Do not add device entries with made-up IDs such as `000000` ahead of pairing. The hub reads every
device in the YAML, so a placeholder only produces failed exchanges in the log.

### If it does not work

- **Nothing answers.** Read [The device is never found](troubleshooting.md#the-device-is-never-found)
  before touching [Radio tuning](configuration/tuning.md). A device that already belongs to a hub
  does not answer discovery; key extraction reaches it, and so does pairing it by address.
- **A Double Power Cut is a reset step, not a pairing gesture.** After one, register the device's
  local remote again, if it has one, as its manual describes, then use the remote gesture of step 1.
- **The result reads `key_exchange_failed`.** The device may hold the key anyway. Run
  [Scan Paired Devices](scan-paired-devices.md) before retrying.
- **Any other result:** [Diagnosing a failed pairing attempt](#diagnosing-a-failed-pairing-attempt)
  explains every outcome and advisor code.
- **A device that needs a setting of its own for discovery** has it on its device page. The keys
  are [`pairing_discovery_preamble_ms`](configuration/tuning.md#pairing_discovery_preamble_ms) and
  [`pairing_discover_confirm`](configuration/tuning.md#pairing_discover_confirm).

## Pairing a device by address

### When to use this

For a device that a vendor hub holds, when you would rather not take that hub's key and can open
the device's own pairing window. Discover & Pair never finds such a device, because it answers no
discovery; this route skips discovery.

> [!WARNING]
> **The hub that held the device loses it.** Afterwards the device holds this hub's key, or the
> entity's own [`system_key:`](configuration/index.md) when it declares one, and nothing in this
> route can give it back. Do not use it on a device you still need on that hub.

### Steps

1. Find the device's node ID:
   [Finding a device's address](contributing.md#finding-a-devices-address).
2. Write the device's entity by hand with that `io_device_id`, and flash.
3. Open the device's pairing window with the gesture its manual describes.
4. Call the [`pair_device`](configuration/actions.md#pair_device) action with the device's ID.

Nothing in this route is broadcast, so devices that share a circuit can be done one after another:
open the window, then call the action once per device ID. The device's 1W remotes keep working,
and nothing is reset.

## Devices that hand over their own key

Some devices keep a key of their own and refuse a pushed one. The hub then asks for the device's
key instead, with [`pairing_key_transfer: auto`](configuration/tuning.md#pairing_key_transfer),
the default, and prints a ready-to-paste block that includes the device's own `system_key:`.

- **Radiators and towel dryers of the Atlantic group** pair this way from their own menu:
  [Pairing an Atlantic, Thermor or Sauter heater](pairing-heaters.md).
- **A [Freebox Delta](devices/freebox-delta.md)** hands over its installation's key the same way,
  with `pairing_key_transfer: pull` and "Share your network" open in the Freebox app.
- **A controller that shares its key only from a mode you start on it**, and does not answer
  discovery in that mode, is asked directly with the
  [`pull_key`](configuration/actions.md#pull_key) action and its node ID. The log names every
  controller the hub overhears (`Heard a request from`), so pressing a button on the controller
  shows its ID.

## Diagnosing a failed pairing attempt

`discover_and_pair_button: true` also creates a companion **"Last Pairing Result"** diagnostic text
sensor alongside the button. It updates after every attempt with a frozen, machine-readable
summary:

```
v1; outcome=paired; phase=complete; node=30E1F2; type=vertical_exterior_awning; attempts=1; lbt=0; dur_ms=842; heard=3; advice=none; check=-
```

| Field | Meaning |
|-------|---------|
| `outcome` | How the attempt ended; the values are listed below. |
| `phase` | The furthest stage the pairing state machine reached. |
| `node` / `type` | The node ID and type of the device that answered discovery, or `-` if nothing was paired. After a key pull this is the node that handed the key over; an AGILIA's heater appears only in the log report. |
| `attempts` | Number of discovery commands sent. An attempt started by the `pull_key` or `pair_device` action sends none, so it reports 0. |
| `lbt` | Busy channel checks consumed across the whole attempt, discovery's and the steps' alike; a channel-busy indicator. |
| `dur_ms` | Attempt duration in milliseconds. |
| `heard` | Total RX events seen, including ones the pairing classifiers rejected and a 1W gesture overheard just before the window opened. |
| `advice` | Comma-separated advisor codes, described below, or `none`. |
| `check` | The six-hex-digit check value of a key this attempt pulled and proved (a controller's own proof, or devices that answered under it), or `-`. Never the key itself. |

| `outcome` | Meaning |
|---|---|
| `paired` | The device holds the key and is registered. |
| `no_response` | Nothing answered discovery. |
| `invalid_response` | Traffic was heard during discovery, but no valid discovery reply. |
| `key_exchange_failed` | The key was sent but not confirmed. The device may hold it anyway, so run [Scan Paired Devices](scan-paired-devices.md) before retrying (issue #161). |
| `key_transfer_refused` | The device answered the key with an error; see the advisor codes. |
| `key_received` | A key pull got a different key and the device proved it, but no device that holds it could be registered; see [`pairing_key_transfer`](configuration/tuning.md#pairing_key_transfer). |
| `hub_key_returned` | A key pull got the hub's own key from a node no platform drives, and no device that holds the key answered. |

The format is stable and versioned (the `v1;` prefix), so an automation can alert when `outcome`
is not `paired`.

Discover & Pair blocks the hub while it runs, so a press made during an attempt is handled only
after it ends. The hub ignores a press it handles within a second of an attempt ending and logs that
it did: put the device back into pairing mode and press again.

The log also gets a full human-readable summary of every TX, RX, rejected RX, listen-before-talk
deferral and phase event, plus a total channel-hop count. When the overheard traffic tells a story,
one or more **pairing advisor** WARN lines turn it into a diagnosis. The advisor also considers the
15 seconds *before* the button press: a PROG press completed just ahead of it is 1W traffic, not
RF silence, and is reported as `1w_traffic`.

### Advisor codes

Each code names what the hub overheard and what to do about it.

#### `1w_traffic`

A 1W remote was seen performing 1W pairing (a broadcast to `00003F` with a 1W pairing command
byte). The broadcast does not identify a target, so this fires on any 1W pairing gesture in range.
Some ordinary presses use the same command byte, such as the My press of a Somfy Smoove or UP on a
VELUX 3UR B01, so a press on such a remote fires it as well.

A remote's PROG gesture, or such a press, was heard, and no device answered. That shows a remote
was used, **not** what state the device is in: the same frames have come just before a successful
pairing, too.
Check in order:

1. If a **two-way** hub already controls the device (a TaHoma, KLF 200, KLR 200, KIG 300, and
   similar; not a 1W wall switch or remote), it is almost certainly paired to that hub: use
   [key extraction](key-extraction.md).
2. Was the PROG press on a remote *already registered to this device*, released at the first jog?
   A longer hold can remove the remote, or reset the device straight after a power cut. On such a
   remote a PROG press is also the add/remove step, so give each attempt one press: a second press
   while the device is still in pairing mode can close the window the first press opened.
3. Was this the only device in pairing mode? One remote often drives several devices.
4. A Double Power Cut or factory reset is not a pairing gesture on its own. Afterwards a device
   with a local remote expects that remote to be registered again, as its manual describes, so do
   that first, then repeat 2. Some families document a separate gesture: a VELUX SSL has a physical
   **P** button that opens a 10-minute 2W registration window (see
   [VELUX SSL solar roller shutter](devices/velux-ssl.md)).

#### `channel_busy`

The busy channel checks were exhausted and the same source was heard repeatedly during the wait.

A repeating beacon (usually a nearby remote or sensor) is flooding the channel and delaying discovery transmissions, or a pairing step found its channel busy for its whole waiting time and sent nothing. Try again, or tune `lbt_rssi_threshold_dbm` — see [Radio tuning](configuration/tuning.md).

#### `foreign_controller`

A discovery response (0x29) was seen addressed to a node ID that is not this hub's.

Another controller (a TaHoma, say) is pairing the same device right now. Wait for it to finish, or make sure yours is the only controller with the device in pairing mode.

#### `key_push_not_accepted`

The device answered the hub's key with `COMMAND_UNKNOWN`, or it answered discovery as a remote controller (node type 1023) and the key step failed.

The device does not take a pushed key in this mode. It may hand over its own key instead: set `pairing_key_transfer` to `pull` or back to `auto`, described in [Radio tuning](configuration/tuning.md#pairing_key_transfer). An Atlantic AGILIA IO radiator does this in its display's pairing mode, and `auto` pulls it (issue #165).

#### `key_refused`

The device answered the hub's key with any other error. The message names the code.

If the device was paired before, run [Scan Paired Devices](scan-paired-devices.md) before retrying: it may already hold a key.

#### `key_pull_not_offered`

The hub pulled (`auto` for a remote controller, or `pull`), and the device answered the key request with an error.

The device does not hand out its key. Set `pairing_key_transfer: push` to pair it normally. A Somfy Izymo dimmer answers this way.

#### `key_pull_unproven`

The hub pulled, and the device sent a key but did not prove it holds that key: it answered the challenge wrongly, or never answered and no device answered a roll-call under the key either.

The hub prints no key. Post the `Key pull check` line in your issue: it contains no key.

#### `pulled_key_received`

The hub pulled, the device sent a different key, the device or a device answering a roll-call under it proved the key, and that roll-call found no device the hub could register.

The log prints the key once. Put it into the `system_key:` of the entity that controls the device, flash, and run [Scan Paired Devices](scan-paired-devices.md): the log prints its YAML snippet. Each device of this kind keeps its own key, so compare their `Key pull check` values.

#### `hub_key_no_responder`

The hub pulled, the device sent the hub's own key, it has no platform of its own, and no device that holds the key answered.

The device that pairs is not always the one to control: an Atlantic radiator's heater sits at the next address. Press [Scan Paired Devices](scan-paired-devices.md), and again if nothing answers; it prints the YAML block of each device that holds the key.

#### `pull_key_proven`

The [`pull_key`](configuration/actions.md#pull_key) action pulled a different key and the controller proved it holds it.

The key is in the device log, printed once, not in this result. Put it into the `system_key:` of the entity of each device the controller operates. No search for devices was made.

#### `pull_key_own_key`

The `pull_key` action pulled the hub's own key: the controller already shares this hub's key. Add its devices by their IDs with the hub's `system_key:`.

#### `pull_key_refused`

The controller answered the `pull_key` request with an error; the message names the code. Start the controller's key-sharing mode and run the action again within its window.

#### `pull_key_unanswered`

The controller sent no key to the `pull_key` request. Check the node ID by pressing a button on the controller and reading it from the log, start its key-sharing mode, and run the action again within its window.

#### `rf_silent`

Nothing at all was heard on any channel during the whole discovery window.

Either the radio is not receiving (antenna, wiring, wrong tuning), or the channel was quiet for those few seconds. Look at the rest of the log first. If it shows other IO-Homecontrol frames being received (your remotes, a neighbour's devices), the radio works, and this reads as "the device did not answer". Only if nothing is ever received, check the antenna and radio tuning before pressing PROG again.

## See also

- [Key extraction](key-extraction.md) — the route for a device that already has a hub
- [Scan Paired Devices](scan-paired-devices.md) — listing every device that holds your key
- [Diagnostic entities](diagnostic-entities.md) — what the companion sensors report
- [Radio tuning](configuration/tuning.md) — when discovery gets no answer
