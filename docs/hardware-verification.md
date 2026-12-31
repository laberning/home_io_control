# Hardware verification
<!-- doxygen-label: hardware_verification -->

A change to a radio driver, the exchange engine, a tuning default or the Bridle driver can pass every
host test and still fail on a board: the chip, its clock, its front end and the wiring decide. This page
is the checklist for a bench round. It tells you which checks a kind of change calls for, what to do for
each, and what the log or Home Assistant must show. It needs the boards and a device that is already
paired, and nothing else: no script, no special build.

Run the host tests first ([Development setup](development-setup.md)). A bench round does not replace
them, and what a host test can check is not checked here.

## When to run it

Pick the row that fits your change, run the checks it names on every board whose code path the change
touches, and say in the pull request which ones you ran ([Recording a run](#recording-a-run)).

| Your change | Run |
|---|---|
| A radio driver's `init()`, reset or clock start | [Check 1](#check-1-the-radio-boots) and the chip's own section |
| A radio driver's transmit path, preamble conversion or receive filter | Checks 1, 2, 3 and 5, and the chip's own section |
| The idle receiver, channel hopping or what the receiver does after a frame | Checks 3, 4 and 5 |
| The exchange engine, listen-before-talk, an attempt plan or a tuning default | Checks 2, 3 and 5 on at least one SX1276 board and one SX1262 or LR1121 board |
| Pairing, discovery or the key transfer | Checks 5 and 6 |
| The `fem:` profiles or a board package with a front-end module | Checks 1 to 4 and the [SX1262 front-end checks](#sx1262-front-end-checks) |
| The LR1121 updater | The [LR1121 firmware checks](#lr1121-firmware-checks) |
| The Bridle driver, its codec or the co-processor update | The [co-processor checks](#co-processor-checks) and checks 2 to 5 through the co-processor |
| A new board package | Checks 1 to 5 and the chip's own section |

## Before you start

- Use a board from [Supported boards](supported-boards.md) with the log at `DEBUG` (`logger: level: DEBUG`), and read the
  log from the boot on. The config dump the hub prints when you connect repeats most boot facts, so a
  late connection still shows them.
- Pick one always-awake, mains-powered device that is paired to the hub and in reach, a light or a switch
  where you have one: a probe or a command to a light is the lowest-risk test, and a motor wears.
- Enable the device's RSSI, Last Contact, Exchange Failures and Unconfirmed Exchanges companion sensors
  ([Link Health](diagnostic-entities.md#link-health)). They are off by default.
- Let one hub talk to the device at a time. A second controller changes the answer times you measure.
- Keep the same device, position and antenna for the before and after of one change. A different spot
  moves RSSI by several dB and says nothing about the code.

## Checks every radio shares

These checks apply to every chip and to the co-processor. A chip section names a number here and adds only what
differs on that chip. The repeat counts below (ten commands, ten presses, three roll-calls) are a
suggestion, not a protocol figure: they are enough to compare a run before and after your change, and
more repeats give a firmer comparison. Use the same count for both runs.

### Check 1: the radio boots

*Do:* Reset the board and read the boot.

*See:* One line `<chip> initialized` from the driver (`SX1276 initialized`, `SX1262 initialized`,
`LR1121 initialized`), no `Radio setup failed:` and no `marked FAILED` line in the log or the config
dump, and no `device errors after init` warning. A co-processor prints `using radio N of <board>, firmware
<version>` instead ([co-processor checks](#co-processor-checks)). A failure names its cause; the table in
[The radio does not start](troubleshooting.md#the-radio-does-not-start) lists each reason and what to check.

*Run it after:* any change to a driver's `init()`, to the reset or BUSY handling, to the board packages,
and on every new board.

### Check 2: a command and its read-back

*Do:* Operate the device from Home Assistant ten times, alternating the two directions (on and off, open
and close). Note the Exchange Failures reading before and after.

*See:* The entity answers at once (the optimistic state), the device acts, and a second or two later the
entity settles on what the device reports ([Getting started](getting-started.md#5-check-it-works)).
In the log a command the device challenges shows `Auth challenge try=1 ...`, and a reply without a
challenge (the status read after it) shows `Try 1 answered: cmd=...`; a higher try number means earlier
tries failed. A `Try N ended: no first response` or `Try N ended: no matching final response` line
names a try that failed, and the first-try rate is the number to compare. Exchange Failures does not rise, and no `TX timeout after` line appears. A rising Unconfirmed
Exchanges count with a working device means the closing reply is lost on the way
([Link Health](diagnostic-entities.md#link-health)); some devices never send one, so compare with a
run before your change.

*Run it after:* any change to a driver's transmit or receive path, to the exchange engine, to
listen-before-talk ([ADR 0045](adr/0045-listen-before-talk-is-part-of-sending.md),
[ADR 0149](adr/0149-an-attempt-costs-the-channel-check-and-the-setup-of-the-radio-in-use.md)) or to a
tuning default.

### Check 3: a status read

*Do:* Reboot the hub and leave the device alone. A few seconds after boot the hub reads the status of
the devices in the YAML whose kind reports one, and a cover
with `status_refresh_interval` is read at rest on a schedule
([Refreshing the status at rest](configuration/cover.md#refreshing-the-status-at-rest)).

*See:* The entity shows the device's real state without a command, RSSI publishes a plausible negative
dBm value (never a placeholder 0), and Last Contact resets to about 0 and counts up again. The RSSI
is the level of the frame while it was on air
([ADR 0112](adr/0112-a-frames-rssi-is-its-own-or-unknown.md)): move a device, or the antenna, a little and
the value follows, and it does not sit at the noise floor after a clean reply.

*Run it after:* any change to the receive path, to RSSI handling and to the config of a board.

### Check 4: a remote press heard while idle

*Do:* With a linked remote ([Linked remotes](configuration/remotes.md)) or a sender in
`exposed_senders`, leave the hub idle for a minute and press a button on the remote once. Do not
command anything from Home Assistant meanwhile.

*See:* A decoded `rx 1W remote XXXXXX` line, with `(linked → ...)` when the remote is linked
([What the decoded log tells you](configuration/remotes.md#what-the-decoded-log-tells-you)). The
linked entity follows the press after the hub's polls, and with an exposed sender the Home Assistant
event arrives ([Verifying the event fires](configuration/remotes.md#verifying-the-event-fires)). Press
ten times at a few seconds' spacing: each press is one event. A press that leaves no `rx` line was missed; one that falls
inside the hub's own transmission is expected to be ([When a press is missed](configuration/remotes.md#when-a-press-is-missed)),
so wait until the hub is idle.

*Run it after:* any change to the idle receiver, channel hopping, the preamble hold
([ADR 0070](adr/0070-a-preamble-on-air-keeps-the-soft-phy-receiver-running.md),
[ADR 0086](adr/0086-the-idle-receiver-keeps-the-loop-running-so-its-channel-scan-follows-the-protocol-dwell.md))
or the sync detection of a driver.

### Check 5: a roll-call

*Do:* Run the `scan_paired_devices` action ([Scan Paired Devices](scan-paired-devices.md)) with the
device awake, three times in a row.

*See:* A `Roll-call: N devices detected (K known, U unknown)` summary that lists the device, with its
`rssi=` and, where the device states it, its `turnaround=`, on every run. The broadcast and the receiver that hops across the channels both have to
work for it, and it changes nothing on the device. The scan takes about 13 seconds and blocks the hub
meanwhile.

*Run it after:* any change that touches the hop slice, the receive filter, the preamble or the
transmit path of a broadcast, and after every new board.

### Check 6: pairing

*Do:* Put one device into pairing mode ([Pairing](pairing.md#discover--pair)) and press Discover & Pair.
Use a device you may unpair again; the hub then holds its key.

*See:* `Device XXXXXX took the key and is paired to this hub`, a ready-to-paste YAML snippet, and
`outcome=paired` in the Last Pairing Result sensor
([Diagnosing a failed pairing attempt](pairing.md#diagnosing-a-failed-pairing-attempt)). It can take
two or three presses, and a press that fails with `outcome=no_response` while the device is in pairing
mode and in reach is the failure to investigate. Do not paste a pairing log into a public place: the
frame log masks the key transfer, and the log still holds your node ID and device IDs.

*Run it after:* any change to pairing, discovery, the key transfer, or the preamble and receive
settings those frames use.

## SX1276 checks

The SX1276 is a crystal-clocked chip with no BUSY pin. The boards are in
[Supported boards](supported-boards.md).

- **Identity and start.** `RadioSX1276::init()` reads the version register and expects `0x12`, then
  configures the chip. The log must show `SX1276 initialized`. A wrong chip or wiring fails with
  `SX1276 not found (version register is not 0x12)`; a chip that answers but does not finish start-up
  fails with `SX1276 never reached the requested operating mode` or `SX1276 image calibration never
  completed`. Run it with check 1 after a change to `init()` or `configure_radio_()` and on a new
  board.
- **PA output.** The config dump's `SX1276 Diagnostic` block says `PA output: PA_BOOST` or `RFO`. It
  must match the board's `pa_pin` setting (`uses_pa_boost_()`). Run it on a new board and after a change
  to the transmit power code, then check 2 over a normal distance.
- **Preamble length.** The SX1276 sends each preamble byte as 10 bit periods, the SX1262 and LR1121
  as 8 ([ADR 0097](adr/0097-every-preamble-is-set-as-a-duration-the-same-on-every-radio.md)). With the
  default tuning, the `preamble=` field of an `Auth challenge` or `Try N answered` line (check 2) reads
  38 bytes for the start of a request to an always-awake device; the table in [Preamble durations](configuration/tuning.md#preamble-durations)
  gives the SX1276 byte counts of the other preambles. Run it after
  a change to the preamble conversion or to a default duration.
- **RSSI of the frame.** The SX1276 latches RSSI at sync-word detection, because its signal register
  falls back to the noise floor when the frame ends. In check 3 the RSSI of a device must read as a
  signal, not as the floor. Readings from different boards share one scale
  ([Link Health](diagnostic-entities.md#link-health)), so an SX1262 board at the same spot reads within
  a few dB of it. Run it after a
  change to the receive path or to RSSI.
- **Hop and sync hold.** The idle receiver holds a channel while a sync word is pending and then cycles
  out of receive to clear the stale bit, so it can hop on. Run checks 4 and 5 after a change to
  `change_frequency()` or the sync-hold code; a hop that sticks shows as missed presses and a roll-call
  that finds no device.
- **Transmit completion.** A `TX timeout after N ms — DIO0 never fired` line (with `RegOpMode`,
  `RegIrqFlags1` and `RegIrqFlags2`) must not appear during check 2. When it does,
  [The log shows a TX timeout](troubleshooting.md#the-log-shows-a-tx-timeout) says how to read it. A
  line `SX1276 reset during the transmission and lost its configuration` shows that the chip was reset
  by a supply dip and configured again; it is a power finding, not a pass.

## SX1262 checks

The SX1262 has a BUSY pin and, on most boards, a TCXO that the chip powers through DIO3 at the
`tcxo_voltage` the board sets.

- **Identity and BUSY.** `RadioSX1262::init()` resets the chip, and every command waits for BUSY to
  fall (`SoftPhyDriverBase::wait_busy_()`). The log must show
  `SX1262 initialized`; a stuck BUSY fails with `BUSY pin stayed high -- check busy_pin, the SPI
  wiring and tcxo_voltage`. Run it with check 1 on a new board and after any change to the reset or the
  BUSY wait.
- **The oscillator and its retries.** `RadioSX1262::configure_tcxo_()` sets the TCXO voltage and
  calibrates, and when the chip reports `XOSC_START_ERR` it tries again with a longer start-up window:
  5 ms, then 10 ms, then 50 ms (`TCXO_STARTUP_DELAYS_US`). While it does, it widens the BUSY wait
  to cover the window, so a slow TCXO does not fail the board.
  - *See, on a healthy board:* nothing. One attempt is silent, and the config dump's `SX1262 Diagnostic`
    block shows no `TCXO startup` line and no `Init device errors`.
  - *See, when the first window was marginal:* the warning `SX1262 TCXO started after N attempts (M ms
    startup delay)`. The radio works; raise `tcxo_voltage` one step to remove the retry
    ([`XOSC_START_ERR` at boot](troubleshooting.md#xosc_start_err-at-boot)).
  - *See, when it never starts:* the error `SX1262 TCXO never started after 3 attempts (XOSC_START_ERR
    persists)`, which names `tcxo_voltage` and the TCXO part. Count it as a failed round.
  - A board with a bare crystal sets `tcxo_voltage: none` and skips the TCXO programming; its boot must
    stay silent too.
  - Run it after a change to `configure_tcxo_()`, to the BUSY timeout handling, or to the voltage
    codes, on every SX1262 board you have, with a cold start (power-cycle, not only a reset) because
    the TCXO is coldest then. A reset of the chip during a transmission runs the ladder again
    (`restore_configuration_after_reset()`), so a TX timeout that ends in `mode=STDBY_RC` is its other
    trigger.
- **Receive filter.** The default receive bandwidth is 117.3 kHz
  ([ADR 0087](adr/0087-the-sx1262-receives-at-117-3-khz-by-default.md)). A device whose transmitter sits
  off nominal is the case that needs more
  ([`sx1262_rx_bandwidth`](configuration/tuning.md#sx1262_rx_bandwidth)). After a change to the
  filter or to the modulation parameters, check 2 on the device that was the least cooperative in your
  setup, not only the best one.
- **Reply preamble.** The reply inside a session is 3.5 ms by default, 17 bytes on this chip
  ([`response_preamble_ms`](configuration/tuning.md#response_preamble_ms)). A change to the post-transmit
  turnaround or to that default needs check 2 on a device whose closing reply was lost before
  (compare Unconfirmed Exchanges).
- **Transmit completion.** `TX timeout chip state: status ... (mode=...), tx_done=...` follows a
  `TX timeout` line. Read it as
  [The log shows a TX timeout](troubleshooting.md#the-log-shows-a-tx-timeout) says; none must appear
  during check 2.

### SX1262 front-end checks

For the boards with a front-end module (V4.2, V4.3, Wireless Tracker V2, T-Beam 1W): `fem:` selects the control behaviour
and the board package supplies every pin
([ADR 0035](adr/0035-fem-support-is-a-behaviour-profile-boards-always-supply-pins.md),
[Front-end modules](front-end-modules.md)).

- **Boot lines.** `FEM profile <name> active: tx_power N is amplified ... to an estimated ~X dBm` at
  boot, and the config dump's `Front-end module (FEM)` block with `Profile`, `TX estimate` and `RX
  gain removed from RSSI`. The profile and the gain must match the board. Run it with every FEM
  change.
- **Both directions work.** Check 2 at `tx_power: 1` proves the transmit path through the amplifier;
  check 4 and check 3 prove the receive path, because the mode pin has no correct static level in both
  directions. A board that sends but never hears, or hears but is not heard, fails here. A V4.3 flashed
  with the pin block of a V3 boots without an error and then loses replies, and listen-before-talk reads
  the channel as busy ([the board's starter config](boards/heltec-v4.md#heltec-v43) is the
  fix).
- **RSSI scale.** After the amplifier's gain is removed, the RSSI of a device at one spot reads on the
  same scale as on a board without a front end. Compare a V4 board with a V3 at the same place. The
  XY16P35 profile removes 0 dB, because its gain is not published, so expect that board to read higher.
- **Radiated power.** Keep `tx_power: 1` on a V4 board for the round, and do not raise it without a way
  to measure the output.

## LR1121 checks

- **Identity.** `configure_radio_()` reads GetVersion and expects device type `0x03`. The log must show
  `LR1121 detected: hw=0x.. fw=X.Y` and `LR1121 initialized`; a different chip fails with `chip does not
  identify as an LR1121`. Note the firmware version printed: the same board with another transceiver
  firmware is a different test, so the version belongs in the record of the run.
- **Clock start.** The LR1121 driver sets the TCXO once and does not retry
  (`LR1121_CMD_SET_TCXO_MODE` in `configure_radio_()`), so a clock that did not start shows only as a
  warning after init: `LR1121 device errors after init: 0x.... (HF_XOSC_START_ERR)`. A healthy chip
  prints none. Run it, cold, after a change to the TCXO or calibration steps and on a new board, and
  raise `tcxo_voltage` one step when the warning appears
  ([`XOSC_START_ERR` at boot](troubleshooting.md#xosc_start_err-at-boot)).
- **RF switch.** The driver programs the board's DIO5 and DIO6 switch table, which the T3-S3 defines.
  On any other board with an LR1121, checks 2 to 4 show whether it is right: a switch table that is
  wrong sends or hears nothing.
- **Filter, settle and hop slice.** The receive filter, the post-transmit settle and the discovery hop
  slice share the SX1262's default values
  ([`lr1121_rx_bandwidth` and related keys](configuration/tuning.md#lr1121_rx_bandwidth--lr1121_post_tx_settle_us--lr1121_discovery_hop_slice_ms)),
  but the two chips are confirmed separately. A change to one of the three needs check 2 (and check 5
  for the hop slice) on this chip, not only on an SX1262.
- **Transmit completion.** A `TX timeout chip state: stat2 ... (mode=...)` line is read as for the SX1262.

### LR1121 firmware checks

These apply only when you change the updater, the `lr1121_firmware_update:` block or the version
verdict. Read [LR1121 firmware update](lr1121-firmware.md) first, and give the board stable power.

- **Boot verdict.** With the block configured, the boot prints `LR1121 bootloader version: 0x....` and a
  `Firmware update target: ...` verdict
  ([Which images can I flash?](lr1121-firmware.md#which-images-can-i-flash)). The verdict must match
  the chip: `CANNOT PROCEED` for a firmware that needs a newer bootloader than the chip has.
- **A refused press costs nothing.** Press the flash button when the verdict says it cannot proceed:
  the hub refuses at once and the radio keeps working (check 2 still passes).
- **A transceiver firmware flash.** Press the button (twice where it asks for a second press,
  [The flash button and two-press confirmation](lr1121-firmware.md#the-flash-button-and-two-press-confirmation)).
  The log shows progress lines (`LR1121 firmware update: flashing N/M words (P%)`), the hub reboots by
  itself, the boot then shows the new `fw=`, and the action result `update_lr1121_firmware` reports
  success. Afterwards run checks 1 and 2. A failed flash is recoverable: press the button again after
  the reboot.

> [!WARNING]
> The LR1121 bootloader rewrite cannot be undone, and an interrupted rewrite leaves a chip this project
> cannot recover ([ADR 0021](adr/0021-flash-the-lr1121-bootloader-behind-an-arming-switch.md)). It is
> never part of a routine round. Run it only for a change to that code, on a board you can afford to
> lose, with the `bootloader:` block and its arming switch as
> [LR1121 firmware update](lr1121-firmware.md) describes, and say so in the pull request. The success
> run lists its stages, and the `Stage 1b checkpoint` line is the one to watch: everything before it is
> still recoverable.

## Co-processor checks

A hub with `radio_type: bridle` ([Controlling 2.4 GHz devices](2-4-ghz.md)) talks to a co-processor
over a UART ([ADR 0047](adr/0047-home-io-control-drives-a-bridle-co-processor-as-one-more-radio-driver.md)).
Run checks 2 to 5 through it in the band you changed (`bridle_band: io_2g4` or `io_868`), after the
checks below. The
868 MHz band is an option for testing and development
([ADR 0148](adr/0148-real-devices-answer-through-the-868-mhz-coprocessor.md)).

- **The handshake.** `RadioBridle::handshake_()` resets the co-processor when `rst_pin` is set and waits
  for its `ready`, and asks with `hello` when none comes. The log must show one line per radio of the
  co-processor, then `using radio N of <board>, firmware <version>`
  ([First start](2-4-ghz.md#first-start)), and the config dump's `Bridle co-processor` block lists the
  board, firmware, `Protocol x.y`, `Link: ..., resyncs: 0` and `Link errors: 0`. Run it with check 1
  after a change to the handshake, the codec or the link, with `bridle_trace: true` for the first
  start, and again with it off, because the trace costs serial time.
- **The failures are named.** Boot once with the co-processor unpowered: the hub must say that it
  never answered and name the UART wiring, its power and the reset pin, and the radio setup must fail
  with `co-processor not answering`. The other refusals, a protocol mismatch, a link taken by another
  program, a radio that does not fit the band, each have a message in
  [The co-processor does not start or does not answer](troubleshooting.md#the-co-processor-does-not-start-or-does-not-answer);
  after a change to one of them, provoke it if you can and compare the message.
- **The version sensor.** With `coprocessor_firmware_update:` configured, the Co-processor Firmware text sensor
  shows the running version and the verdict, for example `0.3.1 (up to date)` or `0.3.1 (update to
  0.4.0 available)`, and `no valid firmware (...)` when the co-processor holds only its loader
  ([Updating the co-processor firmware](coprocessor-firmware-update.md#updating)).
- **One update.** Press Update Co-processor Firmware twice within 15 seconds
  ([ADR 0150](adr/0150-the-hub-updates-its-bridle-coprocessor-through-the-loader.md)). The log shows
  `firmware update: done, the co-processor runs <version> (N bytes, M resends)`, the action result
  `update_coprocessor_firmware` reports success, and the sensor then reads `(up to date)`. While it runs the
  radio is down for about half a minute and every device's Active Issue reads
  `RADIO_STOPPED_RESPONDING`; it must clear without a reboot
  ([When the radio is out](coprocessor-firmware-update.md#when-the-radio-is-out)). Afterwards run checks 2 and
  3. Run it after a change to the update code, the image header check or the loader handshake. Do not
  unplug the co-processor during an update unless you are testing that case, where the co-processor keeps its
  loader, the sensor reads `no valid firmware (...)`, and two presses send the image again.
- **A wake-up that fits.** A `low_power_wake_ms` that needs a longer preamble than the radio holds is
  refused with a line naming the bytes needed: at boot the radio setup fails with
  `wake-up longer than the radio's preamble`, and a tuning applied later is not accepted. Run it after a change to the preamble limits or to the
  wake-up default.

## Recording a run

Put the record in the pull request description, so a reviewer can see what was and was not run:

- The commit, the board and its revision (a V4.2 is not a V4.3), the radio chip, and for an LR1121 or a
  co-processor the transceiver or co-processor firmware version from the boot log.
- The config name or the `home_io_control:` block, with the key and node ID left out.
- Each check by number or name, with *pass*, *fail* or *not run* and a reason for the last.
- For check 2, the tries needed and the Exchange Failures and Unconfirmed Exchanges counts before and
  after, on the same device and spot as the run before your change.
- For a change to the oscillator, the boot lines of a cold start on each board and, if a retry
  showed, the `TCXO started after N attempts` line.
- The boot log from the first line to `initialized`, and any warning that appeared. Leave out pairing
  logs unless a pairing check failed, and then read
  [Contributing](contributing.md#reporting-unsupported-devices) first.

A check you could not run is stated, not left out: a reviewer treats "not run" as a request to run it.

## See also

- [Development setup](development-setup.md): the host tests, the per-board make targets and the bench
  configurations
- [Troubleshooting](troubleshooting.md): what each line of a failed boot or exchange means
- [Supported boards](supported-boards.md): the boards and their pins
- [Front-end modules](front-end-modules.md): the boards with an amplifier
- [Contributing](contributing.md): how a hardware result reaches the project
