// Philips Hue: bridge discovery (SSDP, candidate checked with /api/config), pairing (bridge button), then the colour of
// each light = average of the picture zone around its position (hue_zone.h), or without a position of the perimeter
// segment it follows (HUE_LIGHTS: start/end in %, along the strip from its start). REST API v1, at most 10 requests/s (bridge limit).
#pragma once
#include "core/http.h"
#include "core/loop.h"
#include "core/net.h"
#include "hue_state.h"
#include "hue_zone.h"
#include "model.h"
#include <array>
#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

class Hue {
public:
    explicit Hue(core::Loop *loop = nullptr);
    ~Hue();
    Hue(const Hue &) = delete;
    Hue &operator=(const Hue &) = delete;
    void setConfig(const DeviceConfig &c);
    // File keeping the state of the lights from before sync: it survives a reboot (otherwise a reboot
    // during sync would save the sync colours instead of the original state)
    void setSnapshotPath(const std::string &p) { snapshotPath_ = p; }
    void blink(int lightId);
    // Sync driven by App: at the first `true` after Hue is enabled, the state of the lights is saved
    // (GET); at `false`, it is restored (PUT). In between, colours follow the screen.
    // To be called on the main loop thread (like setConfig).
    void setDriving(bool on);
    // Restore in progress (PUTs sent, not confirmed yet): for the flush at a clean shutdown.
    bool restorePending() const { return restoreQueued_ || (inFlight_ > 0 && !driving_); }
    // Last LED frame. Safe from any thread (called directly by the capture thread): a plain copy under
    // a lock into a reused buffer (no allocation once the size is reached); sending happens at the
    // timer's pace (main thread).
    void onLeds(const uint8_t *rgb, size_t n);
    // Average colour of each light's picture zone (Engine::onZones), same threading. A light without one (no
    // position) follows its segment of the strip.
    void onZones(const std::vector<hue::ZoneColour> &z);
    // Pairing succeeded or bridge found again: to be saved in the configuration
    void onPaired(std::function<void(const std::string &bridge, const std::string &user)> f) { paired_ = std::move(f); }
    // List of the bridge lights (id, name), read after pairing and each time Hue is re-enabled: the
    // application merges it into the configuration (rp::mergeHueLights) so that the remote can place
    // them (HUE_LIGHTS is sent back after pairing).
    void onLights(std::function<void(const std::vector<std::pair<int, std::string>> &)> f) { lights_ = std::move(f); }

private:
    void tick();
    bool zoneColour(const HueLight &l, double c[3]);
    bool segmentColour(const HueLight &l, const std::vector<uint8_t> &rgb, double c[3]) const;
    void readSsdp(const char *d, size_t n, const core::Addr &from);
    void discover();
    void updateTimer();
    void verifyCandidate(const std::string &ip);
    void tryPair();
    void fetchLights();
    void fetchStates();  // GET /lights/<id> of each light -> snapshot_
    void restore();      // PUT restoreBodies for each saved light (then the snapshot is spent)
    void queueRestore(); // restore() as soon as no request is in flight
    void put(int id, const std::string &json, std::function<void()> then = {});
    void putChain(int id, std::vector<std::string> bodies, size_t i); // bodies[i], then the next one
    void updateBase();
    void requestDone(const core::http::Response &r);
    void track(const core::http::Handle &h);

    core::Loop *loop_;
    DeviceConfig cfg_;
    core::UdpSocket ssdp_;
    core::Timer timer_;                   // 10 Hz, only when Hue is enabled (no wake-up otherwise)
    std::string bridge_;
    std::string base_;                    // "http://<bridge>/api/<key>/lights/" (prepared once)
    mutable std::mutex rgbMutex_;
    std::vector<hue::ZoneColour> zones_;  // last zone colours (under rgbMutex_)
    std::vector<uint8_t> rgb_, tickRgb_;  // last frame (shared); timer copy
    std::atomic<bool> active_{false};     // Hue enabled and paired: otherwise onLeds has nothing to keep
    std::vector<std::array<int, 3>> sent_; // last colour sent per light (r, g, b; -1 = nothing)
    size_t next_ = 0;
    int pairTries_ = 0;
    int pairPhase_ = 0;
    int inFlight_ = 0;                    // requests in progress (slow or missing bridge: no pile-up)
    int failures_ = 0;                    // consecutive network failures (bridge changed address?)
    bool unauthorizedLogged_ = false;
    int64_t lastDiscover_ = -1;           // last M-SEARCH sent (monotonic clock, ms; -1 = never)
    bool verifying_ = false;              // candidate check in progress (one at a time)
    bool lightsFetched_ = false;          // light list read since the last pairing/activation
    bool fetchingLights_ = false;
    int64_t lastLightsTry_ = -1;          // last read attempt (ms, monotonic)
    bool dying_ = false;                  // destructor running: callbacks do nothing any more
    // Snapshot/restore of the lights' state around sync
    bool driving_ = false;                // sync currently drives the lights
    bool armed_ = false;                  // Hue enabled: snapshot to take at the first `driving`
    bool haveSnapshot_ = false;           // snapshot taken (otherwise restore does nothing)
    std::string snapshotPath_;            // copy of the snapshot on disk ("": none)
    bool bootRestore_ = false;            // snapshot read at start-up: restore as soon as the bridge answers
    void saveSnapshot();
    bool loadSnapshot();
    void dropSnapshot();
    int fetchPending_ = 0;                // state GETs in progress
    bool restoreQueued_ = false;          // restore waiting for in-flight requests to end
    bool spent_ = false;                  // snapshot restored: the lights are read again at the next sync
    std::vector<hue::SavedLight> snapshot_;
    std::vector<core::http::Handle> requests_; // in progress (aborted on destruction)
    std::function<void(const std::string &, const std::string &)> paired_;
    std::function<void(const std::vector<std::pair<int, std::string>> &)> lights_;
};
