// Audio mode (3): microphone analysis (256-point FFT) and 5 effects. Plain C++ (testable). Acquisition
// lives in audio_input.cpp (default ALSA input).
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace afx {

enum Sub { LEVEL_BINS = 1, MIXED_BINS = 2, LAMP = 3, STROBO = 4, FREQ_BINS = 5 };

struct Frame {
    float bands[16] = {0};   // spectrum in 16 logarithmic bands, 0..1
    float low = 0, mid = 0, high = 0, level = 0; // 0..1
    bool beat = false;
};

constexpr size_t FFT_N = 256;      // size of the analysed blocks
constexpr int BANDS = 16;

// Incremental analysis: 256 samples -> one Frame (automatic level normalisation)
class Analyzer {
public:
    explicit Analyzer(int sampleRate = 22050);
    // Adds samples; returns true when `out` was updated
    bool push(const int16_t *s, size_t n, Frame &out);
private:
    void analyze(Frame &out);
    int rate_;
    size_t fill_ = 0;              // samples already windowed in re_
    std::vector<float> re_, im_;   // current block then FFT buffers (allocated once)
    int k0_[BANDS], k1_[BANDS];    // bins of each band (depend on the sample rate only)
    float peak_ = 1000.f;          // reference level (decays slowly)
    float energyAvg_ = 0;
    int sinceBeat_ = 100;
};

void fft(std::vector<float> &re, std::vector<float> &im); // radix 2, in place

// Interleaved little-endian 16-bit PCM (`channels` channels) -> samples of the first channel.
// Bytes of an incomplete frame (read cut in the middle of a sample or of a stereo frame) stay in `pending`
// for the next read: no byte shift.
void extractMono(std::string &pending, const char *data, size_t len, int channels, std::vector<int16_t> &out);

// Renders effect `sub` on n LEDs (logical order). moodRGB: chosen colour (lamp mode).
class Renderer {
public:
    void render(int sub, const Frame &f, unsigned n, const uint8_t moodRGB[3], std::vector<uint8_t> &rgb);
private:
    float bar_[3] = {0, 0, 0};   // smoothed bars (fast rise, slow decay)
    float flash_ = 0;
};

} // namespace afx
