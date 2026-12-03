#include "log.h"
#include <condition_variable>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <deque>
#include <mutex>
#include <string>
#include <sys/stat.h>
#include <thread>
#include <unistd.h>

// Log on flash storage: bounded size (rotation to .1 beyond MAX_SIZE, also while running), identical
// repeated messages grouped ("repeated N times") to limit wear and noise.
// The calling thread only formats and queues; the writer thread does the I/O.

namespace ambilog {

std::atomic<int> g_level{Warn};

namespace {

constexpr long MAX_SIZE = 2 * 1024 * 1024;
constexpr time_t REPEAT_FLUSH = 60;   // a repeated message is reported at most once per minute
constexpr size_t MAX_QUEUE = 512;     // beyond, messages are dropped (and counted)

struct Entry {
    time_t t;
    std::string line; // "N text"
};

std::mutex g_mutex;                   // queue and writer thread state
std::condition_variable g_cv;
std::deque<Entry> g_queue;
size_t g_dropped = 0;
bool g_stop = false;
std::thread g_thread;

// State owned by the writer thread only (no lock needed)
FILE *g_file = nullptr;
std::string g_path;
long g_size = 0;
bool g_stderr = true;
std::string g_last;
int g_repeats = 0;
time_t g_lastWrite = 0;

void openFile()
{
    g_file = std::fopen(g_path.c_str(), "ae"); // "e": O_CLOEXEC (not inherited by sudo, openssl...)
    struct stat st;
    g_size = (g_file && ::stat(g_path.c_str(), &st) == 0) ? long(st.st_size) : 0;
}

void writeLine(time_t t, const char *line)
{
    struct tm tmv;
    localtime_r(&t, &tmv);
    char ts[32];
    std::strftime(ts, sizeof ts, "%Y-%m-%d %H:%M:%S", &tmv);
    if (g_stderr) std::fprintf(stderr, "%s %s\n", ts, line);
    if (!g_file) return;
    const int n = std::fprintf(g_file, "%s %s\n", ts, line);
    if (n > 0) g_size += n;
    if (g_size > MAX_SIZE) {
        std::fclose(g_file);
        rotate(g_path.c_str(), MAX_SIZE);
        openFile();
    }
}

void consume(const Entry &e)
{
    if (e.line == g_last && e.t - g_lastWrite < REPEAT_FLUSH) {
        ++g_repeats;
        return;
    }
    if (g_repeats > 0) {
        char rep[96];
        std::snprintf(rep, sizeof rep, "%c (previous message repeated %d times)", g_last.empty() ? 'I' : g_last[0], g_repeats);
        writeLine(e.t, rep);
        g_repeats = 0;
    }
    writeLine(e.t, e.line.c_str());
    g_last = e.line;
    g_lastWrite = e.t;
}

void writerLoop()
{
    std::deque<Entry> batch;
    for (;;) {
        size_t dropped = 0;
        bool stop;
        {
            std::unique_lock<std::mutex> lock(g_mutex);
            g_cv.wait(lock, [] { return g_stop || !g_queue.empty(); });
            batch.swap(g_queue);
            dropped = g_dropped;
            g_dropped = 0;
            stop = g_stop;
        }
        if (dropped) {
            char msg[80];
            std::snprintf(msg, sizeof msg, "W log saturated: %zu message(s) dropped", dropped);
            consume(Entry{std::time(nullptr), msg});
        }
        for (const Entry &e : batch) consume(e);
        batch.clear();
        if (g_file) std::fflush(g_file); // one flush per batch
        if (stop) {
            std::lock_guard<std::mutex> lock(g_mutex);
            if (g_queue.empty()) break;
        }
    }
}

const char LETTER[] = {'E', 'W', 'I', 'D'};

} // namespace

void setLevel(int l)
{
    g_level.store(l < Error ? Error : l > Debug ? Debug : l, std::memory_order_relaxed);
}

void rotate(const char *path, long maxBytes)
{
    struct stat st;
    if (!path || !*path || ::stat(path, &st) != 0 || st.st_size <= maxBytes) return;
    const std::string old = std::string(path) + ".1";
    std::remove(old.c_str());
    std::rename(path, old.c_str());
}

void init(const char *path)
{
    shutdown(); // re-initialisation: cleanly stop a previous thread
    if (const char *d = std::getenv("AMBI_DEBUG"))
        if (*d && *d != '0') setLevel(Debug);
    if (g_file) std::fclose(g_file);
    g_file = nullptr;
    if (path && *path) {
        g_path = path;
        rotate(path, MAX_SIZE);
        openFile();
    }
    // With a file, stderr only on a terminal: when started by systemd, an output nobody reads must not be
    // able to block the program
    g_stderr = !g_file || ::isatty(STDERR_FILENO);
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        g_stop = false;
    }
    g_thread = std::thread(writerLoop);
    std::atexit(shutdown);
}

void shutdown()
{
    if (!g_thread.joinable()) return;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        g_stop = true;
    }
    g_cv.notify_one();
    g_thread.join();
    if (g_file) std::fflush(g_file);
}

void write(Level l, const char *fmt, ...)
{
    char msg[1024];
    msg[0] = LETTER[l < Error ? 0 : l > Debug ? 3 : l];
    msg[1] = ' ';
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(msg + 2, sizeof msg - 2, fmt, ap);
    va_end(ap);
    const time_t t = std::time(nullptr);
    if (!g_thread.joinable()) { // before init() or after shutdown(): direct write
        if (g_stderr) std::fprintf(stderr, "%s\n", msg);
        return;
    }
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        if (g_queue.size() >= MAX_QUEUE) {
            ++g_dropped;
            return;
        }
        g_queue.push_back(Entry{t, msg});
    }
    g_cv.notify_one();
}

} // namespace ambilog
