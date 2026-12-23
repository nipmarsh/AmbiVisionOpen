#include "ledmapper.h"
#include <algorithm>
#include <climits>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <opencv2/imgproc.hpp>
#if defined(__ARM_NEON) || defined(__ARM_NEON__)
#include <arm_neon.h>
#define AMBI_NEON 1
#endif

constexpr int LedMapper::W;
constexpr int LedMapper::H;
constexpr unsigned LedMapper::MAX_LEDS;

namespace {

// Constants of OpenCV 3.3 cvtColor(COLOR_YUV2BGR_I420) (imgproc/src/color.cpp, ITUR_BT_601_*):
// R = (max(0, Y-16)·CY + CVR·(V-128) + 2^19) >> 20, etc., then 0..255 saturation.
// i.e. BT.601 "video range": 1.164·(Y-16); +1.596·V; -0.391·U -0.813·V; +2.018·U.
// Checked pixel by pixel against cvtColor by tests/test_ledmapper.cpp.
constexpr int SHIFT = 20;
constexpr int CY = 1220542, CUB = 2116026, CUG = -409993, CVG = -852492, CVR = 1673527;
// cvtColor(COLOR_BGR2GRAY) 8 bits: (R·4899 + G·9617 + B·1868 + 2^13) >> 14
constexpr int R2Y = 4899, G2Y = 9617, B2Y = 1868;

struct Tables {
    int y[256], rv[256], gu[256], gv[256], bu[256];
    Tables()
    {
        for (int i = 0; i < 256; ++i) {
            const int c = i - 128;
            y[i] = std::max(0, i - 16) * CY;
            rv[i] = (1 << (SHIFT - 1)) + CVR * c;
            gu[i] = CUG * c;
            gv[i] = (1 << (SHIFT - 1)) + CVG * c;
            bu[i] = (1 << (SHIFT - 1)) + CUB * c;
        }
    }
};
const Tables &tables()
{
    static const Tables t; // initialisation thread-safe (C++11)
    return t;
}
inline int clamp8(int v) { return v < 0 ? 0 : (v > 255 ? 255 : v); }

// Luminance (8-bit grey of cvtColor) of a YUV pixel converted exactly to R, G, B
inline int grayOf(const Tables &t, int y, int u, int v, int &r, int &g, int &b)
{
    const int yy = t.y[y];
    r = clamp8((yy + t.rv[v]) >> SHIFT);
    g = clamp8((yy + t.gv[v] + t.gu[u]) >> SHIFT);
    b = clamp8((yy + t.bu[u]) >> SHIFT);
    return (r * R2Y + g * G2Y + b * B2Y + (1 << 13)) >> 14;
}

// LED cells: step along the strip and across (pixels of the straightened picture).
// Step 1 along: needed to stay within 12 of sharp edges (test pattern); see the bench.
#ifndef AMBI_LED_STEP_ALONG
#define AMBI_LED_STEP_ALONG 1.0
#endif
#ifndef AMBI_LED_STEP_ACROSS
#define AMBI_LED_STEP_ACROSS 2.0
#endif
constexpr double LED_STEP_ALONG = AMBI_LED_STEP_ALONG, LED_STEP_ACROSS = AMBI_LED_STEP_ACROSS;
constexpr int LED_MAX_N = 48;      // points per axis and per cell at most
constexpr int AMBIENT_STEP = 8;    // camera pixels, outside the screen
constexpr int BAR_ROW_STEP = 8;    // points per row (top/bottom black bars)
constexpr int BAR_COL_STEP = 6;    // points per column (left/right black bars)
constexpr int BLACK = 12;          // grey level considered black
constexpr int BAR_SHARE = 4;       // a line of a bar is picture when 1/BAR_SHARE of its points are above black
constexpr float BAR_STEP = 2.f;    // hysteresis of the applied insets (pixels of the straightened picture)
constexpr int RUN_ALIGN = 8;       // segment length: multiple of 8 pixels (NEON)

// Accumulation of one LED: sum over its segments of weight × (R, G, B) of each pixel, converted exactly like
// cvtColor (per-pixel saturation). Sums < 2^32: at most 48 × 48
// samples × 1024 × 255.
struct Sums { uint32_t r, g, b; };

// One pixel (scalar fallback and segment tails): same tables as yuvPixel
inline void accPixel(const Tables &t, int y, int u, int v, uint32_t w, Sums &s)
{
    const int yy = t.y[y];
    s.r += w * uint32_t(clamp8((yy + t.rv[v]) >> SHIFT));
    s.g += w * uint32_t(clamp8((yy + t.gv[v] + t.gu[u]) >> SHIFT));
    s.b += w * uint32_t(clamp8((yy + t.bu[u]) >> SHIFT));
}

#ifdef AMBI_NEON
inline uint32_t hsum(uint32x4_t a)
{
    const uint32x2_t s = vadd_u32(vget_low_u32(a), vget_high_u32(a));
    return vget_lane_u32(vpadd_u32(s, s), 0);
}

// 4 bytes (U or V) -> centred int32x4 (value - 128), without reading beyond the 4 bytes
inline int32x4_t chroma4(const uint8_t *p)
{
    uint32_t v;
    std::memcpy(&v, p, 4);
    const uint16x8_t w = vmovl_u8(vcreate_u8(uint64_t(v)));
    return vsubq_s32(vreinterpretq_s32_u32(vmovl_u16(vget_low_u16(w))), vdupq_n_s32(128));
}

// Component (y + c) >> 20 saturated to 0..255, on 8 pixels (two halves of 4)
inline uint16x8_t comp8(int32x4_t ylo, int32x4_t yhi, int32x4x2_t c)
{
    const uint16x4_t lo = vqmovun_s32(vshrq_n_s32(vaddq_s32(ylo, c.val[0]), SHIFT));
    const uint16x4_t hi = vqmovun_s32(vshrq_n_s32(vaddq_s32(yhi, c.val[1]), SHIFT));
    return vminq_u16(vcombine_u16(lo, hi), vdupq_n_u16(255));
}
#endif

// Scalar fallback (and runtime choice, see useNeon)
inline Sums accumulateScalar(const Tables &t, const uint8_t *Y, const uint8_t *U, const uint8_t *V, const LedMapper::Run *r,
                             const LedMapper::Run *e, const uint16_t *&w)
{
    Sums s{0, 0, 0};
    for (; r < e; ++r) {
        const uint8_t *py = Y + r->yOff, *pu = U + r->cOff, *pv = V + r->cOff;
        const uint32_t len = r->len;
        for (uint32_t k = 0; k < len; ++k)
            if (w[k]) accPixel(t, py[k], pu[k / 2], pv[k / 2], w[k], s);
        w += len;
    }
    return s;
}

#ifdef AMBI_NEON
inline Sums accumulateNeon(const Tables &t, const uint8_t *Y, const uint8_t *U, const uint8_t *V, const LedMapper::Run *r,
                           const LedMapper::Run *e, const uint16_t *&w)
{
    Sums s{0, 0, 0};
    uint32x4_t ar = vdupq_n_u32(0), ag = vdupq_n_u32(0), ab = vdupq_n_u32(0);
    const int32x4_t half = vdupq_n_s32(1 << (SHIFT - 1));
    for (; r < e; ++r) {
        const uint8_t *py = Y + r->yOff, *pu = U + r->cOff, *pv = V + r->cOff;
        const uint32_t len = r->len;
        uint32_t k = 0;
        for (; k + 8 <= len; k += 8) {
            // Y : max(0, Y - 16) × CY (< 2^29)
            const uint16x8_t y16 = vmovl_u8(vqsub_u8(vld1_u8(py + k), vdup_n_u8(16)));
            const int32x4_t ylo = vmulq_n_s32(vreinterpretq_s32_u32(vmovl_u16(vget_low_u16(y16))), CY);
            const int32x4_t yhi = vmulq_n_s32(vreinterpretq_s32_u32(vmovl_u16(vget_high_u16(y16))), CY);
            // U/V: 4 values for 8 pixels (even start x), terms + 2^19, duplicated in pairs
            const int32x4_t cu = chroma4(pu + k / 2), cv = chroma4(pv + k / 2);
            const int32x4_t rv = vmlaq_n_s32(half, cv, CVR);
            const int32x4_t guv = vmlaq_n_s32(vmlaq_n_s32(half, cv, CVG), cu, CUG);
            const int32x4_t bu = vmlaq_n_s32(half, cu, CUB);
            const uint16x8_t wt = vld1q_u16(w + k);
            const uint16x8_t R = comp8(ylo, yhi, vzipq_s32(rv, rv));
            const uint16x8_t G = comp8(ylo, yhi, vzipq_s32(guv, guv));
            const uint16x8_t B = comp8(ylo, yhi, vzipq_s32(bu, bu));
            ar = vmlal_u16(ar, vget_low_u16(R), vget_low_u16(wt));
            ar = vmlal_u16(ar, vget_high_u16(R), vget_high_u16(wt));
            ag = vmlal_u16(ag, vget_low_u16(G), vget_low_u16(wt));
            ag = vmlal_u16(ag, vget_high_u16(G), vget_high_u16(wt));
            ab = vmlal_u16(ab, vget_low_u16(B), vget_low_u16(wt));
            ab = vmlal_u16(ab, vget_high_u16(B), vget_high_u16(wt));
        }
        for (; k < len; ++k)
            if (w[k]) accPixel(t, py[k], pu[k / 2], pv[k / 2], w[k], s);
        w += len;
    }
    s.r += hsum(ar);
    s.g += hsum(ag);
    s.b += hsum(ab);
    return s;
}
#endif

// NEON by default when compiled in; AMBI_LED_NEON=0 forces the scalar fallback (comparison on the device:
// processing time logged by Engine every 30 s in debug mode)
bool useNeon()
{
#ifdef AMBI_NEON
    static const bool on = [] {
        const char *e = std::getenv("AMBI_LED_NEON");
        return !(e && *e == '0');
    }();
    return on;
#else
    return false;
#endif
}

} // namespace

void LedMapper::yuvPixel(int y, int u, int v, uint8_t rgb[3])
{
    const Tables &t = tables();
    const int yy = t.y[y & 0xFF];
    rgb[0] = uint8_t(clamp8((yy + t.rv[v & 0xFF]) >> SHIFT));
    rgb[1] = uint8_t(clamp8((yy + t.gv[v & 0xFF] + t.gu[u & 0xFF]) >> SHIFT));
    rgb[2] = uint8_t(clamp8((yy + t.bu[u & 0xFF]) >> SHIFT));
}

std::vector<cv::Point2f> LedMapper::screenCorners(const DeviceConfig &c)
{
    // A, B, C, D = bottom-left, top-left, top-right, bottom-right of the picture (sortCoordinates:
    // A = point closest to (0, 480), then clockwise). Orientation J: the screen is seen rotated by
    // (J-1)×90°; at 180° (camera upside down), the real bottom-left is point C.
    // (The rotation direction of J = 2 / J = 4 is not verified on a device.)
    const cv::Point2f img[4] = {cv::Point2f(c.screenTrackA.x, c.screenTrackA.y), cv::Point2f(c.screenTrackB.x, c.screenTrackB.y),
                                cv::Point2f(c.screenTrackC.x, c.screenTrackC.y), cv::Point2f(c.screenTrackD.x, c.screenTrackD.y)};
    // Orientation outside 1..4 (corrupted value): 0° rather than 270°
    const int rot = (c.tvOrientation >= 1 && c.tvOrientation <= 4) ? c.tvOrientation - 1 : 0;
    std::vector<cv::Point2f> real(4);
    for (int i = 0; i < 4; ++i) real[i] = img[(i + rot) % 4];
    return real;
}

bool LedMapper::usableQuad(const std::vector<cv::Point2f> &q, int w, int h)
{
    if (q.size() != 4) return false;
    for (const cv::Point2f &p : q) {
        if (!std::isfinite(p.x) || !std::isfinite(p.y)) return false;
        // Half-picture margin: beyond, obviously corrupted value
        if (p.x < -w / 2 || p.x > w * 3 / 2 || p.y < -h / 2 || p.y > h * 3 / 2) return false;
    }
    // Convex (excludes merged, aligned or crossed "bow-tie" points) and large enough:
    // otherwise the homography is degenerate or absurd.
    if (std::fabs(cv::contourArea(q)) < 400) return false;
    return cv::isContourConvex(q);
}

std::vector<cv::Point> LedMapper::outline() const
{
    std::vector<cv::Point> q;
    const int N = 16; // points per edge
    for (int s = 0; s < 4; ++s)
        for (int i = 0; i < N; ++i) {
            const double t = double(i) / N;
            const double u = s == 0 ? t * W : s == 1 ? W : s == 2 ? (1 - t) * W : 0;
            const double v = s == 0 ? 0 : s == 1 ? t * H : s == 2 ? H : (1 - t) * H;
            double x, y;
            project(u, v, x, y);
            q.push_back(cv::Point(int(std::lround(x)), int(std::lround(y))));
        }
    return q;
}

bool LedMapper::project(double u, double v, double &x, double &y) const
{
    // Like warpPerspective: pixel (u, v) of the straightened picture comes from hinv·(u, v, 1)
    const double X = hinv_(0, 0) * u + hinv_(0, 1) * v + hinv_(0, 2);
    const double Y = hinv_(1, 0) * u + hinv_(1, 1) * v + hinv_(1, 2);
    const double Z = hinv_(2, 0) * u + hinv_(2, 1) * v + hinv_(2, 2);
    x = y = 0;
    if (std::fabs(Z) <= 1e-12) return false;
    x = X / Z;
    y = Y / Z;
    if (lens_.k != 0) lens::distort(lens_, 640, 480, x, y, x, y); // real point -> photo point (logical)
    x = x * fs_;                                                    // logical frame -> camera pixel
    y = y * fs_ + foy_;
    if (!std::isfinite(x) || !std::isfinite(y)) { x = y = 0; return false; }
    x = std::max(-1e6, std::min(1e6, x));
    y = std::max(-1e6, std::min(1e6, y));
    return true;
}

LedMapper::Sample LedMapper::sampleAt(double u, double v) const
{
    // Nearest pixel, clamping = BORDER_REPLICATE (statistics: the mean is enough)
    double x, y;
    project(u, v, x, y);
    const int xi = std::max(0, std::min(camW_ - 1, int(std::lround(x))));
    const int yi = std::max(0, std::min(camH_ - 1, int(std::lround(y))));
    return Sample{uint32_t(yi * camW_ + xi), uint32_t((yi >> 1) * (camW_ >> 1) + (xi >> 1))};
}

LedMapper::BiSample LedMapper::biSampleAt(double u, double v) const
{
    // Coordinates at 1/32 pixel, rounded, like warpPerspective (INTER_LINEAR, INTER_BITS = 5)
    double x, y;
    project(u, v, x, y);
    const long xs = std::lround(x * 32), ys = std::lround(y * 32);
    long x0 = xs >> 5, y0 = ys >> 5; // floor (arithmetic shift)
    int wx = int(xs & 31), wy = int(ys & 31);
    // BORDER_REPLICATE: outside the picture, the neighbour is the edge pixel itself
    int dx = 1, dy = 1;
    if (x0 < 0) { x0 = 0; wx = 0; dx = 0; }
    if (x0 >= camW_ - 1) { x0 = camW_ - 1; wx = 0; dx = 0; }
    if (y0 < 0) { y0 = 0; wy = 0; dy = 0; }
    if (y0 >= camH_ - 1) { y0 = camH_ - 1; wy = 0; dy = 0; }
    return BiSample{uint16_t(x0), uint16_t(y0), uint8_t(wx), uint8_t(wy), uint8_t(dx), uint8_t(dy)};
}

void LedMapper::clearCells()
{
    runs_.clear();
    wts_.clear();
    runEnd_.clear();
    den_.clear();
    ledValid_ = false;
}

void LedMapper::configure(const DeviceConfig &c, int camWidth, int camHeight)
{
    cfg_ = c;
    ++geometryVersion_;
    configured_ = camWidth >= 16 && camHeight >= 16;
    camW_ = camWidth;
    camH_ = camHeight;
    fs_ = camW_ / 640.0;
    foy_ = (camH_ - 480.0 * fs_) / 2.0;
    const int lim = int(MAX_LEDS);
    left_ = std::max(0, std::min(lim, c.cLeftLED));
    top_ = std::max(0, std::min(lim, c.cTopLED));
    right_ = std::max(0, std::min(lim, c.cRightLED));
    bottom_ = std::max(0, std::min(lim, c.cBottomLED));
    blackBars_ = c.blackBars;
    barTop_ = barBottom_ = barLeft_ = barRight_ = 0;
    tracker_.reset();
    apTop_ = apBottom_ = apLeft_ = apRight_ = 0;
    clearCells();
    stat_.clear();
    screenN_ = 0;
    spans_.clear();
    barRows_.clear();
    barCols_.clear();
    if (!configured_) return;

    // Capture zones. Any width from 1 to 60 % (minus the offset) is accepted (the thinnest is still at least
    // 1 pixel of the 320×180 straightened picture, and each cell keeps one sample there), and 0 % = the zone
    // goes up to the CENTRE of the screen (the 4 zones cover the whole screen). Otherwise: 2 % / 23 % by
    // default.
    const float so = c.aSidesOffset / 100.f, to = c.aTopBottomOffset / 100.f;
    const float sw = c.aSidesWidth > 0 ? c.aSidesWidth / 100.f : 0.5f - so;
    const float tw = c.aTopBottomWidth > 0 ? c.aTopBottomWidth / 100.f : 0.5f - to;
    if (so >= 0 && to >= 0 && sw > 0 && tw > 0 && so + sw <= 0.6f && to + tw <= 0.6f) {
        sOff_ = so; sW_ = sw; tOff_ = to; tW_ = tw;
    } else {
        sOff_ = tOff_ = 0.02f;
        sW_ = tW_ = 0.23f;
    }

    std::vector<cv::Point2f> src = screenCorners(c); // logical 640×480 frame
    fallback_ = !usableQuad(src, 640, 480);
    // Fisheye: the homography links the straightened picture to the REAL corners (distortion removed); each
    // projected point is then distorted again (project) -> the zones follow the curved edges of the screen.
    lens_ = fallback_ ? lens::Lens() : lens::fromConfig(c.lensDistortion, c.lensCenterX, c.lensCenterY);
    if (lens_.k != 0)
        for (cv::Point2f &p : src) {
            double ux, uy;
            lens::undistort(lens_, 640, 480, p.x, p.y, ux, uy);
            p = cv::Point2f(float(ux), float(uy));
        }
    // part of the logical frame seen by the camera (640×480: all; 1280×720: rows 60 to 420)
    const float visTop = float(-foy_ / fs_), visBot = float((camH_ - foy_) / fs_);
    if (fallback_) // undefined or degenerate corners: whole picture
        src = {cv::Point2f(0, visBot), cv::Point2f(0, visTop), cv::Point2f(640, visTop), cv::Point2f(640, visBot)};
    const std::vector<cv::Point2f> dst = {cv::Point2f(0, H), cv::Point2f(0, 0), cv::Point2f(W, 0), cv::Point2f(W, H)};
    // Directly in the straightened picture -> camera direction (what warpPerspective inverted)
    cv::Mat m = cv::getPerspectiveTransform(dst, src);
    hinv_ = cv::Matx33d(m);
    bool finite = true;
    for (int i = 0; i < 9; ++i) finite = finite && std::isfinite(hinv_.val[i]);
    if (!finite) { // should not happen with a convex quadrilateral: whole picture
        fallback_ = true;
        hinv_ = cv::Matx33d(640.0 / W, 0, 0, 0, double(visBot - visTop) / H, visTop, 0, 0, 1);
    }

    // Whole screen: mean and luminance
    stat_.reserve(size_t(W / SCREEN_STEP) * (H / SCREEN_STEP) + size_t(camW_ / AMBIENT_STEP + 1) * (camH_ / AMBIENT_STEP + 1));
    // The average COLOUR only uses the central part (20..80 % of each side): near the edges the screen
    // reflects the light of the LEDs themselves (measured: edges 49,12,6 vs centre 10,4,1 in a dark scene
    // with red LEDs), which fed their own tint back through the mixing
    statCentre_.clear();
    for (int v = 0; v < H; v += SCREEN_STEP)
        for (int u = 0; u < W; u += SCREEN_STEP) {
            stat_.push_back(sampleAt(u + (SCREEN_STEP - 1) / 2.0, v + (SCREEN_STEP - 1) / 2.0));
            statCentre_.push_back(uint8_t(u >= W / 5 && u < W * 4 / 5 && v >= H / 5 && v < H * 4 / 5));
        }
    screenN_ = stat_.size();

    // Outside the screen (room light)
    cv::Mat mask(camH_, camW_, CV_8UC1, cv::Scalar(255));
    {
        const std::vector<std::vector<cv::Point>> poly{outline()}; // curved outline, camera pixels
        cv::fillPoly(mask, poly, cv::Scalar(0));
    }
    for (int y = AMBIENT_STEP / 2; y < camH_; y += AMBIENT_STEP)
        for (int x = AMBIENT_STEP / 2; x < camW_; x += AMBIENT_STEP)
            if (mask.at<uint8_t>(y, x))
                stat_.push_back(Sample{uint32_t(y * camW_ + x), uint32_t((y >> 1) * (camW_ >> 1) + (x >> 1))});

    // Zones read per picture: the screen (LED cells whatever the black bars, statistics, black bars;
    // 2-pixel margin for bilinear and rounding), plus the ambient points outside the screen
    {
        // Corners of the straightened picture brought back into the camera picture. Screen overflowing the
        // picture: out-of-field points clamped to the edge (BORDER_REPLICATE), whole picture to be safe.
        // CURVED outline (fisheye: the middle of the edges bulges out of the corners' quadrilateral; the
        // cells of that bulge must be copied)
        const std::vector<cv::Point> q = outline();
        bool outside = false;
        for (const cv::Point &p : q) outside = outside || p.x < 0 || p.y < 0 || p.x > camW_ - 1 || p.y > camH_ - 1;
        spans_.assign(size_t(camH_), std::make_pair(0, outside ? camW_ : 0));
        if (!outside) {
            cv::Mat inside(camH_, camW_, CV_8UC1, cv::Scalar(0));
            cv::fillPoly(inside, std::vector<std::vector<cv::Point>>{q}, cv::Scalar(255));
            cv::dilate(inside, inside, cv::Mat(), cv::Point(-1, -1), 2); // 3×3, twice: ±2 pixels
            for (int y = 0; y < camH_; ++y) {
                const uint8_t *row = inside.ptr<uint8_t>(y);
                int a = 0, b = camW_;
                while (a < camW_ && !row[a]) ++a;
                while (b > a && !row[b - 1]) --b;
                if (a < b) spans_[size_t(y)] = std::make_pair(a, b);
            }
        }
        for (size_t i = screenN_; i < stat_.size(); ++i) {
            const int y = int(stat_[i].y) / camW_, x = int(stat_[i].y) % camW_;
            std::pair<int, int> &sp = spans_[size_t(y)];
            if (sp.first >= sp.second) sp = std::make_pair(x, x + 1);
            else sp = std::make_pair(std::min(sp.first, x), std::max(sp.second, x + 1));
        }
    }

    // Black bars: 25 % of the rows at the top and bottom, 25 % of the columns on the left and right
    const int rl = H / 4, cl = W / 4;
    barRowsPer_ = W / BAR_ROW_STEP;
    barColsPer_ = H / BAR_COL_STEP;
    barRows_.reserve(size_t(2 * rl) * barRowsPer_);
    barCols_.reserve(size_t(2 * cl) * barColsPer_);
    for (int side = 0; side < 2; ++side)
        for (int i = 0; i < rl; ++i) {
            const int row = side ? H - 1 - i : i;
            for (int k = 0; k < barRowsPer_; ++k) barRows_.push_back(sampleAt(k * BAR_ROW_STEP + (BAR_ROW_STEP - 1) / 2.0, row));
        }
    for (int side = 0; side < 2; ++side)
        for (int i = 0; i < cl; ++i) {
            const int col = side ? W - 1 - i : i;
            for (int k = 0; k < barColsPer_; ++k) barCols_.push_back(sampleAt(col, k * BAR_COL_STEP + (BAR_COL_STEP - 1) / 2.0));
        }
}

void LedMapper::emitRuns(int ox, int oy, int bw, int bh)
{
    // Carries of weights > 65535 (pixel covered by more than 64 samples: tiny screen in the picture):
    // one-pixel segments added after the others; the sum stays exact.
    struct Extra { Run run; uint16_t w; };
    std::vector<Extra> extras; // empty (no allocation) in every realistic case
    const int planeW = camW_, hw = camW_ >> 1;
    for (int r = 0; r < bh; ++r) {
        const uint32_t *row = &acc_[size_t(r) * size_t(bw)];
        int a = 0, b = bw - 1;
        while (a < bw && !row[a]) ++a;
        if (a == bw) continue;
        while (!row[b]) --b;
        // Even start (U/V by pairs of pixels), length padded to a multiple of 8 with zero weights,
        // segment shifted left at the right edge (even width: start always even)
        int start = (ox + a) & ~1, len = ox + b + 1 - start;
        const int padded = (len + RUN_ALIGN - 1) / RUN_ALIGN * RUN_ALIGN;
        if (padded <= planeW) {
            len = padded;
            start = std::min(start, planeW - len);
        }
        const int y = oy + r;
        runs_.push_back(Run{y * planeW + start, (y >> 1) * hw + start / 2, uint32_t(len)});
        for (int x = start; x < start + len; ++x) {
            const int i = x - ox;
            uint32_t v = (i >= a && i <= b) ? row[i] : 0;
            wts_.push_back(uint16_t(std::min<uint32_t>(v, 0xFFFF)));
            for (v = v > 0xFFFF ? v - 0xFFFF : 0; v;) {
                const uint32_t part = std::min<uint32_t>(v, 0xFFFF);
                extras.push_back(Extra{Run{y * planeW + x, (y >> 1) * hw + (x >> 1), 1}, uint16_t(part)});
                v -= part;
            }
        }
    }
    for (const Extra &e : extras) {
        runs_.push_back(e.run);
        wts_.push_back(e.w);
    }
}

void LedMapper::addCell()
{
    // Bilinear weights (sum 1024 per sample) summed per pixel over the bounding box
    int x0 = INT_MAX, y0 = INT_MAX, x1 = -1, y1 = -1;
    for (const BiSample &s : cell_) {
        x0 = std::min<int>(x0, s.x);
        y0 = std::min<int>(y0, s.y);
        x1 = std::max<int>(x1, s.x + s.dx);
        y1 = std::max<int>(y1, s.y + s.dy);
    }
    const int bw = x1 - x0 + 1, bh = y1 - y0 + 1;
    acc_.assign(size_t(bw) * size_t(bh), 0);
    for (const BiSample &s : cell_) {
        const uint32_t w11 = uint32_t(s.wx) * s.wy, w01 = uint32_t(s.wx) * 32 - w11, w10 = uint32_t(s.wy) * 32 - w11;
        const uint32_t w00 = 1024 - w01 - w10 - w11;
        uint32_t *p = &acc_[size_t(s.y - y0) * size_t(bw) + size_t(s.x - x0)];
        p[0] += w00;
        p[s.dx] += w01;                    // dx = 0 at the edge: wx = 0, so w01 = w11 = 0
        p[s.dy * bw] += w10;
        p[s.dy * bw + s.dx] += w11;
    }
    emitRuns(x0, y0, bw, bh);
    runEnd_.push_back(uint32_t(runs_.size()));
    den_.push_back(uint32_t(std::max<size_t>(1, cell_.size()) * 1024));
}

void LedMapper::addCells(const cv::Rect &rr, int count, bool vertical, bool reverse)
{
    if (count <= 0) return;
    cv::Rect r = rr & cv::Rect(0, 0, W, H);
    if (r.width < 1 || r.height < 1) r = cv::Rect(0, 0, 1, 1);
    // Cell k: like resize(INTER_AREA) of the rectangle to count × 1 (or 1 × count), i.e. the pixel indices
    // [a, b) along the strip, the whole thickness across. In continuous coordinates (pixel centre =
    // integer), [a - 0.5; b - 0.5).
    const double len = vertical ? r.height : r.width;
    const double across = vertical ? r.width : r.height;
    const double org = vertical ? r.y : r.x, orgAcross = vertical ? r.x : r.y;
    const int nAcross = std::max(1, std::min(LED_MAX_N, int(std::ceil(across / LED_STEP_ACROSS))));
    for (int i = 0; i < count; ++i) {
        const int k = reverse ? count - 1 - i : i;
        const double a = org + len * k / count, b = org + len * (k + 1) / count;
        const int nAlong = std::max(1, std::min(LED_MAX_N, int(std::ceil((b - a) / LED_STEP_ALONG))));
        cell_.clear();
        for (int p = 0; p < nAlong; ++p) {
            const double s = a - 0.5 + (p + 0.5) * (b - a) / nAlong;
            for (int q = 0; q < nAcross; ++q) {
                const double t = orgAcross - 0.5 + (q + 0.5) * across / nAcross;
                cell_.push_back(vertical ? biSampleAt(t, s) : biSampleAt(s, t));
            }
        }
        addCell();
    }
}

void LedMapper::buildLedCells(const cv::Rect bands[4])
{
    clearCells();
    const size_t n = total();
    runEnd_.reserve(n);
    den_.reserve(n);
    addCells(bands[0], left_, true, true);      // left: bottom -> top
    addCells(bands[1], top_, false, false);     // top: left -> right
    addCells(bands[2], right_, true, false);    // right: top -> bottom
    addCells(bands[3], bottom_, false, true);   // bottom: right -> left
    for (int i = 0; i < 4; ++i) bandKey_[i] = bands[i];
    ledValid_ = runEnd_.size() == n;
    ++cellBuilds_;
}

void LedMapper::updateBlackBars(const uint8_t *Y, const uint8_t *U, const uint8_t *V)
{
    // Black bars (letterbox / pillarbox): first row/column whose mean exceeds black, limited to 25 %;
    // bars::Tracker then decides: content shrinks a bar at once, only a matching pair of sharp edges widens it.
    const Tables &tb = tables();
    // Scans `lines` rows (or columns) of `per` points from `first`; index of the first of bars::RUN non-black ones in a
    // row, or `lines` if there are none. Stops there: only a few rows read on a picture without bars.
    // Only points k0..k1 of each line are read (columns: the rows between the top and bottom bars, whose
    // black would otherwise darken every column). A line is picture when its mean is above black AND at least a
    // quarter of its points are: a channel logo or subtitles in a bar are bright but cover a small part of it (with
    // the mean alone they made their rows "picture", and bars::Tracker would then have
    // cancelled the bar for good); a bit of dim wall where the edge line leaves the screen spreads over many
    // points but keeps the mean low.
    auto scan = [&](const std::vector<Sample> &v, int first, int lines, int per, int k0, int k1) {
        if (per <= 0 || k1 <= k0) return float(lines);
        const int need = (k1 - k0 + BAR_SHARE - 1) / BAR_SHARE;
        auto picture = [&](int i) {
            const Sample *s = &v[size_t(first + i) * size_t(per)];
            int lit = 0, sum = 0, r, g, b;
            for (int k = k0; k < k1; ++k) {
                const int gy = grayOf(tb, Y[s[k].y], U[s[k].uv], V[s[k].uv], r, g, b);
                sum += gy;
                lit += gy > BLACK;
            }
            return lit >= need && sum > BLACK * (k1 - k0);
        };
        // first of bars::RUN picture lines in a row (a lit line at the screen's edge alone is not the picture)
        int run = 0;
        for (int i = 0; i < lines; ++i) {
            run = picture(i) ? run + 1 : 0;
            if (run == bars::RUN) return float(i + 1 - bars::RUN);
        }
        if (run) return float(lines - run); // a run cut by the end of the scanned lines counts
        return float(lines);
    };
    // Is the line found the sharp edge of a bar? Means of a line a little outside and of one a little inside.
    auto sharp = [&](const std::vector<Sample> &v, int first, int lines, int per, int k0, int k1, float at) {
        const int i = int(at);
        if (i >= lines || k1 <= k0) return false; // nothing found
        auto mean = [&](int line) {
            const Sample *s = &v[size_t(first + std::max(0, std::min(lines - 1, line))) * size_t(per)];
            int sum = 0, r, g, b;
            for (int k = k0; k < k1; ++k) sum += grayOf(tb, Y[s[k].y], U[s[k].uv], V[s[k].uv], r, g, b);
            return float(sum) / float(k1 - k0);
        };
        return bars::sharpEdge(mean(i - bars::EDGE_OUT), mean(i + bars::EDGE_IN));
    };
    const int rl = H / 4, cl = W / 4;
    if (traceBars_ && ++traceTick_ >= 30) {
        traceTick_ = 0;
        auto prof = [&](const std::vector<Sample> &v, int first, int lines, int per, std::vector<float> &out) {
            out.assign(size_t(lines), 0.f);
            for (int i = 0; i < lines && per > 0; ++i) {
                const Sample *s = &v[size_t(first + i) * size_t(per)];
                int sum = 0, r, g, b;
                for (int k = 0; k < per; ++k) sum += grayOf(tb, Y[s[k].y], U[s[k].uv], V[s[k].uv], r, g, b);
                out[size_t(i)] = float(sum) / float(per);
            }
        };
        prof(barRows_, 0, rl, barRowsPer_, barProf_[0]);
        prof(barRows_, rl, rl, barRowsPer_, barProf_[1]);
        prof(barCols_, 0, cl, barColsPer_, barProf_[2]);
        prof(barCols_, cl, cl, barColsPer_, barProf_[3]);
    }
    // The tenth at each end of a line is left out: near the corners the line can reach the wall lit by the LEDs
    // (a line of a bar then looked like picture), and that is where channel logos sit
    const int r0 = barRowsPer_ / 10, r1 = barRowsPer_ - barRowsPer_ / 10;
    const float tm = scan(barRows_, 0, rl, barRowsPer_, r0, r1), bm = scan(barRows_, rl, rl, barRowsPer_, r0, r1);
    // Whole screen black: keep the previous values (no column scan)
    if (tm >= rl && bm >= rl) return;
    // column point k is at row k·BAR_COL_STEP + 2.5: those inside the top and bottom bars are left out
    int k0 = std::min(barColsPer_, (apTop_ + BAR_COL_STEP - 3) / BAR_COL_STEP);
    int k1 = std::max(k0, std::min(barColsPer_, (H - apBottom_ - 3 + BAR_COL_STEP - 1) / BAR_COL_STEP));
    { const int cut = (k1 - k0) / 10; k0 += cut; k1 -= cut; }
    const float m[4] = {tm, bm, scan(barCols_, 0, cl, barColsPer_, k0, k1), scan(barCols_, cl, cl, barColsPer_, k0, k1)};
    const bool edge[4] = {sharp(barRows_, 0, rl, barRowsPer_, r0, r1, m[0]), sharp(barRows_, rl, rl, barRowsPer_, r0, r1, m[1]),
                          sharp(barCols_, 0, cl, barColsPer_, k0, k1, m[2]), sharp(barCols_, cl, cl, barColsPer_, k0, k1, m[3])};
    float before[4];
    for (int i = 0; i < 4; ++i) before[i] = tracker_.target(i);
    tracker_.update(m, edge);
    if (traceBars_) {
        bool drop = false;
        for (int i = 0; i < 4; ++i) drop = drop || tracker_.target(i) <= before[i] - 4;
        if (drop) {
            auto line = [&](const std::vector<Sample> &v, int first, int lines, int per, std::vector<float> &out) {
                out.assign(size_t(lines), 0.f);
                for (int i = 0; i < lines && per > 0; ++i) {
                    const Sample *s = &v[size_t(first + i) * size_t(per)];
                    int sum = 0, r, g, b;
                    for (int k = 0; k < per; ++k) sum += grayOf(tb, Y[s[k].y], U[s[k].uv], V[s[k].uv], r, g, b);
                    out[size_t(i)] = float(sum) / float(per);
                }
            };
            line(barRows_, 0, rl, barRowsPer_, shrink_.prof[0]);
            line(barRows_, rl, rl, barRowsPer_, shrink_.prof[1]);
            line(barCols_, 0, cl, barColsPer_, shrink_.prof[2]);
            line(barCols_, cl, cl, barColsPer_, shrink_.prof[3]);
            for (int i = 0; i < 4; ++i) {
                shrink_.m[i] = m[i];
                shrink_.sharp[i] = edge[i];
                shrink_.before[i] = before[i];
                shrink_.after[i] = tracker_.target(i);
            }
            ++shrink_.n;
        }
    }
    barTop_ = tracker_.smooth(0);
    barBottom_ = tracker_.smooth(1);
    barLeft_ = tracker_.smooth(2);
    barRight_ = tracker_.smooth(3);
    const float t = tracker_.target(0), b = tracker_.target(1), l = tracker_.target(2), r = tracker_.target(3);
    // Insets applied to the capture zones: integers, with hysteresis. The smoothed insets move a little at
    // every picture during a transition (~60 pictures for 40 px) and every changed rectangle forced all
    // cells (tens of thousands of points) to be reprojected at EVERY picture. Here an applied inset only
    // follows the smoothed one when it differs by at least BAR_STEP pixels, then snaps exactly (rounded)
    // once the smoothed value is within half a pixel of its target: one reprojection every BAR_STEP
    // pixels instead of every picture, and the same final position up to rounding.
    auto settle = [](float smooth, float target, int &applied) {
        const int r = int(std::lround(smooth));
        if (std::fabs(smooth - float(applied)) >= BAR_STEP || (std::fabs(target - smooth) < 0.5f && r != applied)) applied = r;
    };
    settle(barTop_, t, apTop_);
    settle(barBottom_, b, apBottom_);
    settle(barLeft_, l, apLeft_);
    settle(barRight_, r, apRight_);
}

bool LedMapper::map(const cv::Mat &i420, std::vector<uint8_t> &rgb, FrameStats &st)
{
    rgb.clear();
    st = FrameStats();
    if (!configured_ || i420.empty() || i420.type() != CV_8UC1 || !i420.isContinuous()) return false;
    const int w = i420.cols, h = i420.rows * 2 / 3;
    if (h * 3 / 2 != i420.rows || (w & 1) || (h & 1) || w < 16 || h < 16) return false;
    if (w != camW_ || h != camH_) configure(cfg_, w, h);
    const uint8_t *Y = i420.ptr<uint8_t>(0);
    const uint8_t *U = Y + size_t(w) * size_t(h);
    const uint8_t *V = U + size_t(w / 2) * size_t(h / 2);
    const Tables &tb = tables();

    // A single pass over the statistics points: screen (average colour and luminance, means of converted
    // pixels), then outside the screen (luminance only)
    {
        uint32_t sr = 0, sg = 0, sb = 0, sy = 0, cr = 0, cg = 0, cb = 0, cn = 0;
        screenGray_.resize(screenN_);
        if (keepRgb_) screenRgb_.resize(screenN_ * 3);
        const Sample *base = stat_.data(), *s = base, *e = s + screenN_, *end = s + stat_.size();
        int r, g, b;
        for (; s < e; ++s) {
            const int gy = grayOf(tb, Y[s->y], U[s->uv], V[s->uv], r, g, b);
            screenGray_[size_t(s - base)] = uint8_t(gy < 0 ? 0 : gy > 255 ? 255 : gy);
            if (keepRgb_) { uint8_t *p = &screenRgb_[size_t(s - base) * 3]; p[0] = uint8_t(r); p[1] = uint8_t(g); p[2] = uint8_t(b); }
            sy += uint32_t(gy);
            sr += uint32_t(r); sg += uint32_t(g); sb += uint32_t(b);
            if (statCentre_[size_t(s - base)]) { cr += uint32_t(r); cg += uint32_t(g); cb += uint32_t(b); ++cn; }
        }
        const float n = float(std::max<size_t>(1, screenN_));
        if (cn) st.average = cv::Vec3f(float(cr) / float(cn), float(cg) / float(cn), float(cb) / float(cn));
        else st.average = cv::Vec3f(float(sr) / n, float(sg) / n, float(sb) / n);
        st.screenMean = float(sy) / n;
        if (end > e) {
            uint32_t sa = 0;
            for (; s < end; ++s) sa += uint32_t(grayOf(tb, Y[s->y], U[s->uv], V[s->uv], r, g, b));
            st.ambientMean = float(sa) / float(end - e);
        }
    }
    if (blackBars_) updateBlackBars(Y, U, V);
    if (total() == 0) return false;

    // Useful rectangle (outside black bars, integer applied insets), then capture bands
    const float x0 = float(apLeft_), y0 = float(apTop_), bw = float(W - apLeft_ - apRight_), bh = float(H - apTop_ - apBottom_);
    auto R = [](float x, float y, float ww, float hh) { return cv::Rect(int(x), int(y), std::max(1, int(ww + 0.5f)), std::max(1, int(hh + 0.5f))); };
    const cv::Rect bands[4] = {
        R(x0 + sOff_ * bw, y0 + tOff_ * bh, sW_ * bw, (1 - 2 * tOff_) * bh),              // left
        R(x0 + sOff_ * bw, y0 + tOff_ * bh, (1 - 2 * sOff_) * bw, tW_ * bh),              // top
        R(x0 + (1 - sOff_ - sW_) * bw, y0 + tOff_ * bh, sW_ * bw, (1 - 2 * tOff_) * bh),  // right
        R(x0 + sOff_ * bw, y0 + (1 - tOff_ - tW_) * bh, (1 - 2 * sOff_) * bw, tW_ * bh),  // bottom
    };
    bool same = ledValid_;
    for (int i = 0; i < 4 && same; ++i) same = bands[i] == bandKey_[i];
    if (!same) buildLedCells(bands);
    if (!ledValid_) return false;

    const unsigned n = total();
    rgb.resize(size_t(n) * 3); // capacity kept from picture to picture: no allocation
    uint8_t *out = rgb.data();
    const Run *r = runs_.data();
    const uint16_t *wt = wts_.data();
    int peak = 0;
#ifdef AMBI_NEON
    const bool neon = useNeon();
#endif
    for (unsigned i = 0; i < n; ++i) {
        const Run *e = runs_.data() + runEnd_[i];
#ifdef AMBI_NEON
        const Sums s = neon ? accumulateNeon(tb, Y, U, V, r, e, wt) : accumulateScalar(tb, Y, U, V, r, e, wt);
#else
        const Sums s = accumulateScalar(tb, Y, U, V, r, e, wt);
#endif
        r = e;
        // Rounded mean (hardware division of the Cortex-A7)
        const uint32_t d = den_[i], half = d / 2;
        const int R = int((s.r + half) / d), G = int((s.g + half) / d), B = int((s.b + half) / d);
        out[i * 3] = uint8_t(R);
        out[i * 3 + 1] = uint8_t(G);
        out[i * 3 + 2] = uint8_t(B);
        peak = std::max(peak, std::max(R, std::max(G, B)));
    }
    st.peak = float(peak);
    return true;
}
