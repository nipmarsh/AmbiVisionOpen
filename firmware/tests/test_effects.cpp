// Screen average trusted by the LEDs (fx::trustedAverage): in a dark scene its tint is faded to grey.
#include "check.h"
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
    return report("effects");
}
