# Status display
<!-- doxygen-label: status_display -->

What the board's display shows, and how to change it.

The starter of every board with a display drives it, so you see the hub's status without opening Home Assistant. The
Heltec V2, V3, V4.2 and V4.3 and the LilyGO T3-S3 have an OLED, the Heltec Wireless Tracker V2 a colour screen and the
Heltec Vision Master E290 an e-paper display. The section is the last block of the starter, between the lines
`# --- display: begin ---` and `# --- display: end ---`.

The display shows these rows:

1. `Home IO Control`.
2. The name of the Wi-Fi network the board is on, or `Wi-Fi not connected`.
3. `IP: <address>`, or `IP: -` while the board is not connected.
4. Whether Home Assistant and your MQTT broker are connected. With only `api:` in the file it reads
   `API: connected` or `API: waiting`, with only `mqtt:` it reads `MQTT: connected` or `MQTT: waiting`, and
   with both it reads `API up  MQTT up` (`down` for a connection that is not there). `API: connected`
   means a client such as Home Assistant is connected to the hub. With neither in the file, the row stays empty.

The OLED and the colour screen go dark five minutes after the last change and light again on the next one: the start,
and a change of the network, the address or a connection. The Heltec boards switch the display's supply (Vext) on
before the display starts and leave it on; the panel or its backlight goes dark.

The OLED is a 128x64 panel at address `0x3C`, driven with ESPHome's `ssd1306_i2c` model `SSD1306 128x64`. The
pins come from each vendor's published pinout. The V4.2 section is written from Heltec's V4.2 datasheet and
schematic and has not been tried on a board. The section of the T3-S3 SX1262 starter is the one of the T3-S3 LR1121
and has not been tried on that board.

## The Vision Master E290 and the Wireless Tracker V2

Both displays have an SPI bus of their own, `display_spi`, next to the radio's `radio_spi`. That is why the starter's
`spi:` block is a list and `home_io_control:` names its bus with `spi_id: radio_spi`.

- **Vision Master E290:** a 296x128 e-paper display. It keeps its picture without power, so it never goes dark. A
  change is redrawn in about a second. The start and every 200th redraw refresh the whole panel, which flickers for
  about three seconds and clears faint traces of earlier text. If you see such traces sooner, lower
  `full_update_every`. The driver draws in white on white unless you name a colour: give every `printf` the colour
  `COLOR_OFF`, which is black, after the font. There is room for a fifth row at y 105. ESPHome has the driver for this
  panel from version 2026.11.0, so the starter sets `min_version:` and an older ESPHome stops with a message that
  names the version.
- **Wireless Tracker V2:** a 160x80 colour screen. After five minutes its backlight goes off.

Both show the same four rows in larger fonts, so the row positions differ from the examples below. Keep the
positions of your own section when you copy a row from an example. Neither display redraws by itself: a value of
your own appears once something runs `display_wake`, as the examples do, or `component.update: status_display`, which
redraws without switching the backlight on.

## Showing a device's state

A starter has no device. Once you have pasted in a cover, give it an `id:`, show its position in the
fourth row instead of the connection state by changing the `lambda:` of the `display:` block in the section,
and wake the display from the cover's own triggers:

```yaml
cover:
  - platform: home_io_control
    id: patio_awning
    name: "Patio Awning"
    # io_device_id, io_device_type and the rest of your cover
    on_opening:
      - script.execute: display_wake
    on_closing:
      - script.execute: display_wake
    on_idle:
      - script.execute: display_wake

display:
  - platform: ssd1306_i2c
    # the other keys of the section's display stay as they are
    lambda: |-
      it.printf(0, 0, id(display_font_title), "Home IO Control");
      it.printf(0, 17, id(display_font_text), "%s", id(display_ssid_row).c_str());
      it.printf(0, 31, id(display_font_text), "%s", id(display_ip_row).c_str());
      if (std::isnan(id(patio_awning).position)) {
        it.printf(0, 45, id(display_font_text), "Awning --");
      } else {
        it.printf(0, 45, id(display_font_text), "Awning %.0f%%", id(patio_awning).position * 100.0f);
      }
```

Keep only one `cover:` key and one `display:` key in the file: put the cover entries into your existing
`cover:` block and edit the `display:` block of the section. The same holds for every block of the section: if
your file already has an `i2c:`, `font:`, `globals:`, `script:` or `interval:` block, move the section's entries
into it, since ESPHome refuses a key that appears twice. Until the device's first status reply the
cover counts as fully open, so the row shows `Awning 100%`
([Position and state](configuration/cover.md#position-and-state)); the `--` line guards against a
value that is not a number.

## Making the display your own

The rows are yours to change: the section is plain ESPHome, and its `lambda:` draws everything. The panel
holds four rows; on an OLED the title is at y 0 and three rows of the text font are at y 17, 31 and 45. The examples
below edit the section in place or add a block next to it, and keep one `display:`, `sensor:` or `binary_sensor:` key
per file, as described above.

### A Home Assistant value in a row

This shows an outdoor temperature from Home Assistant in the fourth row, in place of the connection state.
It needs `api:`, because ESPHome's `homeassistant` sensor reads the value through the API connection. Add the
`sensor:` block, change the `lambda:` of the section's `display:` block to the one below, and use the entity ID
of your own sensor:

```yaml
sensor:
  - platform: homeassistant
    id: outside_temperature
    entity_id: sensor.outside_temperature
    internal: true
    on_value:
      - script.execute: display_wake

display:
  - platform: ssd1306_i2c
    # the other keys of the section's display stay as they are
    lambda: |-
      it.printf(0, 0, id(display_font_title), "Home IO Control");
      it.printf(0, 17, id(display_font_text), "%s", id(display_ssid_row).c_str());
      it.printf(0, 31, id(display_font_text), "%s", id(display_ip_row).c_str());
      if (std::isnan(id(outside_temperature).state)) {
        it.printf(0, 45, id(display_font_text), "Outside --");
      } else {
        it.printf(0, 45, id(display_font_text), "Outside %.1f C", id(outside_temperature).state);
      }
```

Until Home Assistant has sent a value, or while the sensor is unavailable, the row reads `Outside --`. The
`on_value:` trigger lights the display on every new value, which is every change of the temperature.

### A small dashboard on the Vision Master E290

The large e-paper has room for a few values of your house. This keeps the title and shows three Home Assistant
sensors, with the connection state in the last row. It needs `api:`, like the example above. Add the `sensor:`
block with your own entity IDs, and change the `lambda:` of the section's `display:` block:

```yaml
sensor:
  - platform: homeassistant
    id: outside_temperature
    entity_id: sensor.outside_temperature
    internal: true
    filters:
      - delta: 0.2
    on_value:
      - script.execute: display_wake
  - platform: homeassistant
    id: living_room_temperature
    entity_id: sensor.living_room_temperature
    internal: true
    filters:
      - delta: 0.2
    on_value:
      - script.execute: display_wake
  - platform: homeassistant
    id: energy_today
    entity_id: sensor.energy_today
    internal: true
    filters:
      - delta: 0.1
    on_value:
      - script.execute: display_wake

display:
  - platform: epaper_spi
    # the other keys of the section's display stay as they are
    lambda: |-
      auto row = [&](int y, const char *label, sensor::Sensor *value, const char *unit) {
        it.printf(6, y, id(display_font_text), COLOR_OFF, "%s", label);
        if (!std::isnan(value->state)) {
          it.printf(289, y, id(display_font_text), COLOR_OFF, TextAlign::TOP_RIGHT, "%.1f %s", value->state, unit);
        } else {
          it.printf(289, y, id(display_font_text), COLOR_OFF, TextAlign::TOP_RIGHT, "--");
        }
      };
      it.printf(6, 2, id(display_font_title), COLOR_OFF, "Home IO Control");
      it.line(6, 30, 289, 30, COLOR_OFF);
      row(36, "Outside", id(outside_temperature), "C");
      row(59, "Living room", id(living_room_temperature), "C");
      row(82, "Energy today", id(energy_today), "kWh");
      it.printf(6, 105, id(display_font_text), COLOR_OFF, "%s", id(display_link_row).c_str());
```

A row reads `--` while its sensor has no value. The `delta:` filter redraws the display only when a value has changed by that much. Choose values that change
now and then: a power reading that changes every second would keep the e-paper redrawing.

### A button that lights the display

The board's own button wakes the display on demand, so it can stay dark otherwise. Every board whose display goes dark
has the user button on GPIO0: `PRG` or `USER` on the Heltec boards, `BOOT` on the T3-S3. The e-paper of the Vision
Master E290 never goes dark and needs no button. Add this block:

```yaml
binary_sensor:
  - platform: gpio
    id: board_button
    pin:
      number: 0
      mode: INPUT_PULLUP
      inverted: true
      ignore_strapping_warning: true
    internal: true
    on_press:
      - script.execute: display_wake
```

The button pulls GPIO0 low, which is also how the chip enters its flash mode at reset, so do not hold it while
the board starts.

### More ideas

These need no more than ESPHome and this component offer today:

- **The time.** ESPHome's `time:` component (`platform: homeassistant` with `api:`, or `platform: sntp`
  without) and `it.strftime(0, 45, id(display_font_text), "%H:%M", id(my_time).now());` in the `lambda:`.
- **One row per cover.** Print each cover's `position` as in [Showing a device's state](#showing-a-devices-state)
  and drop the Wi-Fi rows you do not need. Four rows fit, so a hub with more covers needs a smaller font.
- **The last remote press.** Store `remote_id` and `intent` in a global from the hub's `on_sender_event:`
  trigger and print the global. The trigger fires only for remotes listed in `exposed_senders:`; see
  [Reacting to a press in the device's own automations](configuration/remotes.md#reacting-to-a-press-in-the-devices-own-automations).
  It belongs to the `home_io_control:` block above the section, so it is the one idea that edits outside it.
- **The Wi-Fi signal.** ESPHome's `wifi_signal` sensor gives the signal strength in dBm; print
  `id(my_signal).state` like the temperature above.

## Changing the time

The `delay: 5min` in the `display_wake` script of the section is the time until the display goes dark. Change
it to any ESPHome time, for example `delay: 1min`. The Vision Master E290 has no such time, because its e-paper never
goes dark.

## Removing the display

On a board without a display, or when you do not want it, delete everything from `# --- display: begin ---`
to `# --- display: end ---`. On the Vision Master E290 and the Wireless Tracker V2, delete the `display_spi` entry of
the `spi:` block too, and on the Vision Master E290 the `min_version:` line.

## See also

- [Supported boards](supported-boards.md): the boards and their displays, each with a page for its pins
- [Tips and tricks](tips-and-tricks.md): more things to build around the hub
