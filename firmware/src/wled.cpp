#include "wled.h"
#include "ddp.h"
#include "log.h"
#include "mdns.h"
#include <algorithm>
#include <cstdio>
#include <sys/stat.h>

static constexpr int POLL_MS = 10000;

static constexpr int SCAN_LISTEN_MS = 3000, LOST_POLLS = 3, LOST_RETRY_MS = 120000;

Wled::Wled(core::Loop *loop) : loop_(loop), mcast_(loop), uni_(loop), pollTimer_(loop)
{
    mcast_.onRead([this](const char *d, size_t n, const core::Addr &) { readMdns(d, n); });
    uni_.onRead([this](const char *d, size_t n, const core::Addr &) { readMdns(d, n); });
    pollTimer_.setInterval(POLL_MS);
    pollTimer_.setCallback([this]() { poll(); });
}

Wled::~Wled()
{
    pollTimer_.stop();
    ++scanGen_;
    for (core::Loop::TimerId id : scanTimers_) loop_->cancel(id);
    for (const auto &h : scanCalls_) core::http::abort(h);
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
        ml::buildFineLuts(fine_, s.luts, s.zoneGain);
        hold_ = s.hold;
        dither_ = s.dither;
        held_.clear();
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
        failures_ = 0;
        lastLost_ = 0;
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

// Debug (detailed log on, and /tmp/ambi-fine-dump created): the fine values and the tables go to that file,
// 1200 frames at most, to replay the output offline (replayed offline). Removing the file starts a new dump.
void Wled::dumpFine(const uint16_t *fine, size_t n)
{
    static const char *path = "/tmp/ambi-fine-dump";
    if (!ambilog::debug()) return;
    struct stat stt;
    if (::stat(path, &stt) != 0) { dumpFrames_ = 0; return; }
    if (dumpFrames_ >= 1200) return;
    FILE *f = std::fopen(path, dumpFrames_ ? "ab" : "wb");
    if (!f) return;
    if (!dumpFrames_) {
        const uint32_t hdr[6] = {0x46494e45u, uint32_t(layout_.left), uint32_t(layout_.top), uint32_t(layout_.right),
                                 uint32_t(layout_.bottom), uint32_t(layout_.offset)};
        std::fwrite(hdr, sizeof hdr, 1, f);
        std::fwrite(&fine_, sizeof fine_, 1, f);
    }
    const int64_t t = core::nowMs();
    const uint32_t len = uint32_t(n);
    std::fwrite(&t, sizeof t, 1, f);
    std::fwrite(&len, sizeof len, 1, f);
    std::fwrite(fine, sizeof(uint16_t), n, f);
    std::fclose(f);
    ++dumpFrames_;
}

void Wled::submit(const uint8_t *rgb, size_t n, const uint16_t *fine)
{
    if (!enabled_) return;
    std::lock_guard<std::mutex> l(mutex_);
    if (fine) {
        ddp::mapStripFine(layout_, fine_, fine, n, held_, mapped_, hold_, dither_);
        dumpFine(fine, n);
    }
    else {
        ddp::mapStrip(layout_, luts_, rgb, n, mapped_);
        held_.assign(mapped_.begin(), mapped_.end()); // the fine path resumes from what is shown
    }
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
        now.mac = ok ? di.mac : std::string();
        Info before;
        {
            std::lock_guard<std::mutex> l(mutex_);
            before = info_;
            info_ = now;
        }
        failures_ = ok ? 0 : failures_ + 1;
        // silent for LOST_POLLS polls: App looks for it by its MAC (again every LOST_RETRY_MS while silent)
        if (!ok && failures_ >= LOST_POLLS && lostCb_ && (lastLost_ == 0 || core::nowMs() - lastLost_ >= LOST_RETRY_MS)) {
            lastLost_ = core::nowMs();
            lostCb_();
        }
        if (ok) lastLost_ = 0;
        if (ok && !before.online) logi("WLED: %s answers, WLED %s, %d LEDs", addr.c_str(), di.version.c_str(), di.leds);
        if (!ok && before.online) logw("WLED: %s no longer answers (%s)", addr.c_str(), r.error.empty() ? "not WLED" : r.error.c_str());
        if (ok && infoCb_) infoCb_(now);
    });
}

// --- Search ----------------------------------------------------------------------------------------------
// Two sockets: one on 5353 in the mDNS group (multicast answers, shared with avahi through SO_REUSEADDR), one on
// an ephemeral port (RFC 6762 "legacy unicast": the responder answers that port directly).
void Wled::scan()
{
    if (scanState_ == 1) return;
    scanState_ = 1;
    const unsigned gen = ++scanGen_;
    found_.clear();
    candidates_.clear();
    if (mcast_.bind(mdns::PORT, true) && !mcast_.joinMulticast(mdns::GROUP)) logw("WLED: mDNS group not joined");
    uni_.bind(0, false);
    const std::vector<uint8_t> q = mdns::query("_wled._tcp.local");
    auto send = [this, q, gen]() {
        if (gen != scanGen_) return;
        const core::Addr to{mdns::GROUP, mdns::PORT};
        if (mcast_.fd() >= 0) mcast_.sendTo(q.data(), q.size(), to);
        uni_.sendTo(q.data(), q.size(), to);
    };
    send();
    for (core::Loop::TimerId id : scanTimers_) loop_->cancel(id);
    scanTimers_ = {loop_->after(1000, send), loop_->after(SCAN_LISTEN_MS, [this, gen]() { if (gen == scanGen_) finishScan(); })};
    logi("WLED: searching for controllers (mDNS _wled._tcp)");
}

void Wled::readMdns(const char *d, size_t n)
{
    if (scanState_ != 1) return;
    for (const mdns::Service &s : mdns::parse(reinterpret_cast<const uint8_t *>(d), n, "_wled._tcp.local"))
        if (s.ip && std::find(candidates_.begin(), candidates_.end(), s.ip) == candidates_.end()) candidates_.push_back(s.ip);
}

// Listening over: each address answering /json/info like a WLED is kept
void Wled::finishScan()
{
    mcast_.close();
    uni_.close();
    const unsigned gen = scanGen_;
    scanCalls_.clear();
    scanPending_ = int(candidates_.size());
    auto done = [this]() {
        scanState_ = 2; // the handles stay in scanCalls_ (one of them is running this): emptied at the next search
        std::sort(found_.begin(), found_.end(), [](const Found &a, const Found &b) { return a.name < b.name; });
        logi("WLED: %zu controller(s) found", found_.size());
        if (scanDoneCb_) scanDoneCb_(found_);
    };
    if (candidates_.empty()) {
        done();
        return;
    }
    for (uint32_t ip : candidates_) {
        core::http::Request rq;
        const std::string a = core::Addr{ip, 0}.str();
        rq.url = "http://" + a + "/json/info";
        rq.timeoutMs = 3000;
        rq.maxBytes = 64 * 1024;
        scanCalls_.push_back(core::http::send(loop_, rq, [this, a, gen, done](const core::http::Response &r) {
            if (gen != scanGen_) return;
            ddp::Info di;
            if (r.ok() && ddp::parseInfo(r.body, di)) found_.push_back(Found{a, di.name, di.mac, di.leds});
            if (--scanPending_ == 0) done();
        }));
    }
}
