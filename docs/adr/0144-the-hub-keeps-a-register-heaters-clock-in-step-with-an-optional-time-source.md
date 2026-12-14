# ADR 0144: The hub keeps a register heater's clock in step with an optional time source

<!-- doxygen-label: adr0144 -->

**Status:** Accepted, amends [ADR 0054](0054-heaters-are-read-back-over-the-private-register-protocol.md) and [ADR 0105](0105-every-device-value-write-is-judged-by-one-rule-per-register.md); amended by [ADR 0147](0147-the-hubs-clock-write-is-confirmed-on-a-thermor-allure-3-g.md) (the clock write is confirmed on one heater model) and [ADR 0161](0161-an-electric-water-heaters-absence-can-end-by-itself-at-a-date.md) (the time source gives the start of a dated absence) and [ADR 0162](0162-an-electric-water-heaters-clock-is-written-each-hour-and-never-read.md) (a water heater's clock is written without a read) and [ADR 0164](0164-a-heat-pump-water-heaters-clock-is-read-before-it-is-set.md) (a second clock register, set to the nearest whole minute, and the difference as a sensor) · **Recorded:** 2026-12

## Context

An Atlantic-group register heater keeps a wall clock that its weekly programme runs on. The clock is register
`0x010F`. A vendor bridge sets it when it starts; a heater that is paired with the hub alone is never given the time, so
its programme can run at the wrong hours. The evidence that stands in this repository:

- **Layout.** The register answers eight value bytes: second, minute, hour, day of the month, weekday, month and the
  year as two bytes, low byte first. Every answer in the corpus captures `atlantic_adelis_probe_register_01_sweep` and
  `atlantic_adelis_probe_register_01_sweep_drying` (two Atlantic Adelis towel dryers) has this shape, and so have the
  answers in issues #202 and #222 (a Sauter Hekla).
- **Weekday.** Monday is 0. The captures give Wednesday 2 and Friday 4; the issues add Sunday 6, Monday 0 and Tuesday 1
  on three devices.
- **Local time.** The heater's hour equals the hour of the log line that reports it, and each log is one hour ahead of
  the UTC stamp of the comment that carries it (issues #202 and #222, November). The clocks the bridge looks after
  differ from the log by seconds; the two Adelis units differ by minutes, with the same offset ten days apart.
- **The write.** One sample of a write exists: the bridge sent `0C 61 01 0F 01 0A 09 1D 06 0B EA 07` (Sunday
  2026-11-29 09:10:01) when a Thermor Allure 3 G was started (issue #285). Nothing is known of what a heater answers to
  it, and no write by the hub has been tried.
- **Not known:** what a clock that was never set reads, whether a heater changes between summer and winter time by
  itself (all samples are from November), and whether the plain radiators hold the register.

Three existing decisions stand in the way. The hub writes nothing to a device that no user command asked for
([ADR 0054](0054-heaters-are-read-back-over-the-private-register-protocol.md): a write is a user's request that a read
confirms). A register value is one number, written through the register table's row and judged by one rule
([ADR 0105](0105-every-device-value-write-is-judged-by-one-rule-per-register.md)); the clock is seven fields and fits no
row. And the hub has no source of the time of day.

## Decision

1. **Opt-in twice.** The hub has an optional time source, `time_id:` on `home_io_control:`, which names an ESPHome
   `time:` entry. A climate entry opts a heater in with `sync_clock: true` (default false). Nothing is read from or
   written to a heater whose entry does not say so, whatever the hub has. `sync_clock: true` without `time_id:` is a
   configuration error, and so is the key on a device kind that has no clock, which is a capability
   (`DeviceFeature::HEATER_CLOCK`, on the register-heater rows of node type 52, subtype 1: the radiator, the towel
   dryer and the heater with a light). The capability says which kinds may ask; whether one heater holds the register
   is decided by the read.
2. **The first write the hub makes without a command.** It is made by the heater controller as a step of the heater's
   register poll, after every register of the poll answered, so the radio work is already queued and nothing is
   nested ([ADR 0141](0141-radio-work-is-never-nested-and-a-heater-write-is-a-queued-request.md)). The step has no
   result: whatever it finds, the poll's result, the backoff ladder and the next poll's timer are what they would be
   without it.
3. **Read, compare, write, read back.** The step reads `0x010F` first and writes only to a heater that answered eight
   value bytes that pass the repeat rule of [ADR 0104](0104-a-heaters-poll-reads-what-its-reading-rows-select.md).
   An answer without value bytes, of another length or one that repeats the previous reply means the heater has no
   clock: it is logged once and left alone for the boot. A clock within a minute of the hub's time and with the weekday
   of its own date is left alone; any other clock, one with fields that are no date and time included, is set to the
   hub's local time. Fields count as a date and time when the year is 2000 to 2099 and every other field is in range;
   the same range bounds the hub's own time, which outside it counts as no time. The write is followed by a read, which
   must be within ten seconds of the hub's time. The next check comes an hour after a clock was found in step or set, so
   a change between summer and winter time is found at the next check. The minute, the ten seconds, the hour and the
   year range are the hub's own choices, not protocol values.
4. **A write that does not hold stops.** A write the heater does not acknowledge, or a read-back that is still off or
   silent, logs one warning that names the device and both times, and the hub sends that heater no further clock frame
   until the next boot. Nothing is persisted.
5. **A clock that does not stay set is given up after three sets in a row.** A heater can take every write, show the
   new time at the read-back and be off again at the next hourly check: it falls back to its own time, or a second
   controller sets the register from another time zone. Neither has been observed. The hub counts, per heater and boot,
   the checks directly before the present one that each ended in a write that held; a check that finds the clock in
   step starts the count again. When a check finds the clock off and the count is three, the hub does not write: it
   logs one warning that names the heater, the heater's time and its own, and sends that heater no further clock frame
   until the next boot. Three is the hub's own choice, one above what ordinary operation needs: a clock that was never
   set is set at the first check after a boot, a change between summer and winter time is one more set, and only when
   that change falls in the hour after a boot do the two come in a row. The limit and the question "may this clock be
   set once more" live with the other clock rules.
6. **Local time, weekday from the date.** The heater gets the local time of the `time:` entry, so its `timezone:`
   decides what the heater shows; the docs say to set it explicitly, because ESPHome otherwise takes the time zone of
   the machine that builds the firmware. The weekday byte is worked out from the date (Monday = 0), never taken from the
   time source, which numbers its days from Sunday.
7. **The time source sits behind one seam.** The hub takes the clock object in a template method that the generated code
   instantiates, and hands the heater controller a function that returns the local fields or nothing while the time is
   not valid. No component file includes ESPHome's time component, so a build without a `time:` entry compiles
   unchanged.
8. **The clock is a register value outside the register table.** Its layout, its write payload, its weekday and the
   distance of two clocks are a protocol module of their own, and the rules for when to read and when to set it are a pure
   decision header. The register table's one-number rule of
   [ADR 0105](0105-every-device-value-write-is-judged-by-one-rule-per-register.md) does not apply to it; the module's
   encoder refuses every field that is no date and time, so the payload is never built from an invalid clock.

## Consequences

- A heater whose programme ran on an unset clock follows the real time once the owner opts in and the heater answers the
  read. A wrong time zone on the `time:` entry shifts the heater's programme by the same amount, which is why the docs
  warn about it.
- A heater that is in step costs one extra exchange an hour. A heater that has no clock costs one read per boot.
- The hub now writes to a device on its own. The two opt-ins, the read before every write and the stop after a write that
  did not hold keep that to one heater at a time and one failed write per boot at most. A clock the hub cannot keep
  costs three writes and seven reads per boot (four checks and three read-backs), and its one warning names both
  times, which shows a time zone difference at a glance. A third ordinary set in a row has no known cause; if one
  exists, that heater's clock is left as it is until the next boot. Only a heater that answered its clock as its own
  value is ever written.
- Whether a heater accepts the write is untested: the capability, the keys and the docs are marked experimental until a
  tester's log shows a write that held and a display that followed.
- The hub reads the time of its time source whenever a heater that asked is polled, and takes the source's own notion of
  validity: until the source has a valid time nothing is sent, and the step asks again at the next poll.
- A bridge that is still running sets the same register and may overwrite the hub's write; with both running the
  clock is in step anyway, and the hub's hourly read finds it so. A bridge that sets another time before every
  hourly check ends with its own time on the heater, not the hub's; the docs say to give both the same time zone.
- Water heaters hold a similar register (family `0x00`, weekday `FF` in issue #198); they are not covered, because
  nobody has seen it written.
