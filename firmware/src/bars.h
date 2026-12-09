// Black bars: from the per-picture measurement to the bars used (pure, tested on the host)
#pragma once
#include <algorithm>
#include <cstdint>

namespace bars {

// A picture's measurement says only "no content up to here": a dark scene measures bars that grow into the
// picture (measured on a scope film: the left bar went from 0 to 80 columns of 320 for seconds in every dark
// scene, the left LEDs then showing the middle of the picture). Real bars do not move, and any picture with
// content in a bar proves it is smaller: the bar followed is the smallest measured over the last WINDOW
// pictures (~10 s at 30 fps), then smoothed. A bar shrinks at once, grows only after WINDOW pictures.
class Tracker {
public:
    static constexpr int WINDOW = 300;
    static constexpr float K = 0.05f; // smoothing per picture
    void reset() { n_ = pos_ = 0; for (float &s : smooth_) s = 0; }
    // m: measured top, bottom, left, right (pixels, 0..255)
    void update(const float m[4])
    {
        for (int i = 0; i < 4; ++i) hist_[i][pos_] = uint8_t(std::max(0.f, std::min(255.f, m[i])));
        pos_ = (pos_ + 1) % WINDOW;
        n_ = std::min(n_ + 1, WINDOW);
        for (int i = 0; i < 4; ++i) {
            target_[i] = float(*std::min_element(hist_[i], hist_[i] + n_));
            smooth_[i] += (target_[i] - smooth_[i]) * K;
        }
    }
    float smooth(int i) const { return smooth_[i & 3]; }
    float target(int i) const { return target_[i & 3]; }
private:
    uint8_t hist_[4][WINDOW] = {};
    int n_ = 0, pos_ = 0;
    float smooth_[4] = {}, target_[4] = {};
};

} // namespace bars
