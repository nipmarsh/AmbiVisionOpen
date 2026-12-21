// Black bars: from the per-picture measurement to the bars used (pure, tested on the host)
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace bars {

// Lines (of the straightened picture) read on either side of a measured edge, and the rise of their mean grey that
// makes it the sharp edge of a bar rather than a dark picture fading in.
constexpr int EDGE_OUT = 3, EDGE_IN = 2;
constexpr float EDGE = 10;
// The picture starts at the first of RUN lit lines in a row. The first line at the screen's edge can touch the frame
// and the wall the LEDs light (on the box: 13, 6, 3, then black lines down to a 21-line letterbox's picture): alone it
// made the measurement "no bar" and cancelled the bars at once, a third of the film long.
constexpr int RUN = 3;
inline bool sharpEdge(float outside, float inside) { return inside - outside >= EDGE; }

// A picture's measurement says only "no content up to here": a dark scene measures bars that grow into the
// picture, and the LEDs then show the wrong place. Keeping the smallest of the last 10 s was not enough: during a
// 16:9 film (36 min logged on the box), dark edges lasting longer were taken for bars, most often on one side only,
// and 43 % of the time some LED was more than 10 % of its side away from its place. So:
// - content in a bar proves at once that it is smaller;
// - a bar only grows on evidence: both bars of the pair (top and bottom, left and right) measured the same within
//   AGREE lines, both with a sharp edge, on WINDOW pictures. Pictures without evidence (dark scenes) are not counted:
//   they neither widen the bars nor restart the count;
// - a side never goes further than PAIR lines past the other one (corners placed a little off).
class Tracker {
public:
    static constexpr int WINDOW = 300; // pictures with evidence (~10 s at 30 fps)
    static constexpr float K = 0.05f;  // smoothing per picture
    static constexpr float AGREE = 4, PAIR = 2;
    void reset() { *this = Tracker(); }
    // m: measured top, bottom, left, right (pixels, 0..255); sharp: sharpEdge() at each of them
    void update(const float m[4], const bool sharp[4])
    {
        for (int a = 0; a < 2; ++a) {
            const float x = m[2 * a], y = m[2 * a + 1], low = std::min(x, y);
            const float v[2] = {std::min(x, low + PAIR), std::min(y, low + PAIR)};
            const bool seen = std::fabs(x - y) <= AGREE && sharp[2 * a] && sharp[2 * a + 1];
            if (seen || v[0] < target_[2 * a] || v[1] < target_[2 * a + 1]) {
                for (int i = 0; i < 2; ++i) hist_[2 * a + i][pos_[a]] = uint8_t(std::max(0.f, std::min(255.f, v[i])));
                pos_[a] = (pos_[a] + 1) % WINDOW;
                n_[a] = std::min(n_[a] + 1, WINDOW);
                for (int i = 2 * a; i < 2 * a + 2; ++i) target_[i] = float(*std::min_element(hist_[i], hist_[i] + n_[a]));
            }
        }
        for (int i = 0; i < 4; ++i) smooth_[i] += (target_[i] - smooth_[i]) * K;
    }
    float smooth(int i) const { return smooth_[i & 3]; }
    float target(int i) const { return target_[i & 3]; }
private:
    uint8_t hist_[4][WINDOW] = {};
    int n_[2] = {}, pos_[2] = {};
    float smooth_[4] = {}, target_[4] = {};
};

} // namespace bars
