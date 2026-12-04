// MagicLink transport: RFCOMM serial port (/dev/rfcomm0, bound to the Bluetooth address of the controller)
// at 921600 baud, 8N1, or MagicLink Wi-Fi (UDP 45450). Dedicated thread: paced writes (fixed pause per packet, see ml::PacingPlan),
// reading of the "04 CA" status frames
// including during the pauses.
//
// Latency: the frame sent is the most recent one available WHEN the slot opens ("last frame wins");
// it is encoded right before writing. A frame identical to the last one sent is only resent if its picture
// was submitted at least HOLD_MS (900 ms) after that of the last one sent (Engine keep-alive: 1 frame/s),
// which keeps the link free.
//
// Double smoothing: the hardware smoothing of the controller (frame 0x11, Setup::smoothing, chosen by App)
// ADDS to the software smoothing of Engine (fx::Smoother). The controller interpolates from the displayed
// colour to the new one in `smoothing` steps of its internal period (unknown, not measured): the perceived
// latency of a sharp change is therefore about
//   Smoother time constant + picture age (SYNC_STATS) + smoothing × STM32 period,
// and each frame arriving before the end of the interpolation restarts it from the current colour.
// Nothing is compensated here: the value sent stays App's.
// Statistics logged every 30 s (frames/s, duration, age, replaced pictures).
#pragma once
#include "core/thread.h"
#include "magiclink_proto.h"
#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <netinet/in.h>
#include <string>
#include <vector>

class MagicLink : public core::Thread {
public:
    struct Setup {
        ml::StripLayout layout;      // number of LEDs per side, offset, type
        ml::LutParams luts;          // brightness, gammas, ceilings
        int zoneGain[4][3];          // extension: gain per side and channel (%)
        uint8_t colorCurve = 0;      // output curve (0, 2, 4, 8)
        bool want24bit = true;       // ask for 3 bytes per LED when the controller allows it
        // Hardware smoothing (byte of frame 0x11, < 0x32; >= 0x32: frame 0x10 without smoothing).
        // The controller interpolates from the displayed colour to the new one in `smoothing` steps:
        // smoothing therefore adds up to smoothing × (internal STM32 period, unknown) of perceived
        // latency, on top of the interval between frames; 0 = immediate change.
        uint8_t smoothing = 0;
        std::string device = "/dev/rfcomm0";
        std::string btAddr;          // magicLinkAddr; empty = port already set up (e.g. /dev/ttyS0)
        bool wifi = false;           // MagicLink Wi-Fi (UDP 45450) instead of Bluetooth
        // Port kept closed: search for the controller (btf::Finder) between two tries, scan in progress
        bool hold = false;
        Setup()
        {
            for (auto &side : zoneGain)
                for (int &g : side) g = 100;
        }
    };
    static constexpr int ML_UDP_PORT = 45450;
    // Keep-alive: minimum delay between the submissions of two identical pictures sent
    static constexpr int HOLD_MS = 900;

    // Measurements of the last period (~30 s); reset when the link is lost
    // (fps 0 until the first complete period after reconnection)
    struct Stats {
        double fps = 0;        // LED frames sent per second
        int frameMs = 0;       // mean write duration of a frame (first -> last packet)
        int ageMs = 0;         // mean picture age at the end of the write (since submit)
        int replaced = 0;      // pictures replaced by a more recent one before being sent
        int unchanged = 0;     // identical frames not resent
        int stalls = 0;        // blocked writes (buffer full for too long)
        int packetPause = 0;   // current original pause (autoDelayAnalyze)
    };

    MagicLink();
    ~MagicLink() override;
    void configure(const Setup &s);
    // Logical R,G,B colours; only the last one counts. Copied under a lock into a reused buffer
    // (no allocation once the size is reached); safe from any thread.
    void submit(const uint8_t *rgb, size_t n);
    void shutdown();
    void reconnect();                     // RESTART_MAGIC_LINK_POSITION

    bool connected() const { return connected_; }
    int firmware() const { return firmware_; }
    int linkQuality() const { return linkQuality_; }
    Stats stats() const;

    // Link state change (called in the MagicLink thread; set before start()). btAddr: Bluetooth address of
    // the open link ("" over Wi-Fi or a serial port), the one that sent the status frame
    using StatusFn = std::function<void(bool connected, int firmware, int hwLeds, const std::string &btAddr)>;
    void onStatusChanged(StatusFn f) { statusChanged_ = std::move(f); }

protected:
    void run() override;

private:
    // Everything below (unless stated) is only used by the MagicLink thread.
    bool openPort();
    void closePort(int retryMs = 2000);
    void pollIo(int timeoutMs);
    void readTty(short revents);
    void readUdp();
    void searchUdp();
    void handleStatus(const ml::Status &st);
    void wake();
    void sleepIo(int ms);
    bool writeAll(const uint8_t *p, size_t n);
    bool outQueued() const;
    bool drainOut(int maxMs);
    // Sent: fully written; Deferred: output queue not empty, nothing written;
    // Failed: abandoned midway (buffer full for 1 s) or link lost / stop
    enum class Result { Sent, Deferred, Failed };
    Result transmit(const ml::Bytes &f, unsigned leds);
    void prepareLuts();
    bool configDue(int64_t now);
    void sendConfig(int64_t now);
    void sendLatest(int64_t now);
    void maybeLogStats(int64_t now);
    ml::Config desiredConfig() const;

    // Shared (protected by mutex_)
    mutable std::mutex mutex_;
    Setup setup_;
    bool setupChanged_ = true;
    std::vector<uint8_t> pending_;    // last submitted picture (swapped with sending_ by the thread)
    int64_t pendingAtMs_ = 0;
    bool hasPending_ = false;
    int replaced_ = 0;
    Stats lastStats_;
    int64_t lastStatsAtMs_ = 0;  // time of lastStats_ (0: reset)
    bool reopen_ = false;       // reconnect() requested (consumed by run() with setup_)
    std::atomic<bool> quit_{false};
    std::atomic<bool> wakePending_{false};
    int wakeFd_[2] = {-1, -1};
    std::atomic<bool> connected_{false};
    std::atomic<int> firmware_{0};
    std::atomic<int> linkQuality_{0};

    // Fil MagicLink
    Setup cur_;
    // Parameters of the open link (compared with setup_ to decide on a reopen)
    struct LinkKey {
        bool wifi = false, hold = false;
        std::string btAddr, device;
        LinkKey() = default;
        explicit LinkKey(const Setup &s) : wifi(s.wifi), hold(s.hold), btAddr(s.btAddr), device(s.device) {}
        bool operator==(const LinkKey &o) const
        {
            return wifi == o.wifi && hold == o.hold && btAddr == o.btAddr && device == o.device;
        }
    } openLink_;
    uint64_t setupGen_ = 0;
    int fd_ = -1;
    int64_t nextOpenMs_ = 0;
    int lastOpenErrno_ = 0;
    ml::StatusScanner scanner_;
    ml::Status status_;
    ml::LinkOptions opts_;
    ml::SideLuts luts_;
    struct LutKey {
        uint64_t gen = ~0ull;
        bool use24 = false;
        uint8_t fw = 0xFF;
        bool operator!=(const LutKey &o) const { return gen != o.gen || use24 != o.use24 || fw != o.fw; }
    } lutKey_;
    int64_t lastStatusMs_ = 0, lastConfigMs_ = 0;
    int configTries_ = 0;
    ml::DelayAnalyzer delay_;
    int64_t slotAtMs_ = 0;     // opening of the next send slot
    ml::Bytes lastFrame_;     // last LED frame fully sent (identical frames not resent)
    // Reused buffers (no allocation per frame once the size is reached): encoded colours,
    // current frame (swapped with lastFrame_ once sent), pacing plan
    ml::Bytes encoded_, frame_;
    ml::PacingPlan plan_;
    std::vector<uint8_t> sending_;  // picture being sent (MagicLink thread)
    int64_t lastSentAtMs_ = 0; // submit time of the picture of lastFrame_
    bool stalled_ = false;
    bool stWarned_ = false;   // slow link already reported during this statistics period
    // Statistics accumulators
    int64_t statsStartMs_ = 0;
    int stFrames_ = 0, stUnchanged_ = 0, stStalls_ = 0;
    int64_t stFrameMs_ = 0, stAgeMs_ = 0;
    // Variante Wi-Fi
    bool udp_ = false;
    bool havePeer_ = false;
    sockaddr_in peer_;
    int64_t lastSearchMs_ = 0;
    StatusFn statusChanged_;
};
