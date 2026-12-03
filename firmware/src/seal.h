// Sealed Wi-Fi credentials (CONNECTION_SEALED). The setup access point "ambivisionpro" is open: anyone
// nearby can join it and read the traffic, so the remote does not send the home Wi-Fi password in clear.
//
// Scheme (same as public/seal.js; WebCrypto on the remote side):
//   - the device has an X25519 key pair, renewed at each start (never saved); it publishes the public
//     key in the "5" answer: WIFI_SEAL= {64 hex};
//   - the remote makes its own one-time X25519 pair, and computes shared = X25519(remote, device);
//   - key = HKDF-SHA256(ikm = shared, salt = devicePub || remotePub, info = "AmbiVision Wi-Fi v1", 32 bytes);
//   - the remote sends CONNECTION_SEALED={remotePub hex}{iv hex, 12 bytes}{AES-256-GCM ciphertext + tag hex},
//     with AAD = "CONNECTION_SEALED" and plaintext = SSID (UTF-8) + '\0' + password (UTF-8).
// It protects against passive listening on the open network, not against an active impostor (nothing on
// the device can show a fingerprint to compare).
//
// PURE module (no OS dependency), tested on the host: tests/test_seal.cpp (RFC 7748 vectors, and vectors made
// by Node's crypto for HKDF, AES-GCM and the whole scheme).
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>

namespace seal {

// X25519 (RFC 7748): out = scalar · point (u coordinate, 32 bytes little-endian)
void x25519(uint8_t out[32], const uint8_t scalar[32], const uint8_t point[32]);
void x25519Base(uint8_t pub[32], const uint8_t priv[32]); // priv · 9

void hmacSha256(uint8_t out[32], const uint8_t *key, size_t keyLen, const uint8_t *msg, size_t msgLen);
// HKDF-SHA256 (RFC 5869), len <= 255 × 32
void hkdfSha256(uint8_t *out, size_t len, const uint8_t *ikm, size_t ikmLen, const uint8_t *salt, size_t saltLen,
                const uint8_t *info, size_t infoLen);

// AES-256-GCM with a 12-byte IV and a 16-byte tag appended to the ciphertext.
std::string gcmEncrypt(const uint8_t key[32], const uint8_t iv[12], const std::string &aad, const std::string &plain);
// false if the tag does not match (plain left empty)
bool gcmDecrypt(const uint8_t key[32], const uint8_t iv[12], const std::string &aad, const std::string &sealed, std::string &plain);

std::string toHex(const uint8_t *p, size_t n);
bool fromHex(const std::string &hex, std::string &out); // false on odd length or non-hex character

// Device side: opens CONNECTION_SEALED={remotePub}{iv}{data}. false if anything is malformed, the tag does
// not match, or the SSID is empty / longer than 32 bytes / the password longer than 64 bytes.
bool open(const uint8_t devicePriv[32], const uint8_t devicePub[32], const std::string &remotePubHex,
          const std::string &ivHex, const std::string &dataHex, std::string &ssid, std::string &password);

} // namespace seal
