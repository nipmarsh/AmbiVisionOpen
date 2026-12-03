#include "audio_input.h"
#include "log.h"
#include <utility>

AudioInput::AudioInput(Sink sink, core::Loop *loop) : sink_(std::move(sink)), capture_(loop), analyzer_(22050) {}

void AudioInput::setActive(bool on)
{
    if (on == capture_.active()) return;
    if (!on) {
        capture_.stop();
        pending_.clear();
        logi("microphone: stopped");
        return;
    }
    if (!capture_.start(22050, 1, [this](const int16_t *s, size_t n) { samples(s, n); })) {
        if (!warned_) logw("microphone: no audio input available (audio mode without sound): %s", capture_.lastError().c_str());
        warned_ = true;
        return;
    }
    if (capture_.rate() != 22050 || capture_.channels() != 1)
        logi("microphone: 22,050 Hz mono 16-bit refused, using the closest format");
    analyzer_ = afx::Analyzer(int(capture_.rate()));
    logi("microphone: %s, %u Hz, %u channel(s)", capture_.deviceName().c_str(), capture_.rate(), capture_.channels());
}

void AudioInput::samples(const int16_t *s, size_t frames)
{
    // Only the first channel if the driver forces stereo
    afx::extractMono(pending_, reinterpret_cast<const char *>(s), frames * capture_.channels() * sizeof(int16_t),
                     int(capture_.channels()), mono_);
    if (!mono_.empty() && analyzer_.push(mono_.data(), mono_.size(), frame_)) sink_(frame_);
}
