// Minimal mDNS (RFC 6762) for finding WLED controllers: a PTR query for "_wled._tcp.local" and the parsing of
// the answers. WLED announces "_wled._tcp" on port 80 with a TXT "mac=<12 hex>" (wled00/wled.cpp), under the
// host name "wled-<last 6 hex of the MAC>.local" by default. Only what an ESP32 sends is understood: PTR, SRV,
// TXT and A records, compressed names. Anything malformed stops the parsing (what was read is kept).
// PURE module (no OS dependency), tested on the host: tests/test_mdns.cpp.
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace mdns {

constexpr uint16_t PORT = 5353;
constexpr uint32_t GROUP = 0xE00000FB; // 224.0.0.251

// Query (id 0, one PTR question, class IN)
std::vector<uint8_t> query(const std::string &service);

struct Service {
    std::string instance;   // e.g. "wled-d4e5f6" (first label of the PTR target)
    std::string host;       // SRV target, e.g. "wled-d4e5f6.local"
    uint32_t ip = 0;        // A record of the host (host byte order); 0 if absent from the packet
    uint16_t port = 0;
    std::string mac;        // TXT "mac=", lower case; empty if absent
};
// Services of type `service` (compared without case) announced in one response (answers and additionals)
std::vector<Service> parse(const uint8_t *p, size_t n, const std::string &service);

} // namespace mdns
