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
        CHECK(std::abs(int(out[0]) - int(out[2])) <= 1 && out[0] >= 19 && out[0] <= 30); // neutral floor (lifted scene: shrunk)
        // the LED that sees a colour keeps part of it, in proportion to its light below the floor
        CHECK(out[3] > out[5] + 1);
        CHECK(out[3] - out[5] < 64 - 37);
    }
    {   // the same with a BRIGHT average (a sky, no gain compensation): the share of colour a black LED keeps is set by
        // what the camera sees there, not by the level the mixed-in average gives it (0.66 of the sky's teal, replayed film)
        fx::Profile pr;
        pr.smoothing = 0; pr.mixing = 20; pr.eyestrain = 0; pr.darkFloor = 29.5f;
        fx::Smoother sm;
        std::vector<uint8_t> in = {0, 1, 2}, out;
        const float avg[3] = {134, 155, 158};
        for (int k = 0; k < 60; ++k) sm.process(pr, in, avg, out, 1.f / 30, 1.f);
        CHECK(std::abs(int(out[0]) - int(out[2])) <= 1 && std::abs(int(out[1]) - int(out[2])) <= 1); // neutral
        CHECK(std::abs(int(out[0]) - 20) <= 2); // the floor, shrunk by the lift: 30 x (1/2 + 1/16)^(1/1.5)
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
    {   // dark scene lift: a dim picture's differences between LEDs are multiplied up to about the floor's light,
        // instead of drowning under the same white; a bright picture is untouched, and the lift falls at once on a cut
        fx::Profile pr;
        pr.smoothing = 0; pr.mixing = 0; pr.eyestrain = 0; pr.darkFloor = 30;
        const float avg[3] = {0, 0, 0};
        std::vector<uint8_t> dim = {4, 4, 4, 12, 12, 12, 24, 6, 3}, out; // grey 4, grey 12, a dim orange
        fx::Smoother sm;
        for (int k = 0; k < 90; ++k) sm.process(pr, dim, avg, out, 1.f / 30, 1.f); // 3 s: the lift has risen
        CHECK(sm.lift() > 3.f && sm.lift() <= fx::kLiftMax);
        const double Lf = std::pow(30 / 255.0, 1.5);
        auto unlifted = [&](double v) { const double L = std::pow(v / 255.0, 1.5); return 255 * std::pow(L + Lf * std::max(0.0, 1 - L / (3 * Lf)), 1 / 1.5); };
        CHECK(out[3] - out[0] > 2 * (unlifted(12) - unlifted(4)));        // more of the picture's contrast
        CHECK(out[6] - out[8] > out[3] - out[0]);                          // the orange stays a colour
        CHECK(out[0] > 20);                                                // not darker than the floor
        std::vector<uint8_t> bright = {200, 200, 200, 120, 120, 120, 90, 40, 20};
        sm.process(pr, bright, avg, out, 1.f / 30, 1.f);
        CHECK(sm.lift() == 1.f);                                           // at once
        CHECK(out[0] == 200 && out[3] == 120);                             // untouched
        pr.darkFloor = 0; // no floor: no lift
        fx::Smoother s0;
        for (int k = 0; k < 90; ++k) s0.process(pr, dim, avg, out, 1.f / 30, 1.f);
        CHECK(s0.lift() == 1.f && out[0] <= 4 && out[3] <= 12);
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
        const bool sharp[4] = {true, true, false, false}, none[4] = {false, false, false, false}, all[4] = {true, true, true, true};
        const float scope[4] = {22, 22, 0, 0}, dark[4] = {22, 40, 80, 60}, full[4] = {0, 0, 0, 0};
        for (int i = 0; i < 200; ++i) tr.update(scope, sharp);
        CHECK(std::fabs(tr.smooth(0) - 22) < 0.1f && tr.smooth(2) < 0.1f);
        for (int i = 0; i < 1800; ++i) tr.update(dark, none); // a minute of dark scene
        CHECK(std::fabs(tr.smooth(0) - 22) < 0.1f && std::fabs(tr.smooth(1) - 22) < 0.1f);
        CHECK(tr.smooth(2) < 0.1f && tr.smooth(3) < 0.1f);
        tr.update(full, none); // a full-height picture: the bars are smaller
        CHECK(tr.target(0) == 0 && tr.target(1) == 0);
        for (int i = 0; i < bars::Tracker::WINDOW + 120; ++i) tr.update(scope, sharp); // back to scope for good
        CHECK(std::fabs(tr.smooth(0) - 22) < 0.5f);
        // real bars come in pairs: a dark object with a sharp edge on one side only is no bar, however long it stays
        bars::Tracker one;
        const float left[4] = {0, 0, 60, 0}, uneven[4] = {30, 12, 60, 20};
        for (int i = 0; i < 200; ++i) one.update(full, all);
        for (int i = 0; i < 1800; ++i) one.update(left, all);
        for (int i = 0; i < 1800; ++i) one.update(uneven, all);
        for (int k = 0; k < 4; ++k) CHECK(one.target(k) == 0 && one.smooth(k) < 0.1f);
        // corners a little off: each side keeps its own bar, within PAIR lines
        bars::Tracker off;
        const float near2[4] = {22, 24, 0, 0};
        for (int i = 0; i < 400; ++i) off.update(near2, sharp);
        CHECK(off.target(0) == 22 && off.target(1) == 24);
        // the film starts on a dark scene: no bar is invented before one has been seen
        bars::Tracker start;
        for (int i = 0; i < 600; ++i) start.update(dark, none);
        for (int k = 0; k < 4; ++k) CHECK(start.target(k) == 0);
        // dark scenes between two lit ones do not restart the count: scope settles once seen long enough
        bars::Tracker cut;
        for (int i = 0; i < 100; ++i) cut.update(full, all);
        for (int k = 0; k < 4; ++k) {
            for (int i = 0; i < 100; ++i) cut.update(scope, sharp);
            for (int i = 0; i < 100; ++i) cut.update(dark, none);
        }
        CHECK(cut.target(0) == 22 && cut.target(1) == 22);
        // a dark letterboxed film: the two edges are sharp on different pictures, never together, the other side dark
        bars::Tracker lb;
        const float topOnly[4] = {24, 48, 0, 0}, bottomOnly[4] = {48, 24, 0, 0};
        const bool topSharp[4] = {true, false, false, false}, bottomSharp[4] = {false, true, false, false};
        for (int i = 0; i < 100; ++i) lb.update(full, all);
        for (int k = 0; k < 6; ++k) {
            for (int i = 0; i < 100; ++i) lb.update(topOnly, topSharp);
            for (int i = 0; i < 100; ++i) lb.update(bottomOnly, bottomSharp);
        }
        CHECK(lb.target(0) == 24 && lb.target(1) == 24 && lb.target(2) == 0);
        // ... but not from an edge seen too briefly, too long ago, or with the picture inside it now
        auto oneSided = [&](int held, int gap, const float *between) {
            bars::Tracker t;
            for (int i = 0; i < 100; ++i) t.update(full, all);
            for (int i = 0; i < held; ++i) t.update(topOnly, topSharp);
            for (int i = 0; i < gap; ++i) t.update(between, none);
            for (int i = 0; i < 2 * bars::Tracker::WINDOW; ++i) t.update(bottomOnly, bottomSharp);
            return t.target(1);
        };
        const float darkAll[4] = {60, 60, 0, 0}, litTop[4] = {0, 60, 0, 0};
        CHECK(oneSided(100, 10, darkAll) == 24);
        CHECK(oneSided(bars::Tracker::STEADY / 2, 10, darkAll) == 0);
        CHECK(oneSided(100, bars::Tracker::MEMORY + 10, darkAll) == 0);
        CHECK(oneSided(100, 10, litTop) == 0);
        // an edge is sharp when the light rises by EDGE over a few lines; a dark picture fading in is not
        CHECK(bars::sharpEdge(2, 20) && !bars::sharpEdge(8, 14));
    }
    {   // smoothing: a real change goes through in a few pictures, small ones (camera noise) stay smoothed
        fx::Profile pr;
        pr.smoothing = 15; pr.mixing = 0; pr.eyestrain = 0; pr.darkFloor = 0;
        const float avg[3] = {0, 0, 0};
        auto step = [&](int smoothing, int from, int to, int pictures) {
            pr.smoothing = smoothing;
            fx::Smoother sm;
            std::vector<uint8_t> in(3, uint8_t(from)), out;
            for (int k = 0; k < 5; ++k) sm.process(pr, in, avg, out);
            in.assign(3, uint8_t(to));
            for (int k = 0; k < pictures; ++k) sm.process(pr, in, avg, out);
            return int(out[0]);
        };
        CHECK(step(15, 60, 160, 1) >= 85 && step(15, 60, 160, 1) <= 92); // 29 % in one picture (17 % with one pace)
        CHECK(step(15, 160, 60, 3) == 220 - step(15, 60, 160, 3));       // down as fast as up
        CHECK(step(15, 100, 103, 1) <= 101);                             // 3 levels: slow
        CHECK(step(15, 100, 103, 40) == 103);                            // but it gets there
        // the setting is felt over its whole range on a scene cut, and 30 is as soft as one pace for everything
        int last = 161;
        for (int s = 0; s <= 30; s += 5) {
            const int v = step(s, 60, 160, 2);
            CHECK(v <= last - (s ? 4 : 1));
            last = v;
        }
        CHECK(std::abs(step(30, 60, 160, 2) - 77) <= 1); // 100 x (1 - (10/11)^2)
        CHECK(step(0, 60, 160, 1) == 160);
    }
    return report("effects");
}
