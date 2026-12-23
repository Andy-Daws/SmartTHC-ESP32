# SmartTHC on an ESP32-S3 DevKit

This fork (branch `Version_1`) ports SmartTHC from the Arduino Uno R4 Minima to an **ESP32-S3 development board with a u.FL antenna socket**. It is for a FluidNC plasma table with the FluidDial pendant. The firmware port has not started yet; this page is the hardware plan it will follow.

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

## Firmware changes the port needs

Found when reviewing v2.8.0 for the port:

- Pin map in `src/Config.h` (above), and drop the LCD and encoder code.
- ADC: 12 bits, read on ADC1 with calibration (`analogReadMilliVolts`), instead of `analogReadResolution(14)`. Re-tune the PID afterwards.
- Watchdog: the ESP-IDF task watchdog instead of the Uno R4 WDT.
- Settings storage: NVS (Preferences) instead of the R4's EEPROM emulation.
- Timing: `SpeedMonitor` uses `DWT->CYCCNT`, which the S3 does not have (its `micros()` fallback works).
- Z stepping: AccelStepper `runSpeed()` polling up to 5000 steps/s; consider FastAccelStepper (hardware timers) and re-tune.
- Cores: control loop and step output on core 1, ESP-NOW on core 0.
- ESP-NOW: send status reports to the pendant and accept settings from it (the message format is still to be defined). The pendant side is the THC screens in [FluidDial](https://github.com/Andy-Daws/FluidDial) (`src/THC.h`).
- `soft_dfu.py` is Uno R4 only; the S3 is flashed over USB with PlatformIO.
