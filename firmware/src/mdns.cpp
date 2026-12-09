#include "mdns.h"
#include <cctype>
#include <map>

namespace mdns {

static std::string lower(std::string s)
{
    for (char &c : s) c = char(std::tolower((unsigned char)c));
    return s;
}

std::vector<uint8_t> query(const std::string &service)
{
    std::vector<uint8_t> q = {0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0};
    size_t i = 0;
    while (i < service.size()) {
        size_t j = service.find('.', i);
        if (j == std::string::npos) j = service.size();
        q.push_back(uint8_t(j - i));
        q.insert(q.end(), service.begin() + long(i), service.begin() + long(j));
        i = j + 1;
    }
    q.insert(q.end(), {0, 0, 12, 0, 1});
    return q;
}

namespace {
struct Reader {
    const uint8_t *p;
    size_t n;
    // Name at `off` (compression pointers followed, at most 32 jumps); `end` = offset after the name in place.
    bool name(size_t off, std::string &out, size_t &end) const
    {
        out.clear();
        bool jumped = false;
        for (int hops = 0; hops < 32;) {
            if (off >= n) return false;
            const uint8_t len = p[off];
            if (len == 0) {
                if (!jumped) end = off + 1;
                return true;
            }
            if ((len & 0xC0) == 0xC0) {
                if (off + 1 >= n) return false;
                if (!jumped) end = off + 2;
                jumped = true;
                off = size_t(len & 0x3F) << 8 | p[off + 1];
                ++hops;
                continue;
            }
            if (len & 0xC0 || off + 1 + len > n) return false;
            if (!out.empty()) out += '.';
            out.append(reinterpret_cast<const char *>(p + off + 1), len);
            if (out.size() > 255) return false;
            off += 1 + len;
        }
        return false; // pointer loop
    }
    unsigned u16(size_t o) const { return unsigned(p[o]) << 8 | p[o + 1]; }
};
} // namespace

std::vector<Service> parse(const uint8_t *p, size_t n, const std::string &service)
{
    std::vector<Service> out;
    if (n < 12 || !(p[2] & 0x80)) return out; // not a response
    const Reader r{p, n};
    const unsigned qd = r.u16(4), rrCount = r.u16(6) + r.u16(8) + r.u16(10);
    size_t off = 12;
    std::string nm;
    for (unsigned i = 0; i < qd; ++i) {
        if (!r.name(off, nm, off) || off + 4 > n) return out;
        off += 4;
    }
    const std::string svc = lower(service);
    std::vector<std::string> instances;           // PTR targets (full names)
    std::map<std::string, Service> byInstance;    // lower-case full instance name -> SRV / TXT data
    std::map<std::string, uint32_t> addr;         // lower-case host -> A
    for (unsigned i = 0; i < rrCount; ++i) {
        std::string owner;
        if (!r.name(off, owner, off) || off + 10 > n) break;
        const unsigned type = r.u16(off), len = r.u16(off + 8);
        const size_t data = off + 10;
        if (data + len > n) break;
        off = data + len;
        const std::string ow = lower(owner);
        if (type == 12 && ow == svc) {
            std::string target;
            size_t e;
            if (r.name(data, target, e)) instances.push_back(target);
        } else if (type == 33 && len >= 7) {
            Service &s = byInstance[ow];
            s.port = uint16_t(r.u16(data + 4));
            size_t e;
            r.name(data + 6, s.host, e);
        } else if (type == 16) {
            Service &s = byInstance[ow];
            for (size_t k = data; k < data + len;) {
                const size_t l = p[k];
                if (k + 1 + l > data + len) break;
                const std::string kv(reinterpret_cast<const char *>(p + k + 1), l);
                if (kv.compare(0, 4, "mac=") == 0) s.mac = lower(kv.substr(4));
                k += 1 + l;
            }
        } else if (type == 1 && len == 4) {
            addr[ow] = uint32_t(p[data]) << 24 | uint32_t(p[data + 1]) << 16 | uint32_t(p[data + 2]) << 8 | p[data + 3];
        }
    }
    for (const std::string &full : instances) {
        Service s;
        const auto it = byInstance.find(lower(full));
        if (it != byInstance.end()) s = it->second;
        s.instance = full.substr(0, full.find('.'));
        // A record of the SRV target; without SRV, the only address of the packet (an ESP32 answers alone)
        if (!s.host.empty()) {
            const auto a = addr.find(lower(s.host));
            if (a != addr.end()) s.ip = a->second;
        } else if (addr.size() == 1) {
            s.ip = addr.begin()->second;
        }
        out.push_back(s);
    }
    return out;
}

} // namespace mdns
