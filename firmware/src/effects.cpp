#include "effects.h"
#include <algorithm>
#include <array>
#include <cmath>

namespace fx {

void trustedAverage(const float in[3], float out[3])
{
    const float lum = (in[0] + in[1] + in[2]) / 3.f;
    const float s = std::max(0.f, std::min(1.f, (lum - kAvgNeutralLevel) / (kAvgTrustLevel - kAvgNeutralLevel)));
    for (int c = 0; c < 3; ++c) out[c] = lum + (in[c] - lum) * s;
}

namespace {

// Fractional part in [0, 1) (replaces fmod(fmod(h, 1) + 1, 1))
inline double frac(double h) { return h - std::floor(h); }

void hsv(double h, double s, double v, uint8_t &r, uint8_t &g, uint8_t &b)
{
    h = frac(h) * 6.0;
    const int i = std::min(5, int(h));
    const double f = h - i, p = v * (1 - s), q = v * (1 - s * f), t = v * (1 - s * (1 - f));
    double rr, gg, bb;
    switch (i) {
    case 0: rr = v; gg = t; bb = p; break;
    case 1: rr = q; gg = v; bb = p; break;
    case 2: rr = p; gg = v; bb = t; break;
    case 3: rr = p; gg = q; bb = v; break;
    case 4: rr = t; gg = p; bb = v; break;
    default: rr = v; gg = p; bb = q; break;
    }
    r = uint8_t(rr * 255 + 0.5);
    g = uint8_t(gg * 255 + 0.5);
    b = uint8_t(bb * 255 + 0.5);
}

constexpr double TWO_PI = 6.283185307179586477;

// Table sine (1024 points per turn, linear interpolation: error < 5e-6, invisible on 8 bits): the "nature"
// effect needed 6 per LED and per frame.
struct SinTable {
    static constexpr int N = 1024;
    float v[N + 1];
    SinTable()
    {
        for (int i = 0; i <= N; ++i) v[i] = float(std::sin(TWO_PI * i / N));
    }
    double operator()(double x) const
    {
        const double t = frac(x * (1.0 / TWO_PI)) * N;
        const int i = std::min(N - 1, int(t));
        const double f = t - i;
        return v[i] + (v[i + 1] - v[i]) * f;
    }
};
const SinTable &sinTable()
{
    static const SinTable t; // thread-safe initialisation (C++11)
    return t;
}

// Deterministic smooth noise (sum of sines) for the "nature" effect
inline double wave(const SinTable &sn, double x, double seed) { return 0.5 + 0.25 * sn(x + seed) + 0.25 * sn(1.7 * x + 2.3 * seed); }

} // namespace

void mood(int sub, int speed, uint8_t r0, uint8_t g0, uint8_t b0, unsigned n, double t, std::vector<uint8_t> &rgb)
{
    rgb.resize(size_t(n) * 3); // capacity kept from frame to frame
    uint8_t *o = rgb.data();
    const double sp = 0.05 + speed / 200.0 * 0.95; // 0..200 -> 0.05..1
    const double inv = n ? 1.0 / n : 0;
    switch (sub) {
    case RELAX: { // slow breathing of the chosen colour (same colour everywhere)
        const double k = 0.55 + 0.45 * std::sin(t * sp * 1.2);
        const uint8_t r = uint8_t(r0 * k), g = uint8_t(g0 * k), b = uint8_t(b0 * k);
        for (unsigned i = 0; i < n; ++i, o += 3) { o[0] = r; o[1] = g; o[2] = b; }
        break;
    }
    case DISCO: { // vivid colours changing by blocks (8 blocks: 8 colours computed)
        const int step = int(t * (1 + sp * 6));
        uint8_t cache[8][3];
        bool have[8] = {false, false, false, false, false, false, false, false};
        for (unsigned i = 0; i < n; ++i, o += 3) {
            const int block = std::min(7, int(double(i) / n * 8)); // pos = i / n
            if (!have[block]) {
                hsv(((step * 7 + block * 3) % 12) / 12.0, 1, 1, cache[block][0], cache[block][1], cache[block][2]);
                have[block] = true;
            }
            o[0] = cache[block][0]; o[1] = cache[block][1]; o[2] = cache[block][2];
        }
        break;
    }
    case RAINBOW: {
        const double h0 = t * sp * 0.2;
        for (unsigned i = 0; i < n; ++i, o += 3) hsv(i * inv + h0, 1, 1, o[0], o[1], o[2]);
        break;
    }
    case NATURE: { // slowly waving greens, blues and ochres
        const SinTable &sn = sinTable();
        const double x0 = t * sp * 0.6;
        for (unsigned i = 0; i < n; ++i, o += 3) {
            const double x = x0 + i * inv * 6.0;
            const double h = 0.08 + 0.5 * wave(sn, x, 1.0);
            hsv(h, 0.55 + 0.35 * wave(sn, x * 0.7, 4.0), 0.5 + 0.5 * wave(sn, x * 0.5, 7.0), o[0], o[1], o[2]);
        }
        break;
    }
    default: // MANUAL: fixed colour
        for (unsigned i = 0; i < n; ++i, o += 3) { o[0] = r0; o[1] = g0; o[2] = b0; }
        break;
    }
}

bool foldCaptureStyle(DeviceConfig &c)
{
    const int s = c.captureMode;
    if (s == 1) return false;
    switch (s) {
    case 2: c.generalSmoothing = std::min(30, c.generalSmoothing * 2); break; // soft
    case 3: c.generalSmoothing /= 3; break;                                  // fast
    case 4: c.generalMixingRatio = 100; break;                               // average
    case 5:                                                                  // user
        c.generalSmoothing = c.userSmoothing; c.generalMixingRatio = c.userMixingRatio; c.generalFPS = c.userFPS;
        break;
    default: break;
    }
    c.captureMode = 1;
    return true;
}

Profile profileFor(const DeviceConfig &c)
{
    Profile p;
    p.smoothing = c.generalSmoothing;
    p.mixing = c.generalMixingRatio;
    p.eyestrain = 0; // anti-flash: no effect below 250 (replayed films), the smoothing already softens the cuts
    p.fps = c.generalFPS;
    // The floor is light on the strip: the output gamma (GAMMAS, mean of the three) comes after, so it is raised
    // through its inverse here (40 at gamma 1.5: 14 on the strip, as at gamma 1)
    const double gm = std::max(10, c.gammaRed + c.gammaGreen + c.gammaBlue) / 300.0;
    const double fl = std::max(0, std::min(40, c.darkFloor)) / 255.0;
    p.darkFloor = float(255.0 * std::pow(fl, 1.0 / gm));
    p.gamma = float(gm);
    p.fps = std::max(5, std::min(60, p.fps));
    return p;
}

void Smoother::process(const Profile &p, const std::vector<uint8_t> &in, const float avg[3], std::vector<uint8_t> &out, float dt,
                       float gainComp, std::vector<uint16_t> *fine)
{
    if (fine) fine->resize(in.size());
    if (state_.size() != in.size()) {
        state_.resize(in.size());
        for (size_t i = 0; i < in.size(); ++i) state_[i] = in[i] * gainComp;
        conf_.assign(in.size() / 3, 1.f);
    }
    if (held_.size() != in.size()) {
        held_.resize(in.size());
        for (size_t i = 0; i < in.size(); ++i) held_[i] = uint8_t(std::max(0.f, std::min(255.f, state_[i] + 0.5f)));
    }
    out.resize(in.size());
    if (!(dt >= 0)) dt = 1.f / REF_FPS;            // NaN: no reference
    dt = std::min(dt, 0.25f);                        // gap (standby, slow camera): no jump
    const float frames = dt * REF_FPS;               // number of elapsed "frames at 30 fps"
    const float a30 = 1.f / (1.f + std::max(0, std::min(30, p.smoothing)) / 3.f); // 0 -> immediate, 30 -> ~0.09
    const float alpha = a30 >= 1.f ? 1.f : 1.f - std::pow(1.f - a30, frames);
    const float sm = float(std::max(0, std::min(30, p.smoothing)));
    const float fast30 = 1.f / (1.f + sm * sm / 90.f); // pace of a real change: 0 -> immediate, 30 -> a30
    const float fast = fast30 >= 1.f ? 1.f : 1.f - std::pow(1.f - fast30, frames);
    const float fastLo = FAST_LO * sm, fastK = 1.f / std::max(0.1f, (FAST_HI - FAST_LO) * sm);
    const float mix = std::max(0, std::min(100, p.mixing)) / 100.f;
    const float maxStep = p.eyestrain > 0 ? std::max(2.f, 255.f - std::min(250, p.eyestrain)) * frames : 255.f;
    // Target = input × (1 - mix) + average × mix (constant terms hoisted out of the loop); loop per LED over
    // 3 components, without modulo
    const float keep = p.average ? 0.f : 1 - mix;
    float base[3];
    for (int c = 0; c < 3; ++c) base[c] = (p.average ? avg[c] : avg[c] * mix) * gainComp;
    const uint8_t *src = in.data();
    float *st = state_.data();
    uint8_t *dst = out.data();
    const size_t n = in.size() / 3 * 3;
    const float k = keep * gainComp;
    // Dark scenes: each LED gets a VERY FAINT WHITE (DARK_FLOOR) ADDED to its light, in the strip's linear light,
    // fading out once the LED itself reaches kFloorFade × the floor: never off (DARK_FLOOR = 8 is still 1 on 5-bit
    // controllers, value >> 3), and the camera noise of a black picture (LEDs at 0..3, each channel jumping between
    // levels -> "fairy lights") hidden under a neutral white. Adjustable (DARK_FLOOR, 0 = fade to black). The floor
    // used to REPLACE every LED below DARK_LEVEL = floor + 16: raising it flattened the whole strip to one white
    // (at 20, 99 % of the LEDs at the floor in mid scenes); added, it lifts the light and keeps its variations.
    // Smoothing is up to 4× slower below DARK_LEVEL (soft transition).
    // The colour only comes from what the CAMERA sees at THIS LED (its own raw level, before gain compensation and
    // without the average mixed in: measured noise ≈ 2.5): a LED the camera sees as black is dimmed to its share of
    // DARK_LEVEL before the floor is added. At the default 50 % mixing a black edge took half the average (a face:
    // 36,23,16), counted as seen, and the whole strip showed the average's tint ("dark scenes go red").
    const float DARK_FLOOR = float(p.darkFloor), DARK_LEVEL = std::max(24.f, DARK_FLOOR + 16.f);
    const float gm = std::max(0.1f, p.gamma), invGm = 1.f / gm;
    const float Lf = DARK_FLOOR > 0.f ? std::pow(DARK_FLOOR / 255.f, gm) : 0.f; // floor in linear light
    const float fadeL = Lf > 0.f ? 1.f / (kFloorFade * Lf) : 0.f;
    const float invComp = gainComp > 0 ? 1.f / gainComp : 1.f;
    if (Lf > 0.f) lin_.resize(n);
    float sumL = 0.f;
    auto put = [&](size_t i, float r, float g, float b) { // output: fine values, then the hysteresis
        const float v3[3] = {r, g, b};
        for (int c = 0; c < 3; ++c) {
            const float v = std::max(0.f, std::min(255.f, v3[c]));
            if (fine) (*fine)[i + size_t(c)] = uint16_t(std::lround(v * 256.f) > 65535 ? 65535 : std::lround(v * 256.f));
            uint8_t &h = held_[i + size_t(c)];
            if (std::fabs(v - float(h)) >= HOLD) h = uint8_t(v + 0.5f);
            dst[i + size_t(c)] = h;
        }
    };
    for (size_t i = 0; i < n; i += 3) {
        float t[3];
        for (int c = 0; c < 3; ++c) t[c] = p.average ? base[c] : src[i + c] * k + base[c];
        const float tmax = std::max(t[0], std::max(t[1], t[2]));
        float &cf = conf_[i / 3];
        const float own = p.average ? tmax * invComp : float(std::max(src[i], std::max(src[i + 1], src[i + 2])));
        cf += (std::max(0.f, std::min(1.f, (own - 4.f) / 12.f)) - cf) * alpha; // smoothed camera confidence
        const float wt = std::max(cf, std::max(0.f, std::min(1.f, (tmax - DARK_FLOOR) / (DARK_LEVEL - DARK_FLOOR))));
        float a = alpha * (0.25f + 0.75f * wt);
        if (alpha < fast) { // a real change goes faster than noise (FAST_LO)
            const float d = std::max(std::fabs(t[0] - st[i]), std::max(std::fabs(t[1] - st[i + 1]), std::fabs(t[2] - st[i + 2])));
            a = std::max(a, a + (fast - a) * std::min(1.f, (d - fastLo) * fastK));
        }
        for (int c = 0; c < 3; ++c) {
            const float d = std::max(-maxStep, std::min(maxStep, (t[c] - st[i + c]) * a));
            st[i + c] += d;
        }
        float r = st[i], g = st[i + 1], b = st[i + 2];
        const float mx = std::max(r, std::max(g, b));
        if (mx < DARK_LEVEL || Lf > 0.f) {
            // share of the colour the camera vouches for: its own level, not the one the mixed-in average gives the LED
            // (a black edge under a bright sky kept 0.66 of the sky's teal)
            const float ownMx = p.average ? mx : float(std::max(src[i], std::max(src[i + 1], src[i + 2]))) * gainComp;
            const float wc = std::max(cf, std::min(1.f, std::min(mx, ownMx) / DARK_LEVEL));
            float L[3] = {std::pow(std::max(0.f, r * wc) / 255.f, gm), std::pow(std::max(0.f, g * wc) / 255.f, gm),
                          std::pow(std::max(0.f, b * wc) / 255.f, gm)};
            if (Lf <= 0.f) { // no floor (DARK_FLOOR = 0): no lift either
                put(i, 255.f * std::pow(L[0], invGm), 255.f * std::pow(L[1], invGm), 255.f * std::pow(L[2], invGm));
                continue;
            }
            // the floor and the output wait for the frame's lift (second loop)
            for (int c = 0; c < 3; ++c) lin_[i + size_t(c)] = L[c];
            sumL += 0.2126f * L[0] + 0.7152f * L[1] + 0.0722f * L[2];
            continue;
        }
        put(i, r, g, b);
    }
    if (Lf > 0.f) {
        // Dark scene lift (kLiftTarget, see effects.h): the mean light measured on this frame, before the floor
        const float M = sumL / float(std::max<size_t>(1, n / 3));
        const float want = M > 0.f ? std::max(1.f, std::min(kLiftMax, kLiftTarget * Lf / M)) : kLiftMax;
        lift_ = want < lift_ ? want : lift_ + (want - lift_) * (1.f - std::exp(-dt / kLiftRise));
        const float fl = Lf * (kLiftKeep + (1.f - kLiftKeep) / lift_);
        for (size_t i = 0; i < n; i += 3) {
            const float L[3] = {lin_[i] * lift_, lin_[i + 1] * lift_, lin_[i + 2] * lift_};
            const float add = fl * std::max(0.f, 1.f - std::max(L[0], std::max(L[1], L[2])) * fadeL);
            put(i, 255.f * std::pow(std::min(1.f, L[0] + add), invGm), 255.f * std::pow(std::min(1.f, L[1] + add), invGm),
                255.f * std::pow(std::min(1.f, L[2] + add), invGm));
        }
    }
    for (size_t i = n; i < in.size(); ++i) { // size not a multiple of 3 (should not happen)
        const float target = p.average ? avg[i % 3] : in[i] * (1 - mix) + avg[i % 3] * mix;
        const float d = std::max(-maxStep, std::min(maxStep, (target - st[i]) * alpha));
        st[i] += d;
        dst[i] = uint8_t(std::max(0.f, std::min(255.f, st[i] + 0.5f)));
    }
}

namespace {
const std::array<float, 256> &srgbLin()
{
    static const std::array<float, 256> a = [] {
        std::array<float, 256> l{};
        for (int i = 0; i < 256; ++i) {
            const double c = i / 255.0;
            l[size_t(i)] = float(c <= 0.04045 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4));
        }
        return l;
    }();
    return a;
}
float srgbLinF(float v)
{
    const double c = std::max(0.f, std::min(255.f, v)) / 255.0;
    return float(c <= 0.04045 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4));
}
} // namespace

void toStripEncoding(std::vector<uint8_t> &rgb, float gamma)
{
    const auto &L = srgbLin();
    const float e = 1.f / std::max(0.1f, gamma);
    for (size_t i = 0; i + 2 < rgb.size(); i += 3) {
        uint8_t *p = &rgb[i];
        const uint8_t m = std::max(p[0], std::max(p[1], p[2]));
        if (m == 0) continue;
        const float lm = L[m];
        for (int k = 0; k < 3; ++k)
            if (p[k] != m) p[k] = uint8_t(std::lround(std::min(255.f, float(m) * std::pow(L[p[k]] / lm, e))));
    }
}

void toStripEncoding(float rgb[3], float gamma)
{
    const float m = std::max(rgb[0], std::max(rgb[1], rgb[2]));
    if (!(m > 0.f)) return;
    const float e = 1.f / std::max(0.1f, gamma), lm = srgbLinF(m);
    for (int k = 0; k < 3; ++k) rgb[k] = m * std::pow(srgbLinF(rgb[k]) / lm, e);
}

void spatialSmooth(std::vector<uint8_t> &rgb, const unsigned sides[4], float lightShare, float colourShare)
{
    static const std::array<float, 256> toLin = [] {
        std::array<float, 256> a{};
        for (int i = 0; i < 256; ++i) {
            const double c = i / 255.0;
            a[size_t(i)] = float(c <= 0.04045 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4));
        }
        return a;
    }();
    static constexpr int N = 4096;
    static const std::array<uint8_t, N + 1> toEnc = [] {
        std::array<uint8_t, N + 1> a{};
        for (int i = 0; i <= N; ++i) {
            const double x = double(i) / N;
            a[size_t(i)] = uint8_t(std::lround(255 * (x <= 0.0031308 ? 12.92 * x : 1.055 * std::pow(x, 1 / 2.4) - 0.055)));
        }
        return a;
    }();
    const size_t n = size_t(sides[0]) + sides[1] + sides[2] + sides[3];
    if (n == 0 || rgb.size() != n * 3) return;
    std::vector<float> lin(rgb.size());
    for (size_t i = 0; i < rgb.size(); ++i) lin[i] = toLin[rgb[i]];
    if (n < 3) return;
    // Gaussians around the ring, sigmas in shares of the strip whatever its LED count (the same share of the
    // picture with 100 or 2048 LEDs), at least that of 1/4 1/2 1/4
    static thread_local std::vector<float> w, s1, y;
    auto kernel = [&](float share, int &R) {
        if (share <= 0) { R = 0; w.assign(1, 1.f); return; } // pass off
        const float sigma = std::max(0.7071f, float(n) * share);
        R = std::min(int(n / 2), int(std::ceil(3 * sigma)));
        w.assign(size_t(2 * R + 1), 0.f);
        float ws = 0;
        for (int k = -R; k <= R; ++k) ws += w[size_t(k + R)] = std::exp(-0.5f * float(k * k) / (sigma * sigma));
        for (float &x : w) x /= ws;
    };
    auto at = [n](size_t i, int k, int R) { return (i + n + size_t(k + R) - size_t(R)) % n; }; // R <= n / 2
    // 1) the light: each channel
    int R;
    kernel(lightShare, R);
    s1.assign(n * 3, 0.f);
    for (size_t i = 0; i < n; ++i)
        for (int k = -R; k <= R; ++k) {
            const size_t j = at(i, k, R);
            for (int c = 0; c < 3; ++c) s1[i * 3 + size_t(c)] += w[size_t(k + R)] * lin[j * 3 + size_t(c)];
        }
    // 2) the colour, wider: each LED keeps its light (r + g + b) and takes the colour of its wider neighbourhood
    //    (channels and light summed with the same weights)
    y.assign(n, 0.f);
    for (size_t i = 0; i < n; ++i) y[i] = s1[i * 3] + s1[i * 3 + 1] + s1[i * 3 + 2];
    kernel(colourShare, R);
    for (size_t i = 0; i < n; ++i) {
        float acc[3] = {0, 0, 0}, ay = 0;
        for (int k = -R; k <= R; ++k) {
            const size_t j = at(i, k, R);
            const float wk = w[size_t(k + R)];
            for (int c = 0; c < 3; ++c) acc[c] += wk * s1[j * 3 + size_t(c)];
            ay += wk * y[j];
        }
        for (int c = 0; c < 3; ++c) {
            const float v = ay > 0 ? acc[c] / ay * y[i] : 0.f;
            rgb[i * 3 + size_t(c)] = toEnc[size_t(std::lround(std::max(0.f, std::min(1.f, v)) * N))];
        }
    }
}

} // namespace fx
