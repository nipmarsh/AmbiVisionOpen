// WLED output (ddp.h): DDP packets as WLED's handleDDPPacket reads them (wled00/e131.cpp), strip mapping
// (side tables + strip start, R,G,B order) and the /json/info answer.
#include "../src/ddp.h"
#include "check.h"
#include <algorithm>
#include <cmath>
#include <vector>
#include <string>

static unsigned be32(const ml::Bytes &p, size_t i) { return unsigned(p[i]) << 24 | unsigned(p[i + 1]) << 16 | unsigned(p[i + 2]) << 8 | p[i + 3]; }
static unsigned be16(const ml::Bytes &p, size_t i) { return unsigned(p[i]) << 8 | p[i + 1]; }

int main()
{
    // One small frame: a single packet, header + data, push flag
    {
        const uint8_t rgb[6] = {1, 2, 3, 4, 5, 6};
        uint8_t seq = 0;
        std::vector<ml::Bytes> out;
        ddp::packets(rgb, 6, seq, out);
        CHECK(out.size() == 1);
        const ml::Bytes &p = out[0];
        CHECK(p.size() == ddp::HEADER + 6);
        CHECK(p[0] == (ddp::FLAG_VER1 | ddp::FLAG_PUSH));
        CHECK(p[1] == 1 && seq == 1);           // sequence 1..15, 0 = unused
        CHECK(p[2] == ddp::TYPE_RGB24);         // 3 channels: (type & 0x38) >> 3 != 3
        CHECK(((p[2] & 0x38) >> 3) != 3);
        CHECK(p[3] == ddp::DEST_DISPLAY);
        CHECK(be32(p, 4) == 0);                 // byte offset
        CHECK(be16(p, 8) == 6);                 // data length
        CHECK(p[10] == 1 && p[15] == 6);
    }

    // 600 LEDs (1800 bytes): two packets, 1440 + 360 bytes, push on the last one only, same sequence
    {
        ml::Bytes rgb(1800);
        for (size_t i = 0; i < rgb.size(); ++i) rgb[i] = uint8_t(i);
        uint8_t seq = 14;
        std::vector<ml::Bytes> out;
        ddp::packets(rgb.data(), rgb.size(), seq, out);
        CHECK(out.size() == 2);
        CHECK(seq == 15);
        CHECK(out[0][0] == ddp::FLAG_VER1);
        CHECK(out[1][0] == (ddp::FLAG_VER1 | ddp::FLAG_PUSH));
        CHECK(out[0][1] == 15 && out[1][1] == 15);
        CHECK(be32(out[0], 4) == 0 && be16(out[0], 8) == 1440);
        CHECK(be32(out[1], 4) == 1440 && be16(out[1], 8) == 360);
        CHECK(out[1].size() == ddp::HEADER + 360);
        CHECK(out[1][10] == uint8_t(1440));
        // sequence wraps from 15 to 1, never 0
        ddp::packets(rgb.data(), 3, seq, out);
        CHECK(seq == 1 && out.size() == 1 && out[0][1] == 1);
        // the packets' capacity is reused (no growth of the list)
        CHECK(out[0].size() == ddp::HEADER + 3);
        // nothing to send
        ddp::packets(rgb.data(), 0, seq, out);
        CHECK(out.empty());
    }

    // A frame of exactly 480 LEDs fits in one packet
    {
        ml::Bytes rgb(1440, 7);
        uint8_t seq = 0;
        std::vector<ml::Bytes> out;
        ddp::packets(rgb.data(), rgb.size(), seq, out);
        CHECK(out.size() == 1 && out[0][0] == (ddp::FLAG_VER1 | ddp::FLAG_PUSH));
    }

    // Strip mapping: side tables, strip start, R,G,B order, no MagicLink escaping (0xF5 stays 0xF5)
    {
        ml::StripLayout s;
        s.left = 1; s.top = 2; s.right = 1; s.bottom = 0;
        ml::SideLuts luts;
        luts.identity();
        for (int v = 0; v < 256; ++v) luts.lut[1][0][v] = uint8_t(v / 2); // top side: red halved
        const uint8_t rgb[12] = {0xF5, 1, 2, 100, 11, 12, 200, 21, 22, 30, 31, 32};
        ml::Bytes out;
        ddp::mapStrip(s, luts, rgb, sizeof rgb, out);
        CHECK(out.size() == 12);
        // output curve 0 of the MagicLink after the tables: red unchanged, green and blue at ~82 / 78 %
        CHECK(out[0] == 0xF5 && out[1] == 1 && out[2] == 2);  // left
        CHECK(out[3] == 50 && out[4] == 9 && out[5] == 10);  // top, red halved
        CHECK(out[6] == 100 && out[7] == 17);                 // top
        CHECK(out[9] == 30 && out[11] == 26);                 // right
        // offset 1: logical LED i goes to physical position i + 1
        s.offset = 1;
        ddp::mapStrip(s, luts, rgb, sizeof rgb, out);
        CHECK(out[0] == 30 && out[3] == 0xF5 && out[6] == 50);
        // same colours as the MagicLink path in 24 bits (G,R,B there), output curve 0 included: the white balance
        // that made the strip white with the MagicLink
        ml::LutParams lp;
        lp.gamma[0] = 220; lp.side[2] = 80; lp.overall = 70; lp.limit[0] = 200;
        ml::buildLuts(luts, lp, true, 9, false);
        ml::Bytes ml24 = ml::encodeLeds(s, luts, ml::Bytes(rgb, rgb + 12), true, 0);
        ddp::mapStrip(s, luts, rgb, sizeof rgb, out);
        CHECK(ml24.size() == out.size());
        auto esc = [](uint8_t v) { return v == ml::END ? ml::END_ESC : v; };
        for (size_t k = 0; k + 2 < out.size(); k += 3)
            CHECK(ml24[k] == esc(out[k + 1]) && ml24[k + 1] == esc(out[k]) && ml24[k + 2] == esc(out[k + 2]));
        {   // white at full: 255 / 210 / 200, as the MagicLink sent it
            ml::SideLuts id;
            id.identity();
            const uint8_t w[3] = {255, 255, 255};
            ml::StripLayout one;
            one.left = 1;
            ddp::mapStrip(one, id, w, 3, out);
            CHECK(out.size() == 3 && out[0] == 255 && out[1] == 210 && out[2] == 200);
        }
        CHECK(out[3] < 0xF5); // red of the left LED, gamma 2.2 and 70 %: far below 0xF5
        // too short a picture: nothing
        ddp::mapStrip(s, luts, rgb, 9, out);
        CHECK(out.empty());
    }

    // /json/info
    {
        ddp::Info i;
        CHECK(ddp::parseInfo(R"({"ver":"0.15.3","vid":2508020,"leds":{"count":415,"pwr":1200,"maxpwr":8000},"name":"WLED","brand":"WLED"})", i));
        CHECK(i.leds == 415 && i.version == "0.15.3" && i.name == "WLED");
        CHECK(i.mac.empty());
        CHECK(ddp::parseInfo(R"({"ver":"0.15.4","leds":{"count":421},"name":"Salon","mac":"A1B2C3D4E5F6"})", i));
        CHECK(i.mac == "a1b2c3d4e5f6");
        CHECK(!ddp::parseInfo(R"({"ver":"0.15.3"})", i));      // no LED count
        CHECK(!ddp::parseInfo("<html>not WLED</html>", i));
        CHECK(!ddp::parseInfo(R"({"leds":{"count":-3},"ver":"x"})", i));
        CHECK(!ddp::parseInfo(R"({"leds":{"count":100000},"ver":"x"})", i)); // beyond ddp::MAX_LEDS
    }

    {   // output gamma: the faint white of dark scenes stays balanced (it was truncated to 2/1/0, pink, at 1.5)
        ml::LutParams lp;
        lp.gamma[0] = lp.gamma[1] = lp.gamma[2] = 150;
        lp.side[0] = 50; lp.overall = 100;
        ml::SideLuts l;
        ml::buildLuts(l, lp, true, 9, false);
        const int v = int(std::lround(255.0 * std::pow(37 / 255.0, 1.5)));    // 14: the floor raised by effects
        CHECK(l.lut[0][0][37] == v && l.lut[0][1][37] == v && l.lut[0][2][37] == v);
        lp.gamma[0] = lp.gamma[1] = lp.gamma[2] = 100;                       // gamma 1: the original's tables
        ml::buildLuts(l, lp, true, 9, false);
        CHECK(l.lut[0][0][14] == 14 && l.lut[0][0][255] == 255);
    }
    {   // fine tables = the 8-bit path (tables + zone gains + curve 0) at whole levels, within the rounding
        ml::LutParams lp;
        lp.gamma[0] = lp.gamma[1] = lp.gamma[2] = 150;
        lp.side[1] = 40;
        int zg[4][3] = {{100, 100, 100}, {90, 100, 80}, {100, 100, 100}, {100, 0, 100}};
        ml::SideLuts l8;
        ml::buildLuts(l8, lp, true, 9, false);
        ml::applyZoneGains(l8, zg, 255);
        const uint8_t *cv[3];
        ml::curveTables(0, false, cv[0], cv[1], cv[2]);
        static ml::FineLuts fl;
        ml::buildFineLuts(fl, lp, zg);
        float worst = 0;
        for (int s = 0; s < 4; ++s)
            for (int c = 0; c < 3; ++c)
                for (int i = 0; i < 256; ++i)
                    if (!(c == 2 && l8.lut[s][c][i] == 255)) // the table's last blue entry (200) is a lone dip
                        worst = std::max(worst, std::fabs(fl.at(s, c, float(i)) - float(cv[c][l8.lut[s][c][i]])));
        CHECK(worst <= 1.5f);
        // curve 0 is the line ×1 / ×210/255 rounded: the fine tables follow the line, so a grey keeps its hue as it
        // fades (interpolating the rounded table held green at 2 from input 16 to 18: G/R 0.75 -> 0.52)
        for (int i = 0; i < 255; ++i)
            CHECK(cv[0][i] == i && cv[1][i] == std::lround(i * 210.0 / 255) && cv[2][i] == cv[1][i]);
        float lo = 1, hi = 0;
        for (float x = 4; x <= 64; x += 0.5f) {
            const float q = fl.at(0, 1, x) / fl.at(0, 0, x);
            lo = std::min(lo, q); hi = std::max(hi, q);
        }
        CHECK(hi - lo < 1e-3f);
        // dark ramp on 8 LEDs: light 5 -> 6.3 levels slowly; each LED moves up once, monotone, no back and forth
        ml::StripLayout s8;
        s8.left = 8;
        int z1[4][3] = {{100, 100, 100}, {100, 100, 100}, {100, 100, 100}, {100, 100, 100}};
        ml::LutParams lr;
        lr.gamma[0] = lr.gamma[1] = lr.gamma[2] = 150;
        ml::buildFineLuts(fl, lr, z1);
        auto inputFor = [&](float light) { // red input giving `light` on the strip
            float lo = 0, hi = 255;
            for (int k = 0; k < 40; ++k) { const float m = (lo + hi) / 2; (fl.at(0, 0, m) < light ? lo : hi) = m; }
            return lo;
        };
        std::vector<uint8_t> held;
        ml::Bytes o;
        uint16_t fine[24] = {};
        int prev[8], moves = 0;
        bool monotone = true;
        for (int k = 0; k <= 200; ++k) {
            const float light = 5.f + 1.3f * k / 200.f; // 6.3 at the end: past the hysteresis for every LED
            const uint16_t v = uint16_t(std::lround(inputFor(light) * 256));
            for (int j = 0; j < 8; ++j) fine[j * 3] = v;
            ddp::mapStripFine(s8, fl, fine, 24, held, o);
            for (int j = 0; j < 8; ++j) {
                if (k && o[size_t(j) * 3] != prev[j]) { ++moves; monotone = monotone && o[size_t(j) * 3] > prev[j]; }
                prev[j] = o[size_t(j) * 3];
            }
        }
        CHECK(monotone);
        CHECK(moves == 8);          // each LED once
        for (int j = 0; j < 8; ++j) CHECK(prev[j] == 6);
        // camera noise of ±0.3 level around a steady light: nothing moves
        const float base = inputFor(7.3f), up = inputFor(7.6f), down = inputFor(7.0f);
        int changes = 0;
        for (int k = 0; k < 60; ++k) {
            const float x = k % 3 == 0 ? base : k % 3 == 1 ? up : down;
            for (int j = 0; j < 8; ++j) fine[j * 3] = uint16_t(std::lround(x * 256));
            const ml::Bytes before = o;
            ddp::mapStripFine(s8, fl, fine, 24, held, o);
            if (k > 2 && o != before) ++changes;
        }
        CHECK(changes == 0);
    }
    {   // tint (LED_WHITE t{}): magenta lowers green, green lowers red and blue, by the given share; 0 changes nothing
        ml::LutParams lp;
        int zg[4][3]; for (auto &s : zg) for (int &g : s) g = 100;
        static ml::FineLuts f0, fm, fg;
        ml::buildFineLuts(f0, lp, zg);
        lp.tint = 20; ml::buildFineLuts(fm, lp, zg);
        lp.tint = -30; ml::buildFineLuts(fg, lp, zg);
        CHECK(std::fabs(fm.at(0, 1, 200) / f0.at(0, 1, 200) - 0.8f) < 1e-4f);
        CHECK(std::fabs(fm.at(0, 0, 200) - f0.at(0, 0, 200)) < 1e-4f && std::fabs(fm.at(0, 2, 200) - f0.at(0, 2, 200)) < 1e-4f);
        CHECK(std::fabs(fg.at(0, 0, 200) / f0.at(0, 0, 200) - 0.7f) < 1e-4f && std::fabs(fg.at(0, 2, 200) / f0.at(0, 2, 200) - 0.7f) < 1e-4f);
        CHECK(std::fabs(fg.at(0, 1, 200) - f0.at(0, 1, 200)) < 1e-4f);
        CHECK(std::fabs(ml::tintScale(90, 1) - 0.5f) < 1e-6f); // at most by half
    }
    {   // a flat target gives identical LEDs; WLED_OUTPUT: a higher hold ignores a 1-level change
        ml::StripLayout lay{};
        lay.top = 32;
        ml::LutParams lp{};
        static ml::FineLuts fl;
        int zg[4][3]; for (auto &s : zg) for (int &g : s) g = 100;
        ml::buildFineLuts(fl, lp, zg);
        std::vector<uint16_t> f(32 * 3, uint16_t(20.5 * 256));
        std::vector<uint8_t> h1; ml::Bytes o1;
        ddp::mapStripFine(lay, fl, f.data(), f.size(), h1, o1);
        bool same = true;
        for (size_t k = 3; k < o1.size(); ++k) same = same && o1[k] == o1[k % 3];
        CHECK(same);
        const uint8_t before = o1[0];
        std::vector<uint16_t> g(32 * 3, uint16_t(21.6 * 256));
        ddp::mapStripFine(lay, fl, g.data(), g.size(), h1, o1, 1.5f);
        CHECK(o1[0] == before);   // within 1.5 levels: held
        ddp::mapStripFine(lay, fl, g.data(), g.size(), h1, o1, 0.5f);
        CHECK(o1[0] != before);   // a lower threshold follows it
    }
    {   // dark scenes: the hold is per channel, and green has few levels there (the strip's white balance). It must
        // not leave an LED pink (green lagging behind red and blue), nor green: past GUARD the LED is rounded again
        ml::StripLayout lay{};
        lay.top = 1;
        ml::LutParams lp{};
        static ml::FineLuts fl;
        int zg[4][3]; for (auto &s : zg) for (int &g : s) g = 100;
        ml::buildFineLuts(fl, lp, zg);
        auto in = [&](int c, float q) { // input giving table value q
            float lo = 0, hi = 255;
            for (int k = 0; k < 40; ++k) { const float m = (lo + hi) / 2; (fl.at(1, c, m) < q ? lo : hi) = m; }
            return uint16_t(std::lround(lo * 256));
        };
        auto bal = [&](float r, float g, float b) {
            const float a0 = r / fl.at(1, 0, 255.f), a1 = g / fl.at(1, 1, 255.f), a2 = b / fl.at(1, 2, 255.f);
            return (a1 - (a0 + a2) / 2) / (a0 + a1 + a2);
        };
        std::vector<uint8_t> h; ml::Bytes o;
        uint16_t f[3] = {in(0, 8.f), in(1, 4.2f), in(2, 3.f)};
        ddp::mapStripFine(lay, fl, f, 3, h, o);
        CHECK(o.size() == 3 && o[0] == 8 && o[1] == 4 && o[2] == 3);
        f[1] = in(1, 4.75f); // held 4 is 0.75 level off: under the hold, but pink
        CHECK(bal(8, 4, 3) - bal(8, 4.75f, 3) < -ddp::GUARD);
        ddp::mapStripFine(lay, fl, f, 3, h, o);
        CHECK(std::fabs(bal(o[0], o[1], o[2]) - bal(8, 4.75f, 3)) <= ddp::GUARD);
        CHECK(o[1] == 5);
        f[1] = in(1, 4.2f);  // and back: 5 is 0.8 level off, would be green
        ddp::mapStripFine(lay, fl, f, 3, h, o);
        CHECK(std::fabs(bal(o[0], o[1], o[2]) - bal(8, 4.2f, 3)) <= ddp::GUARD);
        // the same 0.75-level move at a brighter level stays held: the balance hardly changes there
        uint16_t g[3] = {in(0, 80.f), in(1, 44.4f), in(2, 30.f)};
        ddp::mapStripFine(lay, fl, g, 3, h, o);
        const ml::Bytes before = o;
        g[1] = in(1, 44.75f);
        ddp::mapStripFine(lay, fl, g, 3, h, o);
        CHECK(o == before);
    }
    {   // residual white: one step of blue is a third of it there. A neutral target must not turn yellow (4, 2, 1:
        // blue 1.4 rounded down to 1, a third of the blue lost), wherever a slow fade stops. No neutral triple exists between 3, 2, 1 and 5, 3, 2 (1.7 times the
        // light): a short yellow stretch is left there (49 and 90 of the 201 steps before), and the light is up to 1.5 off
        ml::StripLayout lay{};
        lay.top = 1;
        const float w[3] = {204.f, 116.6f, 73.8f}; // full white of a real strip, balanced by eye (3000 K)
        static ml::FineLuts fl;
        for (auto &side : fl.v)
            for (int c = 0; c < 3; ++c)
                for (int i = 0; i <= 255 * ml::FineLuts::STEPS; ++i)
                    side[c][i] = w[c] * std::pow(float(i) / float(255 * ml::FineLuts::STEPS), 1.5f);
        for (int dir = 0; dir < 2; ++dir) {
            std::vector<uint8_t> h; ml::Bytes o, last;
            int yellow = 0, dim = 0, changes = 0, n = 0;
            for (int k = 0; k <= 200; ++k, ++n) {
                const float r = 3.f + 0.02f * float(dir ? 200 - k : k), share = r / w[0]; // red 3..7
                float lo = 0, hi = 255;
                for (int j = 0; j < 40; ++j) { const float m = (lo + hi) / 2; (fl.at(1, 0, m) < r ? lo : hi) = m; }
                const uint16_t v = uint16_t(std::lround(lo * 256)), f[3] = {v, v, v};
                ddp::mapStripFine(lay, fl, f, 3, h, o);
                const float a = float(o[0]) / w[0], b = float(o[1]) / w[1], c = float(o[2]) / w[2], t = a + b + c;
                yellow += c / t < 0.28f;
                dim += std::fabs(t / (3 * share) - 1.f) > 0.55f;
                changes += !last.empty() && o != last;
                last = o;
            }
            CHECK(yellow <= 20);
            CHECK(dim == 0);
            CHECK(changes <= 8); // a slow fade: a few steps, no flicker
            if (yellow > 20 || dim || changes > 8) std::printf("  dir %d: yellow %d, light off %d, changes %d of %d\n", dir, yellow, dim, changes, n);
        }
    }
    return report("ddp");
}
