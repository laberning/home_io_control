# ADR 0150: The hub updates its Bridle co-processor through the loader

<!-- doxygen-label: adr0150 -->

**Status:** Accepted · **Recorded:** 2026-12

## Context

A Bridle co-processor runs its own firmware. Replacing that firmware needed a USB cable and a drive to drag a
file onto. Bridle 0.11 defines a loader stage that stays on the board next to the application: `enter_loader` reboots into
it, `fw_begin`, `fw_data` and `fw_end` transfer and verify an image, and the loader starts the new application. The
loader's `ready`, its messages and its error answers are fixed for every protocol version, and so is `enter_loader`
itself. While the protocol is 0.y, the hub accepts a co-processor only at its own minor version, so a co-processor flashed with
another version is refused at the handshake. Everything after `proto_minor` in an application's `ready` (capabilities,
the `loader_link` entry) may differ between versions.

## Decision

- **The hub carries the image.** An optional `coprocessor_firmware_update:` block names the board and either a Kite release tag
  or a local `.image` file. The build downloads the board's image from the release, checks it against the release's
  `SHA256SUMS`, checks the image header (magic, length, SHA-256 of the application, board) and embeds it. The board name
  is derived from the PlatformIO environment name by one tested function; it equals the `board` the firmware reports in its
  `ready`. The download and its cache are shared with the LR1121 image fetch.
- **The driver offers the update as a capability.** `RadioDriver::firmware_info()` and `update_firmware()` are chip
  neutral; only `RadioBridle` overrides them. The update is one blocking operation over the one transmit path, one
  command awaiting its reply, a lost reply sent again (three times), the watchdog fed, and nothing traced. Its rules are
  pure functions (`radio_bridle_update.h`). A failure after the loader was entered leaves the co-processor in the loader, and
  starting again resumes from `fw_begin`; the hub never resumes a transfer. Every wait for a `ready` (after
  `enter_loader` and after `fw_end`) sends `hello` after 2 s without one and again every 2 s until the wait's limit, because a
  loader's or an application's boot `ready` is sent once and a noise byte can spoil it (Bridle 0.12, §8.1); the `ready` that
  answers a `hello` continues the update like the boot `ready`.
- **The update works across a refused version.** When the handshake refuses the application's version, the hub keeps the
  driver with the radio down and still offers the update. It sends `enter_loader` without reading the application's
  capabilities or `loader_link`, which are not fixed across versions, and talks only to the loader. A firmware without a
  loader answers with an error (`unknown_type` or `unsupported`), and the hub reports that the co-processor needs one install over
  USB.
- **Refused images.** The build refuses an image whose application reports a protocol version the hub would refuse
  afterwards, because that leaves a co-processor the hub cannot use; the hub's protocol is read from the same generated header
  the C++ driver compiles with. The driver repeats the check at update time as a safety net. It also refuses an image for another board, from the
  application's stated board or the loader's; the loader checks again (`wrong_board`).
- **The controls.** The update button needs two presses within 15 seconds and is ignored while radio work runs. A text
  sensor shows the running version and whether the carried image differs. The result of this update and of the LR1121
  update leaves through `HubEvents` as an action result, from one helper in the hub (`update_coprocessor_firmware`,
  `update_lr1121_firmware`).
- **An unusable radio is reported like a failed one.** A co-processor in its loader without firmware, or with a refused
  version, is reported as a failed radio through the driver's failure state, with a reason that names the fix. The state is
  cleared when an acceptable application starts.

## Consequences

- A co-processor with a loader is updated without a cable, from a version the hub refuses as well as from one it accepts.
- A co-processor without a loader needs one USB install, after which the update works.
- The hub's firmware grows by the size of the carried image (the application of one board).
- A new protocol version of the loader messages is a new decision; the loader part is fixed while the protocol is 0.y.
