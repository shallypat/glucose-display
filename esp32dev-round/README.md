# Glucose Display: ESP32 DevKit + 1.28" round screen

Firmware: `glucose-round.yaml` (needs `libre_setup.h` and `glucose_history.h` next to it). Updates are published to this folder.

## Hardware

| Part | Details |
|---|---|
| Board | ESP32 DevKit (ESP-WROOM-32, `esp32dev`) |
| Screen | 1.28" round TFT, GC9A01A, 240x240, SPI, 7-pin (no backlight pin, backlight runs off VCC) |
| Optional | DHT22 temperature and humidity sensor |

## Wiring

Wire by the labels printed on the modules, not by pin position.

### Screen

| Screen pin | ESP32 pin |
|---|---|
| VCC | 3V3 |
| GND | GND |
| SCL | GPIO18 |
| SDA | GPIO23 |
| DC | GPIO27 |
| CS | GPIO22 |
| RST | GPIO26 |

Don't use GPIO5 for CS: it's a strapping pin, and this screen pulls CS low on its own board, which can stop the ESP32 starting.

### DHT22 (optional)

| DHT22 pin | ESP32 pin |
|---|---|
| + | 3V3 |
| − | GND |
| OUT / DATA | GPIO4 |

Without a DHT22, leave GPIO4 unconnected.

## Button

| Button | Pin | Use |
|---|---|---|
| BOOT | GPIO0 | Short press: show the settings-page QR code for 30 s (or turn the screen back on). Hold 5 s: wipe all settings and go back to setup |
