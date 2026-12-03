// Content presence detected from MOVING PICTURES (not brightness): drives the standby of the LED strip
// and of Hue. PURE module (no OpenCV), tested on the host. The global level is removed from the metric,
// so a uniform lighting change (sun, cloud, camera gain) does not count as motion.
#pragma once
#include <cstdint>

namespace act {

// Motion metric between two frames (sampled luminances): mean of |(cur[i]−meanCur) − a·(prev[i]−meanPrev)|
// over n points, a fitted by least squares (clamped to 0.5..2). Level AND contrast are compensated: a
// sensor auto-exposure step, a gain change or uniform light (sun) gives ~0; only a change of PATTERN counts.
// n <= 0 -> 0.
float frameMotion(const uint8_t *yCur, const uint8_t *yPrev, int n);

// Decides "moving content present" from a stream of time-stamped metrics:
//  - becomes ACTIVE after wakeMs of sustained activity (metric > noise); short calm gaps (< 300 ms) are
//    tolerated, an isolated spike does not wake;
//  - becomes INACTIVE after idleMs without activity since the last moving frame: a short pause
//    (< idleMs) does not put it to sleep.
// update() returns true when active() has just CHANGED (edge).
class ActivityDetector {
public:
    void configure(float noise, int64_t wakeMs, int64_t idleMs);
    bool update(float m, int64_t nowMs);
    bool active() const { return active_; }
    // Starts "awake" with a full idle delay: avoids a standby at start-up or when resuming after a
    // calibration (during which the detector is not fed).
    void prime(int64_t nowMs) { active_ = true; lastActive_ = nowMs; activeSince_ = -1; }

private:
    float noise_ = 2.f;
    int64_t wakeMs_ = 500, idleMs_ = 60000;
    bool active_ = false;
    int64_t lastActive_ = 0;   // time of the last moving frame
    int64_t activeSince_ = -1; // start of the current sustained activity (-1 = none)
};

} // namespace act
