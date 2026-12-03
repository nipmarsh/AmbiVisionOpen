// MagicLink protocol — see magiclink_proto.h.
#include "magiclink_proto.h"
#include "curves_tables.h"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace ml {

// Slicing-by-4 table CRC (4 × 256 entries, 4 bytes per step): same result as the bitwise
// computation (checked by tests/test_magiclink.cpp on random data).
namespace {
struct CrcTables {
    uint32_t t[4][256];
    CrcTables()
    {
        for (uint32_t i = 0; i < 256; ++i) {
            uint32_t c = i << 24;
            for (int k = 0; k < 8; ++k) c = (c & 0x80000000u) ? (c << 1) ^ 0x04C11DB7u : c << 1;
            t[0][i] = c;
        }
        // t[k][i]: CRC of byte i followed by k zero bytes
        for (int k = 1; k < 4; ++k)
            for (uint32_t i = 0; i < 256; ++i) t[k][i] = (t[k - 1][i] << 8) ^ t[0][t[k - 1][i] >> 24];
    }
};
const CrcTables &crcTables()
{
    static const CrcTables tables; // initialisation thread-safe (C++11)
    return tables;
}
} // namespace

uint32_t crc(const uint8_t *data, size_t len, bool mask4bit)
{
    const CrcTables &T = crcTables();
    const uint32_t mask = mask4bit ? 0xF0F0F0F0u : 0xFFFFFFFFu;
    uint32_t c = 0xFFFFFFFFu;
    size_t i = 0;
    for (; i + 4 <= len; i += 4) {
        // Big-endian word (MSB first), independent of alignment and host byte order
        c ^= (uint32_t(data[i]) << 24 | uint32_t(data[i + 1]) << 16 | uint32_t(data[i + 2]) << 8 | data[i + 3]) & mask;
        c = T.t[3][c >> 24] ^ T.t[2][(c >> 16) & 0xFF] ^ T.t[1][(c >> 8) & 0xFF] ^ T.t[0][c & 0xFF];
    }
    for (; i < len; ++i) c = T.t[0][((c >> 24) ^ (data[i] & mask)) & 0xFF] ^ (c << 8);
    // Zero padding up to a multiple of 4 bytes (32-bit CRC of the STM32)
    for (size_t pad = (4 - len % 4) % 4; pad; --pad) c = T.t[0][(c >> 24) & 0xFF] ^ (c << 8);
    return c;
}

uint32_t crcBitwise(const uint8_t *data, size_t len, bool mask4bit)
{
    const uint8_t mask = mask4bit ? 0xF0 : 0xFF;
    uint32_t c = 0xFFFFFFFFu;
    const size_t total = len + (4 - len % 4) % 4;
    for (size_t i = 0; i < total; ++i) {
        c ^= uint32_t(i < len ? data[i] & mask : 0) << 24;
        for (int k = 0; k < 8; ++k) c = (c & 0x80000000u) ? (c << 1) ^ 0x04C11DB7u : c << 1;
    }
    return c;
}

// End of frame according to the firmware version (sendPayload): CRC of the payload `f[4..]`
// (4 little-endian bytes, F5 replaced by F4) if fw >= 5, then F5.
static void finish(const LinkOptions &o, Bytes &f, bool withCrc)
{
    if (o.firmware >= 5) {
        uint8_t c[4] = {0, 0, 0, 0};
        if (withCrc) {
            const uint32_t v = crc(f.data() + 4, f.size() - 4, o.mask4bit);
            if (v == END) {
                c[0] = END_ESC; // special case expected by the controller: F5 00 00 00 -> F4 00 00 00
            } else {
                for (int i = 0; i < 4; ++i) c[i] = uint8_t(v >> (8 * i));
            }
            for (auto &b : c)
                if (b == END) b = END_ESC;
        }
        f.insert(f.end(), c, c + 4);
    }
    f.push_back(END);
}

// Header AB CD cmd sub + payload; ending according to the firmware version.
static void header(Bytes &f, uint8_t cmd, uint8_t sub, size_t payloadLen)
{
    f.clear();
    f.reserve(payloadLen + 9);
    f.push_back(SYNC0);
    f.push_back(SYNC1);
    f.push_back(cmd);
    f.push_back(sub);
}

void ledFrame(const LinkOptions &o, const uint8_t *data, size_t dataLen, size_t payloadLen, uint8_t smoothing, Bytes &out)
{
    uint8_t cmd = 0x10, sub = 0;
    if (smoothing < 0x32) {
        cmd = 0x11;
        sub = smoothing;
    }
    bool withCrc = false;
    if (o.firmware >= 5) {
        if (o.smoothingFlag) {
            sub |= 0x80;
            withCrc = true;
        } else {
            sub &= 0x7F;
            withCrc = o.crcFlag;
        }
    }
    header(out, cmd, sub, payloadLen);
    const size_t n = std::min(dataLen, payloadLen);
    out.insert(out.end(), data, data + n);
    out.resize(4 + payloadLen, 0); // zero-padded
    finish(o, out, withCrc);
}

void ledFrame(const LinkOptions &o, const Bytes &data, size_t payloadLen, uint8_t smoothing, Bytes &out)
{
    ledFrame(o, data.data(), data.size(), payloadLen, smoothing, out);
}

Bytes ledFrame(const LinkOptions &o, const Bytes &data, size_t payloadLen, uint8_t smoothing)
{
    Bytes f;
    ledFrame(o, data, payloadLen, smoothing, f);
    return f;
}

Bytes configFrame(const LinkOptions &o, uint16_t ledCount, uint8_t config, size_t payloadLen)
{
    const uint8_t lo = ledCount & 0xFF, hi = ledCount >> 8;
    uint8_t cmd, sub;
    if (hi != 0) {
        cmd = 0x40; // 256..511 LED
        sub = uint8_t(lo - 0x80);
    } else if (lo & 0x80) {
        cmd = 0x08;
        sub = uint8_t(lo - 0x80);
    } else {
        cmd = 0x04;
        sub = lo;
    }
    Bytes f;
    const size_t len = std::max<size_t>(payloadLen, 1);
    header(f, cmd, sub, len);
    f.resize(4 + len, 0);
    f[4] = config;
    finish(o, f, false);
    return f;
}

uint8_t Config::byte() const
{
    return uint8_t((colorCurve & 0x0E) | (flag10 ? 0x10 : 0) | (color24bit ? 0x20 : 0) | (advanced ? 0x80 : 0));
}

std::vector<Bytes> chunks(const Bytes &frame, size_t size)
{
    std::vector<Bytes> out;
    if (size == 0) size = PACKET;
    for (size_t i = 0; i < frame.size(); i += size)
        out.emplace_back(frame.begin() + i, frame.begin() + std::min(frame.size(), i + size));
    return out;
}

// --- Rythme -------------------------------------------------------------------------------------
const char *pacingName(int pacing)
{
    switch (pacing) {
    case PACING_FAST: return "fast";
    case PACING_AUTO: return "auto";
    case PACING_FIXED2: return "fixed 2 ms (AMBI_ML_FAST)";
    default: return "original";
    }
}

int PacingPlan::cycleMs() const
{
    int t = preGapMs;
    for (int p : pauses) t += p;
    return t;
}

static size_t packetCount(size_t frameBytes) { return (frameBytes + PACKET - 1) / PACKET; }

// Plans are filled in place (capacity of `pauses` reused: no allocation per frame)
static void fillOrigin(PacingPlan &p, size_t frameBytes, int packetPause, bool wifi)
{
    p.preGapMs = std::max(0, packetPause) + 15;
    p.pauses.clear();
    if (!wifi)
        for (size_t i = 0; i < packetCount(frameBytes); ++i) p.pauses.push_back(15 * int(i + 1));
}

static void fillFast(PacingPlan &p, size_t frameBytes, unsigned leds, bool wifi)
{
    // WS2812 output: 24 bits × 1.25 µs = 30 µs per LED, rounded up
    p.preGapMs = FAST_GAP_MS + int((leds * 30 + 999) / 1000);
    const int perPacket = int((PACKET + FAST_BYTES_PER_MS - 1) / FAST_BYTES_PER_MS) + FAST_MARGIN_MS;
    p.pauses.assign(wifi ? 0 : packetCount(frameBytes), perPacket);
}

static void fillFixed2(PacingPlan &p, size_t frameBytes, bool wifi)
{
    p.preGapMs = 2;
    p.pauses.assign(wifi ? 0 : packetCount(frameBytes), 2);
}

static void fillAuto(PacingPlan &p, int level, size_t frameBytes, unsigned leds, int packetPause, bool wifi)
{
    fillOrigin(p, frameBytes, packetPause, wifi);
    if (level <= 0) return;
    if (level >= AUTO_MAX_LEVEL) {
        fillFast(p, frameBytes, leds, wifi);
        return;
    }
    // Original pauses × 0.7^level, never below those of the fast mode (same values
    // for every packet in fast mode)
    const double k = std::pow(0.7, level);
    const int fastGap = FAST_GAP_MS + int((leds * 30 + 999) / 1000);
    const int fastPause = int((PACKET + FAST_BYTES_PER_MS - 1) / FAST_BYTES_PER_MS) + FAST_MARGIN_MS;
    p.preGapMs = std::max(fastGap, int(std::lround(p.preGapMs * k)));
    for (int &x : p.pauses) x = std::max(fastPause, int(std::lround(x * k)));
}

PacingPlan planOrigin(size_t frameBytes, int packetPause, bool wifi)
{
    PacingPlan p;
    fillOrigin(p, frameBytes, packetPause, wifi);
    return p;
}

PacingPlan planFast(size_t frameBytes, unsigned leds, bool wifi)
{
    PacingPlan p;
    fillFast(p, frameBytes, leds, wifi);
    return p;
}

PacingPlan planFixed2(size_t frameBytes, bool wifi)
{
    PacingPlan p;
    fillFixed2(p, frameBytes, wifi);
    return p;
}

PacingPlan planAuto(int level, size_t frameBytes, unsigned leds, int packetPause, bool wifi)
{
    PacingPlan p;
    fillAuto(p, level, frameBytes, leds, packetPause, wifi);
    return p;
}

void plan(PacingPlan &p, int pacing, int autoLevel, size_t frameBytes, unsigned leds, int packetPause, bool wifi)
{
    switch (pacing) {
    case PACING_FAST: fillFast(p, frameBytes, leds, wifi); break;
    case PACING_AUTO: fillAuto(p, autoLevel, frameBytes, leds, packetPause, wifi); break;
    case PACING_FIXED2: fillFixed2(p, frameBytes, wifi); break;
    default: fillOrigin(p, frameBytes, packetPause, wifi); break;
    }
}

int errorThreshold(uint8_t firmware, bool flag40)
{
    return firmware < 5 && flag40 ? 4 : 6;
}

bool DelayAnalyzer::update(int64_t nowSec, uint8_t counter, uint8_t firmware, bool flag40)
{
    if (!primed) {
        primed = true;
        lastSec = nowSec;
        lastCounter = counter;
        return false;
    }
    // (int)(now - last) <= 3: remember the time and do nothing
    if (nowSec - lastSec <= 3) {
        lastSec = nowSec;
        return false;
    }
    lastSec = nowSec;
    uint8_t c = counter;
    if (c < lastCounter) c = uint8_t(c - 1); // counter wrap-around, as the controller expects
    const uint8_t delta = uint8_t(c - lastCounter);
    const int thr = errorThreshold(firmware, flag40);
    if (delta < thr) {
        if (pause > 2) --pause;
    } else if (pause < 0x41) {
        pause += delta == 4 ? 1 : 2;
    }
    // (fw < 5: after 3 alerts the original app also set bit 0x80 / CRC; not done here.)
    lastDelta = delta;
    lastCounter = counter;
    return true;
}

int DelayAnalyzer::linkQuality(uint8_t hwFlags) const
{
    return (hwFlags & 7) | (int(lastDelta) << 8) | ((pause >> 2) << 3);
}

void AutoPacer::restart(int64_t nowMs, uint8_t counter)
{
    windowStartMs = nowMs;
    windowCounter = counter;
    statuses = 0;
    frames = 0;
}

int AutoPacer::backOff(int64_t nowMs, uint8_t counter, int steps)
{
    const int before = level;
    level = std::max(0, level - steps);
    ceiling = std::max(0, before - 1);
    // Repeated back-offs: the ceiling lasts longer and longer (less frequent probing)
    if (lastBackOffMs >= 0 && nowMs - lastBackOffMs < 600000) penaltyMs = std::min<int64_t>(penaltyMs * 2, 32 * 60000);
    else penaltyMs = 120000;
    lastBackOffMs = nowMs;
    ceilingUntilMs = nowMs + penaltyMs;
    restart(nowMs, counter);
    return before != level ? -1 : 0;
}

int AutoPacer::onStatus(int64_t nowMs, uint8_t counter, int threshold)
{
    if (windowStartMs < 0) {
        restart(nowMs, counter);
        return 0;
    }
    ++statuses;
    if (uint8_t(counter - windowCounter) >= threshold) return backOff(nowMs, counter, 2);
    if (nowMs - windowStartMs < 4000) return 0;
    int r = 0;
    if (statuses >= 2 && frames >= 10) {
        if (nowMs >= ceilingUntilMs) ceiling = AUTO_MAX_LEVEL;
        if (level < std::min(ceiling, AUTO_MAX_LEVEL)) {
            ++level;
            r = 1;
        }
    }
    restart(nowMs, counter);
    return r;
}

int AutoPacer::trouble(int64_t nowMs, uint8_t counter, int steps)
{
    return backOff(nowMs, counter, steps);
}

void applyZoneGains(SideLuts &luts, const int gain[4][3], int maxv)
{
    for (int side = 0; side < 4; ++side)
        for (int ch = 0; ch < 3; ++ch) {
            const int g = gain[side][ch];
            if (g == 100) continue;
            for (int i = 0; i < 256; ++i) {
                const int v = g <= 0 ? 0 : (luts.lut[side][ch][i] * g + 50) / 100;
                luts.lut[side][ch][i] = uint8_t(std::min(maxv, v));
            }
        }
}

void SideLuts::identity()
{
    for (int s = 0; s < 4; ++s)
        for (int c = 0; c < 3; ++c)
            for (int i = 0; i < 256; ++i) lut[s][c][i] = uint8_t(i);
}

int lowLevelBalance(int channel, int v)
{
    // RGB strip at very low drive levels: green and blue stay brighter than red (grey test on a wall,
    // 2026-12-03: neutral down to ~24, green/blue clearly ahead at 8-12) -> a dim grey looked violet. Green and
    // blue are faded linearly from 100 % at level 24 to 75 % at level 8 and below; red and higher levels untouched.
    if (channel == 0 || v >= kLowLevelTop) return v;
    const float t = std::max(0.f, float(v - kLowLevelBottom) / float(kLowLevelTop - kLowLevelBottom));
    return int(float(v) * (kLowLevelMin + (1.f - kLowLevelMin) * t) + 0.5f);
}

void buildLuts(SideLuts &out, const LutParams &p, bool color24bit, uint8_t firmware, bool rgbw)
{
    int lim[3] = {p.limit[0], p.limit[1], p.limit[2]};
    // Old controllers (fw < 4): white balance of the RGB strip applied here
    if (firmware < 4 && !rgbw) {
        lim[1] = int(lim[1] / 255.0 * 222.0);
        lim[2] = int(lim[2] / 255.0 * 210.0);
    }
    const bool eightBits = color24bit && firmware >= 5;
    for (int s = 0; s < 4; ++s) {
        const float k = (float(p.side[s]) / 50.f) * (float(p.overall) / 100.f);
        for (int c = 0; c < 3; ++c)
            for (int i = 0; i < 256; ++i) {
                const int g = int(std::pow(i / 255.0, p.gamma[c] / 100.0) * 255.0);
                int v = std::min(255, int(float(g) * k));
                v = std::min(v, std::max(0, std::min(255, lim[c])));
                if (eightBits && !rgbw) v = lowLevelBalance(c, v);
                out.lut[s][c][i] = uint8_t(eightBits ? v : v >> 3);
            }
    }
}

static void curveTables(uint8_t colorCurve, bool rgbw, const uint8_t *&r, const uint8_t *&g, const uint8_t *&b)
{
    using namespace curves;
    switch (colorCurve & 0x0E) {
    case 2: r = rgb2R; g = rgb2G; b = rgb2B; break;
    case 4: r = rgb4R; g = rgb4G; b = rgb4B; break;
    case 8: r = rgb8R; g = rgb8G; b = rgb8B; break;
    default: r = rgb0R; g = rgb0G; b = rgb0B; break;
    }
    if (rgbw) g = b = r; // RGBW strip: same table for all three channels (rgbwN tables = rgbNR)
}

void encodeLeds(const StripLayout &s, const SideLuts &luts, const uint8_t *rgb, size_t rgbLen, bool color24bit,
                uint8_t colorCurve, Bytes &out)
{
    out.clear();
    const unsigned n = s.total();
    if (n == 0 || rgbLen < size_t(n) * 3) return;
    // 1) side brightness table + rotation of the strip start: logical LED i goes to
    //    position (i + offset) mod n. Computed directly per physical position j
    //    (logical LED (j - offset) mod n), without an intermediate array.
    const unsigned b0 = s.left, b1 = s.left + s.top, b2 = s.left + s.top + s.right;
    const unsigned shift = n - s.offset % n; // j + shift = logique + n
    auto mapped = [&](unsigned j, uint8_t v[3]) {
        unsigned i = j + shift;
        if (i >= n) i -= n;
        const unsigned side = unsigned(i >= b0) + unsigned(i >= b1) + unsigned(i >= b2);
        const uint8_t(*lut)[256] = luts.lut[side];
        const uint8_t *p = rgb + size_t(i) * 3;
        v[0] = lut[0][p[0]];
        v[1] = lut[1][p[1]];
        v[2] = lut[2][p[2]];
    };
    // 2) "half" mode: average of two neighbouring LEDs; odd count -> the last LED is
    //    averaged with the first one.
    const bool half = s.halving > 1;
    const unsigned m = half ? s.outputCount() : n;
    auto value = [&](unsigned k, uint8_t v[3]) {
        if (!half) {
            mapped(k, v);
            return;
        }
        uint8_t a[3], b[3];
        mapped(2 * k, a);
        mapped((2 * k + 1) % n, b);
        for (int c = 0; c < 3; ++c) v[c] = uint8_t((a[c] + b[c]) >> 1);
    };
    // 3) formatting for the controller
    if (color24bit) {
        const uint8_t *tr, *tg, *tb;
        curveTables(colorCurve, s.rgbw, tr, tg, tb);
        out.resize(size_t(m) * 3);
        uint8_t *o = out.data();
        for (unsigned k = 0; k < m; ++k, o += 3) {
            uint8_t v[3];
            value(k, v);
            const uint8_t g = tg[v[1]], r = tr[v[0]], b = tb[v[2]]; // ordre G, R, B
            o[0] = g == END ? END_ESC : g;
            o[1] = r == END ? END_ESC : r;
            o[2] = b == END ? END_ESC : b;
        }
    } else {
        // 16 bits: 5-bit components (tables already shifted by 3);
        // byte 0 = R | G<<6, byte 1 = G>>2 | B<<3
        out.resize(size_t(m) * 2);
        uint8_t *o = out.data();
        for (unsigned k = 0; k < m; ++k, o += 2) {
            uint8_t v[3];
            value(k, v);
            // 5-bit mask (no effect with 5-bit tables): an 8-bit value would overflow into green
            // and could produce a fake end-of-frame byte.
            const uint8_t r = v[0] & 0x1F, g = v[1] & 0x1F, b = v[2] & 0x1F;
            const uint8_t x0 = uint8_t(r | (g << 6));
            const uint8_t x1 = uint8_t((g >> 2) | (b << 3));
            o[0] = x0 == END ? 0xD5 : x0;
            o[1] = x1 == END ? 0xFD : x1;
        }
    }
}

void encodeLeds(const StripLayout &s, const SideLuts &luts, const Bytes &rgb, bool color24bit, uint8_t colorCurve, Bytes &out)
{
    encodeLeds(s, luts, rgb.data(), rgb.size(), color24bit, colorCurve, out);
}

Bytes encodeLeds(const StripLayout &s, const SideLuts &luts, const Bytes &rgb, bool color24bit, uint8_t colorCurve)
{
    Bytes out;
    encodeLeds(s, luts, rgb.data(), rgb.size(), color24bit, colorCurve, out);
    return out;
}

Status parseStatus10(const uint8_t *p, size_t n, uint8_t prevFirmware)
{
    Status s;
    if (n != 10 || p[0] != 0x04 || p[1] != 0xCA) return s;
    if (p[8] != (p[3] ^ p[5]) || p[9] != (p[4] ^ p[7])) return s;
    s.valid = true;
    s.firmware = p[2];
    s.hwFlags = p[3];
    s.config = p[5];
    if (prevFirmware < 9) {
        s.ledCount = p[4];
        s.halving = (p[5] & 0x10) ? 2 : 1;
    } else {
        s.halving = (p[3] & 0x0F) >> 1;
        s.ledCount = p[4] + ((p[5] & 0x10) ? 0xFF : 0); // +0xFF (not 0x100), as the controller reports it
    }
    s.color24bit = (p[5] & 0x20) != 0;
    s.smoothing = p[6] & 0x7F;
    s.delay = p[7];
    return s;
}

Status parseStatus15(const uint8_t *p, size_t n)
{
    Status s;
    if (n != 15 || p[0] != 0x04 || p[1] != 0xCA) return s;
    uint8_t x = 0;
    for (int i = 2; i <= 13; ++i) x ^= p[i];
    if (x != p[14]) return s;
    s.valid = true;
    s.firmware = p[2];
    s.hwFlags = p[3];
    s.ledCount = unsigned(p[4]) | unsigned(p[5]) << 8;
    s.halving = p[6] >> 4;
    s.smoothing = p[7] & 0x7F;
    s.delay = p[8];
    s.config = p[9];
    s.color24bit = false;
    return s;
}

std::vector<Status> StatusScanner::feed(const uint8_t *data, size_t n, uint8_t &firmware)
{
    std::vector<Status> out;
    buf.insert(buf.end(), data, data + n);
    size_t i = 0;
    while (i + 10 <= buf.size()) {
        if (buf[i] == 0x04 && buf[i + 1] == 0xCA) {
            const Status st = parseStatus10(&buf[i], 10, firmware);
            if (st.valid) {
                out.push_back(st);
                firmware = st.firmware;
                i += 10;
                continue;
            }
        }
        ++i;
    }
    // Keep the tail, which may be the start of a truncated frame (at most 9 bytes)
    buf.erase(buf.begin(), buf.begin() + std::min(i, buf.size()));
    return out;
}

unsigned hwLedCount(unsigned statusCount, uint8_t firmware, unsigned ourTotal)
{
    if (ourTotal > 255) {
        if (firmware < 9 && (ourTotal & 0xFF) == statusCount) return ourTotal;
        if (firmware >= 9 && statusCount + 1 == ourTotal) return ourTotal;
    }
    return statusCount;
}

uint8_t configMask(uint8_t firmware)
{
    if (firmware < 2) return 0x97;
    if (firmware < 4) return 0x87;
    if (firmware == 4) return 0x81;
    return 0xFF;
}

bool halvingActive(const Status &st, uint8_t firmware)
{
    return st.halving >= 2 && firmware <= 8; // halving factor >= 2 and fw <= 8
}

unsigned payloadLeds(const Status &st, uint8_t firmware, unsigned ourTotal)
{
    const unsigned hw = hwLedCount(st.ledCount, firmware, ourTotal);
    return halvingActive(st, firmware) ? (hw & 1) + (hw >> 1) : hw;
}

bool configAdopted(const Status &st, uint8_t firmware, uint8_t want, unsigned ourTotal)
{
    return ((want ^ st.config) & configMask(firmware)) == 0 && hwLedCount(st.ledCount, firmware, ourTotal) == ourTotal;
}

} // namespace ml
