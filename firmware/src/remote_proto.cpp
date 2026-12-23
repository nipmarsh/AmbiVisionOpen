// Network protocol 45457 — see remote_proto.h. Keys and formats are those of the original device software
// and of the mobile app (public/protocol.js).
#include "remote_proto.h"
#include <algorithm>
#include <array>
#include <cctype>
#include <cerrno>
#include <climits>
#include <cmath>
#include <cstdlib>
#include <sstream>

namespace rp {

namespace {
// Text writing without streams (std::ostringstream: locale, allocations at every operator): the answer to
// "5" is built in a single string reserved in advance.
struct Out {
    std::string s;
    Out &operator<<(const char *t) { s.append(t); return *this; }
    Out &operator<<(const std::string &t) { s.append(t); return *this; }
    Out &operator<<(char c) { s.push_back(c); return *this; }
    Out &operator<<(long v)
    {
        char b[24];
        char *e = b + sizeof b, *p = e;
        const bool neg = v < 0;
        unsigned long u = neg ? 0UL - (unsigned long)v : (unsigned long)v;
        do { *--p = char('0' + u % 10); u /= 10; } while (u);
        if (neg) *--p = '-';
        s.append(p, size_t(e - p));
        return *this;
    }
    Out &operator<<(int v) { return *this << long(v); }
};
} // namespace

int toInt(const std::string &s, int def)
{
    size_t i = 0;
    while (i < s.size() && std::isspace((unsigned char)s[i])) ++i;
    if (i == s.size()) return def;
    const size_t d = (s[i] == '-' || s[i] == '+') ? i + 1 : i;
    if (d >= s.size() || !std::isdigit((unsigned char)s[d])) return def; // lone "-", empty "{}"...
    // strtol saturates instead of atoi's undefined behaviour on a too-long number
    const long v = std::strtol(s.c_str() + i, nullptr, 10);
    if (v > INT_MAX) return INT_MAX;
    if (v < INT_MIN) return INT_MIN;
    return int(v);
}

int Entry::num(size_t i, int def) const { return i < groups.size() ? toInt(groups[i].value, def) : def; }

int Entry::byLabel(char label, int def) const
{
    for (const Group &g : groups)
        if (g.label == label) return toInt(g.value, def);
    return def;
}

static bool isUpper(char c) { return c >= 'A' && c <= 'Z'; }
static bool isIdent(char c) { return isUpper(c) || (c >= '0' && c <= '9') || c == '_'; }

std::vector<Entry> parseSettings(const std::string &body)
{
    std::vector<Entry> out;
    const size_t n = body.size();
    size_t i = 0;
    while (i < n) {
        const char c = body[i];
        if (c == '{') {
            const size_t end = body.find('}', i + 1);
            const size_t stop = end == std::string::npos ? n : end;
            char label = 0;
            if (i > 0 && std::isalpha((unsigned char)body[i - 1])) label = body[i - 1];
            if (!out.empty()) out.back().groups.push_back(Group{label, body.substr(i + 1, stop - i - 1)});
            i = stop + 1;
            continue;
        }
        const bool wordStart = i == 0 || !std::isalnum((unsigned char)body[i - 1]);
        if (isUpper(c) && wordStart) {
            size_t j = i;
            while (j < n && isIdent(body[j])) ++j;
            const std::string id = body.substr(i, j - i);
            if (j < n && body[j] == '=' && id.size() >= 2) {
                out.push_back(Entry{id, {}, false});
                i = j + 1;
                continue;
            }
            if (id.size() >= 4 && (j >= n || body[j] != '{')) {
                out.push_back(Entry{id, {}, true});
                i = j;
                continue;
            }
            i = j; // one-letter label (A{...}): handled at the brace
            continue;
        }
        ++i;
    }
    return out;
}

Command parse(const std::string &d)
{
    Command cmd;
    const size_t p = PREFIX_LEN;
    if (d.compare(0, p, PREFIX) != 0) return cmd;
    if (d.compare(p, 4, "Ping") == 0) {
        cmd.type = Cmd::Ping;
        return cmd;
    }
    if (d.size() <= p || !std::isdigit((unsigned char)d[p])) return cmd;
    // Commands without argument (5, 6, 7, 9: the most frequent with the ping): no copy
    switch (d[p]) {
    case '5': cmd.type = Cmd::GetAll; return cmd;
    case '6': cmd.type = Cmd::UpdateFirmware; return cmd;
    case '7': cmd.type = Cmd::SetDefault; return cmd;
    case '9': cmd.type = Cmd::CalibResult; return cmd;
    default: break;
    }
    const std::string rest = d.substr(p + 1);
    switch (d[p]) {
    case '0': {
        cmd.type = Cmd::Blink; // 0<id>{<n>}: blink a Hue light
        cmd.arg = toInt(rest);
        break;
    }
    case '1': {
        cmd.type = Cmd::Color;
        std::vector<Entry> e = parseSettings("COLOR=" + rest);
        if (!e.empty()) {
            cmd.r = e[0].byLabel('R', 0);
            cmd.g = e[0].byLabel('G', 0);
            cmd.b = e[0].byLabel('B', 0);
        }
        break;
    }
    case '2': cmd.type = Cmd::Mode; cmd.arg = toInt(rest); break;
    case '3': cmd.type = Cmd::Submode; cmd.arg = toInt(rest); break;
    case '4': cmd.type = Cmd::Settings; cmd.settings = parseSettings(rest); break;
    case '8': cmd.type = Cmd::Calib; cmd.arg = toInt(rest); break;
    default: break;
    }
    return cmd;
}

// Is a final command without terminator complete? (cmd starts with PREFIX)
static bool looksComplete(const std::string &cmd)
{
    const size_t p = PREFIX_LEN;
    if (cmd.size() <= p) return false;
    const char c = cmd[p];
    if (c == 'P') return cmd.compare(p, 4, "Ping") == 0;
    switch (c) {
    case '5': case '6': case '7': case '9': return true;     // "5", "9\n"...
    case '2': case '3': case '8': return cmd.size() >= p + 2; // one argument digit
    default: return cmd.back() == '\n';                      // 0, 1, 4: terminated by "\n"
    }
}

// Obviously truncated command: even after a silence, wait for the rest
static bool truncated(const std::string &cmd)
{
    const size_t p = PREFIX_LEN;
    if (cmd.size() <= p) return true;
    const char c = cmd[p];
    if (c == 'P' && cmd.size() < p + 4) return true;               // "Pi"...
    if ((c == '2' || c == '3' || c == '8') && cmd.size() < p + 2) return true; // missing digit
    const size_t open = cmd.rfind('{');
    return open != std::string::npos && cmd.find('}', open) == std::string::npos; // accolade ouverte
}

std::vector<std::string> splitStream(std::string &buf, bool flush)
{
    std::vector<std::string> out;
    const size_t p = PREFIX_LEN;
    // Command starts outside braces (a network name "...AmbiVision..." does not split anything);
    // an unclosed brace only counts until the end of the line.
    std::vector<size_t> starts;
    bool inBraces = false;
    for (size_t i = 0; i < buf.size(); ++i) {
        const char c = buf[i];
        if (c == '{') inBraces = true;
        else if (c == '}' || c == '\n') inBraces = false;
        else if (c == PREFIX[0] && !inBraces && buf.compare(i, p, PREFIX) == 0) {
            starts.push_back(i);
            inBraces = false;
            i += p - 1;
        }
    }
    if (starts.empty()) {
        // Nothing usable; only keep what may complete a truncated prefix
        if (flush) buf.clear();
        else if (buf.size() >= p) buf.erase(0, buf.size() - (p - 1));
        return out;
    }
    out.reserve(starts.size());
    for (size_t k = 0; k + 1 < starts.size(); ++k) out.emplace_back(buf, starts[k], starts[k + 1] - starts[k]);
    if (starts.back() > 0) buf.erase(0, starts.back()); // the last command, without an extra copy
    if (looksComplete(buf) || (flush && !truncated(buf))) {
        out.emplace_back(std::move(buf));
        buf.clear();
    }
    if (buf.size() > MAX_PENDING) buf.clear();
    return out;
}

// Text between braces is taken as is: space, braces and characters outside printable ASCII are
// forbidden (the web remote refuses spaces too).
bool validSshPassword(const std::string &pw)
{
    if (pw.size() < 8 || pw.size() > 64) return false;
    for (char ch : pw)
        if ((unsigned char)ch < 0x21 || (unsigned char)ch > 0x7E || ch == '{' || ch == '}') return false;
    return true;
}

BootState parseBootState(const std::string &text)
{
    BootState s;
    std::istringstream in(text);
    int fails = 0, pending = 1; // old format (counter only): the previous boot is in progress
    if (!(in >> fails)) return s;
    if (!(in >> pending)) pending = 1;
    s.fails = std::max(0, std::min(1000, fails));
    s.pending = pending != 0;
    return s;
}

std::string formatBootState(const BootState &s)
{
    Out o;
    o << s.fails << ' ' << (s.pending ? 1 : 0) << '\n';
    return std::move(o.s);
}

BootState bootStarted(const BootState &prev, bool &reject)
{
    BootState s;
    s.fails = prev.pending ? prev.fails + 1 : prev.fails;
    s.pending = true;
    reject = s.fails >= BOOT_MAX_FAILS;
    return s;
}

bool Changes::any() const
{
    return leds || colors || screen || camera || profile || hue || network || updateCameraView || factoryReset ||
           updateFirmware || restartMagicLink || debugOutputs || sendDumpFiles || programRemote || maintenance ||
           magicLink || misc || debugLog || !date.empty() || !clock.empty();
}

static int clampi(int v, int lo, int hi) { return std::max(lo, std::min(hi, v)); }
static bool flag(const Entry &e) { return e.num(0) != 0; }

Changes apply(const std::vector<Entry> &entries, DeviceConfig &c)
{
    Changes ch;
    for (const Entry &e : entries) {
        const std::string &k = e.key;
        if (k == "OVERALL_BRIGHTNESS") { c.overallBrigthness = clampi(e.num(0, c.overallBrigthness), 0, 100); ch.colors = true; }
        else if (k == "CALIBRATE") { ch.calibrate = true; ch.calibName = e.groups.empty() ? std::string() : e.groups[0].value; }
        else if (k == "MIRE") ch.mire = clampi(e.num(0, 0), 0, 11);
        else if (k == "MIRE_WANT") ch.mireWant = clampi(e.num(0, 0), 0, 2);
        else if (k == "CAST_SCAN") ch.castScan = true;
        else if (k == "CAST_DEVICE") {
            const std::string id = e.groups.empty() ? std::string() : e.groups[0].value;
            const bool ok = id.size() <= 64 && std::all_of(id.begin(), id.end(), [](char x) {
                return (x >= '0' && x <= '9') || (x >= 'a' && x <= 'z') || (x >= 'A' && x <= 'Z') || x == '-';
            });
            if (ok) { ch.castDeviceSet = true; ch.castDevice = id; }
        }
        else if (k == "BRIGHTNESS") {
            c.cLeftBrightness = clampi(e.byLabel('l', c.cLeftBrightness), 0, 100);
            c.cTopBrightness = clampi(e.byLabel('t', c.cTopBrightness), 0, 100);
            c.cRightBrightness = clampi(e.byLabel('r', c.cRightBrightness), 0, 100);
            c.cBottomBrightness = clampi(e.byLabel('b', c.cBottomBrightness), 0, 100);
            ch.colors = true;
        } else if (k == "LEDS_TYPE") {
            const int t = e.num(0);
            if (t == 1 || t == 2) { c.cLEDtype = t; ch.leds = true; }
        } else if (k == "LEDS_COUNT") {
            const int l = e.byLabel('l', c.cLeftLED), t = e.byLabel('t', c.cTopLED);
            const int r = e.byLabel('r', c.cRightLED), b = e.byLabel('b', c.cBottomLED);
            if (l >= 0 && t >= 0 && r >= 0 && b >= 0 && l + t + r + b <= maxLeds(c)) {
                c.userDefinedNumberOfLeds = e.byLabel('u', 1) != 0;
                c.cLeftLED = l; c.cTopLED = t; c.cRightLED = r; c.cBottomLED = b;
                c.cOffsetLED = clampi(e.byLabel('o', 0), 0, std::max(0, l + t + r + b - 1));
                ch.leds = true;
            } else {
                ch.ignored.push_back(k + " (hors limites)");
            }
        } else if (k == "WALL_SELECTED_COLOR") { c.wallManualColor = clampi(e.num(0), 0, 17); c.wallMode = 3; ch.misc = true; }
        else if (k == "WALL_COLOR") {
            const std::string v = e.groups.empty() ? "" : e.groups[0].value;
            c.wallMode = v == "WALL_AUTO" ? 1 : v == "WALL_MANUAL" ? 2 : 0;
            ch.misc = true;
        } else if (k == "GAMMAS") {
            c.gammaRed = clampi(e.byLabel('r', c.gammaRed), 10, 400);
            c.gammaGreen = clampi(e.byLabel('g', c.gammaGreen), 10, 400);
            c.gammaBlue = clampi(e.byLabel('b', c.gammaBlue), 10, 400);
            ch.colors = true;
        } else if (k == "SCALE") {
            c.reductionRed = clampi(e.byLabel('r', c.reductionRed), 0, 255);
            c.reductionGreen = clampi(e.byLabel('g', c.reductionGreen), 0, 255);
            c.reductionBlue = clampi(e.byLabel('b', c.reductionBlue), 0, 255);
            ch.colors = true;
        } else if (k == "LED_WHITE") {
            // Extension: white balance of the WLED strip, as a colour temperature k{K}
            c.wledWhiteK = clampi(e.byLabel('k', c.wledWhiteK), 2000, 8000);
            c.wledTint = clampi(e.byLabel('t', c.wledTint), -50, 50);
            c.wledGain[0] = clampi(e.byLabel('r', c.wledGain[0]), 15, 100);
            c.wledGain[1] = clampi(e.byLabel('g', c.wledGain[1]), 15, 100);
            c.wledGain[2] = clampi(e.byLabel('b', c.wledGain[2]), 15, 100);
            ch.colors = true;
        } else if (k == "WLED_SCAN") {
            ch.wledScan = true;
        } else if (k == "ZONE_GAINS") {
            // Extension: l{r}{g}{b} t{...}{...}{...} r{...} b{...} in %, applied per side
            const char sides[4] = {'l', 't', 'r', 'b'};
            for (size_t gi = 0; gi < e.groups.size(); ++gi)
                for (int s = 0; s < 4; ++s)
                    if (e.groups[gi].label == sides[s])
                        for (int ch3 = 0; ch3 < 3 && gi + ch3 < e.groups.size(); ++ch3)
                            c.zoneGain[s][ch3] = clampi(toInt(e.groups[gi + ch3].value, 100), 0, 200);
            ch.colors = true;
        } else if (k == "COLORS_STABILIZATION") { c.colorsStabilization = clampi(e.num(0), 0, 100); ch.colors = true; }
        else if (k == "SCREEN_TYPE") { c.selectedScreenType = clampi(e.num(0), 0, 3); ch.misc = true; }
        else if (k == "TRACKING_POINTS") {
            const int j = e.byLabel('J', -1);
            if (j >= 1 && j <= 4) c.tvOrientation = j;
            // Corners: all 8 coordinates or nothing (a missing corner must not become (0, 0))
            static const char labels[] = "AZBYCXDV";
            int have = 0;
            for (int i = 0; i < 8; ++i) have += e.byLabel(labels[i], INT_MIN) != INT_MIN;
            if (have == 8) {
                auto pt = [&](char x, char y) { Point p; p.x = clampi(e.byLabel(x, 0), 0, 639); p.y = clampi(e.byLabel(y, 0), 0, 479); return p; };
                c.screenTrackA = pt('A', 'Z');
                c.screenTrackB = pt('B', 'Y');
                c.screenTrackC = pt('C', 'X');
                c.screenTrackD = pt('D', 'V');
                c.screenCalibrationState = 3;
            } else if (have > 0) {
                ch.ignored.push_back(k + " (coins incomplets)");
            }
            ch.screen = true;
        } else if (k == "CAPTURE_AREAS") {
            c.aSidesOffset = clampi(e.byLabel('Q', 0), 0, 100);
            c.aSidesWidth = clampi(e.byLabel('W', 0), 0, 100);
            c.aTopBottomOffset = clampi(e.byLabel('E', 0), 0, 100);
            c.aTopBottomWidth = clampi(e.byLabel('R', 0), 0, 100);
            ch.screen = true;
        } else if (k == "BLACK_BARS_DETECTION") { c.blackBars = flag(e); ch.screen = true; }
        else if (k == "CAMERA_HD") { c.cameraHd = flag(e); ch.screen = true; }
        else if (k == "LENS_DISTORTION") {
            c.lensDistortion = clampi(e.byLabel('k', 1000 + c.lensDistortion), 0, 1300) - 1000;
            c.lensCenterX = clampi(e.byLabel('x', c.lensCenterX), 2200, 4200); // missing: centre unchanged
            c.lensCenterY = clampi(e.byLabel('y', c.lensCenterY), 1400, 3400);
            ch.screen = true;
        }
        else if (k == "CAMERA_EXPERIMENTAL") {
            c.cameraGainR = clampi(e.byLabel('r', c.cameraGainR), 0, 200);
            c.cameraGainG = clampi(e.byLabel('g', c.cameraGainG), 0, 200);
            c.cameraGainB = clampi(e.byLabel('b', c.cameraGainB), 0, 200);
            c.gainRangeMin = clampi(e.byLabel('l', c.gainRangeMin), 0, 1023);
            c.gainRangeMax = clampi(e.byLabel('h', c.gainRangeMax), 0, 1023);
            if (c.gainRangeMin > c.gainRangeMax) std::swap(c.gainRangeMin, c.gainRangeMax); // min = max: gain locked
            ch.camera = true;
        } else if (k == "GAIN_REF") { c.gainRef = clampi(e.num(0), 1, 250); ch.camera = true;
        } else if (k == "DARK_BOOST") { // removed (no dark-scene compensation): accepted and ignored
        } else if (k == "DARK_FLOOR") { c.darkFloor = clampi(e.num(0), 0, 40); ch.camera = true;
        } else if (k == "DLP_PERIOD") { c.dlpPeriodUs = clampi(e.num(0), 0, 20000); ch.camera = true;
        } else if (k == "CAMERA_EXPOSURE") { c.cameraExposure = clampi(e.num(0), 50, 1000); ch.camera = true;
        } else if (k == "GAIN_SMOOTH") { c.gainSmoothing = clampi(e.num(0), 0, 10); ch.camera = true; }
        else if (k == "UPDATE_CAMERA_VIEW") ch.updateCameraView = true;
        else if (k == "GENERAL_PR_EYESTRAIN_DEADZONE") { c.generalEyestrainDeadzone = clampi(e.num(0), 0, 250); ch.profile = true; }
        else if (k == "GENERAL_PR_SMOOTHING") { c.generalSmoothing = clampi(e.num(0), 0, 30); ch.profile = true; }
        else if (k == "GENERAL_PR_MIX_RATIO") { c.generalMixingRatio = clampi(e.num(0), 0, 100); ch.profile = true; }
        else if (k == "GENERAL_PR_FPS") { c.generalFPS = clampi(e.num(0, 30), 5, 60); ch.profile = true; }
        else if (k == "USER_PR_EYESTRAIN_DEADZONE") { c.userEyestrainDeadzone = clampi(e.num(0), 0, 250); ch.profile = true; }
        else if (k == "USER_PR_SMOOTHING") { c.userSmoothing = clampi(e.num(0), 0, 30); ch.profile = true; }
        else if (k == "USER_PR_MIX_RATIO") { c.userMixingRatio = clampi(e.num(0), 0, 100); ch.profile = true; }
        else if (k == "USER_PR_FPS") { c.userFPS = clampi(e.num(0, 30), 5, 60); ch.profile = true; }
        else if (k == "THRESH_OFF") { c.turnOffThreshold = clampi(e.num(0), 0, 100); ch.profile = true; }
        else if (k == "THRESH_ON") { c.turnOnThreshold = clampi(e.num(0), 0, 100); ch.profile = true; }
        else if (k == "THRESH_LIGHT") { c.turnOnLightThreshold = clampi(e.num(0), 0, 100); ch.profile = true; }
        else if (k == "CALIB_DONE") { c.calibDone = clampi(e.num(0), 0, 255); ch.profile = true; }
        else if (k == "MOTION_STANDBY") {
            c.motionThreshold = clampi(e.byLabel('t', c.motionThreshold), 1, 20);
            c.idleOffSeconds = clampi(e.byLabel('s', c.idleOffSeconds), 10, 600);
            c.motionAdapt = e.byLabel('a', c.motionAdapt ? 1 : 0) != 0;
            c.motionMargin = clampi(e.byLabel('m', c.motionMargin), 0, 50);
            ch.profile = true;
        }
        else if (k == "WLED_OUTPUT") {
            c.wledHold = clampi(e.byLabel('h', c.wledHold), 30, 200);
            ch.colors = true;
        }
        else if (k == "LED_SMOOTH") {
            c.smoothLight = clampi(e.byLabel('l', c.smoothLight), 0, 500);
            c.smoothColour = clampi(e.byLabel('c', c.smoothColour), 0, 500);
            ch.profile = true;
        }
        else if (k == "MOOD_SPEED") { c.moodSpeed = clampi(e.num(0), 0, 200); ch.misc = true; }
        else if (k == "NIGHT_LIGHT") { c.nightLight = flag(e); ch.profile = true; }
        else if (k == "STANDBY_IN_DAYLIGHT") { c.standbyInDaylight = flag(e); ch.profile = true; }
        else if (k == "WORK_IN_DARK") { c.workInDark = flag(e); ch.profile = true; }
        else if (k == "APPLY_AUTOMATION_TO_ALL") { c.applyThresholdsToAllModes = flag(e); ch.profile = true; }
        else if (k == "SWITCH_TO_MOOD") { c.switchToMood = flag(e); ch.profile = true; }
        else if (k == "AUTO_OFF_MOOD") { c.moodAutoOff = flag(e); ch.profile = true; }
        else if (k == "NETWORK_PING") { c.pingLocal = e.byLabel('n', 1) != 0; c.pingInternet = e.byLabel('i', 1) != 0; ch.misc = true; }
        else if (k == "CONNECTION_PROP") {
            if (e.groups.size() >= 2 && !e.groups[0].value.empty()) { ch.ssid = e.groups[0].value; ch.password = e.groups[1].value; ch.network = true; }
            else ch.ignored.push_back(k + " (SSID manquant)");
        } else if (k == "CONNECTION_SEALED") {
            if (e.groups.size() >= 3) {
                ch.sealedPub = e.groups[0].value; ch.sealedIv = e.groups[1].value; ch.sealedData = e.groups[2].value;
                ch.sealedNetwork = true;
            } else ch.ignored.push_back(k + " (3 groups expected)");
        } else if (k == "SET_CURRENT_TIME") { if (!e.groups.empty()) ch.date = e.groups[0].value; }
        else if (k == "SET_CLOCK") { if (!e.groups.empty()) ch.clock = e.groups[0].value; }
        else if (k == "SET_TIMEZONE") { if (!e.groups.empty()) ch.timezone = e.groups[0].value; }
        else if (k == "HUE_ENABLED") { c.hueEnabled = flag(e); ch.hue = true; }
        else if (k == "HUE_BRIGHT_VAL") { c.hueBrigthness = clampi(e.num(0), 0, 100); ch.hue = true; }
        else if (k == "HUE_DEAD_VAL") { c.hueDeadZone = clampi(e.num(0), 0, 145); ch.hue = true; }
        else if (k == "HUE_SMOOTHING_VAL") { c.hueSmoothing = clampi(e.num(0), 0, 20); ch.hue = true; }
        else if (k == "HUE_LIGHTS") {
            // h{name}{id}{start}{end}{x}{y}{w}{h} per light (w, h: size of its picture zone, AmbiVision Open): a group labelled "h" opens a light
            std::vector<HueLight> lights;
            for (size_t gi = 0; gi < e.groups.size(); ++gi) {
                if (e.groups[gi].label != 'h' || gi + 3 >= e.groups.size()) continue;
                HueLight l;
                l.name = e.groups[gi].value;
                l.id = toInt(e.groups[gi + 1].value);
                l.from = clampi(toInt(e.groups[gi + 2].value), 0, 100);
                l.to = clampi(toInt(e.groups[gi + 3].value), 0, 100);
                if (gi + 5 < e.groups.size() && e.groups[gi + 4].label == 0 && e.groups[gi + 5].label == 0) {
                    l.x = toInt(e.groups[gi + 4].value);
                    l.y = toInt(e.groups[gi + 5].value);
                }
                if (gi + 7 < e.groups.size() && e.groups[gi + 6].label == 0 && e.groups[gi + 7].label == 0) {
                    l.w = clampi(toInt(e.groups[gi + 6].value), 0, 1000);
                    l.h = clampi(toInt(e.groups[gi + 7].value), 0, 1000);
                } else { // a remote that does not know the sizes: they are kept
                    for (const HueLight &old : c.hueLights)
                        if (old.id == l.id) { l.w = old.w; l.h = old.h; }
                }
                // Invalid light id: ignored (otherwise requests to /lights/0 in a loop)
                if (l.id <= 0) { ch.ignored.push_back(k + " (light without id)"); continue; }
                if (lights.size() < 50) lights.push_back(l); // a bridge handles at most 50 lights
            }
            c.hueLights = lights;
            ch.hue = true;
        } else if (k == "FIRMWARE_AUTO_UPDATE") { c.autoUpdate = flag(e); ch.maintenance = true; }
        else if (k == "UPDATE_FIRMWARE") ch.updateFirmware = true;
        else if (k == "SET_DEFAULT") ch.factoryReset = true;
        else if (k == "SEND_DUMP_FILES") ch.sendDumpFiles = true;
        else if (k == "DEBUG_OUTPUTS_ON_NOW") ch.debugOutputs = true;
        else if (k == "DEBUG_LOG") {
            // Extension: persistent detailed log (0 = warnings and errors only)
            const int v = e.num(0, -1);
            if (v == 0 || v == 1) { c.debugLog = v == 1; ch.debugLog = true; }
            else ch.ignored.push_back(k + " (0 ou 1 attendu)");
        }
        else if (k == "PROGRAM_REMOTE_START") ch.programRemote = true;
        else if (k == "RESTART_MAGIC_LINK_POSITION") ch.restartMagicLink = true;
        // Extensions
        else if (k == "SSH_ENABLED") { c.sshEnabled = flag(e); ch.maintenance = true; }
        else if (k == "UPDATE_URL") {
            const std::string u = e.groups.empty() ? "" : e.groups[0].value;
            if (u.empty() || u.compare(0, 7, "http://") == 0 || u.compare(0, 8, "https://") == 0) { c.updateUrl = u; ch.maintenance = true; }
            else ch.ignored.push_back(k + " (URL http(s) attendue)");
        } else if (k == "SSH_PASSWORD") {
            // {new} or {new}{old}; the content never appears in the refusal reason (logged)
            const std::string pw = e.groups.empty() ? "" : e.groups[0].value;
            const std::string old = e.groups.size() >= 2 ? e.groups[1].value : "";
            if (e.groups.size() > 2) ch.ignored.push_back(k + " (refused: {new} or {new}{old} expected)");
            else if (!validSshPassword(pw) || (!old.empty() && !validSshPassword(old)))
                ch.ignored.push_back(k + " (refused: 8 to 64 printable ASCII characters, no space or brace)");
            else { ch.sshPassword = true; ch.sshPasswordValue = pw; ch.sshPasswordOld = old; }
        } else if (k == "MAGIC_LINK_WIFI") { c.magicLinkStartupMode = flag(e) ? 1 : 0; ch.magicLink = true; }
        else if (k == "MAGIC_LINK_ADDR") {
            const std::string a = e.groups.empty() ? "" : e.groups[0].value;
            bool ok = a.size() == 17;
            for (size_t i = 0; ok && i < a.size(); ++i) ok = (i % 3 == 2) ? a[i] == ':' : std::isxdigit((unsigned char)a[i]) != 0;
            if (ok || a.empty()) { c.magicLinkAddr = a; ch.magicLink = true; }
            else ch.ignored.push_back(k + " (adresse invalide)");
        } else if (k == "WLED") {
            // e{0|1} a{IPv4}: each group optional; an address is required to enable
            std::string a = c.wledAddr, mac = c.wledMac;
            bool addrOk = true, macGiven = false;
            for (const Group &g : e.groups)
                if (g.label == 'm') {
                    macGiven = true;
                    mac.clear();
                    for (char ch2 : g.value)
                        if (std::isxdigit((unsigned char)ch2)) mac += char(std::tolower((unsigned char)ch2));
                    if (mac.size() != 12) mac.clear();
                }
            for (const Group &g : e.groups)
                if (g.label == 'a') {
                    uint32_t ip = 0;
                    addrOk = g.value.empty() || validIPv4(g.value, ip);
                    a = g.value;
                }
            const bool en = e.byLabel('e', c.wledEnabled ? 1 : 0) != 0;
            if (!addrOk) ch.ignored.push_back(k + " (IPv4 address expected)");
            else if (en && a.empty()) ch.ignored.push_back(k + " (no address)");
            else {
                // a new address without m{}: the stored identity belongs to the previous controller
                if (!macGiven && a != c.wledAddr) mac.clear();
                c.wledAddr = a;
                c.wledMac = mac;
                c.wledEnabled = en;
                // back to the MagicLink with more LEDs than it can drive: spread its maximum over the sides
                if (!en && ledTotal(c) > int(MAGICLINK_MAX_LEDS)) {
                    autoDistributeLeds(c, MAGICLINK_MAX_LEDS, c.cOffsetLED > 0);
                    ch.leds = true;
                }
                ch.magicLink = true;
            }
        } else if (k == "IR_CLEAR") {
            c.irChangeMode = c.irChangeMode2 = c.irChangeSubmode = c.irChangeSubmode2 = c.irDisable = c.irDisable2 = 0;
            ch.maintenance = true;
        }
        else ch.ignored.push_back(k);
    }
    return ch;
}

// Free text (network name, light name...) copied into the answer: no brace or newline,
// otherwise the remote would split the frame wrongly.
static std::string clean(const std::string &s)
{
    std::string o;
    o.reserve(s.size());
    for (char ch : s)
        if (ch != '{' && ch != '}' && ch != '\n' && ch != '\r') o += ch;
    return o;
}

std::string settingsFrame(const DeviceConfig &c, const Runtime &rt)
{
    Out o;
    o.s.reserve(2048 + 96 * c.hueLights.size());
    auto b = [](bool v) { return v ? 1 : 0; };
    o << PREFIX;
    o << "CURRENT_MODES=" << c.currentMode << c.captureMode << c.moodMode << c.audioMode << "\n";
    o << " MOOD_COLORS= r{" << c.currentMoodColorR << "} g{" << c.currentMoodColorG << "} b{" << c.currentMoodColorB << "}\n";
    o << " CAPTURE_AREAS= Q{" << c.aSidesOffset << "} W{" << c.aSidesWidth << "} E{" << c.aTopBottomOffset << "} R{" << c.aTopBottomWidth << "}\n";
    o << " LEDS_COUNT= u{" << b(c.userDefinedNumberOfLeds) << "} l{" << c.cLeftLED << "} t{" << c.cTopLED << "} r{" << c.cRightLED
      << "} b{" << c.cBottomLED << "} o{" << c.cOffsetLED << "}\n";
    o << " LEDS_TYPE= {" << c.cLEDtype << "}\n";
    o << " BRIGHTNESS= l{" << c.cLeftBrightness << "} t{" << c.cTopBrightness << "} r{" << c.cRightBrightness << "} b{" << c.cBottomBrightness << "}\n";
    o << " GAMMAS= r{" << c.gammaRed << "} g{" << c.gammaGreen << "} b{" << c.gammaBlue << "}\n";
    o << " SCALE= r{" << c.reductionRed << "} g{" << c.reductionGreen << "} b{" << c.reductionBlue << "}\n";
    o << " LED_WHITE= k{" << c.wledWhiteK << "} t{" << c.wledTint << "} r{" << c.wledGain[0] << "} g{" << c.wledGain[1] << "} b{" << c.wledGain[2] << "}\n";
    o << " ZONE_GAINS=";
    const char sides[4] = {'l', 't', 'r', 'b'};
    for (int s = 0; s < 4; ++s) o << " " << sides[s] << "{" << c.zoneGain[s][0] << "}{" << c.zoneGain[s][1] << "}{" << c.zoneGain[s][2] << "}";
    o << "\n";
    o << " HUE_ENABLED={" << b(c.hueEnabled) << "}\n";
    o << " HUE_DEAD_VAL= {" << c.hueDeadZone << "}\n";
    o << " HUE_BRIGHT_VAL= {" << c.hueBrigthness << "}\n";
    o << " HUE_SMOOTHING_VAL= {" << c.hueSmoothing << "}\n";
    o << " COLORS_STABILIZATION= {" << c.colorsStabilization << "}\n";
    o << " WALL_SELECTED_COLOR= {" << c.wallManualColor << "}\n";
    o << " SCREEN_CALIB_STATE= {" << c.screenCalibrationState << "}\n";
    o << " WORK_IN_DARK= {" << b(c.workInDark) << "}\n";
    o << " STANDBY_IN_DAYLIGHT= {" << b(c.standbyInDaylight) << "}\n";
    o << " CAMERA_EXPOSURE= {" << c.cameraExposure << "}\n";
    o << " DLP_PERIOD= {" << c.dlpPeriodUs << "}\n";
    o << " GAIN_REF= {" << c.gainRef << "}\n";
    o << " DARK_FLOOR= {" << c.darkFloor << "}\n";
    o << " GAIN_SMOOTH= {" << c.gainSmoothing << "}\n";
    o << " THRESH_OFF= {" << c.turnOffThreshold << "}\n";
    o << " THRESH_ON= {" << c.turnOnThreshold << "}\n";
    o << " THRESH_LIGHT= {" << c.turnOnLightThreshold << "}\n";
    o << " CALIB_DONE= {" << c.calibDone << "}\n";
    o << " WLED_OUTPUT= h{" << c.wledHold << "}\n";
    o << " LED_SMOOTH= l{" << c.smoothLight << "} c{" << c.smoothColour << "}\n";
    o << " MOTION_STANDBY= t{" << c.motionThreshold << "} s{" << c.idleOffSeconds << "} a{" << b(c.motionAdapt) << "} m{"
      << c.motionMargin << "}\n";
    o << " TRACKING_POINTS= J{" << c.tvOrientation << "} A{" << c.screenTrackA.x << "} Z{" << c.screenTrackA.y << "} B{"
      << c.screenTrackB.x << "} Y{" << c.screenTrackB.y << "} C{" << c.screenTrackC.x << "} X{" << c.screenTrackC.y << "} D{"
      << c.screenTrackD.x << "} V{" << c.screenTrackD.y << "}\n";
    o << " CAMERA_EXPERIMENTAL= r{" << c.cameraGainR << "} g{" << c.cameraGainG << "} b{" << c.cameraGainB << "} l{"
      << c.gainRangeMin << "} h{" << c.gainRangeMax << "}\n";
    o << " NETWORK_PING= n{" << b(c.pingLocal) << "} i{" << b(c.pingInternet) << "}\n";
    o << " MOOD_SPEED= {" << c.moodSpeed << "}\n";
    o << " NIGHT_LIGHT= {" << b(c.nightLight) << "}\n";
    o << " OVERALL_BRIGHTNESS= {" << c.overallBrigthness << "}\n";
    o << " LINK_QUALITY= {" << rt.linkQuality << "}\n";
    if (!rt.networkName.empty()) o << " NETWORK_NAME= {" << clean(rt.networkName) << "}\n";
    // Device time (UTC, seconds) + time zone + synchronised over the Internet: shown by the remote
    if (rt.timeEpoch > 0) o << " DEVICE_TIME= {" << std::to_string(rt.timeEpoch) << "} {" << clean(rt.timezone) << "} {" << (rt.ntpSynced ? 1 : 0) << "}\n";
    // The original firmware wrote "NEED_SYSTEM_Time", which the app (indexOf('NEED_SYSTEM_TIME')) never
    // saw: the time was never sent back. Spelling expected by the app.
    if (rt.needSystemTime) o << " NEED_SYSTEM_TIME\n";
    o << " USER_PR_EYESTRAIN_DEADZONE= {" << c.userEyestrainDeadzone << "}\n";
    o << " USER_PR_SMOOTHING= {" << c.userSmoothing << "}\n";
    o << " GENERAL_PR_EYESTRAIN_DEADZONE= {" << c.generalEyestrainDeadzone << "}\n";
    o << " GENERAL_PR_SMOOTHING= {" << c.generalSmoothing << "}\n";
    o << " USER_PR_FPS= {" << c.userFPS << "}\n";
    o << " GENERAL_PR_FPS= {" << c.generalFPS << "}\n";
    o << " USER_PR_MIX_RATIO= {" << c.userMixingRatio << "}\n";
    o << " GENERAL_PR_MIX_RATIO= {" << c.generalMixingRatio << "}\n";
    o << " FIRMWARE_AUTO_UPDATE= {" << b(c.autoUpdate) << "}\n";
    o << " SCREEN_TYPE= {" << c.selectedScreenType << "}\n";
    o << " APPLY_AUTOMATION_TO_ALL= {" << b(c.applyThresholdsToAllModes) << "}\n";
    o << " AUTO_OFF_MOOD={" << b(c.moodAutoOff) << "}\n";
    o << " BLACK_BARS_DETECTION={" << b(c.blackBars) << "}\n";
    o << " CAMERA_HD={" << b(c.cameraHd) << "}\n";
    o << " LENS_DISTORTION= k{" << (1000 + c.lensDistortion) << "} x{" << c.lensCenterX << "} y{" << c.lensCenterY << "}\n";
    o << " SWITCH_TO_MOOD={" << b(c.switchToMood) << "}\n";
    if (!rt.version.empty()) o << " VERSION= {" << clean(rt.version) << "}\n";
    if (rt.build > 0) o << " BUILD= {" << rt.build << "}\n";
    o << " SSH_ENABLED= {" << b(c.sshEnabled) << "}\n";
    o << " SSH_PASSWORD_SET= {" << b(rt.sshPasswordSet) << "}\n";
    if (rt.sshSeq > 0) o << " SSH_PASSWORD_RESULT= {" << rt.sshSeq << "}{" << rt.sshCode << "}\n";
    if (!rt.wifiSeal.empty()) o << " WIFI_SEAL= {" << clean(rt.wifiSeal) << "}\n";
    o << " UPDATE_URL= {" << clean(c.updateUrl) << "}\n";
    // always sent ("idle" when nothing happens), so that the remote never keeps a former state
    o << " UPDATE_STATE= {" << (rt.updateState.empty() ? std::string("idle") : clean(rt.updateState)) << "}\n";
    o << " MAGIC_LINK_WIFI= {" << c.magicLinkStartupMode << "}\n";
    o << " MAGIC_LINK_ADDR= {" << clean(c.magicLinkAddr) << "}" << (rt.magicLinkSearch ? " s{1}" : "") << "\n";
    o << " WLED= e{" << b(c.wledEnabled) << "} a{" << clean(c.wledAddr) << "} o{" << b(rt.wledOnline) << "} n{"
      << std::max(0, rt.wledLeds) << "} v{" << clean(rt.wledVersion) << "}\n";
    if (rt.wledScanState > 0) {
        o << " WLED_FOUND= s{" << (rt.wledScanState == 1 ? 1 : 0) << "}";
        for (const WledFound &f : rt.wledFound) {
            std::string nm = clean(f.name);
            for (char &ch2 : nm) if (ch2 == '|') ch2 = ' ';
            o << " d{" << clean(f.ip) << "|" << nm << "|" << f.leds << "|" << clean(f.mac) << "}";
        }
        o << "\n";
    }
    o << " DEBUG_LOG= {" << b(c.debugLog) << "} a{" << b(rt.debugActive) << "}\n";
    if (rt.syncValid)
        o << " SYNC_STATS= m{" << std::max(0, rt.syncFps) << "}{" << std::max(0, rt.syncFrameMs) << "}{"
          << std::max(0, rt.syncAgeMs) << "}{0}{" << std::max(0, rt.syncPacketPause) << "} c{" << std::max(0, rt.camFps)
          << "}{" << std::max(0, rt.camProcMs10) << "}{" << std::max(0, rt.camAgeMs) << "}{" << std::max(0, rt.camOutFps) << "}\n";
    o << " IR_CODES= m{" << c.irChangeMode << "}{" << c.irChangeMode2 << "} s{" << c.irChangeSubmode << "}{"
      << c.irChangeSubmode2 << "} d{" << c.irDisable << "}{" << c.irDisable2 << "}\n";
    if (rt.irProgramming) o << " IR_PROGRAMMING= {" << rt.irProgramming << "}\n";
    if (rt.motionValid)
        o << " MOTION_LIVE= m{" << rt.motionM100 << "} f{" << rt.motionFloor100 << "} t{" << rt.motionThr100 << "} a{"
          << (rt.motionActive ? 1 : 0) << "} g{" << rt.motionGain << "}\n";
    if (rt.mirePort > 0) o << " MIRE= {" << rt.mireColour << "} p{" << rt.mirePort << "} a{" << std::to_string(rt.mireSeq) << "}\n";
    if (rt.castRunning) {
        o << " CAST= d{" << protoText(rt.castId) << "} n{" << protoText(rt.castName) << "} s{" << protoText(rt.castState) << "} q{"
          << std::to_string(rt.castShown) << "} e{" << protoText(rt.castError) << "}\n";
        o << " CAST_FOUND= s{" << b(rt.castScanning) << "}";
        for (const Runtime::CastFound &d : rt.castFound)
            o << " d{" << protoText(d.id) << "|" << protoText(d.name) << "|" << protoText(d.model) << "}";
        o << "\n";
    }
    if (rt.calibActive || rt.calibDone)
    {
        o << " CALIBRATION= a{" << (rt.calibActive ? 1 : 0) << "} s{" << rt.calibStep << "} {" << rt.calibPct << "} c{" << rt.calibCode
          << "} w{" << (rt.calibWaiting ? 1 : 0) << "}\n";
        if (rt.calibWaiting) o << " CALIBRATION_ASK= {" << protoText(rt.calibAsk) << "}\n";
        if (!rt.calibLog.empty()) {
            o << " CALIBRATION_LOG= {";
            for (size_t i = 0; i < rt.calibLog.size(); ++i) o << (i ? "|" : "") << protoText(rt.calibLog[i]);
            o << "}\n";
        }
    }
    if (rt.matterInstalled) {
        std::string code;
        for (char ch2 : rt.matterCode) if (ch2 >= '0' && ch2 <= '9') code += ch2;
        std::string qr;
        for (char ch2 : rt.matterQr)
            if ((ch2 >= '0' && ch2 <= '9') || (ch2 >= 'A' && ch2 <= 'Z') || ch2 == '-' || ch2 == '.' || ch2 == ':') qr += ch2;
        o << " MATTER= r{" << b(rt.matterRunning) << "} p{" << b(rt.matterPaired) << "} f{" << std::max(0, rt.matterFabrics)
          << "} m{" << code << "} q{" << qr << "}\n";
    }
    // HUE_LIGHTS last: its body extends up to the next key
    o << " HUE_LIGHTS=";
    for (const HueLight &l : c.hueLights)
        o << "h{" << clean(l.name) << "}{" << l.id << "}{" << l.from << "}{" << l.to << "}{" << l.x << "}{" << l.y << "}{" << l.w << "}{" << l.h << "}\n";
    o << "\n";
    return std::move(o.s);
}

bool mergeHueLights(std::vector<HueLight> &lights, std::vector<std::pair<int, std::string>> bridge)
{
    std::sort(bridge.begin(), bridge.end(), [](const auto &a, const auto &b) { return a.first < b.first; });
    std::vector<HueLight> out;
    out.reserve(std::min<size_t>(bridge.size(), 50));
    for (const auto &b : bridge) {
        if (b.first <= 0 || out.size() >= 50) continue;
        if (!out.empty() && out.back().id == b.first) continue; // doublon
        HueLight l;
        const auto it = std::find_if(lights.begin(), lights.end(), [&](const HueLight &x) { return x.id == b.first; });
        if (it != lights.end()) l = *it;
        l.id = b.first;
        if (!b.second.empty()) l.name = b.second;
        if (l.name.empty()) l.name = "Light " + std::to_string(b.first);
        out.push_back(std::move(l));
    }
    auto same = [](const HueLight &a, const HueLight &b) {
        return a.id == b.id && a.name == b.name && a.from == b.from && a.to == b.to && a.x == b.x && a.y == b.y && a.w == b.w && a.h == b.h;
    };
    const bool changed = out.size() != lights.size() || !std::equal(out.begin(), out.end(), lights.begin(), same);
    if (changed) lights.swap(out);
    return changed;
}

bool autoDistributeLeds(DeviceConfig &c, int total, bool startsFromMiddle)
{
    if (total <= 0) return false;
    // Exact port of the original app (public/protocol.js autoDistributeLeds, same floats):
    // half of the total; top/bottom = half / 1.5625; sides = the rest; rounding goes to the bottom.
    const double half = total / 2.0;
    const double tb = half / 1.5625;
    const double side = half - tb;
    const int left = int(std::floor(side)), right = left, top = int(std::floor(tb));
    const int bottom = int(std::floor(tb)) + (total - (left + right + 2 * int(std::floor(tb))));
    const int offset = startsFromMiddle ? bottom / 2 : 0;
    const bool changed = c.cLeftLED != left || c.cTopLED != top || c.cRightLED != right || c.cBottomLED != bottom ||
                         c.cOffsetLED != offset || !c.userDefinedNumberOfLeds;
    c.cLeftLED = left;
    c.cTopLED = top;
    c.cRightLED = right;
    c.cBottomLED = bottom;
    c.cOffsetLED = offset;
    c.userDefinedNumberOfLeds = true;
    return changed;
}

bool validIPv4(const std::string &s, uint32_t &ip)
{
    // strict a.b.c.d: 4 decimal parts of 1 to 3 digits, each <= 255
    uint32_t v = 0;
    int parts = 0;
    size_t i = 0;
    while (parts < 4) {
        size_t j = i;
        unsigned n = 0;
        while (j < s.size() && j - i < 3 && s[j] >= '0' && s[j] <= '9') n = n * 10 + unsigned(s[j++] - '0');
        if (j == i || n > 255) return false;
        v = v << 8 | n;
        ++parts;
        i = j;
        if (parts < 4) {
            if (i >= s.size() || s[i] != '.') return false;
            ++i;
        }
    }
    if (i != s.size()) return false;
    ip = v;
    return true;
}

void sanitize(DeviceConfig &c)
{
    const DeviceConfig d;
    // Enumerated value outside the list: default value; continuous value: clamped into its bounds
    auto pick = [](int &v, int lo, int hi, int def) { if (v < lo || v > hi) v = def; };
    auto cl = [](int &v, int lo, int hi) { v = clampi(v, lo, hi); };
    pick(c.currentMode, MODE_CAPTURE, MODE_OFF, d.currentMode);
    pick(c.prevMode, MODE_CAPTURE, MODE_OFF, d.prevMode);
    pick(c.preprevMode, MODE_CAPTURE, MODE_AUDIO, d.preprevMode); // never "off": switching on would be impossible
    pick(c.captureMode, 1, 5, d.captureMode);
    pick(c.moodMode, 1, 5, d.moodMode);
    pick(c.audioMode, 1, 5, d.audioMode);
    cl(c.currentMoodColorR, 0, 255); cl(c.currentMoodColorG, 0, 255); cl(c.currentMoodColorB, 0, 255);
    cl(c.moodSpeed, 0, 200);
    const int maxl = maxLeds(c);
    cl(c.cLeftLED, 0, maxl); cl(c.cTopLED, 0, maxl); cl(c.cRightLED, 0, maxl); cl(c.cBottomLED, 0, maxl);
    if (ledTotal(c) > maxl) autoDistributeLeds(c, maxl, c.cOffsetLED > 0);
    if (ledTotal(c) > maxl) c.cLeftLED = c.cTopLED = c.cRightLED = c.cBottomLED = 0; // not distributable: none
    const int total = ledTotal(c);
    cl(c.cOffsetLED, 0, std::max(0, total - 1));
    pick(c.cLEDtype, 1, 2, d.cLEDtype);
    cl(c.cLeftBrightness, 0, 100); cl(c.cTopBrightness, 0, 100); cl(c.cRightBrightness, 0, 100); cl(c.cBottomBrightness, 0, 100);
    cl(c.overallBrigthness, 0, 100);
    cl(c.gammaRed, 10, 400); cl(c.gammaGreen, 10, 400); cl(c.gammaBlue, 10, 400);
    cl(c.reductionRed, 0, 255); cl(c.reductionGreen, 0, 255); cl(c.reductionBlue, 0, 255);
    cl(c.wallManualColor, 0, 17);
    cl(c.colorsStabilization, 0, 100);
    cl(c.wledWhiteK, 2000, 8000);
    cl(c.wledTint, -50, 50);
    for (int &g : c.wledGain) cl(g, 15, 100);
    for (auto &side : c.zoneGain)
        for (int &g : side) cl(g, 0, 200);
    for (Point *pt : {&c.screenTrackA, &c.screenTrackB, &c.screenTrackC, &c.screenTrackD}) {
        cl(pt->x, 0, 639);
        cl(pt->y, 0, 479);
    }
    pick(c.tvOrientation, 1, 4, d.tvOrientation);
    cl(c.screenCalibrationState, 0, 3);
    pick(c.selectedScreenType, 0, 3, d.selectedScreenType);
    cl(c.aSidesOffset, 0, 100); cl(c.aSidesWidth, 0, 100); cl(c.aTopBottomOffset, 0, 100); cl(c.aTopBottomWidth, 0, 100);
    cl(c.cameraGainR, 0, 200); cl(c.cameraGainG, 0, 200); cl(c.cameraGainB, 0, 200);
    cl(c.gainRangeMin, 0, 1023); cl(c.gainRangeMax, 0, 1023);
    if (c.gainRangeMin > c.gainRangeMax) std::swap(c.gainRangeMin, c.gainRangeMax);
    cl(c.gainSmoothing, 0, 10); cl(c.cameraExposure, 50, 1000); cl(c.dlpPeriodUs, 0, 20000); cl(c.gainRef, 1, 250); cl(c.darkFloor, 0, 40);
    cl(c.generalEyestrainDeadzone, 0, 250); cl(c.userEyestrainDeadzone, 0, 250);
    cl(c.generalSmoothing, 0, 30); cl(c.userSmoothing, 0, 30);
    cl(c.generalMixingRatio, 0, 100); cl(c.userMixingRatio, 0, 100);
    pick(c.generalFPS, 5, 60, d.generalFPS); pick(c.userFPS, 5, 60, d.userFPS);
    cl(c.turnOffThreshold, 0, 100); cl(c.turnOnThreshold, 0, 100); cl(c.turnOnLightThreshold, 0, 100);
    cl(c.calibDone, 0, 255); cl(c.motionThreshold, 1, 20); cl(c.idleOffSeconds, 10, 600); cl(c.motionMargin, 0, 50);
    cl(c.lensDistortion, -1000, 300); cl(c.lensCenterX, 2200, 4200); cl(c.lensCenterY, 1400, 3400);
    cl(c.smoothLight, 0, 500); cl(c.smoothColour, 0, 500); cl(c.wledHold, 30, 200);
    cl(c.hueBrigthness, 0, 100); cl(c.hueDeadZone, 0, 145); cl(c.hueSmoothing, 0, 20);
    std::vector<HueLight> lights;
    for (HueLight l : c.hueLights) {
        if (l.id <= 0 || lights.size() >= 50) continue;
        cl(l.from, 0, 100);
        cl(l.to, 0, 100);
        cl(l.w, 0, 1000);
        cl(l.h, 0, 1000);
        lights.push_back(l);
    }
    c.hueLights.swap(lights);
    pick(c.magicLinkStartupMode, 0, 1, d.magicLinkStartupMode);
}

void sortTrackingPoints(Point p[4])
{
    double cx = 0, cy = 0;
    for (int i = 0; i < 4; ++i) { cx += p[i].x; cy += p[i].y; }
    cx /= 4; cy /= 4;
    int best = 0;
    double bestD = 9e8;
    for (int i = 0; i < 4; ++i) {
        const double d = std::hypot(double(p[i].x), double(p[i].y) - 480);
        if (d < bestD) { bestD = d; best = i; }
    }
    std::swap(p[0], p[best]);
    // nearFirst(a, b) > 0 <=> a after b; stable sort like Array.prototype.sort (recent engines)
    auto after = [cx, cy](const Point &a, const Point &b) {
        const double ax = a.x - cx, bx = b.x - cx;
        if (ax >= 0 && bx < 0) return true;
        if (ax < 0 && bx >= 0) return false;
        if (ax == 0 && bx == 0) {
            if (a.y - cy >= 0 || b.y - cy >= 0) return a.y > b.y;
            return b.y > a.y;
        }
        const double det = ax * (b.y - cy) - bx * (a.y - cy);
        if (det < 0) return true;
        if (det > 0) return false;
        const double d1 = ax * ax + (a.y - cy) * (a.y - cy), d2 = bx * bx + (b.y - cy) * (b.y - cy);
        return d1 > d2;
    };
    std::stable_sort(p, p + 4, [&](const Point &a, const Point &b) { return after(b, a); });
}

std::string pingReply(const std::string &name, long id, int fw, bool ok)
{
    Out o;
    o.s.reserve(64 + name.size());
    o << PREFIX << '(' << name << ") ";
    if (ok) o << "MagicLink(" << id << 'v' << fw << ")\n";
    else o << "MagicLink not found\n";
    return std::move(o.s);
}

std::string calibResult(const DeviceConfig &c)
{
    Out o;
    o.s.reserve(96);
    o << "Calib_resultJ{" << c.tvOrientation << "} A{" << c.screenTrackA.x << "} Z{" << c.screenTrackA.y << "} B{"
      << c.screenTrackB.x << "} Y{" << c.screenTrackB.y << "} C{" << c.screenTrackC.x << "} X{" << c.screenTrackC.y << "} D{"
      << c.screenTrackD.x << "} V{" << c.screenTrackD.y << "}";
    return std::move(o.s);
}

} // namespace rp

std::string rp::protoText(const std::string &u)
{
    std::string o;
    for (size_t i = 0; i < u.size(); ++i) {
        const unsigned char c = u[i];
        if (c < 0x80) {
            if (c == '{' || c == '}') o += c == '{' ? '(' : ')';
            else if (c == '|' || c == '\n' || c == '\r') o += ' ';
            else o += char(c);
        } else if ((c & 0xE0) == 0xC0 && i + 1 < u.size()) {
            const unsigned cp = (unsigned(c & 0x1F) << 6) | (unsigned(u[i + 1]) & 0x3F);
            o += cp <= 0xFF ? char(cp) : '?';
            ++i;
        } else if ((c & 0xF0) == 0xE0 && i + 2 < u.size()) {
            const unsigned cp = (unsigned(c & 0x0F) << 12) | ((unsigned(u[i + 1]) & 0x3F) << 6) | (unsigned(u[i + 2]) & 0x3F);
            if (cp == 0x2013 || cp == 0x2014 || cp == 0x2212) o += '-';
            else if (cp == 0x2026) o += "...";
            else if (cp == 0x2019) o += '\'';
            else if (cp == 0x202F || cp == 0x00A0) o += ' ';
            else o += '?';
            i += 2;
        } else {
            o += '?';
        }
    }
    return o;
}
