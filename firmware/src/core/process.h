// Process launching without a shell: arguments passed as is (execvp), standard output captured, optional
// standard input (secrets: never as an argument, visible in ps), timeout with forced stop (SIGKILL), exit
// code. posix_spawn: no copy of the process memory (vfork), important with 512 MB of RAM.
#pragma once
#include "loop.h"
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace core::proc {

struct Options {
    int timeoutMs = 10000;       // <= 0: no limit (long-running process, e.g. evtest)
    std::string input;           // written to standard input, which is then closed
    bool mergeStderr = false;    // stderr merged into stdout (otherwise: /dev/null)
    size_t maxOutput = 1 << 20;  // beyond, output is truncated (the process keeps running)
    // Output streamed as it comes (run only); it is then not kept in Result::out
    std::function<void(const char *data, size_t n)> onOutput;
};

struct Result {
    int code = -1;               // exit code; -1: could not start, timeout or signal
    bool timedOut = false;
    bool started = false;
    std::string out;
};

using Done = std::function<void(const Result &)>;

// Running process (async): kill() stops it (SIGKILL); `done` is then called with code -1
class Running {
public:
    virtual ~Running() = default;
    virtual void kill() = 0;
    virtual bool finished() const = 0;
};
using Handle = std::shared_ptr<Running>;

// Async: `done` is called in the loop thread at the end (never during the call).
Handle run(Loop *loop, const std::vector<std::string> &argv, const Options &opt, Done done);
// Blocking (worker threads, short commands)
Result runSync(const std::vector<std::string> &argv, const Options &opt = {});

} // namespace core::proc
