# ColdTrack

A low-cost cold-box monitor with spoilage alerts, built on an STM32F103 Blue Pill.

It reads temperature and humidity, a relative gas level and the total time spent above 8 °C, then classifies the box as **Safe**, **Warning** or **Critical**. Readings are shown on an OLED and logged to a microSD card. Alerts go to a phone over a serial Bluetooth module. Send `s` from a Bluetooth terminal to get the current status (reply within about 5 s).

## Hardware and wiring

| Part | Blue Pill pins |
|---|---|
| GY-21 (SHT21) and SSD1306 OLED, I2C | SDA PB7, SCL PB6 |
| MQ-135 analog out, through a 10k / 18k divider | PA0 |
| microSD module, SPI | CS PA4, SCK PA5, MISO PA6, MOSI PA7 |
| Bluetooth module, UART 9600 | module RXD to PA9, module TXD to PA10 |
| Buzzer | PB0 |
| Green LED / red LED | PB12 / PB13 |
| ST-Link | SWDIO PA13, SWCLK PA14 |

## Build

1. Install Arduino IDE 2, the STM32duino core, STM32CubeProgrammer and the U8g2 library.
2. Open `ColdTrack/ColdTrack.ino`.
3. Select the BluePill F103 board that matches your chip and upload with SWD.

The build was about 38.7 KB, which is more than the 32 KB rated flash of an STM32F103C6. Use a C8 (64 KB).

## Alarm levels

| Level | Condition |
|---|---|
| Safe | None of the conditions below |
| Warning | Above 8 °C, 30 min total above 8 °C, gas more than 25% above baseline, or sensor fault |
| Critical | 2 h total above 8 °C |

These limits are starting values, not food-safety standards.

## Status and limitations

- Tested: SD logging, the Critical alarm, return to Safe when chilled, and a phone alert.
- Not yet compiled or tested: the status command and the gas percentage display.
- Not yet validated: time-left estimate, gas response to spoilage, and battery run time.
- The MQ-135 cannot identify gases. Treat it as a rough indicator.
