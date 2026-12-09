// mDNS (mdns.h): PTR query for _wled._tcp.local, and parsing of a response as an ESP32 running WLED sends it
// (PTR + SRV + TXT mac= + A, names compressed), plus malformed packets.
#include "../src/mdns.h"
#include "check.h"
#include <string>

using B = std::vector<uint8_t>;

static void name(B &p, std::initializer_list<const char *> labels, int ptr = -1)
{
    for (const char *l : labels) {
        const std::string s(l);
        p.push_back(uint8_t(s.size()));
        p.insert(p.end(), s.begin(), s.end());
    }
    if (ptr >= 0) { p.push_back(uint8_t(0xC0 | (ptr >> 8))); p.push_back(uint8_t(ptr)); }
    else p.push_back(0);
}
static void u16(B &p, unsigned v) { p.push_back(uint8_t(v >> 8)); p.push_back(uint8_t(v)); }
static void rr(B &p, unsigned type, const B &rdata)
{
    u16(p, type); u16(p, 0x8001); // class IN, cache flush
    p.insert(p.end(), {0, 0, 0x11, 0x94}); // TTL
    u16(p, unsigned(rdata.size()));
    p.insert(p.end(), rdata.begin(), rdata.end());
}

int main()
{
    // Query: id 0, no flags, 1 question PTR _wled._tcp.local class IN
    {
        const B q = mdns::query("_wled._tcp.local");
        B want = {0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0};
        name(want, {"_wled", "_tcp", "local"});
        u16(want, 12); u16(want, 1);
        CHECK(q == want);
    }

    // Response: answer PTR, additionals SRV, TXT, A (names compressed as ESP-IDF does)
    B p = {0, 0, 0x84, 0x00, 0, 0, 0, 1, 0, 0, 0, 3};
    const int svc = int(p.size());
    name(p, {"_wled", "_tcp", "local"});              // owner of the PTR, offset svc
    B ptr;
    const int inst = int(p.size()) + 10;              // where the PTR rdata (the instance name) starts
    name(ptr, {"wled-d4e5f6"}, svc);                  // wled-d4e5f6._wled._tcp.local
    rr(p, 12, ptr);
    name(p, {}, inst);                                // owner: pointer to the instance
    B srv = {0, 0, 0, 0, 0, 80};
    const int host = int(p.size()) + 10 + 6;
    name(srv, {"wled-d4e5f6"}, svc + 11);             // wled-d4e5f6.local (pointer to "local": 6 + 5 bytes in)
    rr(p, 33, srv);
    p.push_back(uint8_t(0xC0 | (inst >> 8))); p.push_back(uint8_t(inst));
    B txt = {16};
    const std::string mac = "mac=a1b2c3d4e5f6";
    txt.insert(txt.end(), mac.begin(), mac.end());
    rr(p, 16, txt);
    p.push_back(uint8_t(0xC0 | (host >> 8))); p.push_back(uint8_t(host));
    rr(p, 1, {192, 168, 1, 18});

    std::vector<mdns::Service> s = mdns::parse(p.data(), p.size(), "_wled._tcp.local");
    CHECK_EQ(s.size(), size_t(1));
    if (s.size() == 1) {
        CHECK(s[0].instance == "wled-d4e5f6");
        CHECK(s[0].host == "wled-d4e5f6.local");
        CHECK_EQ(s[0].port, 80);
        CHECK_EQ(s[0].ip, 0xC0A80112u);
        CHECK(s[0].mac == "a1b2c3d4e5f6");
    }
    // case-insensitive service name; another service: nothing
    CHECK_EQ(mdns::parse(p.data(), p.size(), "_WLED._tcp.local").size(), size_t(1));
    CHECK(mdns::parse(p.data(), p.size(), "_http._tcp.local").empty());

    // Malformed: every truncation, a query (QR = 0), a pointer loop: empty, no crash
    for (size_t n = 0; n < p.size(); ++n) {
        const auto r = mdns::parse(p.data(), n, "_wled._tcp.local");
        CHECK(r.empty() || r[0].ip == 0 || n == p.size()); // a cut A record never gives a wrong address
    }
    B q = p;
    q[2] = 0;
    CHECK(mdns::parse(q.data(), q.size(), "_wled._tcp.local").empty());
    B loop = {0, 0, 0x84, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0xC0, 12};
    rr(loop, 12, {0xC0, 12});
    CHECK(mdns::parse(loop.data(), loop.size(), "_wled._tcp.local").empty());

    return report("mdns");
}
