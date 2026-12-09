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

    // colour matrix: a camera that leaks each primary into the other channels is undone
    { // camera (linear) = A · true colour
      const double A[3][3] = {{0.80, 0.10, 0.02}, {0.25, 0.70, 0.12}, {0.05, 0.15, 0.90}};
      auto enc = [](double x) { x = std::max(0.0, std::min(1.0, x)); return 255 * (x <= 0.0031308 ? 12.92 * x : 1.055 * std::pow(x, 1 / 2.4) - 0.055); };
      auto cam = [&](const double t[3], double out[3]) { for (int i = 0; i < 3; ++i) out[i] = enc(A[i][0] * t[0] + A[i][1] * t[1] + A[i][2] * t[2]); };
      const double tk[3] = {0, 0, 0}, tr[3] = {0.9, 0, 0}, tg[3] = {0, 0.9, 0}, tb[3] = {0, 0, 0.9}, tw[3] = {0.9, 0.9, 0.9};
      double k[3], r[3], g[3], b[3], w[3];
      cam(tk, k); cam(tr, r); cam(tg, g); cam(tb, b); cam(tw, w);
      float m[9];
      CHECK(primaryMatrix(k, r, g, b, w, m));
      // orange (linear 0.8, 0.18, 0) seen by the camera, corrected: green/red back to ~0.22, blue ~0
      const double to[3] = {0.8, 0.18, 0};
      double co[3];
      cam(to, co);
      uint8_t px[6] = {uint8_t(std::lround(co[0])), uint8_t(std::lround(co[1])), uint8_t(std::lround(co[2])),
                       uint8_t(std::lround(w[0])), uint8_t(std::lround(w[1])), uint8_t(std::lround(w[2]))};
      applyMatrix(m, px, 2);
      auto lin = [](int v) { const double c = v / 255.0; return c <= 0.04045 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4); };
      CHECK(std::fabs(lin(px[1]) / lin(px[0]) - 0.225) < 0.03);
      CHECK(px[2] <= 3);
      CHECK(std::abs(int(px[3]) - int(px[4])) <= 1 && std::abs(int(px[4]) - int(px[5])) <= 1); // white neutral
      // identity: a camera without cross-talk changes nothing
      const double I3[3][3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
      auto cam1 = [&](const double t[3], double out[3]) { for (int i = 0; i < 3; ++i) out[i] = enc(I3[i][0] * t[0] + I3[i][1] * t[1] + I3[i][2] * t[2]); };
      cam1(tk, k); cam1(tr, r); cam1(tg, g); cam1(tb, b); cam1(tw, w);
      CHECK(primaryMatrix(k, r, g, b, w, m));
      uint8_t q[3] = {200, 120, 40};
      applyMatrix(m, q, 1);
      CHECK(std::abs(q[0] - 200) <= 1 && std::abs(q[1] - 120) <= 1 && std::abs(q[2] - 40) <= 1);
      // a pattern missing (blue shows nothing): refused
      const double none[3] = {0, 0, 0};
      CHECK(!primaryMatrix(k, r, g, none, w, m)); }
    // saturation: unclipped, each minor channel falls in a straight line as the saturation rises; the camera clips
    // it at 0. Chosen: the highest saturation where every line stays ≥ 2.
    { const std::vector<int> sats = {101, 80, 64, 48, 40, 32, 24, 16};
      // channel = max(0, a − b·s): (a, b) per primary and minor channel
      auto make = [&](const double ab[3][3][2], std::vector<std::array<double, 3>> seen[3]) {
          for (int p = 0; p < 3; ++p) {
              seen[p].clear();
              for (int s : sats) {
                  std::array<double, 3> v{};
                  for (int c = 0; c < 3; ++c) v[size_t(c)] = c == p ? 200 : std::max(0.0, ab[p][c][0] - ab[p][c][1] * s);
                  seen[p].push_back(v);
              }
          }
      };
      const double black[3] = {1, 1, 1};
      std::vector<std::array<double, 3>> seen[3];
      // red's green reaches 0 (above black) at s = 50 -> 48 is the highest kept (line 1 + 60 − 1.2·48 − 1 = 2.4)
      const double ab[3][3][2] = {{{0, 0}, {61, 1.2}, {41, 0.5}}, {{41, 0.3}, {0, 0}, {51, 0.3}}, {{31, 0.2}, {41, 0.3}, {0, 0}}};
      make(ab, seen);
      CHECK(sats[pickSaturation(sats, seen, black)] == 48);
      // a channel that genuinely stays weak (blue's red: 1 + 9 − 0.05·s) still allows a high saturation
      double ab2[3][3][2];
      for (int p = 0; p < 3; ++p) for (int c = 0; c < 3; ++c) for (int k = 0; k < 2; ++k) ab2[p][c][k] = ab[p][c][k];
      ab2[0][1][0] = 200; ab2[0][1][1] = 0.5; // red's green no longer limits
      ab2[0][2][0] = 200; ab2[0][2][1] = 0.5; // nor red's blue
      ab2[2][0][0] = 10; ab2[2][0][1] = 0.05;
      make(ab2, seen);
      CHECK(sats[pickSaturation(sats, seen, black)] == 101);
      // a channel too weak to measure (green's blue never 6 above black) does not limit
      ab2[1][2][0] = 6; ab2[1][2][1] = 0.05;
      make(ab2, seen);
      CHECK(sats[pickSaturation(sats, seen, black)] == 101);
      // a strong channel that the camera clips early (red's green 1 + 60 − 2·s: gone by 30): 24
      ab2[0][1][0] = 61; ab2[0][1][1] = 2;
      make(ab2, seen);
      CHECK(sats[pickSaturation(sats, seen, black)] == 24); }
    // colour table by gain: a camera whose cross-talk grows with the gain; each gain's red becomes pure red
    { auto enc = [](double x) { x = std::max(0.0, std::min(1.0, x)); return 255 * (x <= 0.0031308 ? 12.92 * x : 1.055 * std::pow(x, 1 / 2.4) - 0.055); };
      auto lin = [](double v) { const double c = v / 255.0; return c <= 0.04045 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4); };
      // camera (linear) = gain/16 · A(gain) · colour, leak l(gain) of each primary into the other channels
      auto cam = [&](int gain, const double t[3], double out[3]) {
          const double l = 0.02 * gain / 16.0, s = gain / 16.0 * 0.3;
          for (int i = 0; i < 3; ++i) out[i] = enc(s * (t[i] + l * (t[(i + 1) % 3] + t[(i + 2) % 3])));
      };
      const double tk[3] = {0, 0, 0}, tr[3] = {1, 0, 0}, tg[3] = {0, 1, 0}, tb[3] = {0, 0, 1}, tw[3] = {1, 1, 1};
      std::vector<GainColours> seen;
      for (int gain : {16, 32, 64}) {
          GainColours gc;
          gc.gain = gain;
          cam(gain, tk, gc.k); cam(gain, tr, gc.r); cam(gain, tg, gc.g); cam(gain, tb, gc.b);
          seen.push_back(gc);
      }
      double w[3];
      cam(16, tw, w);
      ColourTable tab;
      CHECK(colourTable(seen, 0, w, tab));
      CHECK(tab.gains.size() == 3 && tab.gains.front() == 16 && tab.gains.back() == 64);
      // red at gain 64 (leak 8 %): pure red through the table's matrix at 64
      double c[3];
      cam(64, tr, c);
      float m[9];
      tab.at(64, m);
      uint8_t px[3] = {uint8_t(std::lround(c[0])), uint8_t(std::lround(c[1])), uint8_t(std::lround(c[2]))};
      applyMatrix(m, px, 1);
      CHECK(px[1] <= 2 && px[2] <= 2 && px[0] > 150);
      // in between (gain 45, leak 5.6 %): interpolated, still close to pure red
      cam(45, tr, c);
      tab.at(45, m);
      uint8_t q[3] = {uint8_t(std::lround(c[0])), uint8_t(std::lround(c[1])), uint8_t(std::lround(c[2]))};
      applyMatrix(m, q, 1);
      CHECK(lin(q[1]) / lin(q[0]) < 0.006 && lin(q[2]) / lin(q[0]) < 0.006);
      // without correction the green share would have been ~5 %
      CHECK(lin(c[1]) / lin(c[0]) > 0.04);
      // white at the base gain stays neutral
      tab.at(16, m);
      uint8_t ww[3] = {uint8_t(std::lround(w[0])), uint8_t(std::lround(w[1])), uint8_t(std::lround(w[2]))};
      applyMatrix(m, ww, 1);
      CHECK(std::abs(ww[0] - ww[1]) <= 1 && std::abs(ww[1] - ww[2]) <= 1);
      // outside the measured gains: the nearest
      float a[9], b2[9];
      tab.at(8, a); tab.at(16, b2);
      CHECK(std::equal(a, a + 9, b2));
      // empty table: identity
      ColourTable none;
      none.at(30, a);
      CHECK(a[0] == 1 && a[4] == 1 && a[8] == 1 && a[1] == 0); }
    return report("calib_auto");
}
