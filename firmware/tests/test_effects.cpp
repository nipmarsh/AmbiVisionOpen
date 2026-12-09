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
    // dark-scene threshold: whole slider within the reachable gain range (24..48 measured)
    CHECK(near(darkThreshold(16, 48, 0), 16)); CHECK(near(darkThreshold(16, 48, 100), 48));
    CHECK(near(darkThreshold(16, 48, 50), 16 * std::sqrt(3.f)));
    CHECK(darkThreshold(16, 48, 40) < darkThreshold(16, 48, 60)); // still acts above 40 (it no longer did)
    CHECK(near(darkThreshold(30, 20, 70), 30)); // ceiling below the reference: no scaling range
    CHECK(near(darkThreshold(0, 48, 100), 48)); CHECK(near(darkThreshold(16, 48, 250), 48));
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
        CHECK(v[2 * 3 + 1] > 100 && v[2 * 3 + 1] < 135);        // half the light of the excess
        CHECK(v[1 * 3 + 1] > 100 && v[1 * 3 + 1] < v[2 * 3 + 1]); // neighbours a little
        CHECK(v[0] == 100 && v[2 * 3] == 100);                    // other channels untouched
        CHECK(v[5 * 3 + 1] == 100);                               // two LEDs away: untouched
        // a corner LED (last of the left side) darker than both sides: pulled up by its neighbour across the corner
        std::vector<uint8_t> w(30, 120);
        w[4 * 3] = w[4 * 3 + 1] = w[4 * 3 + 2] = 60;
        fx::spatialSmooth(w, sides);
        CHECK(w[4 * 3] > 85 && w[5 * 3] < 120 && w[5 * 3] > 100);
        // round the strip: the last LED touches the first
        std::vector<uint8_t> r(30, 0);
        r[9 * 3] = 200;
        fx::spatialSmooth(r, sides);
        CHECK(r[0] > 0 && r[8 * 3] > 0 && r[3] == 0);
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
