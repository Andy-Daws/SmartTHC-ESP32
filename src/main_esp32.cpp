/**
 * SmartTHC - Main (ESP32-S3)
 *
 * ESP32-S3-DevKitC-1U build: no LCD or encoder. Settings come from the
 * FluidDial pendant over ESP-NOW (ThcLink) or from the serial SET command,
 * and are kept in NVS. The control loop and the link's packet handling run
 * in the Arduino loop task on core 1; the Wi-Fi task runs on core 0.
 *
 * The Uno R4 Minima build uses main.cpp.
 */

#include <Arduino.h>

#if defined(ARDUINO_ARCH_ESP32)

#include <esp_task_wdt.h>
#include "Config.h"
#include "SpeedMonitor.h"
#include "EEPROMManager.h"
#include "THCController.h"
#include "SerialCommand.h"
#include "ThcLink.h"

// ============================================================================
// MODULE INSTANCES
// ============================================================================

SpeedMonitor speedMonitor;
EEPROMManager eeprom;
THCController thc;
SerialCommand serialCmd;
ThcLink pendantLink;

// ============================================================================
// GLOBAL VARIABLES
// ============================================================================

// SerialCommand keeps this in step with the correction factor in use.
// (On the Uno it is the LCD's working copy.)
float tempCorrectionFactor = DEFAULT_CORRECTION_FACTOR;

unsigned long lastPidTime = 0;

// Loop stats
unsigned long statsWindowStart = 0;
unsigned long previousLoopStartUs = 0;
unsigned long loopExecutionTimeSum = 0;
unsigned int loopCount = 0;
unsigned long maxLoopUs = 0;
unsigned long maxPidGapUs = 0;

// Status LED
unsigned long lastLedTime = 0;
uint32_t ledColour = 0xFFFFFFFFu;

// ============================================================================
// HELPERS
// ============================================================================

static void linkLog(const char* message) {
    serialCmd.logMessage(message);
}

// Serial commands for the pendant link
static bool linkCommand(const char* command, Print& out) {
    if (strcmp(command, "PAIR") == 0) {
        pendantLink.openPairing(millis());
        out.println("Pairing window open (2 min): pick Pair THC on the pendant");
        return true;
    }
    if (strcmp(command, "LINK") == 0) {
        pendantLink.printInfo(out, millis());
        return true;
    }
    return false;
}

static bool armWatchdog() {
    // The ESP-IDF task watchdog, armed for this (loop) task. A hang resets
    // the board; the relays' pull-ups hand Z back to FluidNC during reset.
    const uint32_t timeoutS = (WDT_TIMEOUT_MS + 999) / 1000;
    if (esp_task_wdt_init(timeoutS, true) != ESP_OK) {
        return false;
    }
    const esp_err_t added = esp_task_wdt_add(nullptr);
    if (added != ESP_OK && added != ESP_ERR_INVALID_ARG) {  // INVALID_ARG: already added
        return false;
    }
    return esp_task_wdt_status(nullptr) == ESP_OK;
}

static void updateStatusLed(unsigned long currentTime) {
#if STATUS_LED_PIN >= 0
    if (currentTime - lastLedTime < 100) {
        return;
    }
    lastLedTime = currentTime;

    // Dim colours: red = fault, orange = anti-dive / spike hold,
    // green = THC driving Z, yellow = arc on, cyan = pairing window open,
    // blue = idle with the pendant linked, white = idle, no pendant.
    uint32_t colour;
    if (!thc.isWatchdogReady() || !thc.isAdcVoltageValid()) {
        colour = 0x200000;
    } else if (thc.isAntiDiveActive() || thc.isSpikeHolding()) {
        colour = 0x200800;
    } else if (thc.isZOwnershipReady()) {
        colour = 0x002000;
    } else if (thc.isPlasmaActive()) {
        colour = 0x141400;
    } else if (pendantLink.isPairingOpen()) {
        colour = 0x001414;
    } else if (pendantLink.isPendantPresent(currentTime)) {
        colour = 0x000018;
    } else {
        colour = 0x080808;
    }
    if (colour != ledColour) {
        ledColour = colour;
        neopixelWrite(STATUS_LED_PIN, (colour >> 16) & 0xFF, (colour >> 8) & 0xFF, colour & 0xFF);
    }
#else
    (void)currentTime;
#endif
}

// ============================================================================
// SETUP
// ============================================================================

void setup() {
    serialCmd.begin(115200);
    serialCmd.logMessage("SmartTHC (ESP32-S3) - Initializing...");

    // Settings from NVS
    eeprom.begin();
    THCParameters params;
    eeprom.loadParameters(params);

    thc.setSetpoint(params.setpoint);
    thc.setCorrectionFactor(params.correctionFactor);
    tempCorrectionFactor = params.correctionFactor;

    speedMonitor.setCutSpeed(params.cutSpeed);
    speedMonitor.setThresholdRatio(params.thresholdRatio);

    thc.setKp(params.kp);
    thc.setKi(params.ki);
    thc.setKd(params.kd);

    // Module init
    speedMonitor.begin();
    thc.begin();
    thc.setSpeedMonitor(&speedMonitor);

    // Pendant link (the THC runs on its saved settings without it)
    pendantLink.setLogger(linkLog);
    pendantLink.begin();
    serialCmd.setExtraCommandHandler(linkCommand, "          PAIR (open the pendant pairing window), LINK");

    // No boot delay is needed: the S3 is flashed through its ROM loader.
    const bool watchdogReady = armWatchdog();
    thc.setWatchdogReady(watchdogReady);
    serialCmd.logMessage(watchdogReady ? "SmartTHC - WDT armed; ready"
                                       : "SmartTHC - WDT failed; Z inhibited");
    statsWindowStart = millis();
    previousLoopStartUs = lastPidTime = micros();
}

// ============================================================================
// MAIN LOOP
// ============================================================================

void loop() {
    esp_task_wdt_reset();
    unsigned long loopStartUs = micros();
    unsigned long loopIntervalUs = loopStartUs - previousLoopStartUs;
    previousLoopStartUs = loopStartUs;
    loopExecutionTimeSum += loopIntervalUs;
    if (loopIntervalUs > maxLoopUs) maxLoopUs = loopIntervalUs;
    loopCount++;
    unsigned long currentTime = millis();

    // 1. Speed monitor
    speedMonitor.update(currentTime);

    // 2. THC controller (PID, anti-dive, relays) at 1 kHz
    unsigned long currentMicros = micros();
    unsigned long pidGapUs = currentMicros - lastPidTime;
    if (pidGapUs >= PID_INTERVAL_US) {
        if (pidGapUs > maxPidGapUs) maxPidGapUs = pidGapUs;
        thc.update(currentTime);
        lastPidTime = currentMicros;
        // No display to notify; serial DEBUG reports anti-dive events.
        thc.clearAntiDiveJustActivated();
    }

    // 3. Step the Z motor as often as possible
    thc.runMotor();

    // 4. Serial commands and logging
    serialCmd.update(&eeprom, &thc, &speedMonitor, nullptr, tempCorrectionFactor);
    serialCmd.logStatus(currentTime, &thc, &speedMonitor);

    // 5. Pendant link: status out, settings in
    pendantLink.poll(currentTime, eeprom, thc, speedMonitor, tempCorrectionFactor);

    // 6. Deferred settings saves, only with the arc off (an NVS write
    //    briefly stalls the flash cache)
    if (thc.isIdleForSettings()) {
        eeprom.update();
    }

    // 7. Status LED
    updateStatusLed(currentTime);

    // 8. Execution stats
    if (currentTime - statsWindowStart >= LOOP_LOG_INTERVAL) {
        unsigned long avgLoopTime = loopExecutionTimeSum / loopCount;
        serialCmd.logLoopStats(currentTime, avgLoopTime, maxLoopUs, maxPidGapUs);
        statsWindowStart = currentTime;
        loopExecutionTimeSum = 0;
        loopCount = 0;
        maxLoopUs = 0;
        maxPidGapUs = 0;
    }
}

#endif // ARDUINO_ARCH_ESP32
