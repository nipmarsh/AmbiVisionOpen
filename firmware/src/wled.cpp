#include "wled.h"
#include "ddp.h"
#include "log.h"

static constexpr int POLL_MS = 10000;

Wled::Wled(core::Loop *loop) : loop_(loop), pollTimer_(loop)
{
    pollTimer_.setInterval(POLL_MS);
    pollTimer_.setCallback([this]() { poll(); });
}

Wled::~Wled()
{
    pollTimer_.stop();
    if (call_) core::http::abort(call_);
}

void Wled::configure(const Setup &s)
{
    const bool on = s.enabled && !s.addr.empty();
    uint32_t ip = 0;
    {
        std::lock_guard<std::mutex> l(mutex_);
        layout_ = s.layout;
        layout_.halving = 1;
        ml::buildLuts(luts_, s.luts, true, 9, false); // 8-bit tables, like a MagicLink fw >= 5 in 24 bits
        ml::applyZoneGains(luts_, s.zoneGain, 255);
        if (on && core::Addr::parse(s.addr, ip)) {
            to_ = core::Addr{ip, ddp::PORT};
            if (sock_.fd() < 0 && !sock_.open()) logw("WLED: no UDP socket");
        }
    }
    const bool was = enabled_;
    enabled_ = on && ip != 0;
    if (enabled_ && (!was || s.addr != addr_)) {
        logi("WLED: output to %s (DDP, UDP %u)", s.addr.c_str(), unsigned(ddp::PORT));
        addr_ = s.addr;
        {
            std::lock_guard<std::mutex> l(mutex_);
            info_ = Info();
        }
        if (call_) core::http::abort(call_);
        call_.reset();
        poll();
        pollTimer_.start();
    } else if (!enabled_ && was) {
        logi("WLED: output stopped (MagicLink in use)");
        pollTimer_.stop();
        if (call_) core::http::abort(call_);
        call_.reset();
        std::lock_guard<std::mutex> l(mutex_);
        info_ = Info();
        fps_ = 0;
    }
}

void Wled::submit(const uint8_t *rgb, size_t n)
{
    if (!enabled_) return;
    std::lock_guard<std::mutex> l(mutex_);
    ddp::mapStrip(layout_, luts_, rgb, n, mapped_);
    if (mapped_.empty()) return;
    ddp::packets(mapped_.data(), mapped_.size(), seq_, packets_);
    bool ok = true;
    for (const ml::Bytes &p : packets_) ok = sock_.sendTo(p.data(), p.size(), to_) && ok;
    const int64_t now = core::nowMs();
    if (!periodStart_) periodStart_ = now;
    if (ok) ++sent_;
    else if (errors_++ == 0) logw("WLED: send to %s failed (frame dropped)", to_.str().c_str());
    if (now - periodStart_ >= 30000) {
        fps_ = sent_ * 1000.0 / double(now - periodStart_);
        if (errors_) logw("WLED: %d frame(s) not sent in the last %lld s", errors_, (long long)((now - periodStart_) / 1000));
        logi("WLED: %.1f frames/s, %u LEDs", fps_, layout_.total());
        periodStart_ = now;
        sent_ = errors_ = 0;
    }
}

Wled::Info Wled::info() const
{
    std::lock_guard<std::mutex> l(mutex_);
    return info_;
}

double Wled::fps() const
{
    std::lock_guard<std::mutex> l(mutex_);
    return enabled_ ? fps_ : 0;
}

// GET /json/info: presence, LED count, version (one request at a time)
void Wled::poll()
{
    if (!enabled_ || call_) return;
    core::http::Request rq;
    rq.url = "http://" + addr_ + "/json/info";
    rq.timeoutMs = 4000;
    rq.maxBytes = 64 * 1024;
    call_ = core::http::send(loop_, rq, [this, addr = addr_](const core::http::Response &r) {
        call_.reset();
        if (addr != addr_ || !enabled_) return;
        ddp::Info di;
        const bool ok = r.ok() && ddp::parseInfo(r.body, di);
        Info now;
        now.online = ok;
        now.leds = ok ? di.leds : 0;
        now.version = ok ? di.version : std::string();
        Info before;
        {
            std::lock_guard<std::mutex> l(mutex_);
            before = info_;
            info_ = now;
        }
        if (ok && !before.online) logi("WLED: %s answers, WLED %s, %d LEDs", addr.c_str(), di.version.c_str(), di.leds);
        if (!ok && before.online) logw("WLED: %s no longer answers (%s)", addr.c_str(), r.error.empty() ? "not WLED" : r.error.c_str());
        if (ok && infoCb_) infoCb_(now);
    });
}
