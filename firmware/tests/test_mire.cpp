// Test pattern served by the device (mire.cpp): HTTP answers of the page and of its state
#include "check.h"
#include "../src/mire.h"

static mire::State st(int colour, unsigned seq) { mire::State s; s.colour = colour; s.seq = seq; return s; }

int main()
{
    // incomplete header: wait for more
    CHECK(mire::respond("GET / HTTP/1.1\r\nHost: x\r\n", st(2, 7)).empty());
    // the page, on / and /mire (query ignored)
    for (const char *p : {"/", "/mire", "/mire?x=1"}) {
        const std::string r = mire::respond(std::string("GET ") + p + " HTTP/1.1\r\nHost: x\r\n\r\n", st(2, 7));
        CHECK(r.rfind("HTTP/1.0 200 OK\r\n", 0) == 0);
        CHECK(r.find("text/html") != std::string::npos);
        CHECK(r.find("/mire/state") != std::string::npos);
        CHECK(r.find("Connection: close") != std::string::npos);
        // Content-Length matches the body
        const size_t b = r.find("\r\n\r\n") + 4, l = r.find("Content-Length: ") + 16;
        CHECK_EQ(std::stoul(r.substr(l)), r.size() - b);
    }
    // state: colour and sequence; an out-of-range colour gives white
    {
        const std::string r = mire::respond("GET /mire/state HTTP/1.1\r\n\r\n", st(11, 42));
        CHECK(r.find("application/json") != std::string::npos);
        CHECK(r.substr(r.find("\r\n\r\n") + 4) == "{\"c\":11,\"at\":42,\"want\":0,\"scan\":false}");
        const std::string w = mire::respond("GET /mire/state HTTP/1.0\n\n", st(99, 3));
        CHECK(w.substr(w.find("\r\n\r\n") + 4) == "{\"c\":0,\"at\":3,\"want\":0,\"scan\":false}");
    }
    // what the web remote of the box reads to cast the pattern: request number, search, chosen device (only once set)
    {
        mire::State s = st(2, 5);
        s.want = 3; s.scan = true; s.deviceSet = true; s.device = "ab12";
        std::string r = mire::respond("GET /mire/state HTTP/1.0\n\n", s);
        CHECK(r.substr(r.find("\r\n\r\n") + 4) == "{\"c\":2,\"at\":5,\"want\":3,\"scan\":true,\"device\":\"ab12\"}");
        s.device.clear(); // Off
        r = mire::respond("GET /mire/state HTTP/1.0\n\n", s);
        CHECK(r.find("\"device\":\"\"}") != std::string::npos);
    }
    // the request expires by itself, a renewal keeps its number, a new one after a stop or an expiry has its own
    {
        mire::Want w;
        CHECK_EQ(w.current(0), 0u);
        w.set(true, 1000);
        const unsigned first = w.current(1000);
        CHECK(first != 0);
        w.set(true, 1000 + mire::WANT_MS - 1);
        CHECK_EQ(w.current(1000 + mire::WANT_MS + 5), first);
        CHECK_EQ(w.current(1000 + 2 * mire::WANT_MS), 0u);
        w.set(true, 1000 + 3 * mire::WANT_MS);
        const unsigned second = w.current(1000 + 3 * mire::WANT_MS);
        CHECK(second != 0 && second != first);
        // a renewal extends a live request, and never brings back one that expired or was closed
        w.renew(1000 + 4 * mire::WANT_MS - 1);
        CHECK_EQ(w.current(1000 + 5 * mire::WANT_MS - 2), second);
        w.renew(1000 + 5 * mire::WANT_MS);
        CHECK_EQ(w.current(1000 + 5 * mire::WANT_MS), 0u);
        w.set(true, 1000 + 6 * mire::WANT_MS);
        w.set(false, 2000 + 6 * mire::WANT_MS);
        w.renew(3000 + 6 * mire::WANT_MS);
        CHECK_EQ(w.current(3000 + 6 * mire::WANT_MS), 0u);
        w.set(false, 2000 + 3 * mire::WANT_MS);
        CHECK_EQ(w.current(2000 + 3 * mire::WANT_MS), 0u);
    }
    // HEAD: headers only
    {
        const std::string r = mire::respond("HEAD / HTTP/1.1\r\n\r\n", st(0, 1));
        CHECK(r.rfind("HTTP/1.0 200 OK", 0) == 0);
        CHECK(r.size() == r.find("\r\n\r\n") + 4);
    }
    CHECK(mire::respond("GET /other HTTP/1.1\r\n\r\n", st(0, 1)).rfind("HTTP/1.0 404", 0) == 0);
    CHECK(mire::respond("POST / HTTP/1.1\r\n\r\n", st(0, 1)).rfind("HTTP/1.0 405", 0) == 0);
    CHECK(mire::respond("garbage\r\n\r\n", st(0, 1)).rfind("HTTP/1.0 400", 0) == 0);
    // a header that never ends is refused once too long
    CHECK(mire::respond("GET / HTTP/1.1\r\n" + std::string(mire::MAX_REQUEST, 'a'), st(0, 1)).rfind("HTTP/1.0 400", 0) == 0);
    return report("mire");
}
