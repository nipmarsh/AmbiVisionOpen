// Pure camera-calibration functions (see calib.h; JS reference: tools/calib-ref.js). Same algebra and
// constants (ridge 1e-9, mu 0.05, 4 active-set passes) so that results match numerically.
#include "calib.h"
#include <algorithm>
#include <cmath>
#include <limits>

namespace cal {

double srgbToLinear(double v8)
{
    const double c = std::max(0.0, std::min(255.0, v8)) / 255.0;
    return c <= 0.04045 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4);
}

// Linear RGB -> CIELAB (D65), returns C* (chroma).
static double linearToLabC(const double lin[3])
{
    const double X = 0.4124 * lin[0] + 0.3576 * lin[1] + 0.1805 * lin[2];
    const double Y = 0.2126 * lin[0] + 0.7152 * lin[1] + 0.0722 * lin[2];
    const double Z = 0.0193 * lin[0] + 0.1192 * lin[1] + 0.9505 * lin[2];
    auto f = [](double t) { return t > 216.0 / 24389.0 ? std::cbrt(t) : (t * 24389.0 / 27.0 + 16.0) / 116.0; };
    const double fx = f(X / 0.95047), fy = f(Y / 1.0), fz = f(Z / 1.08883);
    const double A = 500.0 * (fx - fy), B = 200.0 * (fy - fz);
    return std::hypot(A, B);
}

double chroma(const double lin[3])
{
    const double Y = 0.2126 * lin[0] + 0.7152 * lin[1] + 0.0722 * lin[2];
    if (Y <= 1e-6) return std::numeric_limits<double>::infinity();
    const double k = 0.5 / Y;
    const double scaled[3] = {lin[0] * k, lin[1] * k, lin[2] * k};
    return linearToLabC(scaled);
}

bool solve(std::vector<std::vector<double>> A, std::vector<double> b, std::vector<double> &x)
{
    const int n = int(A.size());
    std::vector<std::vector<double>> M(size_t(n), std::vector<double>(size_t(n) + 1));
    for (int i = 0; i < n; ++i) {
        for (int j = 0; j < n; ++j) M[size_t(i)][size_t(j)] = A[size_t(i)][size_t(j)];
        M[size_t(i)][size_t(n)] = b[size_t(i)];
    }
    for (int c = 0; c < n; ++c) {
        int p = c;
        for (int r = c + 1; r < n; ++r)
            if (std::fabs(M[size_t(r)][size_t(c)]) > std::fabs(M[size_t(p)][size_t(c)])) p = r;
        if (std::fabs(M[size_t(p)][size_t(c)]) < 1e-12) return false;
        std::swap(M[size_t(c)], M[size_t(p)]);
        for (int r = 0; r < n; ++r) {
            if (r == c) continue;
            const double factor = M[size_t(r)][size_t(c)] / M[size_t(c)][size_t(c)];
            for (int k = c; k <= n; ++k) M[size_t(r)][size_t(k)] -= factor * M[size_t(c)][size_t(k)];
        }
    }
    x.assign(size_t(n), 0.0);
    for (int i = 0; i < n; ++i) x[size_t(i)] = M[size_t(i)][size_t(n)] / M[size_t(i)][size_t(i)];
    return true;
}

bool leastSquares(const std::vector<std::vector<double>> &X, const std::vector<double> &y, double ridge, std::vector<double> &coef)
{
    if (X.empty()) return false;
    const int k = int(X[0].size());
    std::vector<std::vector<double>> XtX(size_t(k), std::vector<double>(size_t(k), 0.0));
    std::vector<double> Xty(size_t(k), 0.0);
    for (size_t i = 0; i < X.size(); ++i)
        for (int a = 0; a < k; ++a) {
            Xty[size_t(a)] += X[i][size_t(a)] * y[i];
            for (int b = 0; b < k; ++b) XtX[size_t(a)][size_t(b)] += X[i][size_t(a)] * X[i][size_t(b)];
        }
    for (int a = 0; a < k; ++a) XtX[size_t(a)][size_t(a)] += ridge;
    return solve(XtX, Xty, coef);
}

bool fitLocalLinear(const std::vector<std::array<double, 3>> &xs, const std::vector<std::array<double, 3>> &ys, double dist, LocalModel &out)
{
    const size_t m = xs.size();
    if (m < 4 || ys.size() != m) return false;
    const std::array<double, 3> &last = xs[m - 1];
    std::vector<std::array<double, 4>> rows(m);
    std::vector<double> W(m);
    for (size_t i = 0; i < m; ++i) {
        const double d = std::hypot(std::hypot(xs[i][0] - last[0], xs[i][1] - last[1]), xs[i][2] - last[2]);
        rows[i] = {1.0, xs[i][0], xs[i][1], xs[i][2]};
        const double q = d / dist;
        W[i] = 1.0 / (1.0 + q * q);
    }
    for (int c = 0; c < 3; ++c) {
        std::vector<std::vector<double>> Xw(m, std::vector<double>(4));
        std::vector<double> yw(m);
        for (size_t i = 0; i < m; ++i) {
            const double sw = std::sqrt(W[i]);
            for (int j = 0; j < 4; ++j) Xw[i][size_t(j)] = rows[i][size_t(j)] * sw;
            yw[i] = ys[i][size_t(c)] * sw;
        }
        std::vector<double> coef;
        if (!leastSquares(Xw, yw, 1e-9, coef)) return false;
        out.a[c] = coef[0];
        out.J[c][0] = coef[1];
        out.J[c][1] = coef[2];
        out.J[c][2] = coef[3];
    }
    return true;
}

bool solveBounded(const LocalModel &m, double T, const double xCur[3], double lambda, double lo, double hi, double out[3])
{
    const double mu = 0.05;
    double fixedVal[3] = {0, 0, 0};
    bool isFixed[3] = {false, false, false};
    for (int pass = 0; pass < 4; ++pass) {
        int freeIdx[3];
        int nf = 0;
        for (int i = 0; i < 3; ++i)
            if (!isFixed[i]) freeIdx[nf++] = i;
        const int n = nf + 1; // free parameters + level t
        std::vector<std::vector<double>> A(size_t(n), std::vector<double>(size_t(n), 0.0));
        std::vector<double> b(size_t(n), 0.0);
        for (int c = 0; c < 3; ++c) {
            std::vector<double> row(size_t(n), 0.0);
            for (int k = 0; k < nf; ++k) row[size_t(k)] = m.J[c][freeIdx[k]];
            row[size_t(n - 1)] = -1.0;
            double rhs = -m.a[c];
            for (int i = 0; i < 3; ++i)
                if (isFixed[i]) rhs -= m.J[c][i] * fixedVal[i];
            for (int i = 0; i < n; ++i) {
                b[size_t(i)] += row[size_t(i)] * rhs;
                for (int j = 0; j < n; ++j) A[size_t(i)][size_t(j)] += row[size_t(i)] * row[size_t(j)];
            }
        }
        for (int k = 0; k < nf; ++k) {
            A[size_t(k)][size_t(k)] += lambda;
            b[size_t(k)] += lambda * xCur[freeIdx[k]];
        }
        A[size_t(n - 1)][size_t(n - 1)] += mu;
        b[size_t(n - 1)] += mu * T;
        std::vector<double> x;
        if (!solve(A, b, x)) return false;
        double cur[3];
        for (int i = 0; i < 3; ++i) {
            if (isFixed[i]) {
                cur[i] = fixedVal[i];
            } else {
                int pos = -1;
                for (int k = 0; k < nf; ++k)
                    if (freeIdx[k] == i) pos = k;
                cur[i] = x[size_t(pos)];
            }
        }
        int worst = -1;
        double worstMag = -1;
        for (int k = 0; k < nf; ++k) {
            const int i = freeIdx[k];
            if (cur[i] > hi || cur[i] < lo) {
                const double mag = std::max(cur[i] - hi, lo - cur[i]);
                if (mag > worstMag) {
                    worstMag = mag;
                    worst = i;
                }
            }
        }
        if (worst < 0) {
            out[0] = cur[0];
            out[1] = cur[1];
            out[2] = cur[2];
            return true;
        }
        isFixed[worst] = true;
        fixedVal[worst] = cur[worst] > hi ? hi : lo;
    }
    return false;
}

// --- CameraCalib: calibrateCamera policy as a state machine ------------------------------------

CameraCalib::CameraCalib(const int startGains[3], int gainLimit, double tol, int probe, int maxIter)
    : gainLimit_(gainLimit), probe_(probe), maxIter_(maxIter), tol_(tol)
{
    for (int i = 0; i < 3; ++i) g0_[i] = cl(startGains[i]);
}

int CameraCalib::cl(double v) const
{
    // = JS Math.round (half towards +inf), clamped to ±gainLimit_.
    const double r = std::floor(v + 0.5);
    return int(std::max(double(-gainLimit_), std::min(double(gainLimit_), r)));
}

void CameraCalib::record(const int g[3], const Meas &m)
{
    Smp s;
    for (int i = 0; i < 3; ++i) s.g[i] = g[i];
    s.lin[0] = srgbToLinear(m.r);
    s.lin[1] = srgbToLinear(m.g);
    s.lin[2] = srgbToLinear(m.b);
    s.r = m.r;
    s.gm = m.g;
    s.b = m.b;
    s.sat = m.saturated;
    const double mx = std::max(m.r, std::max(m.g, m.b));
    s.unreliable = (m.saturated > 0.3) || (mx >= 249);
    s.C = s.unreliable ? std::numeric_limits<double>::infinity() : chroma(s.lin);
    samples_.push_back(s);
}

CameraCalib::Smp CameraCalib::best() const
{
    Smp b = samples_[0];
    for (size_t i = 1; i < samples_.size(); ++i)
        if (samples_[i].C < b.C) b = samples_[i];
    return b;
}

bool CameraCalib::sampled(const int g[3]) const
{
    for (const Smp &s : samples_)
        if (s.g[0] == g[0] && s.g[1] == g[1] && s.g[2] == g[2]) return true;
    return false;
}

bool CameraCalib::fitModel(LocalModel &out) const
{
    std::vector<std::array<double, 3>> xs, ys;
    for (const Smp &s : samples_)
        if (!s.unreliable) {
            xs.push_back({double(s.g[0]), double(s.g[1]), double(s.g[2])});
            ys.push_back({s.lin[0], s.lin[1], s.lin[2]});
        }
    return fitLocalLinear(xs, ys, 60, out);
}

bool CameraCalib::solveStep(const LocalModel &model, const int gCur[3], int out[3]) const
{
    const double xc[3] = {double(gCur[0]), double(gCur[1]), double(gCur[2])};
    double sol[3];
    if (!solveBounded(model, T_, xc, lambda_, double(-gainLimit_), double(gainLimit_), sol)) return false;
    for (int i = 0; i < 3; ++i) out[i] = cl(sol[i]);
    return true;
}

Step CameraCalib::applyStep(const int g[3])
{
    Step st{};
    st.kind = Step::Apply;
    for (int i = 0; i < 3; ++i) {
        st.gains[i] = g[i];
        pending_[i] = g[i];
    }
    return st;
}

Step CameraCalib::begin()
{
    phase_ = START;
    return applyStep(g0_);
}

Step CameraCalib::feed(const Meas &m)
{
    record(pending_, m);
    switch (phase_) {
    case START: {
        if (samples_.back().unreliable) {
            phase_ = EXPO;
            expoK_ = 1;
            return tryExpo();
        }
        return afterExposure();
    }
    case EXPO: {
        if (samples_.back().unreliable && expoK_ < 3) {
            ++expoK_;
            return tryExpo();
        }
        return afterExposure();
    }
    case PROBE: {
        if (probeI_ < 2) return emitProbe(probeI_ + 1);
        return afterProbes();
    }
    case ITER:
    default: {
        Smp &last = samples_.back();
        if (last.C < tol_) return finishIter();
        if (last.unreliable) {
            lambda_ = std::max(lambda_ * 10, 1e-4);
            ++stall_;
            ++it_;
            return stall_ > 2 ? finishIter() : iterStep();
        }
        if (last.C >= bestCBeforeTrial_) {
            ++stall_;
            lambda_ = std::max(lambda_ * 10, 1e-4);
            ++it_;
            return stall_ > 2 ? finishIter() : iterStep();
        }
        stall_ = 0;
        ++it_;
        return iterStep();
    }
    }
}

Step CameraCalib::tryExpo()
{
    int g[3];
    bool same = true;
    for (int i = 0; i < 3; ++i) {
        g[i] = cl(double(g0_[i]) - 30.0 * expoK_);
        if (g[i] != samples_.back().g[i]) same = false;
    }
    if (same) return afterExposure(); // already at the low limit: exposure cannot go down any more
    return applyStep(g);
}

Step CameraCalib::afterExposure()
{
    Smp &s0 = samples_.back();
    if (s0.unreliable) return makeDone(1); // saturated at the floor
    for (int i = 0; i < 3; ++i) gb_[i] = s0.g[i];
    s0Idx_ = int(samples_.size()) - 1;
    if (s0.C < tol_) return makeDone(0); // already neutral
    T_ = 0.2126 * s0.lin[0] + 0.7152 * s0.lin[1] + 0.0722 * s0.lin[2];
    phase_ = PROBE;
    return emitProbe(0);
}

Step CameraCalib::emitProbe(int i)
{
    const Smp &s0 = samples_[size_t(s0Idx_)];
    int g[3];
    for (int j = 0; j < 3; ++j) g[j] = gb_[j];
    const double mi = i == 0 ? s0.r : i == 1 ? s0.gm : s0.b;
    const bool bright = mi > 180;
    const int dir = (bright || gb_[i] + probe_ > 100) ? -1 : 1;
    g[i] = cl(double(gb_[i]) + dir * double(probe_));
    probeI_ = i;
    return applyStep(g);
}

Step CameraCalib::afterProbes()
{
    const Smp &s0 = samples_[size_t(s0Idx_)];
    double maxSens = 0;
    for (int i = 0; i < 3; ++i) {
        const Smp &p = samples_[size_t(s0Idx_ + 1 + i)];
        const double sens = p.unreliable ? 1.0 : std::fabs(p.lin[i] - s0.lin[i]) / std::max(1e-4, s0.lin[i]);
        maxSens = std::max(maxSens, sens);
    }
    if (maxSens < 0.02) return makeDone(2); // the gains have no effect on the picture
    lambda_ = 1e-6;
    stall_ = 0;
    it_ = 0;
    phase_ = ITER;
    return iterStep();
}

Step CameraCalib::iterStep()
{
    for (;;) {
        if (it_ >= maxIter_) return finishIter();
        LocalModel model;
        if (!fitModel(model)) return finishIter();
        const Smp b = best();
        int g[3];
        if (!solveStep(model, b.g, g)) return finishIter();
        if (sampled(g)) {
            ++stall_;
            lambda_ *= 10;
            ++it_;
            if (stall_ > 2) return finishIter();
            continue;
        }
        bestCBeforeTrial_ = b.C;
        return applyStep(g);
    }
}

Step CameraCalib::finishIter()
{
    const Smp b = best();
    bool atLimit = false;
    for (int i = 0; i < 3; ++i)
        if (std::abs(b.g[i]) >= gainLimit_) atLimit = true;
    const bool ok = b.C < tol_ * 1.5;
    return makeDone(ok ? 0 : (atLimit ? 3 : 4));
}

Step CameraCalib::makeDone(int code)
{
    Step st{};
    st.kind = Step::Done;
    st.code = code;
    st.ok = code == 0;
    const Smp b = best();
    const Smp *first = &samples_[0];
    for (const Smp &s : samples_)
        if (!s.unreliable) {
            first = &s;
            break;
        }
    const bool restore = code == 1 || code == 2; // saturated / no effect: restore the original gains
    for (int i = 0; i < 3; ++i) st.result[i] = restore ? g0_[i] : b.g[i];
    st.cBefore = first->C;
    st.cAfter = restore ? first->C : b.C;
    return st;
}

// --- CalibController: camera calibration state on the engine side ------------------------------

void CalibController::setGains(const int g[3])
{
    for (int i = 0; i < 3; ++i) gains_[i] = g[i];
}

void CalibController::gains(int out[3]) const
{
    for (int i = 0; i < 3; ++i) out[i] = gains_[i];
}

Step CalibController::start(int gainLimit, double tol, int probe, int maxIter)
{
    // Restart: start again from the snapshot (no mixing of samples); otherwise the snapshot
    // becomes the current gains, so that it can be undone later.
    if (active_)
        for (int i = 0; i < 3; ++i) gains_[i] = snap_[i];
    else
        for (int i = 0; i < 3; ++i) snap_[i] = gains_[i];
    active_ = true;
    done_ = false;
    code_ = 0;
    pct_ = 0;
    applies_ = 0;
    calib_.emplace(gains_, gainLimit, tol, probe, maxIter);
    Step st = calib_->begin();
    for (int i = 0; i < 3; ++i) gains_[i] = st.gains[i];
    ++applies_;
    pct_ = 5;
    return st;
}

Step CalibController::step(const Meas &m)
{
    if (!active_ || !calib_) {
        Step d{};
        d.kind = Step::Done;
        d.code = code_;
        for (int i = 0; i < 3; ++i) d.result[i] = gains_[i];
        return d;
    }
    Step st = calib_->feed(m);
    if (st.kind == Step::Apply) {
        for (int i = 0; i < 3; ++i) gains_[i] = st.gains[i];
        ++applies_;
        pct_ = std::min(90, 5 + applies_ * 8);
    } else {
        for (int i = 0; i < 3; ++i) gains_[i] = st.result[i];
        active_ = false;
        done_ = true;
        code_ = st.code;
        pct_ = 100;
    }
    return st;
}

void CalibController::undo()
{
    for (int i = 0; i < 3; ++i) gains_[i] = snap_[i];
    active_ = false;
    done_ = false;
    pct_ = 0;
    code_ = 0;
    applies_ = 0;
    calib_.reset();
}

} // namespace cal
