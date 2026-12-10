// Replays a raw recording of the box (Engine's debug RawDump: /home/lufa/ambi-raw.dump) through the engine's colour
// chain after the mapper (colour matrix, trusted average, per-LED shading, spatial smoothing, fx::Smoother) and WLED's
// fine output, with the box's settings, colour matrices and shading. Checked against WLED's live view: 91 % of the
// values identical, the same mean colour.
//
// On the box: detailed log on (DEBUG_LOG={1}), then `touch /tmp/ambi-raw-dump-on` (rm to stop). Then on the Mac:
//   scp 'ambi-debug:/home/lufa/{ambi-raw.dump,ZXY_AmbiVisionPRO_Settings*}' <dir>/
//   F=firmware/src; c++ -std=c++20 -O2 -I$F -Wl,-undefined,dynamic_lookup -o raw-replay tools/raw-replay.cpp \
//     $F/effects.cpp $F/settings_store.cpp $F/remote_proto.cpp $F/log.cpp $F/system.cpp $F/core/ini.cpp \
//     $F/calib_auto.cpp $F/ddp.cpp $F/magiclink_proto.cpp $F/core/json.cpp
//   ./raw-replay <dir>/ambi-raw.dump <dir>/ZXY_AmbiVisionPRO_Settings [strip.bin]
// (macOS: dynamic_lookup leaves the OS calls of settings_store unresolved; they are never called.)
// Prints, over dark pictures (screen mean < V_DARKMEAN, default 30), the colour at each stage in linear light, the LEDs
// by brightness, and the output saturation (relative to the strip's white) against the input's. strip.bin: per picture
// the strip as sent (physical order). V_VIS=<file>: every 0.5 s a row of the camera's LED colours and of the strip.
// To try a change, edit a copy of effects.cpp and link it instead.
#include "settings_store.h"
#include "effects.h"
#include "calib_auto.h"
#include "ddp.h"
#include "magiclink_proto.h"
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

struct Frame { int64_t t; int gain; float s[7]; std::vector<uint8_t> raw; };

static float envf(const char *n, float d) { const char *v = std::getenv(n); return v ? float(std::atof(v)) : d; }

int main(int argc, char **argv)
{
    if (argc < 3) return 2;
    const std::string sp = argv[2];
    DeviceConfig c = store::load(sp);
    // colour table and shading, as App loads them
    calauto::ColourTable tab;
    if (FILE *f = std::fopen((sp + ".colours").c_str(), "r")) {
        char tag[16]; int ver, sat;
        if (std::fscanf(f, "%15s %d %d", tag, &ver, &sat) == 3) {
            int g; std::array<float, 9> m;
            while (std::fscanf(f, "%d %f %f %f %f %f %f %f %f %f", &g, &m[0], &m[1], &m[2], &m[3], &m[4], &m[5], &m[6], &m[7], &m[8]) == 10) {
                tab.gains.push_back(g); tab.m.push_back(m);
            }
        }
        std::fclose(f);
    }
    std::vector<float> shading;
    if (FILE *f = std::fopen((sp + ".shading").c_str(), "r")) {
        int r, g, b;
        while (std::fscanf(f, "%d %d %d", &r, &g, &b) == 3) { shading.push_back(r / 1000.f); shading.push_back(g / 1000.f); shading.push_back(b / 1000.f); }
        std::fclose(f);
    }
    // dump
    FILE *f = std::fopen(argv[1], "rb");
    int32_t hdr[6];
    if (!f || std::fread(hdr, sizeof hdr, 1, f) != 1 || hdr[0] != 0x57415231) { std::fprintf(stderr, "bad dump\n"); return 1; }
    std::vector<Frame> fr;
    for (;;) {
        Frame x; int32_t g, n;
        if (std::fread(&x.t, 8, 1, f) != 1 || std::fread(&g, 4, 1, f) != 1 || std::fread(x.s, sizeof x.s, 1, f) != 1 ||
            std::fread(&n, 4, 1, f) != 1) break;
        x.gain = g; x.raw.resize(size_t(n));
        if (std::fread(x.raw.data(), 1, size_t(n), f) != size_t(n)) break;
        fr.push_back(std::move(x));
    }
    std::fclose(f);
    const unsigned sides[4] = {unsigned(hdr[1]), unsigned(hdr[2]), unsigned(hdr[3]), unsigned(hdr[4])};
    // output tables, as App::applyConfig for WLED
    ml::StripLayout lay; lay.left = sides[0]; lay.top = sides[1]; lay.right = sides[2]; lay.bottom = sides[3]; lay.offset = unsigned(hdr[5]);
    ml::LutParams lp;
    lp.gamma[0] = c.gammaRed; lp.gamma[1] = c.gammaGreen; lp.gamma[2] = c.gammaBlue;
    lp.side[0] = c.cLeftBrightness; lp.side[1] = c.cTopBrightness; lp.side[2] = c.cRightBrightness; lp.side[3] = c.cBottomBrightness;
    lp.overall = c.overallBrigthness;
    lp.limit[0] = c.reductionRed; lp.limit[1] = c.reductionGreen; lp.limit[2] = c.reductionBlue;
    lp.kelvin = c.wledWhiteK;
    for (int k = 0; k < 3; ++k) lp.gain[k] = c.wledGain[k];
    static ml::FineLuts luts;
    ml::buildFineLuts(luts, lp, c.zoneGain);

    // variants
    const bool noMatrix = envf("V_NOMATRIX", 0) > 0;
    const bool noShading = envf("V_NOSHADING", 0) > 0;
    fx::Profile profile = fx::profileFor(c);

    fx::Smoother sm;
    std::vector<uint8_t> raw, out, held;
    std::vector<uint16_t> fine;
    ml::Bytes strip;
    FILE *ob = argc > 3 ? std::fopen(argv[3], "wb") : nullptr;
    // metrics over dark frames (strip mean light, all channels, < 40 levels)
    double nDark = 0, satSum = 0, redShare = 0, nLed = 0, mean[3] = {0, 0, 0};
    int64_t prevT = 0;
    // per stage, over dark frames: mean of each channel in LINEAR light (sRGB decode of the 0..255 values),
    // LEDs whose raw max is >= 3 only: 0 raw camera, 1 after matrix, 2 after shading + spatial, 3 fine (smoother out), 4 strip
    double stage[5][3] = {}, stageN[5] = {};
    auto lin = [](double v) { const double x = v / 255.0; return x <= 0.04045 ? x / 12.92 : std::pow((x + 0.055) / 1.055, 2.4); };
    auto acc = [&](int s, const uint8_t *p, size_t n, double scale) {
        for (size_t i = 0; i < n; ++i) { for (int k = 0; k < 3; ++k) stage[s][k] += s == 4 ? p[i * 3 + k] * scale : lin(p[i * 3 + k] * scale); stageN[s] += 1; }
    };
    std::vector<uint8_t> fine8;
    // visual: every 0.5 s one row of the camera's LED colours and one of the strip as seen (logical order),
    // strip white = neutral, linear light × V_VISGAIN, sRGB encoded
    FILE *vis = std::getenv("V_VIS") ? std::fopen(std::getenv("V_VIS"), "wb") : nullptr;
    const float visGain = envf("V_VISGAIN", 6);
    int64_t nextVis = 0;
    auto enc = [](double x) { x = std::max(0.0, std::min(1.0, x)); return uint8_t(std::lround(255 * (x <= 0.0031308 ? 12.92 * x : 1.055 * std::pow(x, 1 / 2.4) - 0.055))); };
    double bf[6][3] = {}, br[6][3] = {}, bn[6] = {};
    double satIn[10] = {}, satOut[10] = {}, satN[10] = {}, redIn[10] = {}, redOut[10] = {};
    for (const Frame &x : fr) {
        raw = x.raw;
        const bool darkPic = x.s[1] < envf("V_DARKMEAN", 30); // screen mean luminance
        if (darkPic) acc(0, raw.data(), raw.size() / 3, 1);
        const float dt = prevT ? float(x.t - prevT) / 1e6f : 1.f / 30.f;
        prevT = x.t;
        float rawAvg[3] = {x.s[4], x.s[5], x.s[6]};
        if (!tab.m.empty() && !noMatrix) {
            float m[9];
            tab.at(x.gain, m);
            calauto::applyMatrix(m, raw.data(), raw.size() / 3);
            uint8_t a8[3];
            for (int k = 0; k < 3; ++k) a8[k] = uint8_t(std::lround(std::max(0.f, std::min(255.f, rawAvg[k]))));
            calauto::applyMatrix(m, a8, 1);
            for (int k = 0; k < 3; ++k) rawAvg[k] = a8[k];
        }
        if (darkPic) acc(1, raw.data(), raw.size() / 3, 1);
        float avg[3];
        fx::trustedAverage(rawAvg, avg);
        if (!noShading && shading.size() == raw.size())
            for (size_t i = 0; i < raw.size(); ++i) raw[i] = uint8_t(std::min(255.f, float(raw[i]) * shading[i] + 0.5f));
        fx::spatialSmooth(raw, sides, float(c.smoothLight) / 1e4f, float(c.smoothColour) / 1e4f);
        if (darkPic) acc(2, raw.data(), raw.size() / 3, 1);
        const std::vector<uint8_t> inSpatial = raw;
        sm.process(profile, raw, avg, out, dt, x.s[0], &fine);
        if (darkPic) {
            for (size_t i = 0; i < fine.size() / 3; ++i) { for (int k = 0; k < 3; ++k) stage[3][k] += lin(fine[i * 3 + k] / 256.0); stageN[3] += 1; }
        }
        ddp::mapStripFine(lay, luts, fine.data(), fine.size(), held, strip, float(c.wledHold) / 100.f);
        if (darkPic) acc(4, strip.data(), strip.size() / 3, 1);
        if (vis && x.t >= nextVis) {
            nextVis = x.t + 500000;
            const unsigned n = lay.total(), b0 = lay.left, b1 = lay.left + lay.top, b2 = b1 + lay.right;
            std::vector<uint8_t> row(size_t(n) * 6);
            for (unsigned i = 0; i < n; ++i) {
                const int side = int(i >= b0) + int(i >= b1) + int(i >= b2);
                for (int k = 0; k < 3; ++k) {
                    row[i * 3 + k] = enc(lin(x.raw[i * 3 + k]) * visGain);
                    const float v = luts.at(side, k, fine[i * 3 + k] / 256.f), w = luts.at(side, k, 255.f);
                    row[size_t(n) * 3 + i * 3 + k] = enc(double(v) / w * visGain);
                }
            }
            const uint32_t nn = n; std::fwrite(&nn, 4, 1, vis); std::fwrite(row.data(), 1, row.size(), vis);
        }
        if (darkPic) { // per physical LED: float LUT output (before rounding) vs the rounded value, by brightness
            const unsigned n = lay.total(), b0 = lay.left, b1 = lay.left + lay.top, b2 = b1 + lay.right, shift = n - lay.offset % n;
            for (unsigned j = 0; j < n; ++j) {
                unsigned i = j + shift; if (i >= n) i -= n;
                const int side = int(i >= b0) + int(i >= b1) + int(i >= b2);
                float v[3]; for (int k = 0; k < 3; ++k) v[k] = luts.at(side, k, fine[i * 3 + k] / 256.f);
                const float mx = std::max(v[0], std::max(v[1], v[2]));
                const int bk = mx < 1 ? 0 : mx < 3 ? 1 : mx < 6 ? 2 : mx < 12 ? 3 : mx < 25 ? 4 : 5;
                for (int k = 0; k < 3; ++k) { bf[bk][k] += v[k]; br[bk][k] += strip[j * 3 + k]; }
                bn[bk] += 1;
                // saturation in (camera after matrix+shading+spatial, linear) vs out (strip float / strip white)
                double a[3], o[3], wv[3];
                for (int k = 0; k < 3; ++k) { a[k] = lin(inSpatial[i * 3 + k]); wv[k] = luts.at(side, k, 255.f); o[k] = v[k] / wv[k]; }
                const double amx = std::max(a[0], std::max(a[1], a[2])), omx = std::max(o[0], std::max(o[1], o[2]));
                if (amx > 0 && omx > 0 && mx >= 3) {
                    const double si = 1 - std::min(a[0], std::min(a[1], a[2])) / amx, so = 1 - std::min(o[0], std::min(o[1], o[2])) / omx;
                    const int sb = std::min(9, int(si * 10));
                    satIn[sb] += si; satOut[sb] += so; satN[sb] += 1;
                    // hue of the out vs in: share of red
                    redIn[sb] += a[0] / (a[0] + a[1] + a[2]); redOut[sb] += o[0] / (o[0] + o[1] + o[2]);
                }
            }
        }
        if (ob) { const uint32_t n = uint32_t(strip.size()); std::fwrite(&x.t, 8, 1, ob); std::fwrite(&n, 4, 1, ob); std::fwrite(strip.data(), 1, n, ob); }
        // metrics
        const size_t n = strip.size() / 3;
        double tot = 0;
        for (size_t i = 0; i < strip.size(); ++i) tot += strip[i];
        if (n && tot / double(n) < 40) {
            nDark += 1;
            for (size_t i = 0; i < n; ++i) {
                const double r = strip[i * 3], g = strip[i * 3 + 1], b = strip[i * 3 + 2];
                const double mx = std::max(r, std::max(g, b));
                if (mx < 3) continue;
                nLed += 1;
                satSum += (mx - std::min(r, std::min(g, b))) / mx;
                redShare += r / (r + g + b);
                mean[0] += r; mean[1] += g; mean[2] += b;
            }
        }
    }
    if (ob) std::fclose(ob);
    if (vis) std::fclose(vis);
    {
        float w[3]; for (int k = 0; k < 3; ++k) w[k] = luts.at(1, k, 255.f); // the strip's white (top side)
        std::printf("strip white %.1f %.1f %.1f -> G/R %.3f B/R %.3f\n", w[0], w[1], w[2], w[1] / w[0], w[2] / w[0]);
        static const char *bnm[6] = {"max<1", "1..3", "3..6", "6..12", "12..25", ">=25"};
        for (int b = 0; b < 6; ++b) if (bn[b])
            std::printf("LEDs %-6s %5.1f%%  float %.2f %.2f %.2f (G/R %.2f B/R %.2f)  rounded %.2f %.2f %.2f (G/R %.2f B/R %.2f)\n", bnm[b], 100 * bn[b] / (bn[0]+bn[1]+bn[2]+bn[3]+bn[4]+bn[5]),
                bf[b][0]/bn[b], bf[b][1]/bn[b], bf[b][2]/bn[b], bf[b][1]/bf[b][0], bf[b][2]/bf[b][0], br[b][0]/bn[b], br[b][1]/bn[b], br[b][2]/bn[b], br[b][1]/br[b][0], br[b][2]/br[b][0]);
    }
    {
        double tn = 0; for (double x : satN) tn += x;
        for (int b = 0; b < 10; ++b) if (satN[b])
            std::printf("sat in %.1f..%.1f  %5.1f%%  -> sat out %.3f (in %.3f)   red share out %.3f (in %.3f)\n", b / 10.0, (b + 1) / 10.0, 100 * satN[b] / tn,
                        satOut[b] / satN[b], satIn[b] / satN[b], redOut[b] / satN[b], redIn[b] / satN[b]);
    }
    static const char *nm[5] = {"raw camera", "after matrix", "after shading+spatial", "smoother out (fine)", "strip values"};
    for (int s = 0; s < 5; ++s)
        if (stageN[s]) std::printf("%-22s G/R %.3f  B/R %.3f   (R %.5f)\n", nm[s], stage[s][1] / stage[s][0], stage[s][2] / stage[s][0], stage[s][0] / stageN[s]);
    std::printf("frames %zu (%.0f s), dark frames %.0f, lit dark LEDs %.0f: saturation %.3f, red share %.3f, mean %.1f %.1f %.1f\n",
                fr.size(), fr.empty() ? 0.0 : double(fr.back().t - fr.front().t) / 1e6, nDark, nLed,
                nLed ? satSum / nLed : 0, nLed ? redShare / nLed : 0, nLed ? mean[0] / nLed : 0, nLed ? mean[1] / nLed : 0, nLed ? mean[2] / nLed : 0);
}
