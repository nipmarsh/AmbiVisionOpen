#include "updater.h"
#include "core/json.h"
#include "core/sha256.h"
#include "log.h"
#include "remote_proto.h"
#include "system.h"
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <tuple>
#include <vector>
#include <sys/stat.h>
#include <unistd.h>

constexpr size_t MAX_BINARY = 64 * 1024 * 1024;   // binary refused beyond (H3 memory: 512 MB)
constexpr size_t MAX_BRIDGE = 32 * 1024 * 1024;   // Matter bridge, web remote (one JavaScript file each, ~6 MB at most)
constexpr int JSON_TIMEOUT = 20000, BINARY_TIMEOUT = 300000;

// Data on the medium before the rename (sys::fsyncPath): otherwise a power cut right after installation could
// leave an empty or truncated ambivision_<n>, which the start script would launch in a loop without bootGuard
// ever running (device stuck).
static void syncDir(const std::string &dir) { sys::fsyncPath(dir, true); }

// Error of a response (transport, or HTTP status outside 2xx)
static std::string httpError(const core::http::Response &r)
{
    if (!r.error.empty()) return r.error;
    if (r.status < 200 || r.status >= 300) return "HTTP " + std::to_string(r.status);
    return {};
}

std::string Updater::runtimeDir()
{
    const std::string env = sys::env("AMBI_RUNTIME");
    return env.empty() ? std::string("/home/lufa/runtime") : env;
}

// Rollback state; disabled outside an installation (test run from another folder)
static bool g_bootActive = false;
static rp::BootState g_boot;

static std::string bootFile() { return Updater::runtimeDir() + "/.boot_" + std::to_string(Updater::BUILD); }

// Written to the medium (fsync): the state must survive a power cut, that is what it counts
static void writeBootState(const rp::BootState &s) { sys::writeFile(bootFile(), rp::formatBootState(s), true); }

bool Updater::bootGuard()
{
    const std::string self = sys::executablePath();
    const std::string prefix = runtimeDir() + '/';
    if (self.compare(0, prefix.size(), prefix) != 0) return true; // essai hors installation
    std::string prevText;
    rp::BootState prev;
    if (sys::readFile(bootFile(), prevText, 256)) prev = rp::parseBootState(prevText);
    bool reject = false;
    g_boot = rp::bootStarted(prev, reject);
    if (reject) {
        const std::string bad = runtimeDir() + "/bad_ambivision_" + std::to_string(BUILD);
        std::remove(bad.c_str());
        if (std::rename(self.c_str(), bad.c_str()) != 0) {
            // Cannot set the binary aside: restarting it in a loop would not help
            logw("update: cannot rename %s", self.c_str());
        }
        std::remove(bootFile().c_str());
        syncDir(runtimeDir());
        loge("update: %d failed boots in a row, build %d set aside (%s) — back to the previous one", g_boot.fails, BUILD,
             bad.c_str());
        return false;
    }
    if (g_boot.fails > 0) logw("update: %d previous boot(s) interrupted before completing", g_boot.fails);
    g_bootActive = true;
    writeBootState(g_boot);
    return true;
}

void Updater::bootSucceeded()
{
    if (!g_bootActive || (!g_boot.pending && g_boot.fails == 0)) return;
    g_boot = rp::bootSucceeded();
    writeBootState(g_boot);
}

void Updater::bootCleanExit()
{
    if (!g_bootActive || !g_boot.pending) return;
    g_boot = rp::bootCleanExit(g_boot);
    writeBootState(g_boot);
}

Updater::Updater(core::Loop *loop) : loop_(loop ? loop : core::Loop::current()), periodic_(loop_)
{
    // Result of the last installation, left by install() before the restart: told once to the remote
    const std::string marker = runtimeDir() + "/.updated_to";
    std::string prev;
    if (sys::readFile(marker, prev)) {
        const int want = std::atoi(prev.c_str());
        if (want == BUILD) state_ = "updated to build " + std::to_string(BUILD);
        else if (want > 0) state_ = "build " + std::to_string(want) + " did not start, back to build " + std::to_string(BUILD);
        std::remove(marker.c_str());
    }
    periodic_.setInterval(6 * 3600 * 1000);
    periodic_.setCallback([this]() { check(true); });
}

Updater::~Updater()
{
    *alive_ = false;
    loop_->cancel(first_);
    // The callback (called synchronously by abort) does nothing any more (alive_ false); the request is taken
    // out of req_ first: its last reference is not dropped during its own callback
    const core::http::Handle r = std::move(req_);
    req_.reset();
    core::http::abort(r);
}

void Updater::setSource(const std::string &url, bool automatic)
{
    url_ = url;
    while (!url_.empty() && url_.back() == '/') url_.pop_back();
    if (url_.empty() && state_.empty()) state_ = "no source";
    if (automatic && !url_.empty()) {
        if (!periodic_.isActive()) {
            periodic_.start();
            loop_->cancel(first_);
            first_ = loop_->after(120000, [this]() { check(true); }); // first check 2 min after start-up
        }
    } else {
        periodic_.stop();
        loop_->cancel(first_);
    }
}

void Updater::fail(const std::string &why)
{
    busy_ = false;
    state_ = "error: " + why;
    logw("update: %s", why.c_str());
}

void Updater::check(bool install)
{
    if (url_.empty() || busy_) return;
    busy_ = true;
    state_ = "checking";
    core::http::Request rq;
    rq.url = url_ + "/latest.json";
    rq.timeoutMs = JSON_TIMEOUT;
    rq.maxBytes = 64 * 1024;
    req_ = core::http::send(loop_, rq, [this, install](const core::http::Response &r) {
        if (!*alive_) return; // Updater being destroyed (aborted)
        req_.reset();
        if (!httpError(r).empty()) return fail(httpError(r));
        core::Json o;
        core::Json::parse(r.body, o); // invalid: empty object, refused below
        const int build = int(o["build"].toInt());
        const std::string file = o["file"].toString();
        std::string sha = o["sha256"].toString();
        std::transform(sha.begin(), sha.end(), sha.begin(), [](unsigned char c) { return char(std::tolower(c)); });
        // Imposed name: only an ambivision_<n> binary of the runtime folder can be written
        if (build <= 0 || file != "ambivision_" + std::to_string(build) || sha.size() != 64) return fail("invalid latest.json");
        // Optional files of the same build: "matter" and "web": {"file": "ambi-<name>_<n>.mjs", "sha256": "<hex>"}
        std::vector<Extra> extras;
        for (const auto &[key, label, optional] : {std::tuple{"matter", "Matter bridge", false}, std::tuple{"web", "web remote", true}}) {
            if (!o.contains(key)) continue;
            Extra x;
            x.prefix = std::string("ambi-") + key + '_';
            x.file = o[key]["file"].toString();
            x.sha = o[key]["sha256"].toString();
            x.label = label;
            x.optional = optional;
            std::transform(x.sha.begin(), x.sha.end(), x.sha.begin(), [](unsigned char c) { return char(std::tolower(c)); });
            if (x.file != x.prefix + std::to_string(build) + ".mjs" || x.sha.size() != 64)
                return fail(std::string("invalid latest.json (") + key + ")");
            extras.push_back(std::move(x));
        }
        if (build <= BUILD) {
            busy_ = false;
            state_ = "up to date (" + std::to_string(BUILD) + ")";
            return;
        }
        // Build already set aside by bootGuard (3 failed boots): do not reinstall it at every check
        // (install / rollback loop every 6 h)
        if (sys::fileExists(runtimeDir() + "/bad_ambivision_" + std::to_string(build))) {
            busy_ = false;
            state_ = std::to_string(build) + " set aside (failed boots)";
            return;
        }
        state_ = "build " + std::to_string(build) + " available";
        logi("update: %s", state_.c_str());
        if (!install) {
            busy_ = false;
            return;
        }
        download(file, sha, build, extras);
    });
}

// Downloads <url>/<file> and <file>.sig into runtime/.incoming_<file>, checks the SHA-256 then the RSA signature
// (update_pub.pem). done(tmp) gets the verified file; on any failure fail() is called, the partial files and
// the staged ones (verified before) are deleted, and done is not called. missing: called instead on a 404, if given.
void Updater::fetchSigned(const std::string &file, const std::string &sha, size_t maxBytes, int build,
                          const std::vector<Staged> &staged, std::function<void(const std::string &)> done,
                          std::function<void()> missing)
{
    const std::string pub = runtimeDir() + "/update_pub.pem";
    const auto drop = [staged](const std::string &tmp) {
        std::remove(tmp.c_str());
        std::remove((tmp + ".sig").c_str());
        for (const Staged &f : staged) std::remove(f.tmp.c_str());
    };
    core::http::Request rq;
    rq.url = url_ + '/' + file;
    rq.timeoutMs = BINARY_TIMEOUT;
    rq.maxBytes = maxBytes;
    req_ = core::http::send(loop_, rq, [this, file, sha, build, pub, drop, done, missing](const core::http::Response &r) {
        const std::string tmp = runtimeDir() + "/.incoming_" + file;
        if (!*alive_) return drop(tmp); // Updater being destroyed (aborted)
        req_.reset();
        if (missing && r.error.empty() && r.status == 404) return missing();
        if (!httpError(r).empty()) return drop(tmp), fail(httpError(r));
        core::Sha256 h;
        h.update(r.body);
        if (h.hexDigest() != sha) return drop(tmp), fail("wrong SHA-256 (" + file + ")");
        // Written right away: the response (up to 64 MB) is not kept in memory while the signature is downloaded
        if (!sys::writeFile(tmp, r.body)) return drop(tmp), fail("write failed (disk space?)");
        core::http::Request sq;
        sq.url = url_ + '/' + file + ".sig";
        sq.timeoutMs = JSON_TIMEOUT;
        sq.maxBytes = 64 * 1024;
        req_ = core::http::send(loop_, sq, [this, tmp, file, build, pub, drop, done](const core::http::Response &s) {
            if (!*alive_) return drop(tmp);
            req_.reset();
            if (!httpError(s).empty()) return drop(tmp), fail("signature not found (" + file + ")");
            if (!sys::writeFile(tmp + ".sig", s.body)) return drop(tmp), fail("write failed");
            state_ = "checking the signature of " + std::to_string(build);
            // Verification in a child process (openssl can take several seconds on the H3): the event loop
            // (45457, Hue, front LEDs) keeps running meanwhile
            std::weak_ptr<bool> alive = alive_;
            sys::runAsync("openssl", {"dgst", "-sha256", "-verify", pub, "-signature", tmp + ".sig", tmp}, 20000, false,
                          [this, alive, tmp, file, drop, done](int rc, const std::string &) {
                              const auto a = alive.lock();
                              if (!a || !*a) return drop(tmp);
                              std::remove((tmp + ".sig").c_str());
                              if (rc != 0) return drop(tmp), fail("signature refused (" + file + ")");
                              done(tmp);
                          });
        });
    });
}

// The binary, then the files that go with it: nothing is installed unless all of them are verified
void Updater::download(const std::string &file, const std::string &sha, int build, const std::vector<Extra> &extras)
{
    const std::string pub = runtimeDir() + "/update_pub.pem";
    if (!sys::fileExists(pub)) return fail("public key missing (" + pub + ")");
    state_ = "downloading " + std::to_string(build);
    fetchSigned(file, sha, MAX_BINARY, build, {}, [this, file, build, extras](const std::string &tmp) {
        fetchExtras(extras, 0, build, {{tmp, file, {}}});
    });
}

void Updater::fetchExtras(const std::vector<Extra> &extras, size_t i, int build, const std::vector<Staged> &staged)
{
    if (i >= extras.size()) return install(staged, build);
    const Extra x = extras[i];
    state_ = "downloading " + std::to_string(build) + " (" + x.label + ")";
    std::function<void()> missing;
    if (x.optional) missing = [this, extras, i, build, staged, x]() {
        logw("update: %s not provided by the source, skipped", x.file.c_str());
        fetchExtras(extras, i + 1, build, staged);
    };
    fetchSigned(x.file, x.sha, MAX_BRIDGE, build, staged, [this, extras, i, build, staged, x](const std::string &tmp) {
        std::vector<Staged> all = staged;
        all.push_back({tmp, x.file, x.prefix});
        fetchExtras(extras, i + 1, build, all);
    }, missing);
}

// Keeps the two newest runtime/<prefix><n>.mjs (up to 6 MB each): the newest runs, the other is the one before
static void pruneScripts(const std::string &dir, const std::string &prefix)
{
    std::vector<int> builds;
    if (DIR *d = ::opendir(dir.c_str())) {
        while (const dirent *e = ::readdir(d)) {
            int n = 0;
            char tail[8] = {};
            if (std::strncmp(e->d_name, prefix.c_str(), prefix.size()) == 0 &&
                std::sscanf(e->d_name + prefix.size(), "%d%7s", &n, tail) == 2 && std::strcmp(tail, ".mjs") == 0 && n > 0) builds.push_back(n);
        }
        ::closedir(d);
    }
    std::sort(builds.rbegin(), builds.rend());
    for (size_t i = 2; i < builds.size(); ++i) std::remove((dir + '/' + prefix + std::to_string(builds[i]) + ".mjs").c_str());
}

// End of the installation, every file verified. The scripts go first (their services restart on them by
// themselves); the binary (staged[0]) last, its rename is what makes the update happen.
void Updater::install(const std::vector<Staged> &staged, int build)
{
    for (size_t i = 1; i < staged.size(); ++i) {
        const Staged &x = staged[i];
        ::chmod(x.tmp.c_str(), 0644);
        if (!sys::fsyncPath(x.tmp) || std::rename(x.tmp.c_str(), (runtimeDir() + '/' + x.file).c_str()) != 0) {
            for (const Staged &f : staged) std::remove(f.tmp.c_str());
            return fail("installation failed (" + x.file + ")");
        }
        syncDir(runtimeDir());
        pruneScripts(runtimeDir(), x.prefix);
    }
    const std::string tmp = staged[0].tmp;
    const std::string file = staged[0].file;
    const std::string dst = runtimeDir() + '/' + file;
    state_ = "installing " + std::to_string(build);
    // Permissions set and data written to flash BEFORE the (atomic) rename: the binary only appears under its
    // final name complete and executable
    ::chmod(tmp.c_str(), 0755);
    if (!sys::fsyncPath(tmp)) {
        std::remove(tmp.c_str());
        return fail("write failed (fsync)");
    }
    std::remove((runtimeDir() + "/.boot_" + std::to_string(build)).c_str()); // counter of a former attempt
    if (std::rename(tmp.c_str(), dst.c_str()) != 0) {
        std::remove(tmp.c_str());
        return fail("installation failed");
    }
    syncDir(runtimeDir());
    const std::string marker = runtimeDir() + "/.updated_to";
    if (sys::writeFile(marker, std::to_string(build))) sys::fsyncPath(marker);
    busy_ = false;
    state_ = "build " + std::to_string(build) + " installed, restarting";
    logi("update: %s", state_.c_str());
    if (restartRequested_) restartRequested_();
}
