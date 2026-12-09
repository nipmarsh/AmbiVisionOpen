#include "system.h"
#include "core/loop.h"
#include "core/process.h"
#include "log.h"
#include <algorithm>
#include <memory>
#include <cctype>
#include <cerrno>
#include <climits>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace sys {

static Args command(const std::string &program, const Args &args, bool privileged)
{
    Args all;
    if (privileged && geteuid() != 0) all = {"sudo", "-n", program};
    else all = {program};
    all.insert(all.end(), args.begin(), args.end());
    return all;
}

int run(const std::string &program, const Args &args, std::string *out, int timeoutMs, bool privileged)
{
    core::proc::Options o;
    o.timeoutMs = timeoutMs;
    const core::proc::Result r = core::proc::runSync(command(program, args, privileged), o);
    if (!r.started) {
        logw("cannot start command: %s", program.c_str());
        return -1;
    }
    if (r.timedOut) {
        logw("command took too long, stopped: %s", program.c_str());
        return -1;
    }
    if (out) *out = r.out;
    return r.code;
}

void runAsync(const std::string &program, const Args &args, int timeoutMs, bool privileged, const Done &done, const std::string &input)
{
    core::proc::Options o;
    o.timeoutMs = timeoutMs;
    o.input = input;
    core::proc::run(core::Loop::current(), command(program, args, privileged), o, [program, done](const core::proc::Result &r) {
        if (!r.started) logw("cannot start command: %s", program.c_str());
        else if (r.timedOut) logw("command took too long, stopped: %s", program.c_str());
        if (done) done(r.code, r.out);
    });
    std::fill(o.input.begin(), o.input.end(), '\0'); // local copy of a possible secret
}

void bindRfcomm(const std::string &addr)
{
    run("rfcomm", {"release", "all"}, nullptr, 5000, true);
    run("rfcomm", {"bind", "rfcomm0", addr}, nullptr, 5000, true);
}

void scanBluetooth(const std::function<void(const std::string &)> &done)
{
    // Adapter switched on first (harmless if it already is), then 12 s of inquiry, then the devices bluetoothd
    // already knows (seen before the scan, not announced again). Exit codes ignored: only the output counts.
    runAsync("bluetoothctl", {"power", "on"}, 5000, false, [done](int, const std::string &) {
        runAsync("bluetoothctl", {"--timeout", "12", "scan", "bredr"}, 20000, false, [done](int, const std::string &scan) {
            runAsync("bluetoothctl", {"devices"}, 5000, false, [done, scan](int, const std::string &known) {
                done(scan + "\n" + known);
            });
        });
    });
}

static bool allDigits(const std::string &s, size_t minLen, size_t maxLen)
{
    if (s.size() < minLen || s.size() > maxLen) return false;
    return std::all_of(s.begin(), s.end(), [](char c) { return c >= '0' && c <= '9'; });
}

static std::vector<std::string> split(const std::string &s, char sep)
{
    std::vector<std::string> r;
    size_t a = 0;
    for (size_t b; (b = s.find(sep, a)) != std::string::npos; a = b + 1) r.push_back(s.substr(a, b - a));
    r.push_back(s.substr(a));
    return r;
}

void setDateTime(const std::string &date, const std::string &clock)
{
    // Formats received: "YYYY-M-D" and "H:M" (protocol.js: setDate / setDateAndClock)
    const auto dp = split(date, '-');
    if (dp.size() != 3 || !allDigits(dp[0], 4, 4) || !allDigits(dp[1], 1, 2) || !allDigits(dp[2], 1, 2)) return;
    char value[48];
    std::snprintf(value, sizeof value, "%s-%02d-%02d", dp[0].c_str(), std::atoi(dp[1].c_str()), std::atoi(dp[2].c_str()));
    std::string v = value;
    const auto cp = split(clock, ':');
    if (cp.size() == 2 && allDigits(cp[0], 1, 2) && allDigits(cp[1], 1, 2)) {
        std::snprintf(value, sizeof value, " %02d:%02d:00", std::atoi(cp[0].c_str()), std::atoi(cp[1].c_str()));
        v += value;
    }
    // Time already synchronised over the Internet (NTP active): keep it, only the time zone matters
    // (setTimezone). Otherwise: NTP off (set-time fails while it is on), set-time, then NTP back on, so the
    // clock is corrected as soon as the box reaches the Internet (it used to stay off for good).
    runAsync("timedatectl", {"show", "-p", "NTPSynchronized", "--value"}, 5000, false, [v](int, const std::string &out) {
        if (trim(out) == "yes") {
            logi("time: synchronised over the Internet, %s ignored", v.c_str());
            return;
        }
        runAsync("timedatectl", {"set-ntp", "0"}, 5000, true, [v](int, const std::string &) {
            runAsync("timedatectl", {"set-time", v}, 5000, true, [v](int code, const std::string &) {
                if (code == 0) logi("time: %s set", v.c_str());
                else logw("time: %s not set (timedatectl: code %d)", v.c_str(), code);
                enableNtp();
            });
        });
    });
}

void enableNtp()
{
    runAsync("timedatectl", {"set-ntp", "1"}, 10000, true, [](int code, const std::string &) {
        if (code != 0) logw("time: NTP not enabled (timedatectl: code %d)", code);
    });
}

void setTimezone(const std::string &tz)
{
    // IANA name ("Europe/Paris"): letters, digits, "/ _ - +"
    if (tz.empty() || tz.size() > 64) return;
    for (char ch : tz)
        if (!(std::isalnum(static_cast<unsigned char>(ch)) || ch == '/' || ch == '_' || ch == '-' || ch == '+')) return;
    runAsync("timedatectl", {"set-timezone", tz}, 5000, true, [tz](int code, const std::string &) {
        if (code == 0) logi("time: time zone %s", tz.c_str());
        else logw("time: time zone %s refused (timedatectl: code %d)", tz.c_str(), code);
    });
}

void timeInfo(const std::function<void(const std::string &tz, bool ntp)> &done)
{
    runAsync("timedatectl", {"show", "-p", "Timezone", "-p", "NTPSynchronized"}, 3000, false, [done](int, const std::string &out) {
        std::string tz;
        bool ntp = false;
        for (const std::string &l : split(out, '\n')) {
            if (l.rfind("Timezone=", 0) == 0) tz = trim(l.substr(9));
            else if (l.rfind("NTPSynchronized=", 0) == 0) ntp = trim(l.substr(16)) == "yes";
        }
        done(tz, ntp);
    });
}

static const char *AP_CON = "ambi-setup"; // NetworkManager connection of the setup access point

// The radio does either access point or client, not both: while the setup access point is up, NetworkManager
// has no scan results and "dev wifi connect" fails ("No network with SSID ... found"), so the device stayed
// on the access point. Order: close the access point, rescan (blocks until the scan is done), connect.
// "dev wifi connect" picks the security from the scan (WPA2, WPA3, open) and saves an autoconnect profile.
void connectWifi(const std::string &ssid, const std::string &password, const std::function<void(bool)> &done)
{
    if (ssid.empty()) { if (done) done(false); return; }
    auto finish = [done](bool ok) { if (done) done(ok); };
    runAsync("nmcli", {"connection", "delete", AP_CON}, 10000, true, [ssid, password, finish](int, const std::string &) {
        runAsync("nmcli", {"-t", "-f", "SSID", "dev", "wifi", "list", "--rescan", "yes"}, 30000, true,
                 [ssid, password, finish](int, const std::string &) {
            // lufa has no NetworkManager rights (polkit) -> sudo (sudoers.d/ambivision: nmcli)
            Args args{"dev", "wifi", "connect", ssid};
            if (!password.empty()) {
                args.push_back("password");
                args.push_back(password);
            }
            runAsync("nmcli", args, 45000, true, [ssid, finish](int code, const std::string &) {
                if (code == 0) logi("Wi-Fi: connected to \"%s\"", ssid.c_str());
                else logw("Wi-Fi: connection to \"%s\" failed (nmcli: code %d)", ssid.c_str(), code);
                finish(code == 0);
            });
        });
    });
}

// --- Setup access point ("ambivisionpro", 10.42.0.1, open) ------------------------------------------

// tries: nmcli may fail while NetworkManager is still starting (boot): retried every 3 s, 6 times at most,
// so that a failure is not taken for "no saved network" (which would open the access point for nothing)
static void savedWifiTry(const std::function<void(std::vector<std::string>)> &done, int tries)
{
    runAsync("nmcli", {"-t", "-f", "NAME,TYPE", "connection", "show"}, 5000, false, [done, tries](int code, const std::string &out) {
        if (code != 0 && tries > 1) {
            if (auto *loop = core::Loop::current()) {
                loop->after(3000, [done, tries]() { savedWifiTry(done, tries - 1); });
                return;
            }
        }
        std::vector<std::string> names;
        if (code == 0)
            for (const std::string &l : split(out, '\n')) {
                const size_t p = l.rfind(":802-11-wireless");
                if (p == std::string::npos || p + 16 != trim(l).size()) continue;
                std::string n;
                for (size_t i = 0; i < p; ++i) {
                    if (l[i] == '\\' && i + 1 < p) ++i;
                    n += l[i];
                }
                if (n != AP_CON) names.push_back(n);
            }
        done(names);
    });
}

void savedWifi(const std::function<void(std::vector<std::string>)> &done) { savedWifiTry(done, 6); }

void startHotspot()
{
    runAsync("nmcli", {"connection", "delete", AP_CON}, 10000, true, [](int, const std::string &) {
        runAsync("nmcli", {"connection", "add", "type", "wifi", "ifname", "wlan0", "con-name", AP_CON, "autoconnect", "no",
                           "ssid", "ambivisionpro", "mode", "ap", "802-11-wireless.band", "bg",
                           "ipv4.method", "shared", "ipv4.addresses", "10.42.0.1/24", "ipv6.method", "disabled"},
                 10000, true, [](int code, const std::string &) {
                     if (code != 0) { logw("access point: creation refused (nmcli: code %d)", code); return; }
                     runAsync("nmcli", {"connection", "up", AP_CON}, 30000, true, [](int c2, const std::string &) {
                         if (c2 == 0) logi("access point \"ambivisionpro\" open (10.42.0.1)");
                         else logw("access point: start failed (nmcli: code %d)", c2);
                     });
                 });
    });
}

void stopHotspot()
{
    runAsync("nmcli", {"connection", "delete", AP_CON}, 10000, true, [](int code, const std::string &) {
        if (code == 0) logi("access point closed");
    });
}

void forgetWifi(const std::function<void()> &done)
{
    savedWifi([done](std::vector<std::string> names) {
        if (names.empty()) { if (done) done(); return; }
        auto left = std::make_shared<size_t>(names.size());
        for (const std::string &n : names)
            runAsync("nmcli", {"connection", "delete", n}, 10000, true, [n, left, done](int code, const std::string &) {
                if (code == 0) logi("Wi-Fi: network \"%s\" forgotten", n.c_str());
                else logw("Wi-Fi: \"%s\" not forgotten (nmcli: code %d)", n.c_str(), code);
                if (--*left == 0 && done) done();
            });
    });
}

void reboot()
{
    runAsync("reboot", {}, 10000, true, [](int code, const std::string &) {
        if (code != 0) logw("reboot refused (code %d)", code);
    });
}

void resetSshPassword()
{
    // Locks lufa's password again (as on a new image); the script ignores the option if it is too old
    runAsync("/usr/local/sbin/ambi-ssh-password", {"--reset"}, 20000, true, [](int code, const std::string &) {
        if (code == 0) logi("SSH: password of lufa removed");
        else logw("SSH: password not removed (code %d; older image: reflash to get it)", code);
    }, "\n");
}

void wifiName(const std::function<void(const std::string &)> &done)
{
    // nmcli: "yes:<ssid>" for the active network; "\:" = escaped colon
    runAsync("nmcli", {"-t", "-f", "active,ssid", "dev", "wifi"}, 5000, false, [done](int code, const std::string &out) {
        std::string name;
        if (code == 0)
            for (const std::string &l : split(out, '\n'))
                if (l.rfind("yes:", 0) == 0) {
                    for (size_t i = 4; i < l.size(); ++i) {
                        if (l[i] == '\\' && i + 1 < l.size()) ++i;
                        name += l[i];
                    }
                    break;
                }
        done(trim(name));
    });
}

void enableDebugAccess()
{
    runAsync("systemctl", {"start", "ssh"}, 10000, true);
    runAsync("systemctl", {"start", "serial-getty@ttyS0.service"}, 10000, true);
    logi("maintenance access enabled (sshd, serial console ttyS0)");
}

void setLed(const char *name, bool on)
{
    const std::string path = std::string("/sys/class/leds/") + name + "/brightness";
    const int fd = ::open(path.c_str(), O_WRONLY | O_CLOEXEC);
    if (fd >= 0) {
        const bool ok = ::write(fd, on ? "1" : "0", 1) == 1;
        ::close(fd);
        if (ok) return;
    }
    // echo 1 | sudo tee /sys/class/leds/.../brightness (async: sudo can be slow)
    runAsync("/usr/bin/tee", {path}, 3000, true, Done(), on ? "1\n" : "0\n");
}

void setSsh(bool on)
{
    runAsync("systemctl", {on ? "start" : "stop", "ssh"}, 15000, true, [on](int code, const std::string &) {
        if (code == 0) logi("maintenance: sshd %s", on ? "running" : "stopped");
        else logw("maintenance: sshd not %s (systemctl: code %d)", on ? "started" : "stopped", code);
    });
}

void setSshPassword(const std::string &password, const std::string &oldPassword, const std::function<void(int)> &done)
{
    // Secrets on standard input (never as arguments: visible in ps); the script validates again.
    // Copies wiped on a best-effort basis.
    std::string in;
    in.reserve(password.size() + oldPassword.size() + 2);
    in += password;
    in += '\n';
    in += oldPassword;
    in += '\n';
    runAsync("/usr/local/sbin/ambi-ssh-password", {}, 20000, true, [done](int code, const std::string &) {
        if (code == 0) logi("SSH: password of lufa changed");
        else logw("SSH: password change for lufa %s", code == SSH_PASSWORD_BAD_OLD ? "refused (old password missing or wrong)" : "failed");
        if (done) done(code);
    }, in);
    std::fill(in.begin(), in.end(), '\0');
}

std::string boardId()
{
    std::string all;
    if (readFile("/proc/cpuinfo", all, 1 << 16)) {
        // "Serial\s*:\s*([0-9a-fA-F]+)": last 6 digits
        for (size_t p = 0; (p = all.find("Serial", p)) != std::string::npos; p += 6) {
            size_t i = p + 6;
            while (i < all.size() && std::isspace(static_cast<unsigned char>(all[i]))) ++i;
            if (i >= all.size() || all[i] != ':') continue;
            ++i;
            while (i < all.size() && std::isspace(static_cast<unsigned char>(all[i]))) ++i;
            size_t e = i;
            while (e < all.size() && std::isxdigit(static_cast<unsigned char>(all[e]))) ++e;
            if (e == i) continue;
            const std::string hex = all.substr(i, e - i);
            return hex.size() > 6 ? hex.substr(hex.size() - 6) : hex;
        }
    }
    return "000000";
}

bool fsyncPath(const std::string &path, bool dir)
{
    const int fd = ::open(path.c_str(), dir ? (O_RDONLY | O_DIRECTORY | O_CLOEXEC) : (O_RDONLY | O_CLOEXEC));
    if (fd < 0) return false;
    const bool ok = ::fsync(fd) == 0;
    ::close(fd);
    return ok;
}

bool fileExists(const std::string &path)
{
    struct stat st;
    return !path.empty() && ::stat(path.c_str(), &st) == 0;
}

bool readFile(const std::string &path, std::string &out, size_t maxBytes)
{
    out.clear();
    FILE *f = std::fopen(path.c_str(), "rbe");
    if (!f) return false;
    char buf[16384];
    size_t n;
    while ((n = std::fread(buf, 1, sizeof buf, f)) > 0) {
        if (out.size() + n > maxBytes) {
            out.append(buf, maxBytes - out.size());
            break;
        }
        out.append(buf, n);
    }
    const bool ok = !std::ferror(f);
    std::fclose(f);
    return ok;
}

bool writeFile(const std::string &path, const std::string &data, bool sync)
{
    const int fd = ::open(path.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    if (fd < 0) return false;
    size_t off = 0;
    bool ok = true;
    while (off < data.size()) {
        const ssize_t n = ::write(fd, data.data() + off, data.size() - off);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) { ok = false; break; }
        off += size_t(n);
    }
    if (ok && sync) ok = ::fsync(fd) == 0;
    return ::close(fd) == 0 && ok;
}

std::string dirName(const std::string &path)
{
    const size_t p = path.rfind('/');
    if (p == std::string::npos) return ".";
    return p == 0 ? "/" : path.substr(0, p);
}

std::string env(const char *name)
{
    const char *v = std::getenv(name);
    return v ? v : "";
}

std::string trim(const std::string &s)
{
    const char *ws = " \t\r\n\v\f";
    const size_t b = s.find_first_not_of(ws);
    return b == std::string::npos ? std::string() : s.substr(b, s.find_last_not_of(ws) - b + 1);
}

std::string executablePath()
{
    char buf[PATH_MAX];
    const ssize_t n = ::readlink("/proc/self/exe", buf, sizeof buf - 1);
    return n > 0 ? std::string(buf, size_t(n)) : std::string();
}

} // namespace sys
