// Minimal HTTP/1.1 client: GET, PUT, POST over http:// only (the Hue bridge speaks HTTP; updates are signed,
// so HTTPS is not needed). One connection per request (Connection: close), global timeout, bounded response
// size, "Content-Length", "chunked" or until-close bodies. Host names are resolved in a separate thread
// (blocking getaddrinfo), never in the loop.
#pragma once
#include "loop.h"
#include "net.h"
#include <functional>
#include <map>
#include <memory>
#include <string>

namespace core::http {

struct Response {
    int status = 0;          // HTTP status; 0 on transport error
    std::string error;       // empty when the response is complete (whatever the HTTP status)
    std::map<std::string, std::string> headers; // lowercase names
    std::string body;
    bool ok() const { return error.empty() && status >= 200 && status < 300; }
};

struct Request {
    std::string method = "GET";
    std::string url;         // http://host[:port]/path
    std::string body;
    std::string contentType; // e.g. "application/json"
    std::map<std::string, std::string> headers;
    int timeoutMs = 10000;   // global timeout (connect + send + response)
    size_t maxBytes = 1 << 20; // beyond: abort ("response too large")
};

using Done = std::function<void(const Response &)>;

class Call; // request in progress
using Handle = std::shared_ptr<Call>;

// Starts the request; `done` is called exactly once in the loop thread (never during send). Keeping the Handle
// allows aborting (abort: done receives the "aborted" error).
Handle send(Loop *loop, const Request &rq, Done done);
void abort(const Handle &h);

// http:// URL parsing (exposed for tests)
bool parseUrl(const std::string &url, std::string &host, uint16_t &port, std::string &path);

} // namespace core::http
