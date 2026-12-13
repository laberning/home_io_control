# Enrolling the hub as a 1W remote
<!-- doxygen-label: oneway_enrollment -->

A one-way (1W) device obeys only the remotes it has been taught. Enrollment teaches it the hub: the
hub joins the device as one more remote and then sends open, close and stop. Nothing replies, so
the hub never learns the device's position.

## When to use this

- **The device takes only 1W commands**, such as a VELUX interior blind behind a KLI wall switch.
- **The device never answers Discover & Pair** while its remote still drives it.
- **You want to leave a device on its vendor hub** and still send it commands.

Try the two-way route first when the device may support it: a two-way device reports its position.
Several VELUX products behind a KLI wall switch pair two-way after a Gear press; their rows in
[Supported devices](supported-devices.md#velux) say which.

## What you need

- A remote or wall switch that already drives the device.
- An identity for the hub in the `oneway_controllers:` block, with `manufacturer:` and
  `enrollment: true`. One identity per device you want to control separately: a 1W command reaches
  every device that has enrolled the identity.

```yaml
home_io_control:
  # ... radio pins, node_id, system_key ...
  oneway_controllers:
    - id: patio_awning
      io_device_type: vertical_exterior_awning   # what the device is
      manufacturer: somfy                        # somfy or velux
      enrollment: true                           # creates the "Enroll 1W Controller" button
      commands: [open, close, stop]
```

[Sending 1W commands](configuration/oneway-transmit.md) documents every key of an identity.

## Before you press anything

- **Only one device may be in its learn mode.** The enrollment reaches every device in range that
  listens for it, so a second device in learn mode is taught too. If one remote drives several
  devices, power the others down, or use a remote that drives only this one.
- **Do not press Enroll for an identity the device already knows.** On a Somfy Izymo a press for a
  known identity removes it. To enroll again, give the identity a new address (a new `node_id:`,
  or a new `id:` when the address is derived) and enroll that.
- **On a VELUX wall switch, never press Pair after Gear.** Gear followed by Pair deletes every
  product from that wall switch. Pair is the button of a new control; the hub's Enroll button
  takes its place.
- **Pressing Enroll with `manufacturer: velux` can move the product.** The gesture ends with a STOP
  and a DOWN command.

## Steps for a Somfy device

1. Put the device into its learn mode: a 2 second press of the device's PROG button. When that
   button is out of reach, hold PROG on a remote already registered to the device for about
   2 seconds and let go at the first jog, as for
   [Discover & Pair](pairing.md#discover--pair).
2. Press **Enroll 1W Controller** on the hub
   ([where the buttons are](getting-started.md#where-the-buttons-are)) soon after the device
   confirms its learn mode. One short press; the order matters, device first and hub second.
3. Test with the identity's Open, Close and Stop buttons.

## Steps for a VELUX product

1. Set the identity's `enrollment_classes:` if the product is an interior blind;
   [Finding your enrollment classes](#finding-your-enrollment-classes) shows how. Exterior shading
   runs on the default. Set `low_power: true` for a solar or battery product.
2. Move the product to a partly open position, so that a movement at the end is visible.
3. On a wall switch that already drives the product, press the **Gear** button for about
   1 second.
4. Wait for the product's ready sequence to finish. On a shutter it can take half a minute: the
   product may travel to about 10 % closed, jog back and forth several times, and return to where
   it started.
5. Press **Enroll 1W Controller** on the hub right away. How long the product stays open for
   registration is not measured.
6. Test with the identity's Open, Close and Stop buttons.

```yaml
oneway_controllers:
  # Exterior shading behind a KLI 310/313, mains-powered (e.g. an SML roller shutter)
  - id: velux_shutter
    io_device_type: roller_shutter
    manufacturer: velux
    execute_broadcast: all
    enrollment: true
    commands: [open, close, stop]
  # Interior blind behind a KLI 312, solar-powered
  - id: velux_blind
    io_device_type: interior_venetian_blind
    manufacturer: velux
    execute_broadcast: all
    enrollment: true
    enrollment_classes: [vertical_interior_blind, interior_venetian_blind]
    low_power: true
    commands: [open, close, stop]
```

If the wall switch drives several products, every product that jogs is open for registration at
the same time. A real KLI remote registers in each of them; for the hub this is not confirmed, so
assume it registers in each too. An identity registered in two products moves both. For
covers you want to control separately, use one identity per product and press Gear on a control
that drives only that product.

### Finding your enrollment classes

The existing wall switch tells you. Set the log level to `DEBUG`, press Gear on it, and look for
its `0x2E` lines:

```
rx 1W remote 084374 dst-class=vertical_interior_blind: DISCOVER_ALT_REQ(0x2E) ...
rx 1W remote 084374 dst-class=interior_venetian_blind: DISCOVER_ALT_REQ(0x2E) ...
```

Set `enrollment_classes:` to the classes those lines name, here
`[vertical_interior_blind, interior_venetian_blind]`. If they are `roller_shutter`,
`vertical_exterior_awning` and `dual_roller_shutter`, the default fits and you leave the key unset.
The build warns when a VELUX interior-blind identity enrolls with the default classes.

## What you should see

- **Somfy:** the identity's buttons move the device.
- **VELUX:** the product moves at the end of the gesture. Most move down; a VELUX SSS solar awning
  moved up (issue #74). No movement means nothing registered, unless the product was fully closed.
- The identity's **Last 1W Command** sensor shows each command the hub sent. It never shows that a
  device acted, because nothing replies.

The remotes and wall switches the device already knows keep working: enrollment adds the hub and
removes nothing.

## If it does not work

- **VELUX: check the enrollment classes first**, then that Gear made the product run its ready
  sequence and that you pressed Enroll once it had finished.
- **A solar or battery product needs `low_power: true`.** A mains product needs nothing.
- **Somfy: check the order.** The device first, then one press on the hub.
- **The hub's `system_key` changed since you enrolled.** An identity without a `system_key:` of its
  own signs with the hub's key, so a new hub key, for example after key extraction, silences every
  such identity. Give the identity the old key as its `system_key:`, or enroll again under a new
  address (issue #74).
- **Commands still do nothing:** [1W commands do nothing](troubleshooting.md#1w-commands-do-nothing).

## Limits

- **No position feedback.** A cover for the identity shows a position only from the travel times
  you give it: [A cover for the identity](configuration/oneway-transmit.md#a-cover-for-the-identity).
- **Confirmed on these devices:** a mains VELUX SML roller shutter (SX1276, default classes) and
  VELUX interior blinds behind a KLI 312 (SX1262, `low_power: true`), both in issue #74, and Somfy
  devices on the bench. How a VELUX product handles an identity it already knows is not confirmed.
- **Removing the hub again** needs the device's learn mode too:
  [Un-enrolling without re-enrolling](configuration/oneway-transmit.md#un-enrolling-without-re-enrolling).

## When you are done

Remove `enrollment: true` from the identity and reflash. The commands keep working; the Enroll
button goes away.

## See also

- [Sending 1W commands](configuration/oneway-transmit.md): every key, the cover and light for an identity, tilt, numeric positions
- [Linked remotes and sender events](configuration/remotes.md): following the presses of the device's own remote
- [Pairing](pairing.md): the two-way routes
