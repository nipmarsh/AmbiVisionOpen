#include "ir.h"
#include "kabi.h"
#include "log.h"
#include "system.h"
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <linux/input.h>
#include <sys/epoll.h>
#include <unistd.h>

IrReceiver::IrReceiver(core::Loop *loop) : loop_(loop ? loop : core::Loop::current()), retry_(loop_)
{
    retry_.setSingleShot(true);
    retry_.setInterval(30000);
    retry_.setCallback([this]() { open(); });
}

IrReceiver::~IrReceiver()
{
    *alive_ = false;
    retry_.stop();
    if (evtest_) evtest_->kill();
    closeDevice();
}

void IrReceiver::retryLater()
{
    if (!retry_.isActive()) retry_.start();
}

void IrReceiver::closeDevice()
{
    if (fd_ >= 0) {
        loop_->unwatch(fd_);
        ::close(fd_);
    }
    fd_ = -1;
}

bool IrReceiver::open()
{
    if (fd_ >= 0 || (evtest_ && !evtest_->finished())) return true;
    // Look for the "sunxi-ir" device in /sys/class/input
    std::string dev;
    if (DIR *d = ::opendir("/sys/class/input")) {
        while (dirent *e = ::readdir(d)) {
            if (std::strncmp(e->d_name, "event", 5) != 0) continue;
            std::string name;
            if (sys::readFile(std::string("/sys/class/input/") + e->d_name + "/device/name", name, 256) && sys::trim(name) == "sunxi-ir") {
                dev = std::string("/dev/input/") + e->d_name;
                break;
            }
        }
        ::closedir(d);
    }
    if (dev.empty()) {
        if (!warned_) logw("IR: sunxi-ir receiver not found (new attempt every 30 s)");
        warned_ = true;
        retryLater();
        return false;
    }
    warned_ = false;
    fd_ = ::open(dev.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (fd_ >= 0) {
        loop_->watch(fd_, EPOLLIN, [this](uint32_t) { readEvents(); });
        logi("IR: %s", dev.c_str());
        return true;
    }
    // No permission: go through evtest
    logi("IR: %s unreadable (%s), using sudo evtest", dev.c_str(), std::strerror(errno));
    pending_.clear();
    core::proc::Options o;
    o.timeoutMs = 0; // runs as long as the device exists
    o.onOutput = [this](const char *d, size_t n) { readEvtest(d, n); };
    std::weak_ptr<bool> alive = alive_;
    evtest_ = core::proc::run(loop_, {"sudo", "-n", "/usr/bin/evtest", dev}, o, [this, alive](const core::proc::Result &r) {
        const auto a = alive.lock();
        if (!a || !*a) return;
        // evtest stopped (device lost, sudo refused...): new attempt later
        if (!r.started) logw("IR: cannot start evtest, new attempt in 30 s");
        retryLater();
    });
    return true;
}

void IrReceiver::deliver(int c)
{
    // A remote repeats the code while the key is held: one press every 300 ms at most
    const int64_t now = core::nowMs();
    const bool repeat = c == lastCode_ && last_ >= 0 && now - last_ <= 300;
    last_ = now;
    if (repeat) return;
    lastCode_ = c;
    if (code_) code_(c);
}

void IrReceiver::readEvents()
{
    // 32-bit kernel layout (16 bytes), independent of the headers and of the libc time_t (see kabi.h)
    kabi::InputEvent32 ev[16];
    for (;;) {
        const ssize_t n = ::read(fd_, ev, sizeof ev);
        if (n < 0 && (errno == EAGAIN || errno == EINTR)) return;
        if (n <= 0) {
            // Device gone (ENODEV): without closing, epoll would fire in a loop (100 % CPU). Closed, then a
            // new attempt later.
            logw("IR: read failed (%s), reopening in 30 s", n < 0 ? std::strerror(errno) : "end of file");
            closeDevice();
            retryLater();
            return;
        }
        for (size_t i = 0; i < size_t(n) / sizeof(kabi::InputEvent32); ++i)
            if (ev[i].type == EV_KEY && ev[i].value == 1 && ev[i].code != 0) deliver(ev[i].code);
    }
}

// evtest line: "Event: time ..., type 1 (EV_KEY), code 28 (KEY_ENTER), value 1"
static bool parseEvtestLine(const char *p, size_t n, int &code)
{
    const std::string line(p, n);
    const size_t t = line.find("type 1 (EV_KEY), code ");
    if (t == std::string::npos) return false;
    const char *c = line.c_str() + t + 23;
    if (*c < '0' || *c > '9') return false;
    char *end = nullptr;
    const long v = std::strtol(c, &end, 10);
    if (line.find("value 1", size_t(end - line.c_str())) == std::string::npos) return false;
    code = int(v);
    return true;
}

void IrReceiver::readEvtest(const char *d, size_t n)
{
    pending_.append(d, n);
    if (pending_.size() > 64 * 1024) pending_.clear(); // output without a newline: ignored
    size_t from = 0;
    for (size_t nl; (nl = pending_.find('\n', from)) != std::string::npos; from = nl + 1) {
        int c;
        if (parseEvtestLine(pending_.data() + from, nl - from, c)) deliver(c);
    }
    pending_.erase(0, from); // a single erase per read
}
