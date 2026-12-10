#include <cmath>
#include "ddp.h"
#include "core/json.h"
#include <algorithm>
#include <cctype>

namespace ddp {

void packets(const uint8_t *rgb, size_t len, uint8_t &seq, std::vector<ml::Bytes> &out)
{
    seq = seq >= 15 ? 1 : uint8_t(seq + 1);
    const size_t count = (len + MAX_DATA - 1) / MAX_DATA;
    out.resize(count);
    for (size_t k = 0; k < count; ++k) {
        const size_t off = k * MAX_DATA, n = std::min(MAX_DATA, len - off);
        ml::Bytes &p = out[k];
        p.resize(HEADER + n);
        p[0] = uint8_t(FLAG_VER1 | (k + 1 == count ? FLAG_PUSH : 0));
        p[1] = seq;
        p[2] = TYPE_RGB24;
        p[3] = DEST_DISPLAY;
        p[4] = uint8_t(off >> 24); p[5] = uint8_t(off >> 16); p[6] = uint8_t(off >> 8); p[7] = uint8_t(off);
        p[8] = uint8_t(n >> 8); p[9] = uint8_t(n);
        std::copy(rgb + off, rgb + off + n, p.begin() + HEADER);
    }
}

void mapStrip(const ml::StripLayout &s, const ml::SideLuts &luts, const uint8_t *rgb, size_t rgbLen, ml::Bytes &out)
{
    out.clear();
    const unsigned n = s.total();
    if (n == 0 || rgbLen < size_t(n) * 3) return;
    // physical position j shows logical LED (j - offset) mod n (same convention as ml::encodeLeds)
    const unsigned b0 = s.left, b1 = s.left + s.top, b2 = s.left + s.top + s.right;
    const unsigned shift = n - s.offset % n;
    // then the MagicLink's output curve 0: the white balance of the strip (green ~82 %, blue ~78 %), which made it
    // white with the MagicLink; WLED gets exactly the colours the MagicLink controller got
    const uint8_t *tr, *tg, *tb;
    ml::curveTables(0, false, tr, tg, tb);
    out.resize(size_t(n) * 3);
    uint8_t *o = out.data();
    for (unsigned j = 0; j < n; ++j, o += 3) {
        unsigned i = j + shift;
        if (i >= n) i -= n;
        const unsigned side = unsigned(i >= b0) + unsigned(i >= b1) + unsigned(i >= b2);
        const uint8_t(*lut)[256] = luts.lut[side];
        const uint8_t *p = rgb + size_t(i) * 3;
        o[0] = tr[lut[0][p[0]]];
        o[1] = tg[lut[1][p[1]]];
        o[2] = tb[lut[2][p[2]]];
    }
}

void mapStripFine(const ml::StripLayout &s, const ml::FineLuts &luts, const uint16_t *fine, size_t len,
                  std::vector<uint8_t> &held, ml::Bytes &out, float hold, bool dither)
{
    out.clear();
    const unsigned n = s.total();
    if (n == 0 || len < size_t(n) * 3) return;
    static constexpr float DITHER[16] = {0, 8, 4, 12, 2, 10, 6, 14, 1, 9, 5, 13, 3, 11, 7, 15}; // order in which they move up
    const unsigned b0 = s.left, b1 = s.left + s.top, b2 = s.left + s.top + s.right;
    const unsigned shift = n - s.offset % n;
    const bool fresh = held.size() != size_t(n) * 3;
    if (fresh) held.assign(size_t(n) * 3, 0);
    out.resize(size_t(n) * 3);
    for (unsigned j = 0; j < n; ++j) {
        unsigned i = j + shift;
        if (i >= n) i -= n;
        const unsigned side = unsigned(i >= b0) + unsigned(i >= b1) + unsigned(i >= b2);
        const float d = dither ? (DITHER[j & 15] + 0.5f) / 16.f - 0.5f : 0.f;
        float v[3];
        for (int c = 0; c < 3; ++c) v[c] = luts.at(int(side), c, float(fine[size_t(i) * 3 + size_t(c)]) / 256.f);
        const float mx = std::max(v[0], std::max(v[1], v[2]));
        for (int c = 0; c < 3; ++c) {
            // offset in proportion to the channel: the LED's channels move up together, its hue is kept (the same
            // offset on all three changed the hue of single LEDs in dark scenes: a garland)
            const float q = v[c] + (mx > 0 ? d * v[c] / mx : 0.f);
            uint8_t &h = held[size_t(j) * 3 + size_t(c)];
            if (fresh || std::fabs(q - float(h)) >= hold) h = uint8_t(std::max(0L, std::min(255L, std::lround(q))));
            out[size_t(j) * 3 + size_t(c)] = h;
        }
    }
}

bool parseInfo(const std::string &json, Info &out)
{
    core::Json j;
    if (!core::Json::parse(json, j) || !j.isObject()) return false;
    const core::Json &count = j["leds"]["count"];
    if (!count.isNumber()) return false;
    const long long n = count.toInt();
    if (n < 1 || n > MAX_LEDS) return false;
    out.leds = int(n);
    out.version = j["ver"].toString();
    out.name = j["name"].toString();
    out.mac.clear();
    for (char c : j["mac"].toString())
        if (std::isxdigit((unsigned char)c)) out.mac += char(std::tolower((unsigned char)c));
    if (out.mac.size() != 12) out.mac.clear();
    return true;
}

} // namespace ddp
