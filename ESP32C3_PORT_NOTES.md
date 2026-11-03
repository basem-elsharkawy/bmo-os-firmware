# BMO V1 — ESP32-C3 Super Mini

## Target board

Use **ESP32C3 Dev Module** in Arduino IDE (or an equivalent ESP32-C3 Super Mini board definition).

## Production pin map

| BMO connection | ESP32-C3 Super Mini |
|---|---:|
| OLED SDA | GPIO6 (D4) |
| OLED SCL | GPIO7 (D5) |
| TTP223 OUT | GPIO10 (D10) |
| OLED VCC / GND | 3.3V / GND |
| TTP223 VCC / GND | 3.3V / GND |

The firmware uses I2C address `0x3C` and the SH1106 driver from Adafruit SH110X.

## Validation reminder

The target is locked to ESP32-C3 at compile time. Before production flashing, compile once with the exact installed board package and verify the three connections above on the physical board.
