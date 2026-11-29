# Lights, locks and switches
<!-- doxygen-label: cfg_light_lock_switch -->

Three platforms that share their configuration with the cover and differ only in what they control.
The keys every entity platform shares — `name`, `io_device_id`, `io_device_type`, `io_subtype`,
`status_poll_interval`, `low_power`, `linked_remotes`, `home_io_control_id` — are documented in
[the configuration reference](index.md), along with the seven diagnostic companion entities each of
these platforms generates.

A command to a light, lock or switch carries the main parameter only (the short execute frame), because
these devices have no speed to choose. They take no `travel_speed:` or `silent:` key. When a device answers
a command with a non-zero result code, such as one that says a parameter is unknown, the hub logs a warning
the first time the device answers with that code in a boot and a DEBUG line each time after. Result code 10 is
the exception on every platform: it says the device ran the command with a value it adjusted, so it is
logged at DEBUG only.

## Lights

For a light that only listens for a remote (a one-way identity), see
[A light for the identity](oneway-transmit.md#a-light-for-the-identity). The rest of this section covers the
two-way light platform.

Use the light platform for IO-Homecontrol light devices. It defaults to binary on/off; set
`dimmable: true` for brightness control on devices that support intermediate positions.

Light control is hardware-validated on a Somfy Izymo dimmer, in binary mode and for intermediate
brightness alike.

```yaml
light:
  - platform: home_io_control
    id: garden_light
    name: "Garden Light"
    io_device_id: "D15C05"

  - platform: home_io_control
    id: dimmable_light
    name: "Dimmable Light"
    io_device_id: "D15C06"
    dimmable: true
```

### Configuration variables:

- `io_device_type` (Optional): Use the named value `light` when known, or a raw integer such as `0x06` if you are working from a pairing log that reports a not-yet-exposed alias.
- `dimmable` (Optional, default `false`): Expose brightness control (`ColorMode::BRIGHTNESS`) instead of on/off only. The protocol has no machine-readable signal for whether a given light device actually supports intermediate positions, so this is an explicit opt-in — leave it unset for binary-only devices. A light declared with `io_subtype: 58` is on/off only (VELUX KLF 200 API specification, Appendix 2), so config validation rejects `dimmable: true` on it and tells you to remove the key. Brightness is applied instantly (no client-side fade) by default, since ESPHome's default 1 s transition would otherwise send a stream of superseding radio commands over the device's round trip; override `default_transition_length` in YAML if you want a fade anyway. A transition sends only its end value to the device as one command, and the light shows the device's level again once that has been sent.
- All standard options from the ESPHome light schema also apply.

### Notes

- Known non-light device families are rejected once the device type is known.

## Locks

Use the lock platform for IO-Homecontrol lock devices that should appear in Home Assistant as
native ESPHome locks.

> [!NOTE]
> This platform is untested: no report from a real IO-Homecontrol lock exists, so treat its
> behaviour as unproven and report what you find.

```yaml
lock:
  - platform: home_io_control
    id: front_door_lock
    name: "Front Door Lock"
    io_device_id: "D0A9C0"
    io_device_type: "lock"
    status_poll_interval: 2s
```

### Configuration variables:

- `io_device_type` (Optional): Use the named value `lock` when known, or a raw integer such as `0x09` if pairing reports a type without a named YAML alias yet.
- All standard options from the ESPHome lock schema also apply.

### Notes

- The implementation exposes lock and unlock behavior and maps it onto the protocol's shared 0/100 execute encoding.
- The platform does not advertise ESPHome's optional `open` or code-required lock features, because those command semantics are not validated here yet.
- Known non-lock device families are rejected once the device type is known.

## Switches

Use the switch platform for binary on/off IO-Homecontrol switch devices.

> [!NOTE]
> One report covers this platform: a Somfy Izymo on/off receiver, which pairs as an `on_off_switch`
> of subtype 2, switches on and off and follows a linked Somfy io remote (issue #57). The platform is
> limited to binary on/off.

```yaml
switch:
  - platform: home_io_control
    id: irrigation_switch
    name: "Irrigation Switch"
    io_device_id: "112233"
```

### Configuration variables:

- `io_device_type` (Optional): Use the named value `on_off_switch` when known, or a raw integer such as `0x0F` if pairing reports a type without a named YAML alias yet.
- All standard options from the ESPHome switch schema also apply.

### Notes

- Known non-switch device families are rejected once the device type is known.

## See also

- [Diagnostic entities](../diagnostic-entities.md) — what the companion sensors report
- [ESPHome Light Component](https://esphome.io/components/light/) ·
  [Lock](https://esphome.io/components/lock/) ·
  [Switch](https://esphome.io/components/switch/)
