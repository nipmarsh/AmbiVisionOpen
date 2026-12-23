#include "engine.h"
#include "camera.h"
#include "ledmapper.h"
#include "remote_proto.h"
#include "log.h"
#include "calib_auto.h"
#include "lens_fit.h"
#include "magiclink_proto.h"
#include <chrono>
#include <algorithm>
#include <cstdio>
#include <unistd.h>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>

// Monotonic clock (µs): immune to system time changes (date set by the remote, NTP), which used to freeze the
// frame pacing and the standby timers.
static int64_t monoUs()
{
    timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return int64_t(ts.tv_sec) * 1000000 + ts.tv_nsec / 1000;
}
static constexpr int64_t MS = 1000, SEC = 1000000;

Engine::~Engine()
{
    // A single join point for the photo/search jobs: the Engine thread itself (launch and end of run). Here
    // only that thread is awaited; if it does not stop (camera driver stuck), the process ends
    // (core::Thread::stuck) rather than freeing what it and its jobs still use.
    stop();
    stopWait(3000, "capture");
}

// Debug recording of the capture output (detailed log on, and /tmp/ambi-raw-dump-on created): per picture the
// raw LED colours from the mapper (before the colour matrix), the gain of the picture, the dark-scene compensation
// and the screen statistics, to replay the whole colour chain offline (tools/raw-replay.cpp). Written to
// /home/lufa/ambi-raw.dump (the disk: /tmp is RAM), 54000 pictures at most (30 min, ~70 MB); removing the trigger
// file closes it, creating it again starts a new recording.
namespace {
struct RawDump {
    FILE *f = nullptr;
    unsigned frames = 0;
    int64_t lastCheck = 0;
    bool on = false;
    void frame(int64_t nowUs, int gain, float gainComp, const FrameStats &st, const std::vector<uint8_t> &raw,
               const DeviceConfig &c)
    {
        if (nowUs - lastCheck > 500000) { // the trigger file is checked twice a second
            lastCheck = nowUs;
            const bool want = ambilog::debug() && ::access("/tmp/ambi-raw-dump-on", F_OK) == 0;
            if (want && !on) { frames = 0; f = std::fopen("/home/lufa/ambi-raw.dump", "wb"); on = f != nullptr; }
            if (!want && on) { std::fclose(f); f = nullptr; on = false; }
            if (on) std::fflush(f);
        }
        if (!on || frames >= 54000) return;
        if (!frames) {
            const int32_t hdr[6] = {0x57415231, c.cLeftLED, c.cTopLED, c.cRightLED, c.cBottomLED, c.cOffsetLED};
            std::fwrite(hdr, sizeof hdr, 1, f);
        }
        const int64_t t = nowUs;
        const int32_t g = gain, n = int32_t(raw.size());
        const float s[7] = {gainComp, st.screenMean, st.ambientMean, st.peak, st.average[0], st.average[1], st.average[2]};
        std::fwrite(&t, sizeof t, 1, f);
        std::fwrite(&g, sizeof g, 1, f);
        std::fwrite(s, sizeof s, 1, f);
        std::fwrite(&n, sizeof n, 1, f);
        std::fwrite(raw.data(), 1, raw.size(), f);
        ++frames;
    }
};
} // namespace

// Only called by the Engine thread
void Engine::launch(std::thread &job, std::function<void()> f)
{
    if (job.joinable()) job.join(); // normally already finished ("busy" flag lowered)
    job = std::thread(std::move(f));
}

void Engine::post(std::function<void()> f)
{
    if (loop_) loop_->post(std::move(f));
}

Engine::MotionStats Engine::motionStats() const
{
    MotionStats m;
    m.m100 = liveM100_.load();
    m.valid = m.m100 >= 0;
    m.floor100 = liveFloor100_.load();
    m.thr100 = liveThr100_.load();
    m.gain = liveGain_.load();
    m.active = contentActive_.load();
    return m;
}

Engine::CaptureStats Engine::captureStats() const
{
    std::lock_guard<std::mutex> l(mutex_);
    return captureStats_;
}

void Engine::setConfig(const DeviceConfig &c)
{
    std::lock_guard<std::mutex> l(mutex_);
    cfg_ = c;
    ++version_;
}

void Engine::startCalibration(const std::string &name)
{
    calibReq_ = name == "undo" ? 3 : name == "cancel" ? 2 : 1;
}

void Engine::holdCalibration(bool on)
{
    holdUntilUs_ = on ? monoUs() + 180 * SEC : 0;
}

Engine::CalibStatus Engine::calibStatus() const
{
    std::lock_guard<std::mutex> l(mutex_);
    if (lastIsJob_) {
        CalibStatus cs;
        cs.active = jobActive_;
        cs.done = true;
        cs.step = jobStep_;
        cs.pct = jobPct_;
        cs.code = jobCode_;
        return cs;
    }
    CalibStatus cs = calibStatus_;
    if (jobActive_) cs.active = true; // per-side tint still running after the camera calibration
    return cs;
}

// --- Calibrations run by the device -----------------------------------------------------------------

void Engine::startJob(const std::string &name)
{
    if (name == "exposure") jobKind_ = 1;
    else if (name == "screen") jobKind_ = 3;
    else if (name == "lens") jobKind_ = 4;
    else if (name == "colours") jobKind_ = 6;
}

Engine::JobText Engine::jobText() const
{
    std::lock_guard<std::mutex> l(mutex_);
    JobText t;
    t.waiting = jobWaiting_;
    t.ask = jobAsk_;
    t.log = jobLog_;
    return t;
}

void Engine::jobLog(const std::string &line)
{
    logi("calibration : %s", line.c_str());
    std::lock_guard<std::mutex> l(mutex_);
    jobLog_.push_back(line);
    if (jobLog_.size() > 30) jobLog_.erase(jobLog_.begin());
}

bool Engine::jobWaitUser(const std::string &ask)
{
    {
        std::lock_guard<std::mutex> l(mutex_);
        jobWaiting_ = true;
        jobAsk_ = ask;
    }
    std::unique_lock<std::mutex> l(jobM_);
    jobContinue_ = false;
    jobCv_.wait(l, [&] { return jobContinue_.load() || jobCancel_.load(); });
    jobContinue_ = false;
    {
        std::lock_guard<std::mutex> g(mutex_);
        jobWaiting_ = false;
        jobAsk_.clear();
    }
    return !jobCancel_;
}

void Engine::setColours(calauto::ColourTable t, int saturation)
{
    satCfg_ = saturation > 0 ? std::min(255, saturation) : kDefaultSaturation;
    auto p = t.m.empty() ? nullptr : std::make_shared<const calauto::ColourTable>(std::move(t));
    std::lock_guard<std::mutex> l(mutex_);
    colours_ = std::move(p);
}

void Engine::setShading(std::vector<float> s)
{
    auto p = std::make_shared<const std::vector<float>>(std::move(s));
    std::lock_guard<std::mutex> l(mutex_);
    shading_ = std::move(p);
}

bool Engine::jobFrame(cv::Mat &rgb, int skip, std::vector<uint8_t> *leds)
{
    std::unique_lock<std::mutex> l(jobM_);
    if (jobCancel_) return false;
    tapTarget_ = tapSeq_ + 1 + uint64_t(std::max(0, skip));
    tapWant_ = true;
    const uint64_t target = tapTarget_;
    const bool ok = jobCv_.wait_for(l, std::chrono::milliseconds(3000 + 50 * std::max(0, skip)),
                                    [&] { return jobCancel_.load() || tapSeq_ >= target; });
    tapWant_ = false;
    if (!ok || jobCancel_ || tapImg_.empty()) return false;
    cv::cvtColor(tapImg_, rgb, cv::COLOR_YUV2RGB_I420);
    if (leds) *leds = tapLeds_;
    return true;
}

void Engine::jobFinish(int code)
{
    ovGain_ = -1;
    ovExpo_ = -1;
    ovSat_ = -1;
    ovDark_ = false;
    jobCode_ = code;
    jobPct_ = 100;
    {
        std::lock_guard<std::mutex> l(mutex_);
        jobWaiting_ = false;
        jobAsk_.clear();
    }
    jobNeedsHd_ = false;
    jobActive_ = false;
}

namespace {
// Frame duration measured on the device: 1280×720 at 30.4 fps, 640×480 at 60.1 fps
double frameUsOf(bool hd) { return hd ? 1e6 / 30.4 : 1e6 / 60.1; }
// Exposure (‰ of the frame): the largest whole number of DLP wheel periods within the frame
// (1 % tolerance: at 60 fps, 4 periods of 4167 µs exceed the frame by 0.2 %)
// Whole wheel periods in that exposure (0: no period known)
int periodsFor(int periodUs, bool hd)
{
    if (periodUs <= 0) return 0;
    return std::max(0, int(std::floor(frameUsOf(hd) / periodUs + 0.01)));
}
int permilleFor(int periodUs, bool hd)
{
    const double f = frameUsOf(hd);
    if (periodUs <= 0) return 1000;
    const int n = int(std::floor(f / periodUs + 0.01));
    if (n < 1) return 1000;
    return std::max(50, std::min(1000, int(std::lround(1000.0 * n * periodUs / f))));
}
// Measurement points: grid on the straightened picture (u, v ∈ [a, b]) projected to camera pixels
std::vector<calauto::Pt> gridPts(const LedMapper &m, double u0, double v0, double u1, double v1, int nu, int nv)
{
    std::vector<calauto::Pt> pts;
    for (int i = 0; i < nu; ++i)
        for (int j = 0; j < nv; ++j) {
            double x, y;
            const double u = (u0 + (u1 - u0) * (i + 0.5) / nu) * LedMapper::W, v = (v0 + (v1 - v0) * (j + 0.5) / nv) * LedMapper::H;
            if (m.projectPoint(u, v, x, y)) pts.push_back({int(std::lround(x)), int(std::lround(y))});
        }
    return pts;
}
// Capture zones (left, top, right, bottom) as fractions of the straightened picture, like LedMapper
void bandRects(const LedMapper &m, double r[4][4])
{
    float so, sw, to, tw;
    m.captureBands(so, sw, to, tw);
    const double R[4][4] = {{so, to, so + sw, 1 - to}, {so, to, 1 - so, to + tw}, {1 - so - sw, to, 1 - so, 1 - to}, {so, 1 - to - tw, 1 - so, 1 - to}};
    std::memcpy(r, R, sizeof R);
}
calauto::Rgb rgbOf(const cv::Mat &m) { return calauto::Rgb{m.cols, m.rows, m.data}; }
} // namespace

void Engine::runExposureJob(const DeviceConfig &cfg)
{
    auto fail = [&](const std::string &why) { jobLog(why); jobFinish(jobCancel_ ? 5 : 4); };
    cv::Mat img;
    ovDark_ = true;
    jobLog("LEDs off during the measurement (white pattern).");
    if (!jobFrame(img, 75)) return fail(jobCancel_ ? "Cancelled." : "No more pictures from the camera.");
    LedMapper jm;
    jm.configure(cfg, img.cols, img.rows);
    if (jm.fullFrameFallback()) { jobLog("Screen corners not set: locate the screen first."); return jobFinish(6); }
    const std::vector<calauto::Pt> scr = gridPts(jm, 0.025, 0.025, 0.975, 0.975, 32, 18);
    // colour band rectangle: middle of the screen (columns), 15..85 % of its height
    int xmin = img.cols, xmax = 0, ymin = img.rows, ymax = 0;
    for (const calauto::Pt &p : scr) { xmin = std::min(xmin, p.x); xmax = std::max(xmax, p.x); ymin = std::min(ymin, p.y); ymax = std::max(ymax, p.y); }
    const int cx = (xmin + xmax) / 2, half = int(0.12 * (xmax - xmin));
    const int sy0 = ymin + int(0.15 * (ymax - ymin)), sy1 = ymax - int(0.15 * (ymax - ymin));
    int measures = 0;
    auto progress = [&]() { jobPct_ = std::min(75, ++measures * 75 / 30); };

    // 1. Exposure locked to the projector (gain held low during the sweep)
    {
        std::lock_guard<std::mutex> l(mutex_);
        jobStep_ = "exposure";
    }
    ovGain_ = 16;
    const auto ex = calauto::findExposure(
        [&](int p) { ovExpo_ = p; },
        [&]() -> std::optional<double> {
            progress();
            double a = 0;
            for (int k = 0; k < 2; ++k) {
                if (!jobFrame(img, k ? 0 : 4)) return std::nullopt;
                a += calauto::stripeAmplitude(rgbOf(img), cx - half, cx + half, sy0, sy1);
            }
            return a / 2;
        },
        [](const std::string &) {});
    if (!ex) return fail(jobCancel_ ? "Cancelled." : "No more pictures from the camera.");
    ovExpo_ = ex->permille;
    jobLog("Exposure: " + calauto::fr(ex->permille / 10.0, 1) + " % of the frame (projector colour bands " +
           calauto::fr(ex->amplitude, 2) + " %, " + calauto::fr(ex->worst, 2) + " % at the worst setting).");

    // wheel period deduced from the best exposure: whole number of ~240 Hz periods
    const bool hd = img.cols >= 1280;
    const double tBest = ex->permille / 1000.0 * frameUsOf(hd);
    const int nCyc = std::max(1, int(std::lround(tBest / 4167.0)));
    const int period = int(std::lround(tBest / nCyc));
    jobLog("Projector colour wheel: " + std::to_string(period) + " µs (" + calauto::fr(1e6 / period, 0) + " Hz).");

    // 2. Reference: gain where the loop settles on the white pattern (peak around 180), with the right exposure
    ovExpo_ = permilleFor(period, hd);
    ovGain_ = -1;
    jobPct_ = 80;
    if (!jobFrame(img, 60)) return fail(jobCancel_ ? "Cancelled." : "No more pictures from the camera."); // ~2 s: the loop settles
    double gsum = 0;
    for (int k = 0; k < 15; ++k) {
        if (!jobFrame(img, 1)) return fail(jobCancel_ ? "Cancelled." : "No more pictures from the camera.");
        gsum += gainNow_;
    }
    const int ref = std::max(1, int(std::lround(gsum / 15)));
    jobLog("Reference gain (screen white at its normal level): " + std::to_string(ref) + ".");
    const int expo = ex->permille;
    post([this, expo, period, ref]() {
        if (configPatch_)
            configPatch_([=](DeviceConfig &c) {
                c.cameraExposure = expo;
                c.dlpPeriodUs = period;
                c.gainRef = ref;
                c.calibDone |= 1;
            });
    });
    jobLog("Exposure set — projector wheel " + std::to_string(period) + " µs, reference gain " + std::to_string(ref) + ".");
    jobFinish(0);
}

// Lens (fisheye): screen edges sampled (LEDs off) around the given corners (camera pixels), model that
// straightens them (lens_fit), applied and saved
bool Engine::measureLens(const DeviceConfig &cfg, const double cc[4][2])
{
    (void)cfg;
    ovDark_ = true;
    cv::Mat img;
    if (!jobFrame(img, 45)) return false; // ~1.5 s: LED fade
    std::vector<float> g(size_t(img.cols) * size_t(img.rows));
    for (int y = 0; y < img.rows; ++y) {
        const uint8_t *p = img.ptr<uint8_t>(y);
        for (int x = 0; x < img.cols; ++x, p += 3) g[size_t(y) * size_t(img.cols) + size_t(x)] = 0.299f * p[0] + 0.587f * p[1] + 0.114f * p[2];
    }
    const double s = img.cols / 640.0, y0 = (480 - img.rows / s) / 2; // camera pixel -> logical frame
    lensfit::P in[4], ord[4];
    for (int i = 0; i < 4; ++i) in[i] = {cc[i][0], cc[i][1]};
    auto edges = lensfit::edgesFromCorners(lensfit::Gray{img.cols, img.rows, g.data()}, in, ord);
    for (auto &e : edges) for (auto &p : e) p = {p.x / s, p.y / s + y0};
    for (auto &p : ord) p = {p.x / s, p.y / s + y0};
    const lensfit::Fit f = lensfit::estimate(edges, ord);
    jobLog("Edges sampled: " + std::to_string(edges[0].size()) + " · " + std::to_string(edges[1].size()) + " · " +
           std::to_string(edges[2].size()) + " · " + std::to_string(edges[3].size()) + " points.");
    if (!f.ok) {
        jobLog("Lens: no measurable distortion (edge deviation from a straight line " + calauto::fr(f.straight, 1) + " px).");
        return true;
    }
    const int k = int(std::lround(f.k * 1000)), cx = int(std::lround(f.cx * 10)), cy = int(std::lround(f.cy * 10));
    post([this, k, cx, cy]() {
        if (configPatch_)
            configPatch_([=](DeviceConfig &c) { c.lensDistortion = k; c.lensCenterX = cx; c.lensCenterY = cy; });
    });
    jobLog("Fisheye lens: distortion " + calauto::fr(f.k, 3) + ", optical centre " + calauto::fr(f.cx, 0) + " ; " + calauto::fr(f.cy, 0) +
           " (edge deviation from a straight line " + calauto::fr(f.straight, 1) + " px -> " + calauto::fr(f.cost, 2) + " px once corrected" +
           (f.dropped >= 0 ? ", one outlier edge discarded" : "") + "). Applied.");
    return true;
}

void Engine::runLensJob(const DeviceConfig &cfg)
{
    jobLog("LEDs off, sampling the screen edges...");
    // saved corners (logical frame) -> camera pixels (frame of the 1st picture)
    cv::Mat probe;
    if (!jobFrame(probe, 0)) { jobLog(jobCancel_ ? "Cancelled." : "No more pictures from the camera."); return jobFinish(jobCancel_ ? 5 : 4); }
    const double s = probe.cols / 640.0, y0 = (480 - probe.rows / s) / 2;
    const Point P[4] = {cfg.screenTrackA, cfg.screenTrackB, cfg.screenTrackC, cfg.screenTrackD};
    double cc[4][2];
    for (int i = 0; i < 4; ++i) { cc[i][0] = P[i].x * s; cc[i][1] = (P[i].y - y0) * s; }
    if (!measureLens(cfg, cc)) { jobLog(jobCancel_ ? "Cancelled." : "No more pictures from the camera."); return jobFinish(jobCancel_ ? 5 : 4); }
    jobFinish(0);
}

void Engine::runScreenJob(const DeviceConfig &cfg)
{
    jobLog("Screen search: LEDs off, white picture or video on screen...");
    jobSearchDone_ = false;
    searchRequested_ = true;
    {
        std::unique_lock<std::mutex> l(jobM_);
        jobCv_.wait_for(l, std::chrono::seconds(20), [&] { return jobSearchDone_.load() || jobCancel_.load(); });
    }
    if (jobCancel_) { jobLog("Cancelled."); return jobFinish(5); }
    ScreenResult r;
    {
        std::lock_guard<std::mutex> l(mutex_);
        r = jobSearch_;
    }
    if (!jobSearchDone_ || !r.ok) {
        jobLog("Screen not found" + (r.reason.empty() ? std::string(".") : " : " + r.reason));
        return jobFinish(4);
    }
    jobPct_ = 50;
    jobLog("Screen found (" + r.method + ", confidence " + std::to_string(int(std::lround(r.confidence * 100))) + " %): corners applied.");
    double cc[4][2];
    for (int i = 0; i < 4; ++i) { cc[i][0] = r.cam[i].x; cc[i][1] = r.cam[i].y; }
    if (!measureLens(cfg, cc)) { jobLog(jobCancel_ ? "Cancelled." : "No more pictures from the camera."); return jobFinish(jobCancel_ ? 5 : 4); }
    jobFinish(0);
}

void Engine::runZonesJob(const DeviceConfig &cfg)
{
    ovDark_ = true;
    cv::Mat img;
    jobLog("Tint of each side...");
    std::vector<uint8_t> leds;
    if (!jobFrame(img, 15, &leds)) { jobLog("Per-side tint not measured."); return jobFinish(jobCancel_ ? 5 : 4); }
    // Per LED: the colour the mapper gives each LED on the pattern, averaged over 3 pictures -> one gain per side
    // and the shading along it (corners)
    {
        const unsigned sides[4] = {unsigned(std::max(0, cfg.cLeftLED)), unsigned(std::max(0, cfg.cTopLED)),
                                   unsigned(std::max(0, cfg.cRightLED)), unsigned(std::max(0, cfg.cBottomLED))};
        const size_t n = size_t(sides[0]) + sides[1] + sides[2] + sides[3];
        std::vector<double> acc(leds.size(), 0.0);
        bool ok = n > 0 && leds.size() == n * 3;
        for (int k = 0; ok && k < 3; ++k) {
            if (k && !jobFrame(img, 0, &leds)) { jobLog("Per-side tint not measured."); return jobFinish(jobCancel_ ? 5 : 4); }
            ok = leds.size() == acc.size();
            for (size_t i = 0; ok && i < leds.size(); ++i) acc[i] += leds[i] / 3.0;
        }
        // through the colour matrix first, as the captured colours will be
        std::shared_ptr<const calauto::ColourTable> mx;
        {
            std::lock_guard<std::mutex> l(mutex_);
            mx = colours_;
        }
        float mg[9];
        if (mx) mx->at(ovGain_ >= 0 ? ovGain_.load() : gainNow_.load(), mg); // the gain these pictures had
        if (ok && mx)
            for (size_t i = 0; i + 2 < acc.size(); i += 3) {
                uint8_t p[3];
                for (int k = 0; k < 3; ++k) p[k] = uint8_t(std::lround(std::max(0.0, std::min(255.0, acc[i + size_t(k)]))));
                calauto::applyMatrix(mg, p, 1);
                for (int k = 0; k < 3; ++k) acc[i + size_t(k)] = p[k];
            }
        int g[4][3];
        std::vector<float> sh;
        if (ok && calauto::ledShading(acc, sides, g, sh)) {
            std::array<std::array<int, 3>, 4> ga;
            for (int s = 0; s < 4; ++s) for (int k = 0; k < 3; ++k) ga[size_t(s)][size_t(k)] = g[s][k];
            float lo = 1, hi = 1;
            for (float v : sh) { lo = std::min(lo, v); hi = std::max(hi, v); }
            setShading(sh);
            post([this, ga, sh]() {
                if (configPatch_)
                    configPatch_([=](DeviceConfig &c) {
                        for (int s = 0; s < 4; ++s) for (int k = 0; k < 3; ++k) c.zoneGain[s][k] = ga[size_t(s)][size_t(k)];
                    });
                if (shadingCb_) shadingCb_(sh);
            });
            auto f = [&](int s) {
                std::string o;
                for (int k = 0; k < 3; ++k) { const int d = g[s][k] - 100; o += (k ? "/" : "") + std::string(d > 0 ? "+" : "") + std::to_string(d); }
                return o;
            };
            jobLog("Tint corrected (R/G/B %): left " + f(0) + " · top " + f(1) + " · right " + f(2) + " · bottom " + f(3) +
                   "; along the sides and in the corners, per LED from " + calauto::fr((lo - 1) * 100, 0) + " to +" +
                   calauto::fr((hi - 1) * 100, 0) + " %.");
            return jobFinish(0);
        }
        jobLog("Tint per LED not measured (pattern too dark or saturated at the edges): one gain per side.");
    }
    LedMapper jm;
    jm.configure(cfg, img.cols, img.rows);
    double br[4][4];
    bandRects(jm, br);
    std::vector<calauto::Pt> bands[4];
    for (int s = 0; s < 4; ++s) bands[s] = gridPts(jm, br[s][0], br[s][1], br[s][2], br[s][3], 24, 12);
    calauto::Mean sides[4];
    for (int k = 0; k < 3; ++k) {
        if (k && !jobFrame(img, 0)) { jobLog("Per-side tint not measured."); return jobFinish(jobCancel_ ? 5 : 4); }
        for (int s = 0; s < 4; ++s) {
            const calauto::Mean m = calauto::linearMeanAt(rgbOf(img), bands[s]);
            sides[s].r += m.r / 3; sides[s].g += m.g / 3; sides[s].b += m.b / 3; sides[s].n += m.n;
        }
    }
    int g[4][3];
    if (!calauto::zoneGainsFromSides(sides, g)) {
        jobLog("Per-side tint: pattern too dark in the picture, not corrected.");
        return jobFinish(4);
    }
    std::array<std::array<int, 3>, 4> ga;
    for (int s = 0; s < 4; ++s) for (int k = 0; k < 3; ++k) ga[size_t(s)][size_t(k)] = g[s][k];
    setShading({});
    post([this, ga]() {
        if (configPatch_)
            configPatch_([=](DeviceConfig &c) {
                for (int s = 0; s < 4; ++s) for (int k = 0; k < 3; ++k) c.zoneGain[s][k] = ga[size_t(s)][size_t(k)];
            });
        if (shadingCb_) shadingCb_({});
    });
    auto f = [&](int s) {
        std::string o;
        for (int k = 0; k < 3; ++k) { const int d = g[s][k] - 100; o += (k ? "/" : "") + std::string(d > 0 ? "+" : "") + std::to_string(d); }
        return o;
    };
    jobLog("Per-side tint corrected (R/G/B %): left " + f(0) + " · top " + f(1) + " · right " + f(2) + " · bottom " + f(3) + ".");
    jobFinish(0);
}

// Colour matrices: the remote puts each pattern on the projector ("pattern:<n>" asks, mire.html numbers), the LEDs
// stay off. Black, red, green and blue are measured at several gains (the camera's cross-talk changes with it) and,
// for the primaries, several sensor saturations: calauto::pickSaturation, then calauto::colourTable with the white.
// Then the tint (one gain per side + per LED) on the white, through the new matrices.
void Engine::runColoursJob(const DeviceConfig &cfg)
{
    if (cfg.currentMode != MODE_CAPTURE) {
        jobLog("Colours: switch to capture mode first.");
        return jobFinish(4);
    }
    ovDark_ = true;
    // base gain: its level on the white the camera step just measured, where the white is measured again
    const int gb = std::max(16, gainNow_.load());
    std::vector<int> gains;
    for (double f : {1.0, 1.5, 2.0, 3.0, 4.0, 6.0, 8.0}) {
        const int g = std::min(250, int(std::lround(gb * f)));
        if (gains.empty() || g > gains.back()) gains.push_back(g);
    }
    static const std::vector<int> sats = {101, 80, 64, 52, 40, 32, 24, 16};
    cv::Mat img;
    std::vector<uint8_t> leds;
    // mean colour of the LEDs not saturated over `frames` pictures, the first after `skip`. Returns < 0: stop
    // (-code), 0: too many LEDs saturated (under half usable), > 0: LEDs used
    auto measure = [&](int skip, int frames, std::array<double, 3> &out) -> int {
        out = {0, 0, 0};
        int used = 0, total = 0;
        for (int f = 0; f < frames; ++f) {
            if (!jobFrame(img, f ? 1 : skip, &leds)) {
                jobLog(jobCancel_ ? "Cancelled." : "No more pictures from the camera.");
                return jobCancel_ ? -5 : -4;
            }
            for (size_t i = 0; i + 2 < leds.size(); i += 3) {
                ++total;
                if (std::max({leds[i], leds[i + 1], leds[i + 2]}) >= 250) continue;
                for (int k = 0; k < 3; ++k) out[size_t(k)] += leds[i + size_t(k)];
                ++used;
            }
        }
        if (used == 0 || used * 2 < total) return 0;
        for (auto &v : out) v /= used;
        return used;
    };
    auto txt = [](const std::array<double, 3> &v) { return calauto::fr(v[0], 0) + "/" + calauto::fr(v[1], 0) + "/" + calauto::fr(v[2], 0); };
    auto ask = [&](int mire) { return jobWaitUser("pattern:" + std::to_string(mire)); };
    const size_t G = gains.size(), S = sats.size();

    // 1. black at each gain (ambient light, camera offset)
    std::vector<std::array<double, 3>> black(G);
    jobPct_ = 5;
    if (!ask(1)) { jobLog("Cancelled."); return jobFinish(5); }
    for (size_t gi = 0; gi < G; ++gi) {
        ovGain_ = gains[gi];
        if (int r = measure(gi ? 6 : 12, 2, black[gi]); r < 0) return jobFinish(-r);
    }
    jobLog("Colours: black seen as " + txt(black[0]) + " at gain " + std::to_string(gains[0]) + ", " + txt(black[G - 1]) + " at " +
           std::to_string(gains[G - 1]) + ".");

    // 2. red, green, blue: each gain, each saturation (valid[p][gi][si]: the camera not saturated there; a high
    // saturation saturates sooner, so each pair is judged on its own)
    static const char *names[3] = {"red", "green", "blue"};
    std::vector<std::vector<std::array<double, 3>>> seen[3]; // [p][gi][si]
    std::vector<std::vector<bool>> valid[3];
    for (int p = 0; p < 3; ++p) {
        jobPct_ = 12 + 20 * p;
        if (!ask(2 + p)) { jobLog("Cancelled."); return jobFinish(5); }
        seen[p].assign(G, std::vector<std::array<double, 3>>(S));
        valid[p].assign(G, std::vector<bool>(S, true));
        for (size_t gi = 0; gi < G; ++gi) {
            ovGain_ = gains[gi];
            for (size_t si = 0; si < S; ++si) {
                ovSat_ = sats[si];
                const int r = measure(si ? 3 : (gi ? 6 : 12), 2, seen[p][gi][si]);
                if (r < 0) return jobFinish(-r);
                if (r == 0) valid[p][gi][si] = false;
            }
        }
        bool any = false;
        for (size_t si = 0; si < S; ++si) any = any || valid[p][0][si];
        if (!any) { jobLog(std::string("Colours: the ") + names[p] + " pattern saturates the camera."); return jobFinish(4); }
        std::string l = std::string("Colours: ") + names[p] + " seen at gain " + std::to_string(gains[0]) + ", by saturation:";
        for (size_t si = 0; si < S; ++si) l += (si ? " · " : " ") + std::to_string(sats[si]) + " " + txt(seen[p][0][si]);
        jobLog(l + ".");
    }
    // saturation: chosen at the base gain, among those where no primary saturates the camera
    std::vector<int> okSats;
    std::vector<size_t> okIdx;
    std::vector<std::array<double, 3>> atBase[3];
    for (size_t si = 0; si < S; ++si) {
        if (!valid[0][0][si] || !valid[1][0][si] || !valid[2][0][si]) continue;
        okSats.push_back(sats[si]);
        okIdx.push_back(si);
        for (int p = 0; p < 3; ++p) atBase[p].push_back(seen[p][0][si]);
    }
    if (okSats.empty()) { jobLog("Colours: the patterns saturate the camera at every saturation."); return jobFinish(4); }
    const double k0[3] = {black[0][0], black[0][1], black[0][2]};
    const size_t best = okIdx[calauto::pickSaturation(okSats, atBase, k0)];
    const int sat = sats[best];
    ovSat_ = sat;
    jobLog("Sensor saturation: " + std::to_string(sat) + " (the highest that clips no channel of the projector's primaries).");

    // 3. white at the base gain and that saturation
    jobPct_ = 75;
    ovGain_ = gains[0];
    std::array<double, 3> white;
    if (!ask(0)) { jobLog("Cancelled."); return jobFinish(5); }
    if (int r = measure(12, 3, white); r <= 0) {
        if (r == 0) jobLog("Colours: the white pattern saturates the camera.");
        return jobFinish(r < 0 ? -r : 4);
    }
    jobLog("Colours: white seen as " + txt(white) + ".");

    // 4. one matrix per gain where the three primaries are measured
    std::vector<calauto::GainColours> gc;
    std::string per = "Colours at saturation " + std::to_string(sat) + ", by gain (red · green · blue):";
    for (size_t gi = 0; gi < G; ++gi) {
        if (!valid[0][gi][best] || !valid[1][gi][best] || !valid[2][gi][best]) continue;
        calauto::GainColours c;
        c.gain = gains[gi];
        for (int k = 0; k < 3; ++k) {
            c.k[k] = black[gi][size_t(k)];
            c.r[k] = seen[0][gi][best][size_t(k)];
            c.g[k] = seen[1][gi][best][size_t(k)];
            c.b[k] = seen[2][gi][best][size_t(k)];
        }
        gc.push_back(c);
        per += " " + std::to_string(gains[gi]) + " " + txt(seen[0][gi][best]) + " · " + txt(seen[1][gi][best]) + " · " + txt(seen[2][gi][best]) + ";";
    }
    jobLog(per);
    const double w3[3] = {white[0], white[1], white[2]};
    calauto::ColourTable tab;
    if (!calauto::colourTable(gc, 0, w3, tab)) {
        jobLog("Colours: the red, green and blue patterns do not separate in the picture (projector really showing them?): matrix not changed.");
        return jobFinish(4);
    }
    auto row = [&](const std::array<float, 9> &m, int i) { return calauto::fr(m[size_t(i * 3)], 2) + " " + calauto::fr(m[size_t(i * 3 + 1)], 2) + " " + calauto::fr(m[size_t(i * 3 + 2)], 2); };
    for (size_t i = 0; i < tab.m.size(); ++i)
        jobLog("Colour matrix at gain " + std::to_string(tab.gains[i]) + ": [" + row(tab.m[i], 0) + "] [" + row(tab.m[i], 1) + "] [" + row(tab.m[i], 2) + "].");
    setColours(tab, sat);
    post([this, tab, sat]() { if (coloursCb_) coloursCb_(tab, sat); });
    jobPct_ = 85;
    runZonesJob(cfg); // the white is on screen, gain still the base one: tint through the new matrices (finishes the job)
}

void Engine::setAudio(const afx::Frame &f)
{
    std::lock_guard<std::mutex> l(mutex_);
    audio_ = f;
    audioMs_ = monoUs() / MS;
}

std::shared_ptr<const std::string> Engine::lastPhoto() const
{
    std::lock_guard<std::mutex> l(mutex_);
    return photo_;
}

static std::string encodeJpeg(const cv::Mat &img)
{
    // A single UDP datagram (< 64 KB with the Calib_result header): quality reduced if needed
    for (int q : {75, 60, 45, 30, 20}) {
        std::vector<uint8_t> buf;
        cv::imencode(".jpg", img, buf, {cv::IMWRITE_JPEG_QUALITY, q});
        if (buf.size() < 60000) return std::string(reinterpret_cast<const char *>(buf.data()), buf.size());
    }
    // picture too detailed (1280×720): half resolution rather than no photo at all
    if (img.cols > 700) {
        cv::Mat half;
        cv::resize(img, half, cv::Size(img.cols / 2, img.rows / 2), 0, 0, cv::INTER_AREA);
        return encodeJpeg(half);
    }
    return std::string();
}

// Has the capture geometry changed? (otherwise no need to recompute everything: reconfiguring reset the black
// bars at every setting received, brightness included)
static bool geometryChanged(const DeviceConfig &a, const DeviceConfig &b)
{
    auto eq = [](const Point &p, const Point &q) { return p.x == q.x && p.y == q.y; };
    return a.cLeftLED != b.cLeftLED || a.cTopLED != b.cTopLED || a.cRightLED != b.cRightLED || a.cBottomLED != b.cBottomLED ||
           !eq(a.screenTrackA, b.screenTrackA) || !eq(a.screenTrackB, b.screenTrackB) || !eq(a.screenTrackC, b.screenTrackC) ||
           !eq(a.screenTrackD, b.screenTrackD) || a.tvOrientation != b.tvOrientation || a.aSidesOffset != b.aSidesOffset ||
           a.aSidesWidth != b.aSidesWidth || a.aTopBottomOffset != b.aTopBottomOffset || a.aTopBottomWidth != b.aTopBottomWidth ||
           a.blackBars != b.blackBars || a.lensDistortion != b.lensDistortion ||
           a.lensCenterX != b.lensCenterX || a.lensCenterY != b.lensCenterY;
}

// Performance measurements, logged every 30 s
struct Perf {
    int64_t since = 0;
    uint64_t frames0 = 0, skipped0 = 0, lost0 = 0;
    int processed = 0, outputs = 0, ageN = 0;
    int64_t procSum = 0, procMax = 0, ageSum = 0, ageMax = 0, copySum = 0;
    void reset(int64_t now, const Camera &cam)
    {
        *this = Perf();
        since = now;
        frames0 = cam.counters().frames;
        skipped0 = cam.counters().skipped;
        lost0 = cam.counters().lost;
    }
};

void Engine::run()
{
    // Photo/search jobs (they publish on `this`): joined by this thread only, at any exit of run(); ~Engine only
    // waits for this thread (no concurrent double join)
    struct JoinJobs {
        Engine *e;
        ~JoinJobs()
        {
            e->jobCancel_ = true; // a calibration waiting for a picture or the user stops
            e->jobCv_.notify_all();
            for (std::thread *j : {&e->photoJob_, &e->searchJob_, &e->motionJob_, &e->calibJob_})
                if (j->joinable()) j->join();
        }
    } joinJobs{this};
    Camera cam;
    LedMapper mapper;
    int worstD = 0, worstFrom = 0, worstTo = 0, worstRaw = 0; // trace: largest jump of an LED within 0.5 s
    size_t worstI = 0;
    fx::Smoother smoother;
    DeviceConfig c;
    fx::Profile profile;
    unsigned seen = ~0u;
    bool firstConfig = true;
    int64_t retryCam = 0, lastFrame = 0, lastOut = 0, lastSmooth = 0;
    int64_t lastDark = 0, flashAt = 0;
    double credit = 1;               // frame credit (maximum profile rate in capture mode)
    int gain = 100;
    // History of the requested gain (one slot per picture): the sensor applies a gain with a delay
    int gainHist[8] = {100, 100, 100, 100, 100, 100, 100, 100};
    int gainIdx = 0, framesSinceGain = 100, gainTrace = 0;
    float gainComp = 1.f;            // gain compensation applied to the colours (smoothing in floating point)
    // Gain thread: writing the sensor settings (I²C bus, 1 to 2 ms per control) happens outside the capture
    // loop. The loop drops the wanted gain; the thread applies it then publishes the applied value, which the
    // loop records in the history at the picture where it sees it (compensation aligned).
    std::mutex gainM;
    std::condition_variable gainCv;
    int gainWant = -1;
    bool gainQuit = false;
    std::atomic<int> gainApplied{100};
    std::thread gainT([&]() {
        std::unique_lock<std::mutex> l(gainM);
        for (;;) {
            gainCv.wait(l, [&] { return gainQuit || gainWant >= 0; });
            if (gainQuit) break;
            const int g = gainWant;
            gainWant = -1;
            l.unlock();
            cam.setGain(g);
            gainApplied = g;
            l.lock();
        }
    });
    struct StopGain {
        std::mutex &m;
        std::condition_variable &cv;
        bool &quit;
        std::thread &t;
        ~StopGain()
        {
            { std::lock_guard<std::mutex> l(m); quit = true; }
            cv.notify_all();
            if (t.joinable()) t.join();
        }
    } stopGain{gainM, gainCv, gainQuit, gainT};
    auto requestGain = [&](int g) {
        { std::lock_guard<std::mutex> l(gainM); gainWant = g; }
        gainCv.notify_one();
    };
    std::vector<uint8_t> traceOut;   // tuning trace: previous output
    double traceAcc = 0;
    int traceN = 0;
    int64_t lastTrace = 0;
    unsigned lastShrink = 0;          // bar trace: last BarShrink logged
    const char *gd = std::getenv("AMBI_GAIN_DELAY");
    const int kGainDelay = gd ? std::max(0, std::min(6, std::atoi(gd))) : 2;
    const int kGainCeil = 250;
    bool camHd = false;              // camera open at 1280×720
    int awb[3] = {-1, -1, -1};       // last white balance gains written
    bool lastFallback = false;
    unsigned spansVersion = ~0u;     // geometry whose copy zones were given to the camera
    cv::Mat yuv;
    std::vector<uint8_t> raw, out;
    std::vector<uint16_t> fineOut; // out × 256 before rounding (capture smoothing only)
    bool fineOk = false;
    std::shared_ptr<const std::vector<float>> shading;
    std::shared_ptr<const calauto::ColourTable> colours;
    std::vector<float> hueLin; // Hue lights: smoothed light of each zone
    std::vector<hue::ZoneColour> hueOut;
    int colourGain = 16;             // gain of the current picture, for its colour matrix
    RawDump rawDump;                 // debug recording (see RawDump)
    const int64_t t0 = monoUs();
    afx::Renderer audioFx;
    ScreenStats screenStats;         // full-resolution statistics of the screen search
    int64_t searchStart = 0;
    int64_t nextProbe = 0;           // next screen search attempt
    Perf perf;
    perf.since = t0;

    auto applyAwb = [&]() {
        const int want[3] = {710 + c.cameraGainR, 415 + c.cameraGainG, 484 + c.cameraGainB};
        if (!cam.isOpen() || std::equal(want, want + 3, awb)) return;
        cam.setAwb(want[0], want[1], want[2]);
        std::copy(want, want + 3, awb);
    };

    // Camera gain calibration (white pattern), driven picture by picture. During a run, the auto gain is
    // frozen and the AWB directly follows the state machine (stored gain = 100 + JS gain).
    cal::CalibController calib;
    int calibSettle = 0;                 // pictures to skip after an AWB change
    const int kCalibSettle = 10;         // ~0.3 s at 30 fps: time for the measurement to reflect the AWB
    const int kCalibFade = 80;           // ~2.7 s: LED fade-out before the 1st measurement
    auto applyCalibAwb = [&](const int js[3]) {
        if (!cam.isOpen()) return;
        const int want[3] = {710 + 100 + js[0], 415 + 100 + js[1], 484 + 100 + js[2]};
        cam.setAwb(want[0], want[1], want[2]);
        std::copy(want, want + 3, awb); // the normal applyAwb will not rewrite the same value
    };
    auto measFromStats = [](const FrameStats &s) {
        cal::Meas m;
        m.r = std::max(0.f, std::min(255.f, s.average[0]));
        m.g = std::max(0.f, std::min(255.f, s.average[1]));
        m.b = std::max(0.f, std::min(255.f, s.average[2]));
        m.saturated = std::max({m.r, m.g, m.b}) >= 250.0 ? 1.0 : 0.0;
        return m;
    };
    auto publishCalib = [&]() {
        CalibStatus cs;
        cs.active = calib.active();
        cs.done = calib.done();
        cs.pct = calib.pct();
        cs.code = calib.code();
        std::lock_guard<std::mutex> l(mutex_);
        calibStatus_ = cs;
    };
    auto postCalibResult = [&]() {
        int g[3];
        calib.gains(g);
        const int r = 100 + g[0], gg = 100 + g[1], b = 100 + g[2];
        post([this, r, gg, b]() { if (calibApplied_) calibApplied_(r, gg, b); });
    };

    // Moving-picture detection: standby after 1 min without moving content (the global level is removed, so
    // sunlight does not wake it). Analysis offloaded to motionJob_ so as not to burden the sync.
    detector_.configure(4.f, 500, 60 * 1000);
    int64_t lastMotion = 0;        // last picture handed to the detector (throttle)
    bool wasCalib = false;         // to prime the detector when a calibration ends
    const int64_t kMotionEvery = 150 * MS;

    while (!quit_) {
        bool reconfigure = false;
        DeviceConfig prev;
        {
            std::lock_guard<std::mutex> l(mutex_);
            shading = shading_; // per LED tint (camera calibration)
            colours = colours_; // colour matrices by gain (camera calibration)
            if (version_ != seen) {
                prev = c;
                c = cfg_;
                seen = version_;
                reconfigure = true;
            }
        }
        if (reconfigure) {
            mapper.setKeepScreenRgb(c.hueEnabled);
            if (firstConfig || geometryChanged(prev, c)) {
                mapper.configure(c, cam.isOpen() ? cam.width() : 640, cam.isOpen() ? cam.height() : 480);
                if (mapper.fullFrameFallback() != lastFallback || firstConfig)
                    if (mapper.fullFrameFallback()) logw("capture: screen corners undefined or degenerate, using the whole picture");
                lastFallback = mapper.fullFrameFallback();
                firstConfig = false;
            }
            profile = fx::profileFor(c);
            if (!calib.active()) applyAwb(); // otherwise the calibration drives the AWB itself
            cam.setExposurePermille(permilleFor(c.dlpPeriodUs, camHd));
            motionNoise_ = std::max(1, c.motionThreshold);
            motionIdleMs_ = std::max(10, c.idleOffSeconds) * 1000;
            motionMargin10_ = c.motionMargin;
            motionAdapt_ = true; // always adapted to the room light (the remote no longer offers to switch it off)
        }
        // Camera: only copy the zones read by the mapper
        if (mapper.geometryVersion() != spansVersion) {
            cam.setCopySpans(mapper.rowSpans());
            spansVersion = mapper.geometryVersion();
        }
        const unsigned n = mapper.total();
        const int64_t period = SEC / std::max(1, profile.fps);

        // Resolution: always 1280×720 at 30 fps (better quality, observed); 640×480 is only a fallback if the
        // pipeline refuses 720p. (640×480 at 60 fps was tried: worse picture, and the LEDs are limited by
        // Bluetooth to ~7.6 frames/s anyway.)
        const bool wantHd = true;
        if (cam.isOpen() && camHd != wantHd && !(searching_ && camHd)) {
            logi("camera: switching to %s", wantHd ? "1280×720" : "640×480 at 60 fps");
            cam.close();
            retryCam = 0;
        }
        // Camera: lazy open, retried every 5 s
        int64_t now = monoUs();
        if (!cam.isOpen() && now >= retryCam) {
            // 1280×720 (double resolution) if requested, 640×480 fallback if the pipeline refuses it
            bool opened = wantHd && cam.open(1280, 720, 30);
            if (!opened && wantHd) logw("camera: 1280×720 unavailable, falling back to 640×480");
            if (!opened) opened = cam.open(640, 480, 60);
            camHd = opened && cam.width() == 1280;
            if (opened) {
                mapper.configure(c, cam.width(), cam.height()); // zones in pixels of the new resolution
                spansVersion = ~0u;
                cam.setExposurePermille(permilleFor(c.dlpPeriodUs, camHd));
                cam.initSensor();
                awb[0] = awb[1] = awb[2] = -1;
                applyAwb();
                gain = std::max(1, c.gainRef);
                cam.setGain(gain);
                gainApplied = gain;
                std::fill(gainHist, gainHist + 8, gain);
                framesSinceGain = 0;
                lastFrame = monoUs();
                perf.reset(lastFrame, cam);
                motionResetAt_ = lastFrame / MS; // prime the detector: start awake
                motionReset_ = true;
            } else {
                retryCam = now + 5 * SEC;
            }
        }

        // Wait: in capture streaming, until the next picture (the frame goes out as soon as the picture is
        // processed); otherwise until the next due frame. No needless sleep.
        const bool streamingBefore = c.currentMode == MODE_CAPTURE && !standby_ && cam.isOpen() && n > 0 && !searching_;
        int waitMs = 200;
        if (!streamingBefore) waitMs = int(std::max<int64_t>(0, std::min<int64_t>(200, (lastOut + period - now + MS - 1) / MS)));
        if (flash_ > 0) waitMs = std::min(waitMs, 40);
        bool got = false;
        Camera::FrameInfo fi;
        if (cam.isOpen()) {
            const int64_t g0 = monoUs();
            // Whole picture for the photo and the screen search, useful zones only otherwise
            const bool full = photoRequested_ || searching_ || searchRequested_ || jobActive_;
            got = cam.grab(yuv, waitMs, &fi, full);
            now = monoUs();
            if (got) {
                lastFrame = now;
            } else if (now - lastFrame > 5 * SEC) {
                logw("camera: no pictures for 5 s, reopening");
                cam.close();
                retryCam = now + 2 * SEC;
            } else if (waitMs > 0 && now - g0 < int64_t(waitMs) * MS / 2) {
                // Immediate failure (select/DQBUF error): do not spin
                ::usleep(unsigned(std::min(waitMs, 10)) * 1000);
                now = monoUs();
            }
        } else if (waitMs > 0) {
            ::usleep(unsigned(waitMs) * 1000);
            now = monoUs();
        }
        cameraOk_ = cam.isOpen();

        // Camera measurements (standby, automatic gain, colours): at every picture
        FrameStats st;
        bool mapped = false;
        if (got) {
            mapper.setTraceBars(ambilog::debug());
            mapped = mapper.map(yuv, raw, st);
            // Device calibration: copy of the picture requested by its thread, settings it imposes
            if (jobActive_ && !fi.partial) {
                std::lock_guard<std::mutex> l(jobM_);
                if (tapWant_) {
                    ++tapSeq_;
                    if (tapSeq_ >= tapTarget_) {
                        tapImg_ = yuv.clone();
                        if (mapped) tapLeds_ = raw; else tapLeds_.clear();
                        tapWant_ = false;
                    }
                    jobCv_.notify_all();
                }
            }
            cam.setExposurePermille(ovExpo_ >= 0 ? ovExpo_.load() : permilleFor(c.dlpPeriodUs, camHd));
            cam.setWheelPeriods(ovExpo_ >= 0 ? 0 : periodsFor(c.dlpPeriodUs, camHd));
            cam.setSaturation(ovSat_ >= 0 ? ovSat_.load() : satCfg_.load());
            // Gain requested for THIS picture: the one set kGainDelay pictures earlier (the sensor applies a
            // new gain with a delay; measured on the device, see AMBI_GAIN_DELAY)
            const int gainEff = gainHist[(gainIdx + 8 - kGainDelay) % 8];
            colourGain = gainEff;
            // trace (detailed log): band peak of the pictures following a gain change
            if (gainTrace > 0) {
                logd("gain: picture +%d after change, requested gain %d, assumed effective %d, peak %.0f", 5 - gainTrace, gain, gainEff, double(st.peak));
                --gainTrace;
            }
            // REAL-TIME GAIN: the gain follows the picture within a few frames over [1, 250] (no min / max
            // range: the loop avoids saturation by itself); the camera keeps a good signal in dark scenes and
            // does not saturate in bright ones. Colours are compensated below (reference).
            // Frozen during a camera calibration; imposed by a device calibration (ovGain_).
            int next = gain;
            if (ovGain_ >= 0) {
                next = ovGain_;
            } else if (calib.active()) {
                // nothing: master gain frozen
            } else if (st.peak > 0 && framesSinceGain > kGainDelay && gainEff == gain) {
                // Decide only once the requested gain is IN PLACE (gainEff == gain): otherwise the old gain was
                // used and the loop oscillated 1 <-> 250 every 3 pictures (seen on the device)
                // target: strongest band component around 180 (linearity <= 215); only move when leaving
                // [110, 225] (hysteresis: no pumping on a stable picture)
                const int lo = 1, hi = kGainCeil;
                if (st.peak > 225 || st.peak < 110) {
                    // saturated (peak >= 250): the excess is unknown -> clear step down (÷ 2.5) instead of 180/250
                    const float want = st.peak >= 250 ? float(std::max(gainEff, 1)) * 0.4f
                                                      : float(std::max(gainEff, 1)) * 180.f / std::max(4.f, st.peak);
                    // step bounded to ×4 / ÷4: a wrong measurement can no longer jump from one extreme to the other
                    const float g0 = float(std::max(gainEff, 1));
                    const float w = std::max(g0 / 4.f, std::min(g0 * 4.f, want));
                    next = int(std::lround(std::max<float>(float(lo), std::min<float>(float(hi), w))));
                }
            }
            // No dark-scene compensation (colours scaled down by the picture's brightness, DARK_BOOST): the gain
            // ceiling of the exposure calibration already keeps dark scenes dark, and every amount of it made the
            // LEDs follow the picture less (replayed films: correlation per LED 0.82 without, 0.79 at its strongest),
            // for about one strip level of difference; the residual white (DARK_FLOOR) sets the light there.
            gainNow_ = gainEff;
            if (next != gain) {
                requestGain(gain = next); // applied by the gain thread
                framesSinceGain = 0;
                if (ambilog::debug()) gainTrace = 4;
            }
            ++framesSinceGain;
            gainIdx = (gainIdx + 1) % 8;
            gainHist[gainIdx] = gainApplied; // gain actually written at that moment
            // Standby driven by MOVING PICTURES (not brightness): the analysis is offloaded to a dedicated
            // thread (motionJob_) so as not to burden the sync loop. Disabled during calibration.
            const bool applies = c.currentMode == MODE_CAPTURE || c.applyThresholdsToAllModes;
            if (calib.active() || jobActive_ || now < holdUntilUs_.load()) {
                standby_ = false; // camera active, frozen pattern: never standby during a calibration
            } else {
                if (applies && !motionBusy_ && now - lastMotion >= kMotionEvery) {
                    lastMotion = now;
                    std::vector<uint8_t> cur = mapper.screenGray();
                    const int gnow = gain;
                    const int64_t tms = now / MS;
                    motionBusy_ = true;
                    launch(motionJob_, [this, cur = std::move(cur), gnow, tms]() {
                        detector_.configure(float(motionNoise_.load()), 500, motionIdleMs_.load(), float(motionMargin10_.load()) / 10.f,
                                            motionAdapt_.load());
                        if (motionReset_.exchange(false)) { detector_.prime(motionResetAt_.load()); motionPrev_.clear(); }
                        const bool sizeOk = motionPrev_.size() == cur.size() && !cur.empty();
                        const float M = act::frameMotion(cur.data(), sizeOk ? motionPrev_.data() : cur.data(), int(cur.size()));
                        motionPrev_ = cur;
                        // global level already removed by frameMotion. Measured on a device: camera noise
                        // M ≈ 2.3 to 2.9 on a still picture at gain 10, and ≈ 1.6 to 2.5 on a dark film at gain 250:
                        // the metric is already insensitive to level and contrast, so it is NOT divided by the gain
                        // (that crushed the real motion of dark scenes: 7.5 -> 0.3, LEDs never switched back on).
                        const float Mn = M;
                        const bool edge = detector_.update(Mn, tms);
                        // tuning trace (detailed log): raw and normalised metric, ~every second
                        static int64_t lastTrace = 0;
                        if (tms - lastTrace >= 1000) {
                            lastTrace = tms;
                            logd("motion: M=%.2f floor=%.2f threshold=%.2f gain=%d active=%d", double(Mn), double(detector_.floor()), double(detector_.threshold()), gnow, int(detector_.active()));
                        }
                        contentActive_ = detector_.active();
                        liveFloor100_ = int(std::lround(detector_.floor() * 100));
                        liveThr100_ = int(std::lround(detector_.threshold() * 100));
                        liveGain_ = gnow;
                        liveM100_ = int(std::lround(Mn * 100));
                        if (edge) {
                            const bool a = detector_.active();
                            post([this, a]() { if (activityChanged_) activityChanged_(a); });
                        }
                        motionBusy_ = false;
                    });
                }
                if (applies) {
                    const bool act = contentActive_;
                    if (!standby_ && !act) { standby_ = true; logi("standby: no moving picture (1 min)"); }
                    else if (standby_ && act) { standby_ = false; smoother.reset(); logi("standby: wake-up (moving picture)"); }
                } else {
                    standby_ = false;
                }
            }
            const int64_t procUs = monoUs() - now + fi.copyUs;
            ++perf.processed;
            perf.procSum += procUs;
            perf.procMax = std::max(perf.procMax, procUs);
            perf.copySum += fi.copyUs;
            if (fi.ageUs >= 0) {
                ++perf.ageN;
                perf.ageSum += fi.ageUs;
                perf.ageMax = std::max(perf.ageMax, fi.ageUs);
            }
        } else if (!cam.isOpen()) {
            standby_ = false;
        }

        // Camera gain calibration: handle the requests then advance one step per stable picture.
        if (int req = calibReq_.exchange(0)) {
            if (req == 1) {
                {
                    std::lock_guard<std::mutex> l(mutex_);
                    lastIsJob_ = false;
                    jobLog_.clear();
                }
                if (cam.isOpen()) {
                    const int js[3] = {c.cameraGainR - 100, c.cameraGainG - 100, c.cameraGainB - 100};
                    calib.setGains(js);
                    const cal::Step s = calib.start();
                    applyCalibAwb(s.gains);
                    calibSettle = kCalibFade; // let the LEDs go off before the 1st measurement
                    logi("camera calibration: started (keep a white pattern on screen)");
                } else {
                    logw("camera calibration: no camera, cancelled");
                }
            } else if (req == 2) {
                if (calib.active()) {
                    calib.cancel();
                    postCalibResult();
                    logi("camera calibration: cancelled");
                }
            } else if (req == 3) {
                calib.undo();
                postCalibResult();
                logi("camera calibration: previous settings restored");
            }
            publishCalib();
        }
        if (calib.active() && got && mapped) {
            if (calibSettle > 0) {
                --calibSettle;
            } else {
                const cal::Step s = calib.step(measFromStats(st));
                if (s.kind == cal::Step::Apply) {
                    applyCalibAwb(s.gains);
                    calibSettle = kCalibSettle;
                } else {
                    postCalibResult();
                    logi("camera calibration: finished (code %d, C* %.2f -> %.2f)", s.code, s.cBefore, s.cAfter);
                    // gains found: tint of each side on the same pattern, LEDs still off
                    if (s.code == 0 || s.code == 3) { ovDark_ = true; jobKind_ = 2; }
                }
                publishCalib();
            }
        }
        // When a calibration ends, prime the detector (not fed during it) so as not to fall asleep right away
        // on the big time jump.
        // Device calibrations: started in their thread (one at a time)
        if (int k = jobKind_.exchange(0)) {
            if (!jobActive_ && cam.isOpen()) {
                {
                    std::lock_guard<std::mutex> l(mutex_);
                    if (k != 2) { lastIsJob_ = true; jobLog_.clear(); }
                    jobStep_ = k == 1 ? "exposure" : k == 2 ? "zones" : k == 3 ? "screen" : k == 6 ? "colours" : "lens";
                    jobWaiting_ = false;
                }
                jobCancel_ = false;
                jobContinue_ = false;
                jobPct_ = 0;
                jobCode_ = 0;
                jobNeedsHd_ = k == 3 || k == 4; // screen, lens: full resolution
                jobActive_ = true;
                const DeviceConfig cc = c;
                launch(calibJob_, [this, cc, k]() {
                    if (k == 1) runExposureJob(cc);
                    else if (k == 2) runZonesJob(cc);
                    else if (k == 3) runScreenJob(cc);
                    else if (k == 6) runColoursJob(cc);
                    else runLensJob(cc);
                });
            } else if (k == 2) {
                ovDark_ = false;
            }
        }
        const bool calibrating = calib.active() || jobActive_ || now < holdUntilUs_.load();
        if (wasCalib && !calibrating) {
            motionResetAt_ = now / MS;
            motionReset_ = true;
        }
        wasCalib = calibrating;

        // Screen search: LEDs off (no halo). White screen: ONE picture is enough (checked: same sub-pixel
        // accuracy as with 130); video: a few pictures are needed (area that changes). So: after the LEDs
        // went off (1.5 s), an attempt from 3 pictures then every 0.7 s, stop at the first success; 10 s at
        // most. A request arriving during a computation waits for its end.
        if (!searchBusy_ && camHd == wantHd && searchRequested_.exchange(false)) {
            if (cam.isOpen()) {
                screenStats = ScreenStats();
                searchStart = now;
                nextProbe = 0;
                searchDone_ = false;
                searching_ = true;
                logi("screen search: keep a white picture or a video on screen (10 s at most)");
            } else {
                ScreenResult r;
                r.reason = "no camera";
                {
                    std::lock_guard<std::mutex> jl(mutex_);
                    jobSearch_ = r;
                }
                jobSearchDone_ = true;
                jobCv_.notify_all();
                post([this, r]() { if (screenFound_) screenFound_(r); });
            }
        }
        if (searching_) {
            // luminance statistics at FULL resolution, directly on the Y plane
            if (got && !fi.partial && now - searchStart > 1500 * MS) screenStats.add(yuv.rowRange(0, yuv.rows * 2 / 3));
            const bool deadline = now - searchStart > 10 * SEC || !cam.isOpen();
            if (searchDone_) {
                searching_ = false; // an attempt succeeded: end of acquisition, the LEDs resume
            } else if (deadline || (screenStats.n >= 3 && !searchBusy_ && now >= nextProbe)) {
                nextProbe = now + 700 * MS;
                const bool last = deadline;
                // DEEP copy: accumulation continues during the computation (until the last attempt)
                ScreenStats stats;
                stats.sum = screenStats.sum.clone();
                stats.sq = screenStats.sq.clone();
                stats.n = screenStats.n;
                if (last) {
                    searching_ = false;
                    screenStats = ScreenStats();
                }
                searchBusy_ = true;
                const int64_t elapsedMs = (now - searchStart) / MS;
                launch(searchJob_, [this, stats, last, elapsedMs]() {
                    const int64_t t0 = monoUs();
                    ScreenResult r = findScreen(stats);
                    const double ms = (monoUs() - t0) / 1e3;
                    // failed intermediate attempt: keep accumulating, nothing to publish
                    if ((r.ok || last) && !searchDone_.exchange(true)) {
                        // sub-pixel corners in camera pixels -> logical 640×480 frame (720p = ×2, −120)
                        if (r.ok && r.camW > 0 && r.camH > 0) {
                            const double fs = r.camW / 640.0, foy = (r.camH - 480.0 * fs) / 2.0;
                            for (int i = 0; i < 4; ++i)
                                r.corners[i] = Point(int(std::lround(r.cam[i].x / fs)), int(std::lround((r.cam[i].y - foy) / fs)));
                            rp::sortTrackingPoints(r.corners);
                        }
                        logi("screen search: %s in %.1f s (%s, confidence %.2f, %d pictures %dx%d, computation %.0f ms) %s",
                             r.ok ? "found" : "failed", elapsedMs / 1000.0, r.method.c_str(), r.confidence, stats.n, stats.sum.cols,
                             stats.sum.rows, ms, r.reason.c_str());
                        if (r.ok)
                            logi("screen search: corners (camera pixels) %.2f,%.2f %.2f,%.2f %.2f,%.2f %.2f,%.2f", r.cam[0].x,
                                 r.cam[0].y, r.cam[1].x, r.cam[1].y, r.cam[2].x, r.cam[2].y, r.cam[3].x, r.cam[3].y);
                        {
                    std::lock_guard<std::mutex> jl(mutex_);
                    jobSearch_ = r;
                }
                jobSearchDone_ = true;
                jobCv_.notify_all();
                post([this, r]() { if (screenFound_) screenFound_(r); });
                    }
                    searchBusy_ = false;
                });
            }
        }
        // Photo: copy of the I420 picture (~0.5 MB), conversion and JPEG encoding (up to 4 qualities) in a
        // worker thread. Previous encoding not finished: the request waits for the next picture.
        if (got && !fi.partial && !photoBusy_ && photoRequested_.exchange(false)) {
            const cv::Mat img = yuv.clone();
            photoBusy_ = true;
            launch(photoJob_, [this, img]() {
                cv::Mat b;
                cv::cvtColor(img, b, cv::COLOR_YUV2BGR_I420);
                auto jpg = std::make_shared<const std::string>(encodeJpeg(b));
                {
                    std::lock_guard<std::mutex> l(mutex_);
                    photo_ = jpg->empty() ? nullptr : std::move(jpg);
                }
                photoBusy_ = false;
                post([this]() { if (photoReady_) photoReady_(); });
            });
        }

        // Frame production
        const double t = (now - t0) / 1e6;
        const bool streaming = c.currentMode == MODE_CAPTURE && !standby_ && cam.isOpen() && n > 0 && !searching_;
        if (streaming) {
            if (!mapped) continue; // no picture: grab waits for the next one (no busy loop)
            // Smoothing according to real elapsed time; output as soon as the picture is processed, at most profile.fps
            const float dt = lastSmooth ? float(now - lastSmooth) / 1e6f : 1.f / fx::Smoother::REF_FPS;
            lastSmooth = now;
            rawDump.frame(now, colourGain, gainComp, st, raw, c);
            float rawAvg[3] = {st.average[0], st.average[1], st.average[2]};
            // colour matrix (camera calibration): the camera's cross-talk undone, on the LEDs and the average
            if (colours) {
                float m[9];
                colours->at(colourGain, m);
                calauto::applyMatrix(m, raw.data(), raw.size() / 3);
                uint8_t a8[3];
                for (int k = 0; k < 3; ++k) a8[k] = uint8_t(std::lround(std::max(0.f, std::min(255.f, rawAvg[k]))));
                calauto::applyMatrix(m, a8, 1);
                for (int k = 0; k < 3; ++k) rawAvg[k] = a8[k];
            }
            // Hue lights: the average colour of the picture zone of each one, in light, from the camera's picture (not
            // the LEDs: neither their smoothing nor the average mixed into them)
            if (zones_ && c.hueEnabled && mapper.screenRgb().size() == size_t(LedMapper::SCREEN_COLS * LedMapper::SCREEN_ROWS * 3)) {
                const cv::Vec4i in = mapper.appliedBars();
                const float bars[4] = {float(in[0]) / LedMapper::H, float(in[1]) / LedMapper::H, float(in[2]) / LedMapper::W, float(in[3]) / LedMapper::W};
                float m[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};
                if (colours) colours->at(colourGain, m);
                const bool fresh = hueLin.size() != c.hueLights.size() * 3 || dt > 1.f;
                const float k = fresh ? 1.f : 1.f - std::exp(-dt / 0.15f); // the bridge takes a few colours a second: not one picture's
                hueLin.resize(c.hueLights.size() * 3);
                hueOut.clear();
                for (size_t i = 0; i < c.hueLights.size(); ++i) {
                    const HueLight &hl = c.hueLights[i];
                    if (!hue::hasPosition(hl.x, hl.y) || (hl.from == 0 && hl.to == 0)) continue;
                    float mean[3], enc[3];
                    hue::zoneMean(mapper.screenRgb().data(), LedMapper::SCREEN_COLS, LedMapper::SCREEN_ROWS, bars, hue::zoneAt(hl.x, hl.y, hl.w, hl.h), mean);
                    for (int r = 0; r < 3; ++r) {
                        const float v = std::max(0.f, std::min(1.f, m[r * 3] * mean[0] + m[r * 3 + 1] * mean[1] + m[r * 3 + 2] * mean[2]));
                        float &s = hueLin[i * 3 + size_t(r)];
                        s += (v - s) * k;
                        enc[r] = hue::toSrgb(s);
                    }
                    hue::ZoneColour z;
                    z.id = hl.id;
                    fx::trustedAverage(enc, z.rgb); // almost black: the tint is camera noise
                    hueOut.push_back(z);
                }
                zones_(hueOut);
            }
            float avg[3];
            fx::trustedAverage(rawAvg, avg); // dark scene: the tint of the average is reflections + noise
            // tint per LED (camera calibration): the colour shading along each side, corners included
            if (shading && shading->size() == raw.size())
                for (size_t i = 0; i < raw.size(); ++i)
                    raw[i] = uint8_t(std::min(255.f, float(raw[i]) * (*shading)[i] + 0.5f));
            // light smoothing along each side: the odd LED that differs from its neighbours
            {
                const unsigned sides[4] = {unsigned(std::max(0, c.cLeftLED)), unsigned(std::max(0, c.cTopLED)),
                                           unsigned(std::max(0, c.cRightLED)), unsigned(std::max(0, c.cBottomLED))};
                fx::spatialSmooth(raw, sides, float(c.smoothLight) / 1e4f, float(c.smoothColour) / 1e4f);
            }
            fx::toStripEncoding(raw, profile.gamma); // camera encoding (sRGB) -> the strip's (GAMMAS)
            fx::toStripEncoding(avg, profile.gamma);
            smoother.process(profile, raw, avg, out, dt, gainComp, &fineOut);
            fineOk = true;
            // Tuning trace (detailed log, every 0.5 s): gain, compensation, LED level and flicker
            // (mean change from one picture to the next, in levels 0..255)
            if (ambilog::debug()) {
                double sIn = 0, sOut = 0, sd = 0;
                for (size_t i = 0; i < out.size(); ++i) {
                    sIn += raw[i];
                    sOut += out[i];
                    if (traceOut.size() == out.size()) {
                        const int dd = std::abs(int(out[i]) - int(traceOut[i]));
                        sd += dd;
                        if (dd > worstD) { worstD = dd; worstI = i; worstFrom = traceOut[i]; worstTo = out[i]; worstRaw = raw[i]; }
                    }
                }
                const double nn = std::max<size_t>(1, out.size());
                traceAcc += sd / nn;
                ++traceN;
                traceOut = out;
                if (mapper.barShrink().n != lastShrink) { // a bar shrank on this picture: what was measured
                    const LedMapper::BarShrink &k = mapper.barShrink();
                    lastShrink = k.n;
                    std::string pr;
                    for (int sd = 0; sd < 4; ++sd) {
                        pr += sd ? " |" : "";
                        for (size_t j = 0; j < k.prof[sd].size() && j < 32; ++j) pr += " " + std::to_string(int(k.prof[sd][j] + 0.5f));
                    }
                    logd("bars: shrink measured %.0f %.0f %.0f %.0f sharp %d%d%d%d target %.0f %.0f -> %.0f %.0f lines%s",
                         double(k.m[0]), double(k.m[1]), double(k.m[2]), double(k.m[3]), k.sharp[0], k.sharp[1], k.sharp[2],
                         k.sharp[3], double(k.before[0]), double(k.before[1]), double(k.after[0]), double(k.after[1]), pr.c_str());
                }
                if (now - lastTrace >= 500 * MS) {
                    {   // black bars: smoothed, applied, and the mean grey from each edge inwards (every 4th line)
                        const cv::Vec4f bs = mapper.blackBars();
                        const cv::Vec4i ba = mapper.appliedBars();
                        std::string pr;
                        for (int sd = 0; sd < 4; ++sd) {
                            pr += sd ? " |" : "";
                            const std::vector<float> &p = mapper.barProfile(sd);
                            for (size_t k = 0; k < p.size(); k += 4) pr += " " + std::to_string(int(p[k] + 0.5f));
                        }
                        logd("bars: smooth %.1f %.1f %.1f %.1f applied %d %d %d %d profile%s", double(bs[0]), double(bs[1]),
                             double(bs[2]), double(bs[3]), ba[0], ba[1], ba[2], ba[3], pr.c_str());
                    }
                    logd("trace: gain %d (effective %d) peak %.0f compensation %.3f, LED in %.1f out %.1f, flicker %.2f",
                         gain, gainHist[(gainIdx + 8 - kGainDelay) % 8], double(st.peak),
                         double(gainComp),
                         sIn / nn, sOut / nn, traceN ? traceAcc / traceN : 0.0);
                    // Colour: brightest LED, as seen by the camera (zone) and as sent (after smoothing),
                    // plus the screen average -> diagnosis of tint drifts
                    size_t bi = 0;
                    for (size_t i = 0; i + 2 < out.size(); i += 3)
                        if (out[i] + out[i + 1] + out[i + 2] > out[bi] + out[bi + 1] + out[bi + 2]) bi = i;
                    if (out.size() >= 3)
                        logd("colour: LED %zu camera %d,%d,%d -> sent %d,%d,%d; screen average %.0f,%.0f,%.0f", bi / 3,
                             raw[bi], raw[bi + 1], raw[bi + 2], out[bi], out[bi + 1], out[bi + 2], double(avg[0]), double(avg[1]), double(avg[2]));
                    if (worstD > 0)
                        logd("jump: LED %zu channel %zu from %d to %d in one frame (camera %d)", worstI / 3, worstI % 3, worstFrom, worstTo, worstRaw);
                    worstD = 0;
                    lastTrace = now;
                    traceAcc = 0;
                    traceN = 0;
                }
            }
            // Frame credit: camera faster than the profile -> some pictures do not go out
            credit = std::min(1.5, credit + double(dt) * profile.fps);
            if (credit < 0.85) continue;
            credit = std::max(-0.5, credit - 1);
        } else {
            fineOk = false;
            lastSmooth = 0;
            credit = 1;
            if (now + MS < lastOut + period) continue; // not time yet (the wait is done above)
            if (c.currentMode == MODE_OFF) {
                out.assign(size_t(n) * 3, 0);
            } else if (standby_) {
                if (c.switchToMood) fx::mood(c.moodMode, c.moodSpeed, uint8_t(c.currentMoodColorR), uint8_t(c.currentMoodColorG), uint8_t(c.currentMoodColorB), n, t, out);
                else if (c.nightLight) { out.assign(size_t(n) * 3, 0); for (size_t i = 0; i < out.size(); i += 3) { out[i] = 40; out[i + 1] = 18; out[i + 2] = 4; } }
                else out.assign(size_t(n) * 3, 0);
            } else if (c.currentMode == MODE_CAPTURE) {
                // Without a camera: fixed mood colour to show that the device is alive
                fx::mood(fx::MANUAL, 0, uint8_t(c.currentMoodColorR), uint8_t(c.currentMoodColorG), uint8_t(c.currentMoodColorB), n, t, out);
            } else if (c.currentMode == MODE_AUDIO) {
                afx::Frame af;
                int64_t at;
                {
                    std::lock_guard<std::mutex> l(mutex_);
                    af = audio_;
                    at = audioMs_;
                }
                if (now / MS - at > 2000) af = afx::Frame(); // microphone silent or missing
                const uint8_t mood[3] = {uint8_t(c.currentMoodColorR), uint8_t(c.currentMoodColorG), uint8_t(c.currentMoodColorB)};
                audioFx.render(c.audioMode, af, n, mood, out);
            } else {
                fx::mood(c.moodMode, c.moodSpeed, uint8_t(c.currentMoodColorR), uint8_t(c.currentMoodColorG), uint8_t(c.currentMoodColorB), n, t, out);
            }
            if (searching_) out.assign(size_t(n) * 3, 0);
        }
        lastOut = now;

        // Visual feedback (IR learning): the strip blinks white (180 ms steps)
        if (flash_ > 0) {
            if (now - flashAt > 180 * MS) { flashAt = now; --flash_; }
            if (flash_ & 1) out.assign(size_t(n) * 3, 160);
            fineOk = false;
        }

        // Performance log (every 30 s)
        if (now - perf.since >= 30 * SEC) {
            const double secs = (now - perf.since) / 1e6;
            {
                CaptureStats cs;
                if (cam.isOpen()) {
                    cs.cameraFps = (cam.counters().frames - perf.frames0) / secs;
                    cs.procMs = perf.processed ? perf.procSum / 1e3 / perf.processed : 0.0;
                    cs.ageMs = perf.ageN ? perf.ageSum / 1e3 / perf.ageN : -1.0;
                }
                cs.outputFps = perf.outputs / secs;
                std::lock_guard<std::mutex> l(mutex_);
                captureStats_ = cs;
            }
            if (cam.isOpen()) {
                const Camera::Counters &k = cam.counters();
                char ageText[80] = "unknown";
                if (perf.ageN)
                    std::snprintf(ageText, sizeof ageText, "%.1f ms on average, %.1f ms at most", perf.ageSum / 1e3 / perf.ageN, perf.ageMax / 1e3);
                logi("capture: camera %.1f fps (%llu discarded for a more recent one, %llu lost by the driver), "
                     "%d processed: %.2f ms on average (copy %.2f ms), %.2f ms at most; age when read %s; output %.1f frames/s",
                     (k.frames - perf.frames0) / secs, (unsigned long long)(k.skipped - perf.skipped0), (unsigned long long)(k.lost - perf.lost0),
                     perf.processed, perf.processed ? perf.procSum / 1e3 / perf.processed : 0.0,
                     perf.processed ? perf.copySum / 1e3 / perf.processed : 0.0, perf.procMax / 1e3,
                     ageText,
                     perf.outputs / secs);
            }
            perf.reset(now, cam);
        }

        if (n == 0) continue; // no LED configured: nothing to send
        // Camera calibration running: LEDs off (in capture mode they would reproduce the white pattern, and
        // their halo on the screen would distort the white measurement).
        if (calib.active() || (jobActive_ && ovDark_)) { std::fill(out.begin(), out.end(), uint8_t(0)); fineOk = false; }
        // LEDs off: one frame per second is enough to keep black (period measured between emissions;
        // MagicLink only drops an identical frame if it follows the previous one by less than
        // MagicLink::HOLD_MS = 900 ms, submission times compared)
        const bool dark = std::all_of(out.begin(), out.end(), [](uint8_t v) { return v == 0; });
        if (dark && lastDark && now - lastDark < SEC) continue;
        lastDark = dark ? now : 0;
        ++perf.outputs;
        if (leds_) leds_(out.data(), out.size(), fineOk && fineOut.size() == out.size() ? fineOut.data() : nullptr);
    }
    cam.close();
    // Running jobs: awaited when run() exits (`joinJobs` guard, set at the top of run)
}
