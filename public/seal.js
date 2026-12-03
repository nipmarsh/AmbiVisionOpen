// Sealed Wi-Fi credentials (CONNECTION_SEALED): the setup access point "ambivisionpro" is open, so the home
// Wi-Fi password is not sent in clear. Same scheme as firmware/src/seal.h:
//   one-time X25519 pair; shared = X25519(ours, device key from WIFI_SEAL);
//   key = HKDF-SHA256(shared, salt = devicePub || ourPub, info = "AmbiVision Wi-Fi v1");
//   AES-256-GCM, 12-byte IV, AAD "CONNECTION_SEALED", plaintext = SSID (UTF-8) \0 password (UTF-8).
// WebCrypto only (browsers, phone WebViews, Node 20+): no dependency.

const subtle = () => globalThis.crypto?.subtle;
const hex = (b) => [...new Uint8Array(b)].map((x) => x.toString(16).padStart(2, '0')).join('');
const unhex = (s) => new Uint8Array(s.match(/../g).map((h) => parseInt(h, 16)));

/** true if this platform can seal (X25519 in WebCrypto). */
export async function canSeal() {
  try {
    if (!subtle()) return false;
    await subtle().generateKey({ name: 'X25519' }, false, ['deriveBits']);
    return true;
  } catch { return false; }
}

/**
 * Seals ssid/password for the device whose WIFI_SEAL key is devicePubHex (64 hex).
 * Returns { pub, iv, data } (hex), the three groups of CONNECTION_SEALED.
 * `fixed` (tests only): { priv: PKCS#8 bytes, iv: 12 bytes } instead of random values.
 */
export async function sealWifi(devicePubHex, ssid, password, fixed = null) {
  if (!/^[0-9a-f]{64}$/i.test(devicePubHex || '')) throw new Error('No valid device key');
  const s = subtle();
  const enc = new TextEncoder();
  const plain = new Uint8Array([...enc.encode(ssid), 0, ...enc.encode(password)]);
  if (enc.encode(ssid).length > 32 || enc.encode(password).length > 64) throw new Error('SSID or password too long');
  let priv, pubRaw;
  if (fixed) {
    priv = await s.importKey('pkcs8', fixed.priv, { name: 'X25519' }, true, ['deriveBits']);
    const jwk = await s.exportKey('jwk', priv);
    pubRaw = await s.exportKey('raw', await s.importKey('jwk', { kty: jwk.kty, crv: jwk.crv, x: jwk.x }, { name: 'X25519' }, true, []));
  } else {
    const kp = await s.generateKey({ name: 'X25519' }, true, ['deriveBits']);
    priv = kp.privateKey;
    pubRaw = await s.exportKey('raw', kp.publicKey);
  }
  const devPub = unhex(devicePubHex);
  const devKey = await s.importKey('raw', devPub, { name: 'X25519' }, false, []);
  const shared = await s.deriveBits({ name: 'X25519', public: devKey }, priv, 256);
  const ikm = await s.importKey('raw', shared, 'HKDF', false, ['deriveKey']);
  const salt = new Uint8Array([...devPub, ...new Uint8Array(pubRaw)]);
  const key = await s.deriveKey({ name: 'HKDF', hash: 'SHA-256', salt, info: enc.encode('AmbiVision Wi-Fi v1') },
    ikm, { name: 'AES-GCM', length: 256 }, false, ['encrypt']);
  const iv = fixed ? fixed.iv : globalThis.crypto.getRandomValues(new Uint8Array(12));
  const data = await s.encrypt({ name: 'AES-GCM', iv, additionalData: enc.encode('CONNECTION_SEALED') }, key, plain);
  plain.fill(0);
  return { pub: hex(pubRaw), iv: hex(iv), data: hex(data) };
}
