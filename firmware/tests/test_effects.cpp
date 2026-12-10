// Screen average trusted by the LEDs (fx::trustedAverage): in a dark scene its tint is faded to grey.
#include "check.h"
#include "../src/bars.h"
#include "../src/effects.h"
#include <cmath>
using namespace fx;

static bool near(float a, float b, float e = 0.01f) { return std::fabs(a - b) <= e; }

int main()
{
    float o[3];
    // measured on a dark film (2026-12-03): 23,5,4 -> almost neutral, same luminance
    { const float in[3] = {23, 5, 4}; trustedAverage(in, o);
      CHECK(near((o[0] + o[1] + o[2]) / 3, 32.f / 3));
      CHECK(o[0] - o[2] < 3.f); CHECK(o[0] >= o[1] && o[1] >= o[2]); }
    // very dark: fully grey
    { const float in[3] = {9, 2, 1}; trustedAverage(in, o);
      CHECK(near(o[0], 4) && near(o[1], 4) && near(o[2], 4)); }
    // bright enough: untouched (warm scene stays warm)
    { const float in[3] = {66, 39, 37}; trustedAverage(in, o);
      CHECK(near(o[0], 66) && near(o[1], 39) && near(o[2], 37)); }
    // in between: half of the tint kept
    { const float in[3] = {31, 21, 11}; trustedAverage(in, o); // lum 21: (21-6)/30 = 0.5
      CHECK(near(o[0], 26) && near(o[1], 21) && near(o[2], 16)); }
    // neutral stays neutral, black stays black
    { const float in[3] = {10, 10, 10}; trustedAverage(in, o); CHECK(near(o[0], 10) && near(o[2], 10)); }
    { const float in[3] = {0, 0, 0}; trustedAverage(in, o); CHECK(near(o[0], 0)); }
    {   // the dark floor is light on the strip: raised through the output gamma, unchanged at gamma 1
        DeviceConfig c;
        c.darkFloor = 14;
        CHECK(std::fabs(fx::profileFor(c).darkFloor - 14) < 0.01);
        c.gammaRed = c.gammaGreen = c.gammaBlue = 150;
        CHECK(std::fabs(255 * std::pow(fx::profileFor(c).darkFloor / 255, 1.5) - 14) < 0.01);
    }
    {   // spatial smoothing: an isolated LED pulled towards its neighbours, a uniform strip kept, across the corners
        const unsigned sides[4] = {5, 5, 0, 0};
        std::vector<uint8_t> v(30, 100);
        v[2 * 3 + 1] = 160; // LED 2, green
        fx::spatialSmooth(v, sides);
        CHECK(v[2 * 3 + 1] > 100 && v[2 * 3 + 1] < 140);         // 10 LEDs: the narrowest kernel (sigma 0.71)
        CHECK(v[1 * 3 + 1] > 100 && v[1 * 3 + 1] <= v[2 * 3 + 1]); // neighbours a little
        CHECK(std::abs(v[0] - 100) <= 8 && std::abs(v[2 * 3] - 100) <= 8); // other channels: only the colour smoothing
        CHECK(v[8 * 3 + 1] <= 101);                               // far away: (almost) untouched
        // a corner LED (last of the left side) darker than both sides: pulled up across the corner
        std::vector<uint8_t> w(30, 120);
        w[4 * 3] = w[4 * 3 + 1] = w[4 * 3 + 2] = 60;
        fx::spatialSmooth(w, sides);
        CHECK(w[4 * 3] > 85 && w[5 * 3] < 120 && w[5 * 3] > 100);
        // round the strip: the last LED touches the first
        std::vector<uint8_t> r(30, 0);
        r[9 * 3] = 200;
        fx::spatialSmooth(r, sides);
        CHECK(r[0] > 0 && r[8 * 3] > 0 && r[4 * 3] == 0);
        // 421 LEDs: sigma 3 LEDs, a lone LED is spread over ~7
        const unsigned big[4] = {75, 134, 75, 137};
        std::vector<uint8_t> g(421 * 3, 0);
        g[200 * 3] = 255;
        fx::spatialSmooth(g, big);
        CHECK(g[200 * 3] < 140 && g[203 * 3] > 40 && g[210 * 3] == 0);
        // 2048 LEDs (WLED's ceiling): the same share of the strip, sigma ~15 LEDs, no truncated kernel
        const unsigned huge[4] = {365, 659, 365, 659};
        std::vector<uint8_t> h(2048 * 3, 0);
        for (int k = 1000; k < 1040; ++k) h[size_t(k) * 3] = 255; // a bright band of 40 LEDs
        fx::spatialSmooth(h, huge);
        CHECK(h[1020 * 3] > 200 && h[1000 * 3] > 120 && h[1000 * 3] < 220 && h[960 * 3] > 0 && h[930 * 3] < 20);
        // the colour is smoothed wider than the light: a single LED of another hue among white ones takes their hue,
        // and keeps (most of) its brightness
        std::vector<uint8_t> c(421 * 3, 120);
        c[100 * 3] = 200; c[100 * 3 + 1] = 40; c[100 * 3 + 2] = 40; // a red LED
        fx::spatialSmooth(c, big);
        const int r0 = c[100 * 3], g0 = c[100 * 3 + 1], b0 = c[100 * 3 + 2];
        CHECK(r0 - g0 < 12 && std::abs(g0 - b0) <= 2);               // almost white
        // a long red section keeps its colour in its middle
        std::vector<uint8_t> s(421 * 3, 0);
        for (int k = 50; k < 110; ++k) { s[size_t(k) * 3] = 200; s[size_t(k) * 3 + 1] = 30; s[size_t(k) * 3 + 2] = 30; }
        fx::spatialSmooth(s, big);
        CHECK(s[80 * 3] >= 198 && s[80 * 3 + 1] <= 32);
        // LED_SMOOTH: both passes off leaves the colours as they are; a wider light pass spreads a lone LED further
        std::vector<uint8_t> off(421 * 3, 0), wide(421 * 3, 0);
        off[200 * 3] = wide[200 * 3] = 255;
        fx::spatialSmooth(off, big, 0.f, 0.f);
        CHECK(off[200 * 3] == 255 && off[201 * 3] == 0);
        fx::spatialSmooth(wide, big, 10.f / 421.f, 0.f);
        CHECK(wide[200 * 3] < 100 && wide[215 * 3] > 0);
        // size not matching the counts: nothing
        std::vector<uint8_t> x(27, 50);
        x[4] = 200;
        fx::spatialSmooth(x, sides);
        CHECK(x[4] == 200);
    }
    {   // output hysteresis: noise around a half level no longer toggles the output, a real change still passes
        fx::Profile pr;
        pr.smoothing = 15; pr.mixing = 0; pr.eyestrain = 250; pr.darkFloor = 0; // smoothed: the state wavers around 60.5
        fx::Smoother sm;
        const float avg[3] = {0, 0, 0};
        std::vector<uint8_t> in(3), out;
        int changes = 0, last = -1;
        for (int k = 0; k < 40; ++k) {
            in[0] = in[1] = in[2] = uint8_t(k % 2 ? 60 : 61); // camera noise of one level
            sm.process(pr, in, avg, out);
            if (last >= 0 && out[0] != last) ++changes;
            last = out[0];
        }
        CHECK(changes == 0);
        for (int k = 0; k < 30; ++k) { in[0] = in[1] = in[2] = 64; sm.process(pr, in, avg, out); } // a real change
        CHECK(out[0] == 64);
    }
    {   // dark scene, 50 % mixing with a warm average (a face): a LED that sees black goes to the faint neutral
        // floor, not to the average's tint raised to the floor (8,4,2 on the strip: "dark scenes go red")
        fx::Profile pr;
        pr.smoothing = 0; pr.mixing = 50; pr.eyestrain = 0; pr.darkFloor = 29.5f;
        fx::Smoother sm;
        std::vector<uint8_t> in = {0, 1, 0, 64, 48, 37}, out; // LED 0 black, LED 1 brown (the shoulder)
        const float avg[3] = {36, 23, 16};
        for (int k = 0; k < 60; ++k) sm.process(pr, in, avg, out, 1.f / 30, 0.21f); // gain 143: compensation 0.21
        CHECK(std::abs(int(out[0]) - int(out[2])) <= 1 && std::abs(int(out[0]) - 30) <= 1); // neutral floor
        // the LED that sees a colour keeps part of it, in proportion to its light below the floor
        CHECK(out[3] > out[5] + 1);
        CHECK(out[3] - out[5] < 64 - 37);
    }
    {   // the floor is ADDED to the light: LEDs keep their order above it, it fades out on bright LEDs, 0 = black
        fx::Profile pr;
        pr.smoothing = 0; pr.mixing = 0; pr.eyestrain = 0; pr.darkFloor = 30;
        fx::Smoother sm;
        std::vector<uint8_t> in = {20, 20, 20, 40, 40, 40, 80, 80, 80, 160, 160, 160, 60, 30, 20}, out;
        const float avg[3] = {0, 0, 0};
        for (int k = 0; k < 60; ++k) sm.process(pr, in, avg, out, 1.f / 30, 1.f);
        CHECK(out[0] > 30 && out[0] < out[3] && out[3] < out[6] && out[6] < out[9]); // replaced by 30, they were one
        CHECK(out[9] == 160);                                                        // past 3× the floor: unchanged
        CHECK(out[12] > out[13] && out[13] > out[14]);                               // a colour keeps its order
        pr.darkFloor = 0;
        std::vector<uint8_t> black = {0, 0, 0}, o2;
        fx::Smoother s0;
        for (int k = 0; k < 10; ++k) s0.process(pr, black, avg, o2, 1.f / 30, 1.f);
        CHECK(o2[0] == 0 && o2[1] == 0 && o2[2] == 0);
    }
    {   // camera encoding (sRGB) -> strip encoding: grey and the brightest channel kept, linear ratios kept at gamma 1.5
        auto lin = [](double v) { v /= 255; return v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4); };
        std::vector<uint8_t> v = {200, 100, 50, 90, 90, 90, 0, 0, 0, 30, 200, 120};
        const std::vector<uint8_t> src = v;
        fx::toStripEncoding(v, 1.5f);
        CHECK(v[0] == 200 && v[3] == 90 && v[4] == 90 && v[5] == 90 && v[6] == 0 && v[10] == 200);
        CHECK(v[1] < 100 && v[2] < 50);                                  // more saturated than read as is
        const double r1 = std::pow(v[1] / 200.0, 1.5), w1 = lin(100) / lin(200);
        const double r2 = std::pow(v[11] / 200.0, 1.5), w2 = lin(120) / lin(200);
        CHECK(std::fabs(r1 / w1 - 1) < 0.03 && std::fabs(r2 / w2 - 1) < 0.03);
        float a[3] = {200, 100, 50};
        fx::toStripEncoding(a, 1.5f);
        CHECK(std::fabs(a[0] - 200) < 1e-3f && std::fabs(a[1] - v[1]) < 0.6f && std::fabs(a[2] - v[2]) < 0.6f);
    }
    {   // capture styles folded once into the profile; the profile no longer depends on them, no anti-flash
        DeviceConfig c; c.generalSmoothing = 9; c.generalMixingRatio = 25;
        c.captureMode = 2; CHECK(fx::foldCaptureStyle(c)); CHECK_EQ(c.generalSmoothing, 18); CHECK_EQ(c.captureMode, 1);
        CHECK(!fx::foldCaptureStyle(c)); CHECK_EQ(c.generalSmoothing, 18);
        c.captureMode = 3; fx::foldCaptureStyle(c); CHECK_EQ(c.generalSmoothing, 6);
        c.captureMode = 4; fx::foldCaptureStyle(c); CHECK_EQ(c.generalMixingRatio, 100);
        c.userSmoothing = 5; c.userMixingRatio = 40; c.captureMode = 5; fx::foldCaptureStyle(c);
        CHECK_EQ(c.generalSmoothing, 5); CHECK_EQ(c.generalMixingRatio, 40);
        c.generalEyestrainDeadzone = 250;
        const fx::Profile pr = fx::profileFor(c);
        CHECK_EQ(pr.smoothing, 5); CHECK_EQ(pr.mixing, 40); CHECK_EQ(pr.eyestrain, 0); CHECK(!pr.average);
    }
    {   // black bars: a dark scene does not widen them, content shrinks them at once, a new format settles
        bars::Tracker tr;
        const float scope[4] = {22, 22, 0, 0}, dark[4] = {22, 40, 80, 60}, full[4] = {0, 0, 0, 0};
        for (int i = 0; i < 200; ++i) tr.update(scope);
        CHECK(std::fabs(tr.smooth(0) - 22) < 0.1f && tr.smooth(2) < 0.1f);
        for (int i = 0; i < 150; ++i) tr.update(dark); // 5 s of dark scene
        CHECK(std::fabs(tr.smooth(1) - 22) < 0.1f && tr.smooth(2) < 0.1f && tr.smooth(3) < 0.1f);
        tr.update(full); // a full-height picture: the bars are smaller
        CHECK(tr.target(0) == 0 && tr.target(1) == 0);
        for (int i = 0; i < bars::Tracker::WINDOW + 120; ++i) tr.update(scope); // back to scope for good
        CHECK(std::fabs(tr.smooth(0) - 22) < 0.5f);
    }
    return report("effects");
}
