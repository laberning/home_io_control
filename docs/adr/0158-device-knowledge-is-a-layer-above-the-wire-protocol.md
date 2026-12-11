# ADR 0158: Device knowledge is a layer above the wire protocol

<!-- doxygen-label: adr0158 -->

**Status:** Accepted · **Recorded:** 2026-12

## Context

The files under the `proto_` prefix hold two different things. One half is the wire protocol: the frame
container, the crypto, the command builders, the codecs of replies, the timing and the constants a frame
is made of. The other half is knowledge about devices: the type table and its capabilities, the device
record, the readings a device offers, the heating and hot water registers and profiles, the heater
clock, and the tables that say which objects a transfer may read or write.

The two halves included each other. A command builder pulled in the device record and the heating
profiles, because the values a frame carries (the main parameter of a named position or a heating
level) were defined next to the device tables that use them; the reply codecs pulled in the device
record to decode a discovery answer into one. The
transfer tables sat among the wire constants, and a transfer builder took its allowlist from them by
default. So a change to a device table rebuilt the frame code, a test of a builder compiled the type
table, and nothing stopped a builder from deciding by device type what the type table should decide.

## Decision

1. **The wire protocol includes no device knowledge.** Frames, crypto, builders, codecs, timing and wire
   constants reach none of the device knowledge headers, directly or through another header.
2. **Device knowledge includes the wire protocol.** It builds on the frame container, the constants and
   the builders.
3. **What a frame carries is wire protocol; which device takes it is device knowledge.** The values of a
   main parameter (open, closed, stop, the named positions, a heating level, the prefix of a setpoint
   alias), the packed type and subtype of a discovery answer and the execution state of a reply are
   encodings, and live with the wire protocol (`proto_main_parameters.h`, `proto_codecs.h`, `proto_constants.h`). The table that says
   which device kind accepts which named position stays device knowledge and names those values.
4. **The device kinds are plain vocabulary of the wire protocol.** `proto_device_kinds.h` holds the
   enumerations both halves name (a node type, a device class). It also declares the lookups that name
   a kind and say whether a node type is known. Their definitions read the type table, and two decodes
   of the wire protocol call them: the one that reads the device type out of a broadcast address, and
   the one that labels the target of a one-way frame. That reach exists at link time only, so the
   include check does not see it. It is the one exception to point 1.
5. **A builder never looks a device up.** Where it needs a fact about one device, its caller passes a
   flag, a number or a span. The allowlist of a transfer builder is always passed; it has no default.
6. **Decoding an answer into a device record is device knowledge.** The discovery answer's decode lives
   with the device model.
7. **The include check enforces it.** `scripts/check-include-graph.py` lists the device knowledge
   headers and fails when a `proto_*` file outside that list reaches one, with the include chain in the
   message.

## Consequences

- A change to the type table, a profile or a transfer table no longer rebuilds the frame and crypto
  code, and a test of a builder needs no device table.
- The decision "what can this device do" has one home, the type table (ADR 0059); the wire protocol
  cannot grow a second one.
- A caller of a transfer builder states which objects it allows, so the allowlist in force is visible at
  the call.
- The rule is one more list to keep in the checker: a new device knowledge header is added to it in the
  same change.
- The two halves still share the `proto_` prefix; the check, not the file name, tells them apart.

## Considered options

- **An exception that lets the builders include the device record.** Rejected: no builder needs more
  than a few plain values of it, and the exception would let the table lookups back in.
- **A convention without a check.** Rejected: the includes crossed both ways while the convention was
  unwritten, and the include graph already enforces the other layer rules.
