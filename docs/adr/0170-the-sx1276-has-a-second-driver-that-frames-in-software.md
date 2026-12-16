# ADR 0170: The SX1276 has a second driver that frames in software

<!-- doxygen-label: adr0170 -->

**Status:** Accepted, amended by [ADR 0171](0171-a-challenge-the-hub-waits-for-may-be-corrected-by-one-bit.md) · **Recorded:** 2026-12

Amends [ADR 0003](0003-shared-software-phy-base-for-sx1262-lr1121.md): a third driver derives from the shared software
base, for the chip that also frames in hardware.

## Context

The SX1276 has an io-homecontrol mode (`IoHomeOn` in `RegPacketConfig2`) in which the chip itself encodes and decodes the
characters of a frame and handles its length and CRC. The SX1262 and LR1121 have no such mode, so the hub does this in
software for them.

An IO-Homecontrol character has a start bit, eight data bits and a stop bit, and the line rests between two characters. At
least one device, the Atlantic pilot-wire interface (reference 602 251), rests one or two bit times longer inside most of
its frames (corpus `thermor_pilot_wire_interface_exchange_comfort_challenge`). The software decoder skips such a pause. The
chip's own mode does not: on the bench a Heltec V2 (SX1276) received 0 of 150 frames with a pause of one or two bit times,
while an SX1262 received 144 of them. The chip reports nothing for a lost frame, so the device looks silent.

The limit is the mode, not the radio. In a trial with the mode switched off and the frames decoded in software, the same
board received 66 of 76 frames with a pause and 22 of 25 without one. Commands to a Somfy Izymo dimmer succeeded as often
as before, also with the frames it sent framed in software.

The trial showed a cost that is easy to add by accident. Register reads over SPI while a frame was arriving damaged
frames of a weak device (about -95 dBm): 70 of 180 replies arrived, against 103 of 180 in the chip's own mode, and each bit
error found lay in the part of the frame that was on the air during the reads. With one short read once the shortest
frame can be complete and one at the end of the frame, 74 of 150 arrived against 81 of 150.

## Options considered

- **Keep the chip's mode and advise another board.** Rejected: the radio can receive these frames.
- **Receive in software and send in the chip's mode, in the one driver.** Rejected: that driver would work in two ways at
  once and switch registers around each transmission, and every SX1276 user would get a new receive path at once.
- **Replace the driver.** Rejected for now: the driver in the chip's mode is proven with many devices, the new one with
  one.
- **A second driver, chosen in the YAML** (chosen).

## Decision

1. **`radio_type: sx1276_software` selects a second driver for the SX1276.** It derives from the shared software base and
   frames in software in both directions, like the SX1262 and LR1121. `radio_type: sx1276` stays what it is, and stays the
   driver the docs and starter configs name first.
2. **What belongs to the chip exists once.** Register map, SPI access, reset and calibration, frequency, bandwidth, output
   power and signal level are shared by the two SX1276 drivers. A driver holds only how it frames.
3. **The pins, limits and tuning options of the two are the same**, and validation treats them alike.
4. **While a frame arrives, the software driver leaves the chip nearly alone.** It reads the signal level once at the sync
   word, the buffer when the shortest frame can be complete, for the length, and the buffer again when the frame has had
   its time on the air. Waiting in between uses no SPI. When those bytes hold no valid frame, it reads the rest only after
   the whole fixed length has had its time on the air.
5. **Between two listens the software driver keeps the receiver running**, as the chip's own mode does. A restart
   through standby in every short listening slice of a scan leaves the receiver deaf for part of each slice.
6. **Two drivers are a transition.** When the software driver is proven with devices that pause, with the common ones and
   at weak signals, a later record decides whether it becomes the only one.

## Consequences

- The software driver hears weak devices less often than the chip's own mode. On the bench a device at about -94 dBm
  answered 268 of 432 scan attempts with it and 308 of 432 with the chip's mode, with the receiver kept running between
  listens; strong devices answered 744 against 760 of 864 times. The cause is not known yet. The driver is accepted with
  this, because only a user who chooses it is affected.

- An owner of an SX1276 board with a device that looks silent can try the other driver by changing one line, and go back
  as easily.
- The choice is the user's, because the hub cannot tell a frame the chip dropped from a device that did not answer.
- Until the transition ends, a change to the chip's handling is tested with both drivers.
- The log of the software driver shows damaged frames, which the chip drops silently in its own mode.
- A polling loop added to the shared receive path can cost weak devices their replies without any other sign. A test
  counts the SPI accesses of the SX1276 driver between the sync word and the end of the frame.
