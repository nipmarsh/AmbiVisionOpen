// SHA-256 (FIPS 180-4), used to verify firmware updates.
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>

namespace core {

class Sha256 {
public:
    Sha256() { reset(); }
    void reset();
    void update(const void *data, size_t len);
    void update(const std::string &s) { update(s.data(), s.size()); }
    std::string digest();    // 32 bytes; the object is then reset
    std::string hexDigest(); // 64 lowercase characters
    static std::string hex(const std::string &data);
    static bool fileHex(const std::string &path, std::string &hexOut); // false if unreadable

private:
    uint32_t h_[8];
    uint64_t bits_;
    uint8_t buf_[64];
    size_t used_;
    void block(const uint8_t *p);
};

} // namespace core
