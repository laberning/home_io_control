# VELUX SSL solar roller shutter
<!-- doxygen-label: dev_velux_ssl -->

A solar roller shutter for VELUX roof windows, delivered with a KLI wall switch. The hub pairs it
two-way without a VELUX hub, after a press on that wall switch: open, close, position and status
work, and a `stop` reaches it mid-travel, in some homes not on every attempt. It also joins through the key of a KLR 200 or a KLR 100.

## What works

| Capability | Status |
|---|---|
| Discover & Pair after Gear on its KLI 313, with no motor reset | 📣 Reported with the two `tuning:` lines below: five shutters of two owners, each on a XIAO ESP32-S3 with a Wio-SX1262, issue #336 |
| Discover & Pair right after a motor-side reset | ✅ Confirmed; repeat it if the first attempt finds nothing |
| Open, close, set position, status | ✅ Confirmed from rest; a command can take up to three tries to reach a sleeping motor |
| `stop` mid-travel | ⚠️ Partial: reaches the shutter, in some homes not on every attempt; 6 of 6 across two shutters in issue #336 |
| `travel_speed:` | 📣 Reported on two shutters, with [measured speeds](#ssl-travel-speed), issue #336 |
| Through the key of a KLR 200, with no motor reset | 📣 Reported: two shutters on a Heltec V4.3, issue #240 |
| Through the key of a KLR 100 | 📣 Reported: shutters on a LilyGO T3 V1.6.1, no difference seen from using a KLF 200, issue #57 |

## What you need

- For the Gear route: the shutter's own KLI 313 wall switch.
- For the motor reset, when the Gear route does not work: access to the motor's button, under the
  top-casing cover, and a paperclip for the wall switch.
- For the route through a control pad: the key of the KLR 200 or KLR 100, from [Key extraction](../key-extraction.md).

## Pairing an SSL shutter

The shutter ships registered to its KLI wall switch. A press of **Gear** on a KLI 313 opens it for the
hub, and nothing is reset: the wall switch keeps working. Pair one shutter at a time.

1. **Stop the shutter at mid-height**, so that you can see it move.
2. **Press Gear on its KLI 313 for about 1 second.** The shutter starts to jog. Never press Pair
   on the KLI after Gear: Gear followed by Pair deletes every product from that wall switch.
3. **Wait about 15 seconds, then press Discover & Pair while the shutter still jogs.** Repeat it if
   nothing answers. One shutter stayed silent 2 seconds after Gear and answered after about 16; two
   others answered after about 12.
4. **Add the printed block** with `low_power: true` and reflash. List the wall switch under
   [`linked_remotes:`](../configuration/remotes.md) so that its presses show in Home Assistant.

If the shutter still does not answer, set these two lines and start again with Gear:

```yaml
home_io_control:
  tuning:
    pairing_discovery_destination: "0x00003F"
    pairing_discovery_ack_capable: true
```

The five shutters of issue #336 paired with them, and so did the shutter of issue #114 after its
motor reset. The one attempt without them in issue #336 found nothing, but the press may only have
come too early, so it is not known whether an SSL needs them. They matter only while pairing.

### After a motor reset

Use this route when the shutter does not answer after Gear, or when its remote has no Gear button.
The reset clears the motor's registrations and opens a registration window (10 minutes on the motor
with a P button).

1. **Reset the motor.** The gesture depends on the motor:
   - **Motor with an I/O switch and a P button** (under the top-casing cover): set the switch to **0**
     for 10 seconds, back to **I**, then hold **P** for about 10 seconds until the shutter moves.
     Repeat the gesture if the window lapses.
   - **Switchless motor with a single button** ("4V" type): hold the button for about 7 seconds until
     the motor buzzes three times, wait a few seconds, then press it once briefly. The shutter moves
     to confirm.
2. **Wait until the shutter has stopped moving, then press Discover & Pair.** Repeat it if the
   first attempt finds nothing. The motor does not answer the optional settings frame at the end of
   pairing; the log says so, and the pairing is complete anyway.
3. **Add the printed block** with `low_power: true` and reflash.
4. **Register the wall switch again.** The reset removed it. Short-press the motor's button (P on
   the I/O-switch motor; the switchless motor then moves three times, so wait until it stops). Then
   press the remote's recessed registration button with a paperclip, and close the shutter fully with
   the remote's down button. The remote and the hub then both work. Use a short press here: the long
   hold from step 1 resets the motor again and removes the hub as well.

If nothing answers, the two `tuning:` lines above apply here too: the confirmed setup used them.

### Through a KLR 200 key instead of a motor reset

When a KLR 200 already runs other products in the house, add the shutter to the KLR 200 and reach
it with the KLR 200's key. Nothing is reset, the shutter keeps its own wall switch, and Discover &
Pair is not needed. One owner set up two shutters this way, each on its original KLI 110.

1. Extract the key from the KLR 200 as described in [Key extraction](../key-extraction.md).
2. Open the shutter for registration from its own remote. The KLI 110 is the older remote with a
   recessed RESET button and no Gear or Pair buttons. Hold RESET with a paperclip for about 10
   seconds, until the shutter moves up and down briefly; VELUX's KLI 110 instructions give a
   10-minute registration window. A short press of up to 1 second is the gesture for a *new* control
   registering itself, not this one.
3. On the KLR 200, add the product (on a German-language pad: **Neues Produkt** >
   **Neue Produkte hinzufügen**). The shutter then runs from the KLR 200 too.
4. Press **Scan Paired Devices**. The shutter answers as a low-power `roller_shutter`, subtype 0,
   and its snippet carries `low_power: true`.

The KLI 110 keeps working afterwards.

## Configuration

```yaml
cover:
  - platform: home_io_control
    name: "Roller Shutter"
    io_device_id: "BE2142"          # from the pairing log
    io_device_type: "roller_shutter"
    io_subtype: 0
    low_power: true
```

### SSL travel speed

Set `travel_speed: silent` for a slower and quieter move
([Travel speed](../configuration/cover.md#travel-speed)). One owner measured an opening move from the
reported positions (issue #336):

| `travel_speed` | Speed | Full travel, extrapolated |
|---|---|---|
| `silent` | 0.88 % per second | about 113 s |
| `default` | 1.88 % per second | about 53 s |
| `fast` | 2.04 to 2.13 % per second | 47 to 49 s |

While closing, `fast` made no real difference. In a second run with `silent`, one of that
owner's two shutters (type label SSL PK10 0000SA) took the setting without a warning in the log and
opened at 0.87 % per second. Another SSL answered the command that carries a speed
with result code 5 (parameter unknown), and its speed was not measured (issue #114). If the hub logs
that your shutter does not take a speed setting, time a move with `silent` before you remove the key.

## Limits

- **Press stop again if the shutter keeps moving.** A `stop` sent while the shutter moves reaches
  it, and so do the status polls that follow, so the shutter halts and its real position arrives
  about a second later. In some homes it does not land on every attempt; the wall switch is the
  other way.
- **A scan can miss a paired shutter.** One owner's scan right after pairing found neither of two, although
  both work from Home Assistant (issue #336); scans have found SSL shutters elsewhere (issue #240).
  Paste the block from the pairing log, and the scan is not needed.
- **Leave `low_power_wake_belief` on.** A moving shutter answers only the short start preamble, so
  the hub leads with it while it believes the motor is awake
  ([`low_power_wake_belief`](../configuration/tuning.md#low_power_wake_belief)). With it off, no
  `stop` lands mid-travel. The boot log states it (`Low-power wake belief: on`).
- **At rest the shutter does not answer every try.** It answered about half the tries with a
  wake-up of about 213 ms, about three in four at 427 ms, and all of eight at about 600 ms
  (issues #114, #151). The hub makes three attempts with its default of 510 ms
  ([ADR 0118](../adr/0118-the-wake-up-preamble-defaults-to-510-ms.md)). If commands to a resting
  shutter still often need a second press, try `600` or longer in
  [`low_power_wake_ms`](../configuration/tuning.md#low_power_wake_ms).
- **A reset by interrupting power resets every product on that supply**, including their pairings
  with the hub.

## If it does not work

- **A paired shutter stops answering its wall switch and the hub alike.** Check its battery and
  solar panel before you reset or pair anything again. A shutter whose battery runs low goes into
  a safe mode after a few moves, which looks like a lost pairing. One owner's shutter worked again
  after a new battery and a new solar panel; a new battery alone, fitted months earlier, had not
  lasted ([issue #301](https://github.com/laberning/home_io_control/issues/301)).
- **The hub is gone after you registered the wall switch again.** A long hold of the motor's button
  resets the motor and removes the hub as well. Use a short press for that step of
  [After a motor reset](#after-a-motor-reset).

## Evidence

- Issues #112 and #114: pairing and control. Issue #151: the wake-up measurements. Issue #240: two
  shutters behind a KLR 200 key. Issue #57: shutters behind a KLR 100 key. Issue #301: the low-battery safe mode.
  Issue #336: five shutters of two owners paired after Gear on their KLI 313, and the travel speeds.
- 6 corpus captures: a TaHoma pairing the shutter; this hub pairing it, with the long preamble
  ignored and the short one answered; a set-position answer; a stop and status polls that go
  unanswered while it moves.

## See also

- [VELUX INTEGRA and the KLR/KLF/KUX family](velux-integra.md): the other VELUX products
- [Commands are ignored mid-motion](../troubleshooting.md#commands-are-ignored-mid-motion)
- [Covers](../configuration/cover.md)
