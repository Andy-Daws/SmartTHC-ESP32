/**
 * SmartTHC - Tunable settings
 *
 * One place to read, validate, apply and save the seven tunable parameters,
 * shared by the serial SET command and (ESP32 build) the pendant link.
 * The order matches ThcParam in the FluidDial pendant's src/THC.h.
 */

#ifndef THC_SETTINGS_H
#define THC_SETTINGS_H

#include <Arduino.h>

class EEPROMManager;
class THCController;
class SpeedMonitor;

enum class ThcParam : uint8_t {
    SetVoltage,      // V
    VoltCorrection,  // factor
    CutSpeed,        // mm/min, or IPM in imperial builds
    SpeedThreshold,  // ratio 0..1
    Kp,
    Ki,
    Kd,
    Count
};

enum class ParamResult : uint8_t {
    Ok,
    UnknownParam,
    OutOfRange,
    Busy,            // only changed while the arc is off
};

constexpr uint8_t THC_PARAM_COUNT = static_cast<uint8_t>(ThcParam::Count);

// Short key used by the serial SET command and the pendant's NVS keys.
const char* thcParamKey(ThcParam param);
// Case-insensitive lookup of a key. Returns false if unknown.
bool thcParamFromKey(const char* key, ThcParam& param);

float readThcParam(ThcParam param, const THCController& thc, const SpeedMonitor& speed);

// Validate, apply to the running controller, and schedule a deferred save.
// The voltage correction factor changes the filtered voltages, so it is
// only accepted while the THC is idle for settings (Busy otherwise).
ParamResult applyThcParam(ThcParam param, float value, EEPROMManager& eeprom,
                          THCController& thc, SpeedMonitor& speed);

const char* paramResultText(ParamResult result);

#endif // THC_SETTINGS_H
