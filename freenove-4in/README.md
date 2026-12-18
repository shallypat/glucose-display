# Glucose Display: Freenove ESP32-S3 4" touch screen

Firmware: `glucose-freenove.yaml` (needs `libre_setup.h`, `glucose_history.h` and `chime.h` next to it). Updates are published to this folder.

## Hardware

| Part | Details |
|---|---|
| Board | Freenove FNK0104S: ESP32-S3 with 16 MB flash and 8 MB PSRAM, screen built in |
| Screen | 4.0" IPS, ST7796, 320x480 (used turned to 480x320), SPI |
| Touch | FT6336 capacitive touch, I2C |
| Sound | ES8311 audio codec, amplifier and speaker |

## Pins

All fixed on the board: no wiring needed.

### Screen

| Function | Pin |
|---|---|
| SPI SCLK | GPIO12 |
| SPI MOSI | GPIO11 |
| CS | GPIO10 |
| DC | GPIO46 |
| Backlight (PWM) | GPIO45 |

### Touch (I2C bus shared with the audio codec)

| Function | Pin |
|---|---|
| SDA | GPIO16 |
| SCL | GPIO15 |
| INT | GPIO17 |
| RST | GPIO18 |

### Sound

| Function | Pin |
|---|---|
| ES8311 codec | I2C address 0x18 (on the touch bus) |
| I2S MCLK | GPIO4 |
| I2S BCLK | GPIO5 |
| I2S WS (LRCLK) | GPIO7 |
| I2S DOUT | GPIO8 |
| Amplifier enable | GPIO1 (low = on) |

## Button

| Button | Pin | Use |
|---|---|---|
| BOOT | GPIO0 | Hold 5 s to wipe all settings and go back to setup |
