# ADR 0166: Optional YAML keys are one table that validation and the suggested YAML read

<!-- doxygen-label: adr0166 -->

**Status:** Accepted, extends [ADR 0059](0059-device-capabilities-come-from-the-type-table.md) (the table says which key
needs which capability) and [ADR 0098](0098-device-capabilities-are-a-named-set.md) (a second table shared by both
languages, generated instead of mirrored) · **Recorded:** 2026-12

## Context

Which optional YAML key works on which device kind is known in several places: the readings' rows name a key and its
capability, hand-written validators check the other keys, and sentences in the error messages repeat which kinds have a
capability. The YAML block the hub prints after a pairing or a scan knows none of it. It shows how to declare the
device, and an owner finds the optional sensors and settings only by reading the docs.

A complete block needs the same knowledge in the firmware. The capability table is kept in C++ and mirrored by hand in
Python, with a sync test. A hand-written copy of every optional key would be one more mirror to keep.

## Options considered

- **A second mirror with a sync test.** Rejected: example values and conditions would be written twice, and a new key
  would need both.
- **Hand the table over as generated code when a firmware is built.** Rejected: host tests would never see the real
  table, so a wrong capability name would show up in a firmware build only.
- **Write the table in C++ and read it from Python.** Rejected: the checks run in Python, before anything is compiled.
- **Write it in Python and commit a generated C++ header** (chosen).

## Decision

1. **One row per optional key.** It names the platform, the key, an example value, whether the suggested YAML shows it
   as an active line or as a comment, and its condition. Rows of readings come from the readings' table and are not
   written again.
2. **One condition, used twice.** It can require a capability, forbid one, look at the key's presence or its value,
   refuse a kind that is not declared, and ask for a device that reports low power. Validation and the suggested YAML
   read the same condition.
3. **"Offered" is never wider than "allowed".** A row may narrow when the suggested YAML shows the key, for a key that is
   accepted on every device of a platform but useful on few. It cannot show a key that validation refuses.
4. **The tables live in a Python module without ESPHome imports**, so a script on the host can read them. The codegen
   gets them through `hub_validators.py`, as before.
5. **The C++ side is a generated header that is committed.** A script writes it, `make lint` writes it again and
   compares, and nobody edits it. The header names capabilities by their C++ enumerators, so a wrong name fails the host
   build. The same script writes a record of what every kind and model is offered, which the tests compare with the C++
   side, so a change of the offer shows in review. A row may be offered more narrowly than it is allowed: never, or only
   to a kind with a named capability.
6. **Messages are derived.** Which kinds have a capability is worked out from the capability table, not written as a
   sentence.
7. **What stays outside:** keys that exclude each other, checks of a value's range, and checks that need the whole
   configuration.

## Consequences

- A new optional key is one row and one run of the script. The check, the message and the suggested YAML follow.
- A test fails when a platform has an optional key that is neither in the table nor on the list of general keys.
- The hand-written mirrors that exist keep their sync tests. A generated header is the pattern for tables whose source
  is Python; the capability table's source stays C++.
- The suggested YAML costs flash for its lines on every board.
