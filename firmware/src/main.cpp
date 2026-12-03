// AmbiVision Pro — open firmware for the camera unit.
// Environment variables:
//   AMBI_SETTINGS       settings file (default /home/lufa/ZXY_AmbiVisionPRO_Settings)
//   AMBI_LOG            log file (default on the device: /home/lufa/runtime/Logs/ambivision-libre.log)
//   AMBI_PORT           network port (default 45457)
//   AMBI_RUNTIME        binaries directory (default /home/lufa/runtime, used by updates)
//   AMBI_MAGICLINK_DEV  strip controller port (default /dev/rfcomm0; e.g. /dev/ttyS0)
//   AMBI_ML_FAST=1      fast output pacing to the MagicLink (experimental)
//   AMBI_AUDIO_DEV      ALSA microphone device (default "default", then plughw:0,0, hw:0,0)
//   AMBI_DEBUG=1        detailed log (info + debug) from start-up, whatever DEBUG_LOG says
#include "app.h"
#include "core/loop.h"
#include "core/thread.h"
#include "log.h"
#include "settings_store.h"
#include "system.h"
#include "updater.h"
#include <csignal>
#include <cstdlib>
#include <sys/stat.h>
#include <unistd.h>

static int run();

// A thread (capture, MagicLink) that does not stop in time at shutdown: see core/thread.h.
// Settings are already saved (App::~App starts with saveNow), and so is the boot state
// (Updater::bootCleanExit): only the log remains to be flushed; exit without running the destructors, which
// would free memory and descriptors still used by the stuck thread.
static void onStuckThread(const char *name)
{
    loge("thread \"%s\" stuck at shutdown: exiting immediately (settings already saved)", name);
    ambilog::shutdown();
    ::_exit(0);
}

int main()
{
    std::string logPath = sys::env("AMBI_LOG");
    const std::string logDir = Updater::runtimeDir() + "/Logs";
    struct stat st;
    if (logPath.empty() && ::stat(logDir.c_str(), &st) == 0 && S_ISDIR(st.st_mode)) {
        logPath = logDir + "/ambivision-libre.log";
        ::setenv("AMBI_LOG", logPath.c_str(), 1); // read back by SEND_DUMP_FILES
    }
    // SIGINT/SIGTERM are received by the loop (signalfd): blocked BEFORE any thread is created (log,
    // capture, MagicLink), which would otherwise inherit a mask accepting them
    core::Loop::blockSignals({SIGINT, SIGTERM});
    std::signal(SIGPIPE, SIG_IGN); // writing to a client that left: an error, not program termination
    // Log before anything else (rotation at 2 MB, writer thread; AMBI_DEBUG=1: details).
    // The final level (DEBUG_LOG) is applied by App as soon as the settings are read.
    ambilog::init(logPath.c_str());
    core::Thread::setStuckHandler(onStuckThread);
    const int rc = run();
    ambilog::shutdown(); // flushes the writer thread queue (also registered with atexit)
    return rc;
}

static int run()
{
    if (!Updater::bootGuard()) return 1;
    core::Loop loop;
    const auto stop = [&loop]() {
        logi("stop requested (signal)");
        loop.quit(0);
    };
    loop.onSignal(SIGINT, stop);
    loop.onSignal(SIGTERM, stop);
    const std::string ps = sys::env("AMBI_PORT");
    char *end = nullptr;
    const unsigned long p = ps.empty() ? 0 : std::strtoul(ps.c_str(), &end, 10);
    const uint16_t port = !ps.empty() && end && *end == '\0' && p > 0 && p < 65536 ? uint16_t(p) : uint16_t(45457);
    App app(store::defaultPath(), &loop);
    if (!app.start(port)) return 1; // failed start: counted by the rollback logic
    // Rollback: a successful boot = sockets open, threads started, then 20 s running
    loop.after(Updater::BOOT_OK_DELAY_MS, []() { Updater::bootSucceeded(); });
    const int rc = loop.run();
    Updater::bootCleanExit(); // SIGTERM, reboot, restart after an update: not a failed boot
    return rc;                // App destroyed here: its last messages go out before ambilog::shutdown
}
