// Lens distortion (fisheye / barrel) — SAME model as public/lens.js (source of truth):
// "division" model around the OPTICAL centre c (logical 640×480 frame, not necessarily the image centre;
// measured on a device: ~(340, 255)), radius normalised by the half diagonal:
//   p_real = c + (p_photo − c) / (1 + k · ρ²),  ρ = |p_photo − c| / (diagonal / 2)
// k < 0: barrel. Closed-form inverse in both directions. Pure header-only module, tested on the host
// against lens.js values. Chosen on a real photo: 0.3 px residual along the screen edges, versus 3 px with
// a centred 1 + kρ² polynomial.
#pragma once
#include <algorithm>
#include <cmath>

namespace lens {

struct Lens {
    double k = 0, cx = 320, cy = 240;
    Lens() = default;
    Lens(double kk, double x = 320, double y = 240) : k(kk), cx(x), cy(y) {} // implicit: Lens l = -0.2
};

// Real (undistorted) point -> point in the image: rd = 2ru / (1 + √(1 − 4k·ru²))
inline void distort(const Lens &L, int w, int h, double x, double y, double &ox, double &oy)
{
    ox = x;
    oy = y;
    if (L.k == 0) return;
    const double R = std::hypot(double(w), double(h)) / 2.0;
    const double dx = x - L.cx, dy = y - L.cy;
    const double ru = std::hypot(dx, dy) / R;
    if (ru < 1e-12) return;
    const double s = 2.0 / (1.0 + std::sqrt(std::max(0.0, 1.0 - 4.0 * L.k * ru * ru)));
    ox = L.cx + dx * s;
    oy = L.cy + dy * s;
}

// Image point -> real point (exact inverse; outside the model domain the denominator is clamped)
inline void undistort(const Lens &L, int w, int h, double x, double y, double &ox, double &oy)
{
    ox = x;
    oy = y;
    if (L.k == 0) return;
    const double R = std::hypot(double(w), double(h)) / 2.0;
    const double dx = x - L.cx, dy = y - L.cy;
    const double s = 1.0 / std::max(0.05, 1.0 + L.k * (dx * dx + dy * dy) / (R * R));
    ox = L.cx + dx * s;
    oy = L.cy + dy * s;
}

// Transmitted as LENS_DISTORTION= k{1000 + k·1000} x{cx·10} y{cy·10}; stored as k·1000 (−1000..300) and
// tenths of a logical pixel (image centre ± 100 px)
inline double kFromMilli(int milli) { return std::fmax(-1.0, std::fmin(0.3, milli / 1000.0)); }
inline Lens fromConfig(int kMilli, int cx10, int cy10) { return Lens(kFromMilli(kMilli), cx10 / 10.0, cy10 / 10.0); }

} // namespace lens
