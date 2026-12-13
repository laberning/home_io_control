# ADR 0153: A towel dryer's run length is a setting the hub keeps

<!-- doxygen-label: adr0153 -->

**Status:** Accepted, amends [ADR 0025](0025-persist-monotonic-counters-as-the-only-exception-to-0018.md), amended by [ADR 0173](0173-a-boilers-override-length-is-a-setting-the-hub-keeps-and-writes-before-the-start.md) (a row's write can start a run, with the length written before) · **Recorded:** 2026-12

## Context

An Atlantic Adelis towel dryer runs a boost for up to an hour and a drying run for up to two. The length a run
started on the panel lasts is set on the panel, and the dryer keeps it where the radio cannot read it: register
`0x013B` / `0x013D` holds only the length of the last run and the maximum. A run started over the radio lasts the
maximum.

A reporter wrote the time-left registers `0x013A` (boost) and `0x013C` (drying) of an ADELIS 2 M from the hub. A
write during a run set the time left, and the run counted down from there (boost 58 to 30 minutes, drying 119 to 60).
A write while no run was on was acknowledged and ignored
([issue #202](https://github.com/laberning/home_io_control/issues/202)).

So a user who wants a 30-minute boost from Home Assistant needs a value that says "30 minutes" and outlives the run,
and the dryer has nowhere to keep it. The hub has to keep it. [ADR 0018](0018-yaml-is-the-source-of-truth-hub-persists-nothing.md)
keeps configuration in YAML and runtime knowledge in RAM, and
[ADR 0025](0025-persist-monotonic-counters-as-the-only-exception-to-0018.md) allows monotonic counters as the one
thing the hub writes to flash.

## Decision

- **The `boost_duration_setting:` and `drying_duration_setting:` numbers are settings the hub keeps.** Each shows the
  length the user set, in minutes. It has no value until the user sets one, and then keeps it across reboots and
  firmware updates: it is saved through ESPHome's preferences when it changes and restored at boot. The hub never
  saves it otherwise.
- **A run started from Home Assistant lasts the set length.** Starting a boost or drying run is one queued request
  ([ADR 0143](0143-no-entity-runs-radio-work.md)): the hub writes the temporary state, reads it back, and when the
  dryer reports the run on, writes the set length to the run's time-left register through the reading's write row
  ([ADR 0110](0110-a-device-values-row-says-how-it-is-written-too.md)). A length above the maximum the dryer
  reported is not sent, and neither is one before the dryer has reported a maximum; such a run, and one started
  without a set length, lasts the maximum. Which reading a preset's run length
  comes from is a column of the profile's preset table, not a branch on the model.
- **Changing the number during a run also sets that run's time left.** While the dryer reports a run of that kind on,
  the hub queues the write; otherwise the value is only kept for the next run.
- **A run started on the panel is left alone.** It lasts the length set on the panel.
- **What the hub may persist** widens from ADR 0025's counters to: a monotonic counter (ADR 0025), or a setting the
  user makes in Home Assistant that the device has no readable place for and that the entity shows as its state.
  Devices, keys, node IDs and anything else that is configuration stay YAML-only.

## Consequences

- A user sets a run length once in Home Assistant, and every run started there lasts it, also after a reboot.
- There is a second kind of flash state, and it is visible: the number shows it, and setting the number changes it.
  Replacing the board loses it, and the runs then last the maximum until the user sets it again.
- Flash wear stays negligible: a value is saved only when the user changes it, and ESPHome's preferences batch the
  writes.
- A run started from Home Assistant with a set length costs one more write and read after its start.
- The `boost_duration:` and `drying_duration:` sensors keep showing the dryer's own register, the length of the last
  run.
- The write right after a start rests on writes made during a run. An ADELIS 2 M confirmed it: a boost and a drying run
  started from Home Assistant took the set 20 and 45 minutes, and its panel showed them (issue #202). It stays
  experimental on other dryers.

## Considered options

- **A YAML key for the length.** Needs no flash, but the length cannot be changed from Home Assistant without a
  rebuild, and the numbers would keep their old meaning (time left of the current run only).
- **A number kept in RAM, with a YAML default.** After every reboot or update the number would fall back without
  telling the user.
- **Writing the set length to runs started on the panel too.** It would override the length the user chose on the
  panel, up to a poll late.
