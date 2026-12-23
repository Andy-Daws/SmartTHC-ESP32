/**
 * SmartTHC - Pendant link (ESP32 builds). See ThcLink.h and ThcLinkProtocol.h.
 */

#include "ThcLink.h"

#if defined(ARDUINO_ARCH_ESP32)

#include "Config.h"
#include "EEPROMManager.h"
#include "ESPNowCrypto.h"
#include "SpeedMonitor.h"
#include "THCController.h"
#include "ThcLinkProtocol.h"
#include "ThcSettings.h"

#include <Preferences.h>
#include <WiFi.h>
#include <esp_now.h>
#include <esp_random.h>
#include <esp_wifi.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <mbedtls/sha256.h>
#include <string.h>

using namespace thclink;

namespace {

constexpr int PAIR_BUTTON_PIN = 0;  // the DevKit's BOOT button (to GND)
constexpr char PREF_NAMESPACE[] = "thclink";
constexpr int RX_QUEUE_DEPTH = 8;
constexpr int MAX_PACKETS_PER_POLL = 4;
const uint8_t BROADCAST_MAC[6] = { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff };

#if USE_IMPERIAL
constexpr float MM_PER_SPEED_UNIT = MM_PER_INCH;
#else
constexpr float MM_PER_SPEED_UNIT = 1.0f;
#endif

struct RxPacket {
    uint8_t src[6];
    uint8_t len;
    uint8_t data[250];
};

QueueHandle_t rxQueue = nullptr;

// Runs in the Wi-Fi task (core 0): queue only.
void onReceive(const uint8_t* mac, const uint8_t* data, int len) {
    if (!rxQueue || !mac || !data || len < 1 || len > 250 || !isThcPacket(data[0])) {
        return;
    }
    RxPacket packet;
    memcpy(packet.src, mac, 6);
    packet.len = static_cast<uint8_t>(len);
    memcpy(packet.data, data, len);
    xQueueSend(rxQueue, &packet, 0);
}

bool registerPeer(const uint8_t mac[6], bool encrypt, const uint8_t key[16]) {
    esp_now_peer_info_t peer = {};
    memcpy(peer.peer_addr, mac, 6);
    peer.channel = 0;  // the current channel, so the peer follows a hop
    peer.ifidx = WIFI_IF_STA;
    peer.encrypt = encrypt;
    if (encrypt) memcpy(peer.lmk, key, 16);
    if (esp_now_is_peer_exist(mac)) {
        if (esp_now_mod_peer(&peer) == ESP_OK) return true;
        esp_now_del_peer(mac);
    }
    return esp_now_add_peer(&peer) == ESP_OK;
}

void removePeer(const uint8_t mac[6]) {
    if (esp_now_is_peer_exist(mac)) esp_now_del_peer(mac);
}

// ThcLinkProtocol.h: LMK = SHA-256(label | secret | pendant MAC | THC MAC)[0..15]
void pairLmk(const uint8_t secret[32], const uint8_t pendantMac[6], const uint8_t thcMac[6],
             uint8_t out[16]) {
    uint8_t buffer[sizeof(LMK_LABEL) - 1 + 32 + 12];
    size_t n = 0;
    memcpy(buffer + n, LMK_LABEL, sizeof(LMK_LABEL) - 1); n += sizeof(LMK_LABEL) - 1;
    memcpy(buffer + n, secret, 32); n += 32;
    memcpy(buffer + n, pendantMac, 6); n += 6;
    memcpy(buffer + n, thcMac, 6); n += 6;
    uint8_t hash[32];
    mbedtls_sha256(buffer, n, hash, 0);
    memcpy(out, hash, 16);
    ESPNowCrypto::secureZero(hash, sizeof(hash));
    ESPNowCrypto::secureZero(buffer, sizeof(buffer));
}

uint32_t freshNonce(uint32_t old) {
    uint32_t n;
    do { n = esp_random(); } while (n == 0 || n == old);
    return n;
}

bool sameMac(const uint8_t* a, const uint8_t* b) { return memcmp(a, b, 6) == 0; }

// The THC's state for the pendant, in the order of the serial gating chain
// (SerialCommand::currentStateLabel()). Keep the two in step.
State linkState(const THCController& thc, const SpeedMonitor& speed) {
    if (!thc.isWatchdogReady() || !thc.isAdcVoltageValid()) return State::Fault;
    if (!thc.isPlasmaActive())                return State::Idle;
    if (!thc.isPlasmaStabilized())            return State::WaitArc;
    if (!thc.isTHCOff() || !thc.isEnableLow()) return State::Off;
    if (!thc.isArcDetected())                 return State::WaitArc;
    if (!thc.isThcOnReStabilized())           return State::Off;
    if (!speed.isSpeedOK() || !thc.isCutMotionGateReady()) return State::SpeedLow;
    if (thc.isTHCActive() && !thc.isZOwnershipReady()) return State::WaitRelay;
    if (thc.isAntiDiveActive() || thc.isAntiDiveHolding()) return State::AntiDive;
    if (thc.isSpikeHolding())                 return State::SpikeHold;
    return State::Active;
}

// Settings on the wire: cut speed in mm/min
float toWire(ThcParam param, float value) {
    return param == ThcParam::CutSpeed ? value * MM_PER_SPEED_UNIT : value;
}
float fromWire(ThcParam param, float value) {
    return param == ThcParam::CutSpeed ? value / MM_PER_SPEED_UNIT : value;
}

void macText(const uint8_t mac[6], char out[18]) {
    snprintf(out, 18, "%02x:%02x:%02x:%02x:%02x:%02x", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
}

}  // namespace

void ThcLink::log(const char* message) const {
    if (logFn) logFn(message);
}

bool ThcLink::begin() {
    pinMode(PAIR_BUTTON_PIN, INPUT_PULLUP);

    WiFi.persistent(false);
    WiFi.mode(WIFI_STA);
    WiFi.disconnect();
    esp_wifi_set_ps(WIFI_PS_NONE);
    esp_wifi_get_mac(WIFI_IF_STA, ownMac);

    rxQueue = xQueueCreate(RX_QUEUE_DEPTH, sizeof(RxPacket));
    if (!rxQueue || esp_now_init() != ESP_OK) {
        log("Link: ESP-NOW start failed; running on saved settings");
        return false;
    }
    // The pendant's PMK (ESPNowCrypto), so both sides encrypt alike
    uint8_t pmk[16];
    ESPNowCrypto::derivePmk(pmk);
    const bool pmkOk = esp_now_set_pmk(pmk) == ESP_OK;
    ESPNowCrypto::secureZero(pmk, sizeof(pmk));
    if (!pmkOk || esp_now_register_recv_cb(onReceive) != ESP_OK) {
        log("Link: ESP-NOW setup failed; running on saved settings");
        esp_now_deinit();
        return false;
    }
    registerPeer(BROADCAST_MAC, false, nullptr);

    Preferences prefs;
    if (prefs.begin(PREF_NAMESPACE, true)) {
        if (prefs.getBytes("peer", peerMac, 6) == 6 && prefs.getBytes("lmk", lmk, 16) == 16) {
            paired = registerPeer(peerMac, true, lmk);
        }
        savedChannel = prefs.getUChar("chan", 0);
        prefs.end();
    }
    currentChannel = (savedChannel >= 1 && savedChannel <= 13) ? savedChannel : HOP_ORDER[0];
    esp_wifi_set_channel(currentChannel, WIFI_SECOND_CHAN_NONE);

    nonce = freshNonce(0);
    ready = true;
    const uint32_t now = millis();
    lastHop = now;
    openPairing(now);
    log(paired ? "Link: ready, paired; pairing window open 2 min"
               : "Link: ready, not paired; pairing window open 2 min");
    return true;
}

void ThcLink::openPairing(uint32_t now) {
    if (!ready) return;
    pairUntil = (now + PAIR_WINDOW) | 1;
    log("Link: pairing window open (2 min): pick Pair THC on the pendant");
}

bool ThcLink::isPendantPresent(uint32_t now) const {
    return heardEver && now - lastHeard < PENDANT_PRESENT;
}

void ThcLink::poll(uint32_t now, EEPROMManager& eeprom, THCController& thc,
                   SpeedMonitor& speed, float& tempCorrectionFactor) {
    if (!ready) return;

    // BOOT button held 3 s: open the pairing window
    if (digitalRead(PAIR_BUTTON_PIN) == LOW) {
        if (buttonDownSince == 0) buttonDownSince = now | 1;
        if (!buttonLatched && now - buttonDownSince >= PAIR_BUTTON_HOLD) {
            buttonLatched = true;
            openPairing(now);
        }
    } else {
        buttonDownSince = 0;
        buttonLatched = false;
    }

    if (pairUntil && static_cast<int32_t>(now - pairUntil) >= 0) {
        pairUntil = 0;
        if (candidate) {
            if (!paired || !sameMac(candMac, peerMac)) removePeer(candMac);
            else registerPeer(peerMac, true, lmk);
            candidate = false;
            ESPNowCrypto::secureZero(candLmk, sizeof(candLmk));
        }
        log("Link: pairing window closed");
    }

    RxPacket packet;
    for (int i = 0; i < MAX_PACKETS_PER_POLL && xQueueReceive(rxQueue, &packet, 0) == pdTRUE; ++i) {
        handlePacket(packet.src, packet.data, packet.len, now, eeprom, thc, speed, tempCorrectionFactor);
    }

    // Follow the pendant's channel: hop while unheard, only with the arc off
    const bool radioIdle = thc.isIdleForSettings() && !thc.isPlasmaActive();
    if (radioIdle && (paired || pairUntil) && (!heardEver || now - lastHeard >= HOP_AFTER) &&
        now - lastHop >= HOP_DWELL) {
        lastHop = now;
        hop();
    }

    if ((paired || candidate) && isPendantPresent(now) && now - lastStatus >= STATUS_INTERVAL) {
        lastStatus = now;
        sendStatus(thc, speed, eeprom);
    }
}

void ThcLink::hop() {
    hopIndex = (hopIndex + 1) % sizeof(HOP_ORDER);
    currentChannel = HOP_ORDER[hopIndex];
    esp_wifi_set_channel(currentChannel, WIFI_SECOND_CHAN_NONE);
}

void ThcLink::saveChannelIfIdle(const THCController& thc) {
    if (currentChannel == savedChannel || !thc.isIdleForSettings() || thc.isPlasmaActive()) return;
    Preferences prefs;
    if (prefs.begin(PREF_NAMESPACE, false)) {
        prefs.putUChar("chan", currentChannel);
        prefs.end();
        savedChannel = currentChannel;
    }
}

void ThcLink::handlePacket(const uint8_t* src, const uint8_t* data, int len, uint32_t now,
                           EEPROMManager& eeprom, THCController& thc, SpeedMonitor& speed,
                           float& tempCorrectionFactor) {
    if (len < 2 || data[1] != VERSION) return;
    switch (data[0]) {
        case PKT_PAIR_REQUEST: handlePairRequest(src, data, len, now, thc); break;
        case PKT_HELLO:
            if (len == sizeof(Hello)) handleHello(src, now, thc);
            break;
        case PKT_SET:
            if (paired && sameMac(src, peerMac)) {
                lastHeard = now;
                handleSet(src, data, len, eeprom, thc, speed, tempCorrectionFactor);
            }
            break;
        default: break;
    }
}

void ThcLink::handlePairRequest(const uint8_t* src, const uint8_t* data, int len, uint32_t now,
                                const THCController& thc) {
    if (len != sizeof(PairRequest) || !pairUntil) return;
    const auto* request = reinterpret_cast<const PairRequest*>(data);
    if (memcmp(request->magic, MAGIC, sizeof(MAGIC)) != 0) return;
    if (!thc.isIdleForSettings() || thc.isPlasmaActive()) return;  // never during a cut

    lastHeard = now;  // stay on this channel
    heardEver = true;

    // A repeat of the request being answered: send the same reply again
    if (candidate && sameMac(src, candMac) &&
        memcmp(request->pubkey, candRequestKey, PUBKEY_SIZE) == 0) {
        esp_now_send(BROADCAST_MAC, candReply, sizeof(candReply));
        return;
    }

    uint8_t privateKey[ESPNowCrypto::ECDH_PRIVATE_KEY_SIZE];
    uint8_t secret[ESPNowCrypto::ECDH_SHARED_SECRET_SIZE];
    PairReply reply = {};
    reply.type = PKT_PAIR_REPLY;
    reply.version = VERSION;
    memcpy(reply.magic, MAGIC, sizeof(MAGIC));
    strncpy(reply.firmware, FIRMWARE_VERSION, sizeof(reply.firmware) - 1);

    const bool ok = ESPNowCrypto::generateEcdhKeypair(privateKey, reply.pubkey) &&
                    ESPNowCrypto::deriveEcdhSharedSecret(privateKey, request->pubkey, secret);
    ESPNowCrypto::secureZero(privateKey, sizeof(privateKey));
    if (!ok) {
        ESPNowCrypto::secureZero(secret, sizeof(secret));
        log("Link: pairing key exchange failed");
        return;
    }

    // A previous candidate that never said HELLO
    if (candidate && !sameMac(candMac, src) && !(paired && sameMac(candMac, peerMac))) {
        removePeer(candMac);
    }
    pairLmk(secret, src, ownMac, candLmk);
    ESPNowCrypto::secureZero(secret, sizeof(secret));
    memcpy(candMac, src, 6);
    memcpy(candRequestKey, request->pubkey, PUBKEY_SIZE);
    static_assert(sizeof(reply) == sizeof(candReply), "reply cache size");
    memcpy(candReply, &reply, sizeof(reply));
    candidate = registerPeer(candMac, true, candLmk);
    if (!candidate) {
        log("Link: could not add the pendant as a peer");
        return;
    }
    esp_now_send(BROADCAST_MAC, candReply, sizeof(candReply));

    char mac[18];
    macText(src, mac);
    char line[64];
    snprintf(line, sizeof(line), "Link: pairing with pendant %s", mac);
    log(line);
}

void ThcLink::handleHello(const uint8_t* src, uint32_t now, const THCController& thc) {
    if (candidate && sameMac(src, candMac)) {
        commitCandidate(thc);
    } else if (!paired || !sameMac(src, peerMac)) {
        return;
    }
    lastHeard = now;
    heardEver = true;
    saveChannelIfIdle(thc);
}

void ThcLink::commitCandidate(const THCController& thc) {
    if (paired && !sameMac(peerMac, candMac)) {
        removePeer(peerMac);
    }
    memcpy(peerMac, candMac, 6);
    memcpy(lmk, candLmk, 16);
    ESPNowCrypto::secureZero(candLmk, sizeof(candLmk));
    paired = true;
    candidate = false;
    pairUntil = 0;
    haveLastSet = false;
    nonce = freshNonce(nonce);

    Preferences prefs;
    if (prefs.begin(PREF_NAMESPACE, false)) {
        prefs.putBytes("peer", peerMac, 6);
        prefs.putBytes("lmk", lmk, 16);
        prefs.putUChar("chan", currentChannel);
        prefs.end();
        savedChannel = currentChannel;
    }
    (void)thc;

    char mac[18];
    macText(peerMac, mac);
    char line[64];
    snprintf(line, sizeof(line), "Link: paired with pendant %s, channel %u", mac, currentChannel);
    log(line);
}

void ThcLink::handleSet(const uint8_t* src, const uint8_t* data, int len,
                        EEPROMManager& eeprom, THCController& thc, SpeedMonitor& speed,
                        float& tempCorrectionFactor) {
    if (len != sizeof(Set)) return;
    Set set;
    memcpy(&set, data, sizeof(set));
    if (!ESPNowCrypto::verifyPairingAuthTag(lmk, data, offsetof(Set, tag), set.tag)) {
        log("Link: SET with a bad tag ignored");
        return;
    }

    // The pendant's resend of the last SET: same answer, not applied again
    if (haveLastSet && set.seq == lastSetSeq && set.nonce == lastSetNonce &&
        ESPNowCrypto::constantTimeEquals(set.tag, lastSetTag, TAG_SIZE)) {
        esp_now_send(src, lastSetReply, sizeof(lastSetReply));
        return;
    }
    if (set.nonce != nonce) {
        log("Link: stale SET ignored");
        return;
    }

    SetReply reply = {};
    reply.type = PKT_SET_REPLY;
    reply.version = VERSION;
    reply.seq = set.seq;
    reply.param = set.param;
    if (set.param < THC_PARAM_COUNT) {
        const ThcParam param = static_cast<ThcParam>(set.param);
        const ParamResult result = applyThcParam(param, fromWire(param, set.value), eeprom, thc, speed);
        if (result == ParamResult::Ok && param == ThcParam::VoltCorrection) {
            tempCorrectionFactor = thc.getCorrectionFactor();
        }
        reply.result = static_cast<uint8_t>(result);
        reply.value = toWire(param, readThcParam(param, thc, speed));

        char line[64];
        snprintf(line, sizeof(line), "Link: SET %s %.3f: %s", thcParamKey(param),
                 static_cast<double>(fromWire(param, set.value)), paramResultText(result));
        log(line);
    } else {
        reply.result = static_cast<uint8_t>(Result::UnknownParam);
    }

    haveLastSet = true;
    lastSetSeq = set.seq;
    lastSetNonce = set.nonce;
    memcpy(lastSetTag, set.tag, TAG_SIZE);
    static_assert(sizeof(reply) == sizeof(lastSetReply), "reply cache size");
    memcpy(lastSetReply, &reply, sizeof(reply));
    nonce = freshNonce(nonce);
    lastStatus = 0;  // send the new nonce now
    esp_now_send(src, lastSetReply, sizeof(lastSetReply));
}

void ThcLink::sendStatus(THCController& thc, const SpeedMonitor& speed, const EEPROMManager& eeprom) {
    Status status = {};
    status.type = PKT_STATUS;
    status.version = VERSION;
    status.state = static_cast<uint8_t>(linkState(thc, speed));
    status.flags = (thc.isPlasmaActive() ? STATUS_ARC_OK : 0) |
                   (USE_IMPERIAL ? STATUS_IMPERIAL : 0) |
                   (pairUntil ? STATUS_PAIRING_OPEN : 0) |
                   (eeprom.isSavePending() ? STATUS_SAVE_PENDING : 0);
    status.seq = ++statusSeq;
    status.nonce = nonce;
    status.arc_v = thc.getFastVoltage();
    status.target_v = thc.getSetpoint();
    status.z_mm = thc.getZDeltaMm();
    status.speed_mm_min = speed.getFilteredSpeed() * MM_PER_SPEED_UNIT;
    status.thresh_mm_min = speed.getThresholdSpeed() * MM_PER_SPEED_UNIT;
    for (uint8_t i = 0; i < NUM_PARAMS && i < THC_PARAM_COUNT; ++i) {
        const ThcParam param = static_cast<ThcParam>(i);
        status.params[i] = toWire(param, readThcParam(param, thc, speed));
    }
    esp_now_send(candidate ? candMac : peerMac, reinterpret_cast<const uint8_t*>(&status), sizeof(status));
}

void ThcLink::printInfo(Print& out, uint32_t now) const {
    char mac[18];
    out.print("link_ready="); out.println(ready ? "yes" : "no");
    macText(ownMac, mac);
    out.print("link_thc_mac="); out.println(mac);
    out.print("link_paired="); out.println(paired ? "yes" : "no");
    if (paired) {
        macText(peerMac, mac);
        out.print("link_pendant_mac="); out.println(mac);
    }
    out.print("link_channel="); out.println(currentChannel);
    out.print("link_pendant_present="); out.println(isPendantPresent(now) ? "yes" : "no");
    out.print("link_pairing_open="); out.println(pairUntil ? "yes" : "no");
    if (pairUntil) {
        out.print("link_pairing_s_left="); out.println((pairUntil - now) / 1000);
    }
}

#endif // ARDUINO_ARCH_ESP32
