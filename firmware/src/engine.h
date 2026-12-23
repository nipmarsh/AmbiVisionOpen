// Main processing thread: camera -> LED colours (capture mode), effects (mood), black (off), automatic
// standby. The camera stays active in every mode: the photo (UPDATE_CAMERA_VIEW / 9) and the light
// measurement also work in mood mode.
#pragma once
#include "activity.h"
#include "audio_fx.h"
#include "calib.h"
#include "calib_auto.h"
#include "core/loop.h"
#include "core/thread.h"
#include "effects.h"
#include "hue_zone.h"
#include "model.h"
#include "screenfinder.h"
#include <atomic>
#include <condition_variable>
#include <opencv2/core.hpp>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

// Slow work outside the real-time thread (JPEG encoding of the photo, screen search computation): one
// worker thread per kind of work, on a COPY of the pictures; the result is published under a lock then
// signalled (photoReady / screenFound, callbacks run in the main loop thread). The capture thread no
// longer stops for them: the LED output continues smoothly.
class Engine : public core::Thread {
public:
    // Capture counters of the last logging period (30 s), zeros before the first one
    struct CaptureStats {
        double cameraFps = 0;    // pictures dequeued from the camera per second (kept + discarded)
        double procMs = 0;       // mean processing time of a kept picture (copy included), ms
        double ageMs = -1;       // mean picture age when read (driver timestamp), ms; -1 unknown
        double outputFps = 0;    // LED frames emitted (leds signal) per second
    };

    // `loop`: loop of the main thread, where photoReady and screenFound run
    explicit Engine(core::Loop *loop = nullptr) : loop_(loop ? loop : core::Loop::current()) {}
    ~Engine() override;
    // Callbacks (to set before start()):
    //  - leds: logical R, G, B colours (total × 3), called IN THE CAPTURE THREAD (latency); the
    //    buffer is only valid during the call (receivers copy into their own buffers);
    //  - photoReady, screenFound: in the main loop thread.
    // fine: the same colours × 256 before rounding, when the capture smoothing produced them (else nullptr)
    void onLeds(std::function<void(const uint8_t *rgb, size_t n, const uint16_t *fine)> f) { leds_ = std::move(f); }
    // Average colour of the picture zone of each placed Hue light (hue_zone.h), at each captured picture while Hue is
    // enabled. Called in the capture thread, before onLeds.
    void onZones(std::function<void(const std::vector<hue::ZoneColour> &)> f) { zones_ = std::move(f); }
    void onPhotoReady(std::function<void()> f) { photoReady_ = std::move(f); }
    void onScreenFound(std::function<void(const ScreenResult &)> f) { screenFound_ = std::move(f); }
    void setConfig(const DeviceConfig &c);
    void requestPhoto() { photoRequested_ = true; }
    // JPEG of the last requested photo (nullptr if none); shared, never modified
    std::shared_ptr<const std::string> lastPhoto() const;
    bool cameraOk() const { return cameraOk_; }
    bool standby() const { return standby_; }
    void stop() { quit_ = true; }
    void startScreenSearch() { searchRequested_ = true; } // commande 81
    // Acquisition (black LEDs) or computation (normal LEDs) of a screen search in progress
    bool searching() const { return searching_ || searchBusy_; }
    // Safe across threads (copy under a lock); updated every 30 s
    CaptureStats captureStats() const;
    struct MotionStats { bool valid = false, active = false; int m100 = 0, floor100 = 0, thr100 = 0, gain = 0; };
    MotionStats motionStats() const;
    void setAudio(const afx::Frame &f);    // called by AudioInput (main thread)
    // Feedback animation (IR learning): n blinks of the strip
    void flash(int times) { flash_ = times * 2; }

    // Camera gain calibration (white pattern), driven in the capture thread.
    //  name: "camera" (start), "cancel" (stop), "undo" (restore the pre-calibration state).
    void startCalibration(const std::string &name);
    void cancelCalibration() { calibReq_ = 2; }
    // Calibration run by the remote (frozen pattern, LEDs to keep on): no moving-picture standby while the
    // hold runs. Expires by itself (3 min) if the remote disappears; the remote renews it during the
    // calibration.
    void holdCalibration(bool on);
    struct CalibStatus {
        bool active = false;   // calibration running
        bool done = false;     // last calibration finished (result still readable)
        std::string step = "camera";
        int pct = 0;
        int code = 0;          // 0 ok, 1 saturated, 2 no effect, 3 partial neutrality, 4 no convergence
    };
    CalibStatus calibStatus() const;

    // Calibrations run entirely by the device (calibJob_ thread): the remote starts them, shows the progress
    // and forwards "continue" once the user changed the pattern. name: "exposure", "screen", "lens".
    void startJob(const std::string &name);
    void continueJob() { jobContinue_ = true; jobCv_.notify_all(); }
    void cancelJob() { jobCancel_ = true; jobCv_.notify_all(); }
    struct JobText {
        bool waiting = false;
        std::string ask;
        std::vector<std::string> log;
    };
    JobText jobText() const;
    // Settings found by a calibration: applied and saved by App (main thread)
    void onConfigPatch(std::function<void(std::function<void(DeviceConfig &)>)> f) { configPatch_ = std::move(f); }
    // Retained gains (0..200 = 100 + JS gain) to save, posted to the main loop thread
    void onCalibApplied(std::function<void(int r, int g, int b)> f) { calibApplied_ = std::move(f); }
    // Tint per LED (camera calibration, calauto::ledShading): multiplies the captured colour of each LED, capture
    // mode only, whatever the output (MagicLink, WLED, Hue); ignored while its size is not the LED count × 3.
    // setShading: any thread; onShading: a new measurement, to keep (main loop)
    void setShading(std::vector<float> s);
    void onShading(std::function<void(const std::vector<float> &)> f) { shadingCb_ = std::move(f); }
    // Colour matrices of the camera by gain (calauto::colourTable; empty: none) and the sensor saturation they were
    // measured at (≤ 0: default), applied first to the captured colours with the matrix of the picture's gain,
    // capture mode only. setColours: any thread; onColours: a new measurement, to keep (main loop)
    void setColours(calauto::ColourTable t, int saturation);
    void onColours(std::function<void(const calauto::ColourTable &, int)> f) { coloursCb_ = std::move(f); }

    // Content presence from moving pictures (drives standby; see activity.h). Safe across threads.
    bool contentActive() const { return contentActive_; }
    // Activity edge (posted to the main loop): to drive Hue sync, etc.
    void onActivityChanged(std::function<void(bool)> f) { activityChanged_ = std::move(f); }

protected:
    void run() override;

private:
    // Runs `f` in a worker thread (after waiting for the previous one of the same kind)
    void launch(std::thread &job, std::function<void()> f);
    // Callback in the main loop thread
    void post(std::function<void()> f);

    core::Loop *loop_;
    std::function<void(const uint8_t *, size_t, const uint16_t *)> leds_;
    std::function<void(const std::vector<hue::ZoneColour> &)> zones_;
    std::function<void()> photoReady_;
    std::function<void(const ScreenResult &)> screenFound_;
    mutable std::mutex mutex_;
    DeviceConfig cfg_;
    unsigned version_ = 0;
    std::shared_ptr<const std::string> photo_;
    CaptureStats captureStats_;
    std::thread photoJob_, searchJob_, motionJob_; // started and joined by the Engine thread
    std::atomic<bool> photoBusy_{false}, searchBusy_{false}, motionBusy_{false};
    std::atomic<bool> photoRequested_{false};
    std::atomic<bool> quit_{false};
    std::atomic<bool> cameraOk_{false};
    std::atomic<bool> standby_{false};
    std::atomic<bool> searchRequested_{false};
    std::atomic<bool> searching_{false};
    std::atomic<bool> searchDone_{false};  // one screen search attempt succeeded (published once)
    std::atomic<int> flash_{0};
    std::atomic<int64_t> holdUntilUs_{0};  // calibration hold (monotonic clock, µs; 0 = none)
    std::atomic<int> calibReq_{0};         // 0 nothing, 1 start camera, 2 cancel, 3 undo
    CalibStatus calibStatus_;              // under mutex_
    std::function<void(int, int, int)> calibApplied_;
    std::function<void(const std::vector<float> &)> shadingCb_;
    std::shared_ptr<const std::vector<float>> shading_; // under mutex_
    std::function<void(const calauto::ColourTable &, int)> coloursCb_;
    std::shared_ptr<const calauto::ColourTable> colours_; // under mutex_
    // Moving-picture detection (dedicated motionJob_ thread; detector_ and motionPrev_ are only touched
    // by that thread, serialised by motionBusy_ + join)
    act::ActivityDetector detector_;
    std::vector<uint8_t> motionPrev_;
    std::atomic<bool> contentActive_{true}; // at start-up: awake until the detector decides
    std::atomic<bool> motionReset_{false};  // reset requested by the loop, applied IN the worker
    std::atomic<int> motionNoise_{4};       // settings (MOTION_STANDBY), applied in the worker
    std::atomic<int> motionIdleMs_{60000};
    std::atomic<int> motionMargin10_{15};
    std::atomic<bool> motionAdapt_{true};
    // last measure, for MOTION_LIVE (written by the motion worker)
    std::atomic<int> liveM100_{-1}, liveFloor100_{0}, liveThr100_{0}, liveGain_{0};
    std::atomic<int64_t> motionResetAt_{0};
    std::function<void(bool)> activityChanged_;
    // --- Device calibrations (calibJob_ thread) ---
    void runExposureJob(const DeviceConfig &cfg);
    void runZonesJob(const DeviceConfig &cfg);
    void runColoursJob(const DeviceConfig &cfg); // colour matrix on the black/red/green/blue/white patterns, then the tint
    void runScreenJob(const DeviceConfig &cfg);  // screen search then lens
    void runLensJob(const DeviceConfig &cfg);    // lens only, on the saved corners
    bool measureLens(const DeviceConfig &cfg, const double camCorners[4][2]); // false: not measurable
    std::atomic<bool> jobSearchDone_{false};
    std::atomic<bool> jobNeedsHd_{false};  // the running calibration wants full resolution
    std::atomic<int> gainNow_{0};          // effective gain of the current picture (read by step 0)
    ScreenResult jobSearch_;               // under mutex_: result of the search started by runScreenJob
    void jobLog(const std::string &line);
    bool jobWaitUser(const std::string &ask);   // false: cancelled
    // next RGB picture (after `skip` pictures), and the mapper's colour per LED for it; false: cancelled
    bool jobFrame(cv::Mat &rgb, int skip = 0, std::vector<uint8_t> *leds = nullptr);
    void jobFinish(int code);
    std::thread calibJob_;
    std::atomic<bool> jobActive_{false}, jobCancel_{false}, jobContinue_{false};
    std::atomic<int> jobKind_{0};          // requested by startJob: 1 exposure, 2 per-side tint, 3 screen + lens, 4 lens, 5 strip
    std::atomic<int> ovGain_{-1}, ovExpo_{-1}, ovSat_{-1}; // settings imposed by the calibration (-1: none)
    static constexpr int kDefaultSaturation = 40;          // sensor saturation without a colour calibration
    std::atomic<int> satCfg_{kDefaultSaturation};          // saturation the colour matrix was measured at
    std::atomic<bool> ovDark_{false};      // LEDs off during the measurement
    std::atomic<int> jobPct_{0}, jobCode_{0};
    std::string jobStep_;                  // sous mutex_
    std::mutex jobM_;
    std::condition_variable jobCv_;
    bool tapWant_ = false;                 // under jobM_: the calibration thread waits for a picture
    uint64_t tapTarget_ = 0;               // under jobM_: number of the picture to copy
    bool lastIsJob_ = false;               // under mutex_: the last calibration started is a "device" one
    cv::Mat tapImg_;                       // under jobM_: I420 copy of the picture
    std::vector<uint8_t> tapLeds_;         // under jobM_: the mapper's colours for that picture (before any tint)
    uint64_t tapSeq_ = 0;
    bool jobWaiting_ = false;              // sous mutex_
    std::string jobAsk_;                   // sous mutex_
    std::vector<std::string> jobLog_;      // sous mutex_
    DeviceConfig jobCfg_;                  // under mutex_: settings at start
    std::function<void(std::function<void(DeviceConfig &)>)> configPatch_;
    afx::Frame audio_;
    int64_t audioMs_ = 0;
};
