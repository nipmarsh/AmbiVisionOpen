// Sealed Wi-Fi credentials (seal.h): RFC 7748 vectors for X25519, and vectors produced by Node's crypto for
// HKDF, AES-256-GCM and the whole CONNECTION_SEALED message made by public/seal.js.
#include "../src/seal.h"
#include "check.h"
#include <cstring>

static std::string unhex(const std::string &h)
{
    std::string s;
    seal::fromHex(h, s);
    return s;
}
static const uint8_t *u8(const std::string &s) { return reinterpret_cast<const uint8_t *>(s.data()); }

int main()
{
    // X25519, RFC 7748 section 5.2 (one iteration) and 6.1 (Diffie-Hellman)
    {
        uint8_t out[32];
        seal::x25519(out, u8(unhex("a546e36bf0527c9d3b16154b82465edd62144c0ac1fc5a18506a2244ba449ac4")),
                     u8(unhex("e6db6867583030db3594c1a424b15f7c726624ec26b3353b10a903a6d0ab1c4c")));
        CHECK(seal::toHex(out, 32) == "c3da55379de9c6908e94ea4df28d084f32eccf03491c71f754b4075577a28552");
        const std::string a = unhex("77076d0a7318a57d3c16c17251b26645df4c2f87ebc0992ab177fba51db92c2a");
        const std::string b = unhex("5dab087e624a8a4b79e17f8b83800ee66f3bb1292618b6fd1c2f8b27ff88e0eb");
        uint8_t pa[32], pb[32], s1[32], s2[32];
        seal::x25519Base(pa, u8(a));
        seal::x25519Base(pb, u8(b));
        CHECK(seal::toHex(pa, 32) == "8520f0098930a754748b7ddcb43ef75a0dbf3a0d26381af4eba4a98eaa9b4e6a");
        CHECK(seal::toHex(pb, 32) == "de9edb7d7b7dc1b4d35b61c2ece435373f8343c85b78674dadfc7e146f882b4f");
        seal::x25519(s1, u8(a), pb);
        seal::x25519(s2, u8(b), pa);
        CHECK(seal::toHex(s1, 32) == "4a5d9d5ba4ce2de1728e3bf480350f25e07e21c947d19e3376f09b3c1e161742");
        CHECK(std::memcmp(s1, s2, 32) == 0);
    }

    // HKDF-SHA256 (Node: crypto.hkdfSync), 42 bytes (two blocks)
    {
        uint8_t ikm[32], out[42];
        std::memset(ikm, 7, 32);
        const std::string salt = unhex("0102030405");
        static const char info[] = "AmbiVision Wi-Fi v1";
        seal::hkdfSha256(out, 42, ikm, 32, u8(salt), salt.size(), reinterpret_cast<const uint8_t *>(info), sizeof info - 1);
        CHECK(seal::toHex(out, 42) == "1e131b84a62cf5b849b62103502abb3fb9784cc187a6a01aa84d81a65e4159494241dfebf42846038c36");
    }

    // AES-256-GCM (Node: createCipheriv), 37 bytes (partial last block), then tampering
    {
        uint8_t key[32];
        for (int i = 0; i < 32; ++i) key[i] = uint8_t(i);
        const std::string iv = unhex("000102030405060708090a0b");
        const std::string plain = std::string("Livebox-1234") + '\0' + "mot de passe tr\xc3\xa8s secret";
        const std::string want = "0b6ba07ea78aba36bc73a4bfb1841719a3b2e214801a2c0f5d4791f7dec173927275cd8ecab50839718a9613d7b2629ab610626216b1";
        const std::string ct = seal::gcmEncrypt(key, u8(iv), "CONNECTION_SEALED", plain);
        CHECK(seal::toHex(u8(ct), ct.size()) == want);
        std::string back;
        CHECK(seal::gcmDecrypt(key, u8(iv), "CONNECTION_SEALED", ct, back));
        CHECK(back == plain);
        std::string bad = ct;
        bad[3] = char(bad[3] ^ 1);
        CHECK(!seal::gcmDecrypt(key, u8(iv), "CONNECTION_SEALED", bad, back));
        CHECK(back.empty());
        CHECK(!seal::gcmDecrypt(key, u8(iv), "CONNECTION_PROP", ct, back)); // other AAD
        CHECK(!seal::gcmDecrypt(key, u8(iv), "CONNECTION_SEALED", ct.substr(0, 10), back));
    }

    // Whole message, as made by public/seal.js (fixed remote key and IV)
    {
        const std::string dev = unhex("58a1b6c0de2f17f0aa55f9a7c3e1d2b4968574a3b2c1d0e9f8a7b6c5d4e3f201");
        uint8_t pub[32];
        seal::x25519Base(pub, u8(dev));
        CHECK(seal::toHex(pub, 32) == "59c3c610fb7bfa60ec863811d1035b4633f9f1a3492a87272371ee6fd4d28c39");
        const std::string rpub = "3394c52a3cacca832d9f6daee3e186f7a196ac1049b3e75daeffa8f99bd8550b";
        const std::string iv = "090909090909090909090909";
        const std::string data =
            "3e9a88916c1a236cf189286b1b2c1cba95ab42978759c9473bc906bd51666ac926cbc586650ee0a58118912545b7176826e7a7be";
        std::string ssid, pw;
        CHECK(seal::open(u8(dev), pub, rpub, iv, data, ssid, pw));
        CHECK(ssid == "Livebox-\xc3\xa9");
        CHECK(pw == "mot de passe tr\xc3\xa8s secret");
        // another device key, a modified byte, a bad IV, non-hex, a low-order point: refused
        uint8_t other[32];
        std::memcpy(other, dev.data(), 32);
        other[0] ^= 8;
        CHECK(!seal::open(other, pub, rpub, iv, data, ssid, pw));
        CHECK(ssid.empty() && pw.empty());
        std::string d2 = data;
        d2[10] = d2[10] == '0' ? '1' : '0';
        CHECK(!seal::open(u8(dev), pub, rpub, iv, d2, ssid, pw));
        CHECK(!seal::open(u8(dev), pub, rpub, "0909", data, ssid, pw));
        CHECK(!seal::open(u8(dev), pub, rpub, iv, data + "zz", ssid, pw));
        CHECK(!seal::open(u8(dev), pub, std::string(64, '0'), iv, data, ssid, pw));
    }

    // Round trip with an empty password (open network) and limits
    {
        uint8_t dev[32], pub[32], rem[32], rpub[32];
        for (int i = 0; i < 32; ++i) { dev[i] = uint8_t(3 * i + 1); rem[i] = uint8_t(200 - i); }
        seal::x25519Base(pub, dev);
        seal::x25519Base(rpub, rem);
        auto make = [&](const std::string &plain) {
            uint8_t shared[32], salt[64], key[32];
            seal::x25519(shared, rem, pub);
            std::memcpy(salt, pub, 32);
            std::memcpy(salt + 32, rpub, 32);
            static const char info[] = "AmbiVision Wi-Fi v1";
            seal::hkdfSha256(key, 32, shared, 32, salt, 64, reinterpret_cast<const uint8_t *>(info), sizeof info - 1);
            const uint8_t iv[12] = {1, 2, 3};
            const std::string ct = seal::gcmEncrypt(key, iv, "CONNECTION_SEALED", plain);
            return seal::toHex(u8(ct), ct.size());
        };
        const std::string rp = seal::toHex(rpub, 32), iv = "010203000000000000000000";
        std::string ssid, pw;
        CHECK(seal::open(dev, pub, rp, iv, make(std::string("Cafe") + '\0'), ssid, pw));
        CHECK(ssid == "Cafe" && pw.empty());
        CHECK(!seal::open(dev, pub, rp, iv, make(std::string("") + '\0' + "password"), ssid, pw));  // no SSID
        CHECK(!seal::open(dev, pub, rp, iv, make("no separator"), ssid, pw));
        CHECK(!seal::open(dev, pub, rp, iv, make(std::string(33, 'S') + '\0' + "x"), ssid, pw)); // SSID > 32
        CHECK(seal::open(dev, pub, rp, iv, make(std::string(32, 'S') + '\0' + std::string(64, 'p')), ssid, pw));
        CHECK(!seal::open(dev, pub, rp, iv, make(std::string("a") + '\0' + "b" + '\0' + "c"), ssid, pw));
    }

    return report("seal");
}
