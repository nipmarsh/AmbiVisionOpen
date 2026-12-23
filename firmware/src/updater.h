// Firmware update. Installation: a new binary /home/lufa/runtime/ambivision_<n>; the start script always
// launches the most recent one.
//
// Source: <UPDATE_URL>/latest.json
//   {"build": 101, "version": "37L", "file": "ambivision_101", "sha256": "<hex>"}
// plus <UPDATE_URL>/<file> and <UPDATE_URL>/<file>.sig (RSA-SHA256 signature of the binary).
// Optional "matter": {"file": "ambi-matter_<build>.mjs", "sha256": "<hex>"}: the Matter bridge of the same build
// (integrations/matter), signed the same way and installed next to the binary (its service runs the newest).
// Optional "web": {"file": "ambi-web_<build>.mjs", "sha256": "<hex>"}: the remote served by the box (tools/build-web.sh),
// same rules, except that a file the source does not have (404) is skipped: desktop apps up to 1.1.2 pass on the
// latest.json of a .ambi file but not this file.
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
#include <vector>

class Updater {
public:
    static constexpr int BUILD = 166;                // number of this build (ambivision_<BUILD>)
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
    struct Extra {                                // JavaScript file that goes with the binary
        std::string prefix, file, sha, label;     // "ambi-matter_", "ambi-matter_<n>.mjs", hex, for the messages
        bool optional = false;                    // skipped when the source does not have it (404)
    };
    struct Staged {                               // downloaded and verified, not installed yet
        std::string tmp;
        std::string file;
        std::string prefix;                       // empty for the binary
    };
    void install(const std::vector<Staged> &staged, int build);
    void download(const std::string &file, const std::string &sha, int build, const std::vector<Extra> &extras);
    void fetchExtras(const std::vector<Extra> &extras, size_t i, int build, const std::vector<Staged> &staged);
    void fetchSigned(const std::string &file, const std::string &sha, size_t maxBytes, int build, const std::vector<Staged> &staged,
                     std::function<void(const std::string &)> done, std::function<void()> missing = {});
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
