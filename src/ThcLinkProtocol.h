// ThcLinkProtocol.h - the ESP-NOW link between the FluidDial pendant and the
// SmartTHC-ESP32 torch height controller.
//
// This file is shared: keep the copies in FluidDial (src/ThcLinkProtocol.h)
// and SmartTHC-ESP32 (src/ThcLinkProtocol.h) identical. Raise VERSION when a
// packet layout changes. GPL v3, as both projects.
//
// The THC is a peer of the pendant on FluidNC's Wi-Fi channel; FluidNC is not
// involved. The pendant's own FluidNC link (PeerLink.cpp) uses packet types
// 0x01-0x08, so this link uses 0x40-0x4F.
//
// Pairing (plain packets, then an encrypted peer):
//   1. Pendant: "Pair THC" broadcasts PAIR_REQUEST (its P-256 public key)
//      every 250 ms on its channel.
//   2. THC: only while its pairing window is open (2 minutes after power-on,
//      or after its BOOT button is held 3 s) and the arc is off. It hops the
//      channels until it hears the request, then broadcasts PAIR_REPLY
//      (its public key); the pendant takes the THC's MAC from it. Both
//      pairing packets are broadcasts, so neither side has to switch a peer
//      between plain and encrypted during the exchange.
//   3. Both derive the same 16-byte LMK from the ECDH secret (pairLmk() in
//      ThcLink.cpp on each side) and register each other as an encrypted
//      ESP-NOW peer. The pendant sends HELLO; the THC answers with STATUS.
//      The THC saves the pairing on the first good HELLO, the pendant on the
//      first good STATUS. A packet with the wrong key never arrives.
//
//   LMK = first 16 bytes of SHA-256(LMK_LABEL | ECDH secret (32) |
//                                   pendant STA MAC (6) | THC STA MAC (6))
//
// Running (encrypted):
//   Pendant -> THC  HELLO every 300 ms: "I am here". The THC follows the
//                   pendant's channel: with no pendant packet for 3 s and the
//                   arc off, it hops to the next channel every 700 ms.
//   THC -> pendant  STATUS every 100 ms while it has heard the pendant in the
//                   last 1.5 s: its state, readings and the seven settings in
//                   use. The THC's settings are the reference; the pendant
//                   shows them.
//   Pendant -> THC  SET when a setting is changed on the pendant; the THC
//                   validates, applies and saves it, and answers SET_REPLY.
//                   The pendant resends after 400 ms without a reply (3 tries).
//
// A SET moves the torch, so it is checked on its own, not only by the ESP-NOW
// encryption: it carries an HMAC-SHA256 tag (first 16 bytes, key = the LMK)
// over the bytes before the tag, and the THC's current nonce from STATUS. The
// THC takes a new random nonce after each accepted SET, so a recorded SET
// cannot be played back. A resend of the last accepted SET (same seq, nonce
// and tag) gets the same SET_REPLY again and is not applied twice. One SET is
// in flight at a time; the next waits for a STATUS with the new nonce.
//
// Known limit: the key exchange is not authenticated, so a device that answers
// inside the THC's pairing window could pair in the pendant's place. Pair
// with no unknown ESP32 nearby, and keep the window short.
//
// Units on the wire: volts, mm, mm/min (an imperial THC build converts), the
// speed threshold as a 0..1 ratio. Little-endian floats (both are ESP32s).

#pragma once

#include <stddef.h>
#include <stdint.h>

namespace thclink {

constexpr uint8_t VERSION = 1;

constexpr uint8_t PKT_PAIR_REQUEST = 0x40;  // pendant -> broadcast, plain
constexpr uint8_t PKT_PAIR_REPLY   = 0x41;  // THC -> pendant, plain
constexpr uint8_t PKT_HELLO        = 0x42;  // pendant -> THC, encrypted
constexpr uint8_t PKT_STATUS       = 0x43;  // THC -> pendant, encrypted
constexpr uint8_t PKT_SET          = 0x44;  // pendant -> THC, encrypted
constexpr uint8_t PKT_SET_REPLY    = 0x45;  // THC -> pendant, encrypted

inline bool isThcPacket(uint8_t type) { return type >= 0x40 && type <= 0x4F; }

constexpr char   LMK_LABEL[]  = "smartthc-link-lmk-v1";
constexpr size_t PUBKEY_SIZE  = 65;  // uncompressed P-256 point
constexpr uint8_t MAGIC[4]    = { 'S', 'T', 'H', 'C' };
constexpr uint8_t NUM_PARAMS  = 7;

// Timing (ms)
constexpr uint32_t PAIR_REQUEST_INTERVAL = 250;
constexpr uint32_t HELLO_INTERVAL        = 300;
constexpr uint32_t STATUS_INTERVAL       = 100;
constexpr uint32_t PENDANT_PRESENT       = 1500;  // THC: send STATUS while heard this recently
constexpr uint32_t HOP_AFTER             = 3000;  // THC: start hopping after this long unheard
constexpr uint32_t HOP_DWELL             = 700;   // THC: time on each channel while hopping
constexpr uint32_t PAIR_WINDOW           = 120000;
constexpr uint32_t PAIR_BUTTON_HOLD      = 3000;
constexpr uint32_t SET_RETRY             = 400;
constexpr uint8_t  SET_TRIES             = 3;

// Channel order for hopping (as the pendant's own reconnect probe)
constexpr uint8_t HOP_ORDER[13] = { 6, 11, 1, 2, 3, 4, 5, 7, 8, 9, 10, 12, 13 };

// The THC's state, in the pendant's ThcState order (FluidDial src/THC.h)
enum class State : uint8_t {
    Idle,       // no cut: FluidNC owns Z
    WaitArc,    // torch on, waiting for a stable arc
    WaitRelay,  // handing Z over to the THC
    Active,     // correcting the height
    SpeedLow,   // below the speed threshold (corners): height held
    AntiDive,   // anti-dive lift or hold
    SpikeHold,  // voltage spike: height held
    Off,        // THC switched off (enable input or THC_OFF signal)
    Fault,      // ADC invalid or watchdog not armed
};

// The settings, in the pendant's ThcParam order
enum Param : uint8_t { SetVoltage, VoltCorrection, CutSpeed, SpeedThreshold, Kp, Ki, Kd };

// SET_REPLY result (as SmartTHC's ParamResult)
enum class Result : uint8_t { Ok, UnknownParam, OutOfRange, Busy };

// STATUS flags
constexpr uint8_t STATUS_ARC_OK       = 0x01;  // arc OK (input or derived)
constexpr uint8_t STATUS_IMPERIAL     = 0x02;  // the THC build works in IPM
constexpr uint8_t STATUS_PAIRING_OPEN = 0x04;  // the THC's pairing window is open
constexpr uint8_t STATUS_SAVE_PENDING = 0x08;  // a changed setting is not saved yet

constexpr size_t TAG_SIZE = 16;  // SET authentication tag

struct __attribute__((packed)) PairRequest {
    uint8_t type;     // PKT_PAIR_REQUEST
    uint8_t version;  // VERSION
    uint8_t magic[4];
    uint8_t pubkey[PUBKEY_SIZE];
};

struct __attribute__((packed)) PairReply {
    uint8_t type;     // PKT_PAIR_REPLY
    uint8_t version;
    uint8_t magic[4];
    uint8_t pubkey[PUBKEY_SIZE];
    char    firmware[12];  // SmartTHC version, NUL-terminated
};

struct __attribute__((packed)) Hello {
    uint8_t type;  // PKT_HELLO
    uint8_t version;
    uint8_t flags;  // none yet
};

struct __attribute__((packed)) Status {
    uint8_t  type;  // PKT_STATUS
    uint8_t  version;
    uint8_t  state;  // State
    uint8_t  flags;  // STATUS_*
    uint16_t seq;
    uint32_t nonce;          // a SET must carry this; new after each accepted SET
    float    arc_v;          // measured arc voltage (corrected)
    float    target_v;       // set voltage in use
    float    z_mm;           // Z correction since the cut started
    float    speed_mm_min;   // measured X/Y speed
    float    thresh_mm_min;  // below this the height is held
    float    params[NUM_PARAMS];  // settings in use (cut speed in mm/min)
};

struct __attribute__((packed)) Set {
    uint8_t  type;  // PKT_SET
    uint8_t  version;
    uint16_t seq;
    uint8_t  param;  // Param
    float    value;  // cut speed in mm/min
    uint32_t nonce;  // from the latest STATUS
    uint8_t  tag[TAG_SIZE];  // HMAC-SHA256(LMK, the bytes above), first 16 bytes
};

struct __attribute__((packed)) SetReply {
    uint8_t  type;  // PKT_SET_REPLY
    uint8_t  version;
    uint16_t seq;    // the SET's
    uint8_t  param;
    uint8_t  result;  // Result
    float    value;   // the value now in use (cut speed in mm/min)
};

static_assert(sizeof(PairRequest) == 71, "PairRequest layout");
static_assert(sizeof(PairReply) == 83, "PairReply layout");
static_assert(sizeof(Hello) == 3, "Hello layout");
static_assert(sizeof(Status) == 58, "Status layout");
static_assert(sizeof(Set) == 29, "Set layout");
static_assert(sizeof(SetReply) == 10, "SetReply layout");

}  // namespace thclink
