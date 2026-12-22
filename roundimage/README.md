# Photo Display

A round ESP32 display that rotates through photos. You add them from a phone or computer on the same Wi-Fi, and position each one in a circle before it's saved. The photos are stored on the display (up to 32).

## Parts and wiring

ESP32 DevKit (esp32dev, 4 MB) and a 1.28" round GC9A01A display, 240x240. Wire by the label on the module, not by position.

| Display | ESP32 |
|---|---|
| VCC | 3V3 |
| GND | GND |
| SCL | GPIO18 |
| SDA | GPIO23 |
| DC | GPIO27 |
| CS | GPIO22 |
| RST | GPIO26 |

Optional button (does the same as BOOT): GPIO32 to GND.

## First flash

The first flash has to be over USB, because it sets aside memory for the photos. Keep `photo-round.yaml`, `photo_store.h` and `photo_setup.h` in one folder. Needs ESPHome 2026.11 or newer.

    esphome run photo-round.yaml

## Publishing an update

1. Raise `fw_version` in `photo-round.yaml`.
2. Run `./publish.sh photo-round.yaml ~/photo-display/esp32dev-round`
3. Upload the two files it writes to `esp32dev-round/` in this repo.

Displays check when they start and every 6 hours. Photos and settings are kept.

## What goes in this repo

    setup/index.html                  instructions page (the code on the "Set up" screen)
    esp32dev-round/manifest.json      written by publish.sh
    esp32dev-round/firmware.ota.bin   written by publish.sh

GitHub Pages must be on (Settings > Pages, deploy from the main branch).

## BOOT button

- Short press: shows the code for the photo page for 30 seconds.
- Hold for 5 seconds: wipes the photos and settings.
