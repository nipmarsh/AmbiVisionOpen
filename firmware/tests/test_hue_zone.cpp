// Picture zone of a Hue light (hue_zone.h)
#include "../src/hue_zone.h"
#include "check.h"
#include <vector>

static bool near(float a, float b, float e = 0.002f) { return std::fabs(a - b) <= e; }

int main()
{
    using namespace hue;
    // middle of the screen -> middle of the picture (same values as test/protocol.test.js)
    Zone z = zoneAt(500, 407);
    CHECK(near(z.x0, 0.333f) && near(z.x1, 0.667f) && near(z.y0, 0.251f) && near(z.y1, 0.751f));
    z = zoneAt(666, 410); // right part of the screen: whole zone, moved inside the picture
    CHECK(near(z.x0, 0.627f) && near(z.x1, 0.96f));
    z = zoneAt(20, 20); // up and left of the television
    CHECK(near(z.x0, 0.04f) && near(z.x1, 0.373f) && near(z.y0, 0.04f) && near(z.y1, 0.54f));
    z = zoneAt(990, 840);
    CHECK(near(z.x1, 0.96f) && near(z.y1, 0.96f));
    z = zoneAt(500, 407, 600, 200); // size chosen in the remote
    CHECK(near(z.x0, 0.2f) && near(z.x1, 0.8f) && near(z.y0, 0.401f) && near(z.y1, 0.601f));
    z = zoneAt(20, 20, 1000, 1); // whole width at most, never too small
    CHECK(near(z.x0, 0.04f) && near(z.x1, 0.96f) && near(z.y0, 0.04f) && near(z.y1, 0.14f));
    CHECK(!hasPosition(0, 0) && hasPosition(500, 0));

    // left half red, right half blue, white bars at the top and bottom
    constexpr int C = 80, R = 45;
    std::vector<uint8_t> g(size_t(C * R * 3), 0);
    for (int r = 0; r < R; ++r)
        for (int c = 0; c < C; ++c) {
            uint8_t *p = &g[size_t((r * C + c) * 3)];
            if (r < 9 || r >= 36) p[0] = p[1] = p[2] = 255;
            else p[c < C / 2 ? 0 : 2] = 255;
        }
    const float bars[4] = {0.2f, 0.2f, 0, 0};
    float o[3];
    zoneMean(g.data(), C, R, bars, zoneAt(20, 20), o); // top left, against the bar: nothing of it
    CHECK(near(o[0], 1) && near(o[1], 0) && near(o[2], 0));
    zoneMean(g.data(), C, R, bars, zoneAt(500, 407), o); // astride: half of each, in light
    CHECK(near(o[0], 0.5f, 0.03f) && near(o[1], 0) && near(o[2], 0.5f, 0.03f));
    CHECK(near(toSrgb(0.5f), 187.5f, 0.5f) && near(toSrgb(toLinear(100)), 100, 0.05f));
    const float all[4] = {0.5f, 0.5f, 0.5f, 0.5f}; // no picture left: no division by zero, no read outside
    zoneMean(g.data(), C, R, all, zoneAt(990, 840), o);
    CHECK(o[0] >= 0 && o[0] <= 1);
    return report("hue_zone");
}
