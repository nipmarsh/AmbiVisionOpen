// Search for the strip controller (MagicLink) when the device knows no Bluetooth address (new box, erased
// settings file). Pure module: no OS dependency, tested on the host (tests/test_bt_finder.cpp).
//
// The controller's Bluetooth name is not known: it is recognised by what it sends, never by its name. A
// round is: a Bluetooth Classic scan (bluetoothctl, run by App), then each device found is tried in turn
// with rfcomm (MagicLink thread) for PROBE_MS; the first one that sends a valid "04 CA" status frame is the
// controller (App saves its address). Nothing is ever written to a device before it has sent that frame,
// so trying a phone or a speaker is harmless.
//
// Rules:
//  - strongest signal first (the controller sits next to the box), devices without RSSI last;
//  - at most MAX_PROBES devices per round;
//  - a device that was tried without success is skipped for the next SKIP_ROUNDS rounds (it is not the
//    controller, or it was busy); it is tried again afterwards;
//  - a new round starts at most every RESCAN_MS (counted from the start of the previous scan).
#pragma once
#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace btf {

// "aa:bb:cc:dd:ee:ff" (any case) -> "AA:BB:CC:DD:EE:FF"; "" if the text is not an address
std::string normalizeAddr(const std::string &s);

// Devices seen in the output of "bluetoothctl scan" / "bluetoothctl devices" (colour codes and prompts
// ignored): addresses, strongest RSSI first, then the order in which they were first seen.
std::vector<std::string> parseScan(const std::string &out);

class Finder {
public:
    static constexpr int64_t RESCAN_MS = 120000;  // between the starts of two scans
    static constexpr int64_t SCAN_MAX_MS = 60000; // scan never answered: round abandoned
    static constexpr int64_t PROBE_MS = 20000;    // per device: rfcomm bind + connection + first status
    static constexpr int MAX_PROBES = 6;
    static constexpr int SKIP_ROUNDS = 2;

    enum class Action {
        None,    // nothing to do
        Scan,    // start a scan, then call scanned()
        Target,  // target() changed (new device to try, or "" = keep the port closed): reconfigure the link
    };

    // Called periodically (about every second) while the device has no controller address
    Action next(int64_t nowMs);
    void scanned(int64_t nowMs, const std::vector<std::string> &found);
    // Device currently tried ("" between two tries: the link must stay closed, e.g. during the scan)
    const std::string &target() const { return target_; }
    bool scanning() const { return state_ == State::Scanning; }
    int round() const { return round_; }
    // Back to the start (address set by hand, controller found): the next next() scans at once
    void reset();

private:
    enum class State { Idle, Scanning, Probing };
    State state_ = State::Idle;
    int64_t scanAt_ = 0;       // start of the last scan
    bool scannedOnce_ = false;
    int64_t probeAt_ = 0;
    int round_ = 0;
    std::vector<std::string> queue_;
    size_t pos_ = 0;
    std::string target_;
    std::map<std::string, int> skipUntil_; // address -> first round where it is tried again
};

} // namespace btf
