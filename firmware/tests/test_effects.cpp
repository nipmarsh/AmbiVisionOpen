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
    return report("effects");
}
