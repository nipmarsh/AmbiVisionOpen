// Mood effects (mode 2) and temporal processing of capture mode. Plain C++ (testable).
#pragma once
#include "model.h"
#include <cstdint>
#include <vector>

namespace fx {

enum MoodSub { RELAX = 1, MANUAL = 2, DISCO = 3, RAINBOW = 4, NATURE = 5 };

// Fills `rgb` (n × 3) for time `t` (seconds). speed: MOOD_SPEED 0..200.
void mood(int submode, int speed, uint8_t r, uint8_t g, uint8_t b, unsigned n, double t, std::vector<uint8_t> &rgb);

// Smoothing parameters taken from the capture profile (GENERAL_PR_* / USER_PR_*) and the sub-mode.
struct Profile {
    int smoothing = 15;   // 0..30: temporal smoothing
    int mixing = 30;      // 0..100: share of the screen's average colour
    int eyestrain = 60;   // 0..250: change limit (eye strain), in steps per frame at 30 fps
    int fps = 30;         // maximum output rate (5..60)
    bool average = false; // "average" sub-mode: every LED shows the average colour
    float darkFloor = 8;  // residual white of dark scenes (DARK_FLOOR 0..40, as LIGHT on the strip: raised here
                          // through the output gamma, GAMMAS, which would otherwise crush it to a pink 2/1/0)
    float gamma = 1.5f;   // output gamma (mean of GAMMAS): the floor is added in the strip's light
};
Profile profileFor(const DeviceConfig &c);
// Capture styles (sub-modes of capture: smart, soft, fast, average, user) were presets of the profile's smoothing
// and mixing, which the remote sets directly: a style other than smart is folded once into the profile (soft doubles
// the smoothing, fast divides it by 3, average mixes 100 %, user copies the user profile) and capture stays smart.
// Returns true if the settings changed.
bool foldCaptureStyle(DeviceConfig &c);

// Screen average colour that the LEDs may trust (raw camera levels, before gain compensation). In a dark
// scene the tint of the average is mostly the LEDs' own light reflected on the screen plus camera noise
// (measured 2026-12-03 on a dark film: average 23,5,4 while the camera sees neutral black as neutral and a grey
// sent to the strip stays grey down to level 5): mixed into every LED and kept by the dark-floor logic, it
// turned dark scenes red. Below kAvgTrustLevel the tint is faded towards the neutral grey of the same
// luminance (fully grey at kAvgNeutralLevel and below); the luminance is kept.
constexpr float kAvgNeutralLevel = 6.f, kAvgTrustLevel = 36.f;
void trustedAverage(const float in[3], float out[3]);

// The dark floor fades out once the LED's own light reaches kFloorFade × the floor (Smoother::process).
constexpr float kFloorFade = 3.f;
// Dark scenes, lifted (Smoother::process): when the strip's mean light is below kLiftTarget × the floor, the light of
// every LED is multiplied (at most kLiftMax) up to it, and the floor's added white shrinks towards kLiftKeep of
// itself. The white floor alone gave every LED of a dark scene nearly the same white: replayed films (two, 25 min),
// on dark pictures the strip kept 9-12 % of the picture's contrast and 34-45 % of its saturation, 41-43 % and
// 70-71 % lifted, at the same light. The lift rises over kLiftRise seconds and falls at once (no flash on a cut to a
// bright scene); a black picture keeps its floor (lifted black is still black, and the floor shrinks only by half).
constexpr float kLiftTarget = 1.3f, kLiftMax = 8.f, kLiftKeep = 0.5f, kLiftRise = 1.f;

// Colours from the camera's encoding (sRGB, as the colour matrix and the spatial smoothing take them) to the strip's
// (the output tables raise values to the GAMMAS power, 1.5 by default): each LED keeps its brightest channel, the
// others are set so that the strip's light keeps the ratios of the colour in linear light. Read with gamma 1.5,
// sRGB values lost about a quarter of their saturation (an orange 200,100,50 came out 0.70/0.25/0.09 instead of
// 0.58/0.13/0.03): replaying 15 min of film with every smoothing off, 77 % of the camera's saturation reached the
// strip, 99 % with this. Grey stays grey and the light of each LED is unchanged.
void toStripEncoding(std::vector<uint8_t> &rgb, float gamma);
void toStripEncoding(float rgb[3], float gamma);

// Spatial smoothing along the strip, in linear light, around the whole strip (sides: LED counts left, top, right,
// bottom, in strip order; the last LED of a side touches the first of the next, the last of the bottom the first of
// the left). Small groups of LEDs with a colour of their own looked like a garland. The light is smoothed with a
// Gaussian of sigma SMOOTH_SHARE of the strip (3 LEDs of 421, ~5 cm), the colour with a wider one (COLOUR_SHARE):
// each LED keeps its light and takes the colour of its neighbourhood. Replaying 40 s of a film, small odd-colour
// groups per picture: 2.2 with 1/4 1/2 1/4, 0.46 with sigma 3 for both, 0.11 with sigma 5 for both (mean change
// 4.3 levels), 0.01 with 3 for the light and 6 for the colour (mean change 3.1 levels). Nothing if the counts do
// not match the size.
// Widths as set by LED_SMOOTH (lightShare, colourShare: sigmas as shares of the strip; 0 = that pass off).
constexpr float SMOOTH_SHARE = 3.f / 421.f;
constexpr float COLOUR_SHARE = 6.f / 421.f;
void spatialSmooth(std::vector<uint8_t> &rgb, const unsigned sides[4], float lightShare = SMOOTH_SHARE,
                   float colourShare = COLOUR_SHARE);

// Temporal smoothing based on real elapsed time (dt, seconds), not on the number of frames: the result no
// longer depends on the camera rate. The constants reproduce exactly the former per-frame smoothing at
// 30 fps (reference): alpha(dt) = 1 - (1 - alpha30)^(30·dt), change limit = step30 × 30 × dt.
// That pace is for small differences (camera noise). A difference past FAST_LO × the smoothing setting is a real
// change of the picture and goes faster, fully at FAST_HI × the setting (at 15: from 3 to 15 levels). The setting s
// sets that pace too, 1 / (1 + s² / 90) per picture: immediate at 0, as slow as small differences at 30. (A fixed
// 80 % per picture left the setting without any visible effect.) Film replayed, half of a scene cut at settings
// 0 / 10 / 15 / 20 / 30: 51 / 77 / 113 / 160 / 257 ms (one pace for everything: 51 / 133 / 173 / 207 / 257), with no
// more shimmer in still scenes from 15 up.
class Smoother {
public:
    static constexpr float REF_FPS = 30.f;
    // in: raw colours; avg: average colour (R,G,B); out: smoothed colours;
    // dt: time since the previous frame (clamped to 0..0.25 s)
    // gainComp: factor applied to the input colours (camera gain compensation), in floating point: no
    // rounding before smoothing (low lights no longer jump from level to level)
    void process(const Profile &p, const std::vector<uint8_t> &in, const float avg[3], std::vector<uint8_t> &out,
                 float dt = 1.f / REF_FPS, float gainComp = 1.f, std::vector<uint16_t> *fine = nullptr);
    // fine (optional): the same colours × 256, before the output hysteresis and rounding (WLED rounds at the end)
    void reset() { state_.clear(); held_.clear(); lift_ = 1.f; }
    float lift() const { return lift_; } // current dark-scene lift (1 = none)
    // Output hysteresis: a channel moves to a new whole value only once the smoothed colour is this far from
    // the one shown (measured on a dark film: ~22 values per frame went up 1 then down 1, mostly at levels 0..15,
    // where 1 level is up to 20 % of the light on the strip: a shimmer)
    static constexpr float HOLD = 0.8f;
    static constexpr float FAST_LO = 0.2f, FAST_HI = 1.f;
private:
    std::vector<float> state_;
    std::vector<uint8_t> held_; // last whole values sent
    std::vector<float> conf_; // per LED: the camera sees a real colour (1) or only noise (0)
    std::vector<float> lin_;  // per LED, this frame: light on the strip (linear) before the floor
    float lift_ = 1.f;
};

} // namespace fx
