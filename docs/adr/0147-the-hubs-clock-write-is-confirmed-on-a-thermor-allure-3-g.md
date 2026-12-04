# ADR 0147: The hub's clock write is confirmed on a Thermor Allure 3 G

<!-- doxygen-label: adr0147 -->

**Status:** Accepted, amends [ADR 0144](0144-the-hub-keeps-a-register-heaters-clock-in-step-with-an-optional-time-source.md) (its Context: no write by the hub has been tried; its Consequences: experimental until a log shows a write that held and a display that followed) · **Recorded:** 2026-12

## Context

[ADR 0144](0144-the-hub-keeps-a-register-heaters-clock-in-step-with-an-optional-time-source.md) added the hub's clock write and marked it experimental, because no write by the hub had been tried and no log showed a heater accepting one. A tester has now run it on a Thermor Allure 3 G towel dryer
([issue #285](https://github.com/laberning/home_io_control/issues/285)), with the vendor bridge switched off so that only the hub wrote to the dryer, on an SX1262 board, `timezone: Europe/Paris` and `sync_clock: true`:

- The first check after boot read register `0x010F`, found the dryer's clock (21:06:09) in step with the hub's (21:06:31) and logged it at DEBUG without a write.
- The tester then set the dryer's clock one hour ahead on its panel. At the next hourly check the hub wrote the time and read it back. The log names the old time (2026-12-03 20:24:36) and the new one (2026-12-03 19:25:41), which is the time of the log line itself.
- The following checks, including one the next morning (dryer 08:32:26, hub 08:32:29), found the clock in step with no write. The setting held for at least 13 hours.
- The vendor bridge's own clock writes, captured by the tester while the bridge ran, are in the corpus as `thermor_allure_exchange_clock_write` and `thermor_allure_exchange_clock_write_sent_twice`. For the date and time each carries, the hub's encoder builds the same register and value bytes as the bridge, which a corpus test checks byte for byte.

The issue shows the clock read-back, not the dryer's display. It does not show a heater of another model.

## Decision

1. The hub's clock write counts as confirmed on the Thermor Allure 3 G: the dryer accepted it, a read showed the new time, and the time held.
   The read-back of register `0x010F` stands in for the display that ADR 0144 asked for, because that register is the
   clock the heater's programme runs on.
2. `sync_clock` stays experimental on every other heater until a log from that heater shows the same.
3. Nothing in the behaviour of ADR 0144 changes.

## Consequences

- The docs name the clock write as confirmed on the Thermor Allure 3 G and experimental elsewhere.
- The capability, the keys and the rules of ADR 0144 stay as they are, so a heater of another model is still written only after it answered its clock as its own value.
- The three-sets-in-a-row limit of ADR 0144 is not exercised by this log: no set that did not hold was seen.
