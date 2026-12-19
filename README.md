# TFT Pinout Finder

Find the full pinout of an unknown SPI TFT LCD with an ESP32.

Made for the small 14, 15 and 16-pin FPC displays found in feature phones
(MTK and similar), where there is no datasheet and the pads are not labelled.
The sketch tells you which pad is GND, power, backlight, CS, SCK, SDA, RST and
DC, and which controller chip is inside.

## How it works

| Stage | Panel | What it finds |
|---|---|---|
| **1.&nbsp;Diode&nbsp;map** | not&nbsp;powered | GND, IOVCC, VCI and the signal pads, using the ESD diodes inside the driver chip |
| **1.&nbsp;LED&nbsp;finder** | not&nbsp;powered | Backlight LED+ and LED- (you confirm the glow) |
| **2.&nbsp;SPI&nbsp;scan** | powered | CS, SCK, SDA, RST, DC, 3-wire or 4-wire mode, and the chip ID |

At the end it draws red, green and blue bars with the letters R, G, B under
them, so you can see that the mapping is right.

## What you need

- ESP32 DevKit (classic ESP32-WROOM, 30-pin)
- Arduino IDE with the **esp32** board package
- A breakout or fine wires for the FPC pads
- One 10-22 ohm resistor for the backlight (required)
- 330 ohm resistors for the signal pads (recommended, not required)

## Wiring

### Stage 1: panel not powered

Every FPC pad goes to one GPIO. The order follows the pins of the board, so
the wires run in sequence.

![Stage 1 wiring](TFT_Pinout_Finder/images/stage1-wiring.png)

### Stage 2: panel powered

Stage 1 prints exactly which wires to move. This is the result for a 14-pin
panel; yours can be different.

![Stage 2 wiring, 14-pin example](TFT_Pinout_Finder/images/stage2-wiring-14pin.png)

## Use

1. Open `TFT_Pinout_Finder/TFT_Pinout_Finder.ino` in the Arduino IDE, select
   **ESP32 Dev Module** and upload.
2. Open the Serial Monitor at **115200** baud, line ending **Newline**.
3. Wire the panel for stage 1. Do not connect 3V3 or GND to it.
4. Type `n` and enter the pin count of your display.
5. Type `d`. Watch the screen in a dim room. When the backlight glows, press
   the BOOT button or type `y`.
6. Power off, rewire as the sketch tells you, power on.
7. Type `s`. The sketch prints the full pinout and the chip.

| Command | Action |
|---|---|
| `n` | Set the display pin count |
| `d` | Stage 1 (panel not powered) |
| `s` | Stage 2 (panel powered) |
| `p` | Print the saved stage 1 result |
| `x` | Clear the saved result |

## Example output

```
HIT [3-wire] SCK=FPC5 SDA=FPC6 CS=FPC3 RST=FPC7 | ID=858552 PM 08->98 | cmd:OK data:OK

===== FULL PINOUT =====
  FPC1  : NC
  FPC2  : GND
  FPC3  : CS
  FPC4  : unused (TE, D/C in 3-wire, or NC)
  FPC5  : SCK
  FPC6  : SDA
  FPC7  : RST
  FPC8  : unused (TE, D/C in 3-wire, or NC)
  FPC9  : IOVCC (power)
  FPC10 : VCI (power, likely)
  FPC11 : LED+
  FPC12 : LED-
  FPC13 : LED-
  FPC14 : LED-

===== CHIP ID =====
  Chip: ST7789V / ST7789VW / ST7789V2 (confirmed)
```

## Tested panels

| Panel | Chip | Mode |
|---|---|---|
| 14-pin FPC | ST7789V | 3-wire 9-bit SPI |
| 15-pin FPC | ST7789V | 3-wire 9-bit SPI |
| 16-pin FPC | GC9306 (likely) | 3-wire 9-bit SPI |

## Limits

- SPI panels only. Parallel (8080) panels are not supported.
- 4 to 16 pads.
- The SDA line must be bidirectional (true for most feature-phone panels).
- The stage 1 result is a strong hint, not proof. If the sketch prints a
  warning, check that pad before you connect power to it.
- Stage 2 results are printed only. Write the pinout down.

## Safety

- Use **3.3 V only**. Never connect 5 V or VIN to the panel.
- Always power off before you move wires.
- Never tie a signal pad directly to GND or 3V3.

## License

[MIT](LICENSE)
