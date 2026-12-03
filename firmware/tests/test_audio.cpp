// Audio analysis tests: a 100 Hz tone falls in the lows, 4 kHz in the highs.
#include "../src/audio_fx.h"
#include "check.h"
#include <cmath>

using namespace afx;

static std::vector<int16_t> tone(float hz, int n, float amp = 12000)
{
    std::vector<int16_t> s(static_cast<size_t>(n));
    for (int i = 0; i < n; ++i) s[size_t(i)] = int16_t(amp * std::sin(2 * 3.14159265f * hz * i / 22050.f));
    return s;
}

int main()
{
    Frame f;
    Analyzer a;
    std::vector<int16_t> s = tone(100, 2048);
    CHECK(a.push(s.data(), s.size(), f));
    CHECK(f.low > 0.5f); CHECK(f.high < 0.1f);
    Analyzer b;
    s = tone(4000, 2048);
    b.push(s.data(), s.size(), f);
    CHECK(f.high > 0.3f); CHECK(f.low < 0.1f);

    // Silence: nothing lit in level mode
    Analyzer c;
    std::vector<int16_t> z(2048, 0);
    c.push(z.data(), z.size(), f);
    Renderer r;
    std::vector<uint8_t> rgb;
    const uint8_t mood[3] = {255, 100, 0};
    r.render(LEVEL_BINS, f, 20, mood, rgb);
    int lit = 0;
    for (uint8_t v : rgb) lit += v != 0;
    CHECK_EQ(lit, 0);

    // Strong lows: centred red bar, ends off
    Frame loud;
    loud.low = 0.5f;
    r.render(LEVEL_BINS, loud, 20, mood, rgb);
    CHECK_EQ(rgb[10 * 3], 255); CHECK_EQ(rgb[0], 0); CHECK_EQ(rgb[10 * 3 + 1], 0);

    // Strobe: flash on the beat then gradual fade
    Frame beat;
    beat.beat = true;
    r.render(STROBO, beat, 4, mood, rgb);
    CHECK_EQ(rgb[0], 255);
    r.render(STROBO, Frame(), 4, mood, rgb);
    CHECK(rgb[0] < 200);
    // PCM read cut in the middle of a sample then of a stereo frame: no shift
    {
        std::string pending;
        std::vector<int16_t> out;
        const unsigned char st[] = {0x34, 0x12, 0xff, 0x7f, 0xfe, 0xff, 0x00, 0x00, 0x01, 0x00};
        extractMono(pending, reinterpret_cast<const char *>(st), 3, 2, out);  // 1.5 samples
        CHECK_EQ(out.size(), size_t(0)); CHECK_EQ(pending.size(), size_t(3));
        extractMono(pending, reinterpret_cast<const char *>(st) + 3, 6, 2, out);
        CHECK_EQ(out.size(), size_t(2)); CHECK_EQ(out[0], 0x1234); CHECK_EQ(out[1], -2);
        CHECK_EQ(pending.size(), size_t(1));
        extractMono(pending, reinterpret_cast<const char *>(st) + 9, 1, 1, out); // mono: 1 sample
        CHECK_EQ(out.size(), size_t(1));
    }

    // FFT with precomputed tables = direct FFT (size 256); a pure sine falls in its bin
    {
        std::vector<float> re(256), im(256, 0.f), re2(128), im2(128, 0.f);
        for (int i = 0; i < 256; ++i) re[size_t(i)] = std::cos(2 * 3.14159265f * 10 * i / 256.f);
        for (int i = 0; i < 128; ++i) re2[size_t(i)] = std::cos(2 * 3.14159265f * 10 * i / 128.f);
        fft(re, im);
        fft(re2, im2);
        CHECK(std::fabs(re[10] - 128.f) < 0.5f); CHECK(std::fabs(re[11]) < 0.5f);
        CHECK(std::fabs(re2[10] - 64.f) < 0.5f);
    }

    // Highs close to the Nyquist frequency: the last band is no longer always black
    {
        Analyzer h;
        Frame fh;
        std::vector<int16_t> t = tone(10930, 2048);
        h.push(t.data(), t.size(), fh);
        CHECK(fh.bands[15] > 0.3f);
    }
    return report("audio");
}
