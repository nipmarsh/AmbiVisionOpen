// Device camera: OV5640 sensor behind the mainline ov5640 driver + sun6i CSI bridge (Armbian).
// V4L2 mmap capture (4 buffers), YU12 format (planar YUV 4:2:0, = I420). The picture is returned as I420:
// conversion to BGR is only done on demand (photo, screen search). Sensor settings (gain, exposure, white
// balance) go through the V4L2 controls of the sensor sub-device; the frame rate is set on the media pipeline.
//
// Latency: grab() drains the driver queue and only keeps the most recent picture (older ones are returned
// immediately), instead of dequeuing the oldest (up to 3 frames late with 4 buffers).
//
// Memory: the driver mmap buffers (dma-contig) probably bypass the CPU cache; scattered reads would cost a
// memory access each. By default the picture is therefore copied in one block (sequential read) into normal
// memory, then the buffer is returned to the driver. AMBI_CAM_ZEROCOPY=1 reads straight from the buffer
// (kept until the next grab).
// Partial copy: with setCopySpans (zones read by LedMapper), only those row portions of the Y, U, V planes are
// copied (about half the picture); grab(..., full = true) copies everything (photo, screen search).
#pragma once
#include <opencv2/core.hpp>
#include <cstdint>
#include <algorithm>
#include <mutex>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

#include "kabi.h"

class Camera {
public:
    struct FrameInfo {
        int64_t ageUs = -1;     // picture age (driver timestamp) when grab returns, -1 if unknown
        int64_t copyUs = 0;     // duration of the copy out of the mmap buffer
        bool partial = false;   // partial copy (setCopySpans zones only)
        uint32_t sequence = 0;  // driver frame number
        int skipped = 0;        // older pictures discarded by this grab
    };
    struct Counters {
        uint64_t frames = 0;    // pictures dequeued (kept + discarded)
        uint64_t skipped = 0;   // pictures discarded (a more recent one was available)
        uint64_t lost = 0;      // gaps in frame numbers (pictures lost by the driver)
    };

    // Row portions of the Y plane [start, end); U/V: union of the two Y rows, divided by two
    using RowSpans = std::vector<std::pair<int, int>>;

    Camera() = default;
    Camera(const Camera &) = delete;
    Camera &operator=(const Camera &) = delete;
    ~Camera();
    bool open(int width = 640, int height = 480, int fps = 30); // the node is found by name (camnode.h)
    void close();
    // Formats of the sensor and of the CSI bridge; true if there is no pipeline to set up
    static bool configurePipeline(int width, int height, int fps);
    bool isOpen() const { return fd_ >= 0; }
    // Waits for a picture (timeout in ms, 0 = no wait) and returns the MOST RECENT one available.
    // `i420`: continuous CV_8UC1 of (h × 3/2) × w, valid until the next grab/close. Without `full`, only the
    // setCopySpans zones are up to date (the rest comes from previous pictures).
    bool grab(cv::Mat &i420, int timeoutMs = 500, FrameInfo *info = nullptr, bool full = true);
    // Zones to copy (one pair per row of the Y plane); empty or of another height: everything
    void setCopySpans(const RowSpans &spans) { spans_ = spans; }
    // Copies the `spans` zones of a w × h I420 picture (src -> dst), Y, U and V planes
    static void copySpans(const uint8_t *src, uint8_t *dst, int w, int h, const RowSpans &spans)
    {
        const size_t ySize = size_t(w) * size_t(h), cSize = ySize / 4;
        const int hw = w / 2;
        for (int y = 0; y < h; ++y) {
            const std::pair<int, int> &s = spans[size_t(y)];
            if (s.first < s.second) std::memcpy(dst + size_t(y) * w + s.first, src + size_t(y) * w + s.first, size_t(s.second - s.first));
        }
        for (int cy = 0; cy < h / 2; ++cy) {
            const std::pair<int, int> &a = spans[size_t(2 * cy)], &b = spans[size_t(2 * cy + 1)];
            int x0 = w, x1 = 0;
            if (a.first < a.second) { x0 = a.first; x1 = a.second; }
            if (b.first < b.second) { x0 = std::min(x0, b.first); x1 = std::max(x1, b.second); }
            if (x0 >= x1) continue;
            const int c0 = x0 / 2, c1 = std::min(hw, (x1 + 1) / 2);
            const size_t off = size_t(cy) * hw + c0, n = size_t(c1 - c0);
            std::memcpy(dst + ySize + off, src + ySize + off, n);
            std::memcpy(dst + ySize + cSize + off, src + ySize + cSize + off, n);
        }
    }
    const Counters &counters() const { return counters_; }

    // Sensor settings (V4L2 controls of the ov5640 sub-device)
    void initSensor();                     // everything manual: exposure, gain, white balance, saturation
    void setGain(int gain);                // 16 = ×1; below 16 the exposure is shortened instead
    void setExposurePermille(int p);       // exposure in ‰ of the frame
    void setAwb(int r, int g, int b);      // white balance gains (reference values 0x32A, 0x203, 0x248)
    void setSaturation(int s);             // sensor saturation 0..255 (written only when it changes)
    // whole projector wheel periods in the exposure (0: unknown): below gain 16 the exposure is then shortened by
    // whole periods, so it stays locked to the wheel
    void setWheelPeriods(int n);

    int width() const { return w_; }
    int height() const { return h_; }

private:
    bool setCtrl(unsigned id, int value);
    int ctrlMax(unsigned id);       // -1 if unknown
    int baseExposure();             // exposure locked to the DLP colour wheel (see camera.cpp)
    int expoPermille_ = 887;        // exposure, ‰ of the frame
    int lastGain_ = -1;             // last requested gain
    // Sensor settings applied from a dedicated thread (real-time gain): serialised with close()
    std::recursive_mutex ctlM_;
    int emaxCache_ = -1;            // maximum exposure of the open mode (read once)
    int wheelPeriods_ = 0;
    int expoSet_ = -1, gainSet_ = -1, satSet_ = -1; // last written values (only write what changes)
    int sensorFd_ = -1;             // ov5640 sub-device (-1: not found)
    struct Buf { void *start; size_t len; };
    int fd_ = -1;
    int w_ = 0, h_ = 0;
    std::vector<Buf> bufs_;
    int held_ = -1;                 // buffer kept (zero-copy mode), returned at the next grab
    bool zeroCopy_ = false;
    cv::Mat copy_;                  // copied picture (normal, cached memory)
    RowSpans spans_;                // zones to copy (empty: everything)
    Counters counters_;
    int64_t lastSeq_ = -1;
    int clock_ = 0;                 // timestamp clock: 0 unknown, 1 monotonic, 2 real time, -1 unusable
    int bufAbi_ = 0;                // VIDIOC_*BUF: 0 to be determined, 1 32-bit numbers (time32), 2 musl numbers (time64)
    int xioctl(unsigned long req, void *arg);
    // VIDIOC_QUERYBUF (0), QBUF (1), DQBUF (2) with the 32-bit kernel layout (see kabi.h)
    int bufIoctl(int op, kabi::V4l2Buffer32 &b);
    void requeue(unsigned index);
    bool dequeue(kabi::V4l2Buffer32 &b); // non-blocking VIDIOC_DQBUF (false: nothing ready, or error)
};
