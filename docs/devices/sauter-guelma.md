# Sauter Guelma connecté water heater
<!-- doxygen-label: dev_sauter_guelma -->

An electric storage water heater sold by Sauter (Atlantic group). It speaks IO-Homecontrol two-way and reports
the same node type as a heat-pump water heater, so it is declared with `io_model: electric_water_heater`. One
80 L unit is reported on an SX1262 board
([issue #247](https://github.com/laberning/home_io_control/issues/247)). A Thermor Malicio, a flat electric water heater
of the same group, works with the same declaration; where it differs, this page says so. See
[Electric storage water heaters](../configuration/water-heater.md#electric-storage-water-heaters) for the options.

## What works

| Capability | Status |
|---|---|
| Water temperature and energy since installation | ✅ Read in every state |
| Target temperature | ✅ The temperature the heater heats to, read in every state |
| Automatic and manual mode from Home Assistant | ✅ The display follows both |
| Boost from Home Assistant | ✅ Starts and ends on the display; a boost running survives a restart of the hub |
| Absence from Home Assistant | ✅ Starts and ends on the display, and the heater returns to the mode it left |
| Absence that ends by itself | ⚠️ Experimental. The [`set_away_from_until`](../configuration/actions.md#set_away_from_until) action writes the frames the vendor bridge sends; on a Thermor Malicio, programmed absences started and ended by themselves, and one cancelled before its start did not start. See [An absence with an end date](#an-absence-with-an-end-date) |
| Showers in manual mode from Home Assistant | ✅ The display follows 2, 3 and 4 showers, set as a target of 50, 60 or 70 °C |
| Showers available and aimed for | ✅ Read; they match the display |
| Heating power | ✅ Read; a separate energy meter measured the same 1000, 1500 and 2250 W levels |
| Hot water volume, second temperature, fault, anti-legionella | ⚠️ Experimental. Read on a Thermor Malicio and matched against its vendor's cloud; not seen on a Sauter Guelma |
| Model name | ⚠️ Experimental. The Sauter Guelma answers `GUELMA`, a Thermor Malicio `MALICIO` |

## Configuration

```yaml
water_heater:
  - platform: home_io_control
    name: "Hot water"
    io_device_id: "A1B2C3"
    io_device_type: domestic_hot_water
    io_subtype: 0
    io_model: electric_water_heater
    energy:
      name: "Hot water energy"
    heating_power:
      name: "Hot water heating power"
    showers_available:
      name: "Hot water showers available"
    showers_target:
      name: "Hot water showers aimed for"
    boost:
      name: "Hot water boost"
```

## What you get in Home Assistant

| Heater display | Home Assistant mode |
|---|---|
| AUTO | `eco` |
| Manual | `electric` |

In manual mode the heater heats to 50, 60 or 70 °C for 2, 3 or 4 showers, so the card offers those three targets
and nothing between them. A target is written as its shower count.

The count differs between heaters. Each reports its own range in register `0x42`, which the hub reads once after it
starts. A Thermor Malicio reports 1 to 3 and heats to 50 °C for 1 shower and to 60 °C for 2, so the hub writes the count
on the heater's own range. It takes 3 showers for 70 °C and its display aims for them, but nobody has let it heat that
far yet. A target is not sent until the range has been read, usually with the first poll, nor to a heater
that reports more or fewer than three counts. The log says so.

In automatic mode and in absence the heater chooses its own target. The card still shows the temperature the heater heats to (42 or 61 °C in AUTO, 7 °C in
absence), but a target set in Home Assistant then is not sent; the log says so.

The heater refuses a boost during an absence: the flag reads back off, and the switch shows it off. End the
absence first.

The heater's status reply carries nothing (its main parameter reads 0, and both its capability and
operating-mode words read `FFFF`), so the hub reads it only through its registers and sends it no status read.

## Registers

All in family `0x00`, read with `0C 60 00 <index>` and written with `0C 61 00 <index> <value>`.

| Register | Value |
|---|---|
| `0x01` | Hot water held, litres at 40 °C, 16-bit (a Thermor Malicio) |
| `0x02` | Fault: type, code, family letter, minor code (`04 FF 57 FF`: code 255, none; a Thermor Malicio) |
| `0x03` | Operating hours: heat pump then element, two 16-bit counts (`00 00 05 D6` on a Thermor Malicio; not read) |
| `0x04` | Energy since installation, Wh, 32-bit |
| `0x06` | Mode: 0 automatic, 2 manual |
| `0x0C` | Anti-legionella setting, one byte, shown as read: 1 on a Thermor Malicio (not seen on a Sauter Guelma) |
| `0x17` | Water temperature, tenths of a degree |
| `0x0F` | Clock, eight bytes laid out as a heater clock; answers empty when read (written) |
| `0x32` | Heating power, W (a Thermor Malicio: 1000 while it heats the `0x45` tank, 1500 the `0x17` tank) |
| `0x40` | Model name, ASCII padded with spaces (`GUELMA  `; `MALICIO ` on a Thermor Malicio) |
| `0x42` | Range of the manual shower count: two 16-bit numbers, most significant byte first (`00 02 00 04`) |
| `0x45` | Second water temperature, tenths of a degree (a Thermor Malicio's other tank, likely its inlet) |
| `0x46` | Showers available |
| `0x48` | Showers of manual mode, 2 to 4 (1 to 3 on a Thermor Malicio), written for a target |
| `0x49` | Temperature it heats to, tenths of a degree (the target) |
| `0x4A` | Showers aimed for, 0 in absence |
| `0x52` | Boost, 0 or 1 (written) |
| `0x53` | Absence (written). Written: 0 ends it, 1 starts one with no end, 2 programs one between the dates of `0x62` and `0x63`, and is ignored while the register holds 1. Read: 0 none, 2 programmed, 1 running, with or without an end |
| `0x62` | Start of a dated absence, eight bytes laid out as a heater clock (written). A Thermor Malicio keeps the minutes but answers a read with minute 0 |
| `0x63` | End of a dated absence, laid out as `0x62` (written) |

The Calypso's boost and away durations (`0x00`, `0x05`) and heating state (`0x21`) answer empty here.

## The clock

The heater runs a dated absence on its own clock, register `0x0F`. A Thermor Malicio's vendor bridge wrote it right
after it was plugged in again, in local time: `0C 61 00 0F 0D 10 13 0C 05 0C EA 07`, Saturday 2026-12-12 19:16:13. Read,
the register answers empty, so the hub cannot tell how far off the clock is. The heater's acknowledgement of a write
repeats the time, and the hub compares it with the one it sent. With `sync_clock: true` on the
[water heater](../configuration/water-heater.md) and `time_id:` on the hub, the hub writes it at the first poll once it has the
time and then every hour, without reading it. A write the heater does not take is sent again at the next poll, and
hourly after three in a row. After the bridge's write, an absence programmed for 19:45:00 to 19:55:00 started and ended
within about ten seconds of its dates. Not yet seen on a Sauter Guelma.

## An absence with an end date

The vendor's bridge sets an absence with two dates and a flag value of its own. A Thermor Malicio, a flat electric
water heater of the same group declared with this model, was set to an absence from the vendor's cloud while the hub
listened (ADR 0161). The bridge sent three writes, each acknowledged by the heater:

| Register | Value sent | Meaning |
|---|---|---|
| `0x62` | `34 20 0F 0C 05 0C EA 07` | Start: Saturday 2026-12-12 15:32:52 |
| `0x63` | `34 20 0F 0C 06 0C EB 07` | End: Sunday 2027-12-12 15:32:52 |
| `0x53` | `02` | Absence between the two dates |

The dates are the eight bytes of a heater clock (second, minute, hour, day, weekday from Monday = 0, month, year low
byte first), in the local time of the house. Ending the absence from the cloud wrote `0x53` = `00` alone. The heater
keeps the dates, so the absence ends at its end date with no further frame. The
[`set_away_from_until`](../configuration/actions.md#set_away_from_until) action writes the same three frames, with the start it is given (the hub's
time when it is given none). Before them it writes `0x53` = `00`, because the heater ignores a 2 while it holds a 1.

Sent from the hub to a Thermor Malicio on 2026-12-12 with a start three minutes ahead and an end ten minutes after it,
the three frames were acknowledged and the flag read back 2 at once. Until the start, the heater kept heating to 50 °C
for one shower, and its display showed the absence symbol blinking with one shower lit: an absence programmed, not
running. About a minute after the start it reported 7 °C and no shower aimed for, and its display showed the absence.
After the end it was back at 50 °C and one shower, with the flag at 0, and no frame had been sent to it.

So the flag reads 2 from the moment a dated absence is written to its start, and 1 while it runs. The card shows away
only between the dates. While the flag reads 1 or 2, each poll also reads `0x62` and `0x63` for the `absence_start` and
`absence_end` text sensors of the [water heater](../configuration/water-heater.md). The two registers answer without the
minutes: an absence written as 14:25 to 14:35 read 14:00 to 14:00. The sensors therefore show the dates the hub wrote to
the minute, and those of an absence set in the vendor's app to the hour. Not yet seen on a Sauter Guelma.

## Evidence

One 80 L unit on an SX1262 board, [issue #247](https://github.com/laberning/home_io_control/issues/247).
Each register read and write above was checked on the heater, and the frames are in the corpus
(`sauter_guelma_exchange_register_read`, `sauter_guelma_exchange_register_write`,
`sauter_guelma_probe_status_fp_high`).

One Thermor Malicio on a Heltec V3, next to its Cozytouch (pull requests #315 to #319). Its frames are in
the corpus (`thermor_malicio_exchange_register_read`, `thermor_malicio_exchange_bridge_writes`,
`thermor_malicio_exchange_vendor_absence`, `thermor_malicio_exchange_dated_absence_answers`,
`thermor_malicio_exchange_bridge_register_reads`). Registers `0x01` to `0x03` and `0x45` were named from the
states the vendor's cloud showed at the time its bridge read them: the hot water volume matched nine reads out of nine.

## See also

- [Water heaters](../configuration/water-heater.md)
- [Supported devices](../supported-devices.md)
