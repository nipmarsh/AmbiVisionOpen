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
    int darkFloor = 8;    // residual white of dark scenes (0..40)
};
Profile profileFor(const DeviceConfig &c);

// Temporal smoothing based on real elapsed time (dt, seconds), not on the number of frames: the result no
// longer depends on the camera rate. The constants reproduce exactly the former per-frame smoothing at
// 30 fps (reference): alpha(dt) = 1 - (1 - alpha30)^(30·dt), change limit = step30 × 30 × dt.
class Smoother {
public:
    static constexpr float REF_FPS = 30.f;
    // in: raw colours; avg: average colour (R,G,B); out: smoothed colours;
    // dt: time since the previous frame (clamped to 0..0.25 s)
    // gainComp: factor applied to the input colours (camera gain compensation), in floating point: no
    // rounding before smoothing (low lights no longer jump from level to level)
    void process(const Profile &p, const std::vector<uint8_t> &in, const float avg[3], std::vector<uint8_t> &out,
                 float dt = 1.f / REF_FPS, float gainComp = 1.f);
    void reset() { state_.clear(); }
private:
    std::vector<float> state_;
    std::vector<float> conf_; // per LED: the camera sees a real colour (1) or only noise (0)
};

} // namespace fx
