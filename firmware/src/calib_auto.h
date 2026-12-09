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
#include <array>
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

// Tint of each LED (camera calibration, white or grey pattern, LEDs off): `leds` = the colours the mapper gives for
// each LED in the strip's logical order (left, top, right, bottom: counts in `sides`), averaged over a few pictures,
// in the 0..255 values sent to the strip. Per LED, the gains that make it neutral (mean / channel), smoothed along
// its side (±4 LEDs, never across a corner; a LED too dark or saturated takes its neighbours'). Returns per side
// the mean gain in % (60..160, ZONE_GAINS) and per LED the rest, relative to that mean (0.7..1.43): the colour
// shading along a side, strongest in the corners, that one gain per side leaves. false if a side has fewer than
// 3 usable LEDs.
bool ledShading(const std::vector<double> &leds, const unsigned sides[4], int sideGain[4][3], std::vector<float> &shading);

// Colour matrix of the camera (camera calibration, LEDs off): the colours the camera gives on the black, red, green,
// blue and white patterns (mean of the LEDs, 0..255 values sent to the strip). In LINEAR light, black removed, the
// 3×3 matrix (row-major) that turns the red pattern into pure red, the green into pure green, the blue into pure
// blue and the white into a neutral white of the same mean level: the camera's cross-talk between channels
// (a projector's narrow laser primaries leak into the other channels) is undone, mixtures (orange, skin) follow.
// false if the patterns do not separate (a channel missing, singular or extreme matrix: |coefficient| > 3).
bool primaryMatrix(const double k[3], const double r[3], const double g[3], const double b[3], const double w[3], float m[9]);
// The camera's colours also depend on its GAIN (measured on the red pattern: from gain 46 to 59 red grew ×1.23
// in light, as the gain, but green ×2.1 and blue ×1.6: a red that came from a dark picture looked paler). So the
// primaries are measured at several gains, and the matrix follows the gain of each picture.
struct GainColours {
    int gain = 16;
    double k[3] = {}, r[3] = {}, g[3] = {}, b[3] = {}; // black, red, green, blue patterns at that gain
};
struct ColourTable {
    std::vector<int> gains;                // increasing
    std::vector<std::array<float, 9>> m;   // matrix at each gain
    // matrix at `gain`: interpolated in log(gain) between the measured ones, the nearest one outside them
    void at(int gain, float out[9]) const;
};
// seen[base] holds the gain the white `w` was measured at: its matrix is primaryMatrix(); the others undo the
// cross-talk measured at their own gain (each primary keeps its own channel's level, the others go to 0) with the
// white balance of the base gain. A gain whose patterns do not separate is left out; false if the base fails.
bool colourTable(const std::vector<GainColours> &seen, size_t base, const double w[3], ColourTable &out);

// Applies it to `n` R,G,B colours in place (0..255 values, through linear light, clamped to 0..255)
void applyMatrix(const float m[9], uint8_t *rgb, size_t n);

// Sensor saturation for the colour matrix: the camera's processing pulls each channel away from the grey level,
// more as the saturation rises, and clips at 0. A channel clipped to 0 is lost for good (orange seen as pure
// red); a low saturation only dulls the colours, which the matrix restores (with a little more noise).
// seen[p][i]: mean colour on primary p (0 red, 1 green, 2 blue) at sats[i]; black: colour on the black pattern.
// Unclipped, each of the two other channels of a primary is a straight line in the saturation: fitted on the
// points clearly above black (≥ 6), it gives where the channel would reach 0. Returns the index of the HIGHEST
// saturation where every such line stays at or above `margin`; the lowest saturation if none does. A channel with
// fewer than two such points is too weak to measure, and to matter (blue's red, measured 9 at the lowest
// saturation): it does not limit.
size_t pickSaturation(const std::vector<int> &sats, const std::vector<std::array<double, 3>> seen[3], const double black[3], double margin = 2);

// Number formatted for calibration log lines ("12.5")
std::string fr(double v, int decimals);

} // namespace calauto
