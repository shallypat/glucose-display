# Glucose Display: ESP32 DevKit + 0.96" OLED

Firmware: `libre-test.yaml` (needs `libre_setup.h` next to it). Updates are published to this folder.

## Hardware

| Part | Details |
|---|---|
| Board | ESP32 DevKit (ESP-WROOM-32, `esp32dev`) |
| Screen | 0.96" SSD1306 OLED, 128x64, I2C, address 0x3C (yellow band on the top 16 rows, blue below) |

## Wiring

Wire by the labels printed on the OLED, not by pin position.

| OLED pin | ESP32 pin |
|---|---|
| VCC | 3V3 |
| GND | GND |
| SCL | GPIO22 |
| SDA | GPIO21 |

## Button

| Button | Pin | Use |
|---|---|---|
| BOOT | GPIO0 | Hold 5 s to wipe all settings and go back to setup |
