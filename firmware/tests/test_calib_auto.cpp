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

    // mean: saturated points excluded and counted
    { const uint8_t px[] = {100, 100, 100, 255, 255, 255, 100, 100, 100, 50, 50, 50};
      const Mean m = meanAt({2, 2, px}, {{0, 0}, {1, 0}, {0, 1}});
      CHECK_EQ(m.n, 2); CHECK(std::fabs(m.sat - 1.0 / 3) < 1e-9); CHECK(std::fabs(m.r - 100) < 0.6); }
    CHECK(fr(12.5, 1) == "12.5");

    // difference on the points valid in both pictures: a point saturated in one is dropped from both
    { const uint8_t on[2 * 3] = {200, 200, 255, 100, 100, 100}, off[2 * 3] = {20, 20, 20, 50, 50, 50};
      const Rgb A{2, 1, on}, B{2, 1, off};
      const std::vector<Pt> pts = {{0, 0}, {1, 0}};
      const Mean d = linearDiffAt(A, B, pts);
      CHECK_EQ(d.n, 1); CHECK(std::fabs(d.sat - 0.5) < 1e-9);
      CHECK(d.r > 0.09 && std::fabs(d.r - d.b) < 1e-9); }
    // Strip white balance (null method): a simulated strip (blue 3× brighter, green 1.3×, camera tint 1/zone at
    // the bottom) converges to gains making diff·zone neutral
    { const int z[3] = {85, 107, 112};
      const double strip[3] = {1.0, 1.3, 3.0};
      double g[3] = {1, 1, 1}, dev = 1;
      int it = 0;
      for (; it < 12 && dev > 0.02; ++it) {
          double d[3];
          for (int k = 0; k < 3; ++k) d[k] = 0.05 * g[k] * strip[k] * 100.0 / z[k];
          dev = stripStep(d, z, g);
      }
      CHECK(dev >= 0 && dev <= 0.02);
      CHECK(it <= 8);
      CHECK(std::fabs((g[0]) - (1.0)) <= (1e-9));
      CHECK(std::fabs((g[1]) - (1 / 1.3)) <= (0.03));
      CHECK(std::fabs((g[2]) - (1 / 3.0)) <= (0.03)); }
    // already neutral: unchanged, deviation 0
    { const int z[3] = {100, 100, 100};
      double g[3] = {1, 0.5, 0.3};
      const double d[3] = {0.03, 0.03, 0.03};
      CHECK(std::fabs((stripStep(d, z, g)) - (0)) <= (1e-9));
      CHECK(std::fabs((g[1]) - (0.5)) <= (1e-9)); CHECK(std::fabs((g[2]) - (0.3)) <= (1e-9)); }
    // too faint -> -1; floor 0.1
    { const int z[3] = {100, 100, 100};
      double g[3] = {1, 1, 1};
      const double faint[3] = {0.0005, 0.03, 0.03};
      CHECK(stripStep(faint, z, g) < 0);
      const double blue[3] = {0.01, 0.01, 0.9};
      stripStep(blue, z, g);
      CHECK(std::fabs((g[2]) - (0.1)) <= (1e-9)); }
    return report("calib_auto");
}
