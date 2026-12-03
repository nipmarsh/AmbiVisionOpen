#include "lens_fit.h"
#include <algorithm>
#include <cmath>
#include <limits>

namespace lensfit {

namespace {

constexpr double K_MIN = -1, K_MAX = 0.3, CENTRE_RANGE = 100, CAP = 3;

// Bilinear luminance, a pixel's value is that of its centre; NaN outside the image
double sample(const Gray &g, double xc, double yc)
{
    const double x = xc - 0.5, y = yc - 0.5;
    if (x < 0 || y < 0 || x >= g.w - 1 || y >= g.h - 1) return std::numeric_limits<double>::quiet_NaN();
    const int x0 = int(std::floor(x)), y0 = int(std::floor(y));
    const double fx = x - x0, fy = y - y0;
    const float *p = g.px + size_t(y0) * size_t(g.w) + size_t(x0);
    return p[0] * (1 - fx) * (1 - fy) + p[1] * fx * (1 - fy) + p[g.w] * (1 - fx) * fy + p[g.w + 1] * fx * fy;
}

P und(const P &p, const lens::Lens &L)
{
    double x, y;
    lens::undistort(L, 640, 480, p.x, p.y, x, y);
    return {x, y};
}

// Distance (photo px) of the points to the straightened edge through corners a and b; outliers capped
double edgeCost(const std::vector<P> &pts, const P &a, const P &b, const lens::Lens &L)
{
    const P ua = und(a, L), ub = und(b, L);
    const double scale = std::hypot(b.x - a.x, b.y - a.y) / std::max(1e-9, std::hypot(ub.x - ua.x, ub.y - ua.y));
    double L2 = std::hypot(ub.x - ua.x, ub.y - ua.y);
    if (L2 <= 0) L2 = 1;
    double s = 0;
    for (const P &p : pts) {
        const P u = und(p, L);
        const double d = (((ub.x - ua.x) * (ua.y - u.y) - (ua.x - u.x) * (ub.y - ua.y)) / L2) * scale;
        s += std::min(CAP * CAP, d * d);
    }
    return pts.empty() ? 0 : s / double(pts.size());
}

double cost(const std::vector<std::vector<P>> &E, const std::vector<bool> &use, const P c[4], const lens::Lens &L)
{
    double s = 0;
    int n = 0;
    for (size_t i = 0; i < E.size() && i < 4; ++i) {
        if (!use[i]) continue;
        s += edgeCost(E[i], c[i], c[(i + 1) % 4], L);
        ++n;
    }
    return n ? std::sqrt(s / n) : std::numeric_limits<double>::infinity();
}

Fit fit(const std::vector<std::vector<P>> &E, std::vector<bool> use, const P c[4])
{
    int nUse = 0;
    for (size_t i = 0; i < use.size(); ++i) {
        if (use[i] && (i >= E.size() || E[i].size() < 5)) use[i] = false;
        nUse += use[i] ? 1 : 0;
    }
    Fit none;
    none.straight = none.cost = cost(E, use, c, lens::Lens());
    if (nUse < 2) return none;
    lens::Lens best(0, 320, 240);
    double bc = none.straight;
    for (double k = K_MIN; k <= K_MAX + 1e-9; k += 0.02) {
        const lens::Lens m(k, best.cx, best.cy);
        const double v = cost(E, use, c, m);
        if (v < bc) { bc = v; best = m; }
    }
    const bool centre = nUse >= 3;
    double step[3] = {0.02, 16, 16};
    for (int it = 0; it < 2000; ++it) {
        bool improved = false;
        for (int key = 0; key < (centre ? 3 : 1); ++key)
            for (int sgn : {1, -1}) {
                lens::Lens m = best;
                (key == 0 ? m.k : key == 1 ? m.cx : m.cy) += sgn * step[key];
                if (m.k < K_MIN || m.k > K_MAX || std::fabs(m.cx - 320) > CENTRE_RANGE || std::fabs(m.cy - 240) > CENTRE_RANGE) continue;
                const double v = cost(E, use, c, m);
                if (v < bc) { bc = v; best = m; improved = true; }
            }
        if (!improved) {
            for (double &s : step) s /= 2;
            if (step[0] < 1e-5) break;
        }
    }
    // kept only if it CLEARLY straightens the edges (otherwise sampling noise)
    if (!(bc < none.straight * 0.7 && none.straight - bc > 0.15)) return none;
    Fit f;
    f.ok = true;
    f.k = std::round(best.k * 1000) / 1000;
    f.cx = std::round(best.cx * 10) / 10;
    f.cy = std::round(best.cy * 10) / 10;
    f.cost = bc;
    f.straight = none.straight;
    return f;
}

} // namespace

double straightness(const std::vector<std::vector<P>> &edges, const P corners[4], const lens::Lens &L)
{
    std::vector<bool> use(edges.size(), true);
    for (size_t i = 0; i < edges.size(); ++i) use[i] = edges[i].size() >= 3;
    return cost(edges, use, corners, L);
}

Fit estimate(const std::vector<std::vector<P>> &edges, const P corners[4])
{
    std::vector<bool> use(4, true);
    Fit r = fit(edges, use, corners);
    if (!r.ok) return r;
    // ROBUST to a polluted edge (LED strip under the screen sampled instead of the edge): an edge clearly more
    // bent than the others is discarded, then the fit is redone
    const lens::Lens L(r.k, r.cx, r.cy);
    std::vector<std::pair<double, int>> per;
    for (int i = 0; i < 4 && i < int(edges.size()); ++i)
        if (edges[size_t(i)].size() >= 5) per.push_back({std::sqrt(edgeCost(edges[size_t(i)], corners[i], corners[(i + 1) % 4], L)), i});
    std::sort(per.begin(), per.end(), [](auto &a, auto &b) { return a.first > b.first; });
    if (per.size() < 4 || per[0].first < std::max(0.8, 3 * per[1].first)) return r;
    use[size_t(per[0].second)] = false;
    Fit r2 = fit(edges, use, corners);
    if (!r2.ok) return r;
    r2.straight = r.straight;
    r2.dropped = per[0].second;
    return r2;
}

std::vector<std::vector<P>> edgesFromCorners(const Gray &img, const P in[4], P out[4])
{
    // order around the quadrilateral: angular sort around the centre
    double mx = 0, my = 0;
    for (int i = 0; i < 4; ++i) { mx += in[i].x / 4; my += in[i].y / 4; }
    P c[4] = {in[0], in[1], in[2], in[3]};
    std::sort(c, c + 4, [&](const P &a, const P &b) { return std::atan2(a.y - my, a.x - mx) < std::atan2(b.y - my, b.x - mx); });
    for (int i = 0; i < 4; ++i) out[i] = c[i];
    // contrast threshold relative to the inside / outside difference (photo often dark, LEDs off)
    auto lum = [&](double x, double y) {
        const int xi = int(std::lround(x)), yi = int(std::lround(y));
        if (xi < 0 || yi < 0 || xi >= img.w || yi >= img.h) return std::numeric_limits<double>::quiet_NaN();
        return double(img.px[size_t(yi) * size_t(img.w) + size_t(xi)]);
    };
    const double inside = lum(mx, my);
    double ring = 0;
    int n = 0;
    for (const P &p : c) {
        const double v = lum(p.x + (p.x - mx) * 0.15, p.y + (p.y - my) * 0.15);
        if (!std::isnan(v)) { ring += v; ++n; }
    }
    const double minStep = std::max(6.0, std::min(20.0, std::fabs(inside - (n ? ring / n : inside)) * 0.3));

    std::vector<std::vector<P>> edges;
    for (int s = 0; s < 4; ++s) {
        const P A = c[s], B = c[(s + 1) % 4];
        const double len = std::hypot(B.x - A.x, B.y - A.y);
        std::vector<P> pts;
        if (len >= 20) {
            const double ux = (B.x - A.x) / len, uy = (B.y - A.y) / len;
            double nx = -uy, ny = ux;
            if (((A.x + B.x) / 2 - mx) * nx + ((A.y + B.y) / 2 - my) * ny < 0) { nx = -nx; ny = -ny; } // outwards
            const double span = std::max(12.0, len * 0.08);
            for (int ti = 0; ti <= 24; ++ti) {
                const double t = 0.12 + 0.76 * ti / 24;
                const double px = A.x + (B.x - A.x) * t, py = A.y + (B.y - A.y) * t;
                std::vector<std::pair<double, double>> prof;
                bool bad = false;
                for (double e = -span; e <= span + 1e-9; e += 0.5) {
                    const double v = sample(img, px + nx * e, py + ny * e);
                    if (std::isnan(v)) { bad = true; break; }
                    prof.push_back({e, v});
                }
                if (bad || prof.size() < 12) continue;
                auto avg = [&](size_t a, size_t b) { double m = 0; for (size_t i = a; i < b; ++i) m += prof[i].second; return m / double(b - a); };
                const double vin = avg(0, 4), vout = avg(prof.size() - 4, prof.size());
                // STRONGEST transition bright inside -> dark outside
                int bi = -1;
                double bd = 0;
                for (size_t i = 4; i + 4 < prof.size(); ++i) {
                    const double a = (prof[i - 4].second + prof[i - 3].second + prof[i - 2].second) / 3;
                    const double b = (prof[i + 2].second + prof[i + 3].second + prof[i + 4].second) / 3;
                    if (a - b > bd) { bd = a - b; bi = int(i); }
                }
                if (bi < 0 || bd < minStep || vin - vout < -minStep) continue;
                const size_t ib = size_t(bi);
                const double hi = (prof[ib - 4].second + prof[ib - 3].second + prof[ib - 2].second) / 3;
                const double lo = (prof[ib + 2].second + prof[ib + 3].second + prof[ib + 4].second) / 3;
                const double half = (hi + lo) / 2;
                for (size_t i = std::max<size_t>(1, ib - 3); i <= std::min(prof.size() - 1, ib + 4); ++i) {
                    const double e0 = prof[i - 1].first, v0 = prof[i - 1].second, e1 = prof[i].first, v1 = prof[i].second;
                    if (v0 >= half && v1 < half) {
                        const double ee = e0 + ((v0 - half) / (v0 - v1)) * (e1 - e0);
                        pts.push_back({px + nx * ee, py + ny * ee});
                        break;
                    }
                }
            }
        }
        edges.push_back(std::move(pts));
    }
    return edges;
}

} // namespace lensfit
