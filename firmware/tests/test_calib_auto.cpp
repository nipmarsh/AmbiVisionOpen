// Automatic device calibrations (calib_auto): same cases as test/calib.test.js (simulated camera).
#include "../src/calib_auto.h"
#include "check.h"
#include <cmath>
#include <vector>

using namespace calauto;


int main()
{
    // colour bands: amplitude increasing with the modulation
    auto stripes = [](double amp) {
        std::vector<uint8_t> v(640 * 480 * 3);
        for (int y = 0; y < 480; ++y) for (int x = 0; x < 640; ++x) {
            const double ph = 2 * M_PI * y / 60;
            uint8_t *q = &v[(size_t(y) * 640 + size_t(x)) * 3];
            q[0] = uint8_t(150 * (1 + amp * std::sin(ph))); q[1] = uint8_t(150 * (1 + amp * std::sin(ph + 2.1))); q[2] = uint8_t(150 * (1 + amp * std::sin(ph + 4.2)));
        }
        return v;
    };
    const auto s0 = stripes(0), s1 = stripes(0.05), s2 = stripes(0.1);
    const double a0 = stripeAmplitude({640, 480, s0.data()}, 270, 370, 128, 352);
    const double a1 = stripeAmplitude({640, 480, s1.data()}, 270, 370, 128, 352);
    const double a2 = stripeAmplitude({640, 480, s2.data()}, 270, 370, 128, 352);
    CHECK(a0 < 0.3); CHECK(a1 > 2); CHECK(a2 > 1.7 * a1);

    // exposure sweep: minima at multiples of 128 ‰ -> the longest one (896)
    { int p = 0;
      const auto r = findExposure([&](int v) { p = v; }, [&]() { return std::optional<double>(0.5 + 6 * std::fabs(std::sin(M_PI * p / 128))); }, [](const std::string &) {});
      CHECK(r.has_value()); CHECK(r->permille % 128 <= 2 || r->permille % 128 >= 126); CHECK(r->permille >= 880); }
    // impossible measurement (cancellation) -> no result
    { const auto r = findExposure([](int) {}, []() { return std::optional<double>(); }, [](const std::string &) {});
      CHECK(!r.has_value()); }

    // per-side tint: neutralises each zone without changing its brightness
    { Mean s[4];
      s[0] = {0.5, 0.5, 0.5, 0, 10}; s[1] = {0.6, 0.45, 0.45, 0, 10}; s[2] = {0.4, 0.4, 0.4, 0, 10}; s[3] = {0.3, 0.3, 0.45, 0, 10};
      int g[4][3];
      CHECK(zoneGainsFromSides(s, g));
      CHECK_EQ(g[0][0], 100); CHECK_EQ(g[1][0], 83); CHECK_EQ(g[1][1], 111); CHECK_EQ(g[3][2], 78); CHECK_EQ(g[3][0], 117);
      s[2].n = 0; CHECK(!zoneGainsFromSides(s, g)); }

    // tint per LED: a side neutral in its middle and bluish (less green) in a corner gets its corner corrected
    { const unsigned sides[4] = {10, 20, 10, 20};
      std::vector<double> leds(60 * 3, 200.0);
      // top side (LEDs 10..29): first 3 LEDs (top-left corner) less green; one saturated LED in the middle
      for (int i = 10; i < 13; ++i) { leds[size_t(i) * 3] = 210; leds[size_t(i) * 3 + 1] = 160; leds[size_t(i) * 3 + 2] = 215; }
      leds[20 * 3 + 1] = 255;
      // right side: all reddish (one gain per side is enough there)
      for (int i = 30; i < 40; ++i) leds[size_t(i) * 3] = 240;
      int sg[4][3];
      std::vector<float> sh;
      CHECK(ledShading(leds, sides, sg, sh));
      CHECK(sh.size() == 180);
      CHECK_EQ(sg[0][0], 100); CHECK_EQ(sg[0][1], 100);           // left: neutral
      CHECK(sg[2][0] < 95 && sg[2][1] > 103);                     // right: red lowered for the whole side
      CHECK(std::fabs(sh[35 * 3] - 1) < 0.01f);                   // ... so nothing left per LED there
      const float cornerG = sh[10 * 3 + 1], midG = sh[25 * 3 + 1];
      CHECK(cornerG > 1.05f && cornerG > midG);                   // corner: more green than the side's mean
      CHECK(sh[10 * 3 + 2] < 1.f);                                // ... and less blue
      CHECK(std::fabs(sh[20 * 3 + 1] - sh[21 * 3 + 1]) < 0.02f);  // saturated LED: its neighbours' value
      // the product side gain x LED stays the LED's own neutralising gain (smoothed)
      CHECK(sh[25 * 3 + 1] * sg[1][1] / 100.f > 0.97f && sh[25 * 3 + 1] * sg[1][1] / 100.f < 1.01f);
      std::vector<double> dark(60 * 3, 5.0);
      CHECK(!ledShading(dark, sides, sg, sh)); }

    // mean: saturated points excluded and counted
    { const uint8_t px[] = {100, 100, 100, 255, 255, 255, 100, 100, 100, 50, 50, 50};
      const Mean m = meanAt({2, 2, px}, {{0, 0}, {1, 0}, {0, 1}});
      CHECK_EQ(m.n, 2); CHECK(std::fabs(m.sat - 1.0 / 3) < 1e-9); CHECK(std::fabs(m.r - 100) < 0.6); }
    CHECK(fr(12.5, 1) == "12.5");

    return report("calib_auto");
}
