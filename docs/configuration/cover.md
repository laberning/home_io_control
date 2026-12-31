# Covers
<!-- doxygen-label: cfg_cover -->

A shutter, awning, blind, window, garage door or gate appears as a Home Assistant cover with open,
close, stop and a position that the motor reports. This is the most used platform.

**Status:** confirmed on Somfy and VELUX motors; [Supported devices](../supported-devices.md) has
the status of each product, and a kind marked experimental there is experimental here.

```yaml
cover:
  - platform: home_io_control
    name: "Patio Awning"
    io_device_id: "FEEB1E"
    io_device_type: "vertical_exterior_awning"
```

Discover & Pair and Scan Paired Devices print this block for your motor.

## Configuration variables:

- `invert_position` (Optional): Explicitly override the open/close position mapping. When omitted, the hub uses the learned device profile and automatically inverts families such as horizontal awnings once their type is known.
- `optimistic_state` (Optional, default: `true`): Show the requested position/movement direction immediately — for both commands to the entity (open/close/set-position/stop) and commands from a linked 1W remote — instead of waiting for the confirming poll or device response. The confirming poll/response always still runs and is the source of truth; optimistic state only fills the wait for it. Set `false` for a device where you don't want the entity to show assumed movement, for example one with an unreliable RF link where a stale optimistic state could be misleading.
- `travel_speed` (Optional): The speed a position move asks the motor for: `default`, `silent` or `fast`. Without the key the hub sends the short frame a wall control pad sends, which leaves the speed to the motor (`default`). `silent` is the manufacturer app's "silent operation" speed, slower and quieter. `fast` asks for the fast speed profile. Only a kind that takes a travel-speed parameter accepts the key: config validation rejects it on garage openers, on interior venetian blinds, on dual roller shutters and on any device of subtype 58, and its message says to remove the key. On an interior venetian blind the first functional parameter is the slat orientation and on a dual roller shutter it is the upper curtain, so neither takes a speed there (experimental, see [Interior venetian blinds and dual roller shutters](cover.md#interior-venetian-blinds-and-dual-roller-shutters)). Nothing on the wire reports a device's current speed, so, like `invert_position`, this is a declared preference rather than a readback. Declaring the key generates a `<Cover Name> Travel Speed` select so the speed can be changed at runtime; the YAML value is the boot state. See [Travel speed](cover.md#travel-speed).
- `silent` (Optional, deprecated): The two-way form of `travel_speed`, with a `<Cover Name> Silent Operation` switch instead of the select. It still works but logs a warning, and it will become a config error. Replace `silent: true` with `travel_speed: silent` and `silent: false` with `travel_speed: fast`, then point any automation or dashboard that used the switch at the `<Cover Name> Travel Speed` select. A cover takes one of the two keys, not both.
- `rain_sensor_poll_interval` (Optional): Ask the device how far its own rain protection lets it open, once per interval, and report the answer as a binary sensor. The minimum is `1min` and there is no default: omit the key and nothing is sent and no entity is created. Declaring it generates a `<Cover Name> Rain sensor` binary sensor. Confirmed on VELUX windows with a wired rain sensor. On a device from another manufacturer the reading is experimental: a Somfy Sunea awning answers the request and reads dry, but no capture shows a Somfy device under a rain or wind lock, so a wet reading from it is unconfirmed. Read [Polling for rain](cover.md#polling-for-rain) before choosing an interval, because every poll uses transmit time that the hub shares with everything else it sends.
- `sun_level_poll_interval` (Optional): Ask the device for the value of its built-in sun sensor once per interval, and publish it as a `<Cover Name> Sun level` sensor. The minimum is `1min` and there is no default: omit the key and nothing is sent and no entity is created. Experimental, confirmed on one Somfy RS100 Solar io. See [Sun level and battery level](cover.md#sun-level-and-battery-level) before choosing an interval.
- `battery_level_poll_interval` (Optional): Ask the device for its battery level in percent once per interval, and publish it as a `<Cover Name> Battery level` sensor. The minimum is `1min` and there is no default. Experimental, confirmed on one Somfy RS100 Solar io. See [Sun level and battery level](cover.md#sun-level-and-battery-level).
- `automation_lock` (Optional, default: `false`): Generates a `<Cover Name> Automation Locked` binary sensor, on while the motor refuses commands at automation priority, for example behind an A/M switch on M. The hub asks the motor whether it is locked once after boot and then once an hour while the sensor is on, and the sensor also follows the answers to [`set_position_automatic`](actions.md#set_position_automatic) and the heard flips of a switch in `linked_remotes`. Experimental. See [Automation lock](cover.md#automation-lock).
- `status_refresh_interval` (Optional): Read the device's status whenever it has reported none for this long, so a change the hub did not hear shows up within the interval. The minimum is `1min` and there is no default: omit the key and the hub reads a cover at rest only when something prompts it. It creates no entity. See [Refreshing the status at rest](cover.md#refreshing-the-status-at-rest).
- `battery` (Optional, default: `false`): Report the battery level a battery or solar device includes in its status replies. Generates a `<Cover Name> Battery Low` binary sensor and a `<Cover Name> Battery` text sensor. It sends nothing extra over the radio. See [Battery level](cover.md#battery-level).
- All standard options from the ESPHome cover base schema also apply, including `id`, `device_class` (see [Home Assistant device class](cover.md#home-assistant-device-class)), `icon`, entity metadata, MQTT options, and cover automations such as `on_opening`, `on_closing`, and `on_idle`.

The keys every entity shares, such as `name`, `io_device_id`, `io_device_type`, `io_subtype`,
`status_poll_interval`, `low_power` and `linked_remotes`, are in
[Options every entity shares](index.md#options-every-entity-shares).

## Supported device types

Every position-capable kind is a cover: roller shutters, awnings, interior and exterior blinds,
window openers, curtain tracks, pergolas, and garage, gate and door openers.
[Node types and subtypes](../device-types.md#node-types-and-subtypes) lists them with the name to
write in `io_device_type:`.

A cover whose declared kind no capture or report has confirmed on a real device (a swinging
shutter of subtype 58, a sliding window with a lock) logs one warning when the config is built. The config is
accepted and the cover is created; the warning asks you to
[report what happens](../contributing.md#reporting-unsupported-devices).

## Home Assistant device class

A cover that declares `io_device_type` and no `device_class:` gets the class of its kind, so Home
Assistant shows the matching icon and wording. Set `device_class:` yourself to override it, or
`device_class: ""` for none.

| `io_device_type` | Default `device_class` |
|---|---|
| `garage_opener` | `garage` |
| `gate_opener` | `gate` |
| `rolling_door_opener` | `door` |
| `window_opener`, `sliding_window` | `window` |
| `roller_shutter`, `dual_roller_shutter`, `swinging_shutter` | `shutter` |
| `interior_venetian_blind`, `exterior_venetian_blind`, `louvre_blind` | `blind` |
| `vertical_interior_blind` | `shade` |
| `curtain_track` | `curtain` |
| `horizontal_awning`, `vertical_exterior_awning` | `awning` |

Every other kind, including `bioclimatic_pergola`, has no default class.

## Entities this creates

A cover entity, the [companion diagnostic entities](../diagnostic-entities.md) every device gets,
and the entities below, each only where its condition holds:

- **`<Cover Name> Favorite Position`**: a button, generated for any cover with a declared
  position-capable `io_device_type` except garage openers, whose motors refuse the favorite
  command (issue #163). It sends the protocol's favorite or My-position command. A motor with no
  favorite position refuses the command before authenticating, and nothing moves. The position the
  button recalls can be written with the
  [`set_favorite_position`](actions.md#set_favorite_position) action.
- **`<Cover Name> Ventilation Position`**: a second button, for covers with `io_device_type` set
  to `window_opener` or `ventilation_point`. It moves the device to a predefined partially-open
  position suitable for air exchange.
- **`<Cover Name> Partial Position`** (garage openers) and **`<Cover Name> Pedestrian Position`**
  (gate openers) — buttons disabled by default: enable them in Home Assistant before
  you use them. See [Partial and pedestrian position buttons](cover.md#partial-and-pedestrian-position-buttons).
- **`<Cover Name> Silent Operation`**: a switch, generated only when the deprecated `silent:` is
  declared.
- **`<Cover Name> Travel Speed`**: a select with the options `default`, `silent` and `fast`,
  generated only when `travel_speed:` is declared. See [Travel speed](cover.md#travel-speed).
- **`<Cover Name> Automation Locked`**: a binary sensor, generated only with `automation_lock: true`. See [Automation lock](cover.md#automation-lock).
- **`<Cover Name> Rain sensor`**: a binary sensor with device class `moisture`, generated only
  when `rain_sensor_poll_interval:` is declared. See [Polling for rain](cover.md#polling-for-rain).
- **`<Cover Name> Battery Low`** and **`<Cover Name> Battery`**: a binary sensor and a text
  sensor, generated only with `battery: true`. See [Battery level](cover.md#battery-level).
- **`<Cover Name> Sun level`** and **`<Cover Name> Battery level`**: sensors, each generated only
  when its poll interval is declared. See
  [Sun level and battery level](cover.md#sun-level-and-battery-level).
- **No entity shows the stored favorite position.** The Favorite Position button moves the cover to its stored position. The [`set_favorite_position`](actions.md#set_favorite_position) action stores a new one and [`clear_favorite_position`](actions.md#clear_favorite_position) clears it.

These follow the cover's own `device_id:`, if one is set, so they group under the same Home
Assistant device as the cover itself.

Generating them is compile-time only. If `io_device_type` is omitted and learned later from radio
traffic, the controller can still operate the cover normally, but it cannot add new ESPHome
entities at runtime after boot, and it cannot drop the position slider of a device that only opens
and closes. The same applies to the diagnostic sensors. Declare `io_device_type` and `io_subtype`
as the ready-to-paste YAML from [Discover & Pair](../pairing.md#discover--pair) prints them.

## Position and state

A two-way cover reads its position from the motor, so it needs no travel time. Travel times
(`open_duration`, `close_duration`) exist only on the hub's one-way identities, see
[A position from the travel time](oneway-transmit.md#a-position-from-the-travel-time)
([issue #289](https://github.com/laberning/home_io_control/issues/289)).

- **Position starts at fully open and becomes real after the first status reply.** The protocol
  has no "report your position" request that works from cold, so a cover reports `1.0` until the
  device says otherwise. Internally the hub uses `212.0` as its unknown-position marker, but that
  value never reaches the ESPHome `position` field, so a lambda can treat any value in `[0.0, 1.0]`
  as valid. The OLED of the V2 example config shows `100%` until then.
- **Home Assistant disables the button that has nothing left to do.** It disables Open on a
  fully open cover and Close on a fully closed one; a cover stopped in between offers both. Before the
  first status reply the cover counts as fully open, so Open is disabled until then. A cover that only
  opens and closes keeps both, see [Covers that only open and close](cover.md#covers-that-only-open-and-close).
- **A failed command reverts the entity.** If a device is unreachable or refuses a command — a
  silent timeout or an explicit `LIMITATION_BY_WIND` alike — the entity returns to the last
  position the device reported and an idle state rather than staying mid-travel. A failed stop
  keeps showing the movement it tried to stop, toward the same target, rather than claiming the
  cover stopped, and a failed tilt withdraws its predicted slat angle. With `optimistic_state: false` there is no assumed movement
  to revert. The refusal itself shows up in the `Active Issue` sensor — see
  [Diagnostic entities](../diagnostic-entities.md).
- **A cover that stops a little off its target goes idle one status poll later.** Some motors
  report "stopped" a fraction of a percent short of where they were sent, for example a VELUX SSL
  at an end stop ([issue #151](https://github.com/laberning/home_io_control/issues/151)). The hub
  polls once more, and when the device reports the same place again, the cover shows idle at the
  position the device reports. Position and tilt are published in whole percent, as Home Assistant
  shows them, so a cover that rests at 99.7 % closed shows closed. A cover stopped elsewhere keeps
  its position; it is never rounded to the target.
- **A cover whose device goes quiet after a move goes idle once the hub stops polling.** If the
  device never reports again after a move, the cover shows idle at the last position it reported
  when the hub gives up polling, about 2 minutes after the move. The hub retries a missed poll
  at growing gaps (5 s, 15 s, 30 s, 60 s) and stops once the next gap would end more than 4 minutes
  after the move. The same holds for a move the hub found by reading the device. Four minutes
  cover two of the slowest travels measured (a VELUX roof window at its silent speed takes about
  65 s), which is what a shutter queued behind another one needs.
- **A cover found moving by a read is followed until it reports stopped.** A read that finds the
  device moving starts the same bounded polling as a command does. That covers a reboot in the
  middle of a move and a move by a remote the hub did not hear. The 4 minutes count from the moment
  the polling starts and later replies do not extend them. A reply that arrives after they ran out
  ends the polling and shows the cover at rest at its last reported position; the next read that
  finds it moving starts polling again.
- **A cover tells the hub what it is doing, and the hub follows it by that.** Every status reply
  carries one of six states: not executing (0), error during the last move (1), waiting for its
  turn (2), waiting for power (3), executing (4) and done (5). The hub treats 2, 3 and 4 as moving
  and 0, 1 and 5 as at rest. A cover that has accepted a command but waits, such as a VELUX shutter
  queued behind another one on a shared KUX 110, therefore shows as opening or closing toward its
  target instead of idle, and the hub keeps polling it until it has run. While it waits for power
  the `Active Issue` sensor shows `NODE_WAITING_FOR_POWER`. A cover that reports 0 or 1 settles at
  the position it reports and `Active Issue` shows `NOT_EXECUTING` or `EXECUTION_ERROR` until its
  next report says it runs or is done. A state byte the hub does not know (6 or 7) is read by its
  stopped bit (bit 0), and a warning goes to the log. A VELUX SML shutter behind a KUX 110 answers
  every command with "waiting for power", even when no other shutter moves, so the answer to a
  command does not show it: `Active Issue` shows the waiting state only after a status read or
  report says it, which a queued shutter does at the first read 3 s later. Following a waiting
  cover is confirmed on that shutter (issue #230).
- **A cover whose remaining time stops falling is polled less often.** A cover that reports how
  long it has left normally falls by about as much as the hub waits between polls. When the time
  has not fallen on three reports in a row while it runs, the cover is stuck, so the hub waits 10 s,
  then 15 s, then 20 s between polls instead of 3 s, and goes back to the short gap as soon as the
  time falls again. A cover that waits for its turn or for power holds its count by design: the hub
  keeps the short gap, so a short move that starts after the wait is seen as it happens, and the
  4-minute follow-up ends a cover that never starts. Backing off a stuck count that is running has
  not been captured on hardware yet.
- **A read that finds a `low_power` cover in an unknown state tries a short start frame first.**
  A read with no recent news of the cover (at boot, a status refresh, a read after overheard
  traffic) leads with one short attempt that listens for 100 ms, then sends the usual three
  wake-up attempts. A moving VELUX shutter hears only the short one, a resting shutter only the
  wake-up one, so the read reaches either. The extra attempt costs about 0.12 s on a cover that
  is at rest. Polls the hub schedules while a move runs stay single tries with the wake-up frame
  and commands are unchanged. Experimental until a bench run has met such a read.

A lambda that respects the position contract, for the cover of the full example below
(`id: patio_awning`):

```yaml
lambda: |-
  const float position = id(patio_awning).position;
  if (position < 0.0f || position > 1.0f) {
    ESP_LOGI("example", "position is unknown");
  } else {
    ESP_LOGI("example", "position %.0f%%", position * 100.0f);
  }
```

## When the hub reads a cover

- **`status_poll_interval` applies while the cover moves.** `status_poll_interval` is movement-scoped, not a continuous background refresh; for that, see [Refreshing the status at rest](cover.md#refreshing-the-status-at-rest). The hub polls only while a command or overheard remote activity suggests the device is still moving, and stops once the device reports a stable state or the bounded polling window expires. Many devices report their remaining travel time in seconds in their status replies, and the next poll comes after **min(remaining time + 1 s, configured interval)**, so the interval is a ceiling: a device can shorten it but never stretch it. Without `status_poll_interval`, the ceiling is 3 s. When a device that counts down reports 0 s left, the next poll comes about 1 s later, so the resting position shows up promptly. The remaining time and the chosen delay are visible at debug log level.
- **A cover that reports its remaining travel time is read once more at the end of its count.** This is confirmed on a Somfy Sunea io awning and a VELUX DSL solar blind and experimental for other devices. The hub plans one read for 1 s after the remaining time runs out and re-aims it with every report that carries a count, a short count or 0 s included. That read repeats a lost request as often as [`exchange_total_budget_ms`](tuning.md#exchange_total_budget_ms) allows, because a motor can drop its reply in the second it switches its load at the end of the travel (issue #178). The polls in between stay single tries.
- **That end read replaces a poll that is due just before it.** A poll due within 1 s before that read is skipped, and the read is given up when the count has not fallen for three reports in a row; the polls then back off to 10 s, 15 s and 20 s.
- **On the Sunea the count falls by one per second** and the awning is at rest within a second of it reaching 0: in `tests/corpus/captures/statuspoll/somfy_awning_statuspoll_close_with_remaining_time_predicted_end_read_sx1262.yaml` the hub reads a close with five progress reads, then one read 4 s after the report that said 3 s left, and that read finds the awning at rest.
- **On a `low_power` cover the end read leads with the wake-up preamble**, because the cover has come to rest by its own count. A poll that goes unanswered before the count has run out does not make the hub switch to the wake-up preamble, which a moving receiver ignores (see [`low_power_wake_belief`](tuning.md#low_power_wake_belief)). The read behind the wake-up preamble is confirmed on a VELUX DSL MK04 (`tests/corpus/captures/statuspoll/velux_dsl_statuspoll_close_with_remaining_time_predicted_end_read_sx1262.yaml`, issue #57); in that move no poll went unanswered, so the second half has not run on hardware yet.
- **A STOP is followed by a read within about 1 s.** After a STOP the settle poll is capped at about 1 s regardless of interval or hint, so the entity gets the resting position quickly even if the device was mid-travel. That poll, and the one confirming a cover that stopped short of its target, repeat a lost request as often as [`exchange_total_budget_ms`](tuning.md#exchange_total_budget_ms) allows, so one lost frame does not leave the position stale. The polls during a move stay single tries.
- **A missed poll during a move is not backed off.** While the cover is moving, the hub does not back off when a poll gets no answer: the next poll comes at the usual cadence, at most 5 s later. Only a third miss in a row is retried after about 5 s, and after longer delays if it keeps failing. A poll of a cover at rest backs off from the first miss. A motor can drop its reply at the moment it stops at the end of its travel, so the final position can show up a poll later than expected (issue #178).
- **Another controller's traffic prompts a read.** The hub reads a device itself after another controller moved or changed it, and at most every 10 minutes after another controller only read it. A status read changes nothing on the device; a write, or a challenge that follows no heard read, does. A gateway that polls its devices in the background therefore costs the device one extra read per 10 minutes at most, and lets the cover pick up a change the hub did not hear, such as a rain closure or a button on the motor, the next time that gateway reads it. Without such traffic the hub reads a cover at rest only when the cover sets `status_refresh_interval`; otherwise a change it heard nothing of stays unseen until the next command (issue #207).
- **A status the device sends by itself is always applied.** Unsolicited `0x71` device status updates are always applied to the entity state and extend settle polling while the device is still moving.

## Covers that only open and close

Garage openers, gate openers and swinging shutters of subtype 58 take open, close and stop, and no
percentage (a stored position is a separate command, see
[Partial and pedestrian position buttons](cover.md#partial-and-pedestrian-position-buttons)): a 50 % position gets the refusal `PARAMETER_UNKNOWN` from the motor, and the
door does not move (issue #163, corpus
`wisniowski_moto1000_exchange_execute_partial_position_refused`). For these kinds the cover:

- shows open, close and stop and no position slider, and sends open and close in the short
  main-parameter frame;
- shows closed only when the device reports fully closed, and open for every other report. A door
  stopped half-way reports an unknown position, so it shows open;
- shows the state it had before a restart until the device reports. ESPHome starts every cover open and
  Home Assistant has no unknown state for a cover, so the hub restores the last open or closed state it
  published and shows that until the first report replaces it. A door that was closed comes back closed
  and does not pass through open; a door moved while the hub was off shows its old state until the report
  arrives. A cover that has never published shows open until then
  ([issue #244](https://github.com/laberning/home_io_control/issues/244));
- is an assumed-state cover, so Home Assistant keeps both the Open and the Close button enabled
  whatever state the cover shows;
- refuses a position between open and closed from a lambda or an action, without sending it, and
  logs why;
- has no Favorite Position button when it is a garage opener, and takes no `silent:` or
  `travel_speed:` key.

Open, close and stop work on a Somfy Elixo 3S io swing gate opener of subtype 58 (issue #244). That
a gate opener of subtype 58 refuses a percentage, and how it takes the favorite position, is
inferred from the garage opener's behaviour and the shared subtype definition. Subtype 58 on a
swinging shutter rests on that inference alone, so it is experimental. On both kinds the Favorite
Position button stays and is sent, and a motor without a favorite position answers
`PARAMETER_UNKNOWN` and does not move.

## Partial and pedestrian position buttons

A garage opener (`io_device_type: garage_opener`, subtype 0 or 58) gets a `Partial Position`
button, and a gate opener (`gate_opener`, subtype 0 or 58) gets a `Pedestrian Position` button. Both are created disabled: enable them under the entity's settings in Home Assistant.

A press sends that named position to the motor, which moves to the position stored in it. A Somfy
MOTO 1000 io garage drive runs its stored partial position from closed and from open, and ignores
the press when the door is stopped mid-travel (issue #163). The Pedestrian Position button works on a Somfy Elixo
Smart io sliding gate opener ([issue #244](https://github.com/laberning/home_io_control/issues/244)). A motor that has no such position
refuses it with `PARAMETER_UNKNOWN` before authenticating, and nothing moves, as for the favorite
position. The hub sends these two on 2W only, never from a one-way controller, and, like the
favorite position, never repeats one that went unanswered.

The hub cannot change these two positions. Set them the way the motor's manual describes, with a
remote or an installer tool.

## Tilt

When `io_device_type` is declared as a tilt-capable type — `interior_venetian_blind`,
`exterior_venetian_blind`, or `louvre_blind` — the cover entity automatically supports tilt,
shown as a tilt slider in Home Assistant.

Tilt-only commands keep the current position unchanged. When one command carries both a position
and a tilt value (ESPHome's `cover.control` action with both fields), they go to the device in a single
atomic command, so the cover reaches the desired position and slat angle without a race between two
sequential exchanges. A one-way cover can send both in one frame too, see
[Position and tilt in one command](oneway-transmit.md#position-and-tilt-in-one-command).

A vertical interior blind (`vertical_interior_blind`) has no slat parameter in the VELUX KLF 200 API
specification, Appendix 2, so it is a plain cover without a tilt slider (experimental).

## Travel speed

A position move can carry a speed profile. The hub sends one only when you choose a speed: without a
choice it sends the short frame a wall control pad sends, which names the main parameter only, and the
motor moves at its own speed. Every device in the corpus answers that short frame without complaint.
The Somfy devices, one VELUX SSL roller shutter and a tilt cover answer the longer frame with the speed
profile by saying one of its parameters is unknown (result code 5), although they still run it, and so
does a VELUX roof window in one installation (issue #242); a VELUX
SML roller shutter behind a KUX 110 takes it without complaint (issue #230). Two other VELUX SSL
shutters follow the speed, and one of them was checked to take it without complaint (issue #336).
`travel_speed:` picks one of three:

| `travel_speed` | What the hub sends | A VELUX roof window, full travel |
|---|---|---|
| `default` | the short frame with no profile, as a control pad | 44.5 s, as from its KLR 200 pad |
| `silent` | the slow profile, the manufacturer app's silent operation | about 65 s |
| `fast` | the fast profile | 26.5 s |

```yaml
cover:
  - platform: home_io_control
    name: "Roof Window"
    io_device_id: "123ABC"
    io_device_type: window_opener
    travel_speed: default
```

What to expect:

- **Without the key the cover moves at the motor's own speed** (`default`) and gets no select. Only
  `silent` and `fast` send the speed profile.
- **A device that does not take a speed says so in the log.** If a cover set to `silent` or `fast`
  answers with result code 5 (`PARAMETER_UNKNOWN`), the hub logs one warning per device and boot that
  it does not take a speed setting; remove `travel_speed:` or set it to `default`. The code says that a
  parameter is unknown, not how fast the cover ran, so on a VELUX cover time a move with `silent`
  before you remove the key. Result code 10 (`PARAMETER_INCOHERENCE_ADJUSTMENT`) says the device ran the command with a value it adjusted, so it
  is logged at DEBUG only; a VELUX skylight blind answers a plain open from its own remote with it. Result
  code 9 (`PARAMETER_LIMITATION_ADJUSTMENT`) and any other non-zero code in the answer to a command log a
  warning the first time a device answers with that code in a boot, and a DEBUG line each time after, so
  a device that answers every move alike does not fill the log. The Active Issue sensor keeps
  reporting only results a device sent as an error.
- **The speeds in the table were measured on one VELUX roof window** (issue #205,
  [ADR 0065](../adr/0065-a-covers-travel-speed-is-a-three-way-choice.md)). On one owner's
  VELUX SSL shutters `silent` about halved the opening speed and `fast` added about a tenth
  ([SSL travel speed](../devices/velux-ssl.md#ssl-travel-speed)). On a Somfy motor `fast`
  is what a Somfy hub sends for a normal move, and the motor answers it with result code 5.
- **It applies to position moves, open and close included, and to the favorite position.** The
  favorite position carries a profile only on `silent`, as a Somfy hub sends it. Stop, ventilation
  and tilt ignore the setting, and force open carries the speed profile only for `silent` and `fast`.
- **The select shows what the hub sends**, not a reading: nothing on the wire reports a device's
  speed. A move from the pad or another controller uses that controller's speed.
- **`silent:` is deprecated.** It still works and logs a warning; replace `silent: true` with
  `travel_speed: silent` and `silent: false` with `travel_speed: fast`.

## Interior venetian blinds and dual roller shutters

(Experimental.) The VELUX KLF 200 API specification, Appendix 2 uses the first functional parameter for
the slat orientation of an interior venetian blind and for the upper curtain of a dual roller shutter,
not for a travel speed. The hub therefore sends position and force-open commands to both kinds in the
short form that carries the main parameter only, and refuses `silent:` and `travel_speed:` for them at config time. The
interior venetian blind keeps its tilt slider. No two-way device of either kind has confirmed this yet.

## Refreshing the status at rest

The hub learns a cover's state from its own commands and their follow-up polls, from status
updates the device sends by itself, and from another controller's exchanges it overhears, after
which it reads the device. A change it hears nothing of stays unseen until the next command: a
whole exchange between the device and another controller can fall into a moment the hub is
transmitting or listening on another channel. A window that a rain sensor closes tells nobody
either, unless [`rain_sensor_poll_interval`](cover.md#polling-for-rain) is set: the hub reads the
window as soon as that poll sees the rain sensor or the window's limit change.
`status_refresh_interval` remains for the changes the hub reads nothing of. With it set, the hub
reads the cover's status whenever the cover has reported none for that long.

```yaml
cover:
  - platform: home_io_control
    name: "Roof Window"
    io_device_id: "123ABC"
    io_device_type: window_opener
    status_refresh_interval: 5min
```

What to expect:

- **Every status the device reports restarts the wait.** A follow-up poll after a command, a read
  after another controller's command, a status update the device sends by itself: each moves the
  next refresh a whole interval out. A cover that is moved every few minutes is never read on top
  of that.
- **After a boot, the cover's first status read starts the wait.** If that read gets no answer, the
  first refresh follows 15 to 45 seconds after boot.
- **A change shows up within the interval**, give or take the 10 % below. Set
  `logger: level: DEBUG` to see each refresh in the log.
- **The interval varies by up to 10 %** from refresh to refresh, so covers that reported together,
  after a group command or at boot, do not stay in step.
- **A refresh is a background read.** It waits for commands and 1W activity, and pairing drops it.
  A read that gets no answer is sent again as often as `exchange_total_budget_ms` allows (up to nine
  times in all to a mains-powered cover, three times to a `low_power` one), counts in the cover's
  Exchange Failures like any other unanswered request, and is tried again one interval later.
- **`status_poll_interval` sets the cadence while the cover moves**; the two keys work
  independently.

A refresh is one status read and its reply, which costs about as much transmit time as a rain
sensor poll at the same interval: see [Choosing an interval](cover.md#choosing-an-interval). For
a mains-powered cover, 5 minutes is a good start: a change made elsewhere shows up within minutes,
and six such covers on one hub use about a quarter of the hourly allowance. Add up all covers on
the hub before going shorter, since commands and their polls share the same allowance. A
`low_power` device is woken with the long preamble on every read, which draws on its battery:
refresh it every hour or more, or not at all.

## Polling for rain

A window with a wired rain sensor limits its own opening while it rains, and it only reports that
limit when a controller asks. With `rain_sensor_poll_interval` set, the hub asks on that interval:
it reads the window's minimum opening limit, and `<Cover Name> Rain sensor` is on while that limit
is 89 % or more.

```yaml
cover:
  - platform: home_io_control
    name: "Roof Window"
    io_device_id: "123ABC"
    io_device_type: window_opener
    rain_sensor_poll_interval: 15min
```

What to expect from the sensor:

- **No state until the first answer.** "Off" always means the window said so. The sensor goes back
  to no state after three polls in a row get no answer, so a window that is out of range does not
  keep showing an old reading. A poll that gets no answer is asked once more a minute later, and
  counts as unanswered only if that retry gets no answer either. A reply that carries a non-zero result code gives no
  state either. A window that answers the request with "command unknown" is not asked again until
  the hub restarts, and the log says so once. Set `logger: level: DEBUG` to see what each poll received: the log shows the
  decoded limitation reply, or the raw frame when it does not fit.
- **Only a VELUX window is confirmed.** A Somfy Sunea awning answers the request and reads "off" (dry), which is
  the measured case. No capture shows a Somfy device under a rain or wind lock, so whether it shows "on" when it
  is locked is unconfirmed; treat the sensor as experimental on any device other than a VELUX window.
- **It shows the window's opening limit, and keeps rain shown during an override.** A limit of 89 % or more is rain.
  A wet window answers 100 % on a VELUX INTEGRA CVP 060090
  ([issue #272](https://github.com/laberning/home_io_control/issues/272)) and 93 % on another INTEGRA window
  ([issue #98](https://github.com/laberning/home_io_control/issues/98)). When the user opens the window in rain with
  its remote, the limit drops to 50 % for about 15 minutes. A limit above 0 % and below 89 % makes the hub ask the
  window one more question in the same poll, who set the limit. If it was the user (the remote's override), the sensor
  keeps the state it had before and does not turn off; right after a restart, with no state yet, it reads off. If it
  was the rain sensor, the sensor turns on. A window that does not answer the second question is judged by the limit
  alone, and a window with no limit or a limit of 89 % or more is asked nothing extra.
- **After [`open_in_rain_device`](actions.md#open_in_rain_device) with an override the sensor stays on.** The window
  reads like dry weather during an override that the hub started, so the hub remembers it: when the override was
  accepted while the sensor showed rain, the sensor stays on until the window reports closed and stopped or until the
  override time of 15 minutes (plus 30 seconds) has passed, whichever comes first; then the next poll decides. In dry
  weather the action does not turn the sensor on, and a normal open that the window takes leaves the sensor as it was.
  The memory is not kept over a restart.
- **The override rule is confirmed on one window.** On a VELUX CVP 060090 the sensor stayed on in rain through the
  remote's override and the hub's own ([issue #272](https://github.com/laberning/home_io_control/issues/272)).
- **A reading is as fresh as the interval.** A shower that starts right after a poll shows up at the
  next one.
- **A change of the sensor or of the limit makes the hub read the window.** When a poll turns the
  sensor on or off, or finds that the limit changed, the hub reads the window's status once right
  after the poll, so Home Assistant shows the position the window moved to without waiting for the
  next command. That covers the end of an override in rain, when the window closes by itself while
  the sensor stays on. A remote's override that starts and ends between two polls goes unseen; an
  interval of 10 minutes or less avoids that. A window that is still moving is followed until it
  stops. The first answer after a restart and a sensor that goes back to no state read nothing. The hub
  does the same for a linked remote's press: it hears a hint and reads the device (see
  [Linked remotes and sender events](remotes.md)).
- **It does not replace Active Issue.** Rain sensor reports the window's opening limit right now;
  Active Issue reports that the last move was ordered by the rain sensor or that a command was
  clamped — see [Diagnostic entities](../diagnostic-entities.md#active-issue).
- **A moving window is not asked.** The poll waits 30 seconds and tries again.
- **The interval varies by up to 10 %** from poll to poll, so several windows with the same
  interval do not transmit at the same moment.

### Choosing an interval

Use 15 minutes unless you have a reason not to. The request goes out on 868.95 MHz, which allows
3.6 seconds of transmission per hour (0.1 % duty cycle, EN 300 220), and the hub shares that
allowance between every command, poll and retry. The table shows what one poll costs in transmit
time per hour, for a request that is answered on the first try. A poll that gets no answer is tried
twice, so a window that is out of range uses up to double.

| Interval | Always-alive device | `low_power` device |
|---|---|---|
| 1 minute | 0.7 to 0.9 s | 13 s |
| 5 minutes | 0.13 to 0.17 s | 2.6 s |
| 15 minutes | 0.04 to 0.06 s | 0.9 s |
| 60 minutes | 0.01 s | 0.2 s |

The two figures for an always-alive device are the 32-byte start preamble of the SX1276 and the
48-byte one of the SX1262 and LR1121. Figures are approximate: they count one 12-byte request.

A `low_power` device is woken with the long preamble on every poll, which costs far more transmit
time and draws on the device's battery each time. Poll it every hour or more. At one minute it
would by itself use more than three times the whole hourly allowance.

## Battery level

Battery and solar motors include a coarse battery level in their status replies: full, normal or
low. With `battery: true`, the hub publishes it as two entities:

- **`<Cover Name> Battery Low`**: a binary sensor with device class `battery`, on while the level
  is low. This is the entity Home Assistant treats as a low-battery warning, so low-battery
  notification blueprints and battery dashboards pick it up without extra setup. Use it in
  automations. Home Assistant shows its off state as "Normal", which means "not low", not the level
  `normal`.
- **`<Cover Name> Battery`**: a text sensor showing `full`, `normal` or `low`. It is disabled by
  default; enable it from the device page if you want to see all three levels.

```yaml
cover:
  - platform: home_io_control
    name: "Terrace Awning"
    io_device_id: "123ABC"
    io_device_type: vertical_exterior_awning
    low_power: true
    battery: true
```

What to expect:

- **It is a level, not a percentage.** There is no `%` value to put a threshold on. Act on
  `Battery Low` turning on instead.
- **It updates when the hub hears a status from the motor.** That happens at boot, a few seconds
  after every move, and whenever the motor reports a move on its own. Nothing is polled in the
  background, so a motor that stays still keeps the level it last reported.
- **Every status line in the log names the level**, for example
  `Device 123ABC: position=0% target=0% stopped battery=full`.
- **A mains-powered device reports no level.** Both entities then stay without a state, its status
  lines end in `battery=not_reported`, and the log explains this once with `reports no battery
  state`.
- **Only `full` has been seen on real hardware so far.** Solar Somfy motors report `full` in every
  capture we hold, in daylight, and so does a VELUX DSL solar blind. If yours ever shows `normal` or `low`, please report it on the
  [issue tracker](https://github.com/laberning/home_io_control/issues) along with the time and the
  weather; the reports so far are in [issue #156](https://github.com/laberning/home_io_control/issues/156).

For a percentage, see [Sun level and battery level](cover.md#sun-level-and-battery-level).

## Sun level and battery level

A solar motor with a built-in sun sensor can tell the hub how much sun its panel gets and how full
its battery is, but only when asked. With these keys set, the hub asks on each interval and
publishes the answer:

- **`<Cover Name> Sun level`**: the sun sensor's value in lux, with device class `illuminance`.
  The motor sends a plain number, and the hub multiplies it by 100. That factor is an estimate from
  the data in [issue #156](https://github.com/laberning/home_io_control/issues/156): an RS100 Solar
  io on a west-facing wall read 0 at night, 5 to 25 in shade and at dusk, and 600 to 750 in direct
  sun on its panel (60 000 to 75 000 lx, in the 50 000 to 100 000 lx usually given for direct
  sunlight). On dull November days its daily maximum was 35 to 61 (3 500 to 6 100 lx, in line
  with overcast daylight). A Hue outdoor sensor a few metres away, about a metre higher, read about
  10 times the sun value, which would put direct sun at only 6 000 to 7 500 lx, far below common
  daylight figures. Until a lux meter reading next to the panel settles the scale, treat the value
  as an estimate: use it for thresholds ("close above 50 000 lx"), not for measurement. If you have
  a lux meter, please compare and report in the issue. Changing the unit makes Home Assistant start
  a new statistics series for this sensor once; the history recorded before that stays under the
  old series, in the old unit.
- **`<Cover Name> Battery level`**: the battery level in percent, with device class `battery`.

```yaml
cover:
  - platform: home_io_control
    name: "Terrace Screen"
    io_device_id: "123ABC"
    io_device_type: roller_shutter
    low_power: true
    battery: true
    sun_level_poll_interval: 30min
    battery_level_poll_interval: 6h
```

Both keys work on any cover, with or without a model. A
[Somfy RS100 Solar io](../devices/somfy-rs100.md) is the model `rs100_solar`, and only
its suggested block from Discover & Pair or Scan Paired Devices offers these two keys.

What to expect:

- **Both are experimental.** They are confirmed on one Somfy RS100 Solar io
  ([issue #156](https://github.com/laberning/home_io_control/issues/156)). Only 100 % has been seen
  so far. A device that refuses the request, or answers in another shape, keeps the sensor without
  a state, and the log names its answer once. A solar panel does not mean that the motor reports the
  sun: a VELUX DSL solar blackout blind
  ([issue #57](https://github.com/laberning/home_io_control/issues/57)) answers the sun level request
  with "command unknown", and a VELUX roof window
  ([issue #242](https://github.com/laberning/home_io_control/issues/242)) answers both requests that
  way. A motor that answers a poll with "command unknown" is not asked for that reading again until
  the hub restarts, so it is not woken for it, and the log says which key to remove. Its other
  readings keep their schedule. Remove the poll interval of a reading your motor refuses, so that
  the sensor is not created. If you try them on another motor, please report the result.
- **Each poll writes a subscription into the motor.** The hub asks by subscribing the motor to the
  value, and the motor answers with the value at once. The RS100 accepts a repeated subscription,
  but no way to remove one is known.
- **No state until the first answer**, and again after three polls in a row get no answer. The
  RS100 missed about one poll in four in the reporter's log, so a poll that gets no answer is asked
  once more a minute later; only a missed retry counts toward the three. A moving motor is not
  asked; the poll waits 30 seconds and tries again. The interval varies by up
  to 10 %, as for the rain poll.
- **`battery: true` stays the low-battery signal.** It reads the coarse level from status replies
  at no radio cost; the percentage costs a poll. Use both if you want a number on the dashboard
  and a low-battery warning in automations.

### Choosing intervals

Use 30 minutes for the sun level and 6 hours for the battery level. The battery level moves over
days, so polling it more often only spends transmit time.

Each poll is a request the motor answers after a security check, on 868.95 MHz, which allows 3.6
seconds of transmission per hour (0.1 % duty cycle, EN 300 220) for everything the hub sends. A
solar motor is a `low_power` device: every poll carries the long wake-up preamble, and the motor
often misses the first try, so a poll costs about 0.22 to 0.45 s. The table shows the cost per
hour of one cover's poll. The retry a minute after a missed poll adds about a quarter on top for a
motor that misses as often as the RS100.

| Interval | `low_power` device | Always-alive device |
|---|---|---|
| 1 minute | 13 to 27 s | 0.9 to 1.1 s |
| 5 minutes | 2.7 to 5.3 s | 0.18 to 0.22 s |
| 15 minutes | 0.9 to 1.8 s | 0.06 to 0.07 s |
| 30 minutes | 0.45 to 0.9 s | 0.03 to 0.04 s |
| 60 minutes | 0.22 to 0.45 s | 0.02 s |
| 6 hours | 0.04 to 0.07 s | under 0.01 s |

Figures are approximate: they count one 12-byte request, the hub's answer to the security check,
and for a `low_power` device one unanswered first try at most. On a `low_power` motor, do not poll
the sun level more often than every 15 minutes: at one minute a single cover would use several
times the whole hourly allowance, and it wakes the motor each time.

## Automation lock

A motor can be locked against automations. A Somfy motor wired to a Smoove Uno io A/M switch is while the switch is on
M: it refuses a command at automation priority (ACEI level 7) with `PRIORITY_LOCKED` (`FE 38`) and takes one at
level 2. The cover entity's own moves go out at level 3, and one sent from the dashboard was taken on M. A motor behind
a wireless Smoove 1 A/M io refuses level 7 on M the same way. Both are reported in pull request #268, whose log of the
dashboard move does not show the priority byte. The status in the wired motor's reply to a command it takes is the same
on A and on M, so the hub learns the lock from the motor's answer to a level-7 command or to a question about it.

```yaml
cover:
  - platform: home_io_control
    name: "Office Blind"
    io_device_id: "7A38D1"
    automation_lock: true
```

- **Automations should move the cover with [`set_position_automatic`](actions.md#set_position_automatic)**, not
  `cover.set_cover_position`: a locked motor then refuses them itself. A move from the dashboard keeps level 3.
- **The hub asks the motor.** With `automation_lock: true` the hub sends the motor a small read at level 7, the level
  `set_position_automatic` moves at; it moves nothing and changes nothing on the motor
  ([ADR 0156](../adr/0156-the-hub-asks-a-covers-motor-whether-automations-are-locked.md)). A motor that holds a lock
  at that level answers it, and one with no lock says so. The hub asks once after boot, 15 to 45 seconds after start,
  so the sensor is right a short time after a restart. While the sensor is on it asks once an hour, with up to six
  minutes of jitter either way, so the sensor turns off by itself when the lock ends; an unlocked cover is not asked
  again. Experimental until a reporter's hardware confirms it: two Somfy motors locked by their A/M switch answered
  it with a lock (pull request #268), and a Somfy Sunea awning followed a lock set for a test through boot read and
  hourly read (`somfy_awning_probe_priority_level_locked_sx1262`). The hub's own read has not met a lock set by an
  A/M switch or by a wind or rain sensor. Please report what a locked cover of yours does.
- **The `<Cover Name> Automation Locked` sensor** turns on when the motor answers the read with a lock, or refuses a
  `set_position_automatic` move with `PRIORITY_LOCKED`, and off when the motor answers the read with no lock or takes
  a move with a reply. A move the motor challenged but never answered leaves the sensor as it was: the motor may never
  have received the hub's answer to its challenge, and then it neither moved nor refused. A read the motor does not
  answer is asked once more after a minute and leaves the sensor as it was; while the sensor has no state, an
  unanswered boot read is asked again an hour later. An answer that says nothing about the lock leaves the sensor as
  it was, and the cover is then asked again only while the sensor is on. The sensor has no state until the first answer or flip.
- **Use this sensor in automations, not Active Issue.** Active Issue shows `PRIORITY_LOCKED` only until the cover
  next answers a status read or takes a command, about 5 s in the logs of pull request #268. The Automation Locked
  sensor keeps its state.
- **The refusal does not say what holds the lock.** A wind or rain sensor, or another controller that locks the device
  at a higher priority, can draw the same answer, so the sensor can turn on for a cover without any A/M switch.
  It turns off with the next read that finds no lock or the next `set_position_automatic` move the motor takes.
- **A wireless switch is followed by ear.** For a Smoove 1 A/M io listed in the cover's `linked_remotes`, each heard
  flip moves the sensor at once (see [Auto/manual switches](remotes.md#automanual-switches)). The next
  `set_position_automatic` answer corrects a flip the hub did not hear.
- **A wired Smoove Uno io puts no frame on the air**, so for its cover the read and the answers to
  `set_position_automatic` move the sensor.
- **A lock's end is seen up to an hour late**, because the hub asks once an hour. A lock that starts while the sensor
  is off is seen at the next `set_position_automatic` move, the next heard flip or the next boot, whichever comes
  first.
- **What the hourly read costs.** Each read is one short exchange. A cover that sleeps between its own transmissions
  (a battery or solar motor) is woken for it, which uses a few tenths of a second of the 3.6 seconds of transmit time
  per hour the band allows, for each hour the sensor is on. A cover that is not locked costs one read per boot.
- **A motor that does not know the read** (it answers command unknown or priority service not supported) is left
  alone until the next boot, with one warning in the log; the sensor then follows refused moves and heard flips only.
  The same happens to a cover that has never answered the hub after three reads.
- **If the read says free and the next `set_position_automatic` move is refused for its priority,** the hub logs
  that once and stops asking that cover until the next boot; refusals and flips then move the sensor as before. A
  motor that answers the read with a lock while it takes moves cannot be told apart from a locked one.
- **To check one cover by hand**, the [`execute_priority` probe](../diagnostic-probes.md) sends a STOP at level 7;
  a locked motor answers `FE 38`.

Evidence: `tests/corpus/captures/exchange/somfy_smoove_am_exchange_priority_lock_sx1262.yaml`, the hub's STOP to a
motor behind a Smoove Uno io: on A level 7 taken; on M level 7 refused with `FE 38`, level 2 taken. A level-7 tilt
command refused the same way, with no A/M switch mentioned, is in
`tests/corpus/captures/exchange/tilt_cover_exchange_priority_locked_error.yaml`. The moves with
`set_position_automatic`, taken on A and refused on M behind the wired switch and refused on M behind the wireless one,
are a hardware report on a Heltec V3 / SX1262 (pull request #268).

## Following a one-way identity

A cover can also be driven by one of the hub's [one-way controllers](oneway-transmit.md) when its
motor is enrolled on that identity. List the cover's `io_device_id` under the identity's `drives:`
and the cover shows the state of each command the hub sends as that identity at once, then reads
the motor, exactly as after a press of a linked remote. The
[one-way page](oneway-transmit.md#following-a-device-the-identity-drives) has the rules and an
example with the identity's STOP button
([ADR 0116](../adr/0116-a-one-way-identity-names-the-devices-it-drives.md)).

## Full example

```yaml
cover:
  - platform: home_io_control
    id: patio_awning
    name: "Patio Awning"
    io_device_id: "FEEB1E"
    io_device_type: "vertical_exterior_awning"
    invert_position: true
    status_poll_interval: 2s
    linked_remotes:
      - "ABCDEF"
      - "class:vertical_exterior_awning"
    optimistic_state: true
```

## See also

- [Diagnostic entities](../diagnostic-entities.md): what Active Issue, Link Health and Last
  Command report
- [Linked remotes and sender events](remotes.md): wiring a physical remote to this cover
- [ESPHome Cover Component](https://esphome.io/components/cover/)
