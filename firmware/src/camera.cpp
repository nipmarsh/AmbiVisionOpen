#include "camera.h"
#include "camnode.h"
#include "log.h"
#include <algorithm>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fcntl.h>
#include <dirent.h>
#include <linux/v4l2-subdev.h>
#include <linux/videodev2.h>
#include <string>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <poll.h>
#include <unistd.h>

static int64_t clockUs(clockid_t id)
{
    timespec ts;
    clock_gettime(id, &ts);
    return int64_t(ts.tv_sec) * 1000000 + ts.tv_nsec / 1000;
}

Camera::~Camera() { close(); }

// Media pipeline: OV5640 sensor -> CSI bridge -> capture. The bus format and the sensor frame rate must be
// set on the sub-devices BEFORE the capture format, otherwise STREAMON fails (EINVAL) as soon as the size
// differs. Measured: 640×480 (≤ 60 fps) and
// 1280×720 (30 fps, central 16:9 band of the field at double resolution) work; 1024×768,
// 1920×1080 and 2592×1944 give no picture on this parallel bus.
static bool subdevSetFormat(const std::string &node, int pad, int w, int h, int fps)
{
    const int fd = ::open(node.c_str(), O_RDWR | O_CLOEXEC);
    if (fd < 0) return false;
    v4l2_subdev_format f;
    memset(&f, 0, sizeof f);
    f.which = V4L2_SUBDEV_FORMAT_ACTIVE;
    f.pad = unsigned(pad);
    f.format.width = unsigned(w);
    f.format.height = unsigned(h);
    f.format.code = 0x2008; // MEDIA_BUS_FMT_YUYV8_2X8
    f.format.field = V4L2_FIELD_NONE;
    f.format.colorspace = V4L2_COLORSPACE_SRGB;
    bool ok = ioctl(fd, VIDIOC_SUBDEV_S_FMT, &f) == 0 && int(f.format.width) == w && int(f.format.height) == h;
    if (ok && fps > 0) {
        v4l2_subdev_frame_interval fi;
        memset(&fi, 0, sizeof fi);
        fi.pad = unsigned(pad);
        fi.interval.numerator = 1;
        fi.interval.denominator = unsigned(fps);
        ioctl(fd, VIDIOC_SUBDEV_S_FRAME_INTERVAL, &fi); // the sensor keeps the closest frame rate
    }
    ::close(fd);
    return ok;
}

static std::vector<cam::Node> videoNodes()
{
    std::vector<cam::Node> out;
    if (DIR *d = opendir("/sys/class/video4linux")) {
        while (dirent *e = readdir(d)) {
            const std::string n = e->d_name;
            if (n[0] == '.') continue;
            char name[128] = {0};
            const int fd = ::open(("/sys/class/video4linux/" + n + "/name").c_str(), O_RDONLY | O_CLOEXEC);
            if (fd < 0) continue;
            const ssize_t r = ::read(fd, name, sizeof name - 1);
            ::close(fd);
            out.push_back({n, r > 0 ? std::string(name, size_t(r)) : std::string()});
        }
        closedir(d);
    }
    return out;
}

static void findSubdevs(std::string &sensor, std::string &bridge)
{
    for (const cam::Node &v : videoNodes()) {
        if (v.node.rfind("v4l-subdev", 0) != 0) continue;
        if (v.name.find("ov5640") != std::string::npos) sensor = "/dev/" + v.node;
        else if (v.name.find("csi-bridge") != std::string::npos) bridge = "/dev/" + v.node;
    }
}

bool Camera::configurePipeline(int w, int h, int fps)
{
    std::string sensor, bridge;
    findSubdevs(sensor, bridge);
    if (sensor.empty() || bridge.empty()) return true; // no media pipeline
    const bool ok = subdevSetFormat(sensor, 0, w, h, fps) && subdevSetFormat(bridge, 0, w, h, 0) &&
                    subdevSetFormat(bridge, 1, w, h, 0);
    if (!ok) logw("camera: %dx%d pipeline refused by the sensor or the CSI bridge", w, h);
    else logi("camera: %dx%d pipeline at %d fps", w, h, fps);
    return ok;
}

int Camera::xioctl(unsigned long req, void *arg)
{
    int r;
    int tries = 3;
    do r = ioctl(fd_, req, arg);
    while (r == -1 && errno == EINTR && --tries > 0);
    return r;
}

// V4L2 buffers: ioctl numbers and structure of the 32-bit kernel (kabi.h), passed through by musl without
// rewriting. Fallback, decided at the first VIDIOC_QUERYBUF: if the kernel refuses the old number
// (ENOTTY/EINVAL: recent 32-bit kernel without CONFIG_COMPAT_32BIT_TIME), musl's time64 numbers.
int Camera::bufIoctl(int op, kabi::V4l2Buffer32 &b)
{
    static const unsigned long N32[] = {kabi::VIDIOC_QUERYBUF_32, kabi::VIDIOC_QBUF_32, kabi::VIDIOC_DQBUF_32};
    static const unsigned long NATIVE[] = {VIDIOC_QUERYBUF, VIDIOC_QBUF, VIDIOC_DQBUF};
    if (bufAbi_ != 2) {
        const int r = xioctl(N32[op], &b);
        if (r == 0 && bufAbi_ == 0) bufAbi_ = 1;
        if (r == 0 || bufAbi_ == 1 || (errno != ENOTTY && errno != EINVAL)) return r;
    }
    // Native musl number (v4l2_buffer with a 64-bit timeval): field by field conversion
    v4l2_buffer n;
    memset(&n, 0, sizeof n);
    n.index = b.index;
    n.type = b.type;
    n.bytesused = b.bytesused;
    n.flags = b.flags;
    n.field = b.field;
    n.memory = b.memory;
    n.m.offset = b.m.offset;
    n.length = b.length;
    const int r = xioctl(NATIVE[op], &n);
    if (r != 0) return r;
    if (bufAbi_ == 0) {
        bufAbi_ = 2;
        logw("camera: 32-bit VIDIOC_*BUF numbers refused, using time64 numbers");
    }
    b.index = n.index;
    b.type = n.type;
    b.bytesused = n.bytesused;
    b.flags = n.flags;
    b.field = n.field;
    b.timestamp.tv_sec = int32_t(n.timestamp.tv_sec);
    b.timestamp.tv_usec = int32_t(n.timestamp.tv_usec);
    b.sequence = n.sequence;
    b.memory = n.memory;
    b.m.offset = n.m.offset;
    b.length = n.length;
    return 0;
}

bool Camera::open(int width, int height, int fps)
{
    close();
    const std::string dev = cam::pickCapture(videoNodes());
    if (dev.empty()) {
        logw("camera: no capture device");
        return false;
    }
    const char *zc = std::getenv("AMBI_CAM_ZEROCOPY");
    zeroCopy_ = zc && *zc == '1';
    fd_ = ::open(dev.c_str(), O_RDWR | O_NONBLOCK | O_CLOEXEC);
    if (fd_ < 0) {
        logw("camera: cannot open %s (%s)", dev.c_str(), strerror(errno));
        return false;
    }
    if (!configurePipeline(width, height, fps)) {
        close();
        return false;
    }
    {
        std::string sensor, bridge;
        findSubdevs(sensor, bridge);
        if (!sensor.empty()) sensorFd_ = ::open(sensor.c_str(), O_RDWR | O_CLOEXEC);
    }
    // Input 0, then YU12 format
    v4l2_input inp;
    memset(&inp, 0, sizeof inp);
    xioctl(VIDIOC_ENUMINPUT, &inp);
    int index = 0;
    if (xioctl(VIDIOC_S_INPUT, &index) < 0) logw("camera: VIDIOC_S_INPUT (%s)", strerror(errno));

    v4l2_format fmt;
    memset(&fmt, 0, sizeof fmt);
    fmt.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    fmt.fmt.pix.width = unsigned(width);
    fmt.fmt.pix.height = unsigned(height);
    fmt.fmt.pix.pixelformat = V4L2_PIX_FMT_YUV420; // 'YU12'
    fmt.fmt.pix.field = V4L2_FIELD_NONE;
    xioctl(VIDIOC_TRY_FMT, &fmt);
    if (xioctl(VIDIOC_S_FMT, &fmt) < 0) {
        logw("camera: VIDIOC_S_FMT (%s)", strerror(errno));
        close();
        return false;
    }
    w_ = int(fmt.fmt.pix.width);
    h_ = int(fmt.fmt.pix.height);
    if (fmt.fmt.pix.pixelformat != V4L2_PIX_FMT_YUV420 || w_ < 16 || h_ < 16 || (w_ & 1) || (h_ & 1)) {
        logw("camera: format refused by the driver (%ux%u, 0x%08x)", fmt.fmt.pix.width, fmt.fmt.pix.height, fmt.fmt.pix.pixelformat);
        close();
        return false;
    }

    v4l2_requestbuffers req;
    memset(&req, 0, sizeof req);
    req.count = 4;
    req.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    req.memory = V4L2_MEMORY_MMAP;
    if (xioctl(VIDIOC_REQBUFS, &req) < 0 || req.count < 2) {
        logw("camera: VIDIOC_REQBUFS (%s)", strerror(errno));
        close();
        return false;
    }
    bufAbi_ = 0;
    for (unsigned i = 0; i < req.count; ++i) {
        kabi::V4l2Buffer32 b;
        memset(&b, 0, sizeof b);
        b.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        b.memory = V4L2_MEMORY_MMAP;
        b.index = i;
        if (bufIoctl(0, b) < 0) { logw("camera: VIDIOC_QUERYBUF (%s)", strerror(errno)); close(); return false; }
        void *p = mmap(nullptr, b.length, PROT_READ | PROT_WRITE, MAP_SHARED, fd_, b.m.offset);
        if (p == MAP_FAILED) { logw("camera: mmap (%s)", strerror(errno)); close(); return false; }
        bufs_.push_back(Buf{p, b.length});
        if (bufIoctl(1, b) < 0) { logw("camera: VIDIOC_QBUF (%s)", strerror(errno)); close(); return false; }
    }
    // With a single spare buffer, keeping a picture would block capture: copying is mandatory
    if (bufs_.size() < 3) zeroCopy_ = false;
    v4l2_buf_type type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    if (xioctl(VIDIOC_STREAMON, &type) < 0) {
        logw("camera: VIDIOC_STREAMON (%s)", strerror(errno));
        close();
        return false;
    }
    counters_ = Counters();
    lastSeq_ = -1;
    clock_ = 0;
    logi("camera: %s open at %dx%d YU12, %d fps requested, %u buffers, %s", dev.c_str(), w_, h_, fps,
         unsigned(bufs_.size()), zeroCopy_ ? "reading buffers directly" : "copying pictures");
    return true;
}

void Camera::close()
{
    std::lock_guard<std::recursive_mutex> l(ctlM_);
    emaxCache_ = expoSet_ = gainSet_ = satSet_ = -1;
    if (fd_ < 0) return;
    v4l2_buf_type type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    xioctl(VIDIOC_STREAMOFF, &type);
    for (const Buf &b : bufs_) munmap(b.start, b.len);
    bufs_.clear();
    held_ = -1;
    ::close(fd_);
    fd_ = -1;
    if (sensorFd_ >= 0) ::close(sensorFd_);
    sensorFd_ = -1;
}

bool Camera::setCtrl(unsigned id, int value)
{
    v4l2_control c{id, value};
    if (ioctl(sensorFd_, VIDIOC_S_CTRL, &c) == 0) return true;
    logw("camera: control 0x%08x = %d refused (%s)", id, value, strerror(errno));
    return false;
}

// Base exposure (‰ of the frame; default 887): 7 cycles of the colour wheel of a 240 Hz DLP projector (29.2 ms),
// not the whole frame (32.7 ms = 7.8 cycles). Measured (white screen): the rolling-shutter colour bands go
// through a minimum every ~95 lines (4.2 ms) — 470, 560, 660 — and 660 lines out of 744 halves them compared
// with 740. A proportion of the frame: also valid at 640×480 (same frame rate).
int Camera::baseExposure()
{
    if (emaxCache_ < 0) emaxCache_ = ctrlMax(V4L2_CID_EXPOSURE);
    const int emax = emaxCache_;
    return emax > 0 ? std::max(1, std::min(emax, int(std::lround((emax + 4) * expoPermille_ / 1000.0)))) : emax;
}

void Camera::setExposurePermille(int p)
{
    std::lock_guard<std::recursive_mutex> l(ctlM_);
    p = std::max(50, std::min(1000, p));
    if (p == expoPermille_) return;
    expoPermille_ = p;
    if (sensorFd_ >= 0 && lastGain_ >= 0) setGain(lastGain_); // re-applies exposure (and gain)
}

int Camera::ctrlMax(unsigned id)
{
    v4l2_queryctrl q;
    memset(&q, 0, sizeof q);
    q.id = id;
    return ioctl(sensorFd_, VIDIOC_QUERYCTRL, &q) == 0 ? q.maximum : -1;
}

void Camera::requeue(unsigned index)
{
    kabi::V4l2Buffer32 b;
    memset(&b, 0, sizeof b);
    b.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    b.memory = V4L2_MEMORY_MMAP;
    b.index = index;
    if (bufIoctl(1, b) < 0) logw("camera: VIDIOC_QBUF %u (%s)", index, strerror(errno));
}

bool Camera::dequeue(kabi::V4l2Buffer32 &b)
{
    memset(&b, 0, sizeof b);
    b.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    b.memory = V4L2_MEMORY_MMAP;
    return bufIoctl(2, b) == 0; // non-blocking descriptor: EAGAIN if nothing is ready
}

bool Camera::grab(cv::Mat &i420, int timeoutMs, FrameInfo *info, bool full)
{
    if (fd_ < 0) return false;
    // Zero-copy mode: the picture returned by the previous grab is no longer used
    if (held_ >= 0) {
        requeue(unsigned(held_));
        held_ = -1;
    }
    // Picture already ready: no wait (one system call less). Otherwise poll() until the next one,
    // then try again.
    kabi::V4l2Buffer32 b;
    if (!dequeue(b)) {
        if (errno != EAGAIN) return false;
        pollfd p{fd_, POLLIN, 0};
        if (::poll(&p, 1, std::max(0, timeoutMs)) <= 0 || !(p.revents & POLLIN)) return false; // timeout, EINTR or error
        if (!dequeue(b)) return false;
    }
    auto account = [this](const kabi::V4l2Buffer32 &x) {
        ++counters_.frames;
        if (lastSeq_ >= 0 && int64_t(x.sequence) > lastSeq_ + 1) counters_.lost += uint64_t(int64_t(x.sequence) - lastSeq_ - 1);
        lastSeq_ = int64_t(x.sequence);
    };
    account(b);
    // Drain the queue: as long as a more recent picture is ready, return the previous one to the driver
    int skipped = 0;
    for (size_t guard = 0; guard < bufs_.size(); ++guard) {
        kabi::V4l2Buffer32 n;
        if (!dequeue(n)) break; // EAGAIN: nothing pending any more
        account(n);
        requeue(b.index);
        b = n;
        ++skipped;
    }
    counters_.skipped += unsigned(skipped);

    // Picture age: the driver timestamps either in monotonic or in real time (no
    // V4L2_BUF_FLAG_TIMESTAMP_* flag on some drivers); the clock giving a plausible age is kept
    // (a single clock read per picture once it is known).
    int64_t age = -1;
    const int64_t ts = int64_t(b.timestamp.tv_sec) * 1000000 + b.timestamp.tv_usec;
    if (ts > 0 && clock_ >= 0) {
        if (clock_ == 0) {
            const int64_t am = clockUs(CLOCK_MONOTONIC) - ts, ar = clockUs(CLOCK_REALTIME) - ts;
            const bool okM = am >= 0 && am < 2000000, okR = ar >= 0 && ar < 2000000;
            clock_ = okM ? 1 : okR ? 2 : 0;
            if (clock_) logd("camera: picture timestamps in %s time", clock_ == 1 ? "monotonic" : "real");
            else if (counters_.frames > 30) { clock_ = -1; logd("camera: picture timestamps unusable"); }
        }
        if (clock_ > 0) {
            const int64_t a = clockUs(clock_ == 1 ? CLOCK_MONOTONIC : CLOCK_REALTIME) - ts;
            if (a >= 0 && a < 2000000) age = a;
        }
    }

    const size_t need = size_t(w_) * size_t(h_) * 3 / 2;
    if (b.index >= bufs_.size() || bufs_[b.index].len < need) {
        requeue(b.index);
        return false;
    }
    int64_t copyUs = 0;
    bool partial = false;
    if (zeroCopy_) {
        i420 = cv::Mat(h_ * 3 / 2, w_, CV_8UC1, bufs_[b.index].start);
        held_ = int(b.index);
    } else {
        // Sequential read of the buffer (fast even uncached) of the useful zones only, then it is
        // returned to the driver
        const int64_t t0 = clockUs(CLOCK_MONOTONIC);
        copy_.create(h_ * 3 / 2, w_, CV_8UC1); // no effect (no allocation) once created
        const uint8_t *src = static_cast<const uint8_t *>(bufs_[b.index].start);
        partial = !full && spans_.size() == size_t(h_);
        if (partial) copySpans(src, copy_.data, w_, h_, spans_);
        else memcpy(copy_.data, src, need);
        copyUs = clockUs(CLOCK_MONOTONIC) - t0;
        requeue(b.index);
        i420 = copy_;
    }
    if (info) {
        info->ageUs = age;
        info->copyUs = copyUs;
        info->partial = partial;
        info->sequence = b.sequence;
        info->skipped = skipped;
    }
    return true;
}

void Camera::initSensor()
{
    if (sensorFd_ < 0) {
        logw("camera: ov5640 sub-device not found, sensor left in automatic mode");
        return;
    }
    // Everything MANUAL (otherwise auto-exposure fights the imposed gain: measured, dark grey 176/255 at gain 5
    // and 189 at gain 250). Exposure locked to the projector colour wheel (baseExposure).
    // Saturation 40 until the camera calibration measures it (calauto::pickSaturation): the original's 0x65 crushed
    // mid colours under laser light (orange pattern seen as 222/0/0, still 161/7/0 at 64; 165/50/24 at 40).
    setCtrl(V4L2_CID_EXPOSURE_AUTO, V4L2_EXPOSURE_MANUAL);
    setCtrl(V4L2_CID_AUTOGAIN, 0);
    setCtrl(V4L2_CID_AUTO_WHITE_BALANCE, 0);
    // V4L2 only calls the driver when a control's value CHANGES, and the controls outlive the program while the
    // sensor's registers do not (stream start, previous mode): after a restart the driver said exposure 740 but
    // the sensor exposed a fraction of the wheel period (screen in red/green/blue bands, colour wheel on the
    // LEDs). Each value is therefore written through a different one first, so it really reaches the sensor.
    auto force = [this](unsigned id, int v) { setCtrl(id, v > 1 ? v - 1 : v + 1); setCtrl(id, v); };
    const int emax = baseExposure();
    if (emax > 0) force(V4L2_CID_EXPOSURE, emax);
    force(V4L2_CID_ANALOGUE_GAIN, 16);
    force(V4L2_CID_RED_BALANCE, 1569);
    force(V4L2_CID_BLUE_BALANCE, 1483);
    force(V4L2_CID_SATURATION, 40);
    satSet_ = 40;
    expoSet_ = gainSet_ = -1;
    setAwb(0x32A, 0x203, 0x248);
    setGain(100);
    logi("camera: manual settings through V4L2 controls (exposure %d lines)", emax);
}

void Camera::setGain(int g)
{
    std::lock_guard<std::recursive_mutex> l(ctlM_);
    lastGain_ = g;
    if (sensorFd_ < 0) return;
    g = std::max(0, std::min(1023, g)); // 10 bits
    // The sensor does not go below ×1 (gain 16: measured, 0 and 16 give the same picture). Below that, the
    // exposure time is shortened in the same proportion: 0..16 darkens further (0 = 1 line, almost black), for
    // a very bright screen. Locked to the projector wheel (n periods), it is shortened by whole periods (k/n,
    // at least one): 655 lines out of 740 (gain 14) put the wheel's colour bands back on the LEDs.
    const int emax = std::max(1, baseExposure());
    int expo = g >= 16 ? emax : std::max(1, emax * g / 16);
    if (g < 16 && wheelPeriods_ > 0) {
        const int k = std::max(1, wheelPeriods_ * g / 16);
        expo = std::max(1, int(std::lround(double(emax) * k / wheelPeriods_)));
    }
    const int ag = std::max(g, 16);
    if (expo != expoSet_ && setCtrl(V4L2_CID_EXPOSURE, expo)) expoSet_ = expo;
    if (ag != gainSet_ && setCtrl(V4L2_CID_ANALOGUE_GAIN, ag)) gainSet_ = ag;
}

void Camera::setWheelPeriods(int n)
{
    std::lock_guard<std::recursive_mutex> l(ctlM_);
    n = std::max(0, n);
    if (n == wheelPeriods_) return;
    wheelPeriods_ = n;
    if (sensorFd_ >= 0 && lastGain_ >= 0) setGain(lastGain_);
}

void Camera::setSaturation(int s)
{
    std::lock_guard<std::recursive_mutex> l(ctlM_);
    if (sensorFd_ < 0) return;
    s = std::max(0, std::min(255, s));
    if (s != satSet_ && setCtrl(V4L2_CID_SATURATION, s)) satSet_ = s;
}

void Camera::setAwb(int r, int g, int b)
{
    if (sensorFd_ < 0) return;
    r = std::max(0, std::min(0xFFF, r));
    g = std::max(1, std::min(0xFFF, g));
    b = std::max(0, std::min(0xFFF, b));
    // The driver only sets R and B (G stays at 1.0). The reference values (0x32A, 0x203, 0x248) do NOT give a
    // neutral white with this driver; neutral MEASURED on a bright screen: R 1569, B 1483 (on 30 % grey 1687 /
    // 1575: the response to the gains is not proportional, and that setting reddened white). Calibration gains
    // (difference to the reference values) apply proportionally around this neutral point.
    const double gg = g / double(0x203);
    setCtrl(V4L2_CID_RED_BALANCE, std::min(0xFFF, int(std::lround(1569.0 * (r / double(0x32A)) / gg))));
    setCtrl(V4L2_CID_BLUE_BALANCE, std::min(0xFFF, int(std::lround(1483.0 * (b / double(0x248)) / gg))));
}
