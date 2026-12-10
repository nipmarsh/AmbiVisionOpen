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

// The same with the engine's fine values (level × 256, before the tables), rounded only once, at the end:
// - ordered dither: physical LED j rounds with a threshold offset by a pattern of 16 (DITHER), so a slow change
//   moves one LED in 16 by one level at a time instead of the whole zone (measured on a dark film: ~16 000 one-level
//   steps in 40 s at levels 5..10, each 10..20 % of the light); the offset is in proportion to each channel (the
//   brightest gets all of it), so the LED keeps its hue: small odd-colour groups 2.66 -> 2.19 per picture;
// - hysteresis HOLD per LED channel against camera noise (the 8-bit path has it in fx::Smoother).
// Chosen by replaying 40 s of a dark film's values (Wled debug dump) through variants: blocks of >= 4 LEDs moving
// together 2.7 per picture with plain rounding, 0.95 here, 98 % of them during real fast changes; one-level back and
// forth 2.45 -> 0.31 per picture; zone light within 0.19 level. A smaller HOLD brings the back and forth back
// (0.94 at 0.55), a pattern of 8 moves in steps of 1/8 level.
// held: last values sent, per physical value (resized and reset when the size changes).
// hold and dither are set from the remote (WLED_OUTPUT= h{hundredths} d{0/1}); HOLD and the dither are the defaults.
constexpr float HOLD = 0.8f;
void mapStripFine(const ml::StripLayout &s, const ml::FineLuts &luts, const uint16_t *fine, size_t len,
                  std::vector<uint8_t> &held, ml::Bytes &out, float hold = HOLD, bool dither = true);

// GET /json/info: false if it is not a WLED answer (no leds.count in 1..MAX_LEDS)
struct Info {
    int leds = 0;
    std::string version, name, mac; // mac: 12 lower-case hex ("" if absent)
};
bool parseInfo(const std::string &json, Info &out);

} // namespace ddp
