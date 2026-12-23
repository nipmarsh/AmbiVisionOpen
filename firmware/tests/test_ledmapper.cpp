// Equivalence of the fast capture (LedMapper on I420) with the reference method (full-frame BGR +
// warpPerspective + resize INTER_AREA, in reference_ledmapper.h), and temporal smoothing.
// Built for the target (static, OpenCV 4) by "sh tools/build-firmware.sh tests-cross" and run by
// "sh tools/test-firmware.sh"; alone: docker run --rm --platform linux/arm/v7
//   -v "$PWD/firmware/build/tests:/t" debian:trixie-slim /t/test_ledmapper
// Scalar fallback (no NEON): build with CXXFLAGS containing -mfpu=vfpv4; bit-exact results.
#include "../src/camera.h"
#include "../src/effects.h"
#include "../src/hue_zone.h"
#include "../src/ledmapper.h"
#include "capture_scenes.h"
#include "check.h"
#include "reference_ledmapper.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>

struct Diff {
    double mean[3] = {0, 0, 0};
    int max[3] = {0, 0, 0};     // excluding the first/last LED of each side
    int maxAll = 0;             // all LEDs
    int worstLed = -1;
};

// Indices of the LEDs at the end of a side (first and last of each side)
static std::vector<bool> edgeLeds(const DeviceConfig &c)
{
    std::vector<bool> e;
    for (int n : {c.cLeftLED, c.cTopLED, c.cRightLED, c.cBottomLED})
        for (int i = 0; i < n; ++i) e.push_back(i == 0 || i == n - 1);
    return e;
}

static Diff compare(const std::vector<uint8_t> &a, const std::vector<uint8_t> &b, const DeviceConfig &c)
{
    Diff d;
    const std::vector<bool> edge = edgeLeds(c);
    const size_t n = std::min(a.size(), b.size()) / 3;
    for (size_t i = 0; i < n; ++i)
        for (int k = 0; k < 3; ++k) {
            const int x = std::abs(int(a[i * 3 + k]) - int(b[i * 3 + k]));
            d.mean[k] += x;
            if (x > d.maxAll) d.maxAll = x;
            if (!edge[i] && x > d.max[k]) { d.max[k] = x; d.worstLed = int(i); }
        }
    for (int k = 0; k < 3; ++k) d.mean[k] /= std::max<size_t>(1, n);
    return d;
}

static double gMeanWorst = 0;
static int gMaxWorst = 0;

// Runs both methods on `frames` identical pictures (black bar convergence)
static Diff run(const char *name, const DeviceConfig &c, Content kind, int seed, int orientation, int frames = 1,
                LedMapper *keep = nullptr, ReferenceLedMapper *keepOld = nullptr)
{
    LedMapper nm;
    ReferenceLedMapper om;
    LedMapper &m = keep ? *keep : nm;
    ReferenceLedMapper &o = keepOld ? *keepOld : om;
    if (!keep) m.configure(c);
    if (!keepOld) o.configure(c);
    const cv::Mat yuv = toI420(makeScene(kind, seed, orientation));
    cv::Mat bgr;
    cv::cvtColor(yuv, bgr, cv::COLOR_YUV2BGR_I420); // what the reference method saw
    std::vector<uint8_t> a, b;
    FrameStats sa;
    OldStats sb;
    bool ra = false, rb = false;
    for (int i = 0; i < frames; ++i) {
        ra = m.map(yuv, a, sa);
        rb = o.map(bgr, b, sb);
    }
    CHECK_EQ(ra, rb);
    CHECK_EQ(a.size(), b.size());
    const Diff d = compare(a, b, c);
    const double meanMax = std::max(d.mean[0], std::max(d.mean[1], d.mean[2]));
    const int maxMax = std::max(d.max[0], std::max(d.max[1], d.max[2]));
    gMeanWorst = std::max(gMeanWorst, meanMax);
    gMaxWorst = std::max(gMaxWorst, maxMax);
    std::printf("%-28s LEDs %3u  mean deviation R/G/B %.2f %.2f %.2f  max (ends excluded) %2d %2d %2d  max (all) %2d  | "
                "screen %.1f/%.1f  ambient %.1f/%.1f  peak %.0f/%.0f  average R %.1f/%.1f G %.1f/%.1f B %.1f/%.1f\n",
                name, m.total(), d.mean[0], d.mean[1], d.mean[2], d.max[0], d.max[1], d.max[2], d.maxAll,
                sa.screenMean, sb.screenMean, sa.ambientMean, sb.ambientMean, sa.peak, sb.peak,
                sa.average[0], sb.average[0], sa.average[1], sb.average[1], sa.average[2], sb.average[2]);
    CHECK(meanMax <= 3.0);
    CHECK(maxMax <= 12);
    CHECK(std::fabs(sa.screenMean - sb.screenMean) <= 2.0f);
    CHECK(std::fabs(sa.ambientMean - sb.ambientMean) <= 2.0f);
    CHECK(std::fabs(sa.peak - sb.peak) <= 12.0f);
    for (int k = 0; k < 3; ++k) CHECK(std::fabs(sa.average[k] - sb.average[k]) <= 3.0f);
    return d;
}

// Pixel by pixel conversion: identical to cvtColor(COLOR_YUV2BGR_I420) on a random picture
static void testPixelExact()
{
    cv::Mat yuv(480 * 3 / 2, 640, CV_8UC1);
    cv::randu(yuv, 0, 256);
    cv::Mat bgr;
    cv::cvtColor(yuv, bgr, cv::COLOR_YUV2BGR_I420);
    const uint8_t *Y = yuv.data, *U = Y + 640 * 480, *V = U + 320 * 240;
    long bad = 0;
    for (int y = 0; y < 480; ++y)
        for (int x = 0; x < 640; ++x) {
            uint8_t rgb[3];
            LedMapper::yuvPixel(Y[y * 640 + x], U[(y / 2) * 320 + x / 2], V[(y / 2) * 320 + x / 2], rgb);
            const cv::Vec3b p = bgr.at<cv::Vec3b>(y, x);
            if (p[2] != rgb[0] || p[1] != rgb[1] || p[0] != rgb[2]) ++bad;
        }
    std::printf("YUV -> RGB conversion: %ld pixels differ from cvtColor out of 307200\n", bad);
    CHECK_EQ(bad, 0L);
}

// Colours per side arrive on the right side, whatever the orientation
static void testSidesSemantics(int orientation)
{
    const DeviceConfig c = captureConfig(40, 65, 40, 65, orientation);
    LedMapper m;
    m.configure(c);
    std::vector<uint8_t> rgb;
    FrameStats st;
    CHECK(m.map(toI420(makeScene(SIDES, 1, orientation)), rgb, st));
    const int counts[4] = {40, 65, 40, 65};
    int base = 0;
    for (int s = 0; s < 4; ++s) {
        const int i = base + counts[s] / 2; // LED in the middle of the side
        const cv::Scalar want = SIDE_BGR[s];
        const int dr = std::abs(rgb[i * 3] - int(want[2])), dg = std::abs(rgb[i * 3 + 1] - int(want[1])), db = std::abs(rgb[i * 3 + 2] - int(want[0]));
        if (std::max(dr, std::max(dg, db)) > 25)
            std::printf("  J=%d side %d: LED %d = %d,%d,%d, expected %d,%d,%d\n", orientation, s, i, rgb[i * 3], rgb[i * 3 + 1], rgb[i * 3 + 2],
                        int(want[2]), int(want[1]), int(want[0]));
        CHECK(std::max(dr, std::max(dg, db)) <= 25);
        base += counts[s];
    }
}

static void testBlackBars()
{
    // Letterbox: both methods converge to the same bars (slow smoothing, 150 pictures)
    {
        const DeviceConfig c = captureConfig(40, 65, 40, 65);
        LedMapper m;
        ReferenceLedMapper o;
        m.configure(c);
        o.configure(c);
        run("letterbox black bars", c, LETTERBOX, 3, 1, 150, &m, &o);
        const cv::Vec4f a = m.blackBars(), b = o.blackBars();
        std::printf("  bars (top, bottom, left, right): new %.1f %.1f %.1f %.1f / reference %.1f %.1f %.1f %.1f\n",
                    a[0], a[1], a[2], a[3], b[0], b[1], b[2], b[3]);
        for (int k = 0; k < 4; ++k) CHECK(std::fabs(a[k] - b[k]) <= 1.5f);
        CHECK(a[0] > 15 && a[1] > 15); // ~13 % of 180 rows, minus the perspective
        // Transition: cells recomputed every ~2 px of inset, not at every picture; final position =
        // smoothed insets rounded
        const cv::Vec4i ap = m.appliedBars();
        std::printf("  150-picture transition: %u cell computations, applied insets %d %d %d %d\n", m.cellBuilds(),
                    ap[0], ap[1], ap[2], ap[3]);
        CHECK(m.cellBuilds() <= 20);
        for (int k = 0; k < 4; ++k) CHECK(std::abs(ap[k] - int(std::lround(a[k]))) <= 0);
        // Black screen afterwards: the bars are kept (no "pumping")
        std::vector<uint8_t> rgb;
        FrameStats st;
        const cv::Mat black = toI420(makeScene(BLACK_SCREEN, 3));
        for (int i = 0; i < 50; ++i) m.map(black, rgb, st);
        const cv::Vec4f k = m.blackBars();
        std::printf("  after 50 black pictures: %.1f %.1f %.1f %.1f\n", k[0], k[1], k[2], k[3]);
        for (int i = 0; i < 4; ++i) CHECK(std::fabs(k[i] - a[i]) < 0.01f);
    }
    {
        const DeviceConfig c = captureConfig(40, 65, 40, 65);
        LedMapper m;
        ReferenceLedMapper o;
        m.configure(c);
        o.configure(c);
        run("pillarbox black bars", c, PILLARBOX, 4, 1, 150, &m, &o);
        const cv::Vec4f a = m.blackBars(), b = o.blackBars();
        std::printf("  bars (top, bottom, left, right): new %.1f %.1f %.1f %.1f / reference %.1f %.1f %.1f %.1f\n",
                    a[0], a[1], a[2], a[3], b[0], b[1], b[2], b[3]);
        for (int k = 0; k < 4; ++k) CHECK(std::fabs(a[k] - b[k]) <= 1.5f);
        CHECK(a[2] > 20 && a[3] > 20);
    }
    {   // a channel logo in the top bar and subtitles in the bottom one: the bars stay those of the film
        const DeviceConfig c = captureConfig(40, 65, 40, 65);
        LedMapper m, plain;
        ReferenceLedMapper o;
        m.configure(c);
        plain.configure(c);
        o.configure(c);
        run("letterbox + logo + subtitles", c, LETTERBOX_LOGO, 3, 1, 150, &m, &o);
        run("letterbox (comparison)", c, LETTERBOX, 3, 1, 150, &plain, nullptr);
        const cv::Vec4f a = m.blackBars(), b = o.blackBars(), p = plain.blackBars();
        std::printf("  bars with logo: new %.1f %.1f %.1f %.1f / reference %.1f %.1f %.1f %.1f / without logo %.1f %.1f\n",
                    a[0], a[1], a[2], a[3], b[0], b[1], b[2], b[3], p[0], p[1]);
        for (int k = 0; k < 4; ++k) CHECK(std::fabs(a[k] - b[k]) <= 1.5f);
        CHECK(std::fabs(a[0] - p[0]) <= 1.f && std::fabs(a[1] - p[1]) <= 1.f);
    }
    {   // the wall lit by the LEDs reaching the screen's top edge: the bars stay
        const DeviceConfig c = captureConfig(40, 65, 40, 65);
        LedMapper m, plain;
        ReferenceLedMapper o;
        m.configure(c);
        plain.configure(c);
        o.configure(c);
        run("letterbox + lit top edge", c, LETTERBOX_GLOW, 3, 1, 150, &m, &o);
        run("letterbox (comparison)", c, LETTERBOX, 3, 1, 150, &plain, nullptr);
        const cv::Vec4f a = m.blackBars(), b = o.blackBars(), p = plain.blackBars();
        std::printf("  bars with a lit edge: new %.1f %.1f %.1f %.1f / reference %.1f %.1f %.1f %.1f / without %.1f %.1f\n",
                    a[0], a[1], a[2], a[3], b[0], b[1], b[2], b[3], p[0], p[1]);
        for (int k = 0; k < 4; ++k) CHECK(std::fabs(a[k] - b[k]) <= 1.5f);
        CHECK(std::fabs(a[0] - p[0]) <= 1.f && std::fabs(a[1] - p[1]) <= 1.f);
        // after the bars are established, pictures with the lit edge do not cancel them
        std::vector<uint8_t> rgb;
        FrameStats st;
        for (int i = 0; i < 30; ++i) plain.map(toI420(makeScene(LETTERBOX_GLOW, 3 + i)), rgb, st);
        const cv::Vec4f q = plain.blackBars();
        std::printf("  letterbox then 30 pictures with a lit edge: %.1f %.1f -> %.1f %.1f\n", p[0], p[1], q[0], q[1]);
        CHECK(std::fabs(q[0] - p[0]) <= 1.f && std::fabs(q[1] - p[1]) <= 1.f);
    }
}

static void testEdgeCases()
{
    std::vector<uint8_t> rgb;
    FrameStats st;
    const cv::Mat yuv = toI420(makeScene(BLOBS, 9));
    // Sides without LEDs
    run("left/right without LEDs", captureConfig(0, 60, 0, 60), BLOBS, 9, 1);
    run("top only", captureConfig(0, 80, 0, 0), BLOBS, 9, 1);
    // No LED: no colours, but the statistics (standby) are computed
    {
        LedMapper m;
        m.configure(captureConfig(0, 0, 0, 0));
        CHECK(!m.map(yuv, rgb, st));
        CHECK(rgb.empty());
        CHECK(st.screenMean > 5);
    }
    // Undefined corners (all at 0): whole picture, like the reference method
    {
        DeviceConfig c = captureConfig(40, 65, 40, 65);
        c.screenTrackA = c.screenTrackB = c.screenTrackC = c.screenTrackD = Point(0, 0);
        LedMapper m;
        m.configure(c);
        CHECK(m.fullFrameFallback());
        run("undefined corners", c, BLOBS, 9, 1);
    }
    // Aligned / crossed corners: rejected (the reference method computed an absurd homography)
    {
        DeviceConfig c = captureConfig(40, 65, 40, 65);
        c.screenTrackA = Point(100, 100); c.screenTrackB = Point(200, 200); c.screenTrackC = Point(300, 300); c.screenTrackD = Point(400, 400);
        LedMapper m;
        m.configure(c);
        CHECK(m.fullFrameFallback());
        CHECK(m.map(yuv, rgb, st));
        c = captureConfig(40, 65, 40, 65);
        std::swap(c.screenTrackB, c.screenTrackC); // bow tie
        m.configure(c);
        CHECK(m.fullFrameFallback());
        CHECK(m.map(yuv, rgb, st));
        CHECK_EQ(rgb.size(), size_t(210 * 3));
    }
    // Orientation outside 1..4: treated as 1 (0°)
    {
        DeviceConfig c = captureConfig(40, 65, 40, 65, 7);
        const std::vector<cv::Point2f> q = LedMapper::screenCorners(c);
        CHECK(q[0] == cv::Point2f(CORNERS[0]));
    }
    // More than 300 LEDs, and an absurd count clamped
    run("500 LEDs", captureConfig(90, 160, 90, 160), BLOBS, 9, 1);
    {
        LedMapper m;
        m.configure(captureConfig(5000, 5000, 0, 0));
        CHECK_EQ(m.total(), 2 * LedMapper::MAX_LEDS);
        CHECK(m.map(yuv, rgb, st));
        CHECK_EQ(rgb.size(), size_t(m.total()) * 3);
    }
    // Invalid pictures: odd size, type, empty
    {
        LedMapper m;
        m.configure(captureConfig(40, 65, 40, 65));
        CHECK(!m.map(cv::Mat(), rgb, st));
        CHECK(!m.map(cv::Mat(721, 640, CV_8UC1, cv::Scalar(0)), rgb, st));
        CHECK(!m.map(cv::Mat(720, 640, CV_8UC3, cv::Scalar(0)), rgb, st));
        // Another resolution: geometry recomputed automatically
        cv::Mat small;
        cv::resize(makeScene(BLOBS, 9), small, cv::Size(320, 240), 0, 0, cv::INTER_AREA);
        CHECK(m.map(toI420(small), rgb, st));
        CHECK_EQ(rgb.size(), size_t(210 * 3));
        CHECK(m.map(yuv, rgb, st)); // and back to 640×480
    }
}

// Partial copy (Camera::copySpans on LedMapper::rowSpans): the rest of the picture may hold anything,
// colours and statistics bit-exact with the whole picture
static void testPartialCopy()
{
    std::vector<DeviceConfig> cfgs;
    for (int j = 1; j <= 4; ++j) cfgs.push_back(captureConfig(40, 65, 40, 65, j));
    cfgs.push_back(captureConfig(70, 130, 70, 130));
    DeviceConfig z = captureConfig(40, 65, 40, 65);
    z.screenTrackA = z.screenTrackB = z.screenTrackC = z.screenTrackD = Point(0, 0); // whole picture
    cfgs.push_back(z);
    DeviceConfig big = captureConfig(40, 65, 40, 65); // screen overflowing the picture
    big.screenTrackA = Point(-40, 500); big.screenTrackB = Point(-20, -30); big.screenTrackC = Point(660, -10); big.screenTrackD = Point(650, 470);
    cfgs.push_back(big);
    int diff = 0;
    size_t copied = 0, totalBytes = 0;
    for (const DeviceConfig &c : cfgs)
        for (Content k : {LETTERBOX, BLOBS, MIRE}) {
            const int j = c.tvOrientation;
            const cv::Mat full = toI420(makeScene(k, 4, j));
            LedMapper a, b;
            a.configure(c);
            b.configure(c);
            cv::Mat part(full.size(), CV_8UC1);
            cv::RNG rng(77);
            for (int f = 0; f < 40; ++f) { // black bars: cell rebuilds included
                rng.fill(part, cv::RNG::UNIFORM, 0, 256);
                Camera::copySpans(full.data, part.data, 640, 480, b.rowSpans());
                std::vector<uint8_t> ra, rb;
                FrameStats sa, sb;
                a.map(full, ra, sa);
                b.map(part, rb, sb);
                if (ra != rb || sa.screenMean != sb.screenMean || sa.ambientMean != sb.ambientMean || sa.peak != sb.peak ||
                    sa.average != sb.average || a.appliedBars() != b.appliedBars())
                    ++diff;
            }
            for (const auto &sp : b.rowSpans()) copied += size_t(std::max(0, sp.second - sp.first));
            totalBytes += 640 * 480;
        }
    std::printf("partial copy: %d pictures differ from the whole picture; Y plane copied at %.0f %% on average\n", diff,
                100.0 * double(copied) / double(totalBytes));
    CHECK_EQ(diff, 0);
}

static void testSmoother()
{
    // dt = 1/30, small changes: identical to the former per-frame smoothing (large ones go faster: test_effects)
    fx::Profile p;
    p.smoothing = 30; p.mixing = 30; p.eyestrain = 200; p.average = false;
    const float avg[3] = {106, 100, 96};
    std::vector<uint8_t> in(30, 100), out;
    fx::Smoother a;
    std::vector<float> ref(in.begin(), in.end());
    std::vector<uint8_t> in2(30, 104); // at most 5 levels away once mixed: below the fast path (6 at this setting)
    const float alpha = 1.f / (1.f + 30 / 3.f), mix = 0.3f, maxStep = 55.f;
    int worst = 0;
    for (int f = 0; f < 21; ++f) {
        const std::vector<uint8_t> &x = f ? in2 : in; // 1st picture: initial state = input, then one step
        a.process(p, x, avg, out, 1.f / 30);
        for (size_t i = 0; i < ref.size(); ++i) {
            const float target = x[i] * (1 - mix) + avg[i % 3] * mix;
            float d = (target - ref[i]) * alpha;
            d = std::max(-maxStep, std::min(maxStep, d));
            ref[i] += d;
            worst = std::max(worst, std::abs(int(out[i]) - int(ref[i] + 0.5f)));
        }
    }
    std::printf("smoothing at 30 fps: max deviation from the per-frame smoothing %d\n", worst);
    CHECK(worst <= 1);
    // Same duration at 15 fps or 60 fps: same result (up to rounding), without step limit
    p.eyestrain = 0;
    fx::Smoother s15, s60;
    std::vector<uint8_t> o15, o60;
    s15.process(p, in, avg, o15, 0);
    s60.process(p, in, avg, o60, 0);
    for (int f = 0; f < 15; ++f) s15.process(p, in2, avg, o15, 1.f / 15);
    for (int f = 0; f < 60; ++f) s60.process(p, in2, avg, o60, 1.f / 60);
    int w2 = 0;
    for (size_t i = 0; i < o15.size(); ++i) w2 = std::max(w2, std::abs(int(o15[i]) - int(o60[i])));
    // Intermediate state (after 0.2 s)
    fx::Smoother t15, t60;
    t15.process(p, in, avg, o15, 0);
    t60.process(p, in, avg, o60, 0);
    for (int f = 0; f < 3; ++f) t15.process(p, in2, avg, o15, 1.f / 15);
    for (int f = 0; f < 12; ++f) t60.process(p, in2, avg, o60, 1.f / 60);
    int w3 = 0;
    for (size_t i = 0; i < o15.size(); ++i) w3 = std::max(w3, std::abs(int(o15[i]) - int(o60[i])));
    std::printf("smoothing 15 fps vs 60 fps: max deviation %d after 1 s, %d after 0.2 s\n", w2, w3);
    CHECK(w2 <= 1);
    CHECK(w3 <= 1);
    // Eye strain: the maximum speed is the same in units per second
    p.smoothing = 0; p.mixing = 0; p.eyestrain = 245; // 10 per frame at 30 fps = 300/s
    fx::Smoother e15, e60;
    std::vector<uint8_t> zero(3, 0), full(3, 255);
    e15.process(p, zero, avg, o15, 0);
    e60.process(p, zero, avg, o60, 0);
    for (int f = 0; f < 3; ++f) e15.process(p, full, avg, o15, 1.f / 15);
    for (int f = 0; f < 12; ++f) e60.process(p, full, avg, o60, 1.f / 60);
    std::printf("eye strain (300/s) after 0.2 s: %d at 15 fps, %d at 60 fps (expected 60)\n", o15[0], o60[0]);
    CHECK(std::abs(o15[0] - 60) <= 1);
    CHECK(std::abs(o60[0] - 60) <= 1);
}

// Fisheye: with LENS_DISTORTION, the zones follow the CURVED edge of the screen (same model as lens.js)
static void testLens()
{
    const double k = -0.15;
    const double real[4][2] = {{110, 395}, {110, 85}, {530, 85}, {530, 395}}; // A bottom-left, B, C, D
    double d[4][2];
    for (int i = 0; i < 4; ++i) lens::distort(k, 640, 480, real[i][0], real[i][1], d[i][0], d[i][1]);
    DeviceConfig c = captureConfig(40, 65, 40, 65);
    c.screenTrackA = Point(int(std::lround(d[0][0])), int(std::lround(d[0][1])));
    c.screenTrackB = Point(int(std::lround(d[1][0])), int(std::lround(d[1][1])));
    c.screenTrackC = Point(int(std::lround(d[2][0])), int(std::lround(d[2][1])));
    c.screenTrackD = Point(int(std::lround(d[3][0])), int(std::lround(d[3][1])));
    c.lensDistortion = -150;
    LedMapper m;
    m.configure(c, 640, 480);
    double x, y;
    // corners: straightened -> photo = given corners
    CHECK(m.projectPoint(0, 0, x, y) && std::fabs(x - d[1][0]) < 1 && std::fabs(y - d[1][1]) < 1);
    CHECK(m.projectPoint(LedMapper::W, LedMapper::H, x, y) && std::fabs(x - d[3][0]) < 1 && std::fabs(y - d[3][1]) < 1);
    // middle of the top edge: on the curve (bulging up), not on the chord
    double mx, my;
    lens::distort(k, 640, 480, 320, 85, mx, my);
    CHECK(m.projectPoint(LedMapper::W / 2.0, 0, x, y) && std::fabs(x - mx) < 1 && std::fabs(y - my) < 1);
    // without correction: the middle falls on the chord, several pixels away from the curve
    c.lensDistortion = 0;
    LedMapper flat;
    flat.configure(c, 640, 480);
    CHECK(flat.projectPoint(LedMapper::W / 2.0, 0, x, y) && y - my > 4);
    // the bulge of the edge (outside the corners' quadrilateral) is part of the copied rows
    CHECK(m.projectPoint(LedMapper::W / 2.0, 1, x, y));
    const auto &sp = m.rowSpans()[size_t(std::lround(y))];
    CHECK(sp.first <= int(x) && int(x) < sp.second);
}

// 1280×720 capture: central 16:9 band of the field, double resolution; corners and distortion stay in the
// logical 640×480 frame (camera pixel = 2·x, 2·y − 120)
static void testHd()
{
    DeviceConfig c = captureConfig(40, 65, 40, 65);
    c.screenTrackA = Point(110, 395); c.screenTrackB = Point(110, 85); c.screenTrackC = Point(530, 85); c.screenTrackD = Point(530, 395);
    LedMapper m;
    m.configure(c, 1280, 720);
    double x, y;
    CHECK(m.projectPoint(0, 0, x, y) && std::fabs(x - 220) < 1e-6 && std::fabs(y - 50) < 1e-6);      // B
    CHECK(m.projectPoint(LedMapper::W, LedMapper::H, x, y) && std::fabs(x - 1060) < 1e-6 && std::fabs(y - 670) < 1e-6); // D
    CHECK(!m.fullFrameFallback());
    // same geometry as at 640×480, up to scale: same LEDs, same order
    LedMapper v;
    v.configure(c, 640, 480);
    CHECK_EQ(m.total(), v.total());
    // with distortion: the logical centre (320, 240) is the centre of the 720p picture
    c.lensDistortion = -200;
    m.configure(c, 1280, 720);
    v.configure(c, 640, 480);
    double vx, vy;
    CHECK(m.projectPoint(LedMapper::W / 2.0, 0, x, y) && v.projectPoint(LedMapper::W / 2.0, 0, vx, vy));
    CHECK(std::fabs(x - 2 * vx) < 1e-6 && std::fabs(y - (2 * vy - 120)) < 1e-6);
}

int main()
{
    testPixelExact();
    testLens();
    testHd();
    // Thin zones (< 5 %) and 0 % = up to the centre
    {
        cv::Mat img(720, 640, CV_8UC1, cv::Scalar(128)); // uniform I420 640×480 (Y then U/V)
        std::vector<uint8_t> rgb;
        FrameStats st;
        auto built = [&](LedMapper &m, const DeviceConfig &c) { m.configure(c, 640, 480); m.map(img, rgb, st); return m.ledPixels(); };
        DeviceConfig c = captureConfig(40, 65, 40, 65);
        c.aSidesOffset = 0; c.aTopBottomOffset = 0;
        c.aSidesWidth = 2; c.aTopBottomWidth = 1;
        LedMapper fine, def, whole;
        const size_t nFine = built(fine, c);
        const size_t nDef = built(def, captureConfig(40, 65, 40, 65)); // default 2 % / 23 %
        c.aSidesWidth = 0; c.aTopBottomWidth = 0;
        const size_t nWhole = built(whole, c);
        CHECK(nFine > 0 && nFine < nDef / 4); // thin bands really taken into account
        CHECK(nWhole > nDef);                  // up to the centre: wider than the default 23 %
        // a uniform picture gives the same colour to every LED, even with 1 % bands
        CHECK(fine.map(img, rgb, st) && rgb.size() == size_t(fine.total()) * 3);
        bool same = true;
        for (size_t i = 3; i < rgb.size(); ++i) same = same && rgb[i] == rgb[i % 3];
        CHECK(same);
    }

    // Hue lights: the colour of a picture zone, from a real scene (left third red, grey in the middle, blue on the right)
    {
        const cv::Mat yuv = toI420(makeScene(SIDES, 1, 1));
        std::vector<uint8_t> rgb;
        FrameStats st;
        LedMapper m;
        m.configure(captureConfig(40, 65, 40, 65));
        CHECK(m.map(yuv, rgb, st) && m.screenRgb().empty()); // kept on request only
        m.setKeepScreenRgb(true);
        CHECK(m.map(yuv, rgb, st) && m.screenRgb().size() == size_t(LedMapper::SCREEN_COLS * LedMapper::SCREEN_ROWS * 3));
        const float bars[4] = {0, 0, 0, 0};
        auto at = [&](int x, float o[3]) {
            hue::zoneMean(m.screenRgb().data(), LedMapper::SCREEN_COLS, LedMapper::SCREEN_ROWS, bars, hue::zoneAt(x, 407), o);
        };
        float l[3], r[3];
        at(100, l);
        at(900, r);
        CHECK(l[0] > 5 * l[1] && l[0] > 5 * l[2]);
        CHECK(r[2] > 5 * r[0] && r[2] > 2 * r[1]);
    }

    const struct { const char *name; Content kind; int seed; } scenes[] = {
        {"gradient", GRADIENT, 1}, {"solid sides", SIDES, 1}, {"test pattern", MIRE, 1},
        {"blobs 1", BLOBS, 1}, {"blobs 2", BLOBS, 2}, {"blobs 3", BLOBS, 3}, {"white screen", WHITE_SCREEN, 1},
        {"black screen", BLACK_SCREEN, 1},
    };
    for (const DeviceConfig &c : {captureConfig(40, 65, 40, 65), captureConfig(70, 130, 70, 130)})
        for (const auto &s : scenes) run(s.name, c, s.kind, s.seed, 1);

    for (int j = 1; j <= 4; ++j) {
        char name[64];
        std::snprintf(name, sizeof name, "orientation J=%d (aplats)", j);
        run(name, captureConfig(40, 65, 40, 65, j), SIDES, 1, j);
        std::snprintf(name, sizeof name, "orientation J=%d (taches)", j);
        run(name, captureConfig(40, 65, 40, 65, j), BLOBS, 5, j);
        testSidesSemantics(j);
    }
    // Custom capture zones
    {
        DeviceConfig c = captureConfig(40, 65, 40, 65);
        c.aSidesOffset = 5; c.aSidesWidth = 15; c.aTopBottomOffset = 0; c.aTopBottomWidth = 30;
        run("zones 5/15 % and 0/30 %", c, BLOBS, 6, 1);
    }
    testBlackBars();
    testEdgeCases();
    testPartialCopy();
    testSmoother();
    std::printf("worst mean deviation %.2f, worst max deviation (ends excluded) %d\n", gMeanWorst, gMaxWorst);
    return report("test_ledmapper");
}
