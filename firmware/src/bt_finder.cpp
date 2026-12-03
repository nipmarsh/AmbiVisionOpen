#include "bt_finder.h"
#include <algorithm>
#include <cctype>
#include <cstdlib>

namespace btf {

constexpr int64_t Finder::RESCAN_MS;
constexpr int64_t Finder::SCAN_MAX_MS;
constexpr int64_t Finder::PROBE_MS;
constexpr int Finder::MAX_PROBES;
constexpr int Finder::SKIP_ROUNDS;

std::string normalizeAddr(const std::string &s)
{
    if (s.size() != 17) return "";
    std::string r(s);
    for (size_t i = 0; i < r.size(); ++i) {
        if (i % 3 == 2) {
            if (r[i] != ':') return "";
        } else {
            if (!std::isxdigit(static_cast<unsigned char>(r[i]))) return "";
            r[i] = char(std::toupper(static_cast<unsigned char>(r[i])));
        }
    }
    return r;
}

// Removes the terminal colour codes (ESC [ ... letter) and the readline markers (\x01, \x02)
static std::string plain(const std::string &s)
{
    std::string r;
    r.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i) {
        const char c = s[i];
        if (c == '\x1b') {
            if (i + 1 < s.size() && s[i + 1] == '[') {
                i += 2;
                while (i < s.size() && !std::isalpha(static_cast<unsigned char>(s[i]))) ++i;
            }
            continue;
        }
        if (c == '\x01' || c == '\x02' || c == '\r') continue;
        r += c;
    }
    return r;
}

// "RSSI: -60" or "RSSI: 0xffffffc4 (-60)"; false if there is no RSSI on the line
static bool rssiOf(const std::string &line, int &rssi)
{
    const size_t k = line.find("RSSI:");
    if (k == std::string::npos) return false;
    const size_t p = line.find('(', k);
    const char *start = line.c_str() + (p != std::string::npos ? p + 1 : k + 5);
    char *end = nullptr;
    const long v = std::strtol(start, &end, 10);
    if (end == start || v < -127 || v > 20) return false;
    rssi = int(v);
    return true;
}

std::vector<std::string> parseScan(const std::string &out)
{
    struct Seen {
        std::string addr;
        int rssi = 0;
        bool hasRssi = false;
        size_t order = 0;
    };
    std::vector<Seen> seen;
    const std::string text = plain(out);
    size_t a = 0;
    while (a < text.size()) {
        size_t b = text.find('\n', a);
        if (b == std::string::npos) b = text.size();
        const std::string line = text.substr(a, b - a);
        a = b + 1;
        // "Device XX:XX:XX:XX:XX:XX ..." only: never the "Controller" (the box's own adapter)
        const size_t d = line.find("Device ");
        if (d == std::string::npos || d + 7 + 17 > line.size()) continue;
        const std::string addr = normalizeAddr(line.substr(d + 7, 17));
        if (addr.empty()) continue;
        auto it = std::find_if(seen.begin(), seen.end(), [&](const Seen &s) { return s.addr == addr; });
        if (it == seen.end()) {
            Seen s;
            s.addr = addr;
            s.order = seen.size();
            seen.push_back(s);
            it = seen.end() - 1;
        }
        int r;
        if (rssiOf(line, r)) {
            it->rssi = r; // last value seen
            it->hasRssi = true;
        }
    }
    std::stable_sort(seen.begin(), seen.end(), [](const Seen &x, const Seen &y) {
        if (x.hasRssi != y.hasRssi) return x.hasRssi;
        if (x.hasRssi && x.rssi != y.rssi) return x.rssi > y.rssi;
        return x.order < y.order;
    });
    std::vector<std::string> r;
    r.reserve(seen.size());
    for (const Seen &s : seen) r.push_back(s.addr);
    return r;
}

void Finder::reset()
{
    state_ = State::Idle;
    scannedOnce_ = false;
    queue_.clear();
    pos_ = 0;
    target_.clear();
}

void Finder::scanned(int64_t nowMs, const std::vector<std::string> &found)
{
    if (state_ != State::Scanning) return; // reset() meanwhile: stale answer
    ++round_;
    queue_.clear();
    pos_ = 0;
    for (const std::string &raw : found) {
        const std::string a = normalizeAddr(raw);
        if (a.empty() || std::find(queue_.begin(), queue_.end(), a) != queue_.end()) continue;
        const auto it = skipUntil_.find(a);
        if (it != skipUntil_.end() && round_ < it->second) continue;
        queue_.push_back(a);
        if (int(queue_.size()) >= MAX_PROBES) break;
    }
    state_ = State::Probing;
    probeAt_ = nowMs - PROBE_MS; // the first device is taken at the next next()
}

Finder::Action Finder::next(int64_t nowMs)
{
    switch (state_) {
    case State::Idle:
        if (scannedOnce_ && nowMs - scanAt_ < RESCAN_MS) return Action::None;
        state_ = State::Scanning;
        scanAt_ = nowMs;
        scannedOnce_ = true;
        return Action::Scan; // target_ is "" here: the port stays closed during the scan
    case State::Scanning:
        if (nowMs - scanAt_ >= SCAN_MAX_MS) state_ = State::Idle; // scan lost: next round after RESCAN_MS
        return Action::None;
    case State::Probing:
        if (nowMs - probeAt_ < PROBE_MS) return Action::None;
        // Previous device: no status frame in time -> not the controller (for SKIP_ROUNDS rounds)
        if (!target_.empty()) skipUntil_[target_] = round_ + SKIP_ROUNDS + 1;
        if (pos_ < queue_.size()) {
            target_ = queue_[pos_++];
            probeAt_ = nowMs;
            return Action::Target;
        }
        // Round over without the controller: link closed until the next scan
        state_ = State::Idle;
        queue_.clear();
        pos_ = 0;
        if (!target_.empty()) {
            target_.clear();
            return Action::Target;
        }
        return Action::None;
    }
    return Action::None;
}

} // namespace btf
