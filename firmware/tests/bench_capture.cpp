// Capture mode bench: time per picture of the whole real-time chain picture -> LEDs, for 210 and
// 400 LEDs:
//  - reference method (full-frame BGR cvtColor + warpPerspective + resize INTER_AREA), for the record;
//  - LedMapper::map (buffer copy included, then without copy); statistics only (0 LED);
//  - smoothing (fx::Smoother), MagicLink encoding (tables + curve + frame + CRC) 24 and 16 bits;
//  - complete chain copy + map + smoothing + 24-bit encoding.
// Under qemu only the ratios matter (and NEON gains are only indicative); on the device, Engine logs the
// real time every 30 s (debug mode).
// Built for the target (static, OpenCV 4) by "sh tools/build-firmware.sh tests-cross" and run by
// "sh tools/test-firmware.sh bench"; alone: docker run --rm --platform linux/arm/v7
//   -v "$PWD/firmware/build/tests:/t" debian:trixie-slim /t/bench_capture 200   (argument: number of iterations)
#include "../src/effects.h"
#include "../src/ledmapper.h"
#include "../src/magiclink_proto.h"
#include "capture_scenes.h"
#include "reference_ledmapper.h"
#include <chrono>
#include <cstdio>
#include <cstring>

static double nowMs()
{
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

// Mean duration (ms) of `f` over `iters` calls, after 3 warm-up calls
template <class F> static double timeIt(int iters, F f)
{
    for (int i = 0; i < 3; ++i) f(i);
    const double t0 = nowMs();
    for (int i = 0; i < iters; ++i) f(i);
    return (nowMs() - t0) / iters;
}

int main(int argc, char **argv)
{
    const int iters = argc > 1 ? std::atoi(argv[1]) : 60;
    cv::setNumThreads(1); // like the loaded device: a single core for capture
    std::vector<cv::Mat> frames;
    for (int i = 0; i < 4; ++i) frames.push_back(toI420(makeScene(BLOBS, i + 1)));
    // Separate "driver" buffer (the new method copies it, the reference one read it directly)
    std::vector<uint8_t> driver(frames[0].total());

    for (const DeviceConfig &c : {captureConfig(40, 65, 40, 65), captureConfig(70, 130, 70, 130)}) {
        ReferenceLedMapper o;
        LedMapper m, stats;
        o.configure(c);
        m.configure(c);
        DeviceConfig none = c;
        none.cLeftLED = none.cTopLED = none.cRightLED = none.cBottomLED = 0;
        stats.configure(none);
        std::vector<uint8_t> rgb, smooth;
        OldStats so;
        FrameStats sn;
        cv::Mat bgr, copy(frames[0].size(), CV_8UC1);

        const double tFill = timeIt(iters, [&](int i) { memcpy(driver.data(), frames[i % 4].data, driver.size()); });
        const double tOld = timeIt(iters, [&](int i) {
            memcpy(driver.data(), frames[i % 4].data, driver.size());
            const cv::Mat yuv(frames[0].rows, frames[0].cols, CV_8UC1, driver.data());
            cv::cvtColor(yuv, bgr, cv::COLOR_YUV2BGR_I420);
            o.map(bgr, rgb, so);
        }) - tFill;
        const double tNew = timeIt(iters, [&](int i) {
            memcpy(driver.data(), frames[i % 4].data, driver.size());
            memcpy(copy.data, driver.data(), driver.size()); // copy out of the mmap buffer (Camera::grab)
            m.map(copy, rgb, sn);
        }) - tFill;
        const double tZero = timeIt(iters, [&](int i) { m.map(frames[i % 4], rgb, sn); });
        const double tStats = timeIt(iters, [&](int i) { stats.map(frames[i % 4], rgb, sn); });

        // Smoothing: default profile, a different picture at every call
        std::vector<std::vector<uint8_t>> raws(4);
        std::vector<FrameStats> sts(4);
        for (int k = 0; k < 4; ++k) m.map(frames[k], raws[k], sts[k]);
        fx::Profile prof;
        fx::Smoother sm;
        const double tSmooth = timeIt(iters, [&](int i) {
            const float avg[3] = {sts[i % 4].average[0], sts[i % 4].average[1], sts[i % 4].average[2]};
            sm.process(prof, raws[i % 4], avg, smooth, 1.f / 30);
        });

        // MagicLink encoding (like MagicLink::sendLatest): tables, curve, frame with CRC
        ml::StripLayout lay;
        lay.left = unsigned(c.cLeftLED); lay.top = unsigned(c.cTopLED); lay.right = unsigned(c.cRightLED); lay.bottom = unsigned(c.cBottomLED);
        lay.offset = 10;
        ml::LinkOptions opt;
        opt.firmware = 7; opt.smoothingFlag = true; opt.crcFlag = true;
        ml::SideLuts l24, l16;
        ml::LutParams lp;
        lp.gamma[0] = 110; lp.overall = 90;
        ml::buildLuts(l24, lp, true, 7, false);
        ml::buildLuts(l16, lp, false, 7, false);
        const unsigned n = lay.total();
        ml::Bytes data, frame;
        auto encode = [&](const std::vector<uint8_t> &in, bool b24) {
            opt.mask4bit = b24;
            ml::encodeLeds(lay, b24 ? l24 : l16, in, b24, 2, data);
            ml::ledFrame(opt, data, size_t(n) * (b24 ? 3 : 2), 3, frame);
        };
        const double tEnc24 = timeIt(iters, [&](int i) { encode(raws[i % 4], true); });
        const double tEnc16 = timeIt(iters, [&](int i) { encode(raws[i % 4], false); });

        const double tChain = timeIt(iters, [&](int i) {
            memcpy(copy.data, frames[i % 4].data, driver.size());
            m.map(copy, rgb, sn);
            const float avg[3] = {sn.average[0], sn.average[1], sn.average[2]};
            sm.process(prof, rgb, avg, smooth, 1.f / 30);
            encode(smooth, true);
        });

        std::printf("%3u LEDs: %zu pixels read and converted for the LEDs\n", m.total(), m.ledPixels());
        std::printf("%3u LEDs: reference %.3f ms | map %.3f ms (copy ~%.3f), without copy %.3f, statistics only %.3f | "
                    "smoothing %.4f | 24-bit encoding %.4f, 16-bit %.4f | complete chain %.3f ms/picture\n",
                    m.total(), tOld, tNew, tNew - tZero, tZero, tStats, tSmooth, tEnc24, tEnc16, tChain);
    }
    return 0;
}
