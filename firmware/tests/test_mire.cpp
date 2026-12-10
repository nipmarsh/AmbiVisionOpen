// Test pattern served by the device (mire.cpp): HTTP answers of the page and of its state
#include "check.h"
#include "../src/mire.h"

int main()
{
    // incomplete header: wait for more
    CHECK(mire::respond("GET / HTTP/1.1\r\nHost: x\r\n", 2, 7).empty());
    // the page, on / and /mire (query ignored)
    for (const char *p : {"/", "/mire", "/mire?x=1"}) {
        const std::string r = mire::respond(std::string("GET ") + p + " HTTP/1.1\r\nHost: x\r\n\r\n", 2, 7);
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
        const std::string r = mire::respond("GET /mire/state HTTP/1.1\r\n\r\n", 11, 42);
        CHECK(r.find("application/json") != std::string::npos);
        CHECK(r.substr(r.find("\r\n\r\n") + 4) == "{\"c\":11,\"at\":42}");
        const std::string w = mire::respond("GET /mire/state HTTP/1.0\n\n", 99, 3);
        CHECK(w.substr(w.find("\r\n\r\n") + 4) == "{\"c\":0,\"at\":3}");
    }
    // HEAD: headers only
    {
        const std::string r = mire::respond("HEAD / HTTP/1.1\r\n\r\n", 0, 1);
        CHECK(r.rfind("HTTP/1.0 200 OK", 0) == 0);
        CHECK(r.size() == r.find("\r\n\r\n") + 4);
    }
    CHECK(mire::respond("GET /other HTTP/1.1\r\n\r\n", 0, 1).rfind("HTTP/1.0 404", 0) == 0);
    CHECK(mire::respond("POST / HTTP/1.1\r\n\r\n", 0, 1).rfind("HTTP/1.0 405", 0) == 0);
    CHECK(mire::respond("garbage\r\n\r\n", 0, 1).rfind("HTTP/1.0 400", 0) == 0);
    // a header that never ends is refused once too long
    CHECK(mire::respond("GET / HTTP/1.1\r\n" + std::string(mire::MAX_REQUEST, 'a'), 0, 1).rfind("HTTP/1.0 400", 0) == 0);
    return report("mire");
}
