// Sealed Wi-Fi credentials: X25519, HKDF-SHA256, AES-256-GCM (see seal.h).
// X25519 follows TweetNaCl (public domain); AES and GHASH are plain byte-wise implementations: the device
// opens one message of under 100 bytes per Wi-Fi setup, speed does not matter, simplicity does.
#include "seal.h"
#include "core/sha256.h"
#include <array>
#include <cstring>

namespace seal {

// --- X25519 (TweetNaCl field arithmetic: 16 limbs of 16 bits) ---------------------------------------------
namespace {
using gf = int64_t[16];

void car(int64_t *o)
{
    for (int i = 0; i < 16; ++i) {
        o[i] += (int64_t(1) << 16);
        const int64_t c = o[i] >> 16;
        o[(i + 1) * (i < 15)] += c - 1 + 37 * (c - 1) * (i == 15);
        o[i] -= c * 65536;
    }
}

void sel(int64_t *p, int64_t *q, int64_t b)
{
    const int64_t c = ~(b - 1);
    for (int i = 0; i < 16; ++i) {
        const int64_t t = c & (p[i] ^ q[i]);
        p[i] ^= t;
        q[i] ^= t;
    }
}

void pack(uint8_t *o, const int64_t *n)
{
    int64_t m[16], t[16];
    for (int i = 0; i < 16; ++i) t[i] = n[i];
    car(t);
    car(t);
    car(t);
    for (int j = 0; j < 2; ++j) {
        m[0] = t[0] - 0xffed;
        for (int i = 1; i < 15; ++i) {
            m[i] = t[i] - 0xffff - ((m[i - 1] >> 16) & 1);
            m[i - 1] &= 0xffff;
        }
        m[15] = t[15] - 0x7fff - ((m[14] >> 16) & 1);
        const int64_t b = (m[15] >> 16) & 1;
        m[14] &= 0xffff;
        sel(t, m, 1 - b);
    }
    for (int i = 0; i < 16; ++i) {
        o[2 * i] = uint8_t(t[i] & 0xff);
        o[2 * i + 1] = uint8_t(t[i] >> 8);
    }
}

void unpack(int64_t *o, const uint8_t *n)
{
    for (int i = 0; i < 16; ++i) o[i] = n[2 * i] + (int64_t(n[2 * i + 1]) << 8);
    o[15] &= 0x7fff;
}

void add(int64_t *o, const int64_t *a, const int64_t *b) { for (int i = 0; i < 16; ++i) o[i] = a[i] + b[i]; }
void sub(int64_t *o, const int64_t *a, const int64_t *b) { for (int i = 0; i < 16; ++i) o[i] = a[i] - b[i]; }

void mul(int64_t *o, const int64_t *a, const int64_t *b)
{
    int64_t t[31] = {};
    for (int i = 0; i < 16; ++i)
        for (int j = 0; j < 16; ++j) t[i + j] += a[i] * b[j];
    for (int i = 0; i < 15; ++i) t[i] += 38 * t[i + 16];
    for (int i = 0; i < 16; ++i) o[i] = t[i];
    car(o);
    car(o);
}

void sqr(int64_t *o, const int64_t *a) { mul(o, a, a); }

void inv(int64_t *o, const int64_t *i)
{
    int64_t c[16];
    for (int a = 0; a < 16; ++a) c[a] = i[a];
    for (int a = 253; a >= 0; --a) {
        sqr(c, c);
        if (a != 2 && a != 4) mul(c, c, i);
    }
    for (int a = 0; a < 16; ++a) o[a] = c[a];
}
} // namespace

void x25519(uint8_t q[32], const uint8_t n[32], const uint8_t p[32])
{
    static const gf k121665 = {0xDB41, 1};
    uint8_t z[32];
    int64_t x[80], a[16], b[16], c[16], d[16], e[16], f[16];
    for (int i = 0; i < 31; ++i) z[i] = n[i];
    z[31] = uint8_t((n[31] & 127) | 64);
    z[0] &= 248;
    unpack(x, p);
    for (int i = 0; i < 16; ++i) {
        b[i] = x[i];
        d[i] = a[i] = c[i] = 0;
    }
    a[0] = d[0] = 1;
    for (int i = 254; i >= 0; --i) {
        const int64_t r = (z[i >> 3] >> (i & 7)) & 1;
        sel(a, b, r);
        sel(c, d, r);
        add(e, a, c);
        sub(a, a, c);
        add(c, b, d);
        sub(b, b, d);
        sqr(d, e);
        sqr(f, a);
        mul(a, c, a);
        mul(c, b, e);
        add(e, a, c);
        sub(a, a, c);
        sqr(b, a);
        sub(c, d, f);
        mul(a, c, k121665);
        add(a, a, d);
        mul(c, c, a);
        mul(a, d, f);
        mul(d, b, x);
        sqr(b, e);
        sel(a, b, r);
        sel(c, d, r);
    }
    for (int i = 0; i < 16; ++i) {
        x[i + 16] = a[i];
        x[i + 32] = c[i];
        x[i + 48] = b[i];
        x[i + 64] = d[i];
    }
    inv(x + 32, x + 32);
    mul(x + 16, x + 16, x + 32);
    pack(q, x + 16);
    std::memset(z, 0, sizeof z);
}

void x25519Base(uint8_t pub[32], const uint8_t priv[32])
{
    static const uint8_t nine[32] = {9};
    x25519(pub, priv, nine);
}

// --- HMAC / HKDF ------------------------------------------------------------------------------------------
void hmacSha256(uint8_t out[32], const uint8_t *key, size_t keyLen, const uint8_t *msg, size_t msgLen)
{
    uint8_t k[64] = {};
    core::Sha256 h;
    if (keyLen > 64) {
        h.update(key, keyLen);
        const std::string d = h.digest();
        std::memcpy(k, d.data(), 32);
    } else if (keyLen) {
        std::memcpy(k, key, keyLen);
    }
    uint8_t pad[64];
    for (int i = 0; i < 64; ++i) pad[i] = k[i] ^ 0x36;
    h.update(pad, 64);
    h.update(msg, msgLen);
    const std::string inner = h.digest();
    for (int i = 0; i < 64; ++i) pad[i] = k[i] ^ 0x5c;
    h.update(pad, 64);
    h.update(inner);
    const std::string d = h.digest();
    std::memcpy(out, d.data(), 32);
    std::memset(k, 0, sizeof k);
    std::memset(pad, 0, sizeof pad);
}

void hkdfSha256(uint8_t *out, size_t len, const uint8_t *ikm, size_t ikmLen, const uint8_t *salt, size_t saltLen,
                const uint8_t *info, size_t infoLen)
{
    uint8_t prk[32], t[32];
    hmacSha256(prk, salt, saltLen, ikm, ikmLen); // an empty salt is a 32-byte zero key for HMAC: same result
    std::string block;
    size_t done = 0;
    for (uint8_t i = 1; done < len; ++i) {
        block.assign(i == 1 ? "" : std::string(reinterpret_cast<const char *>(t), 32));
        block.append(reinterpret_cast<const char *>(info), infoLen);
        block.push_back(char(i));
        hmacSha256(t, prk, 32, reinterpret_cast<const uint8_t *>(block.data()), block.size());
        const size_t n = std::min<size_t>(32, len - done);
        std::memcpy(out + done, t, n);
        done += n;
    }
    std::memset(prk, 0, sizeof prk);
    std::memset(t, 0, sizeof t);
}

// --- AES-256 (encryption only: GCM never decrypts blocks) -------------------------------------------------
namespace {
uint8_t xtime(uint8_t x) { return uint8_t((x << 1) ^ ((x & 0x80) ? 0x1b : 0)); }

uint8_t gmul(uint8_t a, uint8_t b)
{
    uint8_t r = 0;
    while (b) {
        if (b & 1) r ^= a;
        a = xtime(a);
        b >>= 1;
    }
    return r;
}

// S-box computed once (multiplicative inverse in GF(2^8), then the affine map): no table to mistype
const std::array<uint8_t, 256> &sbox()
{
    static const std::array<uint8_t, 256> s = [] {
        std::array<uint8_t, 256> t{};
        for (int x = 0; x < 256; ++x) {
            uint8_t inv = 0;
            for (int y = 1; y < 256 && x; ++y)
                if (gmul(uint8_t(x), uint8_t(y)) == 1) { inv = uint8_t(y); break; }
            auto rotl = [](uint8_t v, int k) { return uint8_t((v << k) | (v >> (8 - k))); };
            t[size_t(x)] = uint8_t(inv ^ rotl(inv, 1) ^ rotl(inv, 2) ^ rotl(inv, 3) ^ rotl(inv, 4) ^ 0x63);
        }
        return t;
    }();
    return s;
}

struct Aes256 {
    uint8_t rk[240];
    explicit Aes256(const uint8_t key[32])
    {
        const auto &S = sbox();
        std::memcpy(rk, key, 32);
        uint8_t rcon = 1;
        for (int i = 8; i < 60; ++i) {
            uint8_t t[4];
            std::memcpy(t, rk + 4 * (i - 1), 4);
            if (i % 8 == 0) {
                const uint8_t t0 = t[0];
                t[0] = uint8_t(S[t[1]] ^ rcon);
                t[1] = S[t[2]];
                t[2] = S[t[3]];
                t[3] = S[t0];
                rcon = xtime(rcon);
            } else if (i % 8 == 4) {
                for (uint8_t &v : t) v = S[v];
            }
            for (int j = 0; j < 4; ++j) rk[4 * i + j] = uint8_t(rk[4 * (i - 8) + j] ^ t[j]);
        }
    }
    ~Aes256() { std::memset(rk, 0, sizeof rk); }
    void encrypt(uint8_t b[16]) const
    {
        const auto &S = sbox();
        for (int i = 0; i < 16; ++i) b[i] ^= rk[i];
        for (int round = 1; round <= 14; ++round) {
            uint8_t t[16];
            for (int c = 0; c < 4; ++c)
                for (int r = 0; r < 4; ++r) t[r + 4 * c] = S[b[r + 4 * ((c + r) % 4)]]; // SubBytes + ShiftRows
            if (round < 14)
                for (int c = 0; c < 4; ++c) { // MixColumns
                    uint8_t *a = t + 4 * c;
                    const uint8_t a0 = a[0], a1 = a[1], a2 = a[2], a3 = a[3];
                    a[0] = uint8_t(xtime(a0) ^ (xtime(a1) ^ a1) ^ a2 ^ a3);
                    a[1] = uint8_t(a0 ^ xtime(a1) ^ (xtime(a2) ^ a2) ^ a3);
                    a[2] = uint8_t(a0 ^ a1 ^ xtime(a2) ^ (xtime(a3) ^ a3));
                    a[3] = uint8_t((xtime(a0) ^ a0) ^ a1 ^ a2 ^ xtime(a3));
                }
            for (int i = 0; i < 16; ++i) b[i] = uint8_t(t[i] ^ rk[16 * round + i]);
        }
    }
};

// GF(2^128) product of the GHASH (SP 800-38D, algorithm 1)
void gfmul(uint8_t x[16], const uint8_t h[16])
{
    uint8_t z[16] = {}, v[16];
    std::memcpy(v, h, 16);
    for (int i = 0; i < 128; ++i) {
        if (x[i / 8] & (0x80 >> (i % 8)))
            for (int j = 0; j < 16; ++j) z[j] ^= v[j];
        const bool lsb = v[15] & 1;
        for (int j = 15; j > 0; --j) v[j] = uint8_t((v[j] >> 1) | (v[j - 1] << 7));
        v[0] >>= 1;
        if (lsb) v[0] ^= 0xe1;
    }
    std::memcpy(x, z, 16);
}

void ghash(uint8_t s[16], const uint8_t h[16], const std::string &data)
{
    for (size_t off = 0; off < data.size(); off += 16) {
        const size_t n = std::min<size_t>(16, data.size() - off);
        for (size_t i = 0; i < n; ++i) s[i] ^= uint8_t(data[off + i]);
        gfmul(s, h);
    }
}

void inc32(uint8_t c[16])
{
    for (int i = 15; i >= 12; --i)
        if (++c[i]) break;
}

// tag over aad and ciphertext ct; ctr: J0 on input
void gcmTag(const Aes256 &aes, const uint8_t j0[16], const std::string &aad, const std::string &ct, uint8_t tag[16])
{
    uint8_t h[16] = {};
    aes.encrypt(h);
    uint8_t s[16] = {};
    ghash(s, h, aad);
    ghash(s, h, ct);
    uint8_t len[16] = {};
    const uint64_t la = uint64_t(aad.size()) * 8, lc = uint64_t(ct.size()) * 8;
    for (int i = 0; i < 8; ++i) {
        len[7 - i] = uint8_t(la >> (8 * i));
        len[15 - i] = uint8_t(lc >> (8 * i));
    }
    for (int i = 0; i < 16; ++i) s[i] ^= len[i];
    gfmul(s, h);
    uint8_t e[16];
    std::memcpy(e, j0, 16);
    aes.encrypt(e);
    for (int i = 0; i < 16; ++i) tag[i] = uint8_t(s[i] ^ e[i]);
}

std::string ctr(const Aes256 &aes, const uint8_t j0[16], const std::string &in)
{
    uint8_t c[16];
    std::memcpy(c, j0, 16);
    std::string out(in);
    for (size_t off = 0; off < in.size(); off += 16) {
        inc32(c);
        uint8_t k[16];
        std::memcpy(k, c, 16);
        aes.encrypt(k);
        const size_t n = std::min<size_t>(16, in.size() - off);
        for (size_t i = 0; i < n; ++i) out[off + i] = char(uint8_t(in[off + i]) ^ k[i]);
    }
    return out;
}
} // namespace

std::string gcmEncrypt(const uint8_t key[32], const uint8_t iv[12], const std::string &aad, const std::string &plain)
{
    const Aes256 aes(key);
    uint8_t j0[16] = {};
    std::memcpy(j0, iv, 12);
    j0[15] = 1;
    std::string ct = ctr(aes, j0, plain);
    uint8_t tag[16];
    gcmTag(aes, j0, aad, ct, tag);
    ct.append(reinterpret_cast<const char *>(tag), 16);
    return ct;
}

bool gcmDecrypt(const uint8_t key[32], const uint8_t iv[12], const std::string &aad, const std::string &sealed, std::string &plain)
{
    plain.clear();
    if (sealed.size() < 16) return false;
    const Aes256 aes(key);
    uint8_t j0[16] = {};
    std::memcpy(j0, iv, 12);
    j0[15] = 1;
    const std::string ct = sealed.substr(0, sealed.size() - 16);
    uint8_t tag[16];
    gcmTag(aes, j0, aad, ct, tag);
    uint8_t diff = 0; // constant time
    for (int i = 0; i < 16; ++i) diff |= uint8_t(tag[i] ^ uint8_t(sealed[ct.size() + size_t(i)]));
    if (diff) return false;
    plain = ctr(aes, j0, ct);
    return true;
}

// --- Hex and the CONNECTION_SEALED message ----------------------------------------------------------------
std::string toHex(const uint8_t *p, size_t n)
{
    static const char d[] = "0123456789abcdef";
    std::string s;
    s.reserve(2 * n);
    for (size_t i = 0; i < n; ++i) {
        s.push_back(d[p[i] >> 4]);
        s.push_back(d[p[i] & 15]);
    }
    return s;
}

bool fromHex(const std::string &hex, std::string &out)
{
    out.clear();
    if (hex.size() % 2) return false;
    auto v = [](char c) {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    for (size_t i = 0; i < hex.size(); i += 2) {
        const int a = v(hex[i]), b = v(hex[i + 1]);
        if (a < 0 || b < 0) { out.clear(); return false; }
        out.push_back(char(a * 16 + b));
    }
    return true;
}

bool open(const uint8_t devicePriv[32], const uint8_t devicePub[32], const std::string &remotePubHex,
          const std::string &ivHex, const std::string &dataHex, std::string &ssid, std::string &password)
{
    ssid.clear();
    password.clear();
    std::string rpub, iv, data;
    if (!fromHex(remotePubHex, rpub) || rpub.size() != 32 || !fromHex(ivHex, iv) || iv.size() != 12 ||
        !fromHex(dataHex, data) || data.size() < 17 || data.size() > 16 + 32 + 1 + 64)
        return false;
    uint8_t shared[32];
    x25519(shared, devicePriv, reinterpret_cast<const uint8_t *>(rpub.data()));
    uint8_t any = 0;
    for (uint8_t b : shared) any |= b;
    if (!any) return false; // low-order point from the remote: no secret
    uint8_t salt[64], key[32];
    std::memcpy(salt, devicePub, 32);
    std::memcpy(salt + 32, rpub.data(), 32);
    static const char info[] = "AmbiVision Wi-Fi v1";
    hkdfSha256(key, 32, shared, 32, salt, 64, reinterpret_cast<const uint8_t *>(info), sizeof info - 1);
    std::string plain;
    const bool ok = gcmDecrypt(key, reinterpret_cast<const uint8_t *>(iv.data()), "CONNECTION_SEALED", data, plain);
    std::memset(shared, 0, sizeof shared);
    std::memset(key, 0, sizeof key);
    if (!ok) return false;
    const size_t z = plain.find('\0');
    if (z == std::string::npos || z == 0 || z > 32 || plain.size() - z - 1 > 64 ||
        plain.find('\0', z + 1) != std::string::npos) {
        std::fill(plain.begin(), plain.end(), '\0');
        return false;
    }
    ssid = plain.substr(0, z);
    password = plain.substr(z + 1);
    std::fill(plain.begin(), plain.end(), '\0');
    return true;
}

} // namespace seal
