/**
 * SmartTHC - Tunable settings
 */

#include "ThcSettings.h"
#include "EEPROMManager.h"
#include "SpeedMonitor.h"
#include "THCController.h"

#include <ctype.h>

namespace {

const char* const PARAM_KEYS[THC_PARAM_COUNT] = {
    "setV", "vCorr", "cutSpd", "spdThr", "kp", "ki", "kd"
};

bool equalsIgnoreCase(const char* a, const char* b) {
    while (*a && *b) {
        if (tolower(static_cast<unsigned char>(*a)) != tolower(static_cast<unsigned char>(*b))) {
            return false;
        }
        ++a;
        ++b;
    }
    return *a == *b;
}

} // namespace

const char* thcParamKey(ThcParam param) {
    const uint8_t index = static_cast<uint8_t>(param);
    return index < THC_PARAM_COUNT ? PARAM_KEYS[index] : "?";
}

bool thcParamFromKey(const char* key, ThcParam& param) {
    for (uint8_t i = 0; i < THC_PARAM_COUNT; ++i) {
        if (equalsIgnoreCase(key, PARAM_KEYS[i])) {
            param = static_cast<ThcParam>(i);
            return true;
        }
    }
    return false;
}

float readThcParam(ThcParam param, const THCController& thc, const SpeedMonitor& speed) {
    switch (param) {
        case ThcParam::SetVoltage:     return thc.getSetpoint();
        case ThcParam::VoltCorrection: return thc.getCorrectionFactor();
        case ThcParam::CutSpeed:       return speed.getCutSpeed();
        case ThcParam::SpeedThreshold: return speed.getThresholdRatio();
        case ThcParam::Kp:             return static_cast<float>(thc.getKp());
        case ThcParam::Ki:             return static_cast<float>(thc.getKi());
        case ThcParam::Kd:             return static_cast<float>(thc.getKd());
        default:                       return 0.0f;
    }
}

ParamResult applyThcParam(ThcParam param, float value, EEPROMManager& eeprom,
                          THCController& thc, SpeedMonitor& speed) {
    switch (param) {
        case ThcParam::SetVoltage:
            if (!EEPROMManager::validateSetpoint(value)) return ParamResult::OutOfRange;
            thc.setSetpoint(value);
            eeprom.scheduleSaveSetpoint(value);
            return ParamResult::Ok;
        case ThcParam::VoltCorrection:
            if (!EEPROMManager::validateCorrectionFactor(value)) return ParamResult::OutOfRange;
            if (!thc.isIdleForSettings()) return ParamResult::Busy;
            thc.setCorrectionFactor(value);
            eeprom.scheduleSaveCorrectionFactor(value);
            return ParamResult::Ok;
        case ThcParam::CutSpeed:
            if (!EEPROMManager::validateCutSpeed(value)) return ParamResult::OutOfRange;
            speed.setCutSpeed(value);
            eeprom.scheduleSaveCutSpeed(speed.getCutSpeed());
            return ParamResult::Ok;
        case ThcParam::SpeedThreshold:
            if (!EEPROMManager::validateThresholdRatio(value)) return ParamResult::OutOfRange;
            speed.setThresholdRatio(value);
            eeprom.scheduleSaveThresholdRatio(speed.getThresholdRatio());
            return ParamResult::Ok;
        case ThcParam::Kp:
            if (!EEPROMManager::validateKp(value)) return ParamResult::OutOfRange;
            thc.setKp(value);
            eeprom.scheduleSaveKp(thc.getKp());
            return ParamResult::Ok;
        case ThcParam::Ki:
            if (!EEPROMManager::validateKi(value)) return ParamResult::OutOfRange;
            thc.setKi(value);
            eeprom.scheduleSaveKi(thc.getKi());
            return ParamResult::Ok;
        case ThcParam::Kd:
            if (!EEPROMManager::validateKd(value)) return ParamResult::OutOfRange;
            thc.setKd(value);
            eeprom.scheduleSaveKd(thc.getKd());
            return ParamResult::Ok;
        default:
            return ParamResult::UnknownParam;
    }
}

const char* paramResultText(ParamResult result) {
    switch (result) {
        case ParamResult::Ok:           return "ok";
        case ParamResult::UnknownParam: return "unknown parameter";
        case ParamResult::OutOfRange:   return "out of range";
        case ParamResult::Busy:         return "rejected: arc or THC active; retry after the cut";
        default:                        return "error";
    }
}
