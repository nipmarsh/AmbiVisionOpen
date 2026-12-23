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
                  std::vector<uint8_t> &held, ml::Bytes &out, float hold)
{
    out.clear();
    const unsigned n = s.total();
    if (n == 0 || len < size_t(n) * 3) return;
    const unsigned b0 = s.left, b1 = s.left + s.top, b2 = s.left + s.top + s.right;
    const unsigned shift = n - s.offset % n;
    const bool fresh = held.size() != size_t(n) * 3;
    if (fresh) held.assign(size_t(n) * 3, 0);
    out.resize(size_t(n) * 3);
    float white[4][3];
    for (int sd = 0; sd < 4; ++sd)
        for (int c = 0; c < 3; ++c) white[sd][c] = std::max(1.f, luts.at(sd, c, 255.f));
    for (unsigned j = 0; j < n; ++j) {
        unsigned i = j + shift;
        if (i >= n) i -= n;
        const unsigned side = unsigned(i >= b0) + unsigned(i >= b1) + unsigned(i >= b2);
        const float *w = white[side];
        uint8_t *h = &held[size_t(j) * 3];
        float q[3];
        for (int c = 0; c < 3; ++c) {
            q[c] = std::max(0.f, std::min(255.f, luts.at(int(side), c, float(fine[size_t(i) * 3 + size_t(c)]) / 256.f)));
            if (fresh || std::fabs(q[c] - float(h[c])) >= hold) h[c] = uint8_t(std::lround(q[c]));
        }
        // green-magenta and blue-yellow balances, shares of the light, each channel relative to the strip's white
        auto balance = [w](float r, float g, float b, float &blue) {
            const float a0 = r / w[0], a1 = g / w[1], a2 = b / w[2], s = a0 + a1 + a2;
            blue = s > 0 ? (a2 - (a0 + a1) / 2) / s : 0.f;
            return s > 0 ? (a1 - (a0 + a2) / 2) / s : 0.f;
        };
        float tBlue, hBlue;
        const float target = balance(q[0], q[1], q[2], tBlue);
        const float green = std::fabs(balance(h[0], h[1], h[2], hBlue) - target);
        const bool dark = q[2] > DARK_BLUE_MIN && q[2] < DARK_BLUE_MAX;
        if (green > GUARD || (dark && std::fabs(hBlue - tBlue) > DARK_GUARD)) {
            // dark: red may move one level further, and the light as a whole counts, not each channel
            const float light = q[0] / w[0] + q[1] / w[1] + q[2] / w[2];
            const uint8_t was[3] = {h[0], h[1], h[2]};
            float best = 1e9f;
            for (int r = dark ? -1 : 0; r <= (dark ? 2 : 1); ++r)
                for (int m = 0; m < 4; ++m) {
                    const float v[3] = {std::floor(q[0]) + float(r), std::floor(q[1]) + float(m & 1), std::floor(q[2]) + float(m >> 1)};
                    if (v[0] < 0 || v[0] > 255 || v[1] > 255 || v[2] > 255) continue;
                    float vBlue;
                    const float dGreen = std::fabs(balance(v[0], v[1], v[2], vBlue) - target), dBlue = std::fabs(vBlue - tBlue);
                    float score;
                    if (dark) {
                        score = (dGreen + dBlue) * 40 + DARK_LIGHT * std::fabs((v[0] / w[0] + v[1] / w[1] + v[2] / w[2]) / light - 1.f);
                        if (v[0] == was[0] && v[1] == was[1] && v[2] == was[2]) score -= DARK_STAY;
                    } else {
                        score = (dGreen + BLUE_WEIGHT * dBlue) * 40;
                        score += std::max(std::fabs(v[0] - q[0]), std::max(std::fabs(v[1] - q[1]), std::fabs(v[2] - q[2])));
                    }
                    if (score < best) {
                        best = score;
                        for (int c = 0; c < 3; ++c) h[c] = uint8_t(v[c]);
                    }
                }
        }
        for (int c = 0; c < 3; ++c) out[size_t(j) * 3 + size_t(c)] = h[c];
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
