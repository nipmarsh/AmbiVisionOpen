// ALSA audio capture: S16_LE, 22,050 Hz mono requested, closest accepted format otherwise (rate and channel
// count; the sample format stays S16: any conversion is done by the ALSA "plug" plugin). Non-blocking reads
// in the event loop (ALSA poll descriptors).
// Device: $AMBI_AUDIO_DEV, otherwise "default", then "plughw:0,0", "hw:0,0".
#pragma once
#include "loop.h"
#include <cstdint>
#include <functional>
#include <poll.h>
#include <string>
#include <vector>

namespace core {

class AudioCapture {
public:
    // Interleaved samples (channels = channels()); `frames` frames
    using Sink = std::function<void(const int16_t *samples, size_t frames)>;
    explicit AudioCapture(Loop *loop = nullptr);
    ~AudioCapture();
    AudioCapture(const AudioCapture &) = delete;
    AudioCapture &operator=(const AudioCapture &) = delete;

    // Opens and starts; false if no device (message in lastError())
    bool start(unsigned rate, unsigned channels, Sink sink, const std::string &device = {});
    void stop();
    bool active() const { return pcm_ != nullptr; }
    unsigned rate() const { return rate_; }
    unsigned channels() const { return channels_; }
    const std::string &deviceName() const { return device_; }
    const std::string &lastError() const { return error_; }

private:
    Loop *loop_;
    void *pcm_ = nullptr; // snd_pcm_t
    std::vector<int> fds_;
    std::vector<pollfd> pfds_;   // ALSA poll descriptors (revents)
    std::vector<int16_t> buf_;
    unsigned rate_ = 0, channels_ = 0;
    std::string device_, error_;
    Sink sink_;
    bool open(const std::string &dev, unsigned rate, unsigned channels);
    void ready();
    void readMore();
};

} // namespace core
