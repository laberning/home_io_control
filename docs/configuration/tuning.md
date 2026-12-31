# Radio tuning
<!-- doxygen-label: guide_radio -->

The `tuning:` block changes the radio and pairing parameters that are normally fixed. Use it when
one device does not pair or answer with the defaults: you try values live from Home Assistant,
find the one that helps, and copy it into your YAML.

Most installations need no `tuning:` block. The values change what the hub transmits, so a wrong
one can make pairing fail or make a device reject the hub's frames. Change one value at a time,
and keep only the values that made a difference.

## Enabling the tuning UI

Add a `tuning:` block under `home_io_control:` and set `ui_controls: true`:

```yaml
home_io_control:
  node_id: "C0FFEE"
  system_key: "..."

  tuning:
    ui_controls: true
```

Every parameter then appears as a `number` or `select` entity under the device's **Configuration**
section, named `Radio …` or `Pairing …`, and a change applies without a reflash.

**Tuned values are not kept.** Every value returns to its default at a reboot. Copy a value that
works from the log into your YAML `tuning:` block. A key in YAML works without `ui_controls`.

## Tuning a device that does not pair

Work through the steps in order. They are a starting point: different devices need different
combinations.

### Before you start

1. **Turn on DEBUG logging**, so the log shows the pairing exchange and every frame:

```yaml
logger:
  level: DEBUG
  # Or keep the global level higher and raise only these tags:
  # logs:
  #   home_io_control: DEBUG
  #   home_io_control.exchange: DEBUG
  #   io_capture: DEBUG          # per-frame TX/RX packet capture
```

2. **Find the address the device itself uses.** Operate the device or put it in pairing mode and
   watch which `src=` address it transmits from and which `dst=` it targets (often `0x00003F`).
   Remotes and other devices share the air, so confirm that the `src=` is your device; unplugging
   other controllers during the test removes that noise. A device that never transmits and never
   answers is not in pairing mode, and no tuning value changes that.
3. **Change one parameter at a time**, press Discover & Pair, and read the result. With several
   changes at once you cannot tell which one mattered.
4. **Save the log of every attempt**, for example `esphome logs … > pairing-attempt-01.log`, with
   the tuning line the hub prints. That lets you compare attempts later.

### What to look for in the log

- `io_capture … stage=tx_frame …`: a frame the hub transmitted.
- A discovery response (`0x29`): the device heard a discovery command.
- `saw_challenge=1` in the exchange summary: the device answered the start of the key exchange.
- `Exchange failed … stage=…`: where in the flow it stopped.
- `took a long time for an operation (… ms)`: expected. A pairing attempt runs to its end in one
  go. Its length grows with `pairing_discovery_wait_ms` times the number of commands and retries,
  so keep `pairing_discovery_wait_ms` modest when you try several commands at once.

At boot and at the start of every pairing attempt, the component logs the active overrides:

```
[home_io_control] Tuning overrides active: pairing_discovery_commands=[0x28,0x2E] sx1262_post_tx_settle_us=750
```

or, when nothing is overridden:

```
[home_io_control] Tuning: defaults active
```

Each UI change is also logged in YAML-compatible form, ready to paste back:

```
[home_io_control] Tuning updated via HA: sx1262_post_tx_settle_us=750
```

### The steps

1. **Take a baseline and identify the target.** Press Discover & Pair with the defaults. Confirm the hub transmits (`io_capture … stage=tx_frame`) and watch whether
   any discovery response (`0x29`) comes back. While the device is in pairing mode, note whether
   the *target device itself* transmits (by its own `src=` address) and to which `dst=` address —
   that address is your best clue for the following steps.

2. **Check whether the device is already claimed by another hub.** This is the most common reason
   a device stays silent even after a correct PROG gesture and a factory reset (Double Power
   Cut) — a device that already holds a hub's key has nothing left to respond to a discovery with.
   If you have that hub, or can borrow it, and it is one of the
   [hubs you can take a key from](../supported-devices.md#hubs-you-can-take-a-key-from), use
   [key extraction](../key-extraction.md) against it instead of tuning discovery parameters against
   the device.

3. **If the device is genuinely factory-fresh** (never claimed by any hub) and still doesn't
   respond, the combined preset sends both broadcasts, in case the device expects to see `0x2E`
   alongside `0x28`. A broadcast `0x2E` on its own has never drawn a response from any device in
   the corpus — see
   [`pairing_discovery_commands`](#pairing_discovery_commands):
   ```yaml
   pairing_discovery_commands: ["0x28", "0x2E"]
   ```

4. **Match the address the device is active on.** If the device announces itself on a particular
   address (commonly `0x00003F`), force discovery to that exact address regardless of command,
   using an explicit destination:
   ```yaml
   pairing_discovery_commands: ["0x28"]
   pairing_discovery_destination: "0x00003F"
   ```
   …and try the reverse pairing of command and address too (`0x2E` to `0x00003B`). This decouples
   the *command* from the *address*, since a device may only answer on the specific address it is
   listening on — which is not always the command's conventional one.

5. **If the device is confirmed genuinely unpaired and still doesn't answer** any of the above,
   change the discovery broadcast's preamble — see
   [`pairing_discovery_preamble_ms`](#pairing_discovery_preamble_ms). Discovery
   goes out behind the short start preamble by default, which VELUX shutters answer. A device that
   may be a duty-cycled receiver can need the long wake-up burst instead:
   ```yaml
   pairing_discovery_preamble_ms: 300   # or go shorter: 2
   ```

6. **As a last resort, try the ACK-capable flag.** Real VELUX hubs send their discovery broadcast
   with `CTRL1_ACK` set. It is off by default — read
   [`pairing_discovery_ack_capable`](#pairing_discovery_ack_capable) before
   enabling it, and turn it back off if it doesn't help:
   ```yaml
   pairing_discovery_ack_capable: true
   ```

7. **If discovery is intermittent** (responses appear sometimes), widen the overall wait and
   initial dwell — but leave the hop slice alone or shorten it, not the other way around. Don't
   raise `sx1262_discovery_hop_slice_ms` here: the short default already reflects the measured
   optimum (see [the hop-slice parameters](#sx1276_discovery_hop_slice_ms--sx1262_discovery_hop_slice_ms)),
   so widening it back toward a long dwell makes things worse,
   not better:
   ```yaml
   pairing_discovery_wait_ms: 3000
   pairing_discovery_initial_dwell_ms: 500
   ```

8. **If discovery succeeds but key exchange fails** (`saw_challenge=0`, or the exchange stops
   after discovery), give the receiver more margin around the turnaround (SX1262 shown; on
   LR1121 boards use the `lr1121_*` equivalents of the radio-specific keys instead). If the device's replies are missed, widen
   the receive filter; only a noisy install gains from narrowing it. See
   [`sx1262_rx_bandwidth`](#sx1262_rx_bandwidth):
   ```yaml
   sx1262_post_tx_settle_us: 750    # then 1000
   sx1262_rx_bandwidth: 156.2       # then 187.2; 78.2 or 58.6 only to reject noise
   response_preamble_ms: 5          # then 7
   ```

   A longer response preamble also delays the hub's answer to the device's challenge. Some
   devices reject a late answer: a Somfy MOTO 1000 io garage drive ignored all six test commands
   behind a response preamble of about 6.7 ms (32 bytes on its SX1262 board) ([issue #163](https://github.com/laberning/home_io_control/issues/163)).
   If commands stop working after you raise it, set it back.

9. **If the logs show `channel busy` on a quiet channel** (`Try N ended: channel busy`), the hub is
   reading noise as traffic. It learns the limit from your board's own quiet level, and warns when
   a channel idles close to the highest limit it uses. Fix the limit a little above the level the
   debug log names, but read
   [Safety and compliance](#safety-and-compliance) before you leave a
   relaxed value in a permanent config:
   ```yaml
   lbt_rssi_threshold_dbm: -80
   ```
   The hub waits for a free channel and never sends onto a busy one; how long it waits and what
   `lbt_force_when_busy` changes is described under
   [Channel access](#lbt_rssi_threshold_dbm--lbt_force_when_busy).

After each step, note the tuning line and the outcome. When a combination works, paste it into
your `tuning:` block. If it makes a device work that is not in
[Supported devices](../supported-devices.md), please open an issue with it so the defaults can
improve.

## Parameter reference

Parameters fall into two groups: the **radio / physical layer** (how the chip transmits and
receives) and the **pairing protocol** (which frames are sent and how the hub waits for
answers). The *Radio* column shows which radio a parameter affects. On the SPI radios, a
chip-specific parameter (*SX1262*, *SX1276*, or *LR1121*) is accepted and ignored on any other
chip's boards, and *both* applies to all three. `radio_type: sx1276_software` reads the same *SX1276* parameters as `radio_type: sx1276`. A radio co-processor (`radio_type: bridle`) reads
fewer keys and rejects the others when the configuration is validated; the
[keys a hub with a co-processor reads](#keys-a-hub-with-a-co-processor-reads) are listed below the quick reference.

Each parameter below has a short **What we've seen** note. These summarise concrete behaviour
observed while getting pairing to work — treat them as starting hints, not guarantees, because
your device may differ.

> [!NOTE]
> **Background — channels & hopping.** The protocol uses three 868 MHz channels
> (≈868.25 / 868.95 / 869.85 MHz). A unicast reply comes back on the channel the request went
> out on, so those waits hold still — pairing's key-challenge/key-confirm waits and every
> command's wait for its first and final response alike. A broadcast roll-call reply is different,
> and which channels its wait covers depends on the pass: the `scan_paired_devices` always-alive
> pass skips the request channel (replies there are rare for that population), while its low-power
> pass listens on all three, including the request channel, because low-power replies have been
> observed landing there. Either way the wait lingers on any channel where it detects an incoming
> preamble. Several parameters below tune that wait — but if a device is never heard at all, the
> cause is usually the command/address, not the timing.

### Quick reference

| Parameter | Radio | Default | Range / options | What it does |
|---|---|---|---|---|
| `sx1262_rx_bandwidth` | SX1262 | `117.3` | `39.0` / `46.9` / `58.6` / `78.2` / `117.3` / `156.2` / `187.2` (kHz) | Receiver bandwidth (double-sideband). Widen it when one device's replies are missed. |
| `response_preamble_ms` | both | `3.5` | 1.5–70 ms | Preamble duration on reply frames, for the peer to lock on. See [Preamble durations](#preamble-durations). |
| `sx1262_post_tx_settle_us` | SX1262 | `500` | 0–2000 µs | Settling delay after TX before switching back to RX. |
| `sx1276_rx_bandwidth` | SX1276 | `41.7` | `20.8` / `41.7` / `62.5` / `83.3` / `125.0` (kHz) | Receiver bandwidth (single-sideband, so `41.7` spans 83.4 kHz); wider tolerates LO offset, narrower rejects more noise. |
| `sx1276_discovery_hop_slice_ms` | SX1276 | `5` | 5–200 ms | Per-channel dwell for any hopping listen — discovery and the `scan_paired_devices` roll-call alike. |
| `sx1262_discovery_hop_slice_ms` | SX1262 | `7` | 0–500 ms | Per-channel dwell for any hopping listen — discovery and the `scan_paired_devices` roll-call alike. |
| `exchange_start_response_wait_ms` | both | unset (the radio's band gives `400` ms on 868 MHz) | 200–4000 ms | Overrides how long to listen for a reply to a *start* frame (the first frame of a command). Unset, the radio's band decides, and the number entity shows no value. |
| `exchange_early_response_wait_ms` | both | `200` | 150–1000 ms | How long every attempt but the last listens when a mains device is asked more than once. The last attempt listens the start reply window (the band's, or `exchange_start_response_wait_ms` when set). |
| `exchange_response_wait_ms` | both | `500` | 200–4000 ms | How long to listen for a reply to a continuation frame, and for the post-auth final response. |
| `exchange_total_budget_ms` | both | `2500` | 500–12000 ms | Wall-clock ceiling on one whole exchange, including retries. |
| `lr1121_rx_bandwidth` | LR1121 | `117.3` | `39.0` / `46.9` / `58.6` / `78.2` / `117.3` / `156.2` / `187.2` (kHz) | Receiver bandwidth (double-sideband). `117.3` is confirmed on real LR1121 hardware. |
| `lr1121_post_tx_settle_us` | LR1121 | `500` | 0–2000 µs | Settling delay after TX before switching back to RX. |
| `lr1121_discovery_hop_slice_ms` | LR1121 | `7` | 0–500 ms | Per-channel dwell for any hopping listen — discovery and the `scan_paired_devices` roll-call alike. |
| `io2g4_hop_dwell_ms` | 2.4 GHz co-processor | `2` | 1–200 ms | Per-channel dwell for any hopping listen of a co-processor on 2.4 GHz. See [`io2g4_hop_dwell_ms`](#io2g4_hop_dwell_ms). |
| `cold_broadcast_reply_preamble_ms` | both | `20` | 1.5–70 ms | Preamble duration for the key-extraction responder's discovery reply (0x29) — the one reply a hopping peer has to catch cold. |
| `key_extraction_type_word` | both | `0x0080` | `0x0000`–`0xFFFF` | Device type the key-extraction responder's discovery reply (0x29) claims, as the reply's two type bytes. Applies to an open search only. See below. |
| `key_extraction_multi_info` | both | `0xDD` | `0x00`–`0xFF` | The key-extraction responder's discovery reply (0x29) flags byte: reply speed and whether the device sleeps. See below. |
| `start_preamble_ms` | both | `10` | 1.5–70 ms | Preamble duration for a directed *start* frame to a device **not** declared `low_power:` — an always-alive receiver that does not need the long wake-up burst. Low-power devices lead with [`low_power_wake_ms`](#low_power_wake_ms) unless [`low_power_wake_belief`](#low_power_wake_belief) believes them awake. Also governs the short copies of a 1W `oneway_controllers:` identity; see [Sending 1W commands](oneway-transmit.md#what-one-command-puts-on-the-air). |
| `low_power_wake_ms` | both | `510` | 300–1000 ms | Wake-up preamble duration on a directed start frame to a `low_power:` device believed at rest. See below. |
| `pairing_discovery_preamble_ms` | both | follows `start_preamble_ms` | 1.5–300 ms | Preamble duration on the discovery broadcast itself. See [`pairing_discovery_preamble_ms`](#pairing_discovery_preamble_ms). |
| `low_power_wake_belief` | both | `true` | `true` / `false` | Diagnostic switch. On, a `low_power:` device that was recently moving or heard from gets the short start preamble on its first try; off, every try uses the wake-up preamble. See below. |
| `lbt_rssi_threshold_dbm` | both | not set (learned) | -95 to -70 dBm | RSSI on a channel at or above which it counts as busy. Not set: the hub learns the limit from how quiet the channels are on your board. See [Channel access](#lbt_rssi_threshold_dbm--lbt_force_when_busy). |
| `lbt_force_when_busy` | both | `false` | `true` / `false` | When every channel stays busy for the whole waiting time, send on the quietest one instead of ending the attempt as "channel busy". See [Channel access](#lbt_rssi_threshold_dbm--lbt_force_when_busy). |
| `remote_activity_poll_delay_ms` | both | `2000` | 0–120000 ms | Delay from a linked-remote press (not a STOP) to the first status poll of its devices. See below. |
| `remote_activity_catchup_poll_ms` | both | `0` (off) | 0–600000 ms | Read every device with `linked_remotes` or under a one-way identity's `drives:` this long after the last exchange that followed a linked-remote press or a driven identity's command, to catch a press the hub missed. See below. |
| `pairing_discovery_commands` | both | `["0x28"]` | ordered list of `0x28` / `0x2E` | Which discovery command(s) to send, and in what order. |
| `pairing_discovery_destination` | both | `auto` | `auto` / `0x00003B` / `0x00003F` / `0x0001BB` / `0x0001BF` / `0x00FFFB` | Address the discovery frames are sent to. The last three are device-class addresses — see below. |
| `pairing_discovery_payload` | both | `none` | `none` / `0x00` | Optional payload byte (used by the alternate command). |
| `pairing_discovery_low_power` | both | `false` | `true` / `false` | Sets the LOW_POWER flag in discovery frames. |
| `pairing_discovery_ack_capable` | both | `false` | `true` / `false` | Sets the ACK (CTRL1_ACK) flag on the discovery broadcast only. Off by default — see note below. |
| `pairing_discovery_wait_ms` | both | `2000` | 500–5000 ms | How long to wait for a response after each discovery TX. Also the per-attempt listen window for each of the `scan_paired_devices` roll-call's attempts (up to six: three per power class). |
| `pairing_discovery_initial_dwell_ms` | both | `300` | 0–500 ms | Settle delay before the first discovery TX. |
| `pairing_key_exchange_retries` | both | `3` | 1–5 | Retries for the authenticated key-exchange phase. |
| `scan_power_classes` | both | `both` | `both` / `always_alive` / `low_power` | Which device power classes the `scan_paired_devices` roll-call calls. |
| `pairing_discover_confirm` | both | `send` | `skip` / `send` / `send_with_ack` | Whether/how to send `DISCOVER_CONFIRM` (0x2C) to a freshly-discovered device before the key exchange. |
| `pairing_key_init_delay_ms` | both | `300` | 0–10000 ms | Pause after the discover-confirm step (ACKed, refused, or silent) and before `KEY_INIT` (0x31). |
| `pairing_discovery_listen_channels` | both | `skip_request` | `skip_request` / `all` | Which channels the wait for a discovery response covers. |
| `pairing_discovery_send_channels` | both | `request` | `request` / `all` | Which channels the discovery requests go out on: `request` sends every attempt on 868.95 MHz, `all` rotates 868.95, 868.25 and 869.85 MHz (experimental). |
| `pairing_key_transfer` | both | `auto` | `auto` / `push` / `pull` | Send the hub's key to the device, or ask the device for its own key. `auto` pulls from a device that answers discovery as a remote controller and pushes to any other. |

`ui_controls` itself is a feature toggle (default `false`) that exposes these as entities; it is
not a tunable.

### Keys a hub with a co-processor reads

A radio co-processor (`radio_type: bridle`) takes a tuning key only when its radio reads it. A key
the radio ignores fails validation with a message that names the key and the band, and no entity
is created for it. The three SPI radios accept every key except `io2g4_hop_dwell_ms`, so a chip's
key on another chip's board stays accepted. Keys that belong to the hub rather than the radio (the
exchange windows, channel access, polls, pairing and key extraction) apply on every radio.

| Radio | Keys it rejects |
|---|---|
| 868 MHz co-processor (`bridle_band: io_868`) | `io2g4_hop_dwell_ms`; `sx1262_post_tx_settle_us` and `lr1121_post_tx_settle_us`, because the co-processor does the turnaround after a transmission; the SX1276 and LR1121 bandwidth and discovery-slice keys; the response-preamble byte keys of every chip (`sx1262_response_preamble`, `sx1276_response_preamble`, `lr1121_response_preamble`). It reads `sx1262_rx_bandwidth`, `sx1262_discovery_hop_slice_ms` and the [preamble durations](#preamble-durations): it wakes a device with a long preamble. |
| 2.4 GHz co-processor (`bridle_band: io_2g4`) | Every chip key, which are the bandwidth, post-TX settle, discovery-slice and response-preamble byte keys of the three chips, and `start_preamble_ms`, `cold_broadcast_reply_preamble_ms`, `response_preamble_ms` and `low_power_wake_ms` with their deprecated byte keys. A wake-up on 2.4 GHz is a fixed train, so a preamble duration reaches it only as the choice between the short and the long train. It reads `io2g4_hop_dwell_ms`, and `pairing_discovery_preamble_ms`, whose ceiling of 300 ms selects the long train (its deprecated byte key stops at about 213 ms and is rejected). |

Configuring a co-processor is described in [Configuration](index.md), building one in [Controlling 2.4 GHz devices](../2-4-ghz.md).

### Radio / physical layer — in detail

#### `sx1262_rx_bandwidth`

**Default:** `117.3`. **Range:** `39.0` / `46.9` / `58.6` / `78.2` / `117.3` / `156.2` / `187.2` (kHz). **Change it when** one device's replies are missed (`wait_first_timeout`, or a challenge without its final response) while other devices answer, or the log counts `did not parse as a frame` warnings. Try `156.2`, then `187.2`.

GFSK receiver bandwidth on the SX1262. The `did not parse as a frame` warnings in the log count
the frames that arrive but fail to decode.

The values are double-sideband: the total width of the filter, centred on the hub's own
frequency. Semtech sizes a GFSK filter as bitrate + 2 × deviation + carrier offset, which is
76.8 kHz for this waveform before any offset. The SX1262 has no automatic frequency correction in
this mode, so the filter alone has to absorb how far a device's transmitter sits from nominal.

*Observations:* `117.3` kHz is the default, the same as on the LR1121. It clears the 76.8 kHz figure
with about 20 kHz of margin, so a transmitter that sits off nominal still passes
([ADR 0087](../adr/0087-the-sx1262-receives-at-117-3-khz-by-default.md)). A device whose transmitter
sits further off needs a wider filter: a Somfy LightVar_Wh_io dimmer went from 4 of 11 commands
confirmed at `117.3` to 9 of 11 at `156.2`
([issue #119](https://github.com/laberning/home_io_control/issues/119)), and a hand-wired module with
a plain crystal needed `156.2` as well
([issue #177](https://github.com/laberning/home_io_control/issues/177)). Narrower values trim the edges of even an on-frequency
signal; `58.6` kHz is worth a try only if an install worked better there. The setting applies to
every device, so pick the value your least cooperative device needs and check that the others
still answer.

If one device's replies are missed — `wait_first_timeout`, or a challenge that arrives without its
final response — while other devices are fine, try `156.2`, then `187.2`. `39.0` and `46.9` are
well below the 76.8 kHz figure; use them only to probe a noisy install.

#### Preamble durations

Every preamble the hub sends is set as a duration in milliseconds, and it lasts the same on every
radio ([ADR 0097](../adr/0097-every-preamble-is-set-as-a-duration-the-same-on-every-radio.md)). A
receiver hears time, not bytes, and the same number of preamble bytes lasts longer on an SX1276
board, which sends each byte as 10 bit periods, than on an SX1262 or LR1121 board, which sends 8. An SX1276 with `radio_type: sx1276_software` sends 8 like them.
Each radio driver converts the duration into its own byte count at 38400 bit/s, so a configuration
means the same on every board and moving a hub to another board keeps its timing. The log lines
that print `preamble=` show the programmed bytes the radio was given; the one-way transmit line gives each copy's preamble in milliseconds.

| Preamble | Key | Default | On SX1262 / LR1121 / `sx1276_software` | On SX1276 |
|---|---|---|---|---|
| Wake-up for a resting `low_power:` device | [`low_power_wake_ms`](#low_power_wake_ms) | 510 ms | 2448 bytes | 1958 bytes |
| Start of a request to any other device | [`start_preamble_ms`](#start_preamble_ms) | 10 ms | 48 bytes | 38 bytes |
| Reply inside a session | [`response_preamble_ms`](#response_preamble_ms) | 3.5 ms | 17 bytes | 13 bytes |
| Reply to a broadcast discovery | [`cold_broadcast_reply_preamble_ms`](#cold_broadcast_reply_preamble_ms) | 20 ms | 96 bytes | 77 bytes |
| Discovery | [`pairing_discovery_preamble_ms`](#pairing_discovery_preamble_ms) | follows the start | 48 bytes | 38 bytes |

The wake-up copy of a one-way burst to a `low_power: true` identity lasts `low_power_wake_ms` too, and its other copies follow
`start_preamble_ms` ([Sending 1W commands](oneway-transmit.md#what-one-command-puts-on-the-air), [ADR 0115](../adr/0115-a-low-power-one-way-wake-up-lasts-the-hubs-wake-up-duration.md)).

The keys that set bytes (`low_power_wake_preamble`, `normal_start_preamble`,
`sx1262_response_preamble`, `sx1276_response_preamble`, `lr1121_response_preamble`,
`cold_broadcast_reply_preamble` and `pairing_discovery_preamble`) are deprecated. A configuration
that still sets one compiles and logs one warning naming the key to use instead. The byte value is
converted to the duration it gives on your board's radio, so the hub sends what it sent before: for
example `normal_start_preamble: 32` is about 8.3 ms on an SX1276 board and about 6.7 ms on an SX1262
board. A `low_power_wake_preamble` value that gives less than 300 ms on your radio, the floor of
`low_power_wake_ms`, is raised to 300 ms so a sleeping device still gets a wake-up, and the log says
so. A response key written for another radio than your board's has no effect. Setting a byte key
and the duration key that replaces it together is an error. Each old key keeps the byte range it had.

With `ui_controls: true` the preamble numbers show milliseconds. The three
per-radio response numbers become one, `Radio Response Preamble`, and `Radio Normal Start Preamble`
becomes `Radio Start Preamble`, so a dashboard card or automation that uses one of the old entities
needs the new one.

#### `response_preamble_ms`

**Default:** `3.5`. **Range:** 1.5–70 ms. **Change it when** the key exchange stalls right after discovery, above all with a device that was never paired. Raise it in small steps and check your other devices after each.

How long a preamble the hub puts in front of its *reply* frames (the key-transfer and
authentication responses), giving the peer time to lock on after the hub transmits.

*Observations:* a short preamble is marginal on the fast post-TX turnaround of the SX1262 and
LR1121 radios. A real controller's replies carry about 2.6 ms of preamble, and 12 bytes from an
SX1276 board last about 3.4 ms; the default 3.5 ms is the longer of the two. In one field run a Somfy
light's closing reply was lost after 13 of 38 challenges with an 8-byte preamble (1.7 ms), against
4 of 35 with 12 bytes (2.6 ms)
([issue #119](https://github.com/laberning/home_io_control/issues/119)). A VELUX INTEGRA mains
shutter on an SX1262 board whose challenge the hub answered moved in 1 of 6 batches of commands
with an 8-byte reply preamble, and in every batch with 32 bytes (6.7 ms) or more. In a later blind
comparison on the same shutter the default 3.5 ms did as well as 7 ms: with each, the shutter
answered all 15 close commands and moved in all three batches
([issue #87](https://github.com/laberning/home_io_control/issues/87)). The floor of the range,
1.5 ms, is about the protocol's nominal 8 bytes; already-paired devices lock onto that, but
brand-new devices often fail to decode on-air preambles of a few bytes, under 2 ms, and need
something longer. A longer preamble helps some devices and hurts others: it also
delays the reply, and a Somfy garage drive stopped acting from an end position behind a 32-byte
preamble ([issue #163](https://github.com/laberning/home_io_control/issues/163)). The setting applies
to every device of the hub, so raise it in small steps and check your other devices after each; see
[Tuning a device that does not pair](#tuning-a-device-that-does-not-pair). The same caution is why
`start_preamble_ms` (below) defaults to 10 ms rather than the floor.

#### `sx1262_post_tx_settle_us`

**Default:** `500`. **Range:** 0–2000 µs. **Change it when** fast replies (the challenge or the key frames) arrive corrupted on an SX1262 board.

How long the SX1262 waits after transmitting before switching back to receive.

*Observations:* experiments here established ~`500` µs as the minimum that keeps the
demodulator from mangling the first bytes of a quick reply after the transmit→standby→receive
transition. It works hand-in-hand with bandwidth — a narrower bandwidth generally wants a
longer settle.

#### `exchange_start_response_wait_ms` / `exchange_response_wait_ms`

**Defaults and ranges:** see the [quick reference](#quick-reference). **Change it when** a device that is in range and correctly paired is confirmed to answer late (check `wait_ms` in the log first): raise it. Lower it if slow failures are worse for you than missed commands. A device that does not answer at all gains nothing from a longer window.

How long the hub listens for a device's reply before giving up on a try. The radio's band gives
the start window (`400` ms on 868 MHz) and, for a `low_power` device, the low-power window, so a
band with other reply times needs no setting: a co-processor on 2.4 GHz gets `60` ms for both windows, because a
device there answers within a few milliseconds, and pauses `50` ms between the tries of one command, each retry
going to another channel. `exchange_start_response_wait_ms` is an override: leave
it out to use the band's window, and set it only to replace that window for start frames, for example
when a device ignores commands but is known to be in range and correctly paired. It changes nothing
else, and the boot log shows the window in effect (`Start reply window`).

*Observations:* for this device class, reply latency is fast-or-never rather than variably slow —
a device answers within a few milliseconds of the carrier dropping, or it does not answer at all.
A failure therefore shows up as no frame received rather than as a late arrival, so raising this
value cannot fix a device that genuinely fails to respond; check `wait_ms` in the logs first. The
`400` ms of the 868 MHz band sits comfortably above every directly measured reply from this device class while
keeping a failed exchange inside `exchange_total_budget_ms`. Raise it only for a device you have
confirmed genuinely answers late.

Every millisecond here is loop-blocking time on a *failed* exchange only (a successful one returns
as soon as the reply lands, see
[ADR 0013](../adr/0013-blocking-exchange-on-the-esphome-loop.md)), and a
failure costs this window once per retry (once per request for a mains device whose earlier
attempts listen [`exchange_early_response_wait_ms`](#exchange_early_response_wait_ms)). Raise it for
a stubborn device; lower it if slow failures are worse for you than missed commands.

#### `exchange_early_response_wait_ms`

**Default:** `200`. **Range:** 150–1000 ms. **Change it when** a mains device's `wait_ms` in the `Try N answered` log line exceeds it.

A mains-powered device answers within tens of milliseconds or not at all, so a command or a status
read that gets no answer does not need to wait the whole start window before it
is sent again. The hub sends such a request again without a gap: every attempt but the last listens
`exchange_early_response_wait_ms`, and the last listens the whole start window, so a device that
answers late still gets one full-length listen. With the defaults that is up to nine attempts about
220 ms apart, ending about 2.2 s after the first if none is answered. A `low_power` device keeps one
window on every attempt, and a stored-position command (favourite, vent) is sent as before, three
attempts with a gap, because a second copy can stop what the first started
([ADR 0075](../adr/0075-commands-and-the-key-pull-take-the-attempt-plan-and-early-attempts-listen-short.md)).

When a reply arrives damaged (its start is a valid frame start, but its checksum fails), the hub does not wait
out the rest of the window: it logs `Try N ended: damaged reply`, ends that attempt at once and sends the next
attempt as the plan says. This gives a weak device more chances in the same time, and the hub still accepts only
intact frames. Radios that drop damaged frames in the chip (the SX1276 in its own mode) never see them, so nothing
changes there.

One exception helps an authenticated request: on the radios that frame in software (`sx1262`, `lr1121`,
`sx1276_software`), a challenge from the device that arrives with one wrong bit is corrected through its checksum
and answered, so the attempt goes on instead of repeating. The hub corrects only that challenge, never an answer
that carries a value, a scan, a pairing frame or idle traffic. A wrongly corrected challenge gives a wrong
answer that the device rejects, so it costs an attempt and cannot show a wrong value
([ADR 0171](../adr/0171-a-challenge-the-hub-waits-for-may-be-corrected-by-one-bit.md)).

*Observations:* of the 52 start requests in the project's corpus that went to a device not declared
`low_power`, 47 were answered within 98 ms (median 66 ms). On the bench, an Izymo dimmer answered
36 to 42 ms after the start of the hub's transmission and a Sunea awning answered its status reads
within 33 to 49 ms. `200` is twice the slowest of the corpus replies.
Raise it for a mains device whose `wait_ms` in the `Try N answered` log line exceeds it; fewer attempts
fit the budget the higher it goes, and a value above the start window has the same
effect as that window.

#### `exchange_total_budget_ms`

**Default:** `2500`. **Range:** 500–12000 ms. **Change it when** you raise one of the response-wait parameters: raise this too, or the later retries of a command are skipped.

Wall-clock ceiling on one whole exchange, including retries. `exchange_start_response_wait_ms` and
`exchange_response_wait_ms` set how long each try waits; this caps how long *all* of them together
may run, so a try only starts if it can finish inside the budget. The time already spent, the gap
before the try, the try's own transmission (about 520 ms with the default 510 ms wake-up preamble,
[ADR 0044](../adr/0044-chip-neutral-transmit-intent-wake-level-idle-scanning-and-air-time.md)), the
window the try then listens (the radio's channel check and setup around each transmit are counted too: 14 to 27 ms, depending on the radio, [ADR 0149](../adr/0149-an-attempt-costs-the-channel-check-and-the-setup-of-the-radio-in-use.md)),
and, when the device has already challenged in this exchange, the wait for its final reply and the
answer to its challenge must together stay below it ([ADR 0073](../adr/0073-a-read-plans-its-attempts-and-an-attempt-must-fit-the-budget-with-its-windows.md),
[ADR 0075](../adr/0075-commands-and-the-key-pull-take-the-attempt-plan-and-early-attempts-listen-short.md)).
That last part matters for a mains device that challenges.

A `low_power:` target is the exception: its three tries behind the wake-up preamble always run, whatever
a busy channel or timing jitter added to the earlier ones, so its exchange is bounded by that count and
not by the budget (about 3.2 s at the default
[`low_power_wake_ms`](#low_power_wake_ms), a little more on a busy channel, and up to about
4.6 s when the device challenges every try and never sends its final reply)
([ADR 0095](../adr/0095-a-resting-battery-device-gets-a-2048-byte-wake-up-and-three-attempts.md)).

The budget also sets how often a status read that decides where a cover ended up is repeated: the
poll after a `stop`, the poll that confirms a cover that stopped short of its target, the polls
about 5, 15 and 30 seconds after a miss, and a one-off or refresh read. Such a read repeats without
a gap, as many times as fit (nine for a mains-powered cover at the default budget, never more than
nine; three for a `low_power` device, plus one short attempt when the hub has no recent news of
it or the read is a catch-up read, see [`low_power_wake_belief`](#low_power_wake_belief)), the
early attempts listening [`exchange_early_response_wait_ms`](#exchange_early_response_wait_ms). A command that is harmless to
repeat (a position, open, close, `stop`) is sent again the same way to a mains-powered device. If
every attempt is lost, the request blocks the hub for up to about 2.2 s, and a `stop` pressed
meanwhile waits behind a read. The reads during a move
stay single tries, so a `stop` pressed mid-move is not held up. See
[ADR 0074](../adr/0074-settling-reads-take-the-attempt-plan-and-progress-reads-stay-single-tries.md).

*Observations:* this exists to keep a failing command from blocking the ESPHome loop past its own
"took a long time for an operation" warning threshold (2550 ms — see
[ADR 0013](../adr/0013-blocking-exchange-on-the-esphome-loop.md)). If you raise either response-wait
parameter, raise this too, or later retries within the same command will silently be skipped once
the budget runs out.

#### `sx1276_rx_bandwidth`

**Default:** `41.7`. **Range:** `20.8` / `41.7` / `62.5` / `83.3` / `125.0` (kHz). **Change it when** discovery or key-exchange replies fail to decode on an SX1276 board at marginal range, or a device's transmitter drifts. The default has worked on every device tested.

GFSK receiver bandwidth on the SX1276, written to both the RX and AFC bandwidth registers.

*Observations:* the values are single-sideband — half the filter's total width — so the default
`41.7` kHz spans 83.4 kHz, just above the 76.8 kHz Semtech sizing figure for this waveform, and
is confirmed against real devices. The SX1276 also re-centres on each packet's carrier
automatically, which absorbs a device's frequency offset that the SX1262 cannot. It has worked
reliably at this default across the devices tested here, so this knob is
exposed for marginal-range or drifting installs rather than because a change was needed. Widen
it (`62.5`/`83.3`/`125.0`) when a device's transmitter drifts more than the controller's radio,
at the cost of admitting more noise; narrow to `20.8` for maximum noise rejection on a clean
signal.

#### `sx1276_discovery_hop_slice_ms` / `sx1262_discovery_hop_slice_ms`

**Defaults and ranges:** see the [quick reference](#quick-reference). **Change it when** a device is clearly present and its discovery response or its roll-call reply is never caught.

How long the receiver dwells on each channel while hopping. This governs every rotating listen in
the project, not just discovery: pairing discovery and the `scan_paired_devices` broadcast
roll-call both rotate across channels and both fall back to this value when they have no
loop-specific reason to dwell differently (neither does today). Change it when a device is
clearly present but its discovery response, or its roll-call reply, is never caught.

*Observations:* because a device often answers on a different channel than the request was
sent on, hopping during the wait is essential — a hop slice that never rotates would miss it.
Both chips dwell only a few milliseconds per channel and extend the dwell when a preamble or sync
word is detected, so a caught reply is not cut off mid-retune: the SX1276 uses a naturally fast
hop cycle, and a short SX1262 dwell fits more retunes into the same window, so the receiver is
more often already on the right channel when a reply starts. The floor of `0` is not a physically
meaningful minimum for the chip — coverage degrades gradually below the low single digits and
only collapses at the literal `0`, where `wait_for_packet(..., 0)` returns before anything can be
observed at all — so it is left open as an experimentally checkable floor rather than assumed.
Values near that floor are for probing it, not for everyday tuning.

#### `io2g4_hop_dwell_ms`

**Default:** `2`. **Range:** 1–200 ms. **Change it when** a 2.4 GHz device is clearly present and its discovery reply is never caught.

How long the receiver of a co-processor on 2.4 GHz dwells on each channel while the hub hops, in pairing
discovery and in the `scan_paired_devices` roll-call. A retune costs the UART time of the receive
command and the co-processor's ramp-up, about 0.3 ms at 1 Mbaud and 1.2 ms at 115 200 baud, so the
default of 2 ms sweeps all three channels in 6 ms. A slower UART needs no change at the default.
Whether a broadcast reply on 2.4 GHz needs a longer dwell is not yet measured; raise it if a device
is clearly present but its discovery reply is never caught. The key applies to a 2.4 GHz co-processor
only; see [the keys a hub with a co-processor reads](#keys-a-hub-with-a-co-processor-reads).

#### `lr1121_rx_bandwidth` / `lr1121_post_tx_settle_us` / `lr1121_discovery_hop_slice_ms`

**Defaults and ranges:** see the [quick reference](#quick-reference). **Change it when** you would change the matching SX1262 key, on an LR1121 board.

The LR1121 equivalents of the three SX1262 knobs above — same meaning (`lr1121_discovery_hop_slice_ms`
governs the roll-call as well as discovery, same as its SX1262/SX1276 counterparts), same
register-level reasoning (the LR1121's GFSK bandwidth encoding is register-identical to the
SX1262's, and it needs the same standby→retune→RX hop cycle, no fast hop). All four share the
SX1262's default values; the `117.3` kHz filter clears the 76.8 kHz sizing figure and is confirmed
on this chip. `lr1121_discovery_hop_slice_ms` is measured
independently on LR1121 rather than merely inherited, since the two chips are confirmed
separately and could in principle diverge.

*Observations:* the defaults were seeded from the confirmed SX1262 values and are confirmed
working on real LR1121 hardware — authenticated open/close/stop exchanges complete reliably
against a real awning at the stock settings. The main variable that still matters in practice is RF link quality (RSSI)
rather than these timing/bandwidth knobs — weak signal shows up as intermittent frame loss on
either leg of an exchange, which the existing per-command retry already absorbs.

#### `cold_broadcast_reply_preamble_ms`

**Default:** `20`. **Range:** 1.5–70 ms. **Change it when** testing key extraction only: the default sits above the 13.9 ms preamble real devices put on a discovery reply, and no case is known that needed a change.

Sized independently of `response_preamble_ms`: it governs only the "Recover System Key" feature's
discovery reply (0x29), the sole device-role reply that is `start=true` and therefore the one a
hopping/scanning peer has to catch cold, rather than a peer already parked on a held channel. The
default 20 ms is above the 13.9 ms preamble real devices put on a discovery reply.

#### `key_extraction_type_word` and `key_extraction_multi_info`

**Defaults and ranges:** see the [quick reference](#quick-reference). **Change it when** your vendor hub keeps searching during key extraction and never takes the hub as a device.

These two set the bytes the "Recover System Key" responder uses to describe its pretend device in
its discovery reply (0x29). Change them when your hub keeps searching but never takes the device:
some hubs only list products they know, or skip a device that says it sleeps.

- `key_extraction_type_word` is the reply's first two data bytes: the device type and subtype as
  they appear on air. The default `0x0080` is a roller shutter. It applies when the hub searches
  for any device; a hub that searches for one type gets that type in the reply.
- `key_extraction_multi_info` is the reply's flags byte. Its top two bits promise how fast the
  device answers, its lowest bit says whether it sleeps. The default `0xDD` says "answers within
  40 ms, sleeps": a hub then wakes the device with a long preamble, which the responder catches
  reliably.

Values that real devices send:

| Device | `key_extraction_type_word` | `key_extraction_multi_info` |
|---|---|---|
| Somfy Izymo dimmer (lighting receiver) | `0x0180` | `0xDC` |
| Somfy Sunea io awning | `0x0400` | `0xDC` |
| Somfy RS100 io roller shutter | `0x0080` | `0x1C` |

To copy another device, take the bytes from its own discovery reply in a frame log: in
`29 01 80 <address> 02 DC 00 0E`, the type word is `01 80` and the flags byte is `DC`.

A VELUX KLR 200, a VELUX KLF 200 and a Somfy TaHoma hand over their key with the defaults. A
Freebox Delta confirms the reply only with the always-listening byte `0xDC`
([#215](https://github.com/laberning/home_io_control/issues/215)). `0x1C` promises an answer
within 5 ms, which the responder cannot always keep, so use it only to test. If you change either
value, please report the result either way.

Write the values in hex: `0xDC`, or quoted as `"DC"` or `"01 80"` (quoted text is always read as
hex). A bare number without `0x`, such as `10`, is read as decimal (0x0A), the way the Home
Assistant entity shows it. With `ui_controls: true`, the
two number entities show the same values in decimal (`0xDC` is 220, `0x0180` is 384),
so you can try another value without reflashing.

```yaml
home_io_control:
  tuning:
    key_extraction_type_word: 0x0180
    key_extraction_multi_info: 0xDC
```

#### `start_preamble_ms`

**Default:** `10`. **Range:** 1.5–70 ms. **Change it when** a mains device on a marginal link misses start frames: raise it. Lower it toward the floor only when a start frame is still not heard.

The preamble in front of a directed *start* frame (`EXECUTE`, status poll, `GET_NAME`, rename,
identify, probe) whose target is **not** declared `low_power:`. An always-listening receiver does
not need a wake-up burst of hundreds of milliseconds, and some receivers never lock onto one that long —
so a normal start frame gets this shorter preamble, matching what real hubs send to an
always-alive device. A device declared `low_power: true` keeps the wake-up preamble ([`low_power_wake_ms`](#low_power_wake_ms)) on its start frames
unless it is believed awake — see [`low_power_wake_belief`](#low_power_wake_belief).

**The default is a duration, the same on every board.** 10 ms is 48 bytes on an SX1262 or LR1121
board and 38 bytes on an SX1276 board
([ADR 0097](../adr/0097-every-preamble-is-set-as-a-duration-the-same-on-every-radio.md)). Measured
against a Somfy dimmer, an SX1262 was answered on the first try 79% of the time with 32 bytes (6.7 ms)
and every time with 48 (10 ms), while an SX1276 sending 32 bytes (8.7 ms) was answered every time:
both radios need more than about 8 ms on air. The config dump in your logs prints the value in
milliseconds and in the bytes your radio was given.

Setting this key yourself overrides the default, **including a value below it** — useful if you are
bisecting a reception problem and want to see where your own device stops answering.

The same value governs the short copies of a 1W identity: every copy with `low_power: false`, the
three after the wake-up with `low_power: true`. With `low_power:` unset every copy is short, for every
manufacturer ([ADR 0122](../adr/0122-an-unset-one-way-low-power-sends-four-short-copies.md)); a battery or solar device needs `low_power: true`. See [Sending 1W commands](oneway-transmit.md#what-one-command-puts-on-the-air).

Sized independently of `response_preamble_ms` (that knob is a TX→RX turnaround property;
this is a cold-peer property). Drop it toward the 1.5 ms floor only if a start frame is still not
being heard, and raise it if a marginal always-alive link needs more. Because it is a
live tuning knob, bisecting the right value needs no rebuild.

#### `low_power_wake_ms`

**Default:** `510`. **Range:** 300–1000 ms. **Change it when** a resting VELUX SSL's commands need a second press: set `600` on a hub that drives no Somfy device. Keep `510` for Somfy devices. Lower it toward `300` only for a shorter wake-up, and compare how often a try at rest is answered (`Try N answered … preamble=`).

The wake-up preamble, in milliseconds, on a directed start frame to a `low_power:` device believed at rest.
The default is 510 ms, the same on every board ([ADR 0118](../adr/0118-the-wake-up-preamble-defaults-to-510-ms.md)):
it stays above the 427 ms that resting battery devices needed, and a mains one-way receiver (a Somfy Izymo
dimmer) obeys a `low_power: true` command with it, where it ignored most commands from 520 ms.
A VELUX KLI 110 remote sends about 600 ms of wake-up, and with about 600 ms all eight commands to two
resting VELUX SSL shutters landed on the first try
([pull request #240](https://github.com/laberning/home_io_control/pull/240)). A resting VELUX SSL solar
roller shutter answered a wake-up of about 213 ms on only about half the tries, which suggests it
listens less often than every 213 ms; a longer preamble spans more of its sleep cycle. Reporters with a
resting SSL saw 12 of 16 tries answered at 427 ms
([issue #151](https://github.com/laberning/home_io_control/issues/151)), against 8 of 17 at 213 ms
([issue #114](https://github.com/laberning/home_io_control/issues/114)). Compare how often a try
at rest is answered (`Try N answered … preamble=`); lower it toward `300` for a shorter wake-up.

A Somfy one-way receiver has an upper limit as well: in a bench run the Izymo obeyed a wake-up of up to
515 ms, obeyed 11 of 30 commands at 520 ms and 2 of 20 at 525 ms, and ignored every command from 530 to
600 ms ([ADR 0118](../adr/0118-the-wake-up-preamble-defaults-to-510-ms.md)). A battery Somfy receiver
and a two-way Somfy device are untested. Keep `510` for Somfy devices. A resting VELUX SSL has been
tested at 600 ms and above, not at 510 ms; set `600` only if its commands need a second press. The
setting is one value for the whole hub, so a hub that drives both kinds keeps `510`; a VELUX device
that then needs a second press needs a hub of its own with `600`. The hub logs a warning, at boot and
when you change the setting, when it is `520` or more and a one-way identity with `low_power: true`
transmits with the Somfy profile (an unset `manufacturer:` included). The warning is advice: the value is still used. Reports of what works are
welcome.

A longer preamble makes every try at rest longer: at 510 ms a try takes about 1.1 s. A `low_power:`
target keeps its three tries anyway, so a silent device holds the hub for about 3.2 s instead of the
2.5 s of [`exchange_total_budget_ms`](#exchange_total_budget_ms), and ESPHome may log that the
component took a long time. One wake-up to a resting device uses about 14 % of the hour that the EU
duty cycle allows on the request channel, which the hub does not
enforce
([ADR 0095](../adr/0095-a-resting-battery-device-gets-a-2048-byte-wake-up-and-three-attempts.md)). The
discovery with [`pairing_discovery_low_power`](#pairing_discovery_payload--pairing_discovery_low_power)
and the pairing frames after it, and the low-power pass of the
[Scan Paired Devices](../scan-paired-devices.md) roll-call, use the same setting. Pairing
discovery without the low-power flag keeps its own preamble. The wake-up copy of a one-way command to a
`low_power: true` identity lasts this value as well, so changing it also changes how long that copy
is on the air and how long a one-way command holds the radio (about 0.6 s at the default).

#### `low_power_wake_belief`

**Default:** `true`. **Range:** `true` / `false`. **Change it when** a device declared `low_power: true` got worse after an update: set it to `false` and report it.

A diagnostic switch, on by default.

A duty-cycled receiver at rest needs the wake-up preamble. One that is travelling — a VELUX solar
roller shutter mid-travel, for example — ignores that long preamble and answers only the short one,
so a `stop` or status poll sent to a moving shutter with the long preamble goes unanswered. With
this on, the hub tracks per device whether it is moving, and orders the tries of each directed
exchange accordingly:

| Believed | Try 1 | Try 2 | Try 3 |
|---|---|---|---|
| moving (a `stop`, or a move the device accepted in the last 2 minutes that is not yet known to have ended) | short | wake-up | wake-up |
| at rest | wake-up | wake-up | wake-up |

A read that decides where a cover ended up (described below), sent to a `low_power` cover that has
sent no status for 2 minutes and is not believed moving, cannot tell which of the two it will meet:
after a reboot, a refresh read or a read after overheard traffic, the cover may be travelling or at
rest. Neither can the catch-up read after linked-remote activity
([`remote_activity_catchup_poll_ms`](#remote_activity_catchup_poll_ms)), even when the cover
reported a moment ago, because a press the hub missed may have set it moving. Such a read makes
one extra attempt first, with the short preamble and a 100 ms listen, and then the three wake-up
attempts, so it reaches a moving cover and a resting one alike. A silent short attempt changes
nothing the hub believes. At the default wake-up the four attempts take about 3.7 s, past
[`exchange_total_budget_ms`](#exchange_total_budget_ms): the four attempts all run, and the read
ends after them
([ADR 0079](../adr/0079-a-cover-is-followed-by-its-execution-state.md),
[ADR 0095](../adr/0095-a-resting-battery-device-gets-a-2048-byte-wake-up-and-three-attempts.md)).
Experimental: no bench run has met such a read yet.

"Short" is [`start_preamble_ms`](#start_preamble_ms), "wake-up" is
[`low_power_wake_ms`](#low_power_wake_ms). Having merely heard from the device recently
does not count as moving: a resting VELUX SSL ignored the short preamble even 34 ms after it had
answered. A move is "known to have ended" when a status says stopped (including the reply to a `stop`, which
can still say "moving" while the motor winds down), or when an exchange sent while
the device was believed moving (other than a `stop`) draws no frame at all; the next exchange then
leads with the wake-up preamble. An exchange that draws no frame does not end the move while the
remaining travel time the device last reported has not run out: a moving receiver that missed one
frame is still moving, so the next poll leads short again. A `stop` the device received ends that
wait, whoever sent it: the hub's own, another two-way controller's or a linked one-way remote's. The
belief that the device was moving stays, and the next poll is a settling read (short, then wake-up,
wake-up), so a silent short try then counts as rest and the stop shows within a few seconds
([ADR 0145](../adr/0145-every-stop-a-device-receives-ends-its-remaining-time-hold.md)). The read at the predicted end of travel
(described on the [cover page](cover.md)) leads with the wake-up
preamble, since the cover has come to rest by its own count. Experimental: no low-power cover that
reports a remaining time has confirmed this on hardware. A status poll that only looks at a cover that is probably still moving (most scheduled polls) makes
one try and sends the first try's preamble; if it misses, the next poll a few seconds later is a
read that decides where the cover ended up, and repeats as often as the exchange budget allows
(three times for a `low_power` device, up to nine for a mains-powered one). So does the poll right after an accepted `stop`, the poll
that confirms a cover that stopped short of its target, and a one-off or refresh read. Devices not declared `low_power:` are unaffected, and the frame
itself never changes between tries. A mains-powered VELUX receiver that is always listening rejects the wake-up preamble, so declare it `low_power: false`.

To see which preamble reaches a device how soon after it last answered, read the per-try log lines.
Each carries `preamble=` (programmed bytes) and `age_ms=` (time since the device was last heard, counted to the
start of the try; `n/a` when it never was, or the switch is off). `wait_ms=` on the lines of an answered try and of a
challenge is the time from the end of the request's transmission to the first reply, the time the reply windows
measure, so it does not include the channel check, a back-off or the transmission itself:

```
Try 1 ended: no first response for cmd=PRIVATE(0x03) within 400 ms preamble=32 age_ms=6712
Try 3 answered: cmd=PRIVATE(0x03) wait_ms=44 preamble=1024 age_ms=8190
Auth challenge try=1 wait_ms=4 req_cmd=0x00 req_len=6 preamble=32 age_ms=1034 answer_us=8650
```

`answer_us=` on the challenge line is the time from receiving the device's challenge until the hub
is listening again after its answer. It includes the answer's own airtime.

With the switch off, every try to a `low_power:` device uses the wake-up preamble.

#### `lbt_rssi_threshold_dbm` / `lbt_force_when_busy`

**Defaults and ranges:** see the [quick reference](#quick-reference). **Change it when** the log shows `channel busy` on a channel you know is quiet. Read [Safety and compliance](#safety-and-compliance) first.

Channel access: before the hub sends a request (a command, a status or register read, a management
request) it measures the channel it is about to use, up to five readings about 1 ms apart. One
reading at or above the busy limit makes the channel busy, and the hub never sends onto a busy
channel. It waits a random time, from a few milliseconds up to about 40 ms and growing with
every busy check, while it keeps receiving, and then checks another channel. Every attempt of a
request takes a different channel than the attempt before it, because receivers scan all three
channels. The hub listens for the answer on the channel it sent on.

Without `lbt_rssi_threshold_dbm` the hub learns the busy limit on your board. While it listens it
takes about twelve readings a second on each channel and keeps the typical level of each. The limit
is the quietest channel's typical level plus 19 dB, never below -90 dBm and never above -75 dBm. A
quiet board therefore judges a channel busy from -90 dBm on, and a board that reads more background
noise (a LilyGO T3 V1.6.1 reads -88 to -90 dBm on a quiet channel,
[issue #228](https://github.com/laberning/home_io_control/issues/228)) still finds free channels.
For the first seconds after boot, until every channel has enough readings, the limit is -85 dBm. The
log shows the limit at INFO (`Busy channel limit -81 dBm, learned from this board's quiet level`)
when it is first known and when it changes by 3 dB or more. If a channel idles so high that little
room is left below -75 dBm, the log warns once per boot and names the channel and its level.

Set `lbt_rssi_threshold_dbm` to fix the limit yourself: the hub then uses exactly that value and
learns nothing, and the tuning number shows a value only then. If the log shows
`Try N ended: channel busy` while nothing else sends, the debug log names the level of every busy
check (`Channel busy (RSSI -88 dBm on …)`); set the limit a few dB above it.

The checks of one attempt last about 100 ms. If every channel stays busy that long, the attempt ends
as "channel busy": nothing is sent, the log line `Try N ended: channel busy` says so, and the exchange
goes on with its next attempt like after any other lost try. A request to a `low_power:` device
stays on channel 2, where its wake-up preamble is heard, and waits up to about 600 ms, so that a
remote's long wake-up on that channel can finish. In the worst case a command to a battery device
therefore blocks the hub for several seconds on a nearly always busy channel
([ADR 0096](../adr/0096-the-hubs-requests-take-a-free-channel-and-are-never-forced-onto-a-busy-one.md)).

A radio co-processor (`radio_type: bridle`) takes each reading on request, and it can fail to give one:
it is busy with its own transmission, it does not answer (the link then restarts), or it refused to tune to the channel.
The hub then judges the channel neither free nor busy. It sends nothing in that attempt, logs
`No reading of the channel (last on … Hz) for cmd=…: nothing sent` and goes on with the next attempt.
With a co-processor, the debug dump counts the readings it did not get (`radio_busy`, `no reply`, `refused`)
([ADR 0135](../adr/0135-a-radio-may-have-no-reading-and-an-attempt-without-one-fails.md)).

With `lbt_force_when_busy: true` the hub does not give up after that time: it measures all three
channels and sends on the quietest one (a `low_power:` device stays on channel 2). The send can
collide with the traffic that kept the channel busy, and a missing answer after it says nothing about
the device, so the hub does not treat it as a sign that a moving cover has stopped. Leave it off
unless a busy neighbour makes commands fail.

Every frame that opens a pairing step or a key pull (the confirmation of a discovered device, the
key init, the key pull request, the optional configuration and the key check) takes the same channel
access as a request, on the channels a request to a `low_power:` device may use, because the hub
cannot tell while pairing whether the device sleeps. On 868 MHz that is channel 2, so the step waits
up to about 600 ms for channel 2 to be free, and a step whose channel stays busy ends like a try that
got no answer. Every later frame of that step goes out on the channel of its first frame, and the
hub listens there
([ADR 0133](../adr/0133-pairing-and-the-key-pull-open-their-sessions-through-channel-access.md)).

Frames that answer within an exchange, such as the challenge response, go out at once on the channel
of the request without a check: the device is waiting for them, and some devices give up after a
single 5 ms delay (issue #178). Discovery requests and other broadcasts keep their own channel and
the older check against the same limit: five readings, 5 ms apart, then a send even if the channel
is still busy
([ADR 0045](../adr/0045-listen-before-talk-is-part-of-sending.md)); they leave out a channel the
band's channel set excludes. When the idle receiver is on
another channel, the radio first retunes to the channel being measured and waits about a millisecond
for the reading to settle; a co-processor does that wait itself before it answers. The threshold applies to the signal level at the antenna: on a board with
a front-end module the amplifier's gain is removed from the reading first (see
[Received signal strength](../front-end-modules.md#received-signal-strength)), so the same value means the same on every board.

`lbt_max_retries` is deprecated: the configuration accepts it with a warning and ignores the value,
because the time limits end the checks, not a count.

*Observations:* a device's own pairing-mode beacons made the channel read as busy (around
-77 to -83 dBm), which delayed every discovery transmit and slowed pairing noticeably. Raising the
threshold (less sensitive) lets the hub transmit through that.

> [!WARNING]
> **Leave `lbt_rssi_threshold_dbm` unset in a permanent configuration.** The learned limit keeps the
> hub from starting an exchange over traffic it can hear. A higher fixed threshold, or
> `lbt_force_when_busy: true`, makes it transmit over other devices on the band, and depending on
> your country's rules for the 868 MHz band that may not be allowed. Use them for a brief experiment
> only.

### Polls after a linked-remote press — in detail

The radio cannot listen while the hub transmits, so a press that starts during one of the hub's
own polls is lost (see [When a press is missed](remotes.md#when-a-press-is-missed)). These two
parameters change what the hub does after a press on a remote in a device's `linked_remotes`
([ADR 0080](../adr/0080-linked-remote-activity-is-followed-by-an-opt-in-catch-up-read.md)). Their
defaults keep the behaviour without them. A frame of a linked remote that is a known report moving nothing, such as an Amy wall switch's temperature report, is followed by neither read: see [Which frames are followed by a read](remotes.md#which-frames-are-followed-by-a-read).

#### `remote_activity_poll_delay_ms`

**Default:** `2000`. **Range:** 0–120000 ms. **Change it when** presses on your remotes in the seconds after a first press are missed, or a `low_power` cover should be read once at rest and not followed through its travel.

Delay from a linked-remote press to the first status poll of the devices it controls. The hub
then follows the move as after any command. A STOP still polls at once. Polls after another
two-way controller's traffic keep the 2-second delay.

*Observations:* people press a remote several times, or press two remotes one after another, in
the seconds after the first press, which is when the default polls run. On a `low_power` cover
whose full travel takes long (about 35 s on a VELUX solar screen), a delay a little longer than
that travel polls once at rest instead of tracking the move. That keeps the radio listening while
someone is at the remotes and needs fewer exchanges, at the cost of a later position update.

#### `remote_activity_catchup_poll_ms`

**Default:** `0` (off). **Range:** 0–600000 ms. **Change it when** a cover sometimes misses a press of a linked remote and stays wrong in Home Assistant.

Off at `0`, the default. Otherwise a linked-remote press, or a command the hub sends as a one-way identity with
[`drives:`](oneway-transmit.md#following-a-device-the-identity-drives), opens a burst, and every exchange the hub
runs while it is open moves its catch-up out to this many milliseconds after that exchange. When
the catch-up is due, the hub reads every device with `linked_remotes`, by remote id or by
`class:`, and every device under a `drives:`, once, and the burst closes. A cover that a missed press set moving answers "moving", and
the hub then follows it to rest as after any command. A read the device does not answer is repeated
once, this many milliseconds later; if that read is not answered either, the device waits for the next
burst
([ADR 0095](../adr/0095-a-resting-battery-device-gets-a-2048-byte-wake-up-and-three-attempts.md)).
A resting `low_power` cover answers a try only about three times in four, so the retry matters there.

The hub cannot know whether a missed press set a `low_power` cover moving, so the catch-up read
treats its state as unknown even when it reported a moment ago: it sends one short attempt, which
a moving cover hears, then the wake-up attempts a resting one hears (see
[`low_power_wake_belief`](#low_power_wake_belief)). This part has not run on hardware yet.

*Observations:* it costs one read per linked device per burst, and nothing while nobody touches a
remote. That suits `low_power` covers, where
[`status_refresh_interval`](cover.md#refreshing-the-status-at-rest) wakes the motor at every
interval. A few seconds, `5000` to `10000`, catch a cover while it still moves, so the cover
shows the move as it happens; a value longer than the covers' travel time reads them once at rest
instead. A press the hub missed without hearing any other press before it opens no burst, so
`status_refresh_interval` remains the answer for that
([issue #209](https://github.com/laberning/home_io_control/issues/209)).

### Pairing protocol — in detail

#### `pairing_discovery_commands`

**Default:** `["0x28"]`. **Range:** ordered list of `0x28` / `0x2E`. **Change it when** a device that was never on a hub does not answer the default discovery.

Which discovery command(s) the hub broadcasts, and in what order; it sends them in sequence and
stops at the first device response.

- `0x28` — standard 2W broadcast discovery, sent to `0x00003B`.
- `0x2E` — *alternate* discovery, sent to `0x00003F` — the address on which devices in a
  1W-triggered pairing mode (and their beacons) listen. Conventionally paired with payload
  `0x00` and `low_power` on.

`0x2A` (SPE roll-call) is **not** an option here, on purpose. It looks superficially similar —
authenticated with the configured `system_key`, broadcast to `0x00003B` — but only devices that
*already* hold your key answer it. A device sitting in learning mode, waiting to be paired, holds
no key yet and stays silent. So adding it to this list cannot help a pairing attempt succeed; it
would only add replies from devices you have already paired. It is a "who is still out there"
roll-call over your existing devices — a different question entirely from "who wants to pair".

If a "who is still out there" roll-call over your *already-paired* devices is what you actually
want, that is exactly what the `scan_paired_devices` hub action does — see
[Hub actions](actions.md).

*Observations:* plain `0x28` to `0x00003B` is what works. Broadcast `0x2E` has drawn **no
response on every device this project has real hardware evidence for** — a Somfy Izymo dimmer and
a VELUX KLR 200/KUX 100 pair both went unanswered (see the `CMD_DISCOVER_ALT_REQ` doc comment in
`proto_constants.h`, and GitHub issue #27 where two independent reporters also tried it with no
result). It only draws a response when *addressed* directly to an already-known node ID, which is
no help for first-contact pairing where the node ID is exactly what you don't have yet. Real
full-featured controllers (TaHoma) are seen broadcasting both `0x28` and `0x2E` during pairing,
which is why the combined preset (`0x28,0x2E`) still exists in the tuning select — but
on the evidence gathered so far, that's the controller hedging its bets, not `0x2E` actually
reaching a device `0x28` couldn't. Don't reach for `0x2E` as a fix for a stuck device; see
[Tuning a device that does not pair](#tuning-a-device-that-does-not-pair) for what to try instead.

#### `pairing_discovery_destination`

**Default:** `auto`. **Range:** `auto` / `0x00003B` / `0x00003F` / `0x0001BB` / `0x0001BF` / `0x00FFFB`. **Change it when** the device announces itself on another address than the one the command uses, or a light, dimmer or remote-controller class device never answers the ordinary discovery.

The address the discovery frames are sent to. With `auto` each command uses its conventional
address (above). An explicit `0x00003B` / `0x00003F` forces *every* configured command to that
address — useful for deliberately sending `0x28` to the alternate address, or vice-versa.

`0x0001BB` and `0x0001BF` are different in kind: they name the **lighting device class** rather
than every device. An io broadcast address packs the device type into its high bits, so light
(type 6) gives `0x0001BF` with the all-subtypes mask and `0x0001BB` with discovery's mask. Reach
for one only when a light or dimmer never answers the ordinary class-less discovery, and expect
nothing from it on any other device — a class-typed address is, by construction, ignored by
everything outside that class. Report what happens either way; no light has yet been confirmed to
answer one.

`0x00FFFB` is the same kind of address for the **remote controller** class (type 1023, discovery's
mask). An Atlantic Tatou heater that receives a key searches with this address, and a Tatou that
offers its key answers that search as a remote controller
([issue #199](https://github.com/laberning/home_io_control/issues/199)). To take such a heater's key,
start its key-sending function, then press Discover & Pair with this destination. The key comes by
pull: `pairing_key_transfer: auto` already pulls from a device that answers as a remote controller,
and `pull` forces it. A Tatou handed its key to an SX1262 board this way; the steps are on
[Atlantic Tatou](../devices/atlantic-tatou.md).

#### `pairing_discovery_payload` / `pairing_discovery_low_power`

**Defaults and ranges:** see the [quick reference](#quick-reference). **Change it when** you send `0x2E`. They have no effect on the plain `0x28`.

An optional single `0x00` payload byte, and the `LOW_POWER` frame flag.

*Observations:* the alternate discovery path is conventionally sent *with* the `0x00` payload
and `LOW_POWER` set, and some devices filter on them; they have no effect on the plain `0x28`
path, so only enable them alongside `0x2E`.

#### `pairing_discovery_ack_capable`

**Default:** `false`. **Range:** `true` / `false`. **Change it when** a device never answers `0x28`. Turn it back off if it does not help.

Sets `CTRL1_ACK` ("sender can handle 2W responses") on the discovery broadcast (`0x28`/`0x2E`) only
— not on any other frame in the pairing handshake. It has no effect on the `scan_paired_devices`
roll-call (`0x2A`) either, which is a separate, unrelated request path with its own fixed frame
shapes: the roll-call's low-power pass sets `CTRL1_ACK` itself, unconditionally, as part of that
pass's frame — see [`scan_power_classes`](#scan_power_classes).

*Off by default, and scoped to the discovery broadcast on purpose.* Setting `CTRL1_ACK` on every
outbound frame silences real Somfy awnings: they drop a frame carrying an unexpected `CTRL1` bit,
with no error and no reply. Real VELUX hubs send their discovery broadcast with this bit set, and it
is part of the confirmed pairing setup for a VELUX SSL solar roller shutter (see
[VELUX SSL solar roller shutter](../devices/velux-ssl.md)). For other families, turn it
on only to test a device that never answers `0x28`, and turn it back off if it doesn't help.

#### `pairing_discovery_preamble_ms`

**Default:** follows `start_preamble_ms`. **Range:** 1.5–300 ms. **Change it when** a device that is confirmed unpaired never answers discovery: `300` for one that may sleep, `2` for one that wants a shorter preamble.

The preamble duration on the discovery broadcast itself (`0x28`/`0x2E`). Unset by default:
discovery then follows [`start_preamble_ms`](#start_preamble_ms), the same duration every
first frame to an always-awake device gets (10 ms). A
short discovery is what VELUX SSL and SML shutters answer, so they need no entry for the preamble.
Some awake receivers never lock onto the long wake-up burst, which is why the default
is short.

Two cases change the default without setting this value. With
[`pairing_discovery_low_power: true`](#pairing_discovery_payload--pairing_discovery_low_power) the
discovery frame carries the low-power flag, and a first frame with that flag takes the wake-up
preamble (`low_power_wake_ms`). Changing `start_preamble_ms` moves discovery with it.

Setting a value overrides both. Use `300`, the top of the range and a wake-up burst on every radio,
for a device that stays silent behind the short discovery and may be a duty-cycled receiver (see
[Tuning a device that does not pair](#tuning-a-device-that-does-not-pair)); try `2` for one that wants it shorter still:

```yaml
tuning:
  ui_controls: true
  pairing_discovery_preamble_ms: 300   # a wake-up burst; 2 goes the other way
```

A value written through the number entity stays set until the next restart. While nothing
is set, the number shows the length discovery uses at boot; discovery follows a later change of
`start_preamble_ms` or `pairing_discovery_low_power` at once, the number only after a restart.
The log line `Tuning overrides active` names this setting only when it was set.

**It also bounds the rest of pairing.** The frames the hub then sends directly to the discovered
device (discover-confirm `0x2C`, key-init `0x31`, and the phase-3 `SetConfig1` `0x6F`) never use a
longer preamble than discovery did. The device has just answered a discovery with that preamble, so
it is listening and hears it, and some VELUX receivers ignore every frame behind the long
wake-up burst those frames would otherwise carry
([ADR 0029](../adr/0029-start-preamble-is-a-property-of-the-target.md),
[ADR 0078](../adr/0078-discovery-follows-the-start-preamble.md)). With a set value the log says so
(`Pairing: discovery preamble … B (set in tuning); directed frames to … are capped to it`, with the
programmed bytes).
Normal operation after pairing is not affected: it follows the device's own `low_power` setting and
its wake belief (see [`low_power_wake_belief`](#low_power_wake_belief)).

#### `pairing_discovery_wait_ms` / `pairing_discovery_initial_dwell_ms`

**Defaults and ranges:** see the [quick reference](#quick-reference). **Change it when** discovery responses appear only some of the time.

How long to wait for a response after each discovery transmit, and an initial settle before the
first transmit. `pairing_discovery_wait_ms` also sets the per-attempt listen window for the
`scan_paired_devices` action (see [Scan Paired Devices](../scan-paired-devices.md)); at the
default `scan_power_classes: both` that action makes six attempts (three channels, times two power
classes), so its total runtime is roughly 6x this value — 3x with
[`scan_power_classes`](#scan_power_classes) narrowed to one class.

*Observations:* the `300` ms initial dwell mirrors the conventional wait after a start frame.
Lengthening the wait only helps when responses are *intermittent* — merely extending the dwell
without hopping across channels did **not** help in testing; the fix was the hopping itself.

#### `pairing_key_exchange_retries`

**Default:** `3`. **Range:** 1–5. **Change it when** the key exchange fails now and then after a successful discovery. If it always fails, change `response_preamble_ms` and `sx1262_post_tx_settle_us` first.

How many times to retry the authenticated key exchange, each attempt using a fresh challenge.

*Observations:* the key-transfer step is the most fragile part of the flow on SX1262 — a
device may acknowledge the challenge yet never confirm the key. That is usually a
preamble/turnaround problem, so if extra retries alone don't help, address
`response_preamble_ms` and `sx1262_post_tx_settle_us` first. Retries mainly guard against
occasional transient decode failures.

#### `scan_power_classes`

**Default:** `both`. **Range:** `both` / `always_alive` / `low_power`. **Change it when** the installation has no solar or battery devices (`always_alive`, a shorter scan), or you test whether a sleeping device answers the low-power call (`low_power`).

Which device power classes the `scan_paired_devices` roll-call calls (see
[Scan Paired Devices](../scan-paired-devices.md)):

- **`both`** (default): a low-power pass (long wake-up preamble, all three channels) followed by
  the always-alive pass (short preamble, the two channels not used for that transmit) — six
  attempts total, roughly 13 seconds.
- **`always_alive`**: only the always-alive pass — three attempts, the ~6 s single-pass scan. Use
  this on an installation with no solar or battery devices; the report only gains one extra
  `NOTE:` line naming the excluded class.
- **`low_power`**: only the low-power pass — three attempts, roughly 7 seconds. Use this to test in
  isolation whether a sleeping device answers the low-power call at all, without the always-alive
  pass's replies muddying the result.

Bisecting a mixed installation in the field is the main reason to touch this: run `low_power` alone
to confirm which devices only answer the wake-up call, then `always_alive` alone to confirm the
rest still answer without it.

#### `pairing_discover_confirm`

**Default:** `send`. **Range:** `skip` / `send` / `send_with_ack`. **Change it when** the step appears to break a pairing that worked (`skip`), or a mains VELUX device does not pair with `send` (`send_with_ack`).

Whether — and how — the hub sends `CMD_DISCOVER_CONFIRM` (0x2C) directly to a freshly-discovered
device before proceeding to the key exchange (0x31). Every real controller this project has
captured sends this frame between the device's discovery response (0x29) and its own key-init
(0x31).

- **`send`** (default): sends 0x2C with `CTRL1_ACK` ("sender can handle 2W responses") clear in
  both cases — `0x00` to an always-alive target, `0x20` (`CTRL1_LOW_POWER` only) to a low-power
  one, matching every corpus hub's own shape for a low-power target. Setting `CTRL1_ACK`
  unconditionally has silenced real Somfy awnings before (see `pairing_discovery_ack_capable`
  above), so it stays off for an always-alive target here too, even though no captured hub sends
  that shape. Hardware-confirmed: a Somfy Izymo dimmer answers `send`'s 0x2C within ~25 ms. A
  short pause (`pairing_key_init_delay_ms`) follows the step before 0x31 is sent, whether or not
  the device answered.
- **`send_with_ack`**: like `send`, but sets `CTRL1_ACK` for an always-alive target too (`0x10`) —
  the shape captured VELUX hubs (KLR 200, KIG 300) and a Somfy Connectivity Kit use. A low-power
  target still gets `0x20`, identical to `send`. The Somfy Izymo dimmer never answers this shape
  (pairing still completes, after the full ~4.8 s no-answer wait), so don't use it for Somfy
  devices. It is only worth trying for an always-alive device (typically mains-powered VELUX) that
  answers discovery but never sends a 0x2D with `send`, and whose key exchange then fails.
- **`skip`**: kill switch. Sends no 0x2C and applies no pause. Use this if the step ever appears
  to cause a pairing regression.

The step never fails a pairing attempt in any mode: a refusal, silence, or wrong reply is logged
and pairing proceeds to the key exchange regardless. Cost: about +0.3 s (the pause) plus the
device's own reply latency when a 0x2D comes back on the first try; with no answer at all, up to
roughly 4.8 s for an always-alive target and 5.4 s for a low-power one (three 1.5 s tries, the
longer figure from the low-power target's wake-up preamble), pause included.

#### `pairing_key_init_delay_ms`

**Default:** `300`. **Range:** 0–10000 ms. **Change it when** a device answers the discover-confirm (`0x2C`) and stays silent to the key exchange.

A pause after the discover-confirm step and before `CMD_KEY_INIT` (0x31), applied regardless of
whether the device answered, refused, or stayed silent — for one simple rule instead of a
per-outcome one. Real controllers leave several seconds here, and they appear to spend that time
re-broadcasting 0x28 to look for more devices on the same channel, which this project's
single-device discovery phase has no equivalent of. `300` ms keeps pairing fast; a Somfy Izymo
dimmer pairs with both `300` and `5000`. Raise it only for a device that answers the 0x2C but
stays silent to the key exchange. Has no effect when `pairing_discover_confirm` is `skip`.

#### `pairing_discovery_listen_channels`

**Default:** `skip_request`. **Range:** `skip_request` / `all`. **Change it when** a device never answers discovery at all: set `all`.

Which of the three channels the hub listens on while waiting for a discovery response.

A broadcast's answers are not pinned to the channel the request went out on: each device that
answers keeps hopping on its own schedule, so the channel it happens to be on when it replies is
largely independent of the one that carried the request. Somfy always-alive replies seem to never come back on
the request channel, so the default `skip_request` spends the whole window
on the two channels that carry nearly all of them — a third more dwell on each.

Set `all` when a device never answers discovery at all. That measurement comes from devices we
already hear, so it cannot speak for one whose replies we might be missing entirely; `all` costs a
third of the dwell on the other two channels and removes the only blind spot the default has.

#### `pairing_discovery_send_channels`

**Default:** `request`. **Range:** `request` / `all`. **Change it when** a device never answers discovery, to try whether it listens on one channel only. Experimental.

Which of the three channels the hub sends its discovery requests on. Experimental.

With the default `request`, every discovery attempt goes out on 868.95 MHz, the channel a two-way
command uses. The key search of a vendor controller repeats its discovery request on all three
channels (868.25, 868.95 and 869.85 MHz), and a device that listens on one channel only hears the
search when it lands there. Set `all` and the three attempts of one Discover & Pair run go out on
868.95, 868.25 and 869.85 MHz in turn, so a device on any of them is reached within one run. The wait
for the reply after each attempt skips the channel that attempt used, as
`pairing_discovery_listen_channels` describes.

Try it on a device that never answers discovery, with the frame log on so the channel of each attempt
shows in the log. No device has been confirmed to need it; an
[Atlantic Tatou](../devices/atlantic-tatou.md) heater paired with it set, and was not tried without.

#### `pairing_key_transfer`

**Default:** `auto`. **Range:** `auto` / `push` / `pull`. **Change it when** `auto` picks the wrong direction for your device.

Which way the system key moves after discovery. `auto` is the default.

`auto` picks the direction from the device's discovery answer. A device that answers as a remote
controller (node type 1023) is pulled; any other device is pushed. The hub never switches to the
other direction inside one attempt: a refusal repeats, and a retry costs pairing time. Force a
direction with `push` or `pull` when `auto` guesses wrong.

`push` is the normal pairing: the hub sends its own key to the device, and the device confirms it.

`pull` asks the device for its own key instead. The hub sends a key request (0x38), the device
answers with its key, and the hub then challenges the device to prove that it holds that key. A key
request that draws no answer is sent again, without a gap and up to nine times in all for a
mains-powered device, three times with a gap for a `low_power` one, within
[`exchange_total_budget_ms`](#exchange_total_budget_ms). An Atlantic AGILIA IO radiator in its
display's pairing mode answers discovery as a remote controller and refuses a pushed key with
`COMMAND_UNKNOWN`, so `auto` pulls it (issue #165).

The device's answer to the challenge is a 6-byte code, and only the right key produces it, so a
match proves the key. The hub challenges up to three times while no answer comes back; an answer
that does not match ends the pull. When no answer comes back at all, devices that answer a roll-call
under the key prove it instead (see below). The log shows one `Key pull check` line with the key's *key check value*:
six hex digits that identify a key without revealing it, so the line is safe to post. Two attempts
with the same check value mean the device kept its key; two devices with the same check value
share one key.

What happens next depends on that check:

- The device sent the hub's own key: it is paired, and the log prints the usual YAML snippet. If the
  node that answered has no platform of its own (an AGILIA's remote-controller node), the hub looks
  for the devices that hold the hub key, registers the ones with a platform, and prints their blocks,
  which need no `system_key:` because they use the hub key. When it finds none, the attempt ends as
  `hub_key_returned`, nothing is registered, and the advisor reports `hub_key_no_responder`: press
  Scan Paired Devices.
- The device sent a different key and proved it: the hub looks for the devices that hold that key
  and registers every one that has a platform, carrying the pulled key as its own until you reboot.
  For an AGILIA that is the heater, usually at the next address up, not the node that handed the key over. The log prints one report, framed by a single `DO NOT SHARE IT` banner,
  with a ready-to-paste block per device that includes `system_key:`. The attempt ends as `paired` when
  at least one device was registered. With no device registered it ends as `key_received`, the log
  prints the key once, and the advisor reports `pulled_key_received`. The key appears in the device
  log only, never in the Last Pairing Result sensor or an action result.
- The device sent a key and never answered the challenge: the hub runs a roll-call under that key.
  Devices that answer it prove the key, and the hub registers and reports them as for a proven key.
  When none answers, the hub prints no key, the attempt ends as `key_exchange_failed`, and the advisor
  reports `key_pull_unproven`. Post the `Key pull check` line in your issue. See
  [ADR 0071](../adr/0071-a-pulled-key-without-an-answer-is-proven-by-the-devices-that-hold-it.md).
- The device answered the challenge wrongly: the hub prints no key, and the advisor reports
  `key_pull_unproven`.

A device that answers the key request with an error does not hand out its key: the advisor
reports `key_pull_not_offered`. Set `pairing_key_transfer: push` to pair it the usual way.

To look for the devices that hold a pulled key, the hub first reads the address one above an
Atlantic remote-controller node directly: one authenticated read of the heater's maximum setpoint.
An Atlantic radiator's heater answers that read reliably but a roll-call only now and then. When the
read gets no answer, or the node is not an Atlantic remote controller, the hub runs a roll-call
under the key instead (about 13 seconds). See
[ADR 0058](../adr/0058-pairing-reads-the-heater-behind-an-atlantic-pairing-node-directly.md).

Pulling is proven on three Atlantic AGILIA IO radiators, each of which hands over its own key and proves it (issue #165, [Atlantic AGILIA IO](../devices/atlantic-agilia-io.md)).
A Freebox Delta in its "Share your network" mode also hands over its key when pulled, but never
answers the challenge; seven of the reporter's devices answered the roll-call under it, which proved
the key (issue #215).

### Reading pairing results without the tuning UI

The **"Last Pairing Result"** sensor that comes with the Discover & Pair button summarises every
attempt in one machine-readable line. Its `lbt` and `advice` fields are the two most useful while
tuning: a high `lbt` count with a `channel_busy` advice code means the channel, not the parameters
above, is the bottleneck. The full field reference and advice codes are in
[Diagnosing a failed pairing attempt](../pairing.md#diagnosing-a-failed-pairing-attempt).

## Safety and compliance

`lbt_rssi_threshold_dbm` and `lbt_force_when_busy` exist for diagnostics only. Setting the
threshold too high (e.g. `-45 dBm`) or turning on `lbt_force_when_busy` can force transmissions on a
busy channel and may violate local regulations for the 868 MHz SRD band. Do not leave
aggressive LBT values in a production configuration.

## See also

- [Diagnostic probes](../diagnostic-probes.md) — asking a device directly what it answers to
- [Pairing](../pairing.md) — what the discovery parameters above are tuning
