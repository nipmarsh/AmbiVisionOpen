// Log (file $AMBI_LOG, plus stderr on a terminal), usable from every thread.
//
// Levels: error < warning < info < debug. By default only warnings and errors are written; info and debug
// only in debug mode (AMBI_DEBUG=1, or DEBUG_LOG={1} / DEBUG_OUTPUTS_ON_NOW from the remote). A disabled
// message only costs an atomic read: the macros evaluate neither the arguments nor the formatting.
//
// Disk writes happen in a dedicated thread (bounded queue; dropped messages are counted rather than
// blocking the capture or output threads). Bounded size (rotation to .1 at 2 MB), repeated lines grouped.
#pragma once
#include <atomic>

namespace ambilog {

enum Level : int { Error = 0, Warn = 1, Info = 2, Debug = 3 };

extern std::atomic<int> g_level;

inline bool enabled(Level l) { return int(l) <= g_level.load(std::memory_order_relaxed); }
void setLevel(int l);              // clamped to Error..Debug
inline int level() { return g_level.load(std::memory_order_relaxed); }
inline bool debug() { return enabled(Debug); }

void write(Level l, const char *fmt, ...) __attribute__((format(printf, 2, 3)));

void init(const char *path);       // opens the file and starts the writer thread
void shutdown();                   // flushes the queue and stops the thread (end of program)
void rotate(const char *path, long maxBytes); // renames to .1 when larger than maxBytes

} // namespace ambilog

inline void logInit(const char *path) { ambilog::init(path); }
inline void logRotate(const char *path, long maxBytes) { ambilog::rotate(path, maxBytes); }

#define AMBI_LOG_AT(lvl, ...) \
    do { if (ambilog::enabled(lvl)) ambilog::write(lvl, __VA_ARGS__); } while (0)
#define loge(...) AMBI_LOG_AT(ambilog::Error, __VA_ARGS__)
#define logw(...) AMBI_LOG_AT(ambilog::Warn, __VA_ARGS__)
#define logi(...) AMBI_LOG_AT(ambilog::Info, __VA_ARGS__)
#define logd(...) AMBI_LOG_AT(ambilog::Debug, __VA_ARGS__)
