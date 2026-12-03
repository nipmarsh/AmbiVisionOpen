#include "screenfinder.h"
#include "remote_proto.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <opencv2/imgproc.hpp>


using P = cv::Point2f;
static float cross(const P &o, const P &a, const P &b) { return (a.x - o.x) * (b.y - o.y) - (a.y - o.y) * (b.x - o.x); }
static float polyArea(const std::vector<P> &q)
{
    float a = 0;
    for (size_t i = 0; i < q.size(); ++i) a += q[i].x * q[(i + 1) % q.size()].y - q[(i + 1) % q.size()].x * q[i].y;
    return std::fabs(a) / 2;
}

// Maximum-area quadrilateral inscribed in the hull (detect-ref.js: maxAreaQuad)
static std::vector<P> maxAreaQuad(std::vector<P> h)
{
    if (h.size() > 40) {
        std::vector<P> s;
        s.reserve(40);
        const double step = h.size() / 40.0;
        for (int i = 0; i < 40; ++i) s.push_back(h[size_t(i * step)]);
        h.swap(s);
    }
    const size_t n = h.size();
    std::vector<P> best;
    if (n < 4) return best;
    float bestA = -1;
    auto tri = [](const P &a, const P &b, const P &c) { return std::fabs(cross(a, b, c)) / 2; };
    for (size_t i = 0; i < n; ++i)
        for (size_t j = i + 1; j < n; ++j)
            for (size_t k = j + 1; k < n; ++k) {
                const float a1 = tri(h[i], h[j], h[k]);
                float la = -1;
                size_t bl = 0;
                for (size_t l = k + 1; l < n; ++l) {
                    const float a2 = tri(h[i], h[k], h[l]);
                    if (a2 > la) { la = a2; bl = l; }
                }
                if (la < 0) continue;
                if (a1 + la > bestA) { bestA = a1 + la; best = {h[i], h[j], h[k], h[bl]}; }
            }
    return best;
}

static bool isConvexQuad(const std::vector<P> &q)
{
    if (q.size() != 4) return false;
    int sign = 0;
    for (int i = 0; i < 4; ++i) {
        const float c = cross(q[size_t(i)], q[size_t((i + 1) % 4)], q[size_t((i + 2) % 4)]);
        if (std::fabs(c) < 1e-3f) return false;
        const int s = c > 0 ? 1 : -1;
        if (sign && s != sign) return false;
        sign = s;
    }
    return true;
}

struct Line { float px, py, dx, dy; };
static bool fitLine(const std::vector<P> &pts, Line &L)
{
    if (pts.size() < 4) return false;
    cv::Vec4f v;
    cv::fitLine(pts, v, cv::DIST_HUBER, 0, 0.01, 0.01); // robust to outliers
    L = Line{v[2], v[3], v[0], v[1]};
    return true;
}
static bool intersect(const Line &a, const Line &b, P &out)
{
    const float det = a.dx * b.dy - a.dy * b.dx;
    if (std::fabs(det) < 1e-6f) return false;
    const float t = ((b.px - a.px) * b.dy - (b.py - a.py) * b.dx) / det;
    out = P(a.px + t * a.dx, a.py + t * a.dy);
    return true;
}

// Corners = intersections of the local tangents of the contour (detect-ref.js: refineQuad/localSides).
// Also returns those tangents (one per side of the corner, towards the previous then the next corner) for
// the full-resolution sub-pixel refinement.
static std::vector<P> refine(const std::vector<P> &q, const std::vector<P> &contour, std::vector<std::array<Line, 2>> &tang,
                             std::vector<bool> &tangOk)
{
    std::vector<P> out;
    out.reserve(4);
    tang.assign(4, {});
    tangOk.assign(4, false);
    for (int s = 0; s < 4; ++s) {
        const P C = q[size_t(s)], Pp = q[size_t((s + 3) % 4)], N = q[size_t((s + 1) % 4)];
        const float lmin = std::min(float(cv::norm(Pp - C)), float(cv::norm(N - C)));
        const float rmin = std::max(2.5f, lmin * 0.04f), rmax = lmin * 0.3f;
        auto unit = [&](const P &A) { P d = A - C; const float n = float(cv::norm(d)); return n > 0 ? d * (1 / n) : d; };
        const P uP = unit(Pp), uN = unit(N);
        std::vector<P> sp, sn;
        for (const P &p : contour) {
            const P v = p - C;
            const float r = float(cv::norm(v));
            if (r < rmin || r > rmax) continue;
            const float cp = v.dot(uP) / r, cn = v.dot(uN) / r;
            if (std::max(cp, cn) < 0.85f) continue;
            (cp > cn ? sp : sn).push_back(p);
        }
        Line a, b;
        P x;
        const bool ok = fitLine(sp, a) && fitLine(sn, b) && intersect(a, b, x) && cv::norm(x - C) < std::max(8.f, lmin * 0.1f);
        out.push_back(ok ? x : C);
        if (ok) {
            // oriented from the corner towards the neighbouring corner
            if (a.dx * uP.x + a.dy * uP.y < 0) { a.dx = -a.dx; a.dy = -a.dy; }
            if (b.dx * uN.x + b.dy * uN.y < 0) { b.dx = -b.dx; b.dy = -b.dy; }
            tang[size_t(s)] = {a, b};
            tangOk[size_t(s)] = true;
        }
    }
    return out;
}

// Segmentation on the working map: quadrilateral (working frame), local tangents,
// inside - outside contrast (map8 units), confidence.
struct Found {
    std::vector<P> quad;
    std::vector<std::array<Line, 2>> tang;
    std::vector<bool> tangOk;
    double contrast = 0;
};
static bool fromMap(const cv::Mat &map8, float minContrast, ScreenResult &r, Found &f)
{
    const int WW = map8.cols, WH = map8.rows;
    cv::Mat g, mask;
    cv::GaussianBlur(map8, g, cv::Size(5, 5), 0);
    cv::threshold(g, mask, 0, 255, cv::THRESH_BINARY | cv::THRESH_OTSU);
    const cv::Mat k = cv::getStructuringElement(cv::MORPH_RECT, cv::Size(3, 3));
    cv::morphologyEx(mask, mask, cv::MORPH_OPEN, k);
    cv::morphologyEx(mask, mask, cv::MORPH_CLOSE, k);

    // Inside / outside contrast: screen off or uniform picture -> clear failure
    const double in = cv::mean(g, mask)[0], out = cv::mean(g, 255 - mask)[0];
    if (in - out < minContrast) {
        r.reason = "not enough contrast";
        return false;
    }
    f.contrast = in - out;
    std::vector<std::vector<cv::Point>> contours;
    cv::findContours(mask, contours, cv::RETR_EXTERNAL, cv::CHAIN_APPROX_NONE); // mask is not used afterwards
    double bestScore = -1;
    std::vector<P> bestHull, bestContour;
    double bestArea = 0;
    int bestSides = 0;
    for (const auto &c : contours) {
        const double area = cv::contourArea(c);
        if (area < WW * WH * 0.02) continue;
        std::vector<cv::Point> hull;
        cv::convexHull(c, hull);
        const double solidity = std::min(1.0, area / std::max(1.0, cv::contourArea(hull)));
        const cv::Moments m = cv::moments(c);
        const double cx = m.m10 / m.m00 / WW - 0.5, cy = m.m01 / m.m00 / WH - 0.5;
        const double central = 1 - std::min(0.6, std::hypot(cx, cy));
        const cv::Rect bb = cv::boundingRect(c);
        const int sides = (bb.x <= 2) + (bb.y <= 2) + (bb.x + bb.width >= WW - 2) + (bb.y + bb.height >= WH - 2);
        static constexpr double pen[5] = {1, 0.5, 0.2, 0.1, 0.05};
        const double score = area * solidity * solidity * central * pen[sides];
        if (score > bestScore) {
            bestScore = score;
            bestHull.clear();
            bestHull.reserve(hull.size());
            for (const cv::Point &p : hull) bestHull.emplace_back(p.x + 0.5f, p.y + 0.5f);
            bestContour.clear();
            bestContour.reserve(c.size());
            for (const cv::Point &p : c) bestContour.emplace_back(p.x + 0.5f, p.y + 0.5f);
            bestArea = area;
            bestSides = sides;
        }
    }
    if (bestScore < 0) {
        r.reason = "no large enough area";
        return false;
    }
    if (bestSides == 4) {
        // Area touching all four borders: it is the whole room (lighting), not the screen
        r.reason = "area without border (whole picture)";
        return false;
    }
    std::vector<P> q = maxAreaQuad(bestHull);
    if (q.size() != 4) {
        r.reason = "unusable contour";
        return false;
    }
    // Refinement refused if it makes the quadrilateral non-convex (outlier tangents)
    const std::vector<P> rq = refine(q, bestContour, f.tang, f.tangOk);
    if (isConvexQuad(rq)) q = rq;
    else f.tangOk.assign(4, false);
    const float qa = std::max(1.f, polyArea(q));
    float conf = std::min(1.f, float(bestArea) / qa);
    const float frac = qa / float(WW * WH);
    if (frac < 0.05f) conf *= frac / 0.05f;
    if (bestSides > 0) conf *= 0.7f;
    f.quad = q;
    r.confidence = conf;
    r.ok = conf >= 0.5f;
    if (!r.ok) r.reason = "uncertain detection";
    return r.ok;
}

// SUB-PIXEL refinement at full resolution (detect-ref.js: subpixelRefine): the two local tangents of each
// corner are followed with perpendicular profiles on the full-resolution map; the edge is where the value
// crosses halfway between inside and outside. One robust line per side, corner = intersection. A corner that
// cannot be refined keeps its value.
static std::vector<P> subpixel(const std::vector<P> &Q, const Found &f, const cv::Mat &full, float sx, float sy, double minStep)
{
    const int W = full.cols, H = full.rows;
    auto S = [&](float xc, float yc) -> float {
        const float x = xc - 0.5f, y = yc - 0.5f; // a pixel's value = that of its centre
        if (x < 0 || y < 0 || x >= W - 1 || y >= H - 1) return NAN;
        const int x0 = int(x), y0 = int(y);
        const float fx = x - x0, fy = y - y0;
        const float *r0 = full.ptr<float>(y0), *r1 = full.ptr<float>(y0 + 1);
        return r0[x0] * (1 - fx) * (1 - fy) + r0[x0 + 1] * fx * (1 - fy) + r1[x0] * (1 - fx) * fy + r1[x0 + 1] * fx * fy;
    };
    P ctr(0, 0);
    for (const P &p : Q) ctr += p * 0.25f;
    const float span = std::max(4.f, 2.5f * std::max(sx, sy));
    std::vector<P> out(Q);
    for (int s = 0; s < 4; ++s) {
        const P C = Q[size_t(s)];
        const P nb[2] = {Q[size_t((s + 3) % 4)], Q[size_t((s + 1) % 4)]};
        Line L[2];
        int nl = 0;
        for (int k = 0; k < 2; ++k) {
            const P A = nb[k];
            const float len = float(cv::norm(A - C));
            if (len < 10) break;
            float ux, uy;
            if (f.tangOk.size() == 4 && f.tangOk[size_t(s)]) { ux = f.tang[size_t(s)][size_t(k)].dx; uy = f.tang[size_t(s)][size_t(k)].dy; }
            else { ux = (A.x - C.x) / len; uy = (A.y - C.y) / len; }
            const float un = std::hypot(ux, uy);
            if (un < 1e-6f) break;
            ux /= un; uy /= un;
            float nx = -uy, ny = ux; // normal, pointing outside the screen
            std::vector<P> pts;
            for (float d = len * 0.04f; d <= len * 0.25f; d += 1.5f) {
                const float px = C.x + ux * d, py = C.y + uy * d;
                if ((px - ctr.x) * nx + (py - ctr.y) * ny < 0) { nx = -nx; ny = -ny; }
                std::vector<std::pair<float, float>> prof;
                bool bad = false;
                for (float e = -span; e <= span + 1e-6f; e += 0.25f) {
                    const float v = S(px + nx * e, py + ny * e);
                    if (std::isnan(v)) { bad = true; break; }
                    prof.emplace_back(e, v);
                }
                if (bad || prof.size() < 9) continue;
                float vin = 0, vout = 0;
                for (int i = 0; i < 4; ++i) { vin += prof[size_t(i)].second; vout += prof[prof.size() - 1 - size_t(i)].second; }
                vin /= 4; vout /= 4;
                if (vin - vout < minStep) continue;
                const float half = (vin + vout) / 2;
                for (size_t i = 1; i < prof.size(); ++i) {
                    const float e0 = prof[i - 1].first, v0 = prof[i - 1].second, e1 = prof[i].first, v1 = prof[i].second;
                    if (v0 >= half && v1 < half) {
                        const float ee = e0 + ((v0 - half) / (v0 - v1)) * (e1 - e0);
                        pts.emplace_back(px + nx * ee, py + ny * ee);
                        break;
                    }
                }
            }
            if (!fitLine(pts, L[nl])) break;
            ++nl;
        }
        P x;
        if (nl == 2 && intersect(L[0], L[1], x) && cv::norm(x - C) <= 3 * span) out[size_t(s)] = x;
    }
    return out;
}

void ScreenStats::add(const cv::Mat &gray8)
{
    if (gray8.empty() || gray8.type() != CV_8UC1) return;
    if (sum.empty() || sum.size() != gray8.size()) {
        sum = cv::Mat::zeros(gray8.size(), CV_32F);
        sq = cv::Mat::zeros(gray8.size(), CV_32F);
        n = 0;
    }
    cv::accumulate(gray8, sum);
    cv::accumulateSquare(gray8, sq);
    ++n;
}

static ScreenResult findScreenImpl(const ScreenStats &st)
{
    ScreenResult r;
    if (st.n <= 0 || st.sum.empty()) {
        r.reason = "no image";
        return r;
    }
    const int W0 = st.sum.cols, H0 = st.sum.rows;
    const float n = float(st.n);
    const cv::Mat mean = st.sum / n;
    cv::Mat var = st.sq / n - mean.mul(mean);
    cv::Mat sd;
    cv::sqrt(cv::max(var, 0), sd);
    // 320-wide working map WITH THE RIGHT ASPECT (16:9 at 1280×720), full resolution kept for the sub-pixel
    // refinement
    const int WW = 320, WH = std::max(16, int(std::lround(320.0 * H0 / W0)));
    const float sx = float(W0) / WW, sy = float(H0) / WH;
    auto attempt = [&](const cv::Mat &full, double alpha, float minContrast, const char *method) {
        ScreenResult m;
        cv::Mat work, map8;
        cv::resize(full, work, cv::Size(WW, WH), 0, 0, cv::INTER_AREA);
        work.convertTo(map8, CV_8U, alpha);
        Found f;
        if (!fromMap(map8, minContrast, m, f)) return m;
        std::vector<P> Q;
        for (const P &p : f.quad) Q.emplace_back(p.x * sx, p.y * sy);
        Q = subpixel(Q, f, full, sx, sy, 0.25 * f.contrast / alpha);
        m.method = method;
        m.camW = W0;
        m.camH = H0;
        // corners in the original image (sub-pixel) + stretched 640×480 frame, sorted together
        Point pts[4];
        for (int i = 0; i < 4; ++i)
            pts[i] = Point(std::max(0, std::min(639, int(std::lround(Q[size_t(i)].x * 640.f / W0)))),
                           std::max(0, std::min(479, int(std::lround(Q[size_t(i)].y * 480.f / H0)))));
        Point sorted[4] = {pts[0], pts[1], pts[2], pts[3]};
        rp::sortTrackingPoints(sorted);
        bool used[4] = {false, false, false, false};
        for (int i = 0; i < 4; ++i) {
            m.corners[i] = sorted[i];
            for (int j = 0; j < 4; ++j)
                if (!used[j] && pts[j].x == sorted[i].x && pts[j].y == sorted[i].y) {
                    used[j] = true;
                    m.cam[i] = Q[size_t(j)];
                    break;
                }
        }
        return m;
    };
    if (st.n >= 5) {
        double mx;
        cv::minMaxLoc(sd, nullptr, &mx);
        if (mx > 8) {
            ScreenResult m = attempt(sd, 255.0 / mx, 25, "motion");
            if (m.ok) return m;
        }
    }
    r = attempt(mean, 1.0, 30, "brightness");
    if (!r.ok && r.reason.empty()) r.reason = "screen not found";
    return r;
}

ScreenResult findScreen(const ScreenStats &st)
{
    // Called in a worker thread: an OpenCV exception must never stop it
    try {
        return findScreenImpl(st);
    } catch (const cv::Exception &e) {
        ScreenResult r;
        r.reason = std::string("OpenCV error: ") + e.what();
        return r;
    } catch (const std::exception &e) {
        ScreenResult r;
        r.reason = std::string("error: ") + e.what();
        return r;
    }
}

ScreenResult findScreen(const std::vector<cv::Mat> &frames)
{
    try {
        ScreenStats st;
        for (const cv::Mat &f : frames) {
            // Empty frames or unexpected formats (faulty camera): ignored, no exception
            if (f.empty() || f.depth() != CV_8U) continue;
            cv::Mat g;
            if (f.channels() == 3) cv::cvtColor(f, g, cv::COLOR_BGR2GRAY);
            else if (f.channels() == 4) cv::cvtColor(f, g, cv::COLOR_BGRA2GRAY);
            else if (f.channels() == 1) g = f;
            else continue;
            if (!st.sum.empty() && g.size() != st.sum.size()) continue; // mixed sizes: ignored
            st.add(g);
        }
        return findScreen(st);
    } catch (const std::exception &e) {
        ScreenResult r;
        r.reason = std::string("error: ") + e.what();
        return r;
    }
}
