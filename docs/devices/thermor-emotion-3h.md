# Thermor EMOTION 3 H electric radiator
<!-- doxygen-label: dev_thermor_emotion_3h -->

An electric radiator of the Atlantic group. It reports type `0x34`, subtype 1, and is set up like
the [Atlantic AGILIA IO](atlantic-agilia-io.md), with no `io_model:`. Two radiators are confirmed on
a LilyGO T3 V1.6.1 (SX1276) in issue #228.

## What works

| Capability | Status |
|---|---|
| Discover & Pair from the radiator's menu | ✅ Confirmed on two radiators |
| Target temperature in `heat` | ✅ Confirmed on the display |
| Occupancy (`occupancy:` binary sensor) | ✅ Confirmed on both radiators |
| Energy total (`energy:` sensor) | ⚠️ Experimental — both radiators answer. On one radiator a rise of 1 kWh showed in the Cozytouch app's total at the same time; on both the value reads about 2000 kWh above that total (issue #228) |
| A target set while the program runs (`auto`) | ⚠️ Partial: the radiator takes a temporary override in an eco period of PROG and refuses it in a comfort period and in AUTO (issue #228), so the hub writes the comfort temperature there; the hub's split has not run on the radiator yet |

## Pairing an EMOTION 3 H

**Discover & Pair, from the radiator's own menu.** Open "Paramètres" → "Connectivité" →
"Connexion" on the radiator, then press Discover & Pair. The hub pulls the radiator's key, as on
the AGILIA IO; see
[Pairing an Atlantic, Thermor or Sauter heater](../pairing-heaters.md).

Both radiators hand over the same key, the one of their Cozytouch installation. That key also
drives a [Thermor Interface Cozytouch](thermor-pilot-wire-interface.md) of the same installation.

## Configuration

```yaml
climate:
  - platform: home_io_control
    name: "Living Room Radiator"
    io_device_id: "…"
    io_device_type: "electrical_heater"
    io_subtype: 1
    system_key: !secret radiator_key
    occupancy:                # optional
      name: "Living Room Occupancy"
```

The options are on [Heating and climate](../configuration/climate.md); what the card offers is on
[Radiators with a setpoint](../heating.md#radiators-with-a-setpoint).

## Limits

- **A target in `auto` depends on the period.** In AUTO and in a comfort period of PROG the radiator
  refuses a temporary override (the write is acknowledged and the register reads back 0), so the hub
  writes the comfort temperature there, as in `heat`. In an eco period of PROG it takes the target as a
  temporary override: the display shows "Dérogation" with the time of the program's next change, and
  `set_derogated_setpoint` with `0` ends it (issue #228). The radiator reports no period, so the hub
  reads its override, temperature in force and comfort temperature before it writes.
- **Frost protection is 7.0 °C.** A target of 8.0 °C is answered with 7.0 °C, the value the
  radiator keeps. The Cozytouch cannot set 8.0 °C either.
- **A detection lasts only a short time.** A short visit between two polls of the `occupancy:`
  sensor can be missed.
- **The energy total can go back a little after a restart.** One radiator read 9 kWh less after it
  restarted. You see a small negative step in the energy dashboard and a warning in the Home
  Assistant log.

## Evidence

Issue #228, two radiators on a LilyGO T3 V1.6.1 (SX1276).

## See also

- [Atlantic AGILIA IO](atlantic-agilia-io.md) — the radiator this one is set up like
- [Heaters and water heaters in Home Assistant](../heating.md)
