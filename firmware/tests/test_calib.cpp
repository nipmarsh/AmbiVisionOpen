// C++ port of the `cal` module checked against tools/calib-ref.js: reference values generated with the same
// fixed inputs. Numerical agreement expected.
#include "../src/calib.h"
#include "check.h"
#include <array>
#include <cmath>
#include <vector>

using namespace cal;
static bool near(double a, double b, double tol) { return std::fabs(a - b) <= tol; }

int main()
{
    // srgbToLinear {0, 10, 128, 255}
    CHECK(near(srgbToLinear(0), 0.0, 1e-12));
    CHECK(near(srgbToLinear(10), 0.003035269835488375, 1e-9));
    CHECK(near(srgbToLinear(128), 0.21586050011389926, 1e-9));
    CHECK(near(srgbToLinear(255), 1.0, 1e-12));

    // chroma: neutral (~0), tinted
    {
        double n[3] = {0.5, 0.5, 0.5};
        CHECK(near(chroma(n), 0.009256166872370655, 1e-6));
        double t[3] = {0.6, 0.4, 0.3};
        CHECK(near(chroma(t), 18.703420381536507, 1e-6));
    }

    // solve: A·x = b
    {
        std::vector<double> x;
        CHECK(solve({{2, 1, -1}, {-3, -1, 2}, {-2, 1, 2}}, {8, -11, -3}, x));
        CHECK(near(x[0], 2.0, 1e-9));
        CHECK(near(x[1], 3.0, 1e-9));
        CHECK(near(x[2], -1.0, 1e-9));
        // singular -> false
        std::vector<double> y;
        CHECK(!solve({{1, 1}, {1, 1}}, {2, 3}, y));
    }

    // leastSquares: overdetermined
    {
        std::vector<double> c;
        CHECK(leastSquares({{1, 1}, {1, 2}, {1, 3}, {1, 4}}, {2.1, 3.9, 6.1, 7.9}, 1e-9, c));
        CHECK(near(c[0], 0.1000000008299999, 1e-7));
        CHECK(near(c[1], 1.959999999658, 1e-7));
    }

    // fitLocalLinear: exactly linear data y = A0 + J0·x -> finds A0, J0
    {
        const double A0[3] = {5, -3, 2};
        const double J0[3][3] = {{0.9, 0.1, 0.0}, {0.05, 0.8, 0.1}, {0.0, 0.1, 0.85}};
        const double X[5][3] = {{10, 20, 30}, {40, 30, 20}, {25, 25, 25}, {50, 10, 40}, {15, 45, 35}};
        std::vector<std::array<double, 3>> xs, ys;
        for (int i = 0; i < 5; ++i) {
            std::array<double, 3> x = {X[i][0], X[i][1], X[i][2]};
            std::array<double, 3> y{};
            for (int c = 0; c < 3; ++c) y[size_t(c)] = A0[c] + J0[c][0] * x[0] + J0[c][1] * x[1] + J0[c][2] * x[2];
            xs.push_back(x);
            ys.push_back(y);
        }
        LocalModel m;
        CHECK(fitLocalLinear(xs, ys, 40, m));
        CHECK(near(m.a[0], 4.999999938493669, 1e-6));
        CHECK(near(m.a[1], -2.9999999629299565, 1e-6));
        CHECK(near(m.a[2], 1.9999999755630338, 1e-6));
        CHECK(near(m.J[0][0], 0.9000000004617439, 1e-6));
        CHECK(near(m.J[0][2], 1.133899873633933e-9, 1e-6));
        CHECK(near(m.J[1][1], 0.7999999996874507, 1e-6));
        CHECK(near(m.J[2][2], 0.8500000004476338, 1e-6));
        // too few samples -> false
        std::vector<std::array<double, 3>> few(xs.begin(), xs.begin() + 3);
        std::vector<std::array<double, 3>> fewY(ys.begin(), ys.begin() + 3);
        LocalModel dummy;
        CHECK(!fitLocalLinear(few, fewY, 40, dummy));
    }

    // solveBounded: free case, then a case where two parameters hit their bounds (active set)
    {
        LocalModel m;
        m.a[0] = 2;
        m.a[1] = -4;
        m.a[2] = 8;
        const double J[3][3] = {{0.9, 0.05, 0.0}, {0.1, 0.85, 0.05}, {0.0, 0.1, 0.8}};
        for (int i = 0; i < 3; ++i)
            for (int j = 0; j < 3; ++j) m.J[i][j] = J[i][j];
        const double xc[3] = {0, 0, 0};
        double out[3];
        CHECK(solveBounded(m, 50, xc, 0.02, -60, 60, out));
        CHECK(near(out[0], 21.502471665500604, 1e-6));
        CHECK(near(out[1], 27.838972290930737, 1e-6));
        CHECK(near(out[2], 15.04167830360617, 1e-6));
        // tight bounds: parameter 1 at the upper bound (5), parameter 2 at the lower bound (-5), 0 recomputed
        double out2[3];
        CHECK(solveBounded(m, 50, xc, 0.02, -5, 5, out2));
        CHECK(near(out2[0], 1.9678297055057605, 1e-6));
        CHECK(near(out2[1], 5.0, 1e-9));
        CHECK(near(out2[2], -5.0, 1e-9));
    }

    // --- CameraCalib: simulated camera identical to the JS reference -----------------------------
    {
        struct SimCam {
            double base[3];
            double M[3][3];
            double mul;
            int cur[3] = {0, 0, 0};
            void apply(const int g[3]) { cur[0] = g[0]; cur[1] = g[1]; cur[2] = g[2]; }
            Meas measure() const
            {
                auto toS = [](double l) {
                    const double c = l <= 0.0031308 ? l * 12.92 : 1.055 * std::pow(l, 1.0 / 2.4) - 0.055;
                    return std::floor(std::max(0.0, std::min(1.0, c)) * 255.0 + 0.5);
                };
                double lin[3];
                for (int c = 0; c < 3; ++c) {
                    const double v = base[c] + mul * (M[c][0] * cur[0] + M[c][1] * cur[1] + M[c][2] * cur[2]);
                    lin[c] = std::max(0.0, std::min(1.0, v));
                }
                Meas m;
                m.r = toS(lin[0]);
                m.g = toS(lin[1]);
                m.b = toS(lin[2]);
                m.saturated = (m.r >= 255 || m.g >= 255 || m.b >= 255) ? 1.0 : 0.0;
                return m;
            }
        };
        const double M3[3][3] = {{1, 0.05, 0}, {0.05, 1, 0.05}, {0, 0.05, 1}};
        auto mkCam = [&](double b0, double b1, double b2, double mul) {
            SimCam c;
            c.base[0] = b0;
            c.base[1] = b1;
            c.base[2] = b2;
            for (int i = 0; i < 3; ++i)
                for (int j = 0; j < 3; ++j) c.M[i][j] = M3[i][j];
            c.mul = mul;
            return c;
        };
        auto run = [](SimCam cam, std::vector<std::array<int, 3>> &applies, Step &done) {
            const int start[3] = {0, 0, 0};
            CameraCalib calib(start, 60, 2, 20, 30);
            done = runCameraCalib(
                calib, [&]() { return cam.measure(); },
                [&](const int g[3]) {
                    applies.push_back({g[0], g[1], g[2]});
                    cam.apply(g);
                });
        };
        auto eqSeq = [](const std::vector<std::array<int, 3>> &a, const std::vector<std::array<int, 3>> &b) {
            if (a.size() != b.size()) return false;
            for (size_t i = 0; i < a.size(); ++i)
                if (a[i] != b[i]) return false;
            return true;
        };

        // converge: [0,0,0] -> 3 probes -> [9,-6,-26], C* 3.79 -> 0.94, code 0
        {
            std::vector<std::array<int, 3>> ap;
            Step d;
            run(mkCam(0.44, 0.47, 0.50, 0.0012), ap, d);
            std::vector<std::array<int, 3>> exp = {{0, 0, 0}, {20, 0, 0}, {0, -20, 0}, {0, 0, -20}, {9, -6, -26}};
            CHECK(eqSeq(ap, exp));
            CHECK_EQ(d.code, 0);
            CHECK(d.result[0] == 9 && d.result[1] == -6 && d.result[2] == -26);
            CHECK(near(d.cBefore, 3.7934868885736046, 1e-6));
            CHECK(near(d.cAfter, 0.940949272673647, 1e-6));
        }
        // already neutral: a single measurement, gains unchanged
        {
            std::vector<std::array<int, 3>> ap;
            Step d;
            run(mkCam(0.47, 0.47, 0.47, 0.0012), ap, d);
            CHECK_EQ(ap.size(), size_t(1));
            CHECK_EQ(d.code, 0);
            CHECK(d.result[0] == 0 && d.result[1] == 0 && d.result[2] == 0);
        }
        // saturated at the floor: expo -30, -60, still saturated -> code 1, original gains
        {
            std::vector<std::array<int, 3>> ap;
            Step d;
            run(mkCam(1.5, 1.5, 1.5, 0.0012), ap, d);
            std::vector<std::array<int, 3>> exp = {{0, 0, 0}, {-30, -30, -30}, {-60, -60, -60}};
            CHECK(eqSeq(ap, exp));
            CHECK_EQ(d.code, 1);
            CHECK(d.result[0] == 0 && d.result[1] == 0 && d.result[2] == 0);
        }
        // no effect: 3 probes without change -> code 2, original gains
        {
            std::vector<std::array<int, 3>> ap;
            Step d;
            run(mkCam(0.40, 0.46, 0.50, 0.0), ap, d);
            std::vector<std::array<int, 3>> exp = {{0, 0, 0}, {20, 0, 0}, {0, -20, 0}, {0, 0, -20}};
            CHECK(eqSeq(ap, exp));
            CHECK_EQ(d.code, 2);
            CHECK(d.result[0] == 0 && d.result[1] == 0 && d.result[2] == 0);
        }
        // partial limit: neutrality outside ±60 -> code 3, gains within bounds
        {
            std::vector<std::array<int, 3>> ap;
            Step d;
            run(mkCam(0.33, 0.47, 0.57, 0.0012), ap, d);
            std::vector<std::array<int, 3>> exp = {{0, 0, 0}, {20, 0, 0}, {0, -20, 0}, {0, 0, -20}, {60, -11, -52}, {60, -11, -60}};
            CHECK(eqSeq(ap, exp));
            CHECK_EQ(d.code, 3);
            CHECK(d.result[0] == 60 && d.result[1] == -11 && d.result[2] == -60);
            for (int i = 0; i < 3; ++i) CHECK(std::abs(d.result[i]) <= 60);
        }

        // --- CalibController: snapshot / undo / restart (simulated IO) -------------------------
        const auto convCam = mkCam(0.44, 0.47, 0.50, 0.0012); // "converge" trajectory -> {9,-6,-26}
        // drives a controller until Done with a copy of the camera
        auto drive = [](CalibController &ctl, SimCam cam) {
            Step s = ctl.start();
            cam.apply(s.gains);
            for (;;) {
                s = ctl.step(cam.measure());
                if (s.kind == Step::Apply) cam.apply(s.gains);
                else break;
            }
        };

        // undo after a complete run: restores the initial gains
        {
            CalibController ctl;
            const int start[3] = {0, 0, 0};
            ctl.setGains(start);
            drive(ctl, convCam);
            int g[3];
            ctl.gains(g);
            CHECK(g[0] == 9 && g[1] == -6 && g[2] == -26); // non-trivial result
            CHECK(!ctl.active());
            CHECK(ctl.done());
            CHECK_EQ(ctl.code(), 0);
            ctl.undo();
            ctl.gains(g);
            CHECK(g[0] == 0 && g[1] == 0 && g[2] == 0); // back to the start
            CHECK(!ctl.active());
        }

        // undo during a run: also restores the start
        {
            CalibController ctl;
            const int start[3] = {0, 0, 0};
            ctl.setGains(start);
            SimCam cam = convCam;
            Step s = ctl.start();
            cam.apply(s.gains);
            ctl.step(cam.measure()); // one step (probe)
            CHECK(ctl.active());
            ctl.undo();
            CHECK(!ctl.active());
            int g[3];
            ctl.gains(g);
            CHECK(g[0] == 0 && g[1] == 0 && g[2] == 0);
        }

        // restart during a run: starts again cleanly (no mixing of samples) -> same result as a fresh
        // run, snapshot preserved
        {
            CalibController ctl;
            const int start[3] = {0, 0, 0};
            ctl.setGains(start);
            SimCam cam = convCam;
            Step s = ctl.start();
            cam.apply(s.gains);
            ctl.step(cam.measure());
            ctl.step(cam.measure()); // halfway (current gains = a probe)
            CHECK(ctl.active());
            // restart: new calibration from the snapshot
            drive(ctl, convCam);
            int g[3];
            ctl.gains(g);
            CHECK(g[0] == 9 && g[1] == -6 && g[2] == -26); // identical to the fresh run
            ctl.undo();
            ctl.gains(g);
            CHECK(g[0] == 0 && g[1] == 0 && g[2] == 0); // snapshot still the start
        }
    }

    return report("calib");
}
