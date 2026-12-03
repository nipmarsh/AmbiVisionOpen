// MagicLink protocol tests (plain C++, builds on the host): make -C firmware/tests
#include "../src/curves_tables.h"
#include "../src/magiclink_proto.h"
#include "check.h"

using namespace ml;

static Bytes B(std::initializer_list<int> l)
{
    Bytes b;
    for (int v : l) b.push_back(uint8_t(v));
    return b;
}


// Straightforward implementation of encodeLeds (intermediate array), bit-exact reference of the
// optimised version (direct table access, no allocation)
static Bytes refEncode(const StripLayout &s, const SideLuts &luts, const Bytes &rgb, bool color24bit, uint8_t colorCurve)
{
    const unsigned n = s.total();
    if (n == 0 || rgb.size() < size_t(n) * 3) return Bytes();
    Bytes mapped(size_t(n) * 3);
    const unsigned bounds[4] = {s.left, s.left + s.top, s.left + s.top + s.right, n};
    unsigned side = 0;
    for (unsigned i = 0; i < n; ++i) {
        while (side < 3 && i >= bounds[side]) ++side;
        const unsigned j = (i + s.offset) % n;
        for (int c = 0; c < 3; ++c) mapped[j * 3 + c] = luts.lut[side][c][rgb[i * 3 + c]];
    }
    if (s.halving > 1) {
        const unsigned m = s.outputCount();
        Bytes half(size_t(m) * 3);
        for (unsigned k = 0; k < m; ++k)
            for (int c = 0; c < 3; ++c) {
                const unsigned a = 2 * k, b = (2 * k + 1) % n;
                half[k * 3 + c] = uint8_t((mapped[a * 3 + c] + mapped[b * 3 + c]) >> 1);
            }
        mapped.swap(half);
    }
    Bytes out;
    const size_t m = mapped.size() / 3;
    if (color24bit) {
        using namespace curves;
        const uint8_t *tr = rgb0R, *tg = rgb0G, *tb = rgb0B;
        switch (colorCurve & 0x0E) {
        case 2: tr = rgb2R; tg = rgb2G; tb = rgb2B; break;
        case 4: tr = rgb4R; tg = rgb4G; tb = rgb4B; break;
        case 8: tr = rgb8R; tg = rgb8G; tb = rgb8B; break;
        default: break;
        }
        if (s.rgbw) tg = tb = tr;
        out.resize(m * 3);
        for (size_t k = 0; k < m; ++k) {
            uint8_t v[3] = {tg[mapped[k * 3 + 1]], tr[mapped[k * 3]], tb[mapped[k * 3 + 2]]};
            for (int c = 0; c < 3; ++c) out[k * 3 + c] = v[c] == END ? END_ESC : v[c];
        }
    } else {
        out.resize(m * 2);
        for (size_t k = 0; k < m; ++k) {
            const uint8_t r = mapped[k * 3] & 0x1F, g = mapped[k * 3 + 1] & 0x1F, b = mapped[k * 3 + 2] & 0x1F;
            uint8_t b0 = uint8_t(r | (g << 6));
            uint8_t b1 = uint8_t((g >> 2) | ((b & 0x1F) << 3));
            out[k * 2] = b0 == END ? 0xD5 : b0;
            out[k * 2 + 1] = b1 == END ? 0xFD : b1;
        }
    }
    return out;
}

// Reproducible pseudo-random generator (xorshift32)
static uint32_t rnd()
{
    static uint32_t x = 2463534242u;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    return x;
}

static void testOptimized()
{
    // Table CRC (slicing-by-4) = bitwise CRC, all lengths 0..300, two masks
    int bad = 0;
    for (int len = 0; len <= 300; ++len)
        for (int mask = 0; mask < 2; ++mask) {
            Bytes d(static_cast<size_t>(len));
            for (uint8_t &b : d) b = uint8_t(rnd());
            if (crc(d.data(), d.size(), mask != 0) != crcBitwise(d.data(), d.size(), mask != 0)) ++bad;
        }
    CHECK_EQ(bad, 0);
    CHECK_EQ(crcBitwise(reinterpret_cast<const uint8_t *>("12345678"), 8, false), 0x49e3c2fbu);

    // Encoding without an intermediate array = reference implementation, random layouts
    int encBad = 0;
    Bytes out;
    for (int t = 0; t < 400; ++t) {
        StripLayout s;
        s.left = rnd() % 60; s.top = rnd() % 90; s.right = rnd() % 60; s.bottom = rnd() % 90;
        if (t % 7 == 0) s.top = 0;
        s.offset = rnd() % 700;
        s.halving = (t % 3 == 0) ? 2 : 1;
        s.rgbw = t % 5 == 0;
        const bool b24 = t % 2 == 0;
        const uint8_t curve = uint8_t(t % 4 * 2);
        SideLuts l;
        for (int sd = 0; sd < 4; ++sd)
            for (int c = 0; c < 3; ++c)
                for (int i = 0; i < 256; ++i) l.lut[sd][c][i] = uint8_t(b24 ? rnd() : rnd() % 32);
        Bytes rgb(size_t(s.total()) * 3 + (t % 4 == 1 ? 3 : 0));
        for (uint8_t &b : rgb) b = uint8_t(rnd());
        encodeLeds(s, l, rgb, b24, curve, out); // buffer reused from one try to the next
        if (out != refEncode(s, l, rgb, b24, curve) || out != encodeLeds(s, l, rgb, b24, curve)) ++encBad;
    }
    CHECK_EQ(encBad, 0);
    // Picture too short: output emptied
    StripLayout s4;
    s4.left = 2;
    SideLuts id;
    id.identity();
    encodeLeds(s4, id, B({1, 2, 3}), true, 0, out);
    CHECK(out.empty());

    // Frame written in place = returned frame, buffer reused (different sizes)
    LinkOptions o;
    o.firmware = 7;
    o.smoothingFlag = true;
    Bytes f;
    for (int t = 0; t < 50; ++t) {
        Bytes d(size_t(rnd() % 700));
        for (uint8_t &b : d) b = uint8_t(rnd());
        const size_t len = d.size() + rnd() % 5;
        o.mask4bit = t & 1;
        ledFrame(o, d, len, uint8_t(t), f);
        CHECK(f == ledFrame(o, d, len, uint8_t(t)));
    }

    // Plan filled in place = returned plans
    PacingPlan p;
    for (size_t bytes : {size_t(10), size_t(429), size_t(639), size_t(1542)})
        for (int wifi = 0; wifi < 2; ++wifi) {
            plan(p, PACING_ORIGIN, 0, bytes, 210, 8, wifi != 0);
            CHECK(p.pauses == planOrigin(bytes, 8, wifi != 0).pauses && p.preGapMs == planOrigin(bytes, 8, wifi != 0).preGapMs);
            plan(p, PACING_FAST, 0, bytes, 210, 8, wifi != 0);
            CHECK(p.pauses == planFast(bytes, 210, wifi != 0).pauses && p.preGapMs == planFast(bytes, 210, wifi != 0).preGapMs);
            plan(p, PACING_FIXED2, 0, bytes, 210, 8, wifi != 0);
            CHECK(p.pauses == planFixed2(bytes, wifi != 0).pauses && p.cycleMs() == planFixed2(bytes, wifi != 0).cycleMs());
            for (int l = 0; l <= AUTO_MAX_LEVEL; ++l) {
                plan(p, PACING_AUTO, l, bytes, 400, 12, wifi != 0);
                const PacingPlan a = planAuto(l, bytes, 400, 12, wifi != 0);
                CHECK(p.pauses == a.pauses && p.preGapMs == a.preGapMs);
            }
        }
}

int main()
{
    // CRC: CRC-32/MPEG-2 (reference values computed in Python), padding to 4 bytes
    const uint8_t s8[] = {'1', '2', '3', '4', '5', '6', '7', '8'};
    CHECK_EQ(crc(s8, 8, false), 0x49e3c2fbu);
    const uint8_t s9[] = {'1', '2', '3', '4', '5', '6', '7', '8', '9'};
    CHECK_EQ(crc(s9, 9, false), 0xae24e09du); // = MPEG-2 of "123456789" + 3 zeros
    const uint8_t m[] = {0x12, 0x34, 0x56, 0x78};
    CHECK_EQ(crc(m, 4, true), 0xa72c42f0u);   // masque 0xF0

    // LED frame, old firmware: AB CD 11 <smoothing> data F5
    LinkOptions old;
    old.firmware = 3;
    CHECK(ledFrame(old, B({1, 2, 3}), 4, 5) == B({0xAB, 0xCD, 0x11, 5, 1, 2, 3, 0, 0xF5}));
    CHECK(ledFrame(old, B({1, 2}), 2, 0x40) == B({0xAB, 0xCD, 0x10, 0, 1, 2, 0xF5}));

    // fw >= 5 with smoothingFlag: bit 7 of the sub-code + little-endian CRC before F5
    LinkOptions nw;
    nw.firmware = 5;
    nw.smoothingFlag = true;
    Bytes f = ledFrame(nw, B({'1', '2', '3', '4', '5', '6', '7', '8'}), 8, 3);
    CHECK_EQ(f.size(), size_t(4 + 8 + 4 + 1));
    CHECK_EQ(f[3], 0x83);
    CHECK(Bytes(f.begin() + 12, f.end()) == B({0xfb, 0xc2, 0xe3, 0x49, 0xF5}));
    // fw >= 5 without any flag: CRC slot present but zero
    LinkOptions plain;
    plain.firmware = 6;
    f = ledFrame(plain, B({7}), 1, 0x81);
    CHECK(f == B({0xAB, 0xCD, 0x10, 0x00, 7, 0, 0, 0, 0, 0xF5}));

    // Configuration frame: cmd 4 / 8 / 0x40 depending on the LED count
    CHECK(configFrame(old, 100, 0x22, 3) == B({0xAB, 0xCD, 0x04, 100, 0x22, 0, 0, 0xF5}));
    CHECK(configFrame(old, 200, 0x22, 1) == B({0xAB, 0xCD, 0x08, 200 - 128, 0x22, 0xF5}));
    CHECK(configFrame(old, 300, 0x22, 1) == B({0xAB, 0xCD, 0x40, uint8_t(44 - 128), 0x22, 0xF5}));

    Config cfg;
    cfg.colorCurve = 4;
    cfg.color24bit = true;
    cfg.advanced = true;
    CHECK_EQ(cfg.byte(), 0xA4);

    CHECK_EQ(chunks(Bytes(300, 1)).size(), size_t(3));
    CHECK_EQ(chunks(Bytes(300, 1))[2].size(), size_t(46));

    // 24-bit encoding: start rotation, G R B order, curve 0 (R identity), F5 escaped
    StripLayout s;
    s.left = 1; s.top = 1; s.right = 1; s.bottom = 1;
    s.offset = 1;
    SideLuts id;
    id.identity();
    Bytes rgb = B({10, 0, 0, 20, 0, 0, 30, 0, 0, 0xF5, 0, 0});
    Bytes out = encodeLeds(s, id, rgb, true, 0);
    CHECK_EQ(out.size(), size_t(12));
    CHECK_EQ(out[1], 0xF4); // logical LED 3 (R = F5) -> position 0, R escaped
    CHECK_EQ(out[4], 10);   // logical LED 0 -> position 1
    CHECK_EQ(out[7], 20);
    CHECK_EQ(out[10], 30);

    // Half mode, odd count: 3 LEDs -> 2 outputs, the last one averaged with the first one
    StripLayout h;
    h.left = 3;
    h.halving = 2;
    out = encodeLeds(h, id, B({10, 0, 0, 20, 0, 0, 40, 0, 0}), true, 0);
    CHECK_EQ(out.size(), size_t(6));
    CHECK_EQ(out[1], 15);
    CHECK_EQ(out[4], 25);

    // 16-bit encoding (5-bit values): R | G<<6, G>>2 | B<<3
    StripLayout one;
    one.left = 1;
    out = encodeLeds(one, id, B({0x1F, 0x1F, 0x1F}), false, 0);
    CHECK(out == B({0xDF, 0xFF}));
    out = encodeLeds(one, id, B({0x15, 0x03, 0x1E}), false, 0); // 0x15|0xC0 = 0xD5; (0)|0xF0 = 0xF0
    CHECK(out == B({0xD5, 0xF0}));

    // Tables: gamma 100, neutral brightness -> 8-bit identity; 5 bits otherwise; SCALE ceiling
    LutParams lp;
    SideLuts l;
    buildLuts(l, lp, true, 5, false);
    CHECK_EQ(l.lut[0][0][200], 200);
    // low-level balance (RGB, 8 bits): red untouched, green/blue faded below 24, 75 % at 8 and below
    CHECK_EQ(lowLevelBalance(0, 8), 8); CHECK_EQ(lowLevelBalance(1, 30), 30); CHECK_EQ(lowLevelBalance(2, 24), 24);
    CHECK_EQ(lowLevelBalance(1, 8), 6); CHECK_EQ(lowLevelBalance(2, 4), 3); CHECK_EQ(lowLevelBalance(1, 16), 14);
    CHECK_EQ(lowLevelBalance(2, 0), 0);
    CHECK_EQ(l.lut[0][1][8], 6); CHECK_EQ(l.lut[0][0][8], 8); CHECK_EQ(l.lut[0][1][100], 100);
    buildLuts(l, lp, false, 5, false);
    CHECK_EQ(l.lut[2][1][255], 31);
    lp.limit[2] = 100;
    lp.side[3] = 25;
    buildLuts(l, lp, true, 6, false);
    CHECK_EQ(l.lut[1][2][255], 100);
    CHECK_EQ(l.lut[3][0][200], 100);

    // Controller statuses
    uint8_t st[10] = {0x04, 0xCA, 7, 0x01, 120, 0x32, 0x85, 9, 0, 0};
    st[8] = st[3] ^ st[5];
    st[9] = st[4] ^ st[7];
    Status ss = parseStatus10(st, 10, 7);
    CHECK(ss.valid);
    CHECK_EQ(ss.ledCount, 120u);
    CHECK_EQ(ss.halving, 2u);
    CHECK(ss.color24bit);
    CHECK_EQ(ss.smoothing, 5);
    ss = parseStatus10(st, 10, 9);
    CHECK_EQ(ss.ledCount, 120u + 0xFF);
    st[9] ^= 1;
    CHECK(!parseStatus10(st, 10, 7).valid);

    uint8_t id15[15] = {0x04, 0xCA, 9, 1, 0x2C, 0x01, 0x23, 4, 2, 0x20, 0, 0, 0, 'A', 0};
    for (int i = 2; i <= 13; ++i) id15[14] ^= id15[i];
    ss = parseStatus15(id15, 15);
    CHECK(ss.valid);
    CHECK_EQ(ss.ledCount, 300u);
    CHECK_EQ(ss.halving, 2u);

    // --- 16 bits: values beyond 5 bits no longer overflow into green (0x1F mask)
    out = encodeLeds(one, id, B({0xFF, 0x00, 0x00}), false, 0);
    CHECK(out == B({0x1F, 0x00}));
    // Picture size too small: nothing (no black frame)
    CHECK(encodeLeds(s, id, B({1, 2, 3}), true, 0).empty());

    // --- Search of status frames in the stream (stray bytes, truncated frame, wrong XOR)
    {
        uint8_t a[10] = {0x04, 0xCA, 7, 0x01, 120, 0x20, 0x05, 9, 0, 0};
        a[8] = a[3] ^ a[5];
        a[9] = a[4] ^ a[7];
        Bytes stream = B({0x11, 0x04, 0xCA, 0x99}); // false start
        Bytes bad(a, a + 10);
        bad[9] ^= 0xFF;
        stream.insert(stream.end(), bad.begin(), bad.end());
        stream.insert(stream.end(), a, a + 10);
        stream.insert(stream.end(), a, a + 4); // start of a truncated frame
        StatusScanner sc;
        uint8_t fw = 0;
        std::vector<Status> got = sc.feed(stream.data(), stream.size(), fw);
        CHECK_EQ(got.size(), size_t(1));
        CHECK_EQ(fw, 7);
        CHECK(sc.buf.size() <= 9);
        got = sc.feed(a + 4, 6, fw); // end of the truncated frame
        CHECK_EQ(got.size(), size_t(1));
        CHECK(got.size() == 1 && got[0].ledCount == 120u && got[0].color24bit);
        // Two frames stuck together, then a lot of noise: bounded buffer
        Bytes two(a, a + 10);
        two.insert(two.end(), a, a + 10);
        CHECK_EQ(sc.feed(two.data(), two.size(), fw).size(), size_t(2));
        Bytes noise(1000, 0x04);
        CHECK(sc.feed(noise.data(), noise.size(), fw).empty());
        CHECK(sc.buf.size() <= 9);
        // The decoded version is used to interpret the next frame (fw >= 9: +0xFF if cfg & 0x10)
        uint8_t c9[10] = {0x04, 0xCA, 9, 0x01, 45, 0x10, 0, 0, 0, 0};
        c9[8] = c9[3] ^ c9[5];
        c9[9] = c9[4] ^ c9[7];
        Bytes seq(c9, c9 + 10);
        seq.insert(seq.end(), c9, c9 + 10);
        StatusScanner sc2;
        fw = 7;
        got = sc2.feed(seq.data(), seq.size(), fw);
        CHECK_EQ(got.size(), size_t(2));
        CHECK(got.size() == 2 && got[0].ledCount == 45u && got[1].ledCount == 45u + 0xFF);
    }

    // --- Known LED count, configuration mask
    CHECK_EQ(hwLedCount(44, 7, 300), 300u);  // fw < 9: low byte
    CHECK_EQ(hwLedCount(45, 7, 300), 45u);
    CHECK_EQ(hwLedCount(299, 9, 300), 300u); // fw >= 9: +0xFF as reported, difference of 1 tolerated
    CHECK_EQ(hwLedCount(210, 9, 210), 210u);
    CHECK_EQ(configMask(1), 0x97);
    CHECK_EQ(configMask(3), 0x87);
    CHECK_EQ(configMask(4), 0x81);
    CHECK_EQ(configMask(7), 0xFF);

    // --- "Half" mode: the status carries the FULL count, the payload is halved once,
    //     the configuration is only adopted with the full count
    {
        Status hs;
        hs.ledCount = 211;
        hs.halving = 2;
        hs.config = 0x80;
        CHECK(halvingActive(hs, 7));
        CHECK(!halvingActive(hs, 9));                 // fw > 8: length not halved
        CHECK_EQ(payloadLeds(hs, 7, 211), 106u);       // (211 & 1) + (211 >> 1)
        CHECK_EQ(payloadLeds(hs, 9, 211), 211u);
        CHECK(configAdopted(hs, 7, 0x80, 211));
        // Controller already announcing (total+1)/2: NOT adopted (otherwise payload 53 instead of 106)
        hs.ledCount = 106;
        CHECK(!configAdopted(hs, 7, 0x80, 211));
        CHECK_EQ(payloadLeds(hs, 7, 211), 53u);
        // Encoding consistent with the length: (n+1)/2 colours = payloadLeds of the full count
        hs.ledCount = 211;
        StripLayout hl;
        hl.left = 50; hl.top = 56; hl.right = 50; hl.bottom = 55;
        hl.halving = 2;
        CHECK_EQ(encodeLeds(hl, id, Bytes(211 * 3, 9), false, 0).size(), size_t(payloadLeds(hs, 7, 211)) * 2);
        // Without halving: known count as is, byte compared according to the version
        Status ns;
        ns.ledCount = 210;
        ns.config = 0x80;
        CHECK_EQ(payloadLeds(ns, 7, 210), 210u);
        CHECK(configAdopted(ns, 7, 0x80, 210));
        CHECK(!configAdopted(ns, 7, 0xA0, 210));
        CHECK(configAdopted(ns, 4, 0xA0, 210)); // fw 4: only bits 0x81 count
        CHECK(!configAdopted(ns, 7, 0x80, 211));
    }

    // --- Per-side gains: rounding, negative -> 0, ceiling
    {
        SideLuts g;
        g.identity();
        int gain[4][3];
        for (auto &sd : gain)
            for (int &v : sd) v = 100;
        gain[0][0] = 150;
        gain[1][1] = -20;
        gain[2][2] = 33;
        applyZoneGains(g, gain, 255);
        CHECK_EQ(g.lut[0][0][100], 150);
        CHECK_EQ(g.lut[0][0][200], 255);
        CHECK_EQ(g.lut[1][1][200], 0);
        CHECK_EQ(g.lut[2][2][10], 3);  // 3,3 arrondi
        CHECK_EQ(g.lut[2][2][200], 66);
        CHECK_EQ(g.lut[3][0][77], 77);
        SideLuts g5;
        for (int sd = 0; sd < 4; ++sd)
            for (int c = 0; c < 3; ++c)
                for (int i = 0; i < 256; ++i) g5.lut[sd][c][i] = uint8_t(i >> 3);
        applyZoneGains(g5, gain, 31);
        CHECK_EQ(g5.lut[0][0][255], 31);
    }

    // --- Original pacing: 210 LEDs in 16 bits = 4 + 420 + 4 + 1 = 429 bytes -> 4 packets
    {
        PacingPlan o = planOrigin(429, 8, false);
        CHECK_EQ(o.preGapMs, 23);
        CHECK(o.pauses == std::vector<int>({15, 30, 45, 60}));
        CHECK_EQ(o.cycleMs(), 173); // ≈ 5.8 frames/s, as measured
        CHECK_EQ(planOrigin(639, 8, false).cycleMs(), 23 + 15 + 30 + 45 + 60 + 75 + 90); // 24 bits: ≈ 3 /s
        PacingPlan w = planOrigin(639, 8, true);
        CHECK_EQ(w.preGapMs, 23);
        CHECK(w.pauses.empty());
        PacingPlan f = planFast(429, 210, false);
        CHECK_EQ(f.preGapMs, 4 + 7);
        CHECK(f.pauses == std::vector<int>({5, 5, 5, 5}));
        CHECK_EQ(planFixed2(429, false).cycleMs(), 2 + 4 * 2);
        // Auto: level 0 = original, max = fast, decreasing duration
        CHECK(planAuto(0, 639, 210, 8, false).pauses == planOrigin(639, 8, false).pauses);
        CHECK(planAuto(AUTO_MAX_LEVEL, 639, 210, 8, false).pauses == planFast(639, 210, false).pauses);
        int prev = 1 << 30;
        for (int l = 0; l <= AUTO_MAX_LEVEL; ++l) {
            const int c = planAuto(l, 639, 210, 8, false).cycleMs();
            CHECK(c <= prev);
            prev = c;
        }
        CHECK(planAuto(1, 639, 210, 8, false).cycleMs() < planOrigin(639, 8, false).cycleMs());
        CHECK(planAuto(AUTO_MAX_LEVEL - 1, 639, 210, 8, false).cycleMs() >= planFast(639, 210, false).cycleMs());
    }

    // --- autoDelayAnalyze
    {
        DelayAnalyzer d;
        CHECK(!d.update(100, 3, 7, false)); // priming
        CHECK(!d.update(102, 3, 7, false)); // < 4 s: nothing
        CHECK(d.update(106, 3, 7, false));  // 4 s: stable counter -> pause 8 -> 7
        CHECK_EQ(d.pause, 7);
        CHECK(d.update(110, 9, 7, false));  // +6 -> +2
        CHECK_EQ(d.pause, 9);
        CHECK_EQ(d.lastDelta, 6);
        // Statuses every second: the analysis never runs (original behaviour)
        DelayAnalyzer e;
        bool any = false;
        for (int t = 0; t < 30; ++t) any |= e.update(t, uint8_t(t * 10), 7, false);
        CHECK(!any);
        CHECK_EQ(e.pause, 8);
        // Plancher 2, plafond 66
        DelayAnalyzer m;
        m.update(0, 0, 7, false);
        for (int k = 1; k <= 20; ++k) m.update(k * 4, 0, 7, false);
        CHECK_EQ(m.pause, 2);
        uint8_t cnt = 0;
        for (int k = 21; k <= 80; ++k) m.update(k * 4, cnt += 10, 7, false);
        CHECK_EQ(m.pause, 66);
        // fw < 5 with bit 0x40: threshold 4, +1 if the difference is 4
        DelayAnalyzer w;
        w.update(0, 0, 3, true);
        w.update(4, 4, 3, true);
        CHECK_EQ(w.pause, 9);
        // Counter wrap-around: 250 -> 2 counts 7 (8 - 1, as the controller expects)
        DelayAnalyzer r;
        r.update(0, 250, 7, false);
        r.update(4, 2, 7, false);
        CHECK_EQ(r.lastDelta, 7);
        CHECK_EQ(r.linkQuality(0x01), 0x01 | (7 << 8) | ((10 >> 2) << 3));
    }

    // --- Auto mode (statuses every 0.5 s, frames sent between two statuses)
    {
        AutoPacer a;
        auto feed = [&a](int64_t from, int64_t to, uint8_t counter, int framesPerStatus) {
            for (int64_t t = from; t < to; t += 500) {
                for (int k = 0; k < framesPerStatus; ++k) a.frameSent();
                a.onStatus(t, counter, 6);
            }
        };
        feed(0, 4600, 3, 3);
        CHECK_EQ(a.level, 1); // a 4 s window without incident
        feed(4600, 20000, 3, 0);
        CHECK_EQ(a.level, 1); // without frames sent: no speed-up
        feed(20000, 33000, 3, 3);
        CHECK_EQ(a.level, 4);
        // Incident counter +6: immediate back-off of 2, ceiling below the faulty level
        CHECK_EQ(a.onStatus(33000, 9, 6), -1);
        CHECK_EQ(a.level, 2);
        CHECK_EQ(a.ceiling, 3);
        feed(33500, 100000, 9, 3);
        CHECK_EQ(a.level, 3); // capped for 2 min
        feed(100000, 160000, 9, 3);
        CHECK(a.level >= 4); // ceiling lifted after 2 min
        // Isolated incidents below the threshold: continue
        feed(160000, 170000, 10, 3);
        CHECK(a.level >= 5);
        // Local incident (blocked write): back-off of 3
        const int lv = a.level;
        a.trouble(171000, 10);
        CHECK_EQ(a.level, lv - 3);
        a.trouble(172000, 10);
        a.trouble(173000, 10);
        CHECK_EQ(a.level, 0);
        CHECK_EQ(a.trouble(174000, 10), 0);
        // Close back-offs: longer and longer ceiling (2, 4, 8, 16 min...)
        CHECK_EQ(a.penaltyMs, int64_t(32 * 60000)); // 5 back-offs: ceiling reached
        a.trouble(174000 + 700000, 10); // isolated (> 10 min): back to 2 min
        CHECK_EQ(a.penaltyMs, int64_t(120000));
    }
    testOptimized();
    return report("magiclink");
}
