#include "audio_fx.h"
#include <algorithm>
#include <cmath>

namespace afx {

constexpr float PI = 3.14159265358979f;

// Twiddle factors precomputed for n = 256 (size used): avoids ~1000 sin/cos per block
constexpr size_t N = FFT_N;
struct Tables {
    float wr[N / 2], wi[N / 2], hann[N];
    Tables()
    {
        for (size_t k = 0; k < N / 2; ++k) {
            wr[k] = std::cos(-2 * PI * float(k) / float(N));
            wi[k] = std::sin(-2 * PI * float(k) / float(N));
        }
        for (size_t k = 0; k < N; ++k) hann[k] = 0.5f - 0.5f * std::cos(2 * PI * float(k) / float(N - 1));
    }
};
static const Tables &tables()
{
    static const Tables t;
    return t;
}

void extractMono(std::string &pending, const char *data, size_t len, int channels, std::vector<int16_t> &out)
{
    out.clear();
    const size_t frame = 2 * size_t(channels < 1 ? 1 : channels);
    pending.append(data, len);
    const size_t frames = pending.size() / frame;
    out.reserve(frames);
    for (size_t i = 0; i < frames; ++i) {
        const unsigned char *p = reinterpret_cast<const unsigned char *>(pending.data()) + i * frame;
        out.push_back(int16_t(uint16_t(p[0] | (p[1] << 8))));
    }
    pending.erase(0, frames * frame);
}

void fft(std::vector<float> &re, std::vector<float> &im)
{
    const size_t n = re.size();
    const bool fast = n == N; // precomputed tables
    for (size_t i = 1, j = 0; i < n; ++i) {
        size_t bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) { std::swap(re[i], re[j]); std::swap(im[i], im[j]); }
    }
    for (size_t len = 2; len <= n; len <<= 1) {
        const float a = -2 * PI / float(len);
        for (size_t i = 0; i < n; i += len)
            for (size_t k = 0; k < len / 2; ++k) {
                float wr, wi;
                if (fast) {
                    const size_t idx = k * (N / len);
                    wr = tables().wr[idx];
                    wi = tables().wi[idx];
                } else {
                    wr = std::cos(a * k);
                    wi = std::sin(a * k);
                }
                const size_t p = i + k, q = p + len / 2;
                const float tr = re[q] * wr - im[q] * wi, ti = re[q] * wi + im[q] * wr;
                re[q] = re[p] - tr; im[q] = im[p] - ti;
                re[p] += tr; im[p] += ti;
            }
    }
}

Analyzer::Analyzer(int sampleRate) : rate_(sampleRate), re_(N), im_(N)
{
    // 16 logarithmic bands from ~86 Hz to half the sample rate (computed once: 32 pow per block otherwise)
    const float binHz = float(rate_) / 256.f;
    for (int b = 0; b < BANDS; ++b) {
        const float f0 = 60.f * std::pow(2.f, b * 0.53f), f1 = 60.f * std::pow(2.f, (b + 1) * 0.53f);
        // Bands beyond the Nyquist frequency (e.g. band 15 at 22,050 Hz): last bin, not a band that is
        // always black
        k0_[b] = std::min(127, std::max(1, int(f0 / binHz)));
        k1_[b] = std::min(127, std::max(k0_[b], int(f1 / binHz)));
    }
}

bool Analyzer::push(const int16_t *s, size_t n, Frame &out)
{
    bool updated = false;
    const float *hann = tables().hann;
    while (n > 0) {
        // Hann window applied on arrival, directly in the FFT buffer
        const size_t take = std::min(n, N - fill_);
        for (size_t i = 0; i < take; ++i) re_[fill_ + i] = float(s[i]) * hann[fill_ + i];
        fill_ += take;
        s += take;
        n -= take;
        if (fill_ < N) break;
        fill_ = 0;
        analyze(out);
        updated = true;
    }
    return updated;
}

void Analyzer::analyze(Frame &out)
{
    std::vector<float> &re = re_, &im = im_; // re_: block already windowed
    std::fill(im.begin(), im.end(), 0.f);
    fft(re, im);
    float mag[128] = {0};
    float maxMag = 0, energy = 0;
    for (int k = 1; k < 128; ++k) {
        mag[k] = std::sqrt(re[k] * re[k] + im[k] * im[k]);
        maxMag = std::max(maxMag, mag[k]);
        energy += mag[k] * mag[k];
    }
    // Automatic gain: the reference follows the maximum, then decays slowly
    peak_ = std::max(maxMag, peak_ * 0.995f);
    peak_ = std::max(peak_, 2000.f);
    for (int b = 0; b < BANDS; ++b) {
        float m = 0;
        for (int k = k0_[b]; k <= k1_[b]; ++k) m = std::max(m, mag[k]);
        out.bands[b] = std::min(1.f, m / peak_);
    }
    auto avg = [&](int a, int z) { float m = 0; for (int b = a; b <= z; ++b) m = std::max(m, out.bands[b]); return m; };
    out.low = avg(0, 4);    // ~60–300 Hz
    out.mid = avg(5, 10);   // ~300 Hz–2 kHz
    out.high = avg(11, 15); // above
    out.level = std::min(1.f, (out.low + out.mid + out.high) / 1.5f);
    // Beat: energy clearly above the recent average, at most ~6 per second
    energyAvg_ = energyAvg_ * 0.95f + energy * 0.05f;
    ++sinceBeat_;
    out.beat = energy > energyAvg_ * 1.8f && sinceBeat_ > 14 && out.level > 0.15f;
    if (out.beat) sinceBeat_ = 0;
}

static void hsv(float h, float v, uint8_t &r, uint8_t &g, uint8_t &b)
{
    h = h - std::floor(h);
    const float x = h * 6;
    const int i = int(x);
    const float f = x - i;
    float rr, gg, bb;
    switch (i % 6) {
    case 0: rr = 1; gg = f; bb = 0; break;
    case 1: rr = 1 - f; gg = 1; bb = 0; break;
    case 2: rr = 0; gg = 1; bb = f; break;
    case 3: rr = 0; gg = 1 - f; bb = 1; break;
    case 4: rr = f; gg = 0; bb = 1; break;
    default: rr = 1; gg = 0; bb = 1 - f; break;
    }
    r = uint8_t(rr * v * 255); g = uint8_t(gg * v * 255); b = uint8_t(bb * v * 255);
}

void Renderer::render(int sub, const Frame &f, unsigned n, const uint8_t mood[3], std::vector<uint8_t> &rgb)
{
    rgb.assign(size_t(n) * 3, 0);
    if (!n) return;
    // Bars: immediate rise, gradual decay
    const float in[3] = {f.low, f.mid, f.high};
    for (int i = 0; i < 3; ++i) bar_[i] = in[i] > bar_[i] ? in[i] : std::max(0.f, bar_[i] - 0.04f);
    const float half = n / 2.f;
    switch (sub) {
    case MIXED_BINS: // global colour: lows -> red, mids -> green, highs -> blue
        for (unsigned i = 0; i < n; ++i) {
            rgb[i * 3] = uint8_t(255 * bar_[0]);
            rgb[i * 3 + 1] = uint8_t(255 * bar_[1]);
            rgb[i * 3 + 2] = uint8_t(255 * bar_[2]);
        }
        break;
    case LAMP: // chosen colour, brightness = sound level
        for (unsigned i = 0; i < n; ++i)
            for (int c = 0; c < 3; ++c) rgb[i * 3 + c] = uint8_t(mood[c] * std::max(0.08f, std::max(bar_[0], std::max(bar_[1], bar_[2]))));
        break;
    case STROBO: // white flash on every beat
        flash_ = f.beat ? 1.f : flash_ * 0.6f;
        for (unsigned i = 0; i < n * 3; ++i) rgb[i] = uint8_t(255 * flash_);
        break;
    case FREQ_BINS: // spectrum along the strip, symmetric from the middle
        for (unsigned i = 0; i < n; ++i) {
            const float d = std::fabs(i + 0.5f - half) / half; // 0 in the middle, 1 at the ends
            const int b = std::min(15, int(d * 16));
            hsv(b / 16.f * 0.8f, f.bands[b], rgb[i * 3], rgb[i * 3 + 1], rgb[i * 3 + 2]);
        }
        break;
    default: // LEVEL_BINS: three additive bars starting from the middle of the strip
        for (unsigned i = 0; i < n; ++i) {
            const float d = std::fabs(i + 0.5f - half) / half;
            if (d < bar_[0]) rgb[i * 3] = 255;
            if (d < bar_[1]) rgb[i * 3 + 1] = 255;
            if (d < bar_[2]) rgb[i * 3 + 2] = 255;
        }
        break;
    }
}

} // namespace afx
