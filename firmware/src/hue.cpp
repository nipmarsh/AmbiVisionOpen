#include "hue.h"
#include "core/json.h"
#include "log.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <unistd.h>
#include <cstdlib>

constexpr int MAX_IN_FLIGHT = 2;      // simultaneous requests to the bridge
constexpr int REQUEST_TIMEOUT = 2000; // ms
constexpr int SSDP_WINDOW_MS = 3000;  // SSDP answers accepted after our M-SEARCH (MX = 2 s)
constexpr uint32_t SSDP_GROUP = 0xEFFFFFFA; // 239.255.255.250

Hue::Hue(core::Loop *loop) : loop_(loop ? loop : core::Loop::current()), ssdp_(loop_), timer_(loop_)
{
    timer_.setCallback([this]() { tick(); });
    timer_.setInterval(100); // started by setConfig when Hue is enabled
    ssdp_.onRead([this](const char *d, size_t n, const core::Addr &from) { readSsdp(d, n, from); });
}

Hue::~Hue()
{
    // abort() calls the callbacks synchronously ("aborted" error): during destruction they must not restart
    // anything (discover() would reopen the SSDP socket, track() would modify requests_)
    dying_ = true;
    timer_.stop();
    // Pending callbacks: abandoned (they must not touch this object any more)
    std::vector<core::http::Handle> rq;
    rq.swap(requests_);
    for (auto &h : rq) core::http::abort(h);
}

// Tracked request: aborted if Hue is destroyed before the answer
void Hue::track(const core::http::Handle &h)
{
    if (dying_) return core::http::abort(h);
    requests_.erase(std::remove_if(requests_.begin(), requests_.end(), [](const core::http::Handle &x) { return x.use_count() <= 1; }),
                    requests_.end());
    requests_.push_back(h);
}

void Hue::updateTimer()
{
    if (!cfg_.hueEnabled) timer_.stop();
    else if (!timer_.isActive()) timer_.start();
}

void Hue::updateBase()
{
    base_ = bridge_.empty() || cfg_.hueUser.empty() ? std::string() : "http://" + bridge_ + "/api/" + cfg_.hueUser + "/lights/";
}

void Hue::setConfig(const DeviceConfig &c)
{
    const bool wasEnabled = cfg_.hueEnabled;
    // Lights changed (or rendering settings): resend everything; otherwise keep the state so as not to flood
    // the bridge at every unrelated setting (LED brightness, mode...)
    bool lightsChanged = c.hueLights.size() != cfg_.hueLights.size() || c.hueBrigthness != cfg_.hueBrigthness ||
                         c.hueSmoothing != cfg_.hueSmoothing || c.hueEnabled != cfg_.hueEnabled;
    for (size_t i = 0; !lightsChanged && i < c.hueLights.size(); ++i)
        lightsChanged = c.hueLights[i].id != cfg_.hueLights[i].id || c.hueLights[i].from != cfg_.hueLights[i].from ||
                        c.hueLights[i].to != cfg_.hueLights[i].to;
    // The user obtained by pairing is only known by cfg_ here until the app sends it back
    const std::string user = cfg_.hueUser;
    cfg_ = c;
    if (cfg_.hueUser.empty()) cfg_.hueUser = user;
    if (!c.hueBridge.empty() && bridge_.empty()) bridge_ = c.hueBridge;
    if (lightsChanged || sent_.size() != c.hueLights.size()) sent_.assign(c.hueLights.size(), std::array<int, 3>{{-1, -1, -1}});
    if (next_ >= cfg_.hueLights.size()) next_ = 0;
    active_ = cfg_.hueEnabled && !cfg_.hueUser.empty() && !cfg_.hueLights.empty();
    if (!cfg_.hueEnabled) {
        std::lock_guard<std::mutex> l(rgbMutex_);
        rgb_.clear();
    }
    if (c.hueEnabled && !wasEnabled) lightsFetched_ = false; // (re)activation: read the bridge lights again
    if (c.hueEnabled && !wasEnabled) { // arm the snapshot; the one from before a reboot wins (original state)
        armed_ = true;
        haveSnapshot_ = false;
        snapshot_.clear();
        if (loadSnapshot()) {
            haveSnapshot_ = true;
            bootRestore_ = true;
            logi("Hue: original state of %zu light(s) read from disk", snapshot_.size());
        }
    }
    if (!c.hueEnabled && wasEnabled) {                        // deactivation: restore the previous state
        driving_ = false;
        restoreQueued_ = false;
        restore(); // snapshot copied into the requests: it can be cleared afterwards
        spent_ = false;
        armed_ = false;
        haveSnapshot_ = false;
        snapshot_.clear();
        dropSnapshot();
    }
    if (c.hueEnabled && !wasEnabled && cfg_.hueUser.empty()) {
        pairTries_ = 30; // HUE_ENABLED={1} without a key: pairing, press the bridge button
        logi("Hue: pairing, press the bridge button");
    }
    updateBase();
    updateTimer();
}

void Hue::discover()
{
    if (dying_) return;
    const int64_t now = core::nowMs();
    if (lastDiscover_ >= 0 && now - lastDiscover_ < 10000) return;
    if (ssdp_.fd() < 0) ssdp_.bind(0, false);
    static const std::string req = "M-SEARCH * HTTP/1.1\r\nHOST: 239.255.255.250:1900\r\nMAN: \"ssdp:discover\"\r\n"
                                   "MX: 2\r\nST: urn:schemas-upnp-org:device:basic:1\r\n\r\n";
    lastDiscover_ = now; // also opens the 3 s answer window; send failure: new attempt in 10 s
    ssdp_.sendTo(req, core::Addr{SSDP_GROUP, 1900});
}

// An SSDP announcement is only a hint: any host on the network can send one. Only answers arriving within
// 3 s of our M-SEARCH are kept, then the candidate must answer like a bridge (GET /api/config, without a key:
// "bridgeid" or "modelid") before being adopted. The pairing key is never sent to an unverified host.
void Hue::readSsdp(const char *data, size_t n, const core::Addr &from)
{
    if (lastDiscover_ < 0 || core::nowMs() - lastDiscover_ > SSDP_WINDOW_MS) return; // unsolicited
    const std::string d(data, n);
    // Hue bridges announce themselves with "hue-bridgeid" or "IpBridge"
    if (d.find("hue-bridgeid") == std::string::npos && d.find("IpBridge") == std::string::npos) return;
    const std::string ip = from.str();
    if (ip == bridge_ || verifying_) return;
    // Current bridge reachable (fewer than 5 network failures in a row): keep it
    if (!bridge_.empty() && failures_ < 5) return;
    verifyCandidate(ip);
}

void Hue::verifyCandidate(const std::string &ip)
{
    verifying_ = true;
    core::http::Request rq;
    rq.url = "http://" + ip + "/api/config";
    rq.timeoutMs = REQUEST_TIMEOUT;
    rq.maxBytes = 64 * 1024;
    track(core::http::send(loop_, rq, [this, ip](const core::http::Response &r) {
        if (dying_) return;
        verifying_ = false;
        if (!r.ok()) return;
        core::Json o;
        core::Json::parse(r.body, o);
        if (!o.contains("bridgeid") && !o.contains("modelid")) {
            logw("Hue: %s announces itself as a bridge but is not one (ignored)", ip.c_str());
            return;
        }
        if (!bridge_.empty() && failures_ < 5) return; // the old bridge answered meanwhile
        failures_ = 0;
        bridge_ = ip;
        updateBase();
        const std::string id = o.contains("bridgeid") ? o["bridgeid"].toString() : o["modelid"].toString();
        logi("Hue: bridge found at %s (%s)", ip.c_str(), id.c_str());
        if (!cfg_.hueUser.empty() && paired_) paired_(bridge_, cfg_.hueUser);
    }));
}

void Hue::tryPair()
{
    if (bridge_.empty()) return;
    core::http::Request rq;
    rq.method = "POST";
    rq.url = "http://" + bridge_ + "/api";
    rq.contentType = "application/json";
    rq.body = "{\"devicetype\":\"ambivision#pro\"}";
    rq.timeoutMs = REQUEST_TIMEOUT;
    rq.maxBytes = 64 * 1024;
    track(core::http::send(loop_, rq, [this](const core::http::Response &r) {
        if (dying_) return;
        core::Json a;
        if (!core::Json::parse(r.body, a) || !a.isArray() || a.size() == 0) return;
        const std::string user = a[0]["success"]["username"].toString();
        if (user.empty()) return;
        pairTries_ = 0;
        cfg_.hueUser = user;
        updateBase();
        active_ = cfg_.hueEnabled && !cfg_.hueLights.empty();
        unauthorizedLogged_ = false;
        logi("Hue: paired with %s", bridge_.c_str());
        if (paired_) paired_(bridge_, user);
        lightsFetched_ = false;
        fetchLights();
    }));
}

// GET /api/<key>/lights: object { "<id>": { "name": ..., ... }, ... } (API v1). The list is handed as is to the
// application, which merges it: only placed lights are driven here.
void Hue::fetchLights()
{
    if (fetchingLights_ || bridge_.empty() || cfg_.hueUser.empty()) return;
    fetchingLights_ = true;
    lastLightsTry_ = core::nowMs();
    core::http::Request rq;
    rq.url = "http://" + bridge_ + "/api/" + cfg_.hueUser + "/lights";
    rq.timeoutMs = REQUEST_TIMEOUT;
    rq.maxBytes = 512 * 1024; // ~2 KB per light, at most 50 lights
    track(core::http::send(loop_, rq, [this](const core::http::Response &r) {
        if (dying_) return;
        fetchingLights_ = false;
        core::Json j;
        if (!r.ok() || !core::Json::parse(r.body, j) || !j.isObject()) {
            logw("Hue: unreadable light list (%s)", r.error.empty() ? "unexpected answer" : r.error.c_str());
            return; // new attempt later (tick)
        }
        std::vector<std::pair<int, std::string>> found;
        for (const auto &kv : j.members()) {
            char *end = nullptr;
            const long id = std::strtol(kv.first.c_str(), &end, 10);
            if (!end || *end || id <= 0) continue;
            found.emplace_back(int(id), kv.second["name"].toString());
        }
        lightsFetched_ = true;
        logi("Hue: %zu light(s) on the bridge", found.size());
        if (lights_) lights_(found);
    }));
}

void Hue::put(int id, const std::string &json, std::function<void()> then)
{
    if (base_.empty()) return;
    core::http::Request rq;
    rq.method = "PUT";
    rq.url = base_ + std::to_string(id) + "/state";
    rq.contentType = "application/json";
    rq.body = json;
    rq.timeoutMs = REQUEST_TIMEOUT; // silent bridge: request aborted
    rq.maxBytes = 64 * 1024;
    ++inFlight_;
    // `then` runs before requestDone: a chained request is counted before this one ends (restorePending)
    track(core::http::send(loop_, rq, [this, then](const core::http::Response &r) {
        if (dying_) return;
        if (then) then();
        requestDone(r);
    }));
}

void Hue::putChain(int id, std::vector<std::string> bodies, size_t i)
{
    if (i >= bodies.size()) return;
    const std::string body = bodies[i];
    put(id, body, [this, id, bodies = std::move(bodies), i]() mutable {
        // sync resumed meanwhile: it drives the light again, the rest of the restore is dropped
        if (!dying_ && !driving_) putChain(id, std::move(bodies), i + 1);
    });
}

void Hue::requestDone(const core::http::Response &r)
{
    if (dying_) return;
    inFlight_ = std::max(0, inFlight_ - 1);
    if (restoreQueued_ && inFlight_ == 0) {
        restoreQueued_ = false;
        restore();
    }
    if (!r.error.empty()) {
        // Network error (not an HTTP error): bridge off or address changed (DHCP) -> search
        if (++failures_ == 5) logw("Hue: bridge %s unreachable (%s), searching the network", bridge_.c_str(), r.error.c_str());
        if (failures_ >= 5) discover();
        return;
    }
    failures_ = 0;
    // Bridge answer: [{"error":{"type":1,...}}] = unknown user (bridge reset)
    core::Json a;
    if (!core::Json::parse(r.body, a)) return;
    for (const core::Json &v : a.items()) {
        const core::Json &err = v["error"];
        if (!err.isObject() || err.size() == 0) continue;
        const long long type = err["type"].toInt();
        if (type == 1 && !unauthorizedLogged_) {
            unauthorizedLogged_ = true;
            logw("Hue: key refused by the bridge (reset?); disable then re-enable Hue to pair again");
        } else if (type == 3 && !unauthorizedLogged_) {
            unauthorizedLogged_ = true;
            logw("Hue: light does not exist on the bridge (%s)", err["address"].toString().c_str());
        }
    }
}

void Hue::setDriving(bool on)
{
    if (dying_ || on == driving_) return;
    driving_ = on;
    if (on) {
        restoreQueued_ = false; // sync resumes: the pending restore is no longer needed
        // the lights were restored meanwhile: resend every colour (cache emptied)
        sent_.assign(cfg_.hueLights.size(), std::array<int, 3>{{-1, -1, -1}});
        unauthorizedLogged_ = false;
        // Snapshot restored at the end of the last sync: the lights are read again, so a change made since
        // (another colour, a scene) is what the next restore gives back, not the state of the first sync.
        // Restore still in flight: the bridge may not have it yet, the snapshot (that very state) is kept.
        if (spent_) {
            spent_ = false;
            if (inFlight_ == 0) {
                haveSnapshot_ = false;
                snapshot_.clear();
            } else {
                saveSnapshot(); // dropped by restore(): kept on disk again for the duration of the sync
            }
        }
        if (armed_ && !haveSnapshot_ && fetchPending_ == 0) fetchStates(); // save the state from before sync
    } else {
        queueRestore(); // end of sync: restore the saved state
    }
}

// The restore goes out AFTER the colours still in flight: otherwise a colour arriving late at the bridge would
// overwrite the restored state (light left coloured).
void Hue::queueRestore()
{
    if (!haveSnapshot_ || snapshot_.empty()) return;
    if (inFlight_ == 0) restore();
    else restoreQueued_ = true;
}

// GET /lights/<id> of each configured light -> snapshot_ (through hue::parseLightState). Async: haveSnapshot_
// becomes true once every answer has arrived.
void Hue::fetchStates()
{
    if (base_.empty() || haveSnapshot_ || fetchPending_ > 0) return;
    snapshot_.clear();
    int ids = 0;
    for (const HueLight &l : cfg_.hueLights)
        if (l.id > 0) ++ids;
    if (ids == 0) {
        haveSnapshot_ = true; // no light: nothing to restore
        return;
    }
    fetchPending_ = ids;
    for (const HueLight &l : cfg_.hueLights) {
        if (l.id <= 0) continue;
        const int id = l.id;
        core::http::Request rq;
        rq.url = base_ + std::to_string(id); // GET /lights/<id>
        rq.timeoutMs = REQUEST_TIMEOUT;
        rq.maxBytes = 64 * 1024;
        track(core::http::send(loop_, rq, [this, id](const core::http::Response &r) {
            if (dying_) return;
            hue::SavedLight s;
            if (r.ok() && hue::parseLightState(r.body, id, s)) snapshot_.push_back(s);
            if (--fetchPending_ <= 0) {
                fetchPending_ = 0;
                haveSnapshot_ = true;
                saveSnapshot();
                logi("Hue: state of %zu light(s) saved before sync", snapshot_.size());
            }
        }));
    }
}

// PUT restoreBodies per saved light (restores on/bri/colour from before sync; unreachable -> nothing).
// The snapshot is then spent: dropped from disk (a reboot does not reapply it over later changes) and read
// again at the next sync.
void Hue::restore()
{
    if (!haveSnapshot_ || snapshot_.empty()) return;
    for (const hue::SavedLight &s : snapshot_) putChain(s.id, hue::restoreBodies(s), 0);
    spent_ = true;
    bootRestore_ = false;
    dropSnapshot();
}

void Hue::blink(int id)
{
    if (id > 0) put(id, "{\"alert\":\"select\"}"); // without a bridge or key: nothing
}

void Hue::onLeds(const uint8_t *rgb, size_t n)
{
    if (!active_) return;
    std::lock_guard<std::mutex> l(rgbMutex_);
    rgb_.assign(rgb, rgb + n); // same size as before: no allocation
}

// sRGB -> Hue xy space (Philips formula, sRGB gamma, wide gamut)
static void toXy(double r, double g, double b, double &x, double &y)
{
    auto lin = [](double v) { v /= 255.0; return v > 0.04045 ? std::pow((v + 0.055) / 1.055, 2.4) : v / 12.92; };
    r = lin(r); g = lin(g); b = lin(b);
    const double X = r * 0.664511 + g * 0.154324 + b * 0.162028;
    const double Y = r * 0.283881 + g * 0.668433 + b * 0.047685;
    const double Z = r * 0.000088 + g * 0.072310 + b * 0.986039;
    const double s = X + Y + Z;
    x = s > 0 ? X / s : 0.3227;
    y = s > 0 ? Y / s : 0.329;
}

void Hue::onZones(const std::vector<hue::ZoneColour> &z)
{
    if (!active_) return;
    std::lock_guard<std::mutex> l(rgbMutex_);
    zones_ = z; // same number of lights as before: no allocation
}

bool Hue::zoneColour(const HueLight &l, double c[3])
{
    if (!hue::hasPosition(l.x, l.y)) return false;
    std::lock_guard<std::mutex> lock(rgbMutex_);
    for (const hue::ZoneColour &z : zones_)
        if (z.id == l.id) {
            for (int k = 0; k < 3; ++k) c[k] = double(z.rgb[k]);
            return true;
        }
    return false;
}

// Average of the light's segment of the strip
bool Hue::segmentColour(const HueLight &l, const std::vector<uint8_t> &rgb, double c[3]) const
{
    const int n = int(rgb.size() / 3);
    if (n == 0) return false;
    const int a = std::max(0, std::min(100, std::min(l.from, l.to))), b = std::max(0, std::min(100, std::max(l.from, l.to)));
    const int off = cfg_.cOffsetLED;
    double sum[3] = {0, 0, 0};
    int cnt = 0;
    for (int p = a * n / 100; p <= std::min(n - 1, b * n / 100); ++p) {
        const int i = ((p - off) % n + n) % n; // position on the strip -> logical LED
        for (int k = 0; k < 3; ++k) sum[k] += rgb[size_t(i * 3 + k)];
        ++cnt;
    }
    if (!cnt) return false;
    for (int k = 0; k < 3; ++k) c[k] = sum[k] / cnt;
    return true;
}

void Hue::tick()
{
    if (!cfg_.hueEnabled) return;
    if (bridge_.empty()) {
        discover();
        return;
    }
    if (cfg_.hueUser.empty()) {
        // One pairing attempt every 2 s for 60 s
        if (pairTries_ > 0 && ++pairPhase_ % 20 == 0) {
            --pairTries_;
            tryPair();
        }
        return;
    }
    // Snapshot read at start-up, sync stopped: the lights may have stayed in the sync colours (reboot during
    // sync) -> restore the original state
    if (bootRestore_ && !driving_ && !base_.empty()) {
        bootRestore_ = false;
        restore();
    }
    // Bridge lights not read yet (or failure): new attempt every 10 s at most
    if (!lightsFetched_ && !fetchingLights_ && (lastLightsTry_ < 0 || core::nowMs() - lastLightsTry_ > 10000)) fetchLights();
    if (!driving_) return; // outside sync: the lights keep the restored state (no colour sent)
    // No colour before the state of every light is read: a light switched off by a dark picture would be
    // saved as off, and left off after sync (a light on before sync must stay on). Reading not started
    // (bridge unknown at the start of sync): started here.
    if (armed_ && !haveSnapshot_) {
        if (fetchPending_ == 0) fetchStates();
        return;
    }
    if (cfg_.hueLights.empty() || inFlight_ >= MAX_IN_FLIGHT) return;
    {
        std::lock_guard<std::mutex> lock(rgbMutex_);
        tickRgb_ = rgb_; // reused buffer
    }
    const std::vector<uint8_t> &rgb = tickRgb_;
    if (rgb.empty()) return;
    // One light per tick (at most 10 requests/s), in turn. An unplaced light (start = end = 0, in the remote's
    // tray) is NEVER driven: otherwise every light of the home would follow the screen right after pairing.
    size_t k = 0;
    do {
        next_ = (next_ + 1) % cfg_.hueLights.size();
    } while (++k < cfg_.hueLights.size() && cfg_.hueLights[next_].from == 0 && cfg_.hueLights[next_].to == 0);
    const HueLight &l = cfg_.hueLights[next_];
    if (l.from == 0 && l.to == 0) return; // no placed light
    double c[3];
    if (!zoneColour(l, c) && !segmentColour(l, rgb, c)) return;
    const int r = int(std::lround(c[0])), g = int(std::lround(c[1])), bl = int(std::lround(c[2]));
    std::array<int, 3> &last = sent_[next_];
    const int dead = cfg_.hueDeadZone / 10;
    if (last[0] >= 0 && std::abs(last[0] - r) <= dead && std::abs(last[1] - g) <= dead && std::abs(last[2] - bl) <= dead) return;
    last = {{r, g, bl}};
    double x, y;
    toXy(c[0], c[1], c[2], x, y);
    const int maxc = std::max(r, std::max(g, bl));
    // never below the residual white of the LEDs (DARK_FLOOR): a light must not go off and on in a dark film
    const int bri = std::min(254, std::max(maxc, cfg_.darkFloor) * (50 + cfg_.hueBrigthness) / 50);
    // JSON written directly (printf without setlocale: decimal point)
    char j[128];
    if (bri > 1)
        std::snprintf(j, sizeof j, "{\"bri\":%d,\"on\":true,\"transitiontime\":%d,\"xy\":[%.4f,%.4f]}", bri, cfg_.hueSmoothing, x, y);
    else
        std::snprintf(j, sizeof j, "{\"on\":false,\"transitiontime\":%d}", cfg_.hueSmoothing);
    put(l.id, j);
}

// --- Snapshot on disk: one line per light "id reachable on bri mode x y ct hue sat loop" ---
void Hue::saveSnapshot()
{
    if (snapshotPath_.empty()) return;
    const std::string tmp = snapshotPath_ + ".tmp";
    FILE *f = std::fopen(tmp.c_str(), "we");
    if (!f) return;
    for (const hue::SavedLight &s : snapshot_)
        std::fprintf(f, "%d %d %d %d %d %.5f %.5f %d %d %d %d\n", s.id, int(s.reachable), int(s.on), s.bri, int(s.colormode),
                     double(s.x), double(s.y), s.ct, s.huev, s.sat, int(s.colorloop));
    const bool ok = std::fflush(f) == 0 && ::fsync(fileno(f)) == 0;
    std::fclose(f);
    if (ok) std::rename(tmp.c_str(), snapshotPath_.c_str());
}

bool Hue::loadSnapshot()
{
    if (snapshotPath_.empty()) return false;
    FILE *f = std::fopen(snapshotPath_.c_str(), "re");
    if (!f) return false;
    snapshot_.clear();
    hue::SavedLight s;
    int reach, on, mode, loop;
    double x, y;
    while (std::fscanf(f, "%d %d %d %d %d %lf %lf %d %d %d %d", &s.id, &reach, &on, &s.bri, &mode, &x, &y, &s.ct, &s.huev, &s.sat, &loop) == 11) {
        s.reachable = reach != 0;
        s.on = on != 0;
        s.colormode = mode == 1 ? hue::SavedLight::CT : mode == 2 ? hue::SavedLight::HS : hue::SavedLight::XY;
        s.x = float(x);
        s.y = float(y);
        s.colorloop = loop != 0;
        snapshot_.push_back(s);
    }
    std::fclose(f);
    return !snapshot_.empty();
}

void Hue::dropSnapshot()
{
    if (!snapshotPath_.empty()) std::remove(snapshotPath_.c_str());
}
