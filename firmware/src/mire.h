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

// Answer to the bytes received so far on a connection: empty while the request header is incomplete, otherwise a
// whole HTTP/1.0 response (the connection is then closed). GET / and /mire: the page; GET /mire/state:
// {"c":colour,"at":seq} (the page changes colour when seq changes); anything else: 404, 405 or 400.
std::string respond(const std::string &request, int colour, unsigned seq);

} // namespace mire
