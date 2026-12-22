# ADR 0167: A device suggests its model and the YAML declares it

<!-- doxygen-label: adr0167 -->

**Status:** Accepted; amended by [ADR 0174](0174-a-product-row-may-raise-a-water-heaters-minimum-slot-total.md) · **Recorded:** 2026-12

Amends [ADR 0067](0067-a-model-below-the-subtype-for-products-that-share-a-wire-type.md): a model can
be recognised from what the device answers. The declaration in the YAML still decides.

## Context

[ADR 0067](0067-a-model-below-the-subtype-for-products-that-share-a-wire-type.md) gives products that
share a (type, subtype) their own model rows, and the user declares the model with `io_model:`. It
says that a model is never learned from the radio, because nothing in discovery tells the products
apart. The discovery answer indeed carries only the type, the subtype and the manufacturer.

A device says more when it is asked. The answer to `get_info1` (`0x54`, answered by `0x55`) can carry
a product number as text: a Somfy RS100 Solar io answered `5163341E02` (corpus
`somfy_rs100_probe_get_info1_sx1262`). It can also be empty: a VELUX window answered zeros (corpus
`velux_window_probe_metadata_replies`). Both answered without a challenge.

The hub also recognises one product already: at the first answered poll it reads two registers of a
`0x34/1` heater and warns when a towel dryer is declared as a radiator, or the reverse. A second
mechanism beside that check would answer the same question twice.

## Options considered

- **Set the model at runtime from the answer.** Rejected for the reason in ADR 0067: entities are
  created at codegen and traits are fixed at setup, before the device answers anything.
- **Give capabilities to a recognised product directly, without a model.** Rejected: the radio could
  then suggest what the YAML cannot declare, and capabilities would have two sources.
- **A separate check for product numbers beside the towel-dryer check.** Rejected: two places would
  decide which product a device is.
- **One product table and evidence rule that only suggest** (chosen).

## Decision

1. **The radio suggests, the YAML declares.** A recognised model appears in the suggested YAML block
   and in a warning when the declared model does not fit. It never changes an entity, a capability or
   a frame the hub sends.
2. **One product table and one evidence rule answer which product a device is.** Pairing runs the
   identity step after the key exchange, and a scan runs it once for each device that gets a block. A
   declared device is checked after boot: the hub asks a kind with a product number row for its number
   (except a kind with a register row, [ADR 0174](0174-a-product-row-may-raise-a-water-heaters-minimum-slot-total.md)),
   and a `0x34/1` heater has its registers read at its first answered poll, when it is known to listen.
   The towel-dryer check uses the same row and rule at every place.
3. **One product table in the device layer holds the evidence.** A row names the type, the subtype, the
   kind of evidence (a product number, a model name register, a register that holds a value), the
   pattern, the model, and the capture or public report it rests on. A test fails for a row without a
   source.
4. **A row leads to a model and to nothing else** (besides a water heater's minimum slot total,
   [ADR 0174](0174-a-product-row-may-raise-a-water-heaters-minimum-slot-total.md)). Capabilities come from the type table only. A product
   gets a model of its own only where its capabilities differ, and several products may lead to one
   model. A row may lead to the plain product of its (type, subtype), the one declared without
   `io_model:`, so that a product among models is recognised as itself: a number that matches such a row
   is a match, is not reported as unknown, suggests no `io_model:` and questions a declared one. The lookup
   tells "no row matched" from "the plain product", and the block of a device recognised as the plain
   product, like one with a suggested model, lists its own options once and no models.
5. **A pattern has its own length**, so a whole number and the beginning of one are both plain data.
   The RS100 Solar row matches the first seven characters, `5163341`. That length is unconfirmed: one
   capture shows one whole number.
6. **Only positive evidence questions a declared model.** Silence, an empty number and a number without
   a row change nothing and cause no warning. The towel dryer's mode register is the one exception,
   kept from ADR 0067: a device declared a towel dryer that answers the register without a value is
   told that it looks like a radiator.
7. **The step never fails its caller.** It asks only the types that have models or a row in the table,
   with few tries, inside the busy state of the pairing or the scan, never nested
   ([ADR 0141](0141-radio-work-is-never-nested-and-a-heater-write-is-a-queued-request.md)). Without a result the block is the one without a
   model.
8. **A number without a row is logged** with the request to report it. An empty one is not.
9. **The same step reads the device's stored name** for the `name:` of the block: at pairing always, in
   a scan for the devices that get a block. The name is escaped for YAML, and `My Device` stands in
   when there is none.

The RS100 Solar becomes a model of the awning type, with its sun sensor and battery level as a
capability. The options for them stay accepted on an awning without `io_model:`, so a config that uses
them stays valid; the suggested block offers them for the recognised model.

## Consequences

- The block of a recognised product can be pasted without looking up the model. A wrong match costs a
  wrong suggestion, which the user can see and change.
- Pairing and scan take longer: each device asked costs up to two more exchanges, and a device that does
  not answer costs their tries. A scan with many unknown devices is the slowest case.
- A kind with a product number row is asked once after boot (bounded by the run limit; not a kind with a
  register row, ADR 0174), also when most of its devices are plain: the water heaters of 51/0 are asked for the Calypso rows, so an Explorer V4, an
  electric water heater or another Calypso answers one extra request per boot.
- Only products with a capture or a public report are recognised. The table holds the RS100 Solar, the
  towel dryer and the two Atlantic Calypso V2 water heaters (one reference each). A heater of another
  type is not asked for its number after boot.
- A newly supported product needs one row, and a model only if its capabilities differ.
- Whether a product number stays the same over a product's revisions is not known, which is why an
  unknown number is asked for and never treated as a mismatch.
