# Status display
<!-- doxygen-label: status_display -->

What the board's OLED shows, and how to change it.

The starters for the Heltec V2, V3, V4.2 and V4.3 and the LilyGO T3-S3 drive the board's OLED, so you see the
hub's status without opening Home Assistant. The section is the last block of the starter, between the lines
`# --- display: begin ---` and `# --- display: end ---`.

The display shows these rows:

1. `Home IO Control`.
2. The name of the Wi-Fi network the board is on, or `Wi-Fi not connected`.
3. `IP: <address>`, or `IP: -` while the board is not connected.
4. Whether Home Assistant and your MQTT broker are connected. With only `api:` in the file it reads
   `API: connected` or `API: waiting`, with only `mqtt:` it reads `MQTT: connected` or `MQTT: waiting`, and
   with both it reads `API up  MQTT up` (`down` for a connection that is not there). `API: connected`
   means a client such as Home Assistant is connected to the hub. With neither in the file, the row stays empty.

The display goes dark five minutes after the last change and lights again on the next one: the start, and a
change of the network, the address or a connection. The Heltec boards switch the display's supply (Vext) on before the I2C
bus starts and leave it on; the panel itself goes dark.

The panel is a 128x64 OLED at address `0x3C`, driven with ESPHome's `ssd1306_i2c` model `SSD1306 128x64`. The
pins come from each vendor's published pinout. The V4.2 section is written from Heltec's V4.2 datasheet and
schematic and has not been tried on a board. The section of the T3-S3 SX1262 starter is the one of the T3-S3 LR1121
and has not been tried on that board.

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
holds four rows: the title at y 0 and three rows of the text font at y 17, 31 and 45. The examples below edit
the section in place or add a block next to it, and keep one `display:`, `sensor:` or `binary_sensor:` key per
file, as described above.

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
      if (id(outside_temperature).has_state()) {
        it.printf(0, 45, id(display_font_text), "Outside %.1f C", id(outside_temperature).state);
      } else {
        it.printf(0, 45, id(display_font_text), "Outside --");
      }
```

Until Home Assistant has sent a value, the sensor has no state and the row reads `Outside --`. The
`on_value:` trigger lights the display on every new value, which is every change of the temperature.

### A button that lights the display

The board's own button wakes the display on demand, so it can stay dark otherwise. Every board with a starter has the
user button on GPIO0: `PRG` on the Heltec boards, `BOOT` on the T3-S3. Add this block:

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
it to any ESPHome time, for example `delay: 1min`.

## Removing the display

On a board without a display, or when you do not want it, delete everything from `# --- display: begin ---`
to `# --- display: end ---`.

## See also

- [Hardware for 868 MHz](hardware.md): the boards and their pins
- [Tips and tricks](tips-and-tricks.md): more things to build around the hub
