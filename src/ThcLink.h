/**
 * SmartTHC - Pendant link (ESP32 builds)
 *
 * ESP-NOW link to the FluidDial pendant: pairing, status reports and
 * settings. The packet formats and the rules are in ThcLinkProtocol.h.
 *
 * All of it runs from the Arduino loop (poll()), so the THC objects are only
 * touched from one task. The ESP-NOW receive callback only queues packets.
 * Channel hopping and pairing (an ECDH key, ~0.1-0.3 s) only happen with the
 * arc off; during a cut the link only sends STATUS and handles SET.
 */

#ifndef THC_LINK_H
#define THC_LINK_H

#include <Arduino.h>

#if defined(ARDUINO_ARCH_ESP32)

class EEPROMManager;
class THCController;
class SpeedMonitor;

class ThcLink {
public:
    // Call once in setup(), after the THC modules. Opens the pairing window.
    bool begin();

    // Call every loop.
    void poll(uint32_t now, EEPROMManager& eeprom, THCController& thc,
              SpeedMonitor& speed, float& tempCorrectionFactor);

    void openPairing(uint32_t now);  // also opened by the BOOT button (held 3 s)

    bool isReady() const { return ready; }
    bool isPaired() const { return paired; }
    bool isPairingOpen() const { return pairUntil != 0; }
    bool isPendantPresent(uint32_t now) const;
    uint8_t channel() const { return currentChannel; }

    // LINK serial command
    void printInfo(Print& out, uint32_t now) const;

    // Optional log sink (SerialCommand::logMessage)
    void setLogger(void (*fn)(const char*)) { logFn = fn; }

private:
    bool ready = false;

    // Pairing in use
    bool paired = false;
    uint8_t peerMac[6] = {};
    uint8_t lmk[16] = {};
    uint8_t savedChannel = 0;

    // Pairing in progress: a pendant answered, waiting for its first HELLO
    bool candidate = false;
    uint8_t candMac[6] = {};
    uint8_t candLmk[16] = {};
    uint8_t candRequestKey[65] = {};
    uint8_t candReply[83] = {};

    uint8_t ownMac[6] = {};
    uint8_t currentChannel = 1;
    uint32_t pairUntil = 0;       // 0 = window closed
    uint32_t buttonDownSince = 0;
    bool buttonLatched = false;

    uint32_t lastHeard = 0;       // last good packet from the pendant (or candidate)
    bool heardEver = false;
    uint32_t lastHop = 0;
    uint8_t hopIndex = 0;
    uint32_t lastStatus = 0;
    uint16_t statusSeq = 0;

    // SET freshness (ThcLinkProtocol.h)
    uint32_t nonce = 0;
    bool haveLastSet = false;
    uint16_t lastSetSeq = 0;
    uint32_t lastSetNonce = 0;
    uint8_t lastSetTag[16] = {};
    uint8_t lastSetReply[10] = {};

    void (*logFn)(const char*) = nullptr;

    void log(const char* message) const;
    void handlePacket(const uint8_t* src, const uint8_t* data, int len, uint32_t now,
                      EEPROMManager& eeprom, THCController& thc, SpeedMonitor& speed,
                      float& tempCorrectionFactor);
    void handlePairRequest(const uint8_t* src, const uint8_t* data, int len, uint32_t now,
                           const THCController& thc);
    void handleHello(const uint8_t* src, uint32_t now, const THCController& thc);
    void handleSet(const uint8_t* src, const uint8_t* data, int len,
                   EEPROMManager& eeprom, THCController& thc, SpeedMonitor& speed,
                   float& tempCorrectionFactor);
    void commitCandidate(const THCController& thc);
    void sendStatus(THCController& thc, const SpeedMonitor& speed, const EEPROMManager& eeprom);
    void hop();
    void saveChannelIfIdle(const THCController& thc);
};

#endif // ARDUINO_ARCH_ESP32

#endif // THC_LINK_H
