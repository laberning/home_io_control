# ADR 0149: An attempt costs the channel check and the setup of the radio in use

<!-- doxygen-label: adr0149 -->

**Status:** Accepted, amends [ADR 0075](0075-commands-and-the-key-pull-take-the-attempt-plan-and-early-attempts-listen-short.md) (its "An attempt costs its overhead": one 10 ms allowance for every radio) · **Recorded:** 2026-12

## Context

[ADR 0073](0073-a-read-plans-its-attempts-and-an-attempt-must-fit-the-budget-with-its-windows.md) and [ADR 0075](0075-commands-and-the-key-pull-take-the-attempt-plan-and-early-attempts-listen-short.md) make the attempt plan and the budget guard add one allowance to every attempt, `EXCHANGE_ATTEMPT_OVERHEAD_MS` (10 ms), through `decisions::attempt_fits()`, so the plan promises exactly the attempts the guard admits. The 10 ms was one figure for the whole cost around a transmit on the SPI boards. The guard counts real time and the plan counts the allowance, so an allowance below the real cost lets the plan promise a last attempt that the guard then refuses. [ADR 0096](0096-the-hubs-requests-take-a-free-channel-and-are-never-forced-onto-a-busy-one.md) put a channel check of up to four readings, one millisecond apart, in front of every request, and [ADR 0135](0135-a-radio-may-have-no-reading-and-an-attempt-without-one-fails.md) records that over the co-processor one reading takes the co-processor's own time plus the link.

The cost was measured on 2026-12-04 on a bench hub that sent status reads to an address no device answers (a mains-class target, so the plan runs the whole budget). Two parts were timed with the hub's microsecond clock, per try:

- **check:** the hub's own readings before `send_packet()` (`CHANNEL_CHECK_READINGS` minus one readings with their 1 ms gaps);
- **setup:** the duration of `send_packet()` minus `RadioDriver::tx_air_time_us()`. It holds the frequency hop, the bus or link traffic and the radio's own last reading inside `send_packet()`.

| Radio | Tries | Check median / p95 / maximum (ms) | Setup median / p95 / maximum (ms) | Sum of the maxima (ms) |
|---|---|---|---|---|
| 868 MHz co-processor (Wio-SX1262) | 207 | 9.14 / 10.36 / 11.32 | 2.73 / 3.17 / 4.36 | 15.7 |
| 2.4 GHz co-processor (nRF52840) | 88 | 8.92 / 9.92 / 10.52 | 1.64 / 1.78 / 2.27 | 12.8 |
| SX1276 (Heltec V2) | 270 | 10.59 / 13.44 / 15.47 | 2.17 / 3.11 / 6.70 | 22.2 |
| SX1262 (Heltec V3) | 288 | 10.69 / 14.66 / 16.50 | 3.92 / 6.08 / 9.56 | 26.1 |
| LR1121 (LilyGO T3-S3) | 288 | 11.55 / 13.21 / 13.87 | 4.34 / 5.83 / 6.98 | 20.9 |

The co-processor figures come from the co-processor board's USB log. The SPI figures come over the native API log stream at INFO, which loads the loop and the Wi-Fi link while it runs, so the SPI maxima are conservative: the minima of the check are 8.1 to 8.7 ms on all three SPI boards (four readings and four 1 ms gaps are 8 ms before a reading takes any time), and the chips differ by about 1 ms at the median.

The median check and setup together are 10.6 ms on the 2.4 GHz co-processor, 11.9 ms on the 868 MHz co-processor and 12.8 to 15.9 ms on the SPI radios, all above the 10 ms the plan assumed, and the maxima are well above it.

## Decision

- **Two bounds per radio, both stated by the driver.** `RadioDriver` has two chip-neutral virtuals next to `tx_air_time_us()`: `channel_check_ms()`, the longest the hub's own readings of a request's channel check take, and `tx_setup_ms()`, the longest the setup around a transmit takes beyond its air time. Their constants live with each driver, and the Bridle driver forwards them from its profile like `hop_dwell_ms()`. Each is the radio's maximum in the table above, rounded up to a whole millisecond:

  | Radio | Check (ms) | Setup (ms) | Together (ms) |
  |---|---|---|---|
  | SX1276 | 16 | 7 | 23 |
  | SX1262 | 17 | 10 | 27 |
  | LR1121 | 14 | 7 | 21 |
  | 868 MHz co-processor | 12 | 5 | 17 |
  | 2.4 GHz co-processor | 11 | 3 | 14 |

  The split is kept on the SPI radios too: the setup alone is 7 to 10 ms and the check 14 to 17 ms, and the two are counted differently (see below). The check is the hub's own code on every radio (readings with `delay(1)` gaps), and its spread across the SPI chips is mostly measurement load rather than chip behaviour, but each radio keeps the maximum it showed: the bounds are measured per radio, and a shared value would be the largest of them (17 ms) for radios that never showed it.
- **One rule, one value.** The two bounds travel as one small value, `AttemptCost`. `decisions::attempt_fits()`, `attempts_that_fit()` and `attempt_plan()` take it as a parameter and stay the only place that adds it (both parts, to every attempt), so the plan still promises exactly the attempts the guard admits. `ExchangeEngine` passes the radio's value. `EXCHANGE_ATTEMPT_OVERHEAD_MS` is removed.
- **The 0x3D answer pays the setup only.** The authentication answer to a challenge gets no channel check, so the final-reply window a challenged attempt adds counts its air time and the radio's setup, not its check.
- **`wait_ms=` counts from the end of the transmission.** The `wait_ms=` of "Try N answered" and "Auth challenge" is the time from the end of the request's transmission to the first reply, on every radio, which is where the reply windows open. It used to count from before the channel check, back-off and transmission. `age_ms=` keeps counting from the start of the try. The check's pacing does not change, and [ADR 0096](0096-the-hubs-requests-take-a-free-channel-and-are-never-forced-onto-a-busy-one.md) is not edited.

## Consequences

- **At the default tuning the plans are unchanged**: a settling read or command to a silent mains target still makes nine attempts on every radio, and the guard starts all of them. The slack that was 230 to 265 ms against at most 8 × 7 ms shrinks by the extra 4 to 17 ms per attempt, so a non-default budget or window now loses attempts at the point where the guard would have refused them, not one attempt later.
- **In the guard's arithmetic, a poll the target challenges but never closes loses its third try at the default 2500 ms budget on the SPI radios and keeps it over the co-processor.** In the host tests, where the first two tries cost only their modelled time (a check of its 1 ms gaps, no setup, an immediate challenge), the guard puts the end of that try at 2500 to 2509 ms with the SPI radios' bounds (2502 ms with an SX1276's) and at 2489 to 2494 ms with the co-processors', where 10 ms put it at 2492 ms for all of them. On a board the first two tries' real checks, setups and the device's own reply delay are already in the elapsed time, about 10 ms or more per try at the medians above, so there the third try was at or past the budget with the 10 ms allowance as well. The retry then stops with the exchange budget exhausted, which is what the guard is for; a low-power target is bound by its attempt count (ADR 0095) and is not affected.
- **The bounds are maxima.** The median attempt costs about 3 to 12 ms less than the plan assumes, so a plan can leave a few milliseconds of the budget unused; it does not run past it.
- **The 2.4 GHz and 868 MHz co-processors are measured with one co-processor build each.** Another co-processor or link speed gives other bounds; a profile states its own.
- A change to the check's readings or gaps (`CHANNEL_CHECK_READINGS`, `CHANNEL_CHECK_READING_GAP_MS`) changes the radios' check bound with it.
