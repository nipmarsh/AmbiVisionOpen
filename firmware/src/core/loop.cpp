#include "loop.h"
#include <cerrno>
#include <csignal>
#include <cstring>
#include <fcntl.h>
#include <sys/epoll.h>
#include <sys/eventfd.h>
#include <sys/signalfd.h>
#include <unistd.h>

namespace core {

static thread_local Loop *t_current = nullptr;
// Reserved ids in epoll_event.data.u64 (watches start at 1)
constexpr uint64_t ID_EVENTFD = UINT64_MAX;
constexpr uint64_t ID_SIGNALFD = UINT64_MAX - 1;

bool setNonBlocking(int fd)
{
    const int fl = fcntl(fd, F_GETFL);
    if (fl < 0 || fcntl(fd, F_SETFL, fl | O_NONBLOCK) < 0) return false;
    return fcntl(fd, F_SETFD, FD_CLOEXEC) == 0;
}

bool LoopRef::post(std::function<void()> f)
{
    {
        std::lock_guard<std::mutex> g(m_);
        if (loop_) {
            loop_->post(std::move(f)); // under the lock: ~Loop waits for this call to end
            return true;
        }
    }
    return false; // f (and what it captures) is destroyed here, outside the lock
}

Loop::Loop() : ref_(std::make_shared<LoopRef>())
{
    ref_->loop_ = this;
    epfd_ = epoll_create1(EPOLL_CLOEXEC);
    evfd_ = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    epoll_event ev{};
    ev.events = EPOLLIN;
    ev.data.u64 = ID_EVENTFD;
    epoll_ctl(epfd_, EPOLL_CTL_ADD, evfd_, &ev);
    if (!t_current) t_current = this;
}

Loop::~Loop()
{
    {
        std::lock_guard<std::mutex> g(ref_->m_);
        ref_->loop_ = nullptr; // no more post() from an external thread through ref()
    }
    // Callbacks still pending: destroyed while the loop is intact (their captures may call cancel()/unwatch()
    // on this loop while being destroyed: on already emptied containers, no effect). Several rounds: a
    // destruction may add more.
    for (int i = 0; i < 8 && (!timers_.empty() || !watches_.empty() || !posted_.empty()); ++i) {
        auto t = std::move(timers_);
        timers_.clear();
        auto w = std::move(watches_);
        watches_.clear();
        fdToId_.clear();
        std::vector<std::function<void()>> p;
        {
            std::lock_guard<std::mutex> g(postMutex_);
            p.swap(posted_);
        }
    }
    if (t_current == this) t_current = nullptr;
    if (sigfd_ >= 0) close(sigfd_);
    close(evfd_);
    close(epfd_);
}

Loop *Loop::current() { return t_current; }

bool Loop::watch(int fd, uint32_t events, FdCallback cb)
{
    unwatch(fd);
    const uint64_t id = nextWatchId_++;
    epoll_event ev{};
    ev.events = events;
    ev.data.u64 = id;
    if (epoll_ctl(epfd_, EPOLL_CTL_ADD, fd, &ev) != 0) return false;
    fdToId_[fd] = id;
    watches_[id] = std::make_shared<Watch>(Watch{fd, std::move(cb)});
    return true;
}

bool Loop::modify(int fd, uint32_t events)
{
    const auto it = fdToId_.find(fd);
    if (it == fdToId_.end()) return false;
    epoll_event ev{};
    ev.events = events;
    ev.data.u64 = it->second;
    return epoll_ctl(epfd_, EPOLL_CTL_MOD, fd, &ev) == 0;
}

void Loop::unwatch(int fd)
{
    const auto it = fdToId_.find(fd);
    if (it == fdToId_.end()) return;
    epoll_ctl(epfd_, EPOLL_CTL_DEL, fd, nullptr); // fails harmlessly if the fd is already closed
    watches_.erase(it->second); // an event already received for this id will be ignored
    fdToId_.erase(it);
}

Loop::TimerId Loop::addTimer(int ms, int period, std::function<void()> f)
{
    const TimerId id = nextTimer_++;
    const int64_t due = nowMs() + (ms < 0 ? 0 : ms);
    timers_.emplace(id, TimerEntry{std::move(f), period, due});
    heap_.emplace(due, id);
    return id;
}

Loop::TimerId Loop::after(int ms, std::function<void()> f) { return addTimer(ms, 0, std::move(f)); }
Loop::TimerId Loop::every(int ms, std::function<void()> f) { return addTimer(ms, ms < 1 ? 1 : ms, std::move(f)); }
void Loop::cancel(TimerId id) { timers_.erase(id); } // the heap entry becomes orphaned (ignored)
bool Loop::pending(TimerId id) const { return timers_.count(id) != 0; }

void Loop::post(std::function<void()> f)
{
    {
        std::lock_guard<std::mutex> g(postMutex_);
        posted_.push_back(std::move(f));
    }
    const uint64_t one = 1;
    ssize_t r = write(evfd_, &one, sizeof one);
    (void)r;
}

void Loop::quit(int code)
{
    post([this, code]() {
        quit_ = true;
        exitCode_ = code;
    });
}

void Loop::blockSignals(std::initializer_list<int> sigs)
{
    sigset_t set;
    sigemptyset(&set);
    for (int s : sigs) sigaddset(&set, s);
    pthread_sigmask(SIG_BLOCK, &set, nullptr);
}

bool Loop::onSignal(int sig, std::function<void()> f)
{
    signals_[sig] = std::move(f);
    sigset_t set;
    sigemptyset(&set);
    for (const auto &s : signals_) sigaddset(&set, s.first);
    pthread_sigmask(SIG_BLOCK, &set, nullptr);
    const bool fresh = sigfd_ < 0;
    sigfd_ = signalfd(sigfd_, &set, SFD_NONBLOCK | SFD_CLOEXEC);
    if (sigfd_ < 0) return false;
    if (fresh) {
        epoll_event ev{};
        ev.events = EPOLLIN;
        ev.data.u64 = ID_SIGNALFD;
        epoll_ctl(epfd_, EPOLL_CTL_ADD, sigfd_, &ev);
    }
    return true;
}

void Loop::readSignals()
{
    signalfd_siginfo si;
    while (read(sigfd_, &si, sizeof si) == ssize_t(sizeof si)) {
        const auto it = signals_.find(int(si.ssi_signo));
        if (it != signals_.end()) {
            auto f = it->second;
            f();
        }
    }
}

int Loop::nextTimeout(int maxWaitMs) const
{
    {
        std::lock_guard<std::mutex> g(const_cast<std::mutex &>(postMutex_));
        if (!posted_.empty()) return 0;
    }
    if (heap_.empty()) return maxWaitMs;
    const int64_t d = heap_.top().first - nowMs();
    const int t = d <= 0 ? 0 : d > INT32_MAX ? INT32_MAX : int(d);
    return maxWaitMs < 0 ? t : std::min(t, maxWaitMs);
}

void Loop::runTimers()
{
    const int64_t now = nowMs();
    // Only entries due right now: a timer re-armed at 0 ms does not loop here
    std::vector<TimerId> due;
    while (!heap_.empty() && heap_.top().first <= now) {
        const Due d = heap_.top();
        heap_.pop();
        const auto it = timers_.find(d.second);
        if (it == timers_.end() || it->second.due != d.first) continue; // cancelled or re-armed
        due.push_back(d.second);
    }
    for (TimerId id : due) {
        const auto it = timers_.find(id);
        if (it == timers_.end()) continue; // cancelled by a previous callback
        if (it->second.periodMs > 0) {
            // Periodic: next deadline on the grid, missed rounds are not caught up
            TimerEntry &e = it->second;
            e.due += e.periodMs;
            if (e.due <= now) e.due = now + e.periodMs;
            heap_.emplace(e.due, id);
            auto f = e.f; // copy: the callback may cancel its own timer
            f();
        } else {
            auto f = std::move(it->second.f);
            timers_.erase(it);
            f();
        }
        if (quit_) return;
    }
}

void Loop::runPosted()
{
    std::vector<std::function<void()>> todo;
    {
        std::lock_guard<std::mutex> g(postMutex_);
        todo.swap(posted_);
    }
    for (auto &f : todo) f();
}

bool Loop::processOnce(int maxWaitMs)
{
    Loop *prev = t_current;
    t_current = this;
    epoll_event evs[32];
    const int n = epoll_wait(epfd_, evs, 32, nextTimeout(maxWaitMs));
    for (int i = 0; i < n && !quit_; ++i) {
        const uint64_t id = evs[i].data.u64;
        if (id == ID_EVENTFD) {
            uint64_t v;
            ssize_t r = read(evfd_, &v, sizeof v);
            (void)r;
            continue;
        }
        if (id == ID_SIGNALFD) { readSignals(); continue; }
        const auto it = watches_.find(id);
        if (it == watches_.end()) continue;
        const std::shared_ptr<Watch> w = it->second; // survives an unwatch during the callback
        w->cb(evs[i].events);
    }
    if (!quit_) runPosted();
    if (!quit_) runTimers();
    t_current = prev;
    return !quit_;
}

int Loop::run()
{
    quit_ = false;
    while (processOnce(-1)) {
    }
    return exitCode_;
}

// ---------- Timer ----------
void Timer::start(int ms)
{
    stop();
    ms_ = ms;
    Loop *l = loop();
    if (!l) return;
    loop_ = l;
    if (single_) {
        id_ = l->after(ms, [this]() {
            id_ = 0;
            if (cb_) cb_();
        });
    } else {
        id_ = l->every(ms, [this]() { if (cb_) cb_(); });
    }
}

void Timer::stop()
{
    if (id_ && loop_) loop_->cancel(id_);
    id_ = 0;
}

bool Timer::isActive() const { return id_ && loop_ && loop_->pending(id_); }

} // namespace core
