// Camera calibration — maths ported from tools/calib-ref.js (reference), PURE module (no OpenCV),
// tested on the host against reference values.
// Colorimetry (sRGB -> linear, chroma C* at normalised luminance), minimal algebra (Gauss,
// ridge least squares), locally weighted regression and active-set bounded least squares.
#pragma once
#include <array>
#include <optional>
#include <vector>

namespace cal {

// 8-bit sRGB (0..255) -> linear 0..1
double srgbToLinear(double v8);

// Chroma C* (CIELAB) of a linear colour, luminance brought to Y = 0.5 (the TINT is judged).
// Y <= 1e-6 -> +inf (colour too dark to judge the tint).
double chroma(const double lin[3]);

// Solves A·x = b (Gauss-Jordan, partial pivoting). A: n×n. false if singular (|pivot| < 1e-12).
bool solve(std::vector<std::vector<double>> A, std::vector<double> b, std::vector<double> &x);

// Multivariate linear regression (least squares + ridge). X: input rows, y: outputs.
bool leastSquares(const std::vector<std::vector<double>> &X, const std::vector<double> &y, double ridge, std::vector<double> &coef);

// Local 3->3 linear model: y ≈ a + J·x (a: intercept, J: full Jacobian = cross-channel coupling).
struct LocalModel {
    double a[3];
    double J[3][3];
};

// Locally weighted regression (weight = 1/(1+(d/dist)²), d = distance to the last sample).
// xs/ys: same lengths, ≥ 4 samples. false if too few samples or a singular system.
bool fitLocalLinear(const std::vector<std::array<double, 3>> &xs, const std::vector<std::array<double, 3>> &ys, double dist, LocalModel &out);

// Optimal parameters (bounded least squares, free target level t pulled towards T):
//   min Σ_c (a_c + J_c·x − t)² + λ‖x − xCur‖² + μ(t − T)²,  lo ≤ x ≤ hi,  μ = 0.05.
// Active-set bounds (4 passes): a parameter outside [lo,hi] is fixed at its bound and the others
// recomputed. false if unsolved.
bool solveBounded(const LocalModel &m, double T, const double xCur[3], double lambda, double lo, double hi, double out[3]);

// --- State machine of the camera gain calibration (calibrateCamera policy, pure) -------------------
// The engine provides the IO: it applies the requested gains (Step::Apply), takes a photo of the white
// screen and returns the mean colour + saturated fraction (feed). The SM chains: initial measurement ->
// auto exposure (if saturated) -> 3 probes -> sensitivity test -> model/solveBounded loop ->
// end on the best setting.

struct Meas {
    double r, g, b;    // mean sRGB colour 0..255 of the white screen
    double saturated;  // fraction of saturated pixels (0..1)
};

struct Step {
    enum Kind { Apply, Done } kind;
    int gains[3];   // Apply: gains (JS gain -100..100) to apply before the next measurement
    bool ok;        // Done: neutrality reached (C* < 1.5·tol)
    int result[3];  // Done: final gains to apply and save
    int code;       // Done: 0 ok, 1 saturated, 2 no effect, 3 partial neutrality (±limit), 4 no convergence
    double cBefore, cAfter; // Done: chroma before / after
};

class CameraCalib {
public:
    CameraCalib(const int startGains[3], int gainLimit = 60, double tol = 2, int probe = 20, int maxIter = 30);
    Step begin();                 // first measurement: Apply(clamped initial gains)
    Step feed(const Meas &m);     // digests the measurement of the last Apply, returns Apply or Done

private:
    struct Smp {
        int g[3];
        double lin[3];
        double C;
        double r, gm, b, sat;
        bool unreliable;
    };
    enum Phase { START, EXPO, PROBE, ITER };

    int cl(double v) const;
    void record(const int g[3], const Meas &m);
    Smp best() const;
    bool sampled(const int g[3]) const;
    bool fitModel(LocalModel &out) const;
    bool solveStep(const LocalModel &m, const int gCur[3], int out[3]) const;
    Step applyStep(const int g[3]);
    Step afterExposure();
    Step tryExpo();
    Step emitProbe(int i);
    Step afterProbes();
    Step iterStep();
    Step finishIter();
    Step makeDone(int code);

    int gainLimit_, probe_, maxIter_;
    double tol_;
    int g0_[3], gb_[3], pending_[3];
    std::vector<Smp> samples_;
    Phase phase_ = START;
    int expoK_ = 1, probeI_ = 0, s0Idx_ = 0, stall_ = 0, it_ = 0;
    double T_ = 0, lambda_ = 1e-6, bestCBeforeTrial_ = 0;
};

// Runs a camera calibration in one go (synchronous use / tests): applies each requested gain
// through `apply`, measures through `measure`, until Done, which it returns. measure() -> Meas, apply(const int[3]).
template <class MeasFn, class ApplyFn>
inline Step runCameraCalib(CameraCalib &calib, MeasFn measure, ApplyFn apply)
{
    Step st = calib.begin();
    while (st.kind == Step::Apply) {
        apply(st.gains);
        st = calib.feed(measure());
    }
    return st;
}

// Engine-side camera calibration controller (pure, testable). Holds the current gains
// (JS gain −100..100), a snapshot taken at start for undo, and the active calibration.
// Driven frame by frame: start() -> 1st Apply; each measurement -> step() -> Apply or Done;
// undo()/cancel() restore the snapshot. A start() during a running calibration starts again from the
// snapshot with a fresh CameraCalib (no mixing of samples).
class CalibController {
public:
    void setGains(const int jsGains[3]); // current gains (to keep up to date outside calibration)
    void gains(int out[3]) const;        // current gains (JS gain)

    bool active() const { return active_; }
    bool done() const { return done_; }
    int pct() const { return pct_; }
    int code() const { return code_; }

    Step start(int gainLimit = 60, double tol = 2, int probe = 20, int maxIter = 30);
    Step step(const Meas &m);
    void undo();
    void cancel() { undo(); }

private:
    int gains_[3] = {0, 0, 0};
    int snap_[3] = {0, 0, 0};
    bool active_ = false, done_ = false;
    int pct_ = 0, code_ = 0, applies_ = 0;
    std::optional<CameraCalib> calib_;
};

} // namespace cal
