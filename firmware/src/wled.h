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
        Setup()
        {
            for (auto &side : zoneGain)
                for (int &g : side) g = 100;
        }
    };
    struct Info {
        bool online = false;
        int leds = 0;
        std::string version;
    };

    explicit Wled(core::Loop *loop);
    ~Wled();
    void configure(const Setup &s);  // main thread
    // Logical R,G,B colours (capture thread); ignored when disabled
    void submit(const uint8_t *rgb, size_t n);
    bool enabled() const { return enabled_; }
    Info info() const;
    double fps() const;              // frames sent per second over the last ~30 s period
    // /json/info answered with a LED count (main thread): App adopts it like the MagicLink's
    void onInfo(std::function<void(const Info &)> f) { infoCb_ = std::move(f); }

private:
    void poll();
    core::Loop *loop_;
    mutable std::mutex mutex_;       // everything below except the main-thread part
    std::atomic<bool> enabled_{false};
    core::UdpSocket sock_;
    core::Addr to_;
    ml::StripLayout layout_;
    ml::SideLuts luts_;
    ml::Bytes mapped_;
    std::vector<ml::Bytes> packets_;
    uint8_t seq_ = 0;
    int64_t periodStart_ = 0;
    int sent_ = 0;
    double fps_ = 0;
    int errors_ = 0;
    Info info_;
    // main thread
    std::string addr_;
    core::Timer pollTimer_;
    core::http::Handle call_;
    std::function<void(const Info &)> infoCb_;
};
