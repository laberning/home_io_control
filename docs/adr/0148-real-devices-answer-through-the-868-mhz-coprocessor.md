# ADR 0148: Real devices answer through the 868 MHz co-processor

<!-- doxygen-label: adr0148 -->

**Status:** Accepted, amends [ADR 0048](0048-io-868-over-bridle.md) (its Consequences: no real io-homecontrol device has been addressed through the co-processor yet) · **Recorded:** 2026-12

## Context

[ADR 0048](0048-io-868-over-bridle.md) recorded the 868 MHz co-processor as measured against a reference radio and phantom nodes only, and left the question whether a real io-homecontrol device answers through it open. On 2026-12-04 the bench answered it with an ESP32-C3 SuperMini running this component on main, `radio_type: bridle` and `bridle_band: io_868`, over the UART to a XIAO nRF52840 with a Wio-SX1262. The co-processor ran Bridle protocol 0.10 on the Kite development build `0.9.0-dev.3+gda0d5c2`, one commit before the Kite 0.10.0 tag; that commit changes only the pinned Bridle commit, so the firmware sources and the protocol headers are those of 0.10.0. The hub was the controller the devices were already paired with: the same node id and system key as the bench's SPI hub, a Heltec V3 (SX1262).

## Decision

The 868 MHz co-processor stays an option for testing and development, as [ADR 0048](0048-io-868-over-bridle.md) states, and its sentence that no real device has been addressed is replaced by what the bench showed. This record adds no row to [Supported boards](../supported-boards.md).

## What the bench showed

- **A Somfy Izymo dimmer** answered 20 of 20 status reads on the first try through the co-processor, 45 to 47 ms after the start of the try (the hub's channel check and the transmission included). The same 20 reads from the V3 were also 20 of 20 on the first try. Only one hub sent to the dimmer at a time. Fifteen light commands (on, off and 50 %, five times each) were each challenged and answered on the first try, each followed by a status read that reported the commanded level. The frames are in `tests/corpus/captures/exchange/somfy_izymo_dimmer_exchange_set_brightness_50_through_coprocessor.yaml` and `tests/corpus/captures/statuspoll/somfy_izymo_dimmer_statuspoll_brightness_50_through_coprocessor.yaml`.
- **A Somfy Sunea io awning** answered a status read at rest (retracted, 0 %), then open, stop and close, each authenticated, with position feedback: 8 % after 6 s of opening, stopped at 17 % after the stop, 0 % after the close. Every exchange answered on the first try except the stop during the move, which was unanswered on try 1 and answered on try 2. The frames are in `tests/corpus/captures/exchange/somfy_awning_exchange_open_through_coprocessor.yaml` and `tests/corpus/captures/statuspoll/somfy_awning_statuspoll_at_rest_through_coprocessor.yaml`.
- **Preamble on air.** An SDR receiver decoded 19 of 19 of the hub's frames (CRC valid, SNR about 35 dB). The 48-byte preamble measured 10.104 ms for 10.000 ms programmed, and the 2448-byte wake-up preamble 510.104 ms for 510.000 ms: 4 bits (0.1 ms) more than programmed on every frame, the excess the V3 shows too. The decoder reads a preamble exactly at 38 dB and within 2 bits from 23 dB down to about 8 dB.
- **Host send overhead.** The time the host spends in `send_packet()` (from the `tx` command to its `tx_done`) beyond the driver's estimate of the frame's air time and the command's UART transfer, over 207 tries at 868 MHz: median 2.73 ms, 95th percentile 3.17 ms, maximum 4.36 ms, so every try stayed within 5 ms of the estimate, with no difference between tries before and after the first API command. At 2.4 GHz the same measure over 87 tries gave a median of 1.64 ms and a maximum of 2.27 ms.
- **The recorded session.** The boot of the co-processor and four exchanges to phantom nodes are recorded as `tests/corpus/sessions/bridle_868_hardware_phantom_exchanges.yaml`. It replays through the driver and the exchange engine, which sends the recorded commands, the hub's own channel readings before every request included.

## Consequences

- The co-processor path is verified against one real dimmer and one real awning at the bench's path loss, with one co-processor build. It is not verified against other 868 MHz devices, other boards or a longer run.
- [ADR 0048](0048-io-868-over-bridle.md) said the board stays listed as not validated in [Supported boards](../supported-boards.md) until a real device has answered. Real devices have answered, and [Supported boards](../supported-boards.md) still gets no row for the board: it stays an option for testing and development.
