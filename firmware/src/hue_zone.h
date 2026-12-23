// The part of the picture a Hue light follows: a lamp lights a whole wall, so it takes the average colour of an AREA
// around the place where it was put in the remote, not of the few LEDs nearest to it (a segment of 5 % of the strip:
// a lamp put in the middle of the screen followed a piece of the bottom edge). PURE module, tested on the host.
// hueZoneFromPosition in public/protocol.js draws the same zone: keep both in step.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace hue {

struct Zone { float x0, y0, x1, y1; }; // shares of the picture (black bars excluded)

// Colour a light must show: sRGB levels 0..255
struct ZoneColour { int id; float rgb[3]; };

// Screen in the remote's placement area (public/app.js: HW, HH, TV), positions in 1/1000 of that area
constexpr float TV_X = 110.f / 400, TV_Y = 70.f / 300, TV_W = 180.f / 400, TV_H = 104.f / 300;
constexpr int ZONE_W = 333, ZONE_H = 500; // default size, in 1/1000 of the picture
constexpr int ZONE_MIN = 100, ZONE_MAX = 920; // the whole picture, its rim left out
constexpr float ZONE_EDGE = 0.04f; // left out: the screen's rim reflects the LEDs themselves

// Position known? Lights from before positions were kept have none and follow their segment of the strip
inline bool hasPosition(int x, int y) { return x > 0 || y > 0; }

// w, h: size chosen in the remote (1/1000 of the picture), 0 = default
inline Zone zoneAt(int x, int y, int w = 0, int h = 0)
{
    auto span = [](float c, int milli, float &a, float &b) {
        const float size = float(std::max(ZONE_MIN, std::min(ZONE_MAX, milli))) / 1000;
        a = std::max(ZONE_EDGE, std::min(1 - ZONE_EDGE - size, c - size / 2)); // whole, moved inside the picture
        b = a + size;
    };
    Zone z;
    span((float(x) / 1000 - TV_X) / TV_W, w > 0 ? w : ZONE_W, z.x0, z.x1);
    span((float(y) / 1000 - TV_Y) / TV_H, h > 0 ? h : ZONE_H, z.y0, z.y1);
    return z;
}

inline float toLinear(float v)
{
    v /= 255.f;
    return v <= 0.04045f ? v / 12.92f : std::pow((v + 0.055f) / 1.055f, 2.4f);
}
inline float toSrgb(float l)
{
    l = std::max(0.f, std::min(1.f, l));
    return 255.f * (l <= 0.0031308f ? 12.92f * l : 1.055f * std::pow(l, 1 / 2.4f) - 0.055f);
}

// Mean LIGHT (linear, 0..1) of the zone in a cols × rows grid of sRGB points covering the whole screen. bars: insets
// of the picture in the screen (top, bottom, left, right), in shares of the screen.
inline void zoneMean(const uint8_t *rgb, int cols, int rows, const float bars[4], const Zone &z, float out[3])
{
    static const struct Lut { float v[256]; Lut() { for (int i = 0; i < 256; ++i) v[i] = toLinear(float(i)); } } L;
    auto range = [](float a, float b, float lo, float hi, int n, int &i0, int &i1) {
        const float size = std::max(0.f, 1 - lo - hi);
        i0 = std::max(0, std::min(n - 1, int(std::lround((lo + a * size) * float(n)))));
        i1 = std::max(i0 + 1, std::min(n, int(std::lround((lo + b * size) * float(n)))));
    };
    int c0, c1, r0, r1;
    range(z.x0, z.x1, bars[2], bars[3], cols, c0, c1);
    range(z.y0, z.y1, bars[0], bars[1], rows, r0, r1);
    float sum[3] = {0, 0, 0};
    for (int r = r0; r < r1; ++r) {
        const uint8_t *p = rgb + size_t(r * cols + c0) * 3;
        for (int c = c0; c < c1; ++c, p += 3)
            for (int k = 0; k < 3; ++k) sum[k] += L.v[p[k]];
    }
    for (int k = 0; k < 3; ++k) out[k] = sum[k] / float((r1 - r0) * (c1 - c0));
}

} // namespace hue
