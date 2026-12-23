# SmartTHC on an ESP32-S3 DevKit

This fork (branch `Version_1`) ports SmartTHC from the Arduino Uno R4 Minima to an **ESP32-S3 development board with a u.FL antenna socket**. It is for a FluidNC plasma table with the FluidDial pendant. The port is under way: the S3 build compiles, runs standalone and has the ESP-NOW link to the pendant (see [Port status](#port-status)). None of it has run on a board yet.

## The build

| | |
|---|---|
| Board | Espressif **ESP32-S3-DevKitC-1U** (ESP32-S3-WROOM-1U module). Any S3 DevKit with the **-1U** module will do, for example N8 (8 MB flash) or N8R8 (8 MB flash, 8 MB PSRAM). |
| Antenna | External 2.4 GHz antenna on the module's **u.FL** socket. The -1U module has no antenna of its own. |
| Display and encoder | **None.** The Uno build's 16×2 LCD and KY-040 encoder are left out. |
| Settings | Edited on the FluidDial pendant (**THC** and **THC Setup** screens), sent over ESP-NOW, and saved on the THC. |
| Link | The THC has its own ESP-NOW radio on FluidNC's channel. The pendant talks to FluidNC and to the THC. FluidNC is not changed. Only status and settings go over the radio; the height control is all local and wired. |
| Without the pendant | The THC keeps working with its saved settings. |
| Enclosure | A 3D-printed plastic box on the **outside** of the FluidNC controller enclosure. |

## Antenna and enclosure

- **Plug the antenna in before powering the board.** Transmitting with nothing on the u.FL socket can damage the radio.
- The antenna must be outside the controller's metal enclosure. Either:
  - stick an adhesive patch antenna (for example the lvifloae 2.4/5 GHz U.FL patch, about 45–50 × 21 mm, 9 cm lead) to an inside wall of the plastic box, on the side away from the controller enclosure and at least about 10 mm from the board and any metal; or
  - fit a u.FL to RP-SMA bulkhead lead in the box and screw an external dipole on top.
- Keep the antenna lead away from the Z driver and stepper cables, and avoid sharp bends in it. Press the u.FL plug straight down until it clicks (u.FL is rated for only a few dozen matings).
- The box is plastic so the radio can get out. Keep the plasma cutter's leads and the torch lead well away from it.

## Pin map

Header pins are for the DevKitC-1 v1.1 layout: J1 is the left edge and J3 the right, with the USB sockets at the bottom. Check each pin against Espressif's pin layout for your board before wiring.

| Signal | Uno R4 pin | ESP32-S3 GPIO | Header pin | Notes |
|---|---|---|---|---|
| Arc voltage (`PLASMA_VOLTAGE`) | A0 | 1 | J3-4 | ADC1_CH0. See "Arc voltage" below |
| X step (`STEP_X_PIN`) | 2 | 15 | J1-8 | Interrupt, tapped from FluidNC's X step line |
| Y step (`STEP_Y_PIN`) | 3 | 16 | J1-9 | Interrupt, tapped from FluidNC's Y step line |
| THC enable (`ENABLE_PIN`) | 10 | 17 | J1-10 | LOW = enabled (pull-up) |
| THC permit (`THC_OFF_PIN`) | 11 | 18 | J1-11 | HIGH = the THC may act |
| Arc OK (`PLASMA_PIN`) | 12 | 8 | J1-12 | Optional: the cutter's dry contact, LOW = arc on |
| Z driver STEP (`STEP_PIN`) | 6 | 9 | J1-15 | Through relay 1 while the THC has Z |
| Z driver DIR (`DIR_PIN`) | 8 | 10 | J1-16 | Through relay 2 while the THC has Z |
| Relay 1 (`SWITCH1`) | 9 | 11 | J1-17 | Z STEP: FluidNC or THC. 10 kΩ pull-up to 3V3 |
| Relay 2 (`SWITCH2`) | 13 | 12 | J1-18 | Z DIR: FluidNC or THC. 10 kΩ pull-up to 3V3 |
| Status | — | RGB LED | — | The board's RGB LED: GPIO38 on v1.1, GPIO48 on v1.0 |
| 5 V in | 5V | 5V | J1-21 | Clean 5 V from the controller, at least 1 A |
| Ground | GND | GND | J1-22 | Common to FluidNC, the Z driver, relays, divider and contacts |
| Encoder (`ENCODER_PIN_A/B`, `BUTTON_PIN`) | 4, 5, 7 | — | — | Not used: settings come from the pendant |
| LCD (I²C) | SDA, SCL | — | — | Not used |

Relays: HIGH (idle, and during boot) = relays off, FluidNC drives Z. LOW = the THC drives Z. Pick relay modules that are off with the input HIGH; the pull-ups keep FluidNC in charge of Z while the board boots.

**Spare:** GPIO2 (J3-5) and GPIO4–7 (J1-4 to 7) are ADC1 inputs; GPIO13, 14 (J1-19, 20), 21 (J3-18) and 47 (J3-17) are digital.

**Not free, or avoid:**
- GPIO0, 3, 45, 46: strapping pins.
- GPIO19, 20: native USB. GPIO43, 44: UART0, the USB-serial socket used for flashing and the serial log.
- GPIO35–37: used by the octal PSRAM on R8 modules.
- ADC2 (GPIO11–20) cannot be read while the radio is on, so analog inputs must use ADC1 (GPIO1–10).

## Electrical notes

- **Everything is 3.3 V.** FluidNC's step lines and outputs already are. A Z driver with 5 V opto inputs may need a buffer. Contacts (enable, arc OK) go between the GPIO and GND.
- **Arc voltage.** Never wire raw arc voltage to the board. Use the cutter's divided output (or an isolated voltage module), divide again so the pin stays under about 2.5 V at the highest arc voltage (the S3's ADC is most linear below that), add an RC filter and a clamp to 3.3 V, and set the divider ratio in the firmware. The Uno build's divider assumes a 5 V ADC, so the ratio changes.

## Building and flashing

```sh
pio run -e esp32s3                    # metric (default)
pio run -e esp32s3_imperial           # IPM
pio run -e esp32s3 -t upload          # flash over the UART USB socket
pio device monitor                    # 115200 baud
```

Set `DEFAULT_VOLTAGEDIVIDER` in `platformio.ini` (`[esp32s3_common]`) to your total ratio from arc volts to volts at GPIO1 before the first arc. The placeholder is 100.

## Serial commands

The upstream commands (`STATUS`, `DEBUG`, `RESET_EEPROM`, `HELP`) work as before; `LCD_RESET` is Uno only. This fork adds these:

| Command | Description |
|---|---|
| `PARAMS` | List the seven settings |
| `PAIR` | Open the pendant pairing window for 2 minutes (as the BOOT button) |
| `LINK` | Show the link: this board's MAC, the paired pendant, the channel, whether the pendant is heard, the pairing window |
| `SET <key> <value>` | Change one setting and save it (1 s later, with the arc off). Keys: `setV` (set voltage, V), `vCorr` (voltage correction), `cutSpd` (cut speed, mm/min or IPM), `spdThr` (speed threshold, 0–1), `kp`, `ki`, `kd`. The ranges are the upstream ones. `vCorr` is only accepted with the arc off. |

The keys are the pendant's NVS keys (FluidDial `src/THC.cpp`).

## Status LED

The board's RGB LED: blue = idle with the pendant heard, white = idle with no pendant, cyan = pairing window open, yellow = arc on, green = THC driving Z, orange = anti-dive or spike hold, red = fault (watchdog not armed or ADC out of range).

## Pendant link

The THC is an ESP-NOW peer of the FluidDial pendant (in the pendant's ESP-NOW mode), on the channel the pendant shares with FluidNC. FluidNC is not involved. The protocol is in [src/ThcLinkProtocol.h](src/ThcLinkProtocol.h); FluidDial has an identical copy.

- **Pairing:** on the pendant, THC Setup > **Pair THC**. The THC accepts pairing for 2 minutes after power-on, or after its **BOOT** button (GPIO0) is held for 3 s, or after the serial `PAIR` command, and only with the arc off. Both sides make a P-256 key pair, swap the public keys in broadcast packets, derive a 16-byte key and use it as an encrypted ESP-NOW peer. The THC saves the pairing (NVS namespace `thclink`) when the pendant's first encrypted packet arrives. A new pairing replaces the old one. A button wired from GPIO0 to GND through the box wall works the same as BOOT.
- **Channel:** the THC follows the pendant. With no pendant packet for 3 s and the arc off, it tries the next channel every 0.7 s, and saves the channel it finds.
- **Running:** the pendant says HELLO every 0.3 s. While it hears the pendant, the THC sends a STATUS every 0.1 s: its state (in the pendant's terms), arc and set voltage, Z correction, X/Y speed and threshold, and the seven settings in use.
- **Settings:** the THC's saved settings are the reference; the pendant shows them. A change made on the pendant arrives as a SET, which goes through the same checks as the serial `SET` (`src/ThcSettings.*`). Each SET carries an HMAC tag made with the pairing key, plus the THC's current nonce, which changes after every accepted SET, so a recorded SET can't be replayed.
- **During a cut** the link only sends STATUS and handles SET. Channel hopping, pairing (the key exchange takes up to about 0.3 s) and NVS writes wait for the arc to be off.
- **Without the pendant** the THC runs on its saved settings.
- **Known limit:** the key exchange is not authenticated, so a device that answers inside the 2-minute window could pair instead of the pendant. Pair with no unknown ESP32 nearby.
- `src/ESPNowCrypto.*` is copied unchanged from FluidDial (by Figamore, GPL v3) for the key exchange.

## Port status

Done (builds; none of it has run on a board yet):

- Pin map in `src/Config.h` (above). The LCD and encoder modules are left out of the S3 build (`build_src_filter`); the S3 entry point is `src/main_esp32.cpp`, the Uno one stays `src/main.cpp`.
- ADC: 12 bits on ADC1 at 11 dB, the voltage from the calibrated `analogReadMilliVolts()`. A full-scale raw reading is rejected, as on the Uno.
- Watchdog: the ESP-IDF task watchdog on the loop task, 6 s, reset on timeout. No 3 s boot window (the S3 is flashed through its ROM loader).
- Settings: one CRC-checked record in NVS (namespace `smartthc`) through Preferences, written with the same 1 s deferral and only with the arc off.
- Step-pulse interrupts in IRAM. `SpeedMonitor` uses its `micros()` path (the S3 has no `DWT->CYCCNT`).
- `src/ThcSettings.*`: shared validate / apply / save for the seven settings, used by the serial `SET` and the pendant link.
- ESP-NOW link to the pendant (`src/ThcLink.*`, see [Pendant link](#pendant-link)): pairing, STATUS and SET. The pendant side is in FluidDial (`src/ThcLink.*`, THC Setup > Pair THC).
- The Uno build is kept: every change is behind `ARDUINO_ARCH_ESP32` and the host test suites list the new file.

To do:

- Test the link on the boards: pairing (power-on window and BOOT button), the channel follow when FluidNC changes channel, settings both ways, and loop timing with the radio sending during a cut (`DEBUG` loop stats).
- Bench test on the board: ADC scaling against a known voltage, loop and PID timing (`DEBUG` prints loop stats every 10 s), Z polarity and the anti-dive lift, as in the upstream bench procedure.
- Z stepping: AccelStepper `runSpeed()` polling up to 5000 steps/s. If the loop timing on the S3 is not good enough, move to FastAccelStepper (hardware timers) and re-tune.
- Re-tune the PID on the S3's ADC.
- `soft_dfu.py` is Uno R4 only; the S3 is flashed over USB with PlatformIO.
