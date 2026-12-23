// Hue client against a local FAKE BRIDGE (real epoll loop, real HTTP on 127.0.0.1): replays the
// snapshot/restore triggers without hardware.
//  1. sync starts -> state of the lights saved (GET /lights/<id>), then colours sent;
//  2. sync stops (no more moving picture) -> the previous state is restored (PUT);
//  3. Hue is disabled during sync -> previous state restored;
//  4. unreachable bridge -> the restore ends at the timeout (does not block the shutdown).
// Run: armhf containers (tools/test-firmware.sh), like test_core_linux.
#include "../src/core/loop.h"
#include "../src/core/net.h"
#include "../src/hue.h"
#include "check.h"
#include <cstdlib>
#include <map>
#include <memory>
#include <string>
#include <vector>

using namespace core;
static constexpr uint32_t LOCALHOST = 0x7F000001;

template <class F> static bool spin(Loop &l, F cond, int ms = 4000)
{
    const int64_t end = nowMs() + ms;
    while (!cond() && nowMs() < end) l.processOnce(20);
    return cond();
}

// Fake Hue v1 bridge: state of 2 lights, log of the PUTs per light
struct FakeBridge {
    TcpServer srv;
    std::vector<TcpConn::Ptr> keep;
    std::map<int, std::string> state;           // JSON body of GET /lights/<id>
    std::map<int, std::vector<std::string>> puts; // PUT /lights/<id>/state received, in order
    int gets = 0;
    std::vector<int> getsAtPut; // number of GETs answered when each PUT arrived
    int getDelayMs = 300; // state answers arrive late, as from a busy bridge (sync must wait for them)
    std::vector<std::unique_ptr<Timer>> timers;
    static void reply(const TcpConn::Ptr &c, const std::string &out)
    {
        c->write("HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: " + std::to_string(out.size()) +
                 "\r\n\r\n" + out);
    }
    explicit FakeBridge(Loop *l) : srv(l)
    {
        state[3] = R"({"state":{"on":true,"bri":144,"xy":[0.4,0.41],"colormode":"xy","reachable":true,"effect":"none"},"name":"Spot"})";
        state[4] = R"({"state":{"on":false,"bri":10,"ct":300,"colormode":"ct","reachable":true},"name":"Play"})";
        srv.onAccept([this, l](TcpConn::Ptr c) {
            keep.push_back(c);
            auto buf = std::make_shared<std::string>();
            c->onData([this, c, buf, l](const char *d, size_t n) {
                buf->append(d, n);
                for (;;) {
                    const size_t he = buf->find("\r\n\r\n");
                    if (he == std::string::npos) return;
                    const size_t cl = buf->find("Content-Length: ");
                    const size_t blen = cl == std::string::npos || cl > he ? 0 : size_t(std::atoi(buf->c_str() + cl + 16));
                    if (buf->size() < he + 4 + blen) return;
                    const std::string method = buf->substr(0, buf->find(' '));
                    const size_t p0 = buf->find(' ') + 1;
                    const std::string path = buf->substr(p0, buf->find(' ', p0) - p0);
                    const std::string body = buf->substr(he + 4, blen);
                    buf->erase(0, he + 4 + blen);
                    std::string out = "{}";
                    const std::string pre = "/api/k/lights";
                    if (path == pre) {
                        out = R"({"3":{"name":"Spot"},"4":{"name":"Play"}})";
                    } else if (path.compare(0, pre.size() + 1, pre + "/") == 0) {
                        const int id = std::atoi(path.c_str() + pre.size() + 1);
                        if (method == "GET") {
                            auto t = std::make_unique<Timer>(l);
                            t->setSingleShot(true);
                            t->setCallback([this, c, id]() {
                                ++gets;
                                reply(c, state.count(id) ? state[id] : "[]");
                            });
                            t->start(getDelayMs);
                            timers.push_back(std::move(t));
                            continue;
                        } else if (method == "PUT") {
                            puts[id].push_back(body);
                            getsAtPut.push_back(gets);
                            out = "[{\"success\":{}}]";
                        }
                    }
                    reply(c, out);
                }
            });
        });
    }
};

static DeviceConfig cfgFor(const std::string &bridge, bool enabled)
{
    DeviceConfig c;
    c.hueEnabled = enabled;
    c.hueUser = "k";
    c.hueBridge = bridge;
    c.hueSmoothing = 4;
    HueLight a, b;
    a.id = 3; a.from = 0; a.to = 50;   // placed (otherwise never driven)
    b.id = 4; b.from = 50; b.to = 100;
    c.hueLights = {a, b};
    return c;
}

static bool has(const std::string &s, const char *sub) { return s.find(sub) != std::string::npos; }

int main()
{
    Loop l;
    std::vector<uint8_t> red(30 * 3, 0);
    for (size_t i = 0; i < red.size(); i += 3) red[i] = 255;

    // 1-2. sync: snapshot then restore
    {
        FakeBridge br(&l);
        CHECK(br.srv.listen(0, LOCALHOST));
        const std::string addr = "127.0.0.1:" + std::to_string(br.srv.localPort());
        Hue h(&l);
        h.setConfig(cfgFor(addr, true));
        h.onLeds(red.data(), red.size());
        h.setDriving(true);
        CHECK(spin(l, [&]() { return br.gets == 2; }));               // state of the 2 lights saved
        CHECK(spin(l, [&]() { return !br.puts[3].empty() && !br.puts[4].empty(); })); // colours sent
        CHECK(has(br.puts[3].back(), "\"xy\""));
        CHECK(has(br.puts[3].back(), "\"on\":true"));
        // no colour before the state of every light is read: otherwise a light switched off by a dark
        // picture would be saved as off, and left off after sync
        for (int g : br.getsAtPut) CHECK(g >= 2);
        const size_t n3 = br.puts[3].size(), n4 = br.puts[4].size();
        h.setDriving(false);
        CHECK(spin(l, [&]() { return !h.restorePending() && br.puts[3].size() > n3 && br.puts[4].size() > n4; }));
        // last state received = state from before sync
        CHECK(has(br.puts[3].back(), "\"bri\":144"));
        CHECK(has(br.puts[3].back(), "\"xy\":[0.4,0.41]"));
        CHECK(has(br.puts[4].back(), "\"on\":false"));
        // light 4 was off: its colour went back first, without switching it on, then it was switched off
        CHECK(br.puts[4].size() >= 2);
        const std::string &c4 = br.puts[4][br.puts[4].size() - 2];
        CHECK(has(c4, "\"ct\":300") && has(c4, "\"bri\":10") && !has(c4, "\"on\""));
        // outside sync: no more colours sent
        const size_t a3 = br.puts[3].size();
        spin(l, []() { return false; }, 600);
        CHECK_EQ(br.puts[3].size(), a3);
        // the user changes light 3 between two syncs; sync resumes: the lights are read again (the snapshot
        // was spent by the restore), colours again
        br.state[3] = R"({"state":{"on":true,"bri":77,"xy":[0.2,0.3],"colormode":"xy","reachable":true},"name":"Spot"})";
        h.setDriving(true);
        CHECK(spin(l, [&]() { return br.gets == 4; }));
        CHECK(spin(l, [&]() { return br.puts[3].size() > a3; }));
        CHECK(has(br.puts[3].back(), "\"xy\""));
        CHECK(br.getsAtPut.back() >= 4); // colours only after the new reading

        // 3. Hue disabled during sync -> previous state restored
        const size_t b3 = br.puts[3].size();
        h.setConfig(cfgFor(addr, false));
        CHECK(spin(l, [&]() { return br.puts[3].size() > b3 && !h.restorePending(); }));
        CHECK(has(br.puts[3].back(), "\"bri\":77")); // the state from before THIS sync, not the first one
    }

    // 3b. a light with a position shows its picture zone, the other one its LEDs; black: dimmed, not switched off
    {
        FakeBridge br(&l);
        CHECK(br.srv.listen(0, LOCALHOST));
        DeviceConfig c = cfgFor("127.0.0.1:" + std::to_string(br.srv.localPort()), true);
        c.hueLights[0].x = 500;
        c.hueLights[0].y = 407;
        c.darkFloor = 11;
        Hue h(&l);
        h.setConfig(c);
        h.onLeds(red.data(), red.size());
        h.onZones({{3, {0, 0, 200}}});
        h.setDriving(true);
        CHECK(spin(l, [&]() { return !br.puts[3].empty() && !br.puts[4].empty(); }));
        CHECK(has(br.puts[3].back(), "\"xy\":[0.13") && has(br.puts[3].back(), "\"bri\":200")); // blue
        CHECK(has(br.puts[4].back(), "\"xy\":[0.70") && has(br.puts[4].back(), "\"bri\":254")); // red
        const size_t n = br.puts[3].size();
        h.onZones({{3, {0, 0, 0}}});
        CHECK(spin(l, [&]() { return br.puts[3].size() > n; }));
        CHECK(has(br.puts[3].back(), "\"bri\":11") && has(br.puts[3].back(), "\"on\":true"));
    }

    // 4. unreachable bridge: the restore does not block (ends at the request timeout)
    {
        FakeBridge br(&l);
        CHECK(br.srv.listen(0, LOCALHOST));
        const std::string addr = "127.0.0.1:" + std::to_string(br.srv.localPort());
        Hue h(&l);
        h.setConfig(cfgFor(addr, true));
        h.onLeds(red.data(), red.size());
        h.setDriving(true);
        CHECK(spin(l, [&]() { return br.gets == 2 && !br.puts[3].empty(); }));
        // the bridge disappears (server and connections closed): the restore PUTs fail
        br.keep.clear();
        br.srv.close();
        h.setDriving(false);
        const int64_t t0 = nowMs();
        CHECK(spin(l, [&]() { return !h.restorePending(); }, 5000));
        CHECK(nowMs() - t0 < 4000);
    }

    return report("hue");
}
