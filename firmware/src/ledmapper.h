// Camera picture -> LED colours, in the logical order of the strip: left (bottom -> top), top (left -> right),
// right (top -> bottom), bottom (right -> left). The start offset is applied afterwards by the MagicLink
// protocol.
//
// Method (fast): the whole picture is neither converted to BGR nor straightened. Each LED cell of the virtual
// straightened picture (320×180) is sampled on a regular grid (1 pixel step along the strip, 2 across),
// mapped back into the camera picture through the inverse homography, bilinearly interpolated at 1/32 pixel
// like warpPerspective, then averaged (like resize INTER_AREA).
//
// That mean is a LINEAR combination, with integer weights (1/32 × 1/32 per sample), of converted pixel
// colours. When the cells are built (once, then only when the black bars move the zones by at least
// 2 pixels, see updateBlackBars), the weights of all samples of a cell are therefore summed pixel by pixel
// and stored as contiguous row segments (int32 offsets in the Y and U/V planes + length; uint16 weights
// following, contiguous arrays). Per picture, each pixel of a segment is converted to R, G, B with the exact
// integer formula of cv::cvtColor(COLOR_YUV2BGR_I420) (BT.601 "video range", 20 bits, 0..255 saturation
// PIXEL BY PIXEL), then accumulated with its weight: bit-exact with per-sample sampling, but each pixel is
// read and converted only once (instead of once per bilinear neighbour). NEON loop (8 pixels, 4 duplicated
// U/V values) with a bit-exact scalar fallback (machines without NEON, host tests;
// AMBI_LED_NEON=0 forces it on the device to compare timings).
//
// Statistics (screen, ambient, black bars) use coarser nearest-pixel grids, converted pixel by pixel exactly
// like cvtColor then BGR -> grey. No allocation per picture (reused buffers; only rebuilding the cells allocates).
#pragma once
#include "bars.h"
#include "lens.h"
#include "model.h"
#include <opencv2/core.hpp>
#include <cstdint>
#include <vector>

struct FrameStats {
    float screenMean = 0;   // mean luminance of the straightened screen (0..255)
    float ambientMean = 0;  // mean luminance outside the screen (room light)
    float peak = 0;         // maximum component of the capture bands (for the auto gain)
    cv::Vec3f average;      // average colour of the screen (R, G, B)
};

class LedMapper {
public:
    static constexpr int W = 320, H = 180; // virtual straightened picture (16:9)
    static constexpr unsigned MAX_LEDS = 1000; // safety limit

    void configure(const DeviceConfig &c, int camWidth = 640, int camHeight = 480);
    // `i420`: YU12 picture seen as a continuous CV_8UC1 matrix of (h × 3/2) rows × w columns.
    // If the size differs from the configuration, the geometry is recomputed.
    // `rgb` receives total() × 3 bytes (R, G, B). Returns false if no LED is configured or if the picture
    // is invalid; statistics are filled as soon as the picture is valid.
    bool map(const cv::Mat &i420, std::vector<uint8_t> &rgb, FrameStats &st);
    unsigned total() const { return unsigned(left_ + top_ + right_ + bottom_); }
    // Smoothed black bars (top, bottom, left, right), in pixels of the straightened picture
    cv::Vec4f blackBars() const { return cv::Vec4f(barTop_, barBottom_, barLeft_, barRight_); }
    // Insets actually applied to the capture zones (integers, 2 px hysteresis)
    cv::Vec4i appliedBars() const { return cv::Vec4i(apTop_, apBottom_, apLeft_, apRight_); }
    // Trace: mean grey of every scanned row/column (top, bottom, left, right; from the edge inwards), refreshed
    // about once a second while enabled
    void setTraceBars(bool on) { traceBars_ = on; }
    const std::vector<float> &barProfile(int side) const { return barProf_[side & 3]; }
    // Debug (bar trace on): the last picture whose measurement shrank a bar by 4 lines or more
    struct BarShrink { unsigned n = 0; float m[4] = {}, before[4] = {}, after[4] = {}; bool sharp[4] = {}; std::vector<float> prof[4]; };
    const BarShrink &barShrink() const { return shrink_; }
    // Incremented at each (re)configuration, including automatic ones (picture size): rowSpans() changed
    unsigned geometryVersion() const { return geometryVersion_; }
    // Number of LED cell computations since creation (measurement, tests)
    unsigned cellBuilds() const { return cellBuilds_; }
    // True if the configured corners were rejected (undefined / degenerate): whole picture used
    bool fullFrameFallback() const { return fallback_; }
    // Picture pixels read by map(), row by row of the Y plane: [first, last + 1) (empty if first >= last).
    // Every possible position of the cells (black bars included), of the statistics and of the black bars,
    // with a margin: Camera only copies that out of the driver buffer. Recomputed at configuration; empty
    // before.
    const std::vector<std::pair<int, int>> &rowSpans() const { return spans_; }
    // Pixels read and converted per picture for the LEDs (padded segments included): measurement, bench
    size_t ledPixels() const { return wts_.size(); }
    // Luminances (0..255) of the SCREEN sample points of the last mapped picture, in a stable order: used by
    // the moving-picture detection (comparison with the previous picture). Reused buffer, valid until the
    // next map().
    const std::vector<uint8_t> &screenGray() const { return screenGray_; }
    // Colours (R, G, B) of the same points, SCREEN_COLS per row, kept only on request (zones of the Hue lights)
    static constexpr int SCREEN_STEP = 4, SCREEN_COLS = W / SCREEN_STEP, SCREEN_ROWS = (H + SCREEN_STEP - 1) / SCREEN_STEP;
    void setKeepScreenRgb(bool on) { keepRgb_ = on; if (!on) screenRgb_.clear(); }
    const std::vector<uint8_t> &screenRgb() const { return screenRgb_; }

    // Real screen corners (bottom-left, top-left, top-right, bottom-right) from points A, B, C, D (sorted
    // like sortCoordinates) and the orientation J{1..4}.
    static std::vector<cv::Point2f> screenCorners(const DeviceConfig &c);
    // Usable quadrilateral: convex, not degenerate, large enough, close to the picture
    static bool usableQuad(const std::vector<cv::Point2f> &q, int camWidth, int camHeight);
    // YUV pixel conversion identical to OpenCV 3.3 cvtColor(COLOR_YUV2BGR_I420) (output R,G,B)
    static void yuvPixel(int y, int u, int v, uint8_t rgb[3]);
    // Point (u, v) of the straightened picture -> photo pixel (distortion included): tests, measurements
    bool projectPoint(double u, double v, double &x, double &y) const { return project(u, v, x, y); }
    // Retained capture zones (fractions of the straightened picture): offset and width of sides, top/bottom
    void captureBands(float &sOff, float &sW, float &tOff, float &tW) const { sOff = sOff_; sW = sW_; tOff = tOff_; tW = tW_; }

    // Segment of a Y-plane row: `len` consecutive pixels from `yOff` (even start x), pixel k reading U/V at
    // `cOff + k/2`; its weights follow those of the previous segment. `len` is a multiple of 8 (padded with
    // zero weights), except at the right edge of a narrow picture and for weight carries > 65535
    // (one-pixel segments).
    struct Run { int32_t yOff, cOff; uint32_t len; };

private:
    // Nearest sample: offsets in the Y plane and in the U/V planes (half resolution)
    struct Sample { uint32_t y, uv; };
    // Bilinear sample (cell construction): top-left pixel, right/bottom neighbour present or not (edge),
    // weights at 1/32 (like warpPerspective, INTER_BITS = 5)
    struct BiSample { uint16_t x, y; uint8_t wx, wy, dx, dy; };

    DeviceConfig cfg_;
    bool configured_ = false, fallback_ = false;
    int camW_ = 0, camH_ = 0;
    cv::Matx33d hinv_;                  // straightened picture -> camera picture (REAL point, undistorted)
    lens::Lens lens_;                   // lens (lens.h); k = 0: no correction
    // LOGICAL 640×480 FRAME = full 4:3 field of the sensor (corners, distortion, protocol). Camera pixel =
    // logical × fs_ (+ foy_ in y): 640×480 -> identity; 1280×720 -> ×2, −120 (16:9 band).
    double fs_ = 1, foy_ = 0;
    std::vector<cv::Point> outline() const; // CURVED outline of the screen in camera pixels
    int left_ = 0, top_ = 0, right_ = 0, bottom_ = 0;
    float sOff_ = 0.02f, sW_ = 0.23f, tOff_ = 0.02f, tW_ = 0.23f;
    bool blackBars_ = true;
    float barTop_ = 0, barBottom_ = 0, barLeft_ = 0, barRight_ = 0; // smoothed insets (pixels)
    int apTop_ = 0, apBottom_ = 0, apLeft_ = 0, apRight_ = 0;       // applied insets (integers)
    bars::Tracker tracker_;
    bool traceBars_ = false;
    int traceTick_ = 0;
    std::vector<float> barProf_[4];
    BarShrink shrink_;
    unsigned cellBuilds_ = 0, geometryVersion_ = 0;

    // Fixed grids (computed at configuration)
    std::vector<Sample> stat_;          // whole screen (first screenN_ points), then outside the screen
    size_t screenN_ = 0;
    std::vector<uint8_t> statCentre_;   // per screen point: 1 in the central part used for the average colour
    std::vector<uint8_t> screenGray_;   // luminance per screen point of the last picture (see screenGray())
    bool keepRgb_ = false;
    std::vector<uint8_t> screenRgb_;    // see screenRgb()
    std::vector<Sample> barRows_;       // rows of the top then bottom 25 % (barRowsPer_ points per row)
    std::vector<Sample> barCols_;       // columns of the left then right 25 % (barColsPer_ points)
    int barRowsPer_ = 0, barColsPer_ = 0;
    std::vector<std::pair<int, int>> spans_;  // voir rowSpans()

    // LED cells (recomputed when the capture rectangles change), as contiguous arrays: segments and
    // weights, end of the segments and sum of the weights of each LED
    std::vector<Run> runs_;
    std::vector<uint16_t> wts_;
    std::vector<uint32_t> runEnd_;      // end (excluded) of the segments of each LED
    std::vector<uint32_t> den_;         // sum of the weights = 1024 × number of samples
    cv::Rect bandKey_[4];
    bool ledValid_ = false;
    // Construction buffers (reused from one construction to the next)
    std::vector<BiSample> cell_;
    std::vector<uint32_t> acc_;

    bool project(double u, double v, double &x, double &y) const; // straightened picture -> camera
    Sample sampleAt(double u, double v) const;   // point of the straightened picture -> nearest pixel
    BiSample biSampleAt(double u, double v) const;
    void clearCells();
    void buildLedCells(const cv::Rect bands[4]);
    void addCells(const cv::Rect &r, int count, bool vertical, bool reverse);
    void addCell();                     // cell_ -> segments and weights of one LED
    // acc_ (bw × bh box of the Y plane at (ox, oy)) -> segments + weights
    void emitRuns(int ox, int oy, int bw, int bh);
    void updateBlackBars(const uint8_t *Y, const uint8_t *U, const uint8_t *V);
};
