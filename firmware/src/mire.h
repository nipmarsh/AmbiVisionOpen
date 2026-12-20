// Test pattern served by the device (pure module): the page the projector opens, http://<device>:8080/, whose colour
// the remote sets with MIRE= {index}. It used to be served by the remote's own server, which the phone app does not
// have; the device is on the network whatever the remote. Colour numbering of public/mire.html (test/mire.test.js
// checks that both lists match).
#pragma once

#include <cstdint>
#include <string>

namespace mire {

constexpr uint16_t PORT = 8080;
constexpr int COUNT = 12;            // colours, numbered like public/mire.html
constexpr size_t MAX_REQUEST = 4096; // a longer request header is refused

constexpr int64_t WANT_MS = 120000;  // a request to show the pattern expires after this time, unless renewed

// Request to show the pattern on a Cast device (MIRE_WANT=, renewed by the remote): the web remote of the box
// (server/pattern.js) reads it and casts. Each new request has its own number; a renewal keeps it.
class Want {
public:
    void set(bool on, int64_t nowMs)
    {
        if (on && !current(nowMs) && ++seq_ == 0) seq_ = 1;
        until_ = on ? nowMs + WANT_MS : 0;
    }
    void renew(int64_t nowMs) { if (current(nowMs)) until_ = nowMs + WANT_MS; } // never starts it again
    unsigned current(int64_t nowMs) const { return until_ && nowMs < until_ ? seq_ : 0; } // 0: not wanted
private:
    unsigned seq_ = 0;
    int64_t until_ = 0;
};

struct State {
    int colour = 0;
    unsigned seq = 0;        // changes each time the colour is set
    unsigned want = 0;       // Want::current
    bool scan = false;       // a search for Cast devices is asked for
    bool deviceSet = false;  // a device was chosen since the start (device: its identifier, "" = Off)
    std::string device;
};

// Answer to the bytes received so far on a connection: empty while the request header is incomplete, otherwise a
// whole HTTP/1.0 response (the connection is then closed). GET / and /mire: the page; GET /mire/state:
// {"c":colour,"at":seq,"want":n,"scan":bool[,"device":id]} (the page changes colour when seq changes; the rest is for
// the web remote of the box); anything else: 404, 405 or 400.
std::string respond(const std::string &request, const State &state);

} // namespace mire
