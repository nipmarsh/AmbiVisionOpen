// Device microphone (H3 audio codec, default ALSA input), active only in audio mode.
// Requested format: mono, signed 16-bit, 22,050 Hz (closest accepted format otherwise). Read in the event
// loop (core::AudioCapture).
#pragma once
#include "audio_fx.h"
#include "core/audio.h"
#include <functional>
#include <string>
#include <vector>

class AudioInput {
public:
    using Sink = std::function<void(const afx::Frame &)>;
    explicit AudioInput(Sink sink, core::Loop *loop = nullptr);
    AudioInput(const AudioInput &) = delete;
    AudioInput &operator=(const AudioInput &) = delete;
    void setActive(bool on);

private:
    void samples(const int16_t *s, size_t frames);

    Sink sink_;
    core::AudioCapture capture_;
    afx::Analyzer analyzer_;
    afx::Frame frame_;
    std::string pending_;          // bytes of an incomplete PCM frame (always empty here: whole frames)
    std::vector<int16_t> mono_;
    bool warned_ = false;
};
