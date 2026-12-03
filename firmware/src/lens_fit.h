// Lens (fisheye) estimation by the device — PURE module, tested on the host (JS reference:
// tools/lens-fit-ref.js). Principle: the screen edges are STRAIGHT in reality; points are sampled along each
// edge in the picture, and the model (lens.h: k + optical centre) that straightens them is searched, edges
// anchored to the corners. Measured on a real device: 0.26 px residual along the edges.
#pragma once
#include "lens.h"
#include <cstdint>
#include <vector>

namespace lensfit {

struct P { double x, y; };

// Luminance 0..255 (one value per pixel)
struct Gray {
    int w = 0, h = 0;
    const float *px = nullptr;
};

// Points of the 4 edges (image pixels) from the corners (pixels, any order): profiles perpendicular to the
// edge, strongest transition bright inside -> dark outside, interpolated half-height point.
// cornersOut: corners in edge order (edges[i]: corner i -> i+1).
std::vector<std::vector<P>> edgesFromCorners(const Gray &img, const P cornersIn[4], P cornersOut[4]);

struct Fit {
    bool ok = false;
    double k = 0, cx = 320, cy = 240; // model (logical 640×480 frame)
    double cost = 0, straight = 0;    // mean distance to the edges (px) with / without correction
    int dropped = -1;                 // discarded (outlier) edge, -1 none
};
// edges, corners: logical 640×480 frame; corners in edge order
Fit estimate(const std::vector<std::vector<P>> &edges, const P corners[4]);

// Cost of a model (exposed for tests): RMS distance (photo px) of the points to the straightened edges
// through the corners
double straightness(const std::vector<std::vector<P>> &edges, const P corners[4], const lens::Lens &L);

} // namespace lensfit
