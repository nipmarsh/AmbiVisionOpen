// MagicLink protocol: link between the camera unit (H3) and the LED strip controller
// (STM32F030 + CSR Bluetooth module, RFCOMM serial port at 921600 baud).
// Reconstructed for interoperability with the existing controller.
// Pure module (no OS dependency): tested on the host by tests/test_magiclink.cpp.
#pragma once
#include <cstddef>
#include <cstdint>
#include <vector>

namespace ml {

using Bytes = std::vector<uint8_t>;

const uint8_t SYNC0 = 0xAB, SYNC1 = 0xCD, END = 0xF5, END_ESC = 0xF4;

// Controller CRC (STM32 hardware CRC): polynomial 0x04C11DB7, MSB first, init 0xFFFFFFFF, no final XOR;
// each byte is masked (0xF0 in 4-bit colour mode, otherwise 0xFF) and the data is zero-padded up to a
// multiple of 4 bytes.
// Slicing-by-4 table computation; crcBitwise: bitwise reference computation (tests).
uint32_t crc(const uint8_t *data, size_t len, bool mask4bit);
uint32_t crcBitwise(const uint8_t *data, size_t len, bool mask4bit);

// Options negotiated with the controller.
struct LinkOptions {
    uint8_t firmware = 0;      // MagicLink firmware version (fw >= 5: frames with CRC)
    bool smoothingFlag = false; // bit 7 of the LED frame sub-code + CRC
    bool crcFlag = false;       // CRC even without smoothingFlag
    bool mask4bit = false;      // CRC computed on the 4 most significant bits
};

// LED frame (request type 2): cmd 0x11 + smoothing if smoothing < 0x32, otherwise cmd 0x10.
// `payloadLen` = length announced to the controller (hardware LED count × 2 or × 3);
// `data` is copied at the start of the payload (zero-padded).
// Allocation-free variants (after the first frame): the frame is written into `out`.
Bytes ledFrame(const LinkOptions &o, const Bytes &data, size_t payloadLen, uint8_t smoothing);
void ledFrame(const LinkOptions &o, const Bytes &data, size_t payloadLen, uint8_t smoothing, Bytes &out);
void ledFrame(const LinkOptions &o, const uint8_t *data, size_t dataLen, size_t payloadLen, uint8_t smoothing, Bytes &out);

// Configuration frame (request 0 / sub-type 1): LED count + configuration byte.
// It has the same length as an LED frame; bytes beyond the first one are those of the last LED frame
// (here: zeros) and no CRC is computed.
Bytes configFrame(const LinkOptions &o, uint16_t ledCount, uint8_t config, size_t payloadLen);

// Configuration byte.
struct Config {
    uint8_t colorCurve = 0;  // bits 1..3 (0, 2, 4 or 8)
    bool flag10 = false;     // bit 4
    bool color24bit = false; // bit 5: 3 bytes per LED (otherwise 2)
    bool advanced = false;   // bit 7: advanced features
    uint8_t byte() const;
};

// Split into 127-byte packets.
const size_t PACKET = 127;
std::vector<Bytes> chunks(const Bytes &frame, size_t size = PACKET);

// --- Pacing ------------------------------------------------------------------------------------
// Original pacing: for each frame, sleep(pause + 15) then the current frame is written in 127-byte packets,
// each packet followed by a CUMULATIVE pause of 15, 30, 45... ms (reset at each frame). `pause` starts at 8
// on connection and is adjusted by DelayAnalyzer. Wi-Fi: sleep(pause + 15) then one datagram.
enum Pacing {
    PACING_ORIGIN = 0, // original pacing (default)
    PACING_FAST = 1,   // short pauses based on the assumed Bluetooth SPP throughput
    PACING_AUTO = 2,   // starts from the original pacing, speeds up as long as the controller reports nothing
    PACING_FIXED2 = 3, // AMBI_ML_FAST=1: fixed 2 ms pauses (historical experiment)
};
const char *pacingName(int pacing);

struct PacingPlan {
    int preGapMs = 0;        // minimum silence before the frame (after the pause of the last packet)
    std::vector<int> pauses; // pause after each packet, the last one included (empty on Wi-Fi)
    int cycleMs() const;     // minimum duration of a frame + pauses cycle
};
// Fast mode assumptions: useful SPP throughput ≥ 60 bytes/ms (60 kB/s, low end of the 70–100 kB/s
// range), i.e. 3 ms per 127-byte packet, + 2 ms margin for the unknown STM32 receive buffer; before each
// frame, 4 ms + the WS2812 output time (30 µs/LED). In practice the Bluetooth link tops out at ~8 frames/s.
const int FAST_BYTES_PER_MS = 60, FAST_MARGIN_MS = 2, FAST_GAP_MS = 4;
PacingPlan planOrigin(size_t frameBytes, int packetPause, bool wifi);
PacingPlan planFast(size_t frameBytes, unsigned leds, bool wifi);
PacingPlan planFixed2(size_t frameBytes, bool wifi);
// Auto mode: level 0 = original; each level multiplies the original pauses by 0.7, never going below those
// of the fast mode, reached at level AUTO_MAX_LEVEL.
const int AUTO_MAX_LEVEL = 8;
PacingPlan planAuto(int level, size_t frameBytes, unsigned leds, int packetPause, bool wifi);
// Plan of the `pacing` rhythm (level `autoLevel` in auto mode) written into `p` (capacity reused)
void plan(PacingPlan &p, int pacing, int autoLevel, size_t frameBytes, unsigned leds, int packetPause, bool wifi);

// The "delay" byte of the status frame is an 8-bit COUNTER of the controller — most likely rejected frames /
// receive overruns. If, since the previous analysis, it increased by at least `errorThreshold` (6; 4 for
// fw < 5 with bit 0x40 of the Wi-Fi state), the pause increases by 2 (by 1 if the difference is 4), up to
// 66; otherwise it decreases by 1, down to 2. The analysis only runs if ≥ 4 s (clock in seconds) separate
// this call from the previous one.
int errorThreshold(uint8_t firmware, bool flag40);
struct DelayAnalyzer {
    int pause = 8;           // 8 on connection
    int64_t lastSec = 0;     // last call
    uint8_t lastCounter = 0; // counter at the last analysis
    uint8_t lastDelta = 0;
    bool primed = false;     // no analysis on the very first status
    // Returns true if the analysis ran (pause and lastDelta updated).
    bool update(int64_t nowSec, uint8_t counter, uint8_t firmware, bool flag40);
    // Link quality: bits 0..2 hw, 3.. pause/4, 8.. counter difference.
    int linkQuality(uint8_t hwFlags) const;
};

// Auto mode: windows of at least 4 s; speeds up one level if the window saw ≥ 2 statuses, ≥ 10 frames sent
// and a stable incident counter (< threshold); backs off 2 levels otherwise (3 on a local incident: blocked
// write, link lost) and caps below the faulty level for 2 min, doubled at each close back-off (< 10 min),
// up to 32 min.
struct AutoPacer {
    int level = 0;
    int ceiling = AUTO_MAX_LEVEL;
    int64_t ceilingUntilMs = 0;
    int64_t penaltyMs = 120000;
    int64_t lastBackOffMs = -1;
    int64_t windowStartMs = -1;
    uint8_t windowCounter = 0;
    int statuses = 0, frames = 0;
    void frameSent() { ++frames; }
    // Returns +1 (speed up), -1 (back off) or 0.
    int onStatus(int64_t nowMs, uint8_t counter, int threshold);
    int trouble(int64_t nowMs, uint8_t counter, int steps = 3);
private:
    void restart(int64_t nowMs, uint8_t counter);
    int backOff(int64_t nowMs, uint8_t counter, int steps);
};

// --- Colour encoding ---------------------------------------------------------------------------
struct StripLayout {
    // Number of LEDs per segment, in the logical order of the strip:
    // left (bottom -> top), top (left -> right), right (top -> bottom), bottom (right -> left).
    unsigned left = 0, top = 0, right = 0, bottom = 0;
    unsigned offset = 0;  // offset of the strip start
    unsigned halving = 1; // >= 2: one hardware LED for two (pair average)
    bool rgbw = false;
    unsigned total() const { return left + top + right + bottom; }
    unsigned outputCount() const { return halving > 1 ? (total() + 1) / 2 : total(); }
};

// Brightness tables per side (left, top, right, bottom) and per channel R, G, B.
struct SideLuts {
    uint8_t lut[4][3][256];
    void identity();
};

// Table parameters.
struct LutParams {
    int gamma[3] = {100, 100, 100};    // GAMMAS r g b (100 = linear)
    int side[4] = {50, 50, 50, 50};    // brightness per side left, top, right, bottom (50 = neutral)
    int overall = 100;                 // OVERALL_BRIGHTNESS in %
    int limit[3] = {255, 255, 255};    // SCALE r g b (ceiling per channel)
};
// color24bit && firmware >= 5: 8-bit values; otherwise 5-bit values (shifted by 3).
// Low-level colour balance of the RGB strip (8-bit controllers, RGB only), applied in buildLuts: channel 0..2,
// value 0..255 actually driven. See magiclink_proto.cpp.
constexpr int kLowLevelTop = 24, kLowLevelBottom = 8;
constexpr float kLowLevelMin = 0.75f;
int lowLevelBalance(int channel, int v);
void buildLuts(SideLuts &out, const LutParams &p, bool color24bit, uint8_t firmware, bool rgbw);
// Extension: gain per side and per channel (%) applied to the tables; rounded, clamped to [0, maxv]
// (maxv = 255 for 8-bit tables, 31 for 5-bit tables).
void applyZoneGains(SideLuts &luts, const int gain[4][3], int maxv);

// rgb: total() × 3 bytes (R, G, B) in logical order. Returns the bytes to send:
// 24 bits -> G, R, B per LED (output curve applied); 16 bits -> 2 bytes per LED.
// 0xF5 (end of frame) never appears in the result.
// Allocation-free variants (after the first frame): result written into `out` (emptied if `rgb` is too
// short). Direct table access, without an intermediate array.
Bytes encodeLeds(const StripLayout &s, const SideLuts &luts, const Bytes &rgb, bool color24bit,
                 uint8_t colorCurve);
void encodeLeds(const StripLayout &s, const SideLuts &luts, const Bytes &rgb, bool color24bit, uint8_t colorCurve,
                Bytes &out);
void encodeLeds(const StripLayout &s, const SideLuts &luts, const uint8_t *rgb, size_t rgbLen, bool color24bit,
                uint8_t colorCurve, Bytes &out);

// --- Controller answers ------------------------------------------------------------------------
struct Status {
    bool valid = false;
    uint8_t firmware = 0;    // byte 2
    uint8_t hwFlags = 0;     // byte 3 (bit 0: hardware version, bits 1..3: halving for fw >= 9)
    unsigned ledCount = 0;   // number of LEDs known by the controller
    uint8_t config = 0;      // configuration byte sent back (compared with Config::byte())
    unsigned halving = 1;
    bool color24bit = false;
    uint8_t smoothing = 0;
    uint8_t delay = 0;       // counter used by DelayAnalyzer (link quality)
};
// 10-byte status frame "04 CA ..." (serial/BT link). `prevFirmware` = known version (fields are
// interpreted according to the previously received version).
Status parseStatus10(const uint8_t *p, size_t n, uint8_t prevFirmware);
// 15-byte identification frame "04 CA ..." (MagicLink Wi-Fi / UDP).
Status parseStatus15(const uint8_t *p, size_t n);

// Search of 10-byte status frames in the serial stream (stray bytes, frames split over several reads).
// Each decoded frame becomes the "previous version" of the next one. The internal buffer stays bounded
// (at most 9 bytes kept between two calls).
struct StatusScanner {
    Bytes buf;
    std::vector<Status> feed(const uint8_t *data, size_t n, uint8_t &firmware);
};

const unsigned MAX_LEDS = 511; // configuration frame 0x40: 256..511 LEDs
// Number of LEDs known by the controller, matched against our total. fw < 9: the status only carries the
// low byte; fw >= 9: low byte + 0xFF (not 0x100) if cfg & 0x10, hence a difference of 1 beyond 255 LEDs,
// which is tolerated (otherwise the configuration would be resent forever).
unsigned hwLedCount(unsigned statusCount, uint8_t firmware, unsigned ourTotal);
// Configuration byte bits compared according to the version.
uint8_t configMask(uint8_t firmware);

// "Half" mode (one hardware LED for two):
//  - the controller status carries the FULL LED count and the halving factor separately
//    (cfg & 0x10 if fw < 9, (hw & 0x0F) >> 1 otherwise);
//  - the length of EVERY request (LED and configuration frames) is count × 2 or × 3, the count being
//    halved rounding up ((nb & 1) + (nb >> 1)) if halving >= 2 and fw <= 8; unchanged otherwise;
//  - colours are averaged in pairs.
// This firmware never requests half mode and only follows the announced state, and only if fw <= 8
// (beyond, the length is not halved: averaging would give a half-empty frame).
bool halvingActive(const Status &st, uint8_t firmware);
// Number of LEDs of the payload: known count (hwLedCount), halved if
// halvingActive.
unsigned payloadLeds(const Status &st, uint8_t firmware, unsigned ourTotal);
// Has the controller adopted our configuration? Byte (masked according to the version) equal to `want` AND
// known count equal to our FULL total, even in half mode (a controller announcing (total+1)/2 is not
// configured: the payload would be halved a second time).
bool configAdopted(const Status &st, uint8_t firmware, uint8_t want, unsigned ourTotal);

} // namespace ml
