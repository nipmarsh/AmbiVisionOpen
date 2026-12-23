// WLED output: DDP (Distributed Display Protocol) packets sent over UDP to an ESP32 running WLED, as an
// alternative to the MagicLink (whose Bluetooth link caps at about 11 frames/s). Format as WLED reads it
// (wled00/e131.cpp, handleDDPPacket):
//   byte 0  flags: 0x40 (version 1), | 0x01 (push = "render now") on the last packet of a frame
//   byte 1  sequence number, 4 bits, 1..15 (0 = unused); here the same for all packets of a frame
//   byte 2  data type 0x0B (RGB, 8 bits per channel)
//   byte 3  destination 1 (display)
//   4..7    offset of the data in the frame, in BYTES, big endian
//   8..9    data length, big endian
//   10..    R, G, B per LED (WLED applies its own colour order, e.g. GRB, to the strip)
// At most 1440 bytes (480 LEDs) per packet. WLED leaves realtime mode after ~2.5 s without data: Engine sends
// at least one frame per second, black included.
// PURE module (no OS dependency), tested on the host: tests/test_ddp.cpp.
#pragma once
#include "magiclink_proto.h"
#include <cstdint>
#include <string>
#include <vector>

namespace ddp {

constexpr uint16_t PORT = 4048;
constexpr size_t HEADER = 10;
constexpr size_t MAX_DATA = 1440; // 480 RGB LEDs
constexpr uint8_t FLAG_VER1 = 0x40, FLAG_PUSH = 0x01, TYPE_RGB24 = 0x0B, DEST_DISPLAY = 1;
constexpr unsigned MAX_LEDS = 2048; // LEDS_COUNT ceiling with WLED (an ESP32 drives that many at ~30 frames/s at best)

// Splits `rgb` (R, G, B per LED, physical order) into packets written into `out` (capacity reused).
// `seq` is advanced first (1..15, wraps to 1). Empty `out` if len == 0.
void packets(const uint8_t *rgb, size_t len, uint8_t &seq, std::vector<ml::Bytes> &out);

// Logical colours (StripLayout order) -> physical strip, R, G, B: side tables (luts, 8-bit) and rotation of
// the strip start, like ml::encodeLeds in 24 bits, without its output curve, G,R,B order and escaping.
// Empty `out` if `rgb` holds fewer than total() LEDs.
void mapStrip(const ml::StripLayout &s, const ml::SideLuts &luts, const uint8_t *rgb, size_t rgbLen, ml::Bytes &out);

// The same with the engine's fine values (level × 256, before the tables), rounded only once, at the end, with a
// hysteresis per LED channel against camera noise (the 8-bit path has it in fx::Smoother): a value changes only
// when its target moves by at least `hold` levels (WLED_OUTPUT= h{hundredths}, default HOLD). An ordered dither
// (LEDs moving up one level in turn in slow dark fades) was tried and removed: by eye it disturbed the spatial
// smoothing, neighbouring LEDs differing by one level.
// In dark scenes green and blue have only a few levels (the strip's white balance: 5 green and 3 blue at the
// residual-white floor), and a channel held up to `hold` levels off tinted LEDs: 11 % of the top's pictures went
// pink. So when an LED's green-magenta balance is more than GUARD off its target, it takes the floor / ceiling
// combination closest to it, the blue-yellow balance counted BLUE_WEIGHT as much: few combinations fit both, and
// scoring green alone turned the pink yellow. Dark scene replayed, pictures off by more than GUARD: green-magenta
// 59 -> 4 %, blue-yellow 22 -> 29 % (37 % scoring green alone, 13 % with green-magenta left at 45 % scoring both
// alike); 1.25 -> 1.36 changes per LED per s. Film: green-magenta 8.4 -> 2.1 %, blue-yellow 8.1 -> 6.9 %.
// Darker still (blue below DARK_BLUE_MAX levels: the residual white and just above), one step of blue is a third of the
// colour: a white of 4.1, 2.3, 1.4 went out as 4, 2, 1, visibly yellow (seen at a residual white of 6-7, on 38 % of the
// strip's values). There an LED more than DARK_GUARD off its blue-yellow balance is rounded again too, both balances
// counting alike, red free to move one level further and the total light (DARK_LIGHT) counted instead of each channel;
// DARK_STAY favours the values already sent (no flicker). Two films replayed at a residual white of 7: yellow dark LEDs
// 7 -> 2 % and 13 -> 5 %, changes per picture 3.8 -> 3.2 % and 6.2 -> 5.2 %.
// The strip's lowest white, 3, 2, 1, still looks yellow on the wall (camera: 50/25/26 % red/green/blue, 5, 3, 2 gives
// 38/23/39): a residual white of 8 or more keeps black pictures on 5, 3, 2.
// held: last values sent, per physical value (resized and reset when the size changes).
constexpr float HOLD = 0.8f, GUARD = 0.02f, BLUE_WEIGHT = 0.25f;
constexpr float DARK_BLUE_MIN = 0.3f, DARK_BLUE_MAX = 6.f, DARK_GUARD = 0.05f, DARK_LIGHT = 4.f, DARK_STAY = 0.6f;
void mapStripFine(const ml::StripLayout &s, const ml::FineLuts &luts, const uint16_t *fine, size_t len,
                  std::vector<uint8_t> &held, ml::Bytes &out, float hold = HOLD);

// GET /json/info: false if it is not a WLED answer (no leds.count in 1..MAX_LEDS)
struct Info {
    int leds = 0;
    std::string version, name, mac; // mac: 12 lower-case hex ("" if absent)
};
bool parseInfo(const std::string &json, Info &out);

} // namespace ddp
