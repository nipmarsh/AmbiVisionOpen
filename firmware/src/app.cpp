#include "app.h"
#include "audio_input.h"
#include "effects.h"
#include "engine.h"
#include "hue.h"
#include "ir.h"
#include "log.h"
#include "magiclink.h"
#include "mire.h"
#include "wled.h"
#include "seal.h"
#include "core/json.h"
#include "core/sha256.h"
#include "settings_store.h"
#include "system.h"
#include "updater.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <dirent.h>
#include <sys/random.h>
#include <sys/socket.h>
#include <unistd.h>

static constexpr char VERSION[] = "36L"; // reported version (L = open firmware, build Updater::BUILD)
// Monotonic clock (immune to time settings: SET_CURRENT_TIME, NTP)
using core::nowMs;
static std::string sshPasswordMarker() { return Updater::runtimeDir() + "/.ssh_password_set"; }
constexpr size_t MAX_TCP_CLIENTS = 8;
constexpr size_t MAX_TCP_BACKLOG = 4 * 1024 * 1024; // client that no longer reads: disconnected
constexpr int LED_PERIOD_MS = 1000;       // front LED: monitoring (camera, MagicLink)
constexpr int LED_BLINK_MS = 500;         // blinking during IR learning
constexpr int IR_FLASH_MS = 150;          // flash at each IR code received
constexpr int TCP_IDLE_MS = 50, TCP_INCOMPLETE_MS = 2000;

App::App(const std::string &settingsPath, core::Loop *loop)
    : loop_(loop), path_(settingsPath), engine_(new Engine(loop)), link_(new MagicLink), hue_(new Hue(loop)), wled_(new Wled(loop)), ir_(new IrReceiver(loop)),
      updater_(new Updater(loop)), udp_(loop), tcp_(loop), saveTimer_(loop), ledTimer_(loop), irTimer_(loop), moodOffTimer_(loop), linkSearchTimer_(loop), mireHttp_(loop)
{
    cfg_ = store::load(path_);
    const bool folded = fx::foldCaptureStyle(cfg_);
    name_ = sys::boardId() + "_V." + VERSION;
    magicLinkDev_ = sys::env("AMBI_MAGICLINK_DEV");
    const std::string envDebug = sys::env("AMBI_DEBUG"); // same rule as ambilog::init
    envDebug_ = !envDebug.empty() && envDebug[0] != '0';
    sshPasswordSet_ = sys::fileExists(sshPasswordMarker());
    renewSealKey();
    audio_.reset(new AudioInput([this](const afx::Frame &f) { engine_->setAudio(f); }, loop));
    saveTimer_.setSingleShot(true);
    saveTimer_.setInterval(2000); // grouped settings: one slider move = a single write
    saveTimer_.setCallback([this]() { saveNow(); });
    if (folded) {
        logi("capture style folded into the profile (smoothing %d, mixing %d)", cfg_.generalSmoothing, cfg_.generalMixingRatio);
        saveTimer_.start();
    }
    udp_.onRead([this](const char *d, size_t n, const core::Addr &from) { readUdp(d, n, from); });
    tcp_.onAccept([this](core::TcpConn::Ptr s) { newTcp(std::move(s)); });
    mireHttp_.onAccept([this](core::TcpConn::Ptr s) { newMireHttp(std::move(s)); });
    // photoReady / screenFound: run in the main thread (Engine posts them to the loop)
    engine_->onPhotoReady([this]() { onPhoto(); });
    engine_->onScreenFound([this](const ScreenResult &r) { onScreen(r); });
    // Gains retained by the camera calibration: saved and sent to the modules
    hue_->setSnapshotPath(path_ + ".hue-snapshot"); // state of the lights from before sync, kept on disk
    // Tint per LED (camera calibration): kept next to the settings, one "r g b" line per LED in thousandths
    {
        std::vector<float> sh;
        if (FILE *f = std::fopen((path_ + ".shading").c_str(), "r")) {
            int r, g, b;
            while (std::fscanf(f, "%d %d %d", &r, &g, &b) == 3) { sh.push_back(r / 1000.f); sh.push_back(g / 1000.f); sh.push_back(b / 1000.f); }
            std::fclose(f);
        }
        if (!sh.empty()) logi("tint per LED: %zu LEDs", sh.size() / 3);
        engine_->setShading(std::move(sh));
    }
    engine_->onShading([this](const std::vector<float> &sh) {
        const std::string p = path_ + ".shading", tmp = p + ".tmp";
        if (sh.empty()) { std::remove(p.c_str()); return; }
        if (FILE *f = std::fopen(tmp.c_str(), "w")) {
            for (size_t i = 0; i + 2 < sh.size(); i += 3)
                std::fprintf(f, "%d %d %d\n", int(std::lround(sh[i] * 1000)), int(std::lround(sh[i + 1] * 1000)), int(std::lround(sh[i + 2] * 1000)));
            const bool ok = std::fflush(f) == 0 && ::fsync(fileno(f)) == 0;
            std::fclose(f);
            if (ok && std::rename(tmp.c_str(), p.c_str()) == 0) return;
        }
        logw("tint per LED: %s not written", p.c_str());
    });
    // Colour matrices of the camera by gain (camera calibration), next to the settings: "colours 2 <saturation>",
    // then one line per gain, "<gain> <9 numbers>". (A first version held one matrix then the saturation.)
    {
        calauto::ColourTable tab;
        int sat = 0;
        if (FILE *f = std::fopen((path_ + ".colours").c_str(), "r")) {
            char tag[16] = {};
            int ver = 0;
            if (std::fscanf(f, "%15s %d %d", tag, &ver, &sat) == 3 && std::string(tag) == "colours" && ver == 2) {
                int g;
                std::array<float, 9> m;
                while (std::fscanf(f, "%d %f %f %f %f %f %f %f %f %f", &g, &m[0], &m[1], &m[2], &m[3], &m[4], &m[5], &m[6], &m[7], &m[8]) == 10) {
                    if (!tab.gains.empty() && g <= tab.gains.back()) break;
                    tab.gains.push_back(g);
                    tab.m.push_back(m);
                }
            } else {
                std::rewind(f);
                std::vector<float> v;
                float x;
                while (v.size() < 10 && std::fscanf(f, "%f", &x) == 1) v.push_back(x);
                if (v.size() >= 9) {
                    std::array<float, 9> m;
                    std::copy(v.begin(), v.begin() + 9, m.begin());
                    tab.gains.push_back(16);
                    tab.m.push_back(m);
                    sat = v.size() == 10 ? int(v[9]) : 0;
                }
            }
            std::fclose(f);
        }
        if (!tab.m.empty()) logi("colour matrices loaded: %zu gains, sensor saturation %d", tab.m.size(), sat);
        engine_->setColours(tab, sat);
    }
    engine_->onColours([this](const calauto::ColourTable &tab, int sat) {
        const std::string p = path_ + ".colours", tmp = p + ".tmp";
        if (tab.m.empty()) { std::remove(p.c_str()); return; }
        if (FILE *f = std::fopen(tmp.c_str(), "w")) {
            std::fprintf(f, "colours 2 %d\n", sat);
            for (size_t i = 0; i < tab.m.size(); ++i) {
                std::fprintf(f, "%d", tab.gains[i]);
                for (float v : tab.m[i]) std::fprintf(f, " %.5f", double(v));
                std::fprintf(f, "\n");
            }
            const bool ok = std::fflush(f) == 0 && ::fsync(fileno(f)) == 0;
            std::fclose(f);
            if (ok && std::rename(tmp.c_str(), p.c_str()) == 0) return;
        }
        logw("colour matrices: %s not written", p.c_str());
    });
    engine_->onCalibApplied([this](int r, int g, int b) {
        cfg_.cameraGainR = r;
        cfg_.cameraGainG = g;
        cfg_.cameraGainB = b;
        applyConfig();
        saveTimer_.start();
    });
    // Settings found by a device calibration (exposure, per-side tint): applied, saved
    engine_->onConfigPatch([this](std::function<void(DeviceConfig &)> f) {
        f(cfg_);
        applyConfig();
        saveTimer_.start();
    });
    // Content presence (moving picture) -> Hue sync driving (snapshot/restore of the lights)
    engine_->onActivityChanged([this](bool) { updateHueDriving(); });
    // Colours: direct call from the capture thread, without going through the main thread's event loop
    // (latency). MagicLink::submit and Hue::onLeds only copy the last picture under a lock into their
    // buffers; Hue sends at its own pace (≤ 10 req/s).
    engine_->onZones([this](const std::vector<hue::ZoneColour> &z) { hue_->onZones(z); });
    engine_->onLeds([this](const uint8_t *rgb, size_t n, const uint16_t *fine) {
        if (wled_->enabled()) wled_->submit(rgb, n, fine);
        else link_->submit(rgb, n);
        hue_->onLeds(rgb, n);
    });
    wled_->onInfo([this](const Wled::Info &i) {
        // its MAC identifies it when DHCP gives it another address
        if (!i.mac.empty() && i.mac != cfg_.wledMac) {
            cfg_.wledMac = i.mac;
            saveTimer_.start();
        }
        adoptWledLedCount(i.leds);
    });
    // Controller silent: search for it by its MAC; found at another address -> followed and saved
    wled_->onLost([this]() {
        if (!cfg_.wledEnabled || cfg_.wledMac.empty()) return;
        logw("WLED: %s does not answer, searching for %s on the network", cfg_.wledAddr.c_str(), cfg_.wledMac.c_str());
        wled_->scan();
    });
    wled_->onScanDone([this](const std::vector<Wled::Found> &found) {
        if (!cfg_.wledEnabled || cfg_.wledMac.empty()) return;
        for (const Wled::Found &f : found)
            if (f.mac == cfg_.wledMac && f.ip != cfg_.wledAddr) {
                logw("WLED: controller %s moved from %s to %s: address updated", f.mac.c_str(), cfg_.wledAddr.c_str(), f.ip.c_str());
                cfg_.wledAddr = f.ip;
                saveTimer_.start();
                applyConfig();
                return;
            }
    });
    hue_->onPaired([this](const std::string &bridge, const std::string &user) {
        cfg_.hueBridge = bridge;
        cfg_.hueUser = user;
        saveTimer_.start();
    });
    // Strip (re)connected: it announces its LED count. Restarting it amounts to asking for a recalibration:
    // that count is adopted, distributed over the sides and saved (callback from the MagicLink thread ->
    // main thread)
    link_->onStatusChanged([this](bool connected, int firmware, int hwLeds, const std::string &btAddr) {
        if (!connected) return;
        loop_->post([this, firmware, hwLeds, btAddr, alive = std::weak_ptr<bool>(alive_)]() {
            if (!alive.lock()) return;
            adoptLinkAddr(btAddr);
            adoptLinkLedCount(firmware, hwLeds);
        });
    });
    // No controller address: one search step per second (scan, next device to try)
    linkSearchTimer_.setInterval(1000);
    linkSearchTimer_.setCallback([this]() { linkSearchTick(); });
    hue_->onLights([this](const std::vector<std::pair<int, std::string>> &found) {
        if (!rp::mergeHueLights(cfg_.hueLights, found)) return;
        logi("Hue: %zu light(s) in the configuration (new ones must be placed in the remote)", cfg_.hueLights.size());
        hue_->setConfig(cfg_);
        saveTimer_.start();
    });
    ir_->onCode([this](int c) { onIr(c); });
    updater_->onRestartRequested([this]() {
        saveNow();
        loop_->after(1500, [this]() { loop_->quit(0); }); // the service restarts the most recent build
    });
    // IR learning: at most 20 s between two presses
    irTimer_.setSingleShot(true);
    irTimer_.setInterval(20000);
    irTimer_.setCallback([this]() {
        logi("IR: learning interrupted (timeout)");
        irProgramming_ = 0;
        saveTimer_.start();
    });
    // AUTO_OFF_MOOD: mood mode switches itself off after 180 min, or 24 h if automatic switch-off is
    // disabled
    moodOffTimer_.setSingleShot(true);
    moodOffTimer_.setCallback([this]() {
        if (cfg_.currentMode != MODE_MOOD) return;
        logi("ambiance : extinction automatique (%s)", cfg_.moodAutoOff ? "180 min" : "24 h");
        setMode(MODE_OFF);
        applyConfig();
        saveTimer_.start();
    });
    // Front LED: one check per second at rest (2 wake-ups/s only while blinking during IR learning)
    ledTimer_.setInterval(LED_PERIOD_MS);
    ledTimer_.setCallback([this]() { ledTick(); });
}

App::~App()
{
    *alive_ = false;
    saveNow();
    engine_->stop();
    link_->shutdown();
    // The capture thread calls link_/hue_ directly: it must be stopped before they are destroyed. Thread
    // stuck beyond the delay: immediate end of the process (core::Thread::stuck, see thread.h), never a
    // destruction under a live thread.
    engine_->stopWait(3000, "capture");
    // Capture thread stopped (no more light driving): restore the Hue state from before sync before
    // destroying the modules. The loop is pumped while the PUTs go out, hard limit ~800 ms (unreachable
    // bridge included: processOnce returns at the latest at the timeout).
    if (hue_) {
        hue_->setDriving(false);
        for (int i = 0; i < 16 && hue_->restorePending(); ++i) loop_->processOnce(50);
    }
    link_->stopWait(3000, "MagicLink");
    loop_->cancel(photoTimeout_);
    loop_->cancel(irFlashTimer_);
    clients_.clear();
    while (!mireConns_.empty()) dropMireConn(mireConns_.front().get());
    mireHttp_.close();
    sys::setLed("green_led", false);
}

bool App::start(uint16_t port)
{
    if (!udp_.bind(port, true)) {
        loge("UDP port %u unavailable", port);
        return false;
    }
    if (!tcp_.listen(port)) logw("TCP port %u unavailable", port);
    mireListening_ = mireHttp_.listen(mire::PORT);
    if (!mireListening_) logw("test pattern: HTTP port %u unavailable", unsigned(mire::PORT));
    applyConfig();
    engine_->start();
    link_->start();
    ir_->start();
    ledTimer_.start();
    sys::setLed("green_led", true);
    sys::enableNtp(); // network time (systemd-timesyncd); older builds switched it off when the remote set the time
    // Unconfigured device: no saved Wi-Fi, or not connected 90 s after boot -> access point "ambivisionpro"
    // for 10 min (time to enter the Wi-Fi), then normal reconnection
    // (no saved network at all, e.g. after a factory reset: right away, there is nothing to wait for)
    std::weak_ptr<bool> alive = alive_;
    sys::savedWifi([this, alive](std::vector<std::string> names) {
        const auto a = alive.lock();
        if (!a || !*a) return;
        if (names.empty()) loop_->after(5000, [this, alive]() { const auto b = alive.lock(); if (b && *b) setupHotspotIfNeeded(true); });
        else loop_->after(90000, [this, alive]() { const auto b = alive.lock(); if (b && *b) setupHotspotIfNeeded(); });
    });
    logi("AmbiVision %s (build %d) ready on port %u (settings: %s)", VERSION, Updater::BUILD, port, path_.c_str());
    return true;
}

void App::setupHotspotIfNeeded(bool force)
{
    std::weak_ptr<bool> alive = alive_;
    auto open = [this, alive]() {
        const auto a = alive.lock();
        if (!a || !*a) return;
        sys::startHotspot();
        const unsigned gen = ++hotspotGen_;
        // After 10 min: with saved networks, close it and let NetworkManager reconnect, then check again in
        // 90 s (reopens if still not connected); with no saved network, keep it open (nothing else to try).
        loop_->after(10 * 60 * 1000, [this, alive, gen]() {
            const auto a2 = alive.lock();
            if (!a2 || !*a2 || gen != hotspotGen_) return;
            sys::savedWifi([this, alive, gen](std::vector<std::string> names) {
                const auto a3 = alive.lock();
                if (!a3 || !*a3 || gen != hotspotGen_) return;
                if (names.empty()) { ++hotspotGen_; setupHotspotIfNeeded(true); return; }
                ++hotspotGen_;
                sys::stopHotspot();
                loop_->after(90000, [this, alive]() {
                    const auto a4 = alive.lock();
                    if (a4 && *a4) setupHotspotIfNeeded();
                });
            });
        });
    };
    if (force) { open(); return; }
    sys::savedWifi([this, alive, open](std::vector<std::string> names) {
        if (names.empty()) { logi("Wi-Fi: no saved network"); open(); return; }
        sys::wifiName([open](const std::string &cur) {
            if (cur.empty()) { logi("Wi-Fi: not connected"); open(); }
        });
    });
}

void App::joinWifi(const std::string &ssid, const std::string &pw)
{
    // The remote sends the same request over UDP and TCP: a second identical one within 30 s is ignored
    core::Sha256 h;
    h.update(ssid);
    h.update("\0", 1);
    h.update(pw);
    const std::string id = h.digest();
    const int64_t now = nowMs();
    if (id == lastJoinId_ && now - lastJoinMs_ < 30000) return;
    lastJoinId_ = id;
    lastJoinMs_ = now;
    // One attempt at a time: two nmcli sequences in parallel cancelled each other (seen on the device: codes 4
    // and 1). A request arriving during an attempt replaces any waiting one and runs right after.
    if (joinBusy_) {
        pendingJoin_ = {ssid, pw};
        hasPendingJoin_ = true;
        return;
    }
    joinBusy_ = true;
    std::weak_ptr<bool> alive = alive_;
    const unsigned gen = ++hotspotGen_; // the access point's 10 min timer no longer applies
    // After the "Ok" answer. The access point closes first (the radio cannot do both); if the network is not
    // joined (wrong password, out of range), it reopens so the remote can try again.
    loop_->after(200, [this, alive, gen, ssid, pw]() {
        sys::connectWifi(ssid, pw, [this, alive, gen](bool ok) {
            const auto a = alive.lock();
            if (!a || !*a) return;
            joinBusy_ = false;
            if (hasPendingJoin_) {
                hasPendingJoin_ = false;
                auto next = std::move(pendingJoin_);
                lastJoinId_.clear(); // the waiting request is not a duplicate of the one that just ended
                joinWifi(next.first, next.second);
                std::fill(next.second.begin(), next.second.end(), '\0');
                return;
            }
            if (ok || gen != hotspotGen_) return;
            setupHotspotIfNeeded(true);
        });
    });
}

void App::renewSealKey()
{
    size_t got = 0;
    while (got < sizeof sealPriv_) {
        const ssize_t n = getrandom(sealPriv_ + got, sizeof sealPriv_ - got, 0);
        if (n <= 0) { loge("Wi-Fi: no random source, sealed credentials unavailable"); std::fill(std::begin(sealPub_), std::end(sealPub_), 0); return; }
        got += size_t(n);
    }
    seal::x25519Base(sealPub_, sealPriv_);
}

// Factory reset: everything erased, then a restart, as if the box had been unplugged and plugged back in.
// With no saved network left, it opens the setup access point right after boot.
// Pairing data of the Matter bridge (keys of the assistants): env AMBI_MATTER_DIR as in ambi-matter.service
static std::string matterDir()
{
    const std::string env = sys::env("AMBI_MATTER_DIR");
    return env.empty() ? std::string("/home/lufa/.ambi-matter") : env;
}

void App::factoryReset()
{
    if (resetting_) return; // the remote sends it over UDP and TCP
    resetting_ = true;
    logi("factory reset: everything back to defaults, then restart");
    cfg_ = store::factoryDefaults(cfg_);
    saveNow();
    std::remove((path_ + ".hue-snapshot").c_str()); // light state of another owner
    std::remove((path_ + ".shading").c_str());      // tint per LED of this camera and screen
    std::remove((path_ + ".colours").c_str());      // colour matrix of this camera and projector
    engine_->setShading({});
    engine_->setColours({}, 0);
    std::remove(sshPasswordMarker().c_str());
    sshPasswordSet_ = false;
    sys::resetSshPassword();
    // Matter bridge: forgets every assistant and takes a new pairing code at its next start (after the reboot)
    if (sys::fileExists(matterDir())) sys::writeFile(matterDir() + "/.reset", "1", true);
    castDeviceSet_ = true; // the web remote forgets the Cast device (it reads this every second)
    castDevice_.clear();
    std::weak_ptr<bool> alive = alive_;
    auto restart = [this, alive]() {
        const auto a = alive.lock();
        if (!a || !*a || rebooting_) return;
        rebooting_ = true;
        sys::setLed("green_led", false);
        sys::setLed("red_led", true);
        loop_->after(1500, []() { sys::reboot(); }); // the "Ok" answer and the log go out first
    };
    sys::forgetWifi(restart);          // resale: no network of the owner left
    loop_->after(15000, restart);      // nmcli stuck: restart anyway
}

// Web remote of the box (server/pattern.js): AMBI_WEB_DIR/cast.json, what it casts and the devices it found. Trusted
// only while that process is alive. `want`: request in progress; a result of an earlier one is not shown as its own.
static void castStatus(rp::Runtime &rt, unsigned want)
{
    const std::string env = sys::env("AMBI_WEB_DIR");
    std::string text;
    if (!sys::readFile((env.empty() ? std::string("/home/lufa/.ambi-web") : env) + "/cast.json", text, 8192)) return;
    core::Json o;
    if (!core::Json::parse(text, o)) return;
    const long long pid = o["pid"].toInt();
    if (pid <= 0 || !sys::fileExists("/proc/" + std::to_string(pid))) return;
    rt.castRunning = true;
    rt.castId = o["id"].toString();
    rt.castName = o["name"].toString();
    rt.castState = o["state"].toString();
    rt.castError = o["error"].toString();
    rt.castShown = unsigned(o["shown"].toInt());
    if (want && !rt.castId.empty() && unsigned(o["request"].toInt()) != want) {
        rt.castState = "starting";
        rt.castShown = 0;
        rt.castError.clear();
    }
    rt.castScanning = rt.castScanning || o["scanning"].toBool();
    for (const core::Json &d : o["found"].items())
        rt.castFound.push_back({d["id"].toString(), d["name"].toString(), d["model"].toString()});
}

// Matter bridge (integrations/matter, its own service ambi-matter.service): installed when the runtime folder holds
// an ambi-matter_<n>.mjs; it writes AMBI_MATTER_DIR/status.json (pid, paired, fabrics, manual code), trusted only
// while that process is alive.
static void matterStatus(rp::Runtime &rt)
{
    if (DIR *d = ::opendir(Updater::runtimeDir().c_str())) {
        while (const dirent *e = ::readdir(d)) {
            const std::string n = e->d_name;
            if (n.rfind("ambi-matter_", 0) == 0 && n.size() > 16 && n.compare(n.size() - 4, 4, ".mjs") == 0) rt.matterInstalled = true;
        }
        ::closedir(d);
    }
    if (!rt.matterInstalled) return;
    std::string text;
    if (!sys::readFile(matterDir() + "/status.json", text, 4096)) return;
    core::Json o;
    if (!core::Json::parse(text, o)) return;
    const long long pid = o["pid"].toInt();
    if (pid <= 0 || !sys::fileExists("/proc/" + std::to_string(pid))) return;
    rt.matterRunning = true;
    rt.matterPaired = o["paired"].toBool();
    rt.matterFabrics = int(o["fabrics"].toInt());
    rt.matterCode = o["manual"].toString();
    rt.matterQr = o["qr"].toString();
}

rp::Runtime App::runtime() const
{
    rp::Runtime rt;
    rt.linkQuality = link_->linkQuality();
    rt.networkName = wifi_;
    rt.timeEpoch = (long long)std::time(nullptr);
    rt.timezone = timezone_;
    rt.ntpSynced = ntpSynced_;
    rt.version = name_;
    rt.build = Updater::BUILD;
    {
        const time_t t = std::time(nullptr);
        struct tm tmv;
        localtime_r(&t, &tmv);
        rt.needSystemTime = tmv.tm_year + 1900 < 2024;
    }
    rt.updateState = updater_->state();
    rt.irProgramming = irProgramming_;
    rt.sshPasswordSet = sshPasswordSet_;
    rt.sshSeq = sshSeq_;
    rt.sshCode = sshCode_;
    if (std::any_of(std::begin(sealPub_), std::end(sealPub_), [](uint8_t v) { return v != 0; })) rt.wifiSeal = seal::toHex(sealPub_, 32);
    // MagicLink sync (last ~30 s period; zeros before the first period)
    const MagicLink::Stats st = link_->stats();
    rt.magicLinkSearch = linkSearchWanted();
    rt.syncValid = true;
    rt.syncFps = int(std::lround(st.fps));
    rt.syncFrameMs = st.frameMs;
    rt.syncAgeMs = st.ageMs;
    rt.syncPacketPause = st.packetPause;
    const Engine::CaptureStats cs = engine_->captureStats();
    if (cfg_.wledEnabled) {
        // WLED output: frames/s sent; no write duration, age or packet pause (one UDP send per frame)
        rt.syncFps = int(std::lround(wled_->fps()));
        rt.syncFrameMs = rt.syncAgeMs = rt.syncPacketPause = 0;
    }
    const Wled::Info wi = wled_->info();
    rt.wledOnline = wi.online;
    rt.wledLeds = wi.leds;
    rt.wledVersion = wi.version;
    rt.wledScanState = wled_->scanState();
    for (const Wled::Found &f : wled_->found()) rt.wledFound.push_back({f.ip, f.name, f.mac, f.leds});
    rt.camFps = int(std::lround(cs.cameraFps));
    rt.camProcMs10 = int(std::lround(cs.procMs * 10));
    rt.camAgeMs = cs.ageMs < 0 ? -1 : int(std::lround(cs.ageMs));
    rt.camOutFps = int(std::lround(cs.outputFps));
    rt.debugActive = ambilog::debug();
    const Engine::MotionStats ms = engine_->motionStats();
    rt.motionValid = ms.valid;
    rt.motionActive = ms.active;
    rt.motionM100 = ms.m100;
    rt.motionFloor100 = ms.floor100;
    rt.motionThr100 = ms.thr100;
    rt.motionGain = ms.gain;
    const Engine::CalibStatus calib = engine_->calibStatus();
    rt.calibActive = calib.active;
    rt.calibDone = calib.done;
    rt.calibStep = calib.step;
    rt.calibPct = calib.pct;
    rt.calibCode = calib.code;
    const Engine::JobText jt = engine_->jobText();
    rt.calibWaiting = jt.waiting;
    rt.mirePort = mireListening_ ? mire::PORT : 0;
    rt.mireColour = mireColour_;
    rt.mireSeq = mireSeq_;
    rt.castScanning = nowMs() < castScanUntil_; // asked for, not started yet
    castStatus(rt, mireWant_.current(nowMs()));
    rt.calibAsk = jt.ask;
    rt.calibLog = jt.log;
    matterStatus(rt);
    return rt;
}

// Detailed log (info + debug): AMBI_DEBUG=1 wins, then DEBUG_LOG (persistent), then DEBUG_OUTPUTS_ON_NOW
// (until restart). Otherwise warnings and errors only.
void App::applyLogLevel()
{
    const bool on = envDebug_ || cfg_.debugLog || debugNow_;
    const int level = on ? ambilog::Debug : ambilog::Warn;
    if (ambilog::level() == level) return;
    if (!on) logi("log: details disabled (warnings and errors only)");
    ambilog::setLevel(level);
    if (on) logi("log: details enabled (%s)", envDebug_ ? "AMBI_DEBUG" : cfg_.debugLog ? "DEBUG_LOG" : "DEBUG_OUTPUTS_ON_NOW");
}

// Pushes the configuration to the modules
void App::applyConfig()
{
    applyLogLevel();
    engine_->setConfig(cfg_);
    hue_->setConfig(cfg_);
    applyAudio();
    applyMoodAutoOff();
    updater_->setSource(cfg_.updateUrl, cfg_.autoUpdate);
    if (!sshApplied_ || sshState_ != cfg_.sshEnabled) {
        sshApplied_ = true;
        sshState_ = cfg_.sshEnabled;
        sys::setSsh(cfg_.sshEnabled); // asynchrone
    }
    MagicLink::Setup s;
    s.layout.left = unsigned(std::max(0, cfg_.cLeftLED));
    s.layout.top = unsigned(std::max(0, cfg_.cTopLED));
    s.layout.right = unsigned(std::max(0, cfg_.cRightLED));
    s.layout.bottom = unsigned(std::max(0, cfg_.cBottomLED));
    s.layout.offset = unsigned(std::max(0, cfg_.cOffsetLED));
    s.layout.rgbw = cfg_.cLEDtype == 1;
    s.luts.gamma[0] = cfg_.gammaRed; s.luts.gamma[1] = cfg_.gammaGreen; s.luts.gamma[2] = cfg_.gammaBlue;
    s.luts.side[0] = cfg_.cLeftBrightness; s.luts.side[1] = cfg_.cTopBrightness;
    s.luts.side[2] = cfg_.cRightBrightness; s.luts.side[3] = cfg_.cBottomBrightness;
    s.luts.overall = cfg_.overallBrigthness;
    s.luts.limit[0] = cfg_.reductionRed; s.luts.limit[1] = cfg_.reductionGreen; s.luts.limit[2] = cfg_.reductionBlue;
    // ZONE_GAINS corrects the camera's per-side colour shading: captured colours only (in ambiance or audio
    // mode it tinted fixed colours, e.g. a green white)
    const bool zoneOn = cfg_.currentMode == MODE_CAPTURE;
    for (int i = 0; i < 4; ++i)
        for (int c = 0; c < 3; ++c) s.zoneGain[i][c] = zoneOn ? cfg_.zoneGain[i][c] : 100;
    if (!magicLinkDev_.empty()) s.device = magicLinkDev_;
    s.btAddr = cfg_.magicLinkAddr;
    s.wifi = cfg_.magicLinkStartupMode == 1;
    if (cfg_.wledEnabled) {
        s.hold = true; // WLED output: MagicLink port kept closed (Bluetooth free, no reconnection attempts)
    } else if (linkSearchWanted()) {
        // No known address: the device being tried, or the port kept closed (scan, between two rounds)
        s.btAddr = linkFinder_.target();
        s.hold = s.btAddr.empty();
        if (!linkSearchTimer_.isActive()) linkSearchTimer_.start();
    } else if (linkSearchTimer_.isActive()) {
        linkSearchTimer_.stop();
        linkFinder_.reset();
    }
    // Hardware smoothing: profile + offset per sub-mode
    static constexpr int extra[6] = {0, 3, 10, 3, 6, 0};
    const int sub = std::max(1, std::min(5, cfg_.captureMode));
    const int base = sub == 5 ? cfg_.userSmoothing : cfg_.generalSmoothing + extra[sub];
    s.smoothing = uint8_t(std::max(0, std::min(0x31, base)));
    // The MagicLink sends its tables to the controller at each configure(): only when they change (a mode,
    // Hue or profile setting does not touch the strip)
    std::vector<int> sig{int(s.layout.left), int(s.layout.top), int(s.layout.right), int(s.layout.bottom), int(s.layout.offset),
                         int(s.layout.halving), s.layout.rgbw, s.luts.overall, s.colorCurve, s.want24bit, s.smoothing, s.wifi};
    sig.reserve(sig.size() + 6 + 16);
    for (int i = 0; i < 3; ++i) { sig.push_back(s.luts.gamma[i]); sig.push_back(s.luts.limit[i]); }
    sig.push_back(s.luts.kelvin);
    for (int i = 0; i < 4; ++i) {
        sig.push_back(s.luts.side[i]);
        for (int c = 0; c < 3; ++c) sig.push_back(s.zoneGain[i][c]);
    }
    const std::string sigText = s.device + '|' + s.btAddr + (s.hold ? "|hold" : "");
    if (sig != linkSig_ || sigText != linkSigText_) {
        linkSig_.swap(sig);
        linkSigText_ = sigText;
        link_->configure(s);
    }
    // WLED output: same tables as the MagicLink; cheap (tables only), done at every applyConfig
    Wled::Setup w;
    w.enabled = cfg_.wledEnabled;
    w.addr = cfg_.wledAddr;
    w.layout = s.layout;
    w.luts = s.luts;
    w.luts.kelvin = cfg_.wledWhiteK; // the WLED strip has its own LEDs: its own white
    w.luts.tint = cfg_.wledTint;
    for (int c = 0; c < 3; ++c) w.luts.gain[c] = cfg_.wledGain[c];
    for (int i = 0; i < 4; ++i)
        for (int c = 0; c < 3; ++c) w.zoneGain[i][c] = s.zoneGain[i][c];
    w.hold = float(cfg_.wledHold) / 100.f;
    wled_->configure(w);
    if (!cfg_.wledEnabled) wledSeenLeds_ = 0;
    updateHueDriving(); // hueEnabled/mode ont pu changer
}

// WLED knows its strip length (LED preferences): a NEW count (first answer since enabled / the box started,
// or changed in WLED) is adopted and distributed over the sides, like the MagicLink's; the same count seen
// again changes nothing, so a layout set by hand in the remote stays until WLED's count changes.
void App::adoptWledLedCount(int leds)
{
    if (!cfg_.wledEnabled || leds == wledSeenLeds_) return;
    wledSeenLeds_ = leds;
    const int total = rp::ledTotal(cfg_);
    if (leds <= 0 || leds == total || leds > int(rp::WLED_MAX_LEDS)) return;
    if (!rp::autoDistributeLeds(cfg_, leds, cfg_.cOffsetLED > 0)) return;
    logw("WLED: strip with %d LEDs (setting: %d): count adopted and saved, left %d top %d right %d bottom %d, offset %d",
         leds, total, cfg_.cLeftLED, cfg_.cTopLED, cfg_.cRightLED, cfg_.cBottomLED, cfg_.cOffsetLED);
    saveTimer_.start();
    applyConfig();
}

// Hue sync drives the lights only in capture mode, with a moving picture and the camera ready. On change,
// Hue::setDriving triggers the snapshot (first time) or the restore of the lights.
void App::updateHueDriving()
{
    const bool driving = cfg_.hueEnabled && cfg_.currentMode == MODE_CAPTURE && engine_->contentActive() &&
                         engine_->cameraOk() && !engine_->searching();
    if (driving == hueDriving_) return;
    hueDriving_ = driving;
    hue_->setDriving(driving);
}

// Search for the strip controller: only over Bluetooth (rfcomm), when no address is known (new box, erased
// settings file). An address entered by hand (MAGIC_LINK_ADDR) ends it.
bool App::linkSearchWanted() const
{
    return !cfg_.wledEnabled && cfg_.magicLinkAddr.empty() && cfg_.magicLinkStartupMode != 1 &&
           (magicLinkDev_.empty() || magicLinkDev_.compare(0, 11, "/dev/rfcomm") == 0);
}

void App::linkSearchTick()
{
    if (!linkSearchWanted()) {
        linkSearchTimer_.stop();
        return;
    }
    switch (linkFinder_.next(nowMs())) {
    case btf::Finder::Action::Scan:
        logi("MagicLink: no strip controller address, scanning nearby Bluetooth devices");
        sys::scanBluetooth([this, alive = std::weak_ptr<bool>(alive_)](const std::string &out) {
            if (!alive.lock()) return;
            const std::vector<std::string> found = btf::parseScan(out);
            logi("MagicLink: %zu Bluetooth device(s) nearby", found.size());
            linkFinder_.scanned(nowMs(), found);
        });
        break;
    case btf::Finder::Action::Target:
        if (!linkFinder_.target().empty()) logi("MagicLink: trying %s (does it send a status frame?)", linkFinder_.target().c_str());
        else logi("MagicLink: strip controller not found, new scan in at most %d s", int(btf::Finder::RESCAN_MS / 1000));
        applyConfig();
        break;
    case btf::Finder::Action::None:
        break;
    }
}

// A device sent a valid status frame ("04 CA") while no address was known: it is the controller. Its address
// is saved; the link already open stays as it is (same address).
void App::adoptLinkAddr(const std::string &btAddr)
{
    if (!linkSearchWanted()) return;
    const std::string a = btf::normalizeAddr(btAddr);
    if (a.empty()) return;
    cfg_.magicLinkAddr = a;
    logw("MagicLink: strip controller found at %s, address saved", a.c_str());
    linkFinder_.reset();
    saveTimer_.start();
    applyConfig();
}

// Microphone: opened when entering audio mode; if missing, at most one new attempt every 30 s (applyConfig
// is called at every setting: no burst of ALSA opens)
void App::adoptLinkLedCount(int firmware, int hwLeds)
{
    const int total = std::max(0, cfg_.cLeftLED) + std::max(0, cfg_.cTopLED) + std::max(0, cfg_.cRightLED) +
                      std::max(0, cfg_.cBottomLED);
    int count = hwLeds;
    if (firmware < 9 && total > 255) {
        // fw < 9: the controller only announces the low byte of the LED count -> ambiguous beyond 255
        if ((total & 0xFF) != hwLeds)
            logw("MagicLink: %d LEDs announced (low byte) for %d configured: ambiguous beyond 255, setting kept", hwLeds, total);
        return;
    }
    if (firmware >= 9 && hwLeds >= 255) count = hwLeds + 1; // the status adds 0xFF, not 0x100 (ml::parseStatus)
    if (count <= 0 || count == total || count > int(ml::MAX_LEDS)) return;
    // Strip start: middle of the bottom if an offset was set (same convention as the remote)
    if (!rp::autoDistributeLeds(cfg_, count, cfg_.cOffsetLED > 0)) return;
    logw("MagicLink: strip with %d LEDs (setting: %d): count adopted and saved, left %d top %d right %d bottom %d, offset %d",
         count, total, cfg_.cLeftLED, cfg_.cTopLED, cfg_.cRightLED, cfg_.cBottomLED, cfg_.cOffsetLED);
    saveTimer_.start();
    applyConfig();
}

void App::applyAudio()
{
    const bool want = cfg_.currentMode == MODE_AUDIO;
    if (!want) {
        audio_->setActive(false);
        audioWanted_ = false;
        return;
    }
    if (audioWanted_ && audioTry_ >= 0 && nowMs() - audioTry_ <= 30000) return; // already open, or recent attempt
    audioWanted_ = true;
    audioTry_ = nowMs();
    audio_->setActive(true); // no effect if the microphone is already open
}

void App::applyMoodAutoOff()
{
    if (cfg_.currentMode != MODE_MOOD) {
        moodOffTimer_.stop();
        moodOffArmed_ = -1;
        return;
    }
    const int armed = cfg_.moodAutoOff ? 1 : 0;
    if (armed == moodOffArmed_ && moodOffTimer_.isActive()) return;
    moodOffArmed_ = armed;
    moodOffTimer_.start((cfg_.moodAutoOff ? 180 : 24 * 60) * 60 * 1000);
}

void App::saveNow()
{
    if (saveTimer_.isActive()) saveTimer_.stop();
    store::save(path_, cfg_);
}

// Front LED: green = running; red = problem (camera or MagicLink missing), blinking during IR learning,
// short flash at each IR code received.
void App::ledTick()
{
    ledPhase_ = !ledPhase_;
    updateLeds();
}

void App::updateLeds()
{
    const bool stripOk = cfg_.wledEnabled ? wled_->info().online : link_->connected();
    const bool issue = !engine_->cameraOk() || (!stripOk && cfg_.currentMode != MODE_OFF);
    bool red = issue;
    if (irProgramming_) red = ledPhase_;
    if (nowMs() < irFlashUntil_) red = !red;
    if (int(red) != ledRed_) {
        sys::setLed("red_led", red); // sysfs write only when the state changes
        ledRed_ = red;
    }
    const int period = irProgramming_ ? LED_BLINK_MS : LED_PERIOD_MS;
    if (ledTimer_.isActive() && ledTimer_.interval() != period) ledTimer_.start(period);
}

void App::setMode(int mode)
{
    if (mode < MODE_CAPTURE || mode > MODE_OFF || mode == cfg_.currentMode) return;
    if (mode == MODE_OFF) cfg_.preprevMode = cfg_.currentMode; // mode restored when switched on again
    cfg_.prevMode = cfg_.currentMode;
    cfg_.currentMode = mode;
}

void App::nextSubmode()
{
    if (cfg_.currentMode != MODE_MOOD && cfg_.currentMode != MODE_AUDIO) return; // capture: a single style
    int *sub = cfg_.currentMode == MODE_MOOD ? &cfg_.moodMode : &cfg_.audioMode;
    *sub = *sub >= 5 ? 1 : *sub + 1;
}

// IR remote: learning in 6 presses, then 3 actions
void App::onIr(int code)
{
    // Short flash of the red LED: on (or off) right away, restored after 150 ms
    irFlashUntil_ = nowMs() + IR_FLASH_MS;
    updateLeds();
    loop_->cancel(irFlashTimer_);
    irFlashTimer_ = loop_->after(IR_FLASH_MS + 10, [this]() { updateLeds(); });
    if (irProgramming_) {
        // Learning order: presses left 6..1 -> mode, mode 2, sub-mode, sub-mode 2, off, off 2
        const std::array<int *, 6> slot{{&cfg_.irDisable2, &cfg_.irDisable, &cfg_.irChangeSubmode2, &cfg_.irChangeSubmode,
                                         &cfg_.irChangeMode2, &cfg_.irChangeMode}};
        // A code already learnt during this sequence is ignored
        for (size_t i = size_t(irProgramming_); i < slot.size(); ++i)
            if (*slot[i] == code) {
                logi("IR: code %d already used", code);
                return;
            }
        *slot[size_t(irProgramming_ - 1)] = code;
        logi("IR : appris %d/6 (code %d)", 7 - irProgramming_, code);
        engine_->flash(1);
        if (--irProgramming_) {
            irTimer_.start();
        } else {
            irTimer_.stop();
            engine_->flash(3);
            logi("IR: learning finished");
        }
        saveTimer_.start(); // IR codes: nothing to send to the modules
        return;
    }
    if (code == 0) return;
    if (code == cfg_.irChangeMode || code == cfg_.irChangeMode2) {
        static constexpr int next[5] = {MODE_CAPTURE, MODE_MOOD, MODE_AUDIO, MODE_CAPTURE, MODE_CAPTURE};
        setMode(cfg_.currentMode == MODE_OFF ? cfg_.preprevMode : next[std::max(0, std::min(4, cfg_.currentMode))]);
        logi("IR: mode %d", cfg_.currentMode);
    } else if (code == cfg_.irChangeSubmode || code == cfg_.irChangeSubmode2) {
        if (cfg_.currentMode == MODE_OFF) setMode(cfg_.preprevMode);
        else nextSubmode();
        logi("IR: next sub-mode");
    } else if (code == cfg_.irDisable || code == cfg_.irDisable2) {
        setMode(cfg_.currentMode == MODE_OFF ? cfg_.preprevMode : int(MODE_OFF));
        logi("IR: %s", cfg_.currentMode == MODE_OFF ? "off" : "on again");
    } else {
        return;
    }
    applyConfig();
    saveTimer_.start();
}

void App::onScreen(const ScreenResult &r)
{
    if (r.ok) {
        cfg_.screenTrackA = r.corners[0];
        cfg_.screenTrackB = r.corners[1];
        cfg_.screenTrackC = r.corners[2];
        cfg_.screenTrackD = r.corners[3];
        cfg_.screenCalibrationState = 3;
    } else {
        cfg_.screenCalibrationState = 2;
    }
    applyConfig();
    saveTimer_.start();
}

void App::readUdp(const char *data, size_t n, const core::Addr &from)
{
    // One datagram = one command normally, several stuck together accepted
    std::string buf(data, n);
    const Reply reply = [this, from](const std::string &out) {
        if (!udp_.sendTo(out, from)) logw("UDP answer not sent (%u bytes)", unsigned(out.size()));
    };
    for (const std::string &c : rp::splitStream(buf, true)) handle(c, reply);
}

// TCP: byte stream. Commands may arrive split or stuck together: split on the "AmbiVision" prefix; an
// uncertain end of command is processed after 50 ms of silence.
void App::newTcp(core::TcpConn::Ptr s)
{
    // Too many clients (dead connections of a phone that left...): the oldest one is disconnected
    if (clients_.size() >= MAX_TCP_CLIENTS) {
        logw("TCP: too many clients, disconnecting the oldest one");
        dropClient(clients_.front().get());
    }
    clients_.push_back(std::make_unique<TcpClient>());
    TcpClient *c = clients_.back().get();
    c->sock = s;
    const int one = 1; // KeepAliveOption
    setsockopt(s->fd(), SOL_SOCKET, SO_KEEPALIVE, &one, sizeof one);
    c->idle.setLoop(loop_);
    c->idle.setSingleShot(true);
    c->idleMs = TCP_IDLE_MS;
    c->idle.setCallback([this, c]() { readTcp(c, nullptr, 0, true); });
    s->onData([this, c](const char *d, size_t n) { readTcp(c, d, n, false); });
    // Client gone: its state is freed (after the current callback)
    s->onClosed([this, c](const std::string &) {
        loop_->post([this, c, alive = std::weak_ptr<bool>(alive_)]() {
            if (alive.lock()) dropClient(c);
        });
    });
}

// Test pattern page (mire.h): one request per connection, answered then closed. A few connections at most (the
// projector polls every 500 ms): beyond that the oldest one is dropped.
void App::newMireHttp(core::TcpConn::Ptr s)
{
    if (mireConns_.size() >= 8) dropMireConn(mireConns_.front().get());
    mireConns_.push_back(std::make_unique<MireConn>());
    MireConn *c = mireConns_.back().get();
    c->sock = s;
    s->onData([this, c](const char *d, size_t n) {
        if (!c->sock) return;
        c->buf.append(d, n);
        mire::State st;
        st.colour = mireColour_;
        st.seq = mireSeq_;
        st.want = mireWant_.current(nowMs());
        st.scan = nowMs() < castScanUntil_;
        st.deviceSet = castDeviceSet_;
        st.device = castDevice_;
        const std::string r = mire::respond(c->buf, st);
        if (r.empty()) return;
        c->sock->onData(nullptr);
        c->sock->write(r);
        c->sock->closeAfterWrite();
    });
    s->onClosed([this, c](const std::string &) {
        loop_->post([this, c, alive = std::weak_ptr<bool>(alive_)]() {
            if (alive.lock()) dropMireConn(c);
        });
    });
}

void App::dropMireConn(MireConn *c)
{
    const auto it = std::find_if(mireConns_.begin(), mireConns_.end(), [c](const std::unique_ptr<MireConn> &p) { return p.get() == c; });
    if (it == mireConns_.end()) return;
    if (c->sock) {
        c->sock->onData(nullptr);
        c->sock->onClosed(nullptr);
        c->sock->close();
    }
    mireConns_.erase(it);
}

// Client forcibly disconnected (or gone): no callback of its socket may reach its state any more
void App::dropClient(TcpClient *c)
{
    const auto it = std::find_if(clients_.begin(), clients_.end(), [c](const std::unique_ptr<TcpClient> &p) { return p.get() == c; });
    if (it == clients_.end()) return; // already freed
    if (c->sock) {
        c->sock->onData(nullptr);
        c->sock->onClosed(nullptr);
        c->sock->close();
    }
    clients_.erase(it);
}

void App::readTcp(TcpClient *c, const char *data, size_t n, bool flush)
{
    core::TcpConn::Ptr s = c->sock;
    if (!s || !s->isOpen()) return;
    std::string &buf = c->buf;
    if (n) buf.append(data, n);
    const std::vector<std::string> cmds = rp::splitStream(buf, flush);
    // 50 ms of silence: probable end of command; an obviously truncated command waits 2 more seconds,
    // then is abandoned
    core::Timer &idle = c->idle;
    if (buf.empty()) {
        idle.stop();
        c->idleMs = TCP_IDLE_MS;
    } else if (flush && c->idleMs > TCP_IDLE_MS) {
        logw("TCP: incomplete command abandoned (%u bytes)", unsigned(buf.size()));
        buf.clear();
        c->idleMs = TCP_IDLE_MS;
    } else {
        c->idleMs = flush ? TCP_INCOMPLETE_MS : TCP_IDLE_MS;
        idle.start(c->idleMs);
    }
    if (cmds.empty()) return;
    std::weak_ptr<core::TcpConn> guard(s);
    const Reply reply = [guard](const std::string &out) {
        const core::TcpConn::Ptr g = guard.lock();
        if (!g || !g->isOpen()) return;
        if (g->pendingWrite() > MAX_TCP_BACKLOG) {
            logw("TCP: client no longer reading, disconnected");
            g->close();
            return;
        }
        g->write(out);
    };
    for (const std::string &cmd : cmds) handle(cmd, reply);
}

void App::sendCalibResult(const Reply &reply)
{
    std::string out = rp::calibResult(cfg_);
    if (const auto jpg = engine_->lastPhoto()) {
        out.reserve(out.size() + 5 + jpg->size());
        out += "IMAGE";
        out += *jpg;
    }
    reply(out);
}

void App::onPhoto()
{
    std::vector<Reply> waiters;
    waiters.swap(photoWaiters_);
    for (const Reply &r : waiters) sendCalibResult(r);
}

// SEND_DUMP_FILES: log in chunks "LOG_DUMP_FILE=[position/size]" + text
void App::sendLogs(const Reply &reply)
{
    const std::string path = sys::env("AMBI_LOG");
    FILE *f = path.empty() ? nullptr : std::fopen(path.c_str(), "rbe");
    if (!f) {
        reply("AmbiVisionLOG_DUMP_FILE=[0/0]\n");
        return;
    }
    std::fseek(f, 0, SEEK_END);
    const long size = std::ftell(f);
    const long start = std::max<long>(0, size - 512 * 1024); // the last 512 KB
    std::fseek(f, start, SEEK_SET);
    std::string chunk(32 * 1024, '\0');
    for (long pos = start; pos < size;) {
        const size_t got = std::fread(&chunk[0], 1, chunk.size(), f);
        if (got == 0) break;
        reply("AmbiVisionLOG_DUMP_FILE=[" + std::to_string(pos) + "/" + std::to_string(size) + "]\n" + chunk.substr(0, got));
        pos += long(got);
    }
    std::fclose(f);
}

// SSH_PASSWORD={new} (first setting, marker runtime/.ssh_password_set missing) or SSH_PASSWORD={new}{old}
// (afterwards): passed to the root script on standard input, which checks the old one against /etc/shadow.
// One change at a time; 3 failures (old missing or wrong, script failure) -> every SSH_PASSWORD refused for
// 5 min. Only a marker (without the secret) tells that a password was chosen (SSH_PASSWORD_SET). Copies of
// the secret are wiped on a best-effort basis: others remain in freed memory (network buffers, command
// splitting strings, process buffer).
void App::changeSshPassword(rp::Changes &ch)
{
    std::string pw, old;
    pw.swap(ch.sshPasswordValue);
    old.swap(ch.sshPasswordOld);
    const auto wipe = [&pw, &old]() {
        std::fill(pw.begin(), pw.end(), '\0');
        std::fill(old.begin(), old.end(), '\0');
    };
    const int64_t now = nowMs();
    // Result for the remote (SSH_PASSWORD_RESULT): a counter so that it knows its own request was handled
    const auto result = [this](int code) { ++sshSeq_; sshCode_ = code; };
    if (sshGuard_.blocked(now)) {
        logw("SSH: SSH_PASSWORD refused (too many failures, new attempt possible 5 min after the last lock)");
        result(7);
    } else if (sshPasswordBusy_) {
        logw("SSH: change already in progress, SSH_PASSWORD refused");
        result(9);
    } else if (sshPasswordSet_ && old.empty()) {
        sshGuard_.failed(now);
        logw("SSH: SSH_PASSWORD refused: a password is already set, {new}{old} format required");
        result(8);
    } else {
        sshPasswordBusy_ = true;
        std::weak_ptr<bool> alive = alive_;
        sys::setSshPassword(pw, old, [this, alive](int code) {
            const auto a = alive.lock();
            if (!a || !*a) return;
            sshPasswordBusy_ = false;
            ++sshSeq_;
            sshCode_ = code;
            if (code != 0) {
                sshGuard_.failed(nowMs());
                return;
            }
            sshGuard_.succeeded();
            sys::writeFile(sshPasswordMarker(), "1\n");
            sshPasswordSet_ = true;
        });
    }
    wipe();
}

void App::handle(const std::string &command, const Reply &reply)
{
    rp::Command cmd = rp::parse(command);
    if (cmd.type == rp::Cmd::None) return;
    if (ambilog::debug()) logCommand(cmd);
    bool changed = false, restartLink = false;
    switch (cmd.type) {
    case rp::Cmd::None:
        return;
    case rp::Cmd::Ping: {
        const int64_t now = nowMs();
        if (wifiChecked_ < 0 || now - wifiChecked_ > 30000) {
            // Async: the name will be used by the next answer
            wifiChecked_ = now;
            std::weak_ptr<bool> alive = alive_;
            sys::wifiName([this, alive](const std::string &name) {
                const auto a = alive.lock();
                if (a && *a) wifi_ = name;
            });
            sys::timeInfo([this, alive](const std::string &tz, bool ntp) {
                const auto a = alive.lock();
                if (a && *a) { timezone_ = tz; ntpSynced_ = ntp; }
            });
        }
        reply(rp::pingReply(name_, cfg_.magicLinkID, link_->firmware(), link_->connected()));
        return;
    }
    case rp::Cmd::GetAll:
        reply(rp::settingsFrame(cfg_, runtime()));
        return;
    case rp::Cmd::Mode:
        setMode(cmd.arg);
        changed = true;
        break;
    case rp::Cmd::Submode:
        if (cmd.arg >= 1 && cmd.arg <= 5) {
            if (cfg_.currentMode == MODE_MOOD) cfg_.moodMode = cmd.arg;
            else if (cfg_.currentMode == MODE_AUDIO) cfg_.audioMode = cmd.arg;
            else break; // capture styles are folded into the profile (fx::foldCaptureStyle)
            changed = true;
        }
        break;
    case rp::Cmd::Color:
        cfg_.currentMoodColorR = std::max(0, std::min(255, cmd.r));
        cfg_.currentMoodColorG = std::max(0, std::min(255, cmd.g));
        cfg_.currentMoodColorB = std::max(0, std::min(255, cmd.b));
        changed = true;
        break;
    case rp::Cmd::Blink:
        hue_->blink(cmd.arg);
        break;
    case rp::Cmd::Calib:
        if (cmd.arg == 1) {
            // 81: screen search by the device (~10 s); the app reads SCREEN_CALIB_STATE back
            cfg_.screenCalibrationState = 1;
            engine_->startScreenSearch();
        } else {
            // 82/83: colour wizard, never implemented by the original firmware ("Not supported yet")
            logi("calibration %d: not supported (colour calibration: web remote)", cmd.arg);
        }
        break;
    case rp::Cmd::CalibResult:
        if (!engine_->lastPhoto() && engine_->cameraOk()) {
            photoWaiters_.push_back(reply);
            engine_->requestPhoto();
            loop_->cancel(photoTimeout_);
            photoTimeout_ = loop_->after(1500, [this]() { onPhoto(); }); // without a picture: answer without a photo
        } else {
            sendCalibResult(reply);
        }
        return;
    case rp::Cmd::UpdateFirmware:
        updater_->check(true);
        break;
    case rp::Cmd::SetDefault:
        factoryReset();
        break;
    case rp::Cmd::Settings: {
        rp::Changes ch = rp::apply(cmd.settings, cfg_);
        if (ch.sshPassword) changeSshPassword(ch);
        for (const std::string &k : ch.ignored) logi("setting ignored: %s", k.c_str());
        if (ch.updateCameraView) engine_->requestPhoto(); // photo taken in the background, returned by "9"
        if (ch.wledScan) wled_->scan();
        if (ch.mire >= 0) { mireColour_ = ch.mire; ++mireSeq_; }
        if (ch.mireWant == 2) mireWant_.renew(nowMs());
        else if (ch.mireWant >= 0) mireWant_.set(ch.mireWant == 1, nowMs());
        if (ch.castScan) castScanUntil_ = nowMs() + 3000; // read every second by the web remote
        if (ch.castDeviceSet) { castDeviceSet_ = true; castDevice_ = ch.castDevice; }
        if (ch.calibrate) { // camera | cancel | undo | hold | release (outside any(): nothing to save)
            if (ch.calibName == "hold" || ch.calibName == "release") engine_->holdCalibration(ch.calibName == "hold");
            else if (ch.calibName == "exposure" || ch.calibName == "screen" || ch.calibName == "lens" || ch.calibName == "colours") engine_->startJob(ch.calibName);
            else if (ch.calibName == "continue") engine_->continueJob();
            else {
                if (ch.calibName == "cancel") engine_->cancelJob();
                engine_->startCalibration(ch.calibName);
            }
        }
        if (ch.factoryReset) { // nothing else of this command matters: the box restarts
            factoryReset();
            reply("AmbiVisionOk\n");
            return;
        }
        if (ch.network) joinWifi(ch.ssid, ch.password);
        if (ch.sealedNetwork) {
            std::string ssid, pw;
            if (seal::open(sealPriv_, sealPub_, ch.sealedPub, ch.sealedIv, ch.sealedData, ssid, pw)) {
                logi("Wi-Fi: sealed credentials received for \"%s\"", ssid.c_str());
                joinWifi(ssid, pw);
            } else {
                logw("Wi-Fi: sealed credentials refused (other device key, or damaged)");
            }
            std::fill(pw.begin(), pw.end(), '\0');
        }
        if (!ch.timezone.empty()) { sys::setTimezone(ch.timezone); timezone_ = ch.timezone; }
        if (!ch.date.empty()) sys::setDateTime(ch.date, ch.clock);
        if (ch.debugLog) debugNow_ = false; // explicit choice: replaces a previous DEBUG_OUTPUTS_ON_NOW
        if (ch.debugOutputs) {
            sys::enableDebugAccess();
            debugNow_ = true; // detailed log until restart (not saved)
        }
        if (ch.updateFirmware) updater_->check(true);
        restartLink = ch.restartMagicLink;
        if (ch.programRemote) {
            irProgramming_ = 6;
            irTimer_.start();
            updateLeds(); // blink right away
            engine_->flash(2);
            logi("IR: learning — press in order: mode (×2), sub-mode (×2), off (×2)");
        }
        if (ch.sendDumpFiles) sendLogs(reply);
        changed = ch.any(); // ignored keys or SSH password alone: nothing to save
        break;
    }
    }
    if (changed) {
        applyConfig();
        saveTimer_.start();
    }
    // RESTART_MAGIC_LINK_POSITION: reopen AFTER applyConfig (the new configuration is already sent).
    // MAGIC_LINK_WIFI / ADDR do not need it: configure() reopens the link.
    if (restartLink) link_->reconnect();
    static const std::string ok = "AmbiVisionOk\n";
    reply(ok);
}

// Debug mode: command received (keys only: no value, SSH_PASSWORD must not appear)
void App::logCommand(const rp::Command &cmd) const
{
    switch (cmd.type) {
    case rp::Cmd::Ping: return; // presence polled every second by the remote: not interesting
    case rp::Cmd::Settings: {
        std::string keys;
        for (const rp::Entry &e : cmd.settings) {
            if (keys.size() > 200) { keys += " …"; break; }
            keys += ' ';
            keys += e.key;
        }
        logd("command 4:%s", keys.c_str());
        return;
    }
    case rp::Cmd::Color: logd("command 1: colour %d %d %d", cmd.r, cmd.g, cmd.b); return;
    case rp::Cmd::Blink: logd("command 0: blink Hue light %d", cmd.arg); return;
    case rp::Cmd::Mode: logd("command 2: mode %d", cmd.arg); return;
    case rp::Cmd::Submode: logd("command 3: sub-mode %d", cmd.arg); return;
    case rp::Cmd::GetAll: logd("command 5"); return;
    case rp::Cmd::UpdateFirmware: logd("command 6"); return;
    case rp::Cmd::SetDefault: logd("command 7"); return;
    case rp::Cmd::Calib: logd("command 8%d", cmd.arg); return;
    case rp::Cmd::CalibResult: logd("command 9"); return;
    case rp::Cmd::None: return;
    }
}
