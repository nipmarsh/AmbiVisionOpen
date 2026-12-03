// Content presence detected from MOVING PICTURES (not brightness): drives the standby of the LED strip
// and of Hue. PURE module (no OpenCV), tested on the host. The global level is removed from the metric,
// so a uniform lighting change (sun, cloud, camera gain) does not count as motion.
#pragma once
#include <cstdint>
#include <vector>

namespace act {

// Motion metric between two frames (sampled luminances): mean of |(cur[i]−meanCur) − a·(prev[i]−meanPrev)|
// over n points, a fitted by least squares (clamped to 0.5..2). Level AND contrast are compensated: a
// sensor auto-exposure step, a gain change or uniform light (sun) gives ~0; only a change of PATTERN counts.
// n <= 0 -> 0.
float frameMotion(const uint8_t *yCur, const uint8_t *yPrev, int n);

// Decides "moving content present" from a stream of time-stamped metrics:
//  - a frame counts as moving when the metric exceeds threshold() = max(noise, floor + kFloorMargin), where
//    floor is the 10th percentile of the recent metrics (~2 min): the camera noise of the CURRENT scene.
//    Measured on a device (2026-12-03, projector off): the noise rises with the camera gain (~1.5 at gain 30,
//    ~4 at gain 200-250 at dawn / dusk) but stays within 1 of its own median, while real motion jumps well
//    above it (dark film at gain 250: ~7.5); a fixed threshold of 4 woke the LEDs at dawn and dusk;
//  - becomes ACTIVE after wakeMs of sustained activity; short calm gaps (< 300 ms) are
//    tolerated, an isolated spike does not wake;
//  - becomes INACTIVE after idleMs without activity since the last moving frame: a short pause
//    (< idleMs) does not put it to sleep.
// update() returns true when active() has just CHANGED (edge).
class ActivityDetector {
public:
    // adapt = false: fixed threshold (noise) as before; margin: above the measured floor (kFloorMargin by default)
    void configure(float noise, int64_t wakeMs, int64_t idleMs, float margin = kFloorMargin, bool adapt = true);
    bool update(float m, int64_t nowMs);
    bool active() const { return active_; }
    // Current threshold and noise floor (for the tuning trace)
    float threshold() const;
    float floor() const { return floor_; }
    static constexpr float kFloorMargin = 1.5f;   // above the floor: measured noise stays < +1 of its median
    static constexpr int kFloorEvery = 4;          // one metric in 4 kept (~0.6 s at one metric per 150 ms)
    static constexpr int kFloorWindow = 200;       // ~2 min of kept metrics
    static constexpr int kFloorMinSamples = 16;    // below: floor not known yet (0)
    // Cap: highest noise floor measured (~4.4 at p99, gain 250 at dusk). A film with no still shot would
    // otherwise raise the floor to its own motion and put the LEDs to sleep during the film
    static constexpr float kFloorMax = 4.5f;
    // Starts "awake" with a full idle delay: avoids a standby at start-up or when resuming after a
    // calibration (during which the detector is not fed).
    void prime(int64_t nowMs) { active_ = true; lastActive_ = nowMs; activeSince_ = -1; }

private:
    float noise_ = 2.f, margin_ = kFloorMargin;
    bool adapt_ = true;
    int64_t wakeMs_ = 500, idleMs_ = 60000;
    bool active_ = false;
    int64_t lastActive_ = 0;   // time of the last moving frame
    int64_t activeSince_ = -1; // start of the current sustained activity (-1 = none)
    std::vector<float> hist_;  // ring of kept metrics
    int histPos_ = 0, sub_ = 0;
    float floor_ = 0.f;
    void learn(float m);
};

} // namespace act
