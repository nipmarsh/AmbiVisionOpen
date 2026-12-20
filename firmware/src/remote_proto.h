// Network protocol 45457, device side (same format as public/protocol.js and docs/PROTOCOL.md).
// Plain C++: datagram parsing, application of settings to DeviceConfig, answer frame.
#pragma once
#include "model.h"
#include <cstdint>
#include <utility>
#include <string>
#include <vector>

namespace rp {

constexpr char PREFIX[] = "AmbiVision";
constexpr size_t PREFIX_LEN = sizeof(PREFIX) - 1;

// Group "x{value}": label = letter before the brace (0 if none).
struct Group {
    char label;
    std::string value;
};
// Setting "KEY= ..." (bare = keyword alone, e.g. UPDATE_CAMERA_VIEW).
struct Entry {
    std::string key;
    std::vector<Group> groups;
    bool bare = false;
    int num(size_t i, int def = 0) const;
    int byLabel(char label, int def) const;
};

enum class Cmd { None, Ping, Blink, Color, Mode, Submode, Settings, GetAll, UpdateFirmware, SetDefault, Calib, CalibResult };

struct Command {
    Cmd type = Cmd::None;
    int arg = 0;               // mode, sub-mode, calibration number
    int r = 0, g = 0, b = 0;   // colour
    std::vector<Entry> settings;
};

int toInt(const std::string &s, int def = 0);
std::vector<Entry> parseSettings(const std::string &body);
Command parse(const std::string &datagram);

// Splitting of a stream (TCP, or a datagram holding several commands): each command starts with
// "AmbiVision" (outside braces). `buf` receives the incoming bytes and keeps the incomplete tail.
// A final command is returned if it is obviously complete (Ping, 2x, 3x, 5, 6, 7, 8x, 9, or terminated by
// a newline), or if `flush` (silence, end of datagram) and it is not obviously truncated (missing digit,
// open brace): that one stays pending.
std::vector<std::string> splitStream(std::string &buf, bool flush);
// Maximum size kept pending (beyond: invalid stream, buffer emptied)
constexpr size_t MAX_PENDING = 256 * 1024;

// Clamps the values read back from the settings file (file edited by hand, old version, inconsistent
// values): same bounds as apply().
void sanitize(DeviceConfig &c);

// LED ceiling of the output in use: MagicLink 511 (configuration frame 0x40), WLED ddp::MAX_LEDS
constexpr unsigned MAGICLINK_MAX_LEDS = 511, WLED_MAX_LEDS = 2048;
inline int maxLeds(const DeviceConfig &c) { return int(c.wledEnabled ? WLED_MAX_LEDS : MAGICLINK_MAX_LEDS); }
inline int ledTotal(const DeviceConfig &c) { return c.cLeftLED + c.cTopLED + c.cRightLED + c.cBottomLED; }
bool validIPv4(const std::string &s, uint32_t &ip); // strict a.b.c.d

// Hue lights: merges the list read from the bridge (id, name) into the configuration. The bridge is
// authoritative: a known light keeps its place (start/end/x/y) and takes the bridge name, a new light
// arrives unplaced (start = end = 0: remote's tray, never driven), a light missing from the bridge is
// removed. Order: increasing ids; at most 50 lights. Returns true if the list changed.
bool mergeHueLights(std::vector<HueLight> &lights, std::vector<std::pair<int, std::string>> bridge);

// Initial distribution of the LEDs over the 4 sides, exact port of the original app (autoDistributeLeds
// in public/protocol.js): top/bottom = (total/2)/1.5625, sides = the rest, rounding goes to the bottom;
// start in the middle of the bottom -> offset = bottom/2. Used when the strip reports its LED count
// (strip restarted = recalibration). Returns true if the configuration changed.
bool autoDistributeLeds(DeviceConfig &c, int total, bool startsFromMiddle);

// Effects of a series of settings, so that the app knows what to recompute.
struct Changes {
    bool leds = false;         // LED count, type, order
    bool colors = false;       // brightness, gammas, scale, zone gains
    bool screen = false;       // corners, capture zones, orientation
    bool camera = false;       // gains, gain range
    bool profile = false;      // smoothing, fps, thresholds
    bool hue = false;
    bool network = false;
    bool updateCameraView = false, factoryReset = false, updateFirmware = false;
    bool restartMagicLink = false, debugOutputs = false, sendDumpFiles = false, programRemote = false;
    bool debugLog = false;                 // DEBUG_LOG={0|1} received (value in DeviceConfig::debugLog)
    bool maintenance = false;              // SSH_ENABLED, UPDATE_URL, IR_CLEAR, FIRMWARE_AUTO_UPDATE
    bool magicLink = false;                // MAGIC_LINK_WIFI / MAGIC_LINK_ADDR: link changed (configure()
                                           // is enough: the MagicLink decides about reopening itself)
    bool misc = false;                     // other saved settings (MOOD_SPEED, SCREEN_TYPE, NETWORK_PING...)
    std::string ssid, password;            // CONNECTION_PROP
    // CONNECTION_SEALED={remotePub}{iv}{data} (hex): Wi-Fi credentials sealed for the device key (seal.h),
    // opened by App
    bool sealedNetwork = false;
    std::string sealedPub, sealedIv, sealedData;
    std::string timezone;                  // SET_TIMEZONE (nom IANA)
    std::string date, clock;               // SET_CURRENT_TIME / SET_CLOCK
    // SSH_PASSWORD={new} or SSH_PASSWORD={new}{old}: password of lufa (format already validated). Never
    // saved in DeviceConfig, never logged nor sent back. The old one is required (by the app and by the root
    // script) as soon as a password has been set this way.
    bool sshPassword = false;               // outside any(): nothing to save
    std::string sshPasswordValue;           // new
    std::string sshPasswordOld;             // old (empty if none)
    bool wledScan = false;                  // WLED_SCAN={} received (outside any(): nothing to save)
    bool calibrate = false;                 // CALIBRATE= received (outside any(): nothing to save)
    std::string calibName;                  // camera | cancel | undo | exposure | screen | lens | continue | hold | release
    int mire = -1;                          // MIRE= {index}: colour of the test pattern the device serves (outside any())
    int mireWant = -1;                      // MIRE_WANT= {1|0|2}: show the pattern on the Cast device, close it, keep it if still shown
    bool castScan = false;                  // CAST_SCAN={}: look for Cast devices
    bool castDeviceSet = false;             // CAST_DEVICE= {id}: device that shows the pattern ("": none)
    std::string castDevice;                 // letters, digits and '-', 64 at most
    std::vector<std::string> ignored;      // unknown keys (logged)
    bool any() const;
};
Changes apply(const std::vector<Entry> &entries, DeviceConfig &c);
// Acceptable SSH password: 8 to 64 printable ASCII characters without space (0x21..0x7E),
// without { or }
bool validSshPassword(const std::string &pw);

// SSH_PASSWORD anti brute force (in memory): after MAX_FAILS consecutive failures (old password missing or
// wrong, script failure), every SSH_PASSWORD is refused for LOCK_MS.
// `now`: monotonic clock in ms.
class SshPasswordGuard {
public:
    static constexpr int MAX_FAILS = 3;
    static constexpr int64_t LOCK_MS = 5 * 60 * 1000;
    bool blocked(int64_t now) const { return locked_ && now < until_; }
    void failed(int64_t now)
    {
        if (blocked(now)) return;
        if (++fails_ >= MAX_FAILS) { locked_ = true; until_ = now + LOCK_MS; fails_ = 0; }
    }
    void succeeded() { fails_ = 0; locked_ = false; }
    int fails() const { return fails_; }
private:
    int fails_ = 0;
    bool locked_ = false;
    int64_t until_ = 0;
};

// Update rollback (Updater::bootGuard), pure logic. File runtime/.boot_<n>: "<failures> <in progress>".
// A boot is "successful" once the app has started (sockets, threads) and run for ~20 s; a clean stop
// (SIGTERM, reboot, restart after an update) does not count.
// Only a previous boot left "in progress" (crash, hang, power cut before the success point) increments the
// counter; at BOOT_MAX_FAILS the binary is set aside.
struct BootState {
    int fails = 0;
    bool pending = false;     // boot started, neither successful nor cleanly stopped
};
constexpr int BOOT_MAX_FAILS = 3;
BootState parseBootState(const std::string &text); // old format (a number): boot in progress
std::string formatBootState(const BootState &s);
// New boot: `reject` = binary to set aside (BOOT_MAX_FAILS failed boots in a row)
BootState bootStarted(const BootState &prev, bool &reject);
inline BootState bootSucceeded() { return BootState{}; }
inline BootState bootCleanExit(const BootState &s) { BootState o = s; o.pending = false; return o; }

// Runtime state added to the answer
struct WledFound {
    std::string ip, name, mac;
    int leds = 0;
};

struct Runtime {
    int linkQuality = 0;
    std::string networkName;
    std::string version;
    int build = 0;             // firmware build (Updater::BUILD): "BUILD= {n}" when > 0
    bool needSystemTime = false;
    std::string updateState;   // "up to date", "downloading 101", error...
    int irProgramming = 0;     // presses left during IR learning (6..1), 0 otherwise
    bool sshPasswordSet = false; // an SSH password was set through SSH_PASSWORD (marker, not the secret)
    // Last SSH_PASSWORD handled: "SSH_PASSWORD_RESULT= {seq}{code}" when seq > 0. code: 0 changed, 3 format refused,
    // 4 sshd_config refused, 5 old password wrong, 6 check impossible, 7 too many failures (5 min), 8 old password
    // required, 9 change already in progress, other: script failure
    int sshSeq = 0, sshCode = 0;
    std::string wifiSeal;        // device public key for CONNECTION_SEALED (64 hex): "WIFI_SEAL= {…}"
    // MagicLink sync diagnostics (MagicLink::stats(), last ~30 s period), rounded integers:
    // line "SYNC_STATS= m{fps}{frameMs}{ageMs}{0}{packetPause}" if syncValid (the 4th field, the former auto
    // pacing level, stays 0: a single pacing, format unchanged)
    bool syncValid = false;
    // No strip controller address, the device searches for it (bt_finder.h): "MAGIC_LINK_ADDR= {} s{1}"
    bool magicLinkSearch = false;
    int syncFps = 0, syncFrameMs = 0, syncAgeMs = 0, syncPacketPause = 0;
    // WLED output: "WLED= e{enabled} a{IPv4} o{answers /json/info} n{its LED count} v{its version}"
    bool wledOnline = false;
    // WLED search (WLED_SCAN): 0 never run, 1 running, 2 done -> "WLED_FOUND= s{running} d{ip|name|leds|mac}..."
    int wledScanState = 0;
    std::vector<WledFound> wledFound;
    int wledLeds = 0;
    std::string wledVersion;
    // Capture (Engine::captureStats): "c{camera fps}{processing ms ×10}{picture age ms, 0 = unknown}{output frames/s}"
    // age -1 = unknown
    int camFps = 0, camProcMs10 = 0, camAgeMs = -1, camOutFps = 0;
    // Detailed log actually active (DEBUG_LOG, DEBUG_OUTPUTS_ON_NOW or AMBI_DEBUG=1):
    // "DEBUG_LOG= {persistent} a{active}"
    bool debugActive = false;
    // Moving-picture detector, live (Engine::motionStats): "MOTION_LIVE= m{metric} f{noise floor} t{threshold}
    // a{active} g{gain}", metric / floor / threshold ×100; only once the detector has run
    bool motionValid = false, motionActive = false;
    int motionM100 = 0, motionFloor100 = 0, motionThr100 = 0, motionGain = 0;
    // Test pattern served by the device (mire.h): "MIRE= {colour} p{HTTP port} a{number of the last
    // change}" when it listens (port > 0)
    int mirePort = 0, mireColour = 0;
    unsigned mireSeq = 0;
    // Pattern cast by the web remote of the box (server/pattern.js, its cast.json): "CAST= d{id} n{name} s{state}
    // q{change shown} e{reason}" and "CAST_FOUND= s{searching} d{id|name|model}..."; absent when it does not run.
    // state: idle | starting | shown | failed | taken (the device went to something else)
    struct CastFound { std::string id, name, model; };
    bool castRunning = false, castScanning = false;
    std::string castId, castName, castState, castError;
    unsigned castShown = 0;
    std::vector<CastFound> castFound;
    // Calibration in progress: "CALIBRATION= a{1} s{step} {progress %} c{code}"
    bool calibActive = false;
    bool calibDone = false; // calibration finished: still emit CALIBRATION= (a{0}) for the result
    std::string calibStep;
    int calibPct = 0, calibCode = 0;
    // Calibration run by the device: waiting for a user action ("CALIBRATION_ASK= {text}",
    // CALIBRATE={continue} to resume) and last log lines ("CALIBRATION_LOG= {l1|l2|...}")
    long long timeEpoch = 0;   // device time (UTC, s); 0: not emitted
    std::string timezone;      // time zone (timedatectl)
    bool ntpSynced = false;
    bool calibWaiting = false;
    std::string calibAsk;
    std::vector<std::string> calibLog;
    // Matter bridge (runtime/ambi-matter_<n>.mjs, its own service): "MATTER= r{running} p{paired} f{fabrics}
    // m{11-digit pairing code} q{QR payload}", only when a bridge is installed (matterInstalled)
    bool matterInstalled = false, matterRunning = false, matterPaired = false;
    int matterFabrics = 0;
    std::string matterCode;
    std::string matterQr;      // QR payload "MT:..." (base38: digits, A-Z, '-', '.'): "q{MT:...}"
};

// UTF-8 text -> protocol latin-1 (accents kept; dashes, typographic quotes and ellipses replaced),
// without braces, bars or newlines (protocol separators)
std::string protoText(const std::string &utf8);

// Faithful port of sortCoordinates()/nearFirst() (public/protocol.js: sortTrackingPoints):
// the point closest to (0, 480) first, then angular sort around the centre.
void sortTrackingPoints(Point p[4]);

// Answer to "5": one line per key, prefixed with "AmbiVision".
std::string settingsFrame(const DeviceConfig &c, const Runtime &rt);
// Answer to the ping: "AmbiVision(<name>) MagicLink(<id>v<fw>)\n" or "... MagicLink not found\n".
std::string pingReply(const std::string &name, long magicLinkId, int magicLinkFw, bool magicLinkOk);
// Start of the answer to "9": "Calib_resultJ{n} A{x} Z{y} B{x} Y{y} C{x} X{y} D{x} V{y}" (+ IMAGE + JPEG).
std::string calibResult(const DeviceConfig &c);

} // namespace rp
