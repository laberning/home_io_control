# ADR 0161: An electric water heater's absence can end by itself at a date

<!-- doxygen-label: adr0161 -->

**Status:** Accepted, amends [ADR 0105](0105-every-device-value-write-is-judged-by-one-rule-per-register.md) (the away
flag register takes a third value) and [ADR 0144](0144-the-hub-keeps-a-register-heaters-clock-in-step-with-an-optional-time-source.md)
(the time source has a second user); amended by [ADR 0162](0162-an-electric-water-heaters-clock-is-written-each-hour-and-never-read.md) (the clock the absence runs on) · **Recorded:** 2026-12

## Context

An electric storage water heater declared with `io_model: electric_water_heater` keeps its absence in a flag register,
`0x0053` in family `0x00`: the hub writes 1 to start one and 0 to end it (issue #247). An absence started that way has
no end. If the hub, Home Assistant or the network goes away while it runs, the heater stays in absence and the house
has no hot water until someone ends it by hand.

The vendor's bridge sets absences that end by themselves. A Thermor Malicio (a flat electric water heater of the same
group, which reads correctly with this model) was set to an absence from the vendor's cloud while a hub listened, on
2026-12-12. The bridge sent three `WRITE_PRIVATE` frames, each acknowledged by the heater, in this order:

- `0C 61 00 62 34 20 0F 0C 05 0C EA 07`: register `0x0062`, Saturday 2026-12-12 15:32:52, the moment of the command.
- `0C 61 00 63 34 20 0F 0C 06 0C EB 07`: register `0x0063`, Sunday 2027-12-12 15:32:52, the end (the vendor's cloud
  always asks for a year).
- `0C 61 00 53 02`: the away flag set to 2. The heater acknowledged it with the same value.

Ending the absence from the cloud wrote `0C 61 00 53 00` alone. The two dates are laid out exactly as a heater clock
(register `0x010F`, [ADR 0144](0144-the-hub-keeps-a-register-heaters-clock-in-step-with-an-optional-time-source.md)):
second, minute, hour, day, weekday from Monday = 0, month, year low byte first, in the local time of the house (the hour
equals the local time of the command). The heater's display showed the absence; while the flag read 2 the hub's entity
showed no absence, because the flag's codec only read 0 and 1.

The overheard writes do not say what the heater does with a start in the future, nor whether it ends the absence at the
end date by itself. The hub's frames were then sent to the same heater, with a start three minutes ahead and an end ten
minutes later. The flag read back 2 at once. Until the start, the heater went on heating to 50 °C with one shower aimed
for, and its display showed the absence symbol blinking with one shower lit. About a minute after the start it reported
a target of 7 °C and no shower aimed for (the vendor's cloud showed the same); after the end, the target was 50 °C, one
shower and a flag of 0, with no frame sent to it. A dated absence is therefore held from its writing but runs only
between its dates, and the flag alone cannot tell the two apart; the target can. Whether a Sauter Guelma, the model's
first unit, takes the same frames is not known.

## Decision

1. **The away flag register reads and writes 0, 1 and 2.** Its codec becomes a bounded byte with a maximum of 2
   (`DHW_AWAY_FLAG_DATED`), so a dated absence reads as an absence and the card shows it; the card itself still writes
   0 and 1. The card shows away while an absence is in force (`water_heater_away_in_force()`): a flag of 1 always,
   a flag of 2 only while the heater reports its absence target of 7 °C (`DHW_ABSENCE_TARGET_C`), so an absence
   programmed for later is not shown before it starts, nor one the heater has just ended before the flag is read again.
   The same rule decides whether a target set on the card is sent.
2. **A dated absence is an action, `set_away_from_until`.** Arguments: the device, the start and the end, each as
   `YYYY-MM-DD HH:MM` or `YYYY-MM-DD HH:MM:SS` in local time. An empty start is the hub's time now, taken from the time
   source of [ADR 0144](0144-the-hub-keeps-a-register-heaters-clock-in-step-with-an-optional-time-source.md), and
   nothing is sent while there is no valid time; a given start needs no time source. The end must be after the start,
   and after the hub's time when the hub has one. A start in the future lets an automation program the absence ahead;
   the bridge has only been seen sending a start of now. A card has no field for dates, so the away mode on the card
   keeps meaning an absence until turned off.
3. **The bridge's frames, in its order.** `HeaterController::set_dhw_away()` writes the start to `0x0062`, the end
   to `0x0063` and 2 to the flag, each acknowledged before the next goes out; a write that is not acknowledged stops the
   sequence, so the flag is never set without both dates. The flag goes through `send_heating_command()` (the register's
   rule) and is read back. The dates are encoded by the heater clock's encoder, generalised to any register of that
   layout (`encode_clock_register_write()`), and are not rows of the register table, for the reason ADR 0144 gives for
   the clock.
4. **The dates are read while one is held.** While the flag reads 2, the water heater's poll ends with reads of
   `0x0062` and `0x0063`, decoded as heater clocks and kept on the device record (`IoDevice::dhw_absence`) for two
   optional text sensors, `absence_start` and `absence_end`. With any other flag value nothing more is sent and the
   dates are forgotten. A missed read keeps the dates known and does not fail the poll. A successful
   `set_away_from_until` stores the dates it wrote. Two exchanges per poll, only during a dated absence.
5. **Gated on the flag register.** The action is offered to every hub and refused for a device without
   `DeviceFeature::HOT_WATER_AWAY_FLAG`: the Calypso family keeps its holiday mode in the operating-mode word and has no
   such registers.

## Consequences

- An automation can program an absence that ends by itself, so a hub that is down at the end leaves the heater heating
  again on time. The intended use is heating in set windows: at the end of a window, an absence until the start of the
  next one.
- The heater runs the absence on its own clock. With the vendor's bridge running, that clock is kept; on an installation
  with the hub alone, the hub keeps it when asked to
  ([ADR 0162](0162-an-electric-water-heaters-clock-is-written-each-hour-and-never-read.md)).
- The frames are the bridge's, byte for byte, and pinned by unit tests on those bytes.
- The sequence is not atomic. When the heater misses the write of the end while a dated absence is already held, it
  holds the new start and the old end, and the action reports the failure. The date sensors show what it holds.
- Home Assistant's away mode off ends a dated absence as it ends any absence (it writes 0, as the bridge does). A
  dated absence programmed for later shows the card not away; setting away off still writes 0 and cancels it, while
  turning away on writes 1 and starts an absence with no end.
- An absence set from the vendor's app shows its dates in Home Assistant too.
- On a Thermor Malicio the heater started and ended a programmed absence by itself, about a minute after each date.
