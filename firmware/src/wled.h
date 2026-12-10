// WLED output: the colours go over UDP (DDP, port 4048, ddp.h) to an ESP32 running WLED, instead of the
// MagicLink. No pacing and no thread: a frame is one to five datagrams (480 LEDs each), sent straight from the
// capture thread (non-blocking socket: a full send buffer drops the frame, the next one replaces it).
// Colours: the MagicLink's side tables (gammas, side brightness, overall, SCALE, ZONE_GAINS) in 8 bits and its
// strip start; no hardware smoothing, output curve or colour order (WLED applies its own order, e.g. GRB).
// Presence: GET /json/info every 10 s on the main loop gives the LED count, the version and "online".
#pragma once
#include "core/http.h"
#include "core/loop.h"
#include "core/net.h"
#include "ddp.h"
#include "magiclink_proto.h"
#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

class Wled {
public:
    struct Setup {
        bool enabled = false;
        std::string addr;            // IPv4
        ml::StripLayout layout;      // per side, offset (halving and rgbw ignored)
        ml::LutParams luts;
        int zoneGain[4][3];
        float hold = ddp::HOLD; // anti-flicker threshold of the fine output, in levels
        bool dither = true;     // ordered dither of the fine output
        Setup()
        {
            for (auto &side : zoneGain)
                for (int &g : side) g = 100;
        }
    };
    struct Info {
        bool online = false;
        int leds = 0;
        std::string version, mac;
    };
    struct Found {
        std::string ip, name, mac;
        int leds = 0;
    };

    explicit Wled(core::Loop *loop);
    ~Wled();
    void configure(const Setup &s);  // main thread
    // Logical R,G,B colours (capture thread); ignored when disabled
    // fine: the same colours × 256 before rounding (nullptr: only the 8-bit values)
    void submit(const uint8_t *rgb, size_t n, const uint16_t *fine = nullptr);
    bool enabled() const { return enabled_; }
    Info info() const;
    double fps() const;              // frames sent per second over the last ~30 s period
    // /json/info answered with a LED count (main thread): App adopts it like the MagicLink's
    void onInfo(std::function<void(const Info &)> f) { infoCb_ = std::move(f); }

    // Search (main thread): mDNS query for "_wled._tcp" (sent twice, answers for 3 s), then GET /json/info of
    // each address found; only real WLED answers are kept. state: 0 never run, 1 running, 2 done.
    void scan();
    int scanState() const { return scanState_; }
    const std::vector<Found> &found() const { return found_; }
    void onScanDone(std::function<void(const std::vector<Found> &)> f) { scanDoneCb_ = std::move(f); }
    // The controller stopped answering (3 polls in a row, then every 2 min while it stays silent): App
    // searches for it by its MAC (DHCP may have given it another address)
    void onLost(std::function<void()> f) { lostCb_ = std::move(f); }

private:
    void poll();
    core::Loop *loop_;
    mutable std::mutex mutex_;       // everything below except the main-thread part
    std::atomic<bool> enabled_{false};
    core::UdpSocket sock_;
    core::Addr to_;
    ml::StripLayout layout_;
    ml::SideLuts luts_;
    ml::FineLuts fine_;
    float hold_ = ddp::HOLD;
    bool dither_ = true;
    std::vector<uint8_t> held_; // last values sent by the fine path
    int dumpFrames_ = 0;
    void dumpFine(const uint16_t *fine, size_t n);
    ml::Bytes mapped_;
    std::vector<ml::Bytes> packets_;
    uint8_t seq_ = 0;
    int64_t periodStart_ = 0;
    int sent_ = 0;
    double fps_ = 0;
    int errors_ = 0;
    Info info_;
    // main thread
    void readMdns(const char *d, size_t n);
    void finishScan();
    core::UdpSocket mcast_, uni_;
    int scanState_ = 0;
    std::vector<uint32_t> candidates_;
    std::vector<Found> found_;
    std::vector<core::http::Handle> scanCalls_;
    std::vector<core::Loop::TimerId> scanTimers_;
    int scanPending_ = 0;
    unsigned scanGen_ = 0;
    std::function<void(const std::vector<Found> &)> scanDoneCb_;
    std::function<void()> lostCb_;
    int failures_ = 0;
    int64_t lastLost_ = 0;
    std::string addr_;
    core::Timer pollTimer_;
    core::http::Handle call_;
    std::function<void(const Info &)> infoCb_;
};
