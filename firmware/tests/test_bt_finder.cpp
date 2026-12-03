// Search for the strip controller without a known address (pure btf:: module).
#include "../src/bt_finder.h"
#include "check.h"
#include <string>
#include <vector>

using namespace btf;
using V = std::vector<std::string>;

int main()
{
    // Addresses: any case accepted, upper case kept, anything else refused
    CHECK(normalizeAddr("00:1a:7d:da:71:13") == std::string("00:1A:7D:DA:71:13"));
    CHECK(normalizeAddr("00:1A:7D:DA:71:1") == std::string());
    CHECK(normalizeAddr("00-1A-7D-DA-71-13") == std::string());
    CHECK(normalizeAddr("00:1A:7D:DA:71:1G") == std::string());

    // bluetoothctl output (bluez 5.82, colour codes, prompt): Controller ignored, RSSI ranked, both RSSI forms
    {
        const std::string out =
            "Discovery started\n"
            "[\x1b[0;93mCHG\x1b[0m] Controller 43:45:C0:00:1F:AC Discovering: yes\n"
            "[\x1b[0;92mNEW\x1b[0m] Device 11:22:33:44:55:66 Pixel 8\n"
            "[\x1b[0;92mNEW\x1b[0m] Device 98:D3:31:F5:2A:10 98-D3-31-F5-2A-10\n"
            "[\x1b[0;93mCHG\x1b[0m] Device 98:D3:31:F5:2A:10 RSSI: 0xffffffcf (-49)\n"
            "[\x1b[0;93mCHG\x1b[0m] Device 11:22:33:44:55:66 RSSI: -80\n"
            "\x01\x1b[0;94m\x02[bluetooth]\x01\x1b[0m\x02# [NEW] Device aa:bb:cc:dd:ee:ff JBL Flip\r\n"
            "Device 01:02:03:04:05:06 TV\n"          // "bluetoothctl devices": no RSSI
            "[DEL] Device 11:22:33:44:55:66 Pixel 8\n" // gone since: still a candidate
            "Device 12:34 truncated\n";
        const V r = parseScan(out);
        CHECK_EQ(r.size(), size_t(4));
        if (r.size() == 4) {
            CHECK(r[0] == std::string("98:D3:31:F5:2A:10")); // -49
            CHECK(r[1] == std::string("11:22:33:44:55:66")); // -80
            CHECK(r[2] == std::string("AA:BB:CC:DD:EE:FF")); // no RSSI, seen first
            CHECK(r[3] == std::string("01:02:03:04:05:06"));
        }
        CHECK(parseScan("").empty());
        CHECK(parseScan("Failed to start discovery: org.bluez.Error.NotReady\n").empty());
    }

    // A round: scan, then each device in turn for PROBE_MS, then the link closed until the next scan
    {
        Finder f;
        int64_t t = 1000;
        CHECK(f.next(t) == Finder::Action::Scan);
        CHECK(f.scanning());
        CHECK(f.next(t + 1000) == Finder::Action::None); // scan running
        f.scanned(t + 13000, {"aa:aa:aa:aa:aa:01", "AA:AA:AA:AA:AA:02", "not an address", "AA:AA:AA:AA:AA:01"});
        CHECK_EQ(f.round(), 1);
        t += 13000;
        CHECK(f.next(t) == Finder::Action::Target);
        CHECK(f.target() == std::string("AA:AA:AA:AA:AA:01"));
        CHECK(f.next(t + Finder::PROBE_MS - 1) == Finder::Action::None);
        t += Finder::PROBE_MS;
        CHECK(f.next(t) == Finder::Action::Target);
        CHECK(f.target() == std::string("AA:AA:AA:AA:AA:02"));
        t += Finder::PROBE_MS;
        CHECK(f.next(t) == Finder::Action::Target); // round over: port closed
        CHECK(f.target() == std::string());
        // No new scan before RESCAN_MS after the start of the previous one
        CHECK(f.next(t + 1000) == Finder::Action::None);
        const int64_t t2 = 1000 + Finder::RESCAN_MS;
        CHECK(f.next(t2 - 1) == Finder::Action::None);
        CHECK(f.next(t2) == Finder::Action::Scan);
        // Round 2: the two devices tried without success are skipped (SKIP_ROUNDS = 2), a new one is tried
        f.scanned(t2 + 12000, {"AA:AA:AA:AA:AA:01", "AA:AA:AA:AA:AA:03"});
        CHECK(f.next(t2 + 12000) == Finder::Action::Target);
        CHECK(f.target() == std::string("AA:AA:AA:AA:AA:03"));
        // Rounds 3 then 4: the first device comes back in round 4
        int64_t t3 = t2 + 12000 + Finder::PROBE_MS;
        CHECK(f.next(t3) == Finder::Action::Target); // round 2 over
        t3 = t2 + Finder::RESCAN_MS;
        CHECK(f.next(t3) == Finder::Action::Scan);
        f.scanned(t3, {"AA:AA:AA:AA:AA:01"});
        CHECK_EQ(f.round(), 3);
        CHECK(f.next(t3) == Finder::Action::None); // skipped, nothing to try (target already "")
        CHECK(f.target() == std::string());
        const int64_t t4 = t3 + Finder::RESCAN_MS;
        CHECK(f.next(t4) == Finder::Action::Scan);
        f.scanned(t4, {"AA:AA:AA:AA:AA:01"});
        CHECK(f.next(t4) == Finder::Action::Target);
        CHECK(f.target() == std::string("AA:AA:AA:AA:AA:01"));
    }

    // At most MAX_PROBES devices per round
    {
        Finder f;
        CHECK(f.next(0) == Finder::Action::Scan);
        V many;
        for (int i = 0; i < 10; ++i) many.push_back("AA:AA:AA:AA:AA:1" + std::to_string(i));
        f.scanned(0, many);
        int targets = 0;
        int64_t t = 0;
        while (f.next(t) == Finder::Action::Target && !f.target().empty()) {
            ++targets;
            t += Finder::PROBE_MS;
        }
        CHECK_EQ(targets, Finder::MAX_PROBES);
    }

    // Scan never answered: abandoned, next round after RESCAN_MS; a late answer is ignored
    {
        Finder f;
        CHECK(f.next(0) == Finder::Action::Scan);
        CHECK(f.next(Finder::SCAN_MAX_MS) == Finder::Action::None);
        CHECK(!f.scanning());
        f.scanned(Finder::SCAN_MAX_MS + 1, {"AA:AA:AA:AA:AA:01"});
        CHECK(f.next(Finder::SCAN_MAX_MS + 2) == Finder::Action::None);
        CHECK(f.target() == std::string());
        CHECK(f.next(Finder::RESCAN_MS) == Finder::Action::Scan);
    }

    // reset() (address entered by hand, controller found): target cleared, next next() scans at once
    {
        Finder f;
        CHECK(f.next(0) == Finder::Action::Scan);
        f.scanned(0, {"AA:AA:AA:AA:AA:01"});
        CHECK(f.next(0) == Finder::Action::Target);
        f.reset();
        CHECK(f.target() == std::string());
        CHECK(f.next(1) == Finder::Action::Scan);
    }
    return report("test_bt_finder");
}
