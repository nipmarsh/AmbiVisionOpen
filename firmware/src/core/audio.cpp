#include "audio.h"
#include <alsa/asoundlib.h>
#include <cstdlib>
#include <poll.h>
#include <sys/epoll.h>

namespace core {

// Fallback ALSA configuration built into the binary: alsa-lib is linked statically and normally reads the
// system /usr/share/alsa/alsa.conf. If that file is missing (minimal system without libasound2-data) or does
// not define the device, "default", "hw:C,D", "plughw:C,D" and "null" stay usable thanks to these
// definitions (same parameters as alsa.conf).
static const char FALLBACK_CONF[] = R"(
pcm.hw {
    @args [ CARD DEV SUBDEV ]
    @args.CARD { type string default "0" }
    @args.DEV { type integer default 0 }
    @args.SUBDEV { type integer default -1 }
    type hw
    card $CARD
    device $DEV
    subdevice $SUBDEV
}
pcm.plughw {
    @args [ CARD DEV SUBDEV ]
    @args.CARD { type string default "0" }
    @args.DEV { type integer default 0 }
    @args.SUBDEV { type integer default -1 }
    type plug
    slave.pcm { type hw card $CARD device $DEV subdevice $SUBDEV }
}
pcm.default { type plug slave.pcm { type hw card 0 device 0 } }
pcm.null { type null }
)";

// ALSA messages (stderr by default): in the debug log only
static void alsaQuiet(const char *, int, const char *, int, const char *, ...) {}

static int openWithFallback(snd_pcm_t **pcm, const std::string &dev, bool &usedFallback)
{
    usedFallback = false;
    int e = snd_pcm_open(pcm, dev.c_str(), SND_PCM_STREAM_CAPTURE, SND_PCM_NONBLOCK);
    if (e >= 0) return e;
    snd_config_t *cfg = nullptr;
    snd_input_t *in = nullptr;
    if (snd_config_top(&cfg) < 0) return e;
    if (snd_input_buffer_open(&in, FALLBACK_CONF, sizeof FALLBACK_CONF - 1) >= 0) {
        if (snd_config_load(cfg, in) >= 0) {
            const int e2 = snd_pcm_open_lconf(pcm, dev.c_str(), SND_PCM_STREAM_CAPTURE, SND_PCM_NONBLOCK, cfg);
            if (e2 >= 0) {
                usedFallback = true;
                e = e2;
            }
        }
        snd_input_close(in);
    }
    snd_config_delete(cfg);
    return e;
}

AudioCapture::AudioCapture(Loop *loop) : loop_(loop ? loop : Loop::current())
{
    snd_lib_error_set_handler(alsaQuiet);
}
AudioCapture::~AudioCapture() { stop(); }

bool AudioCapture::open(const std::string &dev, unsigned rate, unsigned channels)
{
    snd_pcm_t *pcm = nullptr;
    bool fallback = false;
    int e = openWithFallback(&pcm, dev, fallback);
    if (e < 0) {
        error_ = dev + " : " + snd_strerror(e);
        return false;
    }
    snd_pcm_hw_params_t *hw;
    snd_pcm_hw_params_alloca(&hw);
    unsigned r = rate, c = channels;
    snd_pcm_uframes_t period = 512, bufsize = 4096; // ≈ 23 ms / 186 ms at 22,050 Hz
    int dir = 0;
    if ((e = snd_pcm_hw_params_any(pcm, hw)) < 0 ||
        (e = snd_pcm_hw_params_set_access(pcm, hw, SND_PCM_ACCESS_RW_INTERLEAVED)) < 0 ||
        (e = snd_pcm_hw_params_set_format(pcm, hw, SND_PCM_FORMAT_S16_LE)) < 0 ||
        (e = snd_pcm_hw_params_set_channels_near(pcm, hw, &c)) < 0 ||
        (e = snd_pcm_hw_params_set_rate_near(pcm, hw, &r, &dir)) < 0 ||
        (e = snd_pcm_hw_params_set_period_size_near(pcm, hw, &period, &dir)) < 0 ||
        (e = snd_pcm_hw_params_set_buffer_size_near(pcm, hw, &bufsize)) < 0 ||
        (e = snd_pcm_hw_params(pcm, hw)) < 0) {
        error_ = dev + ": format refused (" + snd_strerror(e) + ")";
        snd_pcm_close(pcm);
        return false;
    }
    if ((e = snd_pcm_prepare(pcm)) < 0 || (e = snd_pcm_start(pcm)) < 0) {
        error_ = dev + ": cannot start (" + snd_strerror(e) + ")";
        snd_pcm_close(pcm);
        return false;
    }
    pcm_ = pcm;
    rate_ = r;
    channels_ = c;
    device_ = fallback ? dev + " (built-in ALSA configuration)" : dev;
    buf_.assign(size_t(period) * c * 2, 0);
    return true;
}

bool AudioCapture::start(unsigned rate, unsigned channels, Sink sink, const std::string &device)
{
    stop();
    error_.clear();
    std::vector<std::string> devs;
    if (!device.empty()) devs.push_back(device);
    else {
        if (const char *e = std::getenv("AMBI_AUDIO_DEV")) devs.push_back(e);
        devs.insert(devs.end(), {"default", "plughw:0,0", "hw:0,0"});
    }
    std::string errs;
    for (const std::string &d : devs) {
        if (open(d, rate, channels)) break;
        errs += (errs.empty() ? "" : " ; ") + error_;
    }
    if (!pcm_) {
        error_ = errs;
        return false;
    }
    error_.clear();
    sink_ = std::move(sink);
    auto *pcm = static_cast<snd_pcm_t *>(pcm_);
    const int n = snd_pcm_poll_descriptors_count(pcm);
    pfds_.assign(size_t(n > 0 ? n : 0), pollfd{});
    snd_pcm_poll_descriptors(pcm, pfds_.data(), unsigned(pfds_.size()));
    for (const pollfd &p : pfds_) {
        uint32_t ev = 0;
        if (p.events & POLLIN) ev |= EPOLLIN;
        if (p.events & POLLOUT) ev |= EPOLLOUT;
        loop_->watch(p.fd, ev | EPOLLERR, [this](uint32_t) { ready(); });
        fds_.push_back(p.fd);
    }
    return true;
}

// An ALSA descriptor is ready. That does not necessarily mean "data to read": with dsnoop (or any timer
// plugin) it is a timer or shared-memory descriptor that only snd_pcm_poll_descriptors_revents can interpret
// — and acknowledge. Without that call the descriptor would stay ready (level-triggered epoll) and the loop
// would spin at 100 % CPU.
void AudioCapture::ready()
{
    auto *pcm = static_cast<snd_pcm_t *>(pcm_);
    if (!pcm || pfds_.empty()) return;
    // Current state of every PCM descriptor (without waiting), then translated by ALSA
    for (pollfd &p : pfds_) p.revents = 0;
    if (::poll(pfds_.data(), nfds_t(pfds_.size()), 0) < 0) return;
    unsigned short revents = 0;
    if (snd_pcm_poll_descriptors_revents(pcm, pfds_.data(), unsigned(pfds_.size()), &revents) < 0) return;
    if (revents & (POLLIN | POLLERR)) readMore(); // POLLERR: overrun, handled by readMore (recover)
}

void AudioCapture::readMore()
{
    auto *pcm = static_cast<snd_pcm_t *>(pcm_);
    if (!pcm) return;
    const snd_pcm_uframes_t cap = buf_.size() / channels_;
    for (int i = 0; i < 16; ++i) {
        const snd_pcm_sframes_t n = snd_pcm_readi(pcm, buf_.data(), cap);
        if (n == -EAGAIN) return;
        if (n < 0) {
            // Overrun (-EPIPE) or suspend: restart the stream without reporting anything more
            if (snd_pcm_recover(pcm, int(n), 1) < 0 || snd_pcm_start(pcm) < 0) {
                error_ = std::string("read: ") + snd_strerror(int(n));
                stop();
            }
            return;
        }
        if (n > 0 && sink_) sink_(buf_.data(), size_t(n));
        if (!pcm_) return; // stopped by the callback
        if (snd_pcm_uframes_t(n) < cap) return;
    }
}

void AudioCapture::stop()
{
    for (int fd : fds_) loop_->unwatch(fd);
    fds_.clear();
    pfds_.clear();
    if (pcm_) {
        snd_pcm_close(static_cast<snd_pcm_t *>(pcm_));
        pcm_ = nullptr;
    }
}

} // namespace core
