# ADR 0171: A challenge the hub waits for may be corrected by one bit

<!-- doxygen-label: adr0171 -->

**Status:** Accepted · **Recorded:** 2026-12

Amends [ADR 0003](0003-shared-software-phy-base-for-sx1262-lr1121.md) and
[ADR 0170](0170-the-sx1276-has-a-second-driver-that-frames-in-software.md): on the radios that frame in software, the CRC
is no longer the only way a reception becomes a frame.

## Context

The radios that frame in software (`sx1262`, `lr1121`, `sx1276_software`) receive every frame as raw bits and accept it
only when its CRC-CCITT matches (ADR 0003). At the edge of range most lost receptions are complete and fail only the CRC,
and the wrong bits are spread over the frame, most often one per frame: noise, not a drift of the bit clock. Flipping one
bit until the CRC matches recovers many of them with exactly the content the device sent.

The CRC-16 cannot tell such a correction from a wrong one. With three wrong bits in a 23-byte frame, one of the roughly
200 possible single flips matches in about 1 of 170 receptions (measured over 40 000 synthetic frames), and a longer
frame passes more often. A corrected frame that carries a value (a position, a temperature, a register) can therefore
show something the device did not send, and nothing after it would notice.

A challenge is different. When a device asks the hub to authenticate a request, it sends a challenge, the hub answers it
with a MAC computed from the challenge, and the device checks that MAC. A challenge corrected to the wrong bytes gives a
wrong MAC, the device rejects it, and the hub asks again, exactly as when the challenge was lost. A wrong correction can
cost an attempt, never a wrong value. On the authenticated exchanges observed on real hardware, the challenge is the
first frame the device sends; the values come in the final reply after it.

The hub already ends an attempt at once when a damaged reply arrives and asks again; only intact frames are accepted
there.

## Decision

1. **The CRC stays the gate.** A reception becomes a frame when its CRC matches, as received or after one corrected bit;
   never after more.
2. **Only a challenge may be corrected.** A corrected frame is accepted only in the first-reply wait of a unicast
   exchange the hub started, only when it is a challenge, and only when it comes from the addressed device and is sent
   to the hub's own node ID. Every other frame and every other wait keep the plain CRC gate: direct answers, final
   replies, scans, discovery, pairing, idle reception, remote presses and other controllers' traffic. A corrected frame
   that is not accepted is dropped, never reported as overheard or as a device event; in the first-reply wait it ends
   the attempt as the damaged reply it arrived as, so the next attempt follows at once as without the correction.
3. **It is always on, without an option**, on the radios that frame in software, because a wrong correction can only
   cost an attempt. The SX1276 in its own mode and the Bridle co-processor do not correct.
4. **Every corrected frame is marked.** The packet carries the bit that was changed, and the log shows it.

## Consequences

- At the edge of range an authenticated exchange loses fewer attempts to a damaged challenge.
- No value the hub shows or acts on can come from a corrected frame.
- A device that answers without a challenge gains nothing from the correction; only the faster retry after a damaged
  reply helps there.
- The decoder runs the correction pass only when the wait arms it, so every other reception decodes exactly as before.

## Considered options

- **Correcting any answer the hub waits for, as an opt-in.** Rejected: a corrected direct answer or final reply can
  carry a wrong value, the rate grows with the frame's length, and keeping it bounded needed a length cap or a list of
  allowed replies; an option users must weigh is worse than a rule that cannot accept a wrong value.
- **Correction everywhere.** Rejected: a corrected address in a scan or in idle reception would invent devices and
  events, and nothing checks it afterwards.
- **Correcting up to two bits.** Rejected: the chance of a wrong match rises by orders of magnitude.
