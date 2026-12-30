# Contributing
<!-- doxygen-label: contributing -->

The most useful contributions to this project are hardware validation and real-world device
reports. If you have an IO-Homecontrol device or ESP32 LoRa board that is not yet covered here,
your testing results are valuable even when the outcome is "does not work yet".


## Hardware and device testing

- Test untested boards, radios, or device families and report whether pairing, commands, and
  status feedback worked.
- Confirm pin mappings for boards that are still marked as untested, or suggest corrected mappings
  when vendor documentation is incomplete or wrong.
- Report negative results too. A failed setup is still useful when it includes the board model,
  radio chip, wiring or pinout, YAML config, and logs.
- Changed a radio driver or a board package? [Hardware verification](hardware-verification.md) lists the
  checks to run on a real board for each chip and the co-processor, and what to put in the pull request.

## Reporting unsupported devices

A report is welcome whether the device worked or not. A clean failure is as useful as a success,
and so is a device that works and has no row in [Supported devices](supported-devices.md) yet:
that is how rows are added and move up. Open an issue here:
[GitHub Issues](https://github.com/laberning/home_io_control/issues).

### What to include

- **The device:** vendor, model, and the catalogue number if you have it. Say whether it was paired
  with another hub before.
- **What you tried:** Discover & Pair, key extraction, or one-way (1W) enrollment.
- **What happened:** paired and moves, paired but nothing moves, never found, and so on. If the
  device only partly works, say what works and what does not.
- **Your board and radio:** the board model, the radio chip and the full pin mapping, for example
  Heltec WiFi LoRa 32 V3 with `radio_type: sx1262`.
- **The Last Pairing Result sensor**, if pairing got that far. It carries the device type, the
  node ID and a machine-readable outcome: see
  [Diagnosing a failed pairing attempt](pairing.md#diagnosing-a-failed-pairing-attempt).
- **The raw values the log printed**, especially `io_device_id`, `io_device_type` and `io_subtype`,
  also when they are numbers such as `0x11`.
- **Your YAML** for `spi:`, `home_io_control:` and the affected entity, without the system key.
- **A log** of the attempt, captured as described next.

### Capturing a log

1. Enable debug and frame logging in your ESPHome config:

```yaml
esphome:
  build_flags:
    - -DIOHOME_FRAME_LOG

logger:
  level: DEBUG
```

   Do not silence the `home_io_control.frame` log tag (see
   [Tips and tricks](tips-and-tricks.md#quieting-frame-warnings-in-the-log)) in a log you attach to a
   report: its lines show why the hub ignored a frame.

2. Trigger the action that shows the problem. For a new device, put it into pairing mode, press
   Discover & Pair, and capture the log from the button press until the pairing flow finishes.
3. Attach the log as a file. Node IDs are not secret; a system key is.

A normal `-DIOHOME_FRAME_LOG` build never exposes your real system key: key-transfer (0x32)
payloads are always masked in frame logs (`[N bytes masked]`), and turning frame logging on
cannot disable that. It is still good practice not to paste pairing logs (commands
`0x31`/`0x32`/`0x33`) into a public issue unless they are what you are debugging.

If you would like your log to become a permanent regression fixture rather than a one-off
report, see the
[corpus README](https://github.com/laberning/home_io_control/blob/main/tests/corpus/README.md):
command and status logs can be contributed directly, and pairing logs go through
`ingest.py --rekey` first. Capturing the raw, unmasked `0x32` bytes for a re-keyed contribution
needs the opt-in `IOHOME_UNSAFE_LOG_KEY_MATERIAL` build flag; never use it for a bug-report log.

### Finding a device's address

A device you cannot pair or scan still shows its node ID on the air.

1. Set the log level to `DEBUG`.
2. Operate the device from the hub or remote that drives it today, and watch the hub's log.
3. Read the addresses from the `src=` and `dst=` of the logged frames. The device is the address
   that is neither your hub's `node_id` nor the controller you operated it from. A command from a
   vendor hub carries the device as `dst=`; the device's answer carries it as `src=`.

With `-DIOHOME_FRAME_LOG` each frame is also logged as raw bytes. Pairs three to five are the
destination and pairs six to eight are the sender: in `4B 20 30 E1 F2 C0 FF EE 03` the device is
`30E1F2` and the controller talking to it is `C0FFEE`.

## Writing documentation

Everything under `docs/` and the root `README.md` is plain GitHub-flavoured Markdown. The published
site is generated from it by `scripts/stage-docs.py`, which rewrites it into doxygen syntax at build
time — nothing doxygen-specific is ever committed, so what you write is what GitHub renders.

A new page needs two registrations, and no `Doxyfile` edit.

**A page label**, on a line of its own anywhere in the file. It becomes the page's URL on the site
(`my_page.html`), so a page can be moved or renamed without breaking external links. Labels are
unique across the whole site.

```markdown
# My page
<!-- doxygen-label: my_page -->
```

**A parent bullet**, in some other page's subpages block. GitHub renders this as an ordinary bullet
list; the site turns it into a nested tree.

```markdown
<!-- doxygen-subpages -->
- [My page](my-page.md)
<!-- /doxygen-subpages -->
```

Every page needs exactly one parent. `make docs-link-check` fails the build on a page that has
none, since an unparented page is published but unreachable from the sidebar.

Pictures live in `docs/images/` and are embedded with a relative link and a text that describes
them, `![The two boards stacked](images/feather_stack_top.jpg)`. The site copies pictures from that
folder only, and the link check rejects one placed anywhere else.

The project logo lives there too, as `logo-*.svg`: the icon on a teal tile (`logo-icon.svg`, and
`logo-icon-maskable.svg` with the extra margin a round crop needs), the bare house (`logo-mark.svg`)
and the house with the name (`logo-lockup.svg`). The `-dark` files are for dark backgrounds. The
name is set in Rubik and stored as outlines, so no file needs the font. `social-preview.png` is
the link-preview picture, rendered from `social-preview.svg`.

The first line of `README.md` is a heading that holds the logo as a `<picture>`, so GitHub shows
the variant that fits the reader's light or dark theme. The site build replaces that line with a
text heading made from the picture's `alt` text.

What catches people out:

- **Link pages, not repeated headings.** Doxygen numbers duplicate heading anchors site-wide, so a
  link to `other.md#see-also` resolves on GitHub and lands nowhere on the site. Deep links to
  headings that are unique are fine and encouraged — the same check enforces both.
- **Keep example fences flush left.** The tooling only recognises a fenced block when its opening
  and closing fences start at column 0. Indent one inside a list item and the checker reads its
  contents as real markers and links.

Run `make lint` before opening a pull request; it checks links, anchors, labels and parents, and
tells you exactly what is missing.

### Page structures

A page of a kind follows the order of its kind, so a reader who knows one page finds their way on
the next. Leave out a section that has nothing to say.

| Kind of page | Sections, in order |
|---|---|
| How-to, such as [Key extraction](key-extraction.md) | When to use this; What you need; the steps, numbered; What you should see; If it does not work; Limits; How it works; See also |
| Platform reference, such as [Water heaters](configuration/water-heater.md) | What the entity is, with one status line; the smallest entry; `## Configuration variables:`; Supported device types; Entities this creates; how the entity behaves; one section per feature; Full example; See also |
| Tutorial, [Getting started](getting-started.md) | What you get and how long it takes; Before you start; numbered steps, each with the result to expect; Check it works; Next steps |
| A section of [Troubleshooting](troubleshooting.md) | What you see, as its heading and as a row of the start table; the likely causes; what to do, in order; links to the pages that explain more |
| Tuning key, on [Radio tuning](configuration/tuning.md) | One line with the default, the range and when to change it; then what the key does and what has been observed |
| Device page | See [Adding a device page](#adding-a-device-page) |
| Board page | See [Adding a board](#adding-a-board) |

A fact has one home. Explain a topic on its home page, and give other pages one sentence and a
link. Do not state the size of a list the docs maintain ("the five routes"): the number goes stale
with the next entry.

### Terms

One name for each thing. `make lint` (`scripts/check-docs-terms.py`) fails on the spellings in the
last column of the protocol, key, key extraction, direction, route, vendor and "Other" rows and on
other casings of LilyGO; the hub, co-processor, device, remote, status and Heltec rows are kept by
review.

| Concept | Write | Not |
|---|---|---|
| The protocol | IO-Homecontrol | io-homecontrol or IO-homecontrol in prose |
| The ESP32 device | hub | controller, gateway (product names keep theirs) |
| The nRF board, its firmware, its protocol | co-processor, Kite, Bridle | the bridge |
| The key | system key | installation key, network key |
| Getting the key from a vendor hub | key extraction; "recover" for the 1W key only | key recovery, key retrieval |
| Direction | "one-way (1W)" and "two-way (2W)" at the first mention on a page, then 1W and 2W | bidirectional |
| What the hub controls | device; motor when it is one; node only in "node ID" | actuator as a synonym |
| A handset or wall switch | remote; sender only for sender events | transmitter |
| How a device gets onto the hub | route, by its name (Discover & Pair, key extraction, 1W enrollment) | Route A, B, C |
| Status | the words of the legend in [Supported devices](supported-devices.md): confirmed, partial, reported, traffic captured only, experimental, untested, unsupported | validated, verified, proven as synonyms of confirmed |
| Boards | "Heltec WiFi LoRa 32 V3" once on a page, then "Heltec V3"; LilyGO | Lilygo, LILYGO |
| Vendors and products | VELUX, TaHoma, "KLR 200" with a space | Velux, Tahoma, KLR200 |
| Other | Wi-Fi, Home Assistant, reflash, ready-to-paste block | WiFi outside a product name, re-flash, paste-ready |

Spelling is British (behaviour, colour, centre). Words that name something in the Home Assistant or
ESPHome UI keep the UI's spelling: Favorite Position, `enroll`, `color`.

### Adding a board

A board gets a row in [Supported boards](supported-boards.md), under the way a reader gets it, and its
pins on a page under `docs/boards/`. Boards that share their pins or their quirks share a page. A pin
block for a board with a package in `config/boards/` carries a `<!-- board-pinout: ... -->` marker, and
`make board-pinout-sync` compares the two.

| Section | What goes in it |
|---|---|
| Opening paragraph | What the board is, its radio, and whether it is confirmed, reported or untested |
| `## At a glance` | A table of facts a buyer compares: a rough price without a date, radio, display, case, antenna and its connector, power, flash. Leave out what you do not know |
| `## Strengths and drawbacks` | Two short lists. Only what was measured, reported or stated by the vendor. A matter of taste, such as having a display, belongs in the table above |
| `## What to order` | Only where a similar version exists that does not fit |
| `## Configuration`, or one section per version | The starter config, the pin block, and what each unusual key is for |
| Sections of the board's own | A display, a switch line, a supply pin: what to set and why |
| `## Evidence` | Who runs it with which devices, unless a section above says so |
| `## See also` | The board table and pages that explain more |

### Adding a device page

A device gets a page under `docs/devices/` when it has facts of its own that do not fit its row in
[Supported devices](supported-devices.md): a pairing gesture, a limit, a configuration that works,
evidence. A device that does not work yet gets a page too when the page saves the next owner an
evening: it says what was tried. A device that is set up exactly like another one stays a row that
links to that device's page.

Write the page for an owner who wants to use the product. Give it these sections, in this order.
Leave out a section that has nothing to say, and add one of the device's own where it needs it,
such as how the device appears on the radio.

| Section | What goes in it |
|---|---|
| Opening paragraph | What the product is, then the verdict: what the hub does with it, whether that is confirmed, reported or not working, and on how many units |
| `## Check that this is your product` | Only where a look-alike product does not work: how to tell them apart |
| `## What works` | A table of capabilities with ✅, ⚠️, 📣 or ❌ and one line each |
| `## What you need` | What the owner needs beyond the hub: a registered remote, a vendor hub, access to a button |
| A pairing section | Numbered steps on the device and on the hub. Name it after the device ("Pairing a radiator") so other pages can link to it. A key source uses "Getting the key from ..." |
| `## Configuration` | One complete entry that works, and what its keys are for |
| `## What you get in Home Assistant` | What the card or entity offers. Heaters: one or two sentences and a link to the device's kind in [Heaters and water heaters in Home Assistant](heating.md); the mode table lives there, once per kind |
| `## Limits` | What surprises an owner, one bullet each, with what to do about it |
| `## If it does not work` | Symptoms that are specific to this product, each with its fix |
| `## Help confirm this product` | Which report is missing, for a product that is reported or experimental |
| `## Evidence` | The issues, with the board and the number of units, and the corpus captures |
| `## See also` | The configuration page and related devices |

The opening gives the verdict and the number of units in one sentence; issue numbers and the
board and units of each report belong in Evidence. The other sections say what to do and what to
expect. Keep a status label (experimental, untested, reported) on everything that hardware
has not confirmed.

Register the page as above: a label `dev_<vendor>_<product>`, and a parent bullet in the "Device
pages" block of [Supported devices](supported-devices.md). Then shorten the device's row there to
one line: type, a status from the legend, the route, and a note of at most two sentences with a
link to the page. A device without a page of its own goes on a family page (the Somfy garage and
gate openers share one) and not into a long row.

## Adding a device reading

A reading is one value a device reports that Home Assistant shows as a sensor: an energy counter, an
occupancy flag, the minutes left of a run. The readings live in one table, so a new one is table rows
and, at most, one new decoder, never a new entity or new YAML code. The pieces are listed in the order
you meet them. The structure behind them is described in the
[Architecture overview](architecture_overview.md), the decisions in
[ADR 0099](adr/0099-scheduled-transfer-reads-use-one-session-and-a-queued-reader.md),
[ADR 0100](adr/0100-a-transfer-read-tells-an-accepted-request-without-an-answer-from-silence.md),
[ADR 0101](adr/0101-device-readings-are-one-named-table-with-sources-and-one-codec-vocabulary.md) and
[ADR 0102](adr/0102-a-device-without-a-main-entity-is-declared-by-a-sensor-entry-and-its-data-object-readings-run-on-a-schedule.md),
[ADR 0104](adr/0104-a-heaters-poll-reads-what-its-reading-rows-select.md),
[ADR 0105](adr/0105-every-device-value-write-is-judged-by-one-rule-per-register.md),
[ADR 0106](adr/0106-a-water-heaters-values-are-readings-of-the-same-table.md),
[ADR 0107](adr/0107-a-covers-periodic-readings-and-battery-state-are-reading-rows-on-one-schedule.md) and
[ADR 0110](adr/0110-a-device-values-row-says-how-it-is-written-too.md).

1. **Find where the value lives.** A heater reports it as a private register; some devices keep it in
   a data object. Read the objects with the [`read_object` probe](diagnostic-probes.md#reading-a-device-object).
   `read_object <index>:<offset>` reads an object from an offset, and `probe_sweep` walks the offsets
   of one object between two ends. Note the bytes of the value and what the device sends when it has
   none, and capture the exchange for the corpus (step 6).
2. **Add a transfer recipe** (data objects only). A row of `TRANSFER_RECIPES` in `device_transfer_tables.h`,
   behind the probe's rows, lists the opens that lead to the object, the offsets a read may open at
   and the most bytes accepted. Only what a recipe names can be opened, and nothing builds a write.
3. **Add the reading row.** An enumerator of `DeviceReading` and a row of the table in
   `device_readings.cpp`: its name, its source, when the hub reads it (`ReadingPoll`) and, for a
   reading an entity of the YAML asks for, the capability a device needs (a `DeviceFeature`). The value
   is kept in the device's reading store by reading, whichever the source is, so nothing else holds it. Code that writes a value uses `store_reading()`, `clear_reading()` and `mark_reading_absent()`; it never reaches into `IoDevice::reading_values`.
   For a data object the source is a `DataObjectSource`: the recipe, the offset, the byte range of the
   value in the data read and the codec. A reading two kinds share whose recipes differ names one
   recipe and a `recipe_override`: the capability the other kind has and that kind's recipe
   (`data_object_recipe()`). The other kinds are an `EventSource` (the answer to an event
   subscription: the event, its data length, the offset and form of the value and a factor to natural
   units), a `LimitationSource` (the answer to a limitation read) and a `StatusBatterySource` (the
   battery byte of a status reply). A reading read on a schedule (a data object, an event or a limitation)
   also says what its value becomes after repeated misses (`ReadingStale`): kept, as a counter is, or
   dropped, as a state is. Value shapes that exist are in `proto_value_codecs.h`;
   a counter that starts with a marker byte (`80` then a big-endian number, `81 FF FF` for "no value")
   is `MARKED_U16_BE`, and signed tenths of a degree behind the same marker are `MARKED_TENTHS_S16_BE`.
   One signed byte of whole units, with no byte meaning "no value", is `SIGNED_BYTE`.
   A new shape is one codec enumerator, one case in `decode_value()` and its test
   in `tests/proto/value_codecs_test.cpp`. A reading whose values have names (a level, a mode) gives the
   row a `value_name` function, which the entity that shows it publishes instead of the number;
   `reading_value_kind()` then says the reading is named, a flag when its codec is a flag, and a number
   otherwise. A named reading that a select writes by name also gives the row `value_for_name`, the inverse of
   `value_name`.

   **Poll policy.** A register row also says when the device's poll reads it, and the poll
   reads nothing else:

   | `ReadingPoll` | The poll reads it | Use it for |
   |---|---|---|
   | `EVERY_POLL` | Every poll; the first read that fails ends the poll | What the card shows |
   | `EVERY_POLL_MAY_MISS` | Every poll, after the readings above; a miss keeps the value and costs a read, not the poll | A setting the heater's own controller changes, a part a model may lack |
   | `ONCE_AFTER_BOOT` | Until it holds a value | A property that rarely changes |
   | `WHEN_ASKED` | Where an entity of the YAML asks for it, until the heater answers it empty | An opt-in reading |
   | `NOT_POLLED` | Never by the poll walk | A value a status reply, a programme rule or a write's read-back delivers |

   A row applies to a device by its capability, or, for a row without one, where the device's heating
   profile reads the register (`heating_profile_reads()`, from the profile's own fields); a device
   without a heating profile, such as a water heater, is selected by capability alone
   (`device_poll_reads()`). Within one policy the order of the rows is the order of the reads, so put
   a new row where its register belongs; the order of the phases is the controller's. A register that
   several rows are parts of is read once. A row read only while another register holds a value
   (`only_while`) is skipped, and its earlier value dropped, while it does not. A data-object, event or
   limitation reading ignores the policy and runs on its own schedule.
4. **Add the mirror row.** The same reading by name in `DEVICE_READINGS` in `device_tables.py`: its
   capability (`None` for a reading no key declares), its source (`register`, `derived`, `data_object`,
   `status`, `status_parameter`, `event`, `limitation` or `status_battery`), the platform that offers its
   key or companion (`climate`, `water_heater`, `sensor` or `cover`; the sync test derives it from the
   row's capability and source, and the heater's `energy:` and the water heater's are two rows on two
   platforms), the entity kind (`sensor`, `binary_sensor`, `switch` or `text_sensor`; it has to fit the
   row's value kind), the Home Assistant unit, device class and state class, and for a data object the
   default `update_interval_ms`, at least five minutes. An entity is declared one of two ways: by a YAML
   `key`, or as a companion that every device with the capability gets, with `companion` (the name suffix
   after the main entity's name), `companion_id` (the ID suffix) and, if it should start hidden,
   `disabled_by_default`; a row has a key or a companion, never both. A cover's reading has no capability: its
   `opt_in_key` is the key of the cover whose presence declares it (an event or limitation reading reads on the
   interval that key holds), and its companion is made when the key is set. Two readings of one platform may
   share a key when no kind has both capabilities (`occupancy:` is a radiator's presence register and a towel
   dryer's own sensor): the declared kind decides which reading the entity shows. An entry that is a model's
   row of a reading another entry names first says that reading in `reading`. The key, or the key of the entity
   that writes the reading, becomes a row of the table of optional keys by itself, and the error for a kind
   without the capability names the kinds that have it; nothing else is written. `tests/sync/device_features_sync_test.cpp`
   fails until both tables agree.
5. **Give the device kind the capability.** Add the `DeviceFeature` enumerator the reading names (when
   it is new), put it on the rows of the type table (`device_types.cpp`) that have it and add its
   name to `FEATURES` in `device_tables.py`. A kind that answers no status read also carries
   `NO_STATUS_READ`, so the hub never polls it for one. A kind that no table row names yet gets its
   row, and its row in the node type table of
   [Device types and manufacturers](device-types.md#node-types-and-subtypes), which
   `tests/sync/docs_node_type_table_sync_test.cpp` checks.
6. **Add the corpus capture.** Frames of the exchange that carries the value, with a provenance note,
   go under `tests/corpus/` as described in the
   [corpus README](https://github.com/laberning/home_io_control/blob/main/tests/corpus/README.md). A
   test in `tests/device/` decodes them with the new row.
7. **Write the docs.** A row for the device in [Supported devices](supported-devices.md), marked
   experimental until a capture or a reporter's hardware confirms the reading, and the reading key on
   the page of the device. A device that has no other entry is declared by a
   [`sensor:` entry](configuration/sensor.md).

A reading that comes from a register of a heater or a water heater has no recipe and no offset: its row
names the register (`DeviceRegister`). Name a new register enumerator after the value the register holds;
the Python mirror's `registers` field uses the same name. The register table in `device_heating.cpp` names
the register's family (the high byte of its number: `0x01` for a heater, `0x00` for a water heater), its
codec and its `name`. The `name` is the register's `DeviceRegister` enumerator in lower case (a sync test
checks it), the register's label in the log and, for a register the action offers, the stem of the function
name a user types in the `heating_control` action: `set_` + name for a writable register, `read_` + name for
a read-only one. The family also decides which devices the register is sent to (`device_takes_register()`).
A register that holds several facts in different bytes has no codec of its own: each fact is a reading whose
`RegisterSource` names a `part` (the first byte, the length and a codec, `ANY_NONZERO` for a flag that
is on when any byte of the slice is), and one read of the register stores them all. The rest is the
same. A reading that a status reply carries is never polled: the heating level, the status setpoint and a water heater's target
are a `StatusMainParameterSource`, and a functional parameter (FP9-FP16, the whole word or one two-bit
field of it) is a `StatusFunctionalParameterSource`.

A register that can be written has one rule, in the same row of `device_heating.cpp`: its codec and bound,
a `write_range` where it is a temperature, a `refuses` predicate where the register refuses a value its
codec holds (the mode register refuses the external-setpoint mode), and, for a register shown on a scale of
its own, the scale. Every caller asks `heating_write_accepts()` and states a range through
`heating_write_range()`; none keeps a bound or a list of its own
([ADR 0105](adr/0105-every-device-value-write-is-judged-by-one-rule-per-register.md)). A function the
`heating_control` action offers carries a label for its value in the same row, and the action finds it
by name. A function name that was retired stays in `DEPRECATED_HEATING_FUNCTIONS` while it still works
([ADR 0109](adr/0109-an-action-function-is-retired-in-two-stages.md)). A new value shape is an
`encode_value()` case beside the `decode_value()` one, with a test in `tests/proto/value_codecs_test.cpp`.

A row can also say how its value is written (`DeviceReadingRow::write`,
[ADR 0110](adr/0110-a-device-values-row-says-how-it-is-written-too.md)). Its target is one of three:
a `RegisterWrite` names the register, whose row judges and encodes the value; a `MainParameterWrite` sends the
value as the main parameter of an EXECUTE over the range of the row's own status source; a
`FunctionalParameterWrite` sends an EXECUTE that keeps the main parameter and sets one functional parameter to a
fixed word, the on word for a flag of 1 and the off word for 0. Three optional parts say more: a `guard` (another
reading equals a number or has bits set; a guard whose reading has been read and fails refuses the write, one not
read yet lets it try), a `before` (a fixed register write sent first; a failure is logged and the target is sent
anyway, and for a flag it goes with the on word only) and a `rounding` (what a value between the steps of a target
becomes: `EXACT`, the default, refuses it, `NEAREST`, `DOWN` and `UP` pick a step). Add a write side only where
the hub writes the value; the read side's form encodes it, so a range or a scale is stated once.
`plan_value_write()` turns a value into the write without sending anything, and
`HeaterController::write_value()` sends it and reads the row's read side again.

A register that holds a value followed by a limit of its own (`ValueCodec::FIRST_BYTE_OF_PAIR`, the durations of a towel
dryer) is written as the new value and the limit the device last reported. The limit is a reading of its own (a slice
of the same register), named in the row's `RegisterWrite::limit`; `plan_value_write()` refuses the write while the
device has reported none, and `HeaterController::send_heating_command()` never makes the byte up. A register that
counts the steps of a scale (`ValueCodec::SCALED_BYTE`) and starts its count elsewhere on another device names the two
readings of the device's own range in `RegisterWrite::scale_range`; `register_scale_shift()` puts the count on it, and a
write is refused while the device has reported no range that fits the scale. An entity that
writes a reading is the mirror entry's `setting_key` and `setting_entity` (`device_tables.py`), built by
`platform_common.py`: a number with a range, shown by `IOHomeHeaterSettingNumber` (the sync test checks the range
against `value_write_range()` of the row), a select for a named reading, shown by `IOHomeHeaterSettingSelect` (the
entry's `setting_options` are the names of the row's `value_name`, and the row's `value_for_name` gives the value
each one writes; the sync test checks both), or a switch for a 0/1 register, shown by `IOHomeHeaterSettingSwitch` (the
sync test checks the register is writable). A reading that only its setting entity shows has `"key": None`.

The rows that read a water heater's water temperature, mode, heating state, durations, energy and brand are gated by
the one member of the group `HOT_WATER_REGISTER_MAP`, so a model with other registers carries another member and its
poll reads none of the Calypso's registers and sends no status read unless one of its rows reads from a status reply.
A water heater model's modes are the names its mode row gives its values (`value_name`): the card offers the
ESPHome mode each name maps to (`WATER_HEATER_MODE_MAP` in `platform_water_heater.cpp`) and no other, and a write
of a value the row does not name is refused (`ValueWriteRefusal::UNNAMED`). An electric storage heater's row names
`auto` and `manual electric`, so its card offers `eco` and `electric`.
The row of the capability word (FP15) is gated by `HOT_WATER_OPERATING_MODE_WORD`, a plain capability outside the
groups: the guards of the operating-mode word's boost and away writes read FP15, so every model that switches either
through that word carries it, whatever its boost and away members are.

A water heater model chooses how boost and away are written by its member of the capability groups
`HOT_WATER_BOOST` and `HOT_WATER_AWAY`. A model that switches them with an operating-mode word has rows with a
`FunctionalParameterWrite`, a guard on the capability bits it reports and a `before` that writes the duration. A
model that keeps each as a flag register has rows whose source is that register and whose write is a
`RegisterWrite` of it; the register's row in `device_heating.cpp` holds the codec, `BINARY` for a flag. In both
cases the entity shows what the read-back says, and `HeaterController::write_value()` names no register and no word
for boost and away.

A target that takes only steps is a register whose codec is `SCALED_BYTE`: one byte that counts steps, with the
knots that map each count to degrees. The row of the target reads the register that holds the temperature, writes
the count register with a `RegisterWrite`, and may carry a `guard` (a target that is written in manual mode only
guards on the mode reading) and a `rounding`. The steps of a register target are the knots of its scale; a
main-parameter target takes a `step` of its own in the rounding. The card follows the row: its range is the first
to the last step, and its step is the distance of the steps (`value_write_step()`), or 1 °C for a target that takes
any value. A heater whose readings are all registers is polled without a status read: the poll asks for one only
when a row the device selects reads from a status reply (`device_has_status_reading()`).

A water heater model with a target range of its own is one more row of the reading `HOT_WATER_TARGET`, not
new controller or card code:

1. Add a member to the capability group `HOT_WATER_TARGET` in `device_features.h`: a `DeviceFeature`
   enumerator such as `HOT_WATER_TARGET_20_70`, its entry in the group's members, and its name in `FEATURES` in
   `device_tables.py`.
2. Add the row to `device_readings.cpp`, after the Calypso's: a name of its own (such as
   `hot_water_target_20_70`), a `StatusMainParameterSource` with the model's `range`, the member as its capability
   and `ValueWrite{MainParameterWrite{}}`. Mirror it in `DEVICE_READINGS` in `device_tables.py` under that name in
   capitals, with the member as its `feature`.
3. Give the model's row in the type table (`device_types.cpp`) `WATER_HEATER` and that member, and its
   mirror entry in `DEVICE_FEATURES`. Every kind with `WATER_HEATER` carries exactly one member of the group,
   and the rows of a reading with several rows are gated by members of one group; the group test in
   `tests/device/device_value_write_test.cpp` fails otherwise.
4. Pin the range with the model's captured status replies: the test decodes the captured main parameters and
   encodes one target with the new row, as that file does with a test row.

The device's card range, the status decode and the target write follow the selected row. A status parameter
field that reads on when it equals a given value (`FIELD_EQUALS`) takes the value from its row, so a model that
reports boost as another field value is a row too.

The write side is tested on rows the production table does not have: `ScopedReadingTable` and
`ScopedRegisterTable` replace the reading and register tables for the length of a test (the hub follows the
reading table too, so a hub test of a data-object row uses the same scope), so a model no hardware has
confirmed can still be tested through the real controller (`tests/support/stepped_water_heater_rows.h` is such a
shape, used by `tests/hub/heater_controller_stepped_test.cpp` and `tests/device/value_write_side_test.cpp`).

Tests sit on the lowest stage that fits. The codec and the lookup are tested without a radio. The
schedule and the value store are tested on the hub with a reading table and recipe table of the test's
own (`tests/hub/hub_device_reading_test.cpp` shows how), so they do not move when a production row changes; the
Atlantic heat pump's energy counters are the production data-object readings, and the event, limitation and status
readings of a cover have production rows.

## Adding a unit with zones

A unit with several heating or cooling zones is one entry with a `zones:` list, and a reading is addressed by the
reading and the zone (`ReadingRef`), so a zone needs no readings, keys or entity code of its own
([ADR 0176](adr/0176-a-unit-with-zones-lists-them-in-one-entry-and-a-reading-is-addressed-by-its-zone.md)). A kind
gets zones in these places:

1. **The zone limit.** Set `max_zone` in the kind's row of `device_types.cpp` to the highest zone that hardware has
   answered for, and the same number in `ZONE_LIMITS` of `device_tables.py`.
2. **The rows.** A reading each zone has a value of its own of gets `.scope = ReadingScope::ZONE` in
   `device_readings.cpp` and `"zoned": True` in the mirror. A reading of the whole unit gets neither.
3. **The distance between two zones.** Give `zone_distance` to the row's `DataObjectSource`, to its
   `TransferEntryWrite` and, as `"zone_distance"`, to the mirror: zone `n` is at the entry of zone 1 plus `n - 1`
   distances. Leave it out where the entry of a further zone is not known; the key is then accepted in zone 1 only.
4. **The entries.** A computed entry still has to be one the hub may touch: list every read offset in the recipe's
   offsets (`device_transfer_tables.h`), and every entry the hub may write in `TRANSFER_WRITE_ENTRIES`. A write of a
   zone whose entry is not listed is refused.
5. **A table, where the unit has one.** Some units also keep one value of all their zones in one table, such as
   every room's temperature. Give the row's `DataObjectSource` a `table` when a unit has more than two zones and its
   table holds the values its single entries hold: one read of the table then fills every zone, where single entries
   take one read for each. A unit serves one transfer at a time and its thermostats use the same transport. Keep single
   reads for a unit with one or two zones that already uses them
   ([ADR 0177](adr/0177-one-read-of-a-table-fills-a-reading-of-every-zone.md)).

   The table needs its offset, the first byte of zone 1 and the bytes from one zone to the next. The bytes ahead of
   zone 1 count for every zone, such as the value marker of the Atlantic table `80 00 BE 00 D5` with two zones.
   List the table's offset in the recipe and let its `max_bytes` reach the last zone (33 bytes are two blocks). A
   recipe can also set `block_gap_ms`, the pause before each block request and the close, for a unit measured to
   answer sooner than the default. The row's `offset` and `zone_distance` stay: a read after a write reads the single
   entry of the written zone.
6. **Tests.** `tests/sync/device_features_sync_test.cpp` compares the rows and the limits with the mirror, and
   `tests/device/device_readings_test.cpp` checks that every zone of every kind has an allowed read entry.

The `climate:` key of a zone is a row of its own in `optional_keys.py`. It is accepted in zone 1 only until that row
says `further_zones=True`, which needs a distance for every reading the card shows or writes.

The guard, the run length and the read-backs of a write follow the zone of the write when their reading belongs to a
zone. A suggested YAML offers the zones of the kind without further code.

### A unit whose commands wait

A unit with a thermostat in every room keeps its data transport busy. A kind with the capability
`COMMANDS_WAIT_FOR_TRANSPORT` has its writes wait for it instead of refusing them
([ADR 0178](adr/0178-a-command-to-a-unit-with-busy-thermostats-waits-in-the-queue-and-is-tried-again.md)). The Zone
Control, the Atlantic heat pump and the Atlantic boiler have it, and the behaviour is tested on one boiler only.

- A write waits in the operation queue until no foreign transfer frame was heard for 1.5 s. A unit that answers busy
  is asked again. If the unit is still busy after 10 s, the step is reported as not sent, with one warning. A read of
  the hub itself does not end the wait.
- A step whose value went out is never sent again. Scheduled reads keep their 15 s.
- The read-back uses the short time. `read_back_tries` of the `TransferWriteEntry` says how often it may read until a
  value arrives, at most four times.

The rule is in `decisions_transport.h`; `tests/hub/hub_command_wait_test.cpp` shows the sequence on a test unit.

## Adding an optional YAML key

An optional key of a device-bound platform (a switch, a number, a setting such as `sync_clock:`) is one row
of the table of optional keys, `optional_keys.py`, next to `device_tables.py`; neither imports ESPHome, so a script on
the host can read them. The row names the platform, the key, an example value, whether a suggested YAML shows the key
as an active line or as a comment, and one condition: the capabilities the kind needs (any of them), one it must not
have, whether the entry has to declare `io_device_type` at all, and the values the condition applies to (`sync_clock:`
only when it is `true`). Validation reads the row through `validate_optional_keys()`, which the platform's schema
runs, and the error for a kind that cannot use the key names the kinds that have the capability, worked out from
`DEVICE_FEATURES`. A key with no condition is allowed on every device of its platform.

1. **A reading's key needs no row.** Its rows come from `DEVICE_READINGS`: the key, the key of the entity that
   writes it and an `opt_in_key`. A reading can narrow where a suggested YAML offers its key with `offer`
   (`"never"`, `"low_power"` or a capability name such as `"RAIN_OVERRIDE"`); it never widens what validation allows.
2. **Any other key is a row in `_HAND_ROWS`.** Give it a `remove_hint` when the message should tell the user to drop
   the key instead of listing kinds (a restriction, or a capability that most kinds have).
3. **Settle the line the block prints.** `hub_note` adds a short remark at the end of the line (`needs time_id: on the
   hub`). A row is an active line (`SHOWN_ACTIVE`) only when it states what the hub knows about the device. Everything
   else is a comment; each line must be valid YAML once its `# ` is removed.
4. **Regenerate the C++ side.** Run `make optional-keys-gen` (`scripts/generate-optional-keys.py`): it writes
   `components/home_io_control/device_optional_keys.h`, which the builder of the printed block reads, and
   `tests/device/offered_keys.txt`, the record the C++ tests compare with. `make lint` runs the script with `--check`
   and fails when either file is out of date.
5. **Keep what the table cannot say where it is.** Keys that exclude each other, the range of a value and checks that
   need the whole configuration stay in the platform or in `final_validation.py`.
6. **Record what the key accepts.** `tests/python/optional_key_acceptance.txt` lists, for every key, the kinds it
   passes on. `make py-test` prints the lines that differ from it. Check them against what the key is meant to
   accept, copy them in, and say so in the change. A key whose value is not an entity block also gets its test values
   in `ACCEPTANCE_VALUES` (`tests/python/run_tests.py`).
   `every_optional_key_of_a_platform_schema_is_a_row_of_the_table_or_a_general_key` fails for a schema key that is
   neither a row nor a general key with a reason.

The decision is in [ADR 0166](adr/0166-optional-yaml-keys-are-one-table-that-validation-and-the-suggested-yaml-read.md).

## Pull requests

Pull requests for fixes, tests, documentation, and targeted improvements are welcome.

For larger features, new platform support, or broader architectural changes, please open an issue
first to check whether the work aligns with the current direction of the project. That helps avoid
spending time on changes that are unlikely to be merged and makes it easier to agree on scope
before implementation.

## See also

- [Development setup](development-setup.md) — the toolchain, test targets and flash commands
- [Hardware verification](hardware-verification.md) — the bench checks per chip and for the co-processor
- [Supported devices](supported-devices.md) — the matrix your device report feeds
- [Architecture overview](architecture_overview.md) — how the component is put together, and the
  decision records behind it
