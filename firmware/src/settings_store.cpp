#include <type_traits>
#include "settings_store.h"
#include "core/ini.h"
#include "log.h"
#include "remote_proto.h"
#include "system.h"
#include <climits>
#include <cstdio>
#include <map>
#include <sstream>

namespace store {

std::string defaultPath()
{
    const std::string env = sys::env("AMBI_SETTINGS");
    return env.empty() ? std::string("/home/lufa/ZXY_AmbiVisionPRO_Settings") : env;
}

static const char SECTION[] = "DeviceSettings";

#define AMBI_INTS(X) \
    X(currentMode) X(prevMode) X(captureMode) X(moodMode) X(audioMode) X(currentMoodColorR) X(currentMoodColorG) \
    X(currentMoodColorB) X(moodSpeed) X(cLeftLED) X(cTopLED) X(cRightLED) X(cBottomLED) X(cOffsetLED) X(cLEDtype) \
    X(cLeftBrightness) X(cTopBrightness) X(cRightBrightness) X(cBottomBrightness) X(overallBrigthness) X(gammaRed) \
    X(gammaGreen) X(gammaBlue) X(reductionRed) X(reductionGreen) X(reductionBlue) X(wallMode) X(wallManualColor) \
    X(colorsStabilization) X(tvOrientation) X(screenCalibrationState) X(selectedScreenType) X(aSidesOffset) \
    X(aSidesWidth) X(aTopBottomOffset) X(aTopBottomWidth) X(cameraGainR) X(cameraGainG) X(cameraGainB) \
    X(gainRangeMin) X(gainRangeMax) X(gainSmoothing) X(cameraExposure) X(dlpPeriodUs) X(gainRef) X(darkFloor) X(generalEyestrainDeadzone) X(generalSmoothing) \
    X(generalMixingRatio) X(generalFPS) X(userEyestrainDeadzone) X(userSmoothing) X(userMixingRatio) X(userFPS) \
    X(turnOffThreshold) X(turnOnThreshold) X(turnOnLightThreshold) X(hueBrigthness) X(hueDeadZone) X(hueSmoothing) \
    X(magicLinkStartupMode) X(irChangeMode) X(irChangeMode2) X(irChangeSubmode) X(irChangeSubmode2) X(irDisable) \
    X(irDisable2) X(preprevMode) X(motionThreshold) X(idleOffSeconds) X(motionMargin) X(lensDistortion) \
    X(lensCenterX) X(lensCenterY) X(calibDone) X(smoothLight) X(smoothColour) X(wledHold)
#define AMBI_BOOLS(X) \
    X(userDefinedNumberOfLeds) X(blackBars) X(cameraHd) X(nightLight) X(standbyInDaylight) X(workInDark) \
    X(applyThresholdsToAllModes) X(switchToMood) X(moodAutoOff) X(pingLocal) X(pingInternet) X(autoUpdate) X(hueEnabled) \
    X(sshEnabled) X(debugLog) X(motionAdapt) X(wledEnabled)
#define AMBI_STRINGS(X) X(hueUser) X(hueBridge) X(magicLinkAddr) X(updateUrl) X(wledAddr) X(wledMac)
#define AMBI_POINTS(X) X(screenTrackA) X(screenTrackB) X(screenTrackC) X(screenTrackD)

// Fingerprint of everything saved: a save identical to the previous one is skipped (flash wear: every photo,
// settings ping or released slider would otherwise trigger a write)
// each key in the list of its type (an int in the bools would be written "true" and read back as 1)
#define CHECK_INT(k) static_assert(std::is_same_v<decltype(DeviceConfig::k), int>, #k " is not an int");
#define CHECK_BOOL(k) static_assert(std::is_same_v<decltype(DeviceConfig::k), bool>, #k " is not a bool");
AMBI_INTS(CHECK_INT)
AMBI_BOOLS(CHECK_BOOL)
#undef CHECK_INT
#undef CHECK_BOOL

static std::string fingerprint(const DeviceConfig &c)
{
    std::ostringstream o;
#define FP(k) o << #k "=" << c.k << "\n";
#define FP_PT(k) o << #k "=" << c.k.x << "," << c.k.y << "\n";
    AMBI_INTS(FP)
    AMBI_BOOLS(FP)
    AMBI_STRINGS(FP)
    AMBI_POINTS(FP_PT)
    o << c.magicLinkID << "\n";
    for (int i = 0; i < 12; ++i) o << c.zoneGain[i / 3][i % 3] << ",";
    o << c.wledWhiteK << "," << c.wledGain[0] << "," << c.wledGain[1] << "," << c.wledGain[2] << ",";
    for (const HueLight &h : c.hueLights) o << "\n" << h.name << "\t" << h.id << "\t" << h.from << "\t" << h.to << "\t" << h.x << "\t" << h.y << "\t" << h.w << "\t" << h.h;
    return o.str();
}
static std::map<std::string, std::string> g_saved; // last fingerprint written (or read) per file

// Out of int range -> 0 (QSettings semantics)
static int toInt32(long long v) { return v < INT_MIN || v > INT_MAX ? 0 : int(v); }

static std::vector<std::string> split(const std::string &s, char sep, bool skipEmpty)
{
    std::vector<std::string> r;
    size_t a = 0;
    for (;;) {
        const size_t b = s.find(sep, a);
        const std::string part = s.substr(a, b == std::string::npos ? std::string::npos : b - a);
        if (!skipEmpty || !part.empty()) r.push_back(part);
        if (b == std::string::npos) break;
        a = b + 1;
    }
    return r;
}

// String to int (whitespace tolerated, 0 if invalid)
static int strToInt(const std::string &s)
{
    core::IniValue v;
    v.type = core::IniValue::Type::String;
    v.str = core::utf8To16(s);
    return toInt32(core::IniFile::toInt(v));
}

DeviceConfig load(const std::string &path)
{
    DeviceConfig c;
    core::IniFile s; // missing file: default values
    const bool exists = s.load(path);
#define RD_INT(k) c.k = s.contains(SECTION, #k) ? toInt32(s.getInt(SECTION, #k)) : c.k;
#define RD_BOOL(k) c.k = s.getBool(SECTION, #k, c.k);
#define RD_STR(k) c.k = s.getString(SECTION, #k, c.k);
#define RD_PT(k) { int x = c.k.x, y = c.k.y; s.getPoint(SECTION, #k, x, y); c.k = Point(x, y); }
    AMBI_INTS(RD_INT)
    AMBI_BOOLS(RD_BOOL)
    AMBI_STRINGS(RD_STR)
    AMBI_POINTS(RD_PT)
    c.magicLinkID = long(s.getInt(SECTION, "magicLinkID", 0));

    // Extension keys
    const std::vector<std::string> g = split(s.getString(SECTION, "zoneGains"), ',', true);
    if (g.size() == 12)
        for (int i = 0; i < 12; ++i) c.zoneGain[i / 3][i % 3] = strToInt(g[size_t(i)]);
    // builds 112-113 stored "MagicLink,WLED" pairs: the WLED value is the second one
    const std::vector<std::string> wk = split(s.getString(SECTION, "ledWhiteK"), ',', true);
    if (!wk.empty()) c.wledWhiteK = strToInt(wk.back());
    c.wledTint = int(s.getInt(SECTION, "ledTint", c.wledTint));
    const std::vector<std::string> wg = split(s.getString(SECTION, "wledGains"), ',', true);
    if (wg.size() == 3)
        for (int i = 0; i < 3; ++i) c.wledGain[i] = strToInt(wg[size_t(i)]);
    for (const std::string &l : s.getStringList(SECTION, "hueLightsV2")) {
        const std::vector<std::string> f = split(l, '\t', false);
        if (f.size() < 6) continue;
        HueLight h;
        h.name = f[0];
        h.id = strToInt(f[1]); h.from = strToInt(f[2]); h.to = strToInt(f[3]); h.x = strToInt(f[4]); h.y = strToInt(f[5]);
        if (f.size() >= 8) { h.w = strToInt(f[6]); h.h = strToInt(f[7]); }
        c.hueLights.push_back(h);
    }
    const std::string before = fingerprint(c);
    rp::sanitize(c); // file edited by hand or from another version: values clamped
    // Existing file with clean values: it becomes the reference (no rewrite without a change). Values fixed by
    // sanitize: different fingerprint, rewritten when needed. (Format errors only matter for the section
    // read: [DeviceSettings].)
    if (exists && s.formatOkForKey(SECTION, "x") && fingerprint(c) == before) g_saved[path] = before;
    return c;
}

// Writes the settings into the temporary copy (QSettings writing rules: see core/ini.h)
static bool writeIni(const std::string &tmp, const DeviceConfig &c)
{
    core::IniFile s;
    s.load(tmp); // missing: new file
#define WR_INT(k) s.setInt(SECTION, #k, c.k);
#define WR_BOOL(k) s.setBool(SECTION, #k, c.k);
#define WR_STR(k) s.setString(SECTION, #k, c.k);
#define WR_PT(k) s.setPoint(SECTION, #k, c.k.x, c.k.y);
    AMBI_INTS(WR_INT)
    AMBI_BOOLS(WR_BOOL)
    AMBI_STRINGS(WR_STR)
    AMBI_POINTS(WR_PT)
    s.setInt(SECTION, "magicLinkID", c.magicLinkID);
    std::string g;
    for (int i = 0; i < 12; ++i) g += (i ? "," : "") + std::to_string(c.zoneGain[i / 3][i % 3]);
    s.setString(SECTION, "zoneGains", g);
    s.setString(SECTION, "ledWhiteK", std::to_string(c.wledWhiteK));
    s.setInt(SECTION, "ledTint", c.wledTint);
    s.setString(SECTION, "wledGains", std::to_string(c.wledGain[0]) + "," + std::to_string(c.wledGain[1]) + "," + std::to_string(c.wledGain[2]));
    std::vector<std::string> lights;
    lights.reserve(c.hueLights.size());
    for (const HueLight &h : c.hueLights)
        lights.push_back(h.name + '\t' + std::to_string(h.id) + '\t' + std::to_string(h.from) + '\t' + std::to_string(h.to) + '\t' +
                         std::to_string(h.x) + '\t' + std::to_string(h.y) + '\t' + std::to_string(h.w) + '\t' + std::to_string(h.h));
    s.setStringList(SECTION, "hueLightsV2", lights);
    // A malformed file is still written, but its status is then a format error: give up (file unchanged).
    const bool written = s.save(tmp);
    return written && s.formatOk();
}

void save(const std::string &path, const DeviceConfig &c)
{
    const std::string fp = fingerprint(c);
    const auto it = g_saved.find(path);
    if (it != g_saved.end() && it->second == fp && sys::fileExists(path)) return;
    // Atomic write: copy of the current file (unknown keys kept), update of the copy, fsync, then rename over
    // the original. A power cut leaves the old or the new file, never a truncated one. The temporary name
    // must not end with ".lock".
    const std::string tmp = path + ".tmp";
    std::remove(tmp.c_str());
    if (sys::fileExists(path)) {
        std::string data;
        if (!sys::readFile(path, data) || !sys::writeFile(tmp, data)) {
            logw("settings: cannot create the temporary copy (%s)", tmp.c_str());
            std::remove(tmp.c_str());
            return;
        }
    }
    if (!writeIni(tmp, c)) {
        logw("settings: write failed (%s), file unchanged", tmp.c_str());
        std::remove(tmp.c_str());
        return;
    }
    if (!sys::fsyncPath(tmp) || std::rename(tmp.c_str(), path.c_str()) != 0) {
        logw("settings: replace failed (%s), file unchanged", path.c_str());
        std::remove(tmp.c_str());
        return;
    }
    sys::fsyncPath(sys::dirName(path), true);
    g_saved[path] = fp;
    logd("settings saved (%s)", path.c_str());
}


} // namespace store
