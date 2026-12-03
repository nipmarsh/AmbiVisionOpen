// Infrared receiver of the device (sunxi-ir driver, pin PL11): Linux input device named "sunxi-ir".
// Each key press produces a code (EV_KEY event). Events are read directly when permissions allow it,
// otherwise through "sudo evtest /dev/input/eventN".
#pragma once
#include "core/loop.h"
#include "core/process.h"
#include <cstdint>
#include <functional>
#include <memory>
#include <string>

class IrReceiver {
public:
    explicit IrReceiver(core::Loop *loop = nullptr);
    ~IrReceiver();
    IrReceiver(const IrReceiver &) = delete;
    IrReceiver &operator=(const IrReceiver &) = delete;
    bool start() { return open(); } // on failure or loss of the device: new attempt every 30 s
    void onCode(std::function<void(int)> f) { code_ = std::move(f); }

private:
    void readEvents();
    void readEvtest(const char *d, size_t n);
    void deliver(int c);
    bool open();
    void closeDevice();
    void retryLater();
    core::Loop *loop_;
    core::Timer retry_;
    bool warned_ = false;
    int fd_ = -1;
    core::proc::Handle evtest_;
    std::string pending_;
    int lastCode_ = -1;
    int64_t last_ = -1;         // last code received (monotonic clock, ms; -1 = never)
    std::function<void(int)> code_;
    std::shared_ptr<bool> alive_ = std::make_shared<bool>(true);
};
