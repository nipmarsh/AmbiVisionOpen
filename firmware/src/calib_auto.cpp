#include "calib_auto.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <map>

namespace calauto {

static const std::array<double, 256> &lut()
{
    static const std::array<double, 256> t = [] {
        std::array<double, 256> a{};
        for (int i = 0; i < 256; ++i) {
            const double c = i / 255.0;
            a[size_t(i)] = c <= 0.04045 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4);
        }
        return a;
    }();
    return t;
}

static double enc(double l)
{
    const double c = l <= 0.0031308 ? 12.92 * l : 1.055 * std::pow(l, 1 / 2.4) - 0.055;
    return std::max(0.0, std::min(255.0, c * 255));
}

Mean linearMeanAt(const Rgb &img, const std::vector<Pt> &pts)
{
    Mean m;
    int sat = 0;
    for (const Pt &p : pts) {
        if (p.x < 0 || p.y < 0 || p.x >= img.w || p.y >= img.h) continue;
        const uint8_t *q = img.px + (size_t(p.y) * size_t(img.w) + size_t(p.x)) * 3;
        if (q[0] >= 250 || q[1] >= 250 || q[2] >= 250) { ++sat; continue; }
        m.r += lut()[q[0]];
        m.g += lut()[q[1]];
        m.b += lut()[q[2]];
        ++m.n;
    }
    if (m.n) { m.r /= m.n; m.g /= m.n; m.b /= m.n; }
    m.sat = (m.n + sat) ? double(sat) / (m.n + sat) : 0;
    return m;
}

Mean meanAt(const Rgb &img, const std::vector<Pt> &pts, int satLevel)
{
    Mean m;
    int sat = 0;
    double r = 0, g = 0, b = 0;
    for (const Pt &p : pts) {
        if (p.x < 0 || p.y < 0 || p.x >= img.w || p.y >= img.h) continue;
        const uint8_t *q = img.px + (size_t(p.y) * size_t(img.w) + size_t(p.x)) * 3;
        if (q[0] >= satLevel || q[1] >= satLevel || q[2] >= satLevel) { ++sat; continue; }
        r += lut()[q[0]];
        g += lut()[q[1]];
        b += lut()[q[2]];
        ++m.n;
    }
    m.sat = (m.n + sat) ? double(sat) / (m.n + sat) : 0;
    if (m.n) { m.r = enc(r / m.n); m.g = enc(g / m.n); m.b = enc(b / m.n); }
    else if (sat) { m.r = m.g = m.b = 255; } // everything saturated: unusable value, but reported
    return m;
}

double stripeAmplitude(const Rgb &img, int x0, int x1, int y0, int y1)
{
    x0 = std::max(0, x0); y0 = std::max(0, y0);
    x1 = std::min(img.w - 1, x1); y1 = std::min(img.h - 1, y1);
    if (x1 < x0 || y1 < y0) return 0;
    std::vector<std::array<double, 3>> rows;
    for (int y = y0; y <= y1; ++y) {
        double s[3] = {0, 0, 0};
        const uint8_t *q = img.px + (size_t(y) * size_t(img.w) + size_t(x0)) * 3;
        for (int x = x0; x <= x1; ++x, q += 3) { s[0] += q[0]; s[1] += q[1]; s[2] += q[2]; }
        double l = (s[0] + s[1] + s[2]) / 3;
        if (l <= 0) l = 1;
        rows.push_back({s[0] / l, s[1] / l, s[2] / l});
    }
    const int W = std::max(5, int(std::lround(img.h / 8.0)));
    const int n = int(rows.size());
    double acc = 0;
    long cnt = 0;
    for (int i = 0; i < n; ++i) {
        const int a = std::max(0, i - (W >> 1)), z = std::min(n, a + W);
        for (int c = 0; c < 3; ++c) {
            double m = 0;
            for (int j = a; j < z; ++j) m += rows[size_t(j)][size_t(c)];
            const double d = rows[size_t(i)][size_t(c)] - m / (z - a);
            acc += d * d;
            ++cnt;
        }
    }
    return cnt ? 100 * std::sqrt(acc / double(cnt)) : 0;
}

std::string fr(double v, int decimals)
{
    char b[32];
    std::snprintf(b, sizeof b, "%.*f", decimals, v);
    return std::string(b);
}

std::optional<ExposureResult> findExposure(const std::function<void(int)> &set,
                                           const std::function<std::optional<double>()> &measure, const Log &log,
                                           int from, int to, int coarse, int fine)
{
    std::map<int, double> seen;
    auto at = [&](int p) -> bool {
        if (seen.count(p)) return true;
        set(p);
        const auto a = measure();
        if (!a) return false;
        seen[p] = *a;
        log("Exposure " + fr(p / 10.0, 1) + " % of the frame: bands " + fr(*a, 2) + " %");
        return true;
    };
    for (int p = from; p >= to; p -= coarse)
        if (!at(p)) return std::nullopt;
    if (seen.empty()) return std::nullopt;
    int best0 = seen.begin()->first;
    for (const auto &[p, a] : seen) if (a < seen[best0]) best0 = p;
    for (int p = std::min(from, best0 + coarse - fine); p >= std::max(to, best0 - coarse + fine); p -= fine)
        if (!at(p)) return std::nullopt;
    double mn = 1e18, mx = 0;
    for (const auto &[p, a] : seen) { mn = std::min(mn, a); mx = std::max(mx, a); }
    ExposureResult r;
    r.permille = 0;
    for (const auto &[p, a] : seen) if (a <= mn * 1.15 && p > r.permille) r.permille = p;
    r.amplitude = seen[r.permille];
    r.worst = mx;
    return r;
}

bool zoneGainsFromSides(const Mean sides[4], int out[4][3])
{
    for (int s = 0; s < 4; ++s) {
        const Mean &c = sides[s];
        if (c.n == 0 || c.r <= 0.002 || c.g <= 0.002 || c.b <= 0.002) return false;
        const double m = (c.r + c.g + c.b) / 3;
        const double v[3] = {c.r, c.g, c.b};
        for (int k = 0; k < 3; ++k) out[s][k] = std::max(60, std::min(160, int(std::lround(100 * m / v[k]))));
    }
    return true;
}

bool ledShading(const std::vector<double> &leds, const unsigned sides[4], int sideGain[4][3], std::vector<float> &shading)
{
    static constexpr int HALF = 4;
    const size_t n = size_t(sides[0]) + sides[1] + sides[2] + sides[3];
    if (n == 0 || leds.size() < n * 3) return false;
    shading.assign(n * 3, 1.f);
    size_t first = 0;
    for (int s = 0; s < 4; ++s) {
        const size_t len = sides[s];
        // raw gains of the usable LEDs (each channel clearly above black and below saturation)
        std::vector<std::array<double, 3>> g(len);
        std::vector<bool> ok(len, false);
        size_t usable = 0;
        for (size_t i = 0; i < len; ++i) {
            const double *v = &leds[(first + i) * 3];
            if (std::min({v[0], v[1], v[2]}) < 12 || std::max({v[0], v[1], v[2]}) > 248) continue;
            const double m = (v[0] + v[1] + v[2]) / 3;
            for (int k = 0; k < 3; ++k) g[i][size_t(k)] = m / v[k];
            ok[i] = true;
            ++usable;
        }
        if (len && usable < 3) return false;
        // smoothing within the side: mean of the usable LEDs within ±HALF, widened until one is found
        std::vector<std::array<double, 3>> sm(len);
        std::array<double, 3> mean = {0, 0, 0};
        for (size_t i = 0; i < len; ++i) {
            std::array<double, 3> acc = {0, 0, 0};
            int cnt = 0;
            for (int w = HALF; cnt == 0; w *= 2)
                for (long j = long(i) - w; j <= long(i) + w; ++j)
                    if (j >= 0 && j < long(len) && ok[size_t(j)]) {
                        for (int k = 0; k < 3; ++k) acc[size_t(k)] += g[size_t(j)][size_t(k)];
                        ++cnt;
                    }
            for (int k = 0; k < 3; ++k) { sm[i][size_t(k)] = acc[size_t(k)] / cnt; mean[size_t(k)] += sm[i][size_t(k)] / double(len); }
        }
        for (int k = 0; k < 3; ++k) {
            sideGain[s][k] = len ? std::max(60, std::min(160, int(std::lround(100 * mean[size_t(k)])))) : 100;
            const double applied = sideGain[s][k] / 100.0;
            for (size_t i = 0; i < len; ++i)
                shading[(first + i) * 3 + size_t(k)] = float(std::max(0.7, std::min(1.43, sm[i][size_t(k)] / applied)));
        }
        first += len;
    }
    return true;
}

} // namespace calauto
