// Lens estimation by the device (lens_fit): real rectangular screen seen through a known lens (synthetic
// picture, anti-aliased edges) -> edge sampling + estimation recover the model.
#include "../src/lens_fit.h"
#include "check.h"
#include <cmath>
#include <cstdio>
#include <vector>

using namespace lensfit;

// 640×480 picture: white pixel if its real (straightened) point is inside the real trapezoid, 4×4 sub-samples
static std::vector<float> render(const lens::Lens &L, const P real[4])
{
    std::vector<float> g(640 * 480);
    auto inside = [&](double x, double y) {
        bool c = false;
        for (int i = 0, j = 3; i < 4; j = i++)
            if ((real[i].y > y) != (real[j].y > y) && x < (real[j].x - real[i].x) * (y - real[i].y) / (real[j].y - real[i].y) + real[i].x) c = !c;
        return c;
    };
    for (int y = 0; y < 480; ++y)
        for (int x = 0; x < 640; ++x) {
            int n = 0;
            for (int a = 0; a < 4; ++a)
                for (int b = 0; b < 4; ++b) {
                    double ux, uy;
                    lens::undistort(L, 640, 480, x + (a + 0.5) / 4, y + (b + 0.5) / 4, ux, uy);
                    n += inside(ux, uy) ? 1 : 0;
                }
            g[size_t(y) * 640 + size_t(x)] = float(20 + 200 * n / 16.0);
        }
    return g;
}

int main()
{
    // real trapezoid close to the one of a real device (narrow top, far from the centre)
    const P real[4] = {{170, 140}, {470, 100}, {600, 280}, {60, 300}};
    for (const lens::Lens L : {lens::Lens(-0.8, 345, 255), lens::Lens(-0.5, 300, 230)}) {
        const std::vector<float> g = render(L, real);
        P photo[4];
        for (int i = 0; i < 4; ++i) lens::distort(L, 640, 480, real[i].x, real[i].y, photo[i].x, photo[i].y);
        P ord[4];
        const auto edges = edgesFromCorners(Gray{640, 480, g.data()}, photo, ord);
        CHECK_EQ(int(edges.size()), 4);
        for (const auto &e : edges) CHECK(e.size() >= 20);
        const Fit f = estimate(edges, ord);
        CHECK(f.ok);
        CHECK(std::fabs(f.k - L.k) < 0.06);
        CHECK(f.cost < 0.5);
        CHECK(f.straight > 1.5);
        std::printf("  lens k %.3f (%.3f), centre %.1f,%.1f (%.0f,%.0f), deviation %.2f -> %.2f px\n", f.k, L.k, f.cx, f.cy, L.cx, L.cy, f.straight, f.cost);
    }
    // screen without distortion: nothing to correct
    {
        const P sq[4] = {{110, 85}, {530, 85}, {530, 395}, {110, 395}};
        const std::vector<float> g = render(lens::Lens(), sq);
        P ord[4];
        const auto edges = edgesFromCorners(Gray{640, 480, g.data()}, sq, ord);
        CHECK(!estimate(edges, ord).ok);
    }
    return report("lens_fit");
}
