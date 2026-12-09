// Firmware update. Installation: a new binary /home/lufa/runtime/ambivision_<n>; the start script always
// launches the most recent one.
//
// Source: <UPDATE_URL>/latest.json
//   {"build": 101, "version": "37L", "file": "ambivision_101", "sha256": "<hex>"}
// plus <UPDATE_URL>/<file> and <UPDATE_URL>/<file>.sig (RSA-SHA256 signature of the binary).
// Optional "matter": {"file": "ambi-matter_<build>.mjs", "sha256": "<hex>"}: the Matter bridge of the same build
// (integrations/matter), signed the same way and installed next to the binary (its service runs the newest).
// The signature is checked with runtime/update_pub.pem (openssl): without a key, nothing is installed.
//
// Rollback (pure logic: rp::BootState, tested): runtime/.boot_<n> keeps the number of consecutive failed
// boots and whether the current boot is "in progress". A boot succeeds once App::start succeeded (sockets
// open, threads started) and the program has been running for 20 s (bootSucceeded); a clean stop (SIGTERM,
// reboot, restart after an update) does not count (bootCleanExit). Only a previous boot left "in progress"
// (crash, hang, power cut within 20 s) is counted; at the 3rd one the binary renames itself
// bad_ambivision_<n> and exits: the start script then launches the previous version.
#pragma once
#include "core/http.h"
#include "core/loop.h"
#include <functional>
#include <string>

class Updater {
public:
    static constexpr int BUILD = 133;                // number of this build (ambivision_<BUILD>)
    explicit Updater(core::Loop *loop = nullptr);
    ~Updater();
    Updater(const Updater &) = delete;
    Updater &operator=(const Updater &) = delete;
    static bool bootGuard();                      // call at start-up; false = exit
    static void bootSucceeded();                  // App::start succeeded + 20 s running
    static void bootCleanExit();                  // clean end of the event loop
    static constexpr int BOOT_OK_DELAY_MS = 20000;
    void setSource(const std::string &url, bool automatic);
    void check(bool install);                     // install = install when newer
    const std::string &state() const { return state_; }
    static std::string runtimeDir();
    // New version installed (restart to be done by the caller)
    void onRestartRequested(std::function<void()> f) { restartRequested_ = std::move(f); }

private:
    void install(const std::string &tmp, const std::string &file, int build, const std::string &mtmp, const std::string &mfile);
    void download(const std::string &file, const std::string &sha, int build, const std::string &mfile, const std::string &msha);
    void fetchSigned(const std::string &file, const std::string &sha, size_t maxBytes, int build, const std::string &alsoRemove,
                     std::function<void(const std::string &)> done);
    void fail(const std::string &why);
    core::Loop *loop_;
    core::http::Handle req_;                      // request in progress (abandoned on destruction)
    std::string url_;
    std::string state_;
    core::Timer periodic_;
    core::Loop::TimerId first_ = 0;
    bool busy_ = false;
    std::function<void()> restartRequested_;
    std::shared_ptr<bool> alive_ = std::make_shared<bool>(true); // deferred callbacks after destruction
};
