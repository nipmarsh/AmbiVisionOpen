#include "process.h"
#include <cerrno>
#include <csignal>
#include <cstring>
#include <fcntl.h>
#include <memory>
#include <poll.h>
#include <spawn.h>
#include <sys/epoll.h>
#include <sys/wait.h>
#include <unistd.h>

extern char **environ;

namespace core::proc {

namespace {

struct Spawned {
    pid_t pid = -1;
    int out = -1; // read end of the child's output
    int in = -1;  // write end of the child's input
};

// Starts argv with stdout (and stderr) in a pipe; signal mask and handlers reset in the child (the loop
// blocks SIGTERM... for signalfd: the child must not inherit that)
Spawned spawn(const std::vector<std::string> &argv, bool withInput, bool mergeStderr)
{
    Spawned s;
    if (argv.empty()) return s;
    int po[2], pi[2] = {-1, -1};
    if (pipe2(po, O_CLOEXEC) != 0) return s;
    if (withInput && pipe2(pi, O_CLOEXEC) != 0) {
        close(po[0]);
        close(po[1]);
        return s;
    }
    posix_spawn_file_actions_t fa;
    posix_spawn_file_actions_init(&fa);
    if (withInput) posix_spawn_file_actions_adddup2(&fa, pi[0], 0);
    else posix_spawn_file_actions_addopen(&fa, 0, "/dev/null", O_RDONLY, 0);
    posix_spawn_file_actions_adddup2(&fa, po[1], 1);
    if (mergeStderr) posix_spawn_file_actions_adddup2(&fa, po[1], 2);
    else posix_spawn_file_actions_addopen(&fa, 2, "/dev/null", O_WRONLY, 0);
    posix_spawnattr_t at;
    posix_spawnattr_init(&at);
    sigset_t none, all;
    sigemptyset(&none);
    sigfillset(&all);
    posix_spawnattr_setsigmask(&at, &none);
    posix_spawnattr_setsigdefault(&at, &all);
    posix_spawnattr_setflags(&at, POSIX_SPAWN_SETSIGMASK | POSIX_SPAWN_SETSIGDEF);
    std::vector<char *> av;
    for (const std::string &a : argv) av.push_back(const_cast<char *>(a.c_str()));
    av.push_back(nullptr);
    pid_t pid = -1;
    const int r = posix_spawnp(&pid, av[0], &fa, &at, av.data(), environ);
    posix_spawn_file_actions_destroy(&fa);
    posix_spawnattr_destroy(&at);
    close(po[1]);
    if (withInput) close(pi[0]);
    if (r != 0) {
        close(po[0]);
        if (withInput) close(pi[1]);
        return s;
    }
    s.pid = pid;
    s.out = po[0];
    s.in = withInput ? pi[1] : -1;
    return s;
}

// Writes the input (small: fits in the pipe buffer) then closes; a child that does not read does not block
// the caller (non-blocking write, the rest is dropped)
void feedInput(int fd, const std::string &input)
{
    if (fd < 0) return;
    fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) | O_NONBLOCK);
    size_t off = 0;
    while (off < input.size()) {
        const ssize_t n = write(fd, input.data() + off, input.size() - off);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) break;
        off += size_t(n);
    }
    close(fd);
}

int decode(int status) { return WIFEXITED(status) ? WEXITSTATUS(status) : -1; }

// Async process tracked by the loop: output pipe watched, then end detected with waitpid(WNOHANG) (no global
// SIGCHLD handler to share)
struct Job : Running, std::enable_shared_from_this<Job> {
    Loop *loop;
    Spawned sp;
    Options opt;
    Done done;
    Result res;
    Loop::TimerId timeout = 0, poll = 0;
    bool outClosed = false, isDone = false;
    int pollMs = 5;

    void start()
    {
        auto self = shared_from_this();
        setNonBlocking(sp.out);
        loop->watch(sp.out, EPOLLIN, [self](uint32_t) { self->readOut(); });
        if (opt.timeoutMs > 0)
            timeout = loop->after(opt.timeoutMs, [self]() {
                self->res.timedOut = true;
                ::kill(self->sp.pid, SIGKILL);
                self->closeOut();
                self->reap();
            });
    }

    void kill() override
    {
        if (isDone) return;
        ::kill(sp.pid, SIGKILL);
        closeOut();
        reap();
    }
    bool finished() const override { return isDone; }

    void readOut()
    {
        char buf[4096];
        for (;;) {
            const ssize_t n = read(sp.out, buf, sizeof buf);
            if (n > 0) {
                if (opt.onOutput) {
                    auto self = shared_from_this(); // the callback may call kill()
                    opt.onOutput(buf, size_t(n));
                    if (outClosed) return;
                    continue;
                }
                const size_t room = opt.maxOutput > res.out.size() ? opt.maxOutput - res.out.size() : 0;
                res.out.append(buf, std::min(room, size_t(n)));
                continue;
            }
            if (n < 0 && errno == EINTR) continue;
            if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) return;
            break; // end of file or error
        }
        closeOut();
        reap();
    }

    void closeOut()
    {
        if (outClosed) return;
        outClosed = true;
        loop->unwatch(sp.out);
        close(sp.out);
    }

    void reap()
    {
        if (isDone) return;
        int st = 0;
        const pid_t r = waitpid(sp.pid, &st, WNOHANG);
        if (r == 0) {
            // Output closed but process not finished yet (or child closed stdout): poll again later
            auto self = shared_from_this();
            loop->cancel(poll);
            poll = loop->after(pollMs, [self]() { self->reap(); });
            pollMs = std::min(pollMs * 2, 200);
            return;
        }
        isDone = true;
        loop->cancel(timeout);
        loop->cancel(poll);
        res.code = r == sp.pid && !res.timedOut ? decode(st) : -1;
        auto d = std::move(done);
        if (d) d(res);
    }
};

} // namespace

Handle run(Loop *loop, const std::vector<std::string> &argv, const Options &opt, Done done)
{
    if (!loop) loop = Loop::current();
    auto job = std::make_shared<Job>();
    job->loop = loop;
    job->opt = opt;
    job->done = std::move(done);
    job->sp = spawn(argv, !opt.input.empty(), opt.mergeStderr);
    if (job->sp.pid < 0) {
        job->isDone = true;
        loop->post([job]() {
            if (job->done) job->done(job->res); // started = false, code -1
        });
        return job;
    }
    job->res.started = true;
    feedInput(job->sp.in, opt.input);
    job->start();
    return job;
}

Result runSync(const std::vector<std::string> &argv, const Options &opt)
{
    Result res;
    Spawned sp = spawn(argv, !opt.input.empty(), opt.mergeStderr);
    if (sp.pid < 0) return res;
    res.started = true;
    if (opt.timeoutMs <= 0) { // runSync requires a timeout
        ::kill(sp.pid, SIGKILL);
        waitpid(sp.pid, nullptr, 0);
        res.code = -1;
        return res;
    }
    feedInput(sp.in, opt.input);
    const int64_t deadline = nowMs() + opt.timeoutMs;
    char buf[4096];
    bool open = true;
    while (open) {
        const int64_t left = deadline - nowMs();
        if (left <= 0) break;
        pollfd p{sp.out, POLLIN, 0};
        const int r = ::poll(&p, 1, int(std::min<int64_t>(left, 1000)));
        if (r < 0 && errno != EINTR) break;
        if (r <= 0) continue;
        const ssize_t n = read(sp.out, buf, sizeof buf);
        if (n > 0) {
            const size_t room = opt.maxOutput > res.out.size() ? opt.maxOutput - res.out.size() : 0;
            res.out.append(buf, std::min(room, size_t(n)));
        } else if (n == 0 || errno != EINTR) {
            open = false;
        }
    }
    close(sp.out);
    int st = 0;
    for (;;) { // wait for the end within the remaining time
        const pid_t r = waitpid(sp.pid, &st, WNOHANG);
        if (r == sp.pid) {
            res.code = decode(st);
            return res;
        }
        if (r < 0) return res;
        if (nowMs() >= deadline) break;
        usleep(5000);
    }
    ::kill(sp.pid, SIGKILL);
    waitpid(sp.pid, &st, 0);
    res.timedOut = true;
    res.code = -1;
    return res;
}

} // namespace core::proc
