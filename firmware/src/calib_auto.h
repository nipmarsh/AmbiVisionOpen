// Automatic calibrations run by the device (step 0 "exposure", per-side tint) — PURE module (no OpenCV),
// tested on the host. The remote has no logic: it starts CALIBRATE={exposure} and shows the progress.
//
// Step 0:
//   1. exposure locked to the projector: a DLP projector cycles colours (wheel ~240 Hz) while the camera
//      reads the picture line by line; if the exposure is not a whole number of cycles, horizontal colour
//      bands appear and move (top and bottom LEDs changing tint). Measured: minima every 12.5 % of the frame;
//   2. reference gain (where the real-time gain settles on the white pattern): measured by the engine.
// Per-side tint (after the camera calibration): the lens does not render the same tint everywhere
// (measured: pinkish top, bluish bottom) -> R/G/B gains per side (ZONE_GAINS) that neutralise each zone.
#pragma once
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace calauto {

// Interleaved 8-bit RGB image (3 bytes per pixel), row by row
struct Rgb {
    int w = 0, h = 0;
    const uint8_t *px = nullptr;
};

struct Pt { int x, y; };

// Mean of a set of points (averaged in LINEAR light, returned as sRGB 0..255) and share of saturated points
// (a channel ≥ satLevel). Saturated points are excluded from the mean.
struct Mean { double r = 0, g = 0, b = 0, sat = 0; int n = 0; };
Mean meanAt(const Rgb &img, const std::vector<Pt> &pts, int satLevel = 250);
// LINEAR mean (0..1) of a set of points, without saturated ones
Mean linearMeanAt(const Rgb &img, const std::vector<Pt> &pts);
// Linear mean of the difference a - b over the points valid (in the picture, no channel >= 250) in BOTH pictures:
// a difference of two separate means would compare different places when saturation removes points from one
// only. Mean.sat = share of the points dropped.
Mean linearDiffAt(const Rgb &a, const Rgb &b, const std::vector<Pt> &pts);
// Luminance (Rec. 601) of an sRGB mean
inline double luma(const Mean &m) { return 0.299 * m.r + 0.587 * m.g + 0.114 * m.b; }

// Amplitude of the colour bands (%) in the rectangle [x0,x1]×[y0,y1]: mean R/G/B of each row normalised by
// its brightness, minus its moving average (window ≈ one band: h/8 rows); RMS × 100. Same as
// stripeAmplitude in tools/calib-ref.js.
double stripeAmplitude(const Rgb &img, int x0, int x1, int y0, int y1);

// --- Searches (driven by input/output functions provided by the engine) -------------------------------
using Log = std::function<void(const std::string &)>;

struct ExposureResult { int permille = 887; double amplitude = 0, worst = 0; };
// Exposure (‰ of the frame) that minimises the bands: coarse then fine sweep; among settings within 15 % of
// the best one, the longest (more light). measure() -> amplitude (%) or nullopt (cancelled / impossible:
// result nullopt).
std::optional<ExposureResult> findExposure(const std::function<void(int)> &set,
                                           const std::function<std::optional<double>()> &measure, const Log &log,
                                           int from = 1000, int to = 550, int coarse = 25, int fine = 5);

// Gains per side (%) that make each zone neutral without changing its brightness: mean of the 3 channels /
// channel, clamped to 60..160. sides: LINEAR colours left, top, right, bottom. false if a zone is too dark
// (no reliable measurement).
bool zoneGainsFromSides(const Mean sides[4], int out[4][3]);

// Strip white balance (CALIBRATE={strip}), one step of a null method: the strip shows white through the gains `g`
// (0..1, the strongest at 1) and `diff` is its halo on the wall under the screen, LINEAR, LEDs on minus off. The
// camera sees a neutral light there with the tint 1/zone (bottom ZONE_GAINS, %), so the halo is neutral when
// diff·zone is the same on the three channels. Moves `g` towards that (damped), strongest back at 1, floor 0.1;
// returns the remaining deviation (max |channel / mean − 1|), or -1 if a channel is too faint to judge.
// At convergence the three channels are at similar levels: the camera's curve no longer matters.
// `damp`: exponent of the correction (1 = full step if the camera were linear; lower it when the result oscillates).
double stripStep(const double diff[3], const int zone[3], double g[3], double damp = 0.85);

// Number formatted for calibration log lines ("12.5")
std::string fr(double v, int decimals);

} // namespace calauto
