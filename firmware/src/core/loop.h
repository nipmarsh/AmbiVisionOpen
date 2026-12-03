// Event loop: epoll + monotonic timers + cross-thread call queue.
//
//  - watch(fd, events, callback): callback(epoll events) when the fd is ready (level-triggered);
//  - after/every: timers on steady_clock (immune to clock changes); Timer = RAII;
//  - post(f): from any thread, f runs in the loop thread (eventfd);
//  - onSignal(SIGTERM, f): signal received through signalfd (block the signal in every thread: blockSignals
//    before creating any thread).
// At most one loop per thread; Loop::current() finds it. Linux only (epoll, eventfd, signalfd).
#pragma once
#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <queue>
#include <unordered_map>
#include <vector>

namespace core {

using Clock = std::chrono::steady_clock;
inline int64_t nowMs()
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now().time_since_epoch()).count();
}

class Loop;

// Shared reference to a loop, for a thread that may outlive it (detached DNS resolution thread...): post()
// does nothing once the loop is destroyed (~Loop invalidates it under the lock).
class LoopRef {
public:
    // True if f was handed to the loop; otherwise f is destroyed in the calling thread
    bool post(std::function<void()> f);

private:
    friend class Loop;
    std::mutex m_;
    Loop *loop_ = nullptr;
};

class Loop {
public:
    using FdCallback = std::function<void(uint32_t events)>;
    using TimerId = uint64_t;

    Loop();
    ~Loop();
    Loop(const Loop &) = delete;
    Loop &operator=(const Loop &) = delete;

    static Loop *current(); // loop of the calling thread (nullptr if none)

    // Descriptor watching (EPOLLIN, EPOLLOUT...). One callback per fd.
    bool watch(int fd, uint32_t events, FdCallback cb);
    bool modify(int fd, uint32_t events);
    void unwatch(int fd); // safe from a callback, including the one of the same fd

    // Timers: after `ms`, or every `ms` (first time after `ms`)
    TimerId after(int ms, std::function<void()> f);
    TimerId every(int ms, std::function<void()> f);
    void cancel(TimerId id); // no effect if already elapsed or unknown
    bool pending(TimerId id) const;

    // Deferred call in the loop thread; safe from any thread (not from a signal handler) as long as the loop
    // exists. A thread that may outlive the loop: use ref().
    void post(std::function<void()> f);
    std::shared_ptr<LoopRef> ref() const { return ref_; }

    // POSIX signal received in the loop (signalfd). The signal is blocked in the calling thread.
    bool onSignal(int sig, std::function<void()> f);
    // Call in main() before creating threads: blocks these signals for the whole process
    static void blockSignals(std::initializer_list<int> sigs);

    int run();                  // until quit(); returns the quit code
    void quit(int code = 0);    // safe from any thread
    bool processOnce(int maxWaitMs); // one iteration (tests); false if quit() was requested

private:
    struct Watch { int fd; FdCallback cb; };
    struct TimerEntry { std::function<void()> f; int periodMs; int64_t due; };
    int epfd_ = -1, evfd_ = -1, sigfd_ = -1;
    uint64_t nextWatchId_ = 1;
    std::unordered_map<int, uint64_t> fdToId_;
    std::unordered_map<uint64_t, std::shared_ptr<Watch>> watches_;
    TimerId nextTimer_ = 1;
    std::unordered_map<TimerId, TimerEntry> timers_;
    using Due = std::pair<int64_t, TimerId>;
    std::priority_queue<Due, std::vector<Due>, std::greater<Due>> heap_;
    std::mutex postMutex_;
    std::vector<std::function<void()>> posted_;
    std::map<int, std::function<void()>> signals_;
    bool quit_ = false;
    int exitCode_ = 0;
    std::shared_ptr<LoopRef> ref_;

    TimerId addTimer(int ms, int period, std::function<void()> f);
    int nextTimeout(int maxWaitMs) const;
    void runTimers();
    void runPosted();
    void readSignals();
};

// Re-armable timer (member of an object): stopped on destruction
class Timer {
public:
    explicit Timer(Loop *loop = nullptr) : loop_(loop) {}
    ~Timer() { stop(); }
    Timer(const Timer &) = delete;
    Timer &operator=(const Timer &) = delete;
    void setLoop(Loop *l) { stop(); loop_ = l; }
    void setCallback(std::function<void()> f) { cb_ = std::move(f); }
    void setInterval(int ms) { ms_ = ms; }
    void setSingleShot(bool s) { single_ = s; }
    int interval() const { return ms_; }
    void start(int ms);
    void start() { start(ms_); }
    void stop();
    bool isActive() const;

private:
    Loop *loop_;
    Loop::TimerId id_ = 0;
    std::function<void()> cb_;
    int ms_ = 0;
    bool single_ = false;
    Loop *loop() const { return loop_ ? loop_ : Loop::current(); }
};

// Non-blocking + close-on-exec
bool setNonBlocking(int fd);

} // namespace core
