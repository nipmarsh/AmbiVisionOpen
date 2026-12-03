// Thread with a bounded wait: run() is executed in a std::thread; wait(ms) waits for its end for at most `ms`
// milliseconds.
//
// A thread that refuses to stop (documented choice): a live thread must NEVER outlive the object it uses
// (detaching it would let it write into freed memory and into descriptors closed then reassigned: e.g.
// MagicLink blocked more than 3 s in the RFCOMM open() of a Bluetooth connection). The owner therefore calls
// stopWait(ms, name): if the thread has not finished in time, the "stuck thread" handler is called and DOES
// NOT RETURN. The program's handler (main.cpp) logs, flushes the log (settings are already saved: App::~App
// starts with saveNow) then ends the process with _exit(0), without running any destructor (no memory freed
// under the stuck thread). Default (tests): message on stderr and _exit(1).
// ~Thread applies the same rule to a thread still alive (safety net: the derived class should have waited
// for its thread in ITS destructor, before its members are destroyed).
#pragma once
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <mutex>
#include <thread>
#include <unistd.h>

namespace core {

class Thread {
public:
    using StuckHandler = void (*)(const char *name);

    Thread() = default;
    virtual ~Thread()
    {
        if (t_.joinable()) {
            if (wait(0)) return;
            stuck("thread (destructor)");
        }
    }
    Thread(const Thread &) = delete;
    Thread &operator=(const Thread &) = delete;

    // Program-wide "stuck thread" handler (must not return); nullptr: the default one
    static void setStuckHandler(StuckHandler h) { handler() = h; }
    // Called when a thread does not stop: never returns
    [[noreturn]] static void stuck(const char *name)
    {
        if (StuckHandler h = handler()) h(name);
        std::fprintf(stderr, "thread \"%s\" stuck: terminating the process\n", name);
        std::fflush(stderr);
        ::_exit(1);
    }

    void start()
    {
        if (t_.joinable()) wait(-1);
        {
            std::lock_guard<std::mutex> l(m_);
            running_ = true;
        }
        t_ = std::thread([this]() {
            run();
            std::lock_guard<std::mutex> l(m_);
            running_ = false;
            cv_.notify_all();
        });
    }
    // Waits for the end of the thread: ms < 0 without limit. True if finished (or never started).
    bool wait(int ms)
    {
        if (!t_.joinable()) return true;
        if (t_.get_id() == std::this_thread::get_id()) return false;
        {
            std::unique_lock<std::mutex> l(m_);
            if (ms < 0) cv_.wait(l, [this]() { return !running_; });
            else if (!cv_.wait_for(l, std::chrono::milliseconds(ms), [this]() { return !running_; })) return false;
        }
        t_.join();
        return true;
    }
    // Bounded wait before destruction: thread finished, or stuck(name) (the process ends)
    void stopWait(int ms, const char *name)
    {
        if (!wait(ms)) stuck(name);
    }
    bool isRunning() const
    {
        std::lock_guard<std::mutex> l(m_);
        return running_;
    }

protected:
    virtual void run() = 0;

private:
    static StuckHandler &handler()
    {
        static StuckHandler h = nullptr;
        return h;
    }
    std::thread t_;
    mutable std::mutex m_;
    std::condition_variable cv_;
    bool running_ = false;
};

} // namespace core
