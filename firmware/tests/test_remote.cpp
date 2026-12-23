// Tests of the 45457 protocol, device side. Input frames are those of public/protocol.js.
// `./test_remote --dump` writes the answer to "5" on stdout (read back by roundtrip.mjs with the
// web remote's parser).
#include "../src/remote_proto.h"
#include "../src/settings_store.h"
#include "check.h"
#include <cstring>

using namespace rp;

static DeviceConfig sample()
{
    DeviceConfig c;
    c.cLeftLED = 37; c.cTopLED = 67; c.cRightLED = 37; c.cBottomLED = 69; c.cOffsetLED = 34;
    c.screenTrackA = {78, 322}; c.screenTrackB = {173, 173}; c.screenTrackC = {475, 121}; c.screenTrackD = {620, 278};
    c.tvOrientation = 3;
    c.cameraGainR = 56; c.cameraGainG = 79; c.cameraGainB = 160;
    c.hueEnabled = true;
    HueLight l; l.name = "Spot salon"; l.id = 3; l.from = 40; l.to = 45; l.x = 120; l.y = 880;
    c.hueLights.push_back(l);
    return c;
}

int main(int argc, char **argv)
{
    if (argc > 1 && !std::strcmp(argv[1], "--dump")) {
        Runtime rt; rt.linkQuality = 2649; rt.networkName = "Home"; rt.version = "abc123_V.36"; rt.needSystemTime = true;
        rt.sshPasswordSet = true;
        rt.syncValid = true; rt.syncFps = 24; rt.syncFrameMs = 9; rt.syncAgeMs = 31; rt.syncPacketPause = 12;
        DeviceConfig c = sample();
        c.debugLog = true;
        rt.debugActive = true;
        rt.magicLinkSearch = true; // sample(): no MagicLink address
        std::fputs(settingsFrame(c, rt).c_str(), stdout);
        return 0;
    }

    CHECK(parse("AmbiVisionPing").type == Cmd::Ping);
    CHECK(parse("Bonjour").type == Cmd::None);
    Command c = parse("AmbiVision21");
    CHECK(c.type == Cmd::Mode); CHECK_EQ(c.arg, 1);
    c = parse("AmbiVision33");
    CHECK(c.type == Cmd::Submode); CHECK_EQ(c.arg, 3);
    c = parse("AmbiVision1R{255} G{120} B{40}\n");
    CHECK(c.type == Cmd::Color); CHECK_EQ(c.r, 255); CHECK_EQ(c.g, 120); CHECK_EQ(c.b, 40);
    CHECK(parse("AmbiVision5").type == Cmd::GetAll);
    CHECK(parse("AmbiVision9\n").type == Cmd::CalibResult);
    c = parse("AmbiVision81\n");
    CHECK(c.type == Cmd::Calib); CHECK_EQ(c.arg, 1);

    DeviceConfig cfg;
    c = parse("AmbiVision4 OVERALL_BRIGHTNESS={80} \n");
    CHECK(c.type == Cmd::Settings);
    Changes ch = rp::apply(c.settings, cfg);
    CHECK_EQ(cfg.overallBrigthness, 80); CHECK(ch.colors);

    // BRIGHTNESS over several lines, without being confused with OVERALL_BRIGHTNESS
    rp::apply(parse("AmbiVision4 BRIGHTNESS= l{60}\n t{45}\n r{50}\n b{100}\n").settings, cfg);
    CHECK_EQ(cfg.cLeftBrightness, 60); CHECK_EQ(cfg.cTopBrightness, 45); CHECK_EQ(cfg.cBottomBrightness, 100);
    CHECK_EQ(cfg.overallBrigthness, 80);

    ch = rp::apply(parse("AmbiVision4 LEDS_COUNT= u{1} l{37} t{67} r{37} b{69} o{34}\n").settings, cfg);
    CHECK(ch.leds); CHECK_EQ(cfg.cTopLED, 67); CHECK_EQ(cfg.cOffsetLED, 34);
    ch = rp::apply(parse("AmbiVision4 LEDS_COUNT= u{1} l{300} t{300} r{0} b{0} o{0}\n").settings, cfg);
    CHECK(!ch.leds); CHECK_EQ(cfg.cLeftLED, 37);
    ch = rp::apply(parse("AmbiVision4 LEDS_COUNT= u{1} l{80} t{140} r{80} b{140} o{70}\n").settings, cfg);
    CHECK(ch.leds); CHECK_EQ(cfg.cTopLED, 140); // > 255 LEDs in total

    rp::apply(parse("AmbiVision4 LEDS_TYPE={2}\n").settings, cfg);
    CHECK_EQ(cfg.cLEDtype, 2);
    rp::apply(parse("AmbiVision4 LEDS_TYPE={7}\n").settings, cfg);
    CHECK_EQ(cfg.cLEDtype, 2);

    rp::apply(parse("AmbiVision4 TRACKING_POINTS=A{83} Z{316} B{174} Y{175} C{471} X{126} D{604} V{272}\n").settings, cfg);
    CHECK_EQ(cfg.screenTrackA.x, 83); CHECK_EQ(cfg.screenTrackA.y, 316); CHECK_EQ(cfg.screenTrackD.y, 272);
    rp::apply(parse("AmbiVision4 TRACKING_POINTS=J{3}\n").settings, cfg);
    CHECK_EQ(cfg.tvOrientation, 3); CHECK_EQ(cfg.screenTrackC.x, 471);

    rp::apply(parse("AmbiVision4 CAPTURE_AREAS= Q{2} W{15} E{3} R{20}\n").settings, cfg);
    CHECK_EQ(cfg.aSidesWidth, 15); CHECK_EQ(cfg.aTopBottomWidth, 20);
    ch = rp::apply(parse("AmbiVision4 CAMERA_EXPERIMENTAL= r{56} g{79} b{160} l{25} h{145}\n").settings, cfg);
    CHECK(ch.camera); CHECK_EQ(cfg.cameraGainB, 160); CHECK_EQ(cfg.gainRangeMax, 145);

    rp::apply(parse("AmbiVision4 GENERAL_PR_EYESTRAIN_DEADZONE={60}\n GENERAL_PR_SMOOTHING={15}\n GENERAL_PR_MIX_RATIO={30}\n GENERAL_PR_FPS={48}\n").settings, cfg);
    CHECK_EQ(cfg.generalSmoothing, 15); CHECK_EQ(cfg.generalFPS, 48);
    rp::apply(parse("AmbiVision4 THRESH_OFF= {50}\n THRESH_ON= {100}\n THRESH_LIGHT= {0}\n").settings, cfg);
    CHECK_EQ(cfg.turnOnThreshold, 100); CHECK_EQ(cfg.turnOnLightThreshold, 0);
    rp::apply(parse("AmbiVision4 NIGHT_LIGHT= {1}\n STANDBY_IN_DAYLIGHT= {1}\n APPLY_AUTOMATION_TO_ALL= {0}\n SWITCH_TO_MOOD= {1}\n").settings, cfg);
    CHECK(cfg.nightLight); CHECK(cfg.standbyInDaylight); CHECK(cfg.switchToMood);

    ch = rp::apply(parse("AmbiVision4 CONNECTION_PROP={My Box}{my password} \n").settings, cfg);
    CHECK(ch.network); CHECK(ch.ssid == "My Box"); CHECK(ch.password == "my password");
    ch = rp::apply(parse("AmbiVision4 CONNECTION_SEALED={3394c5}{0909}{3e9a88} \n").settings, cfg);
    CHECK(ch.sealedNetwork); CHECK(!ch.network); CHECK(ch.sealedPub == "3394c5"); CHECK(ch.sealedIv == "0909"); CHECK(ch.sealedData == "3e9a88");
    ch = rp::apply(parse("AmbiVision4 CONNECTION_SEALED={3394c5}{0909} \n").settings, cfg);
    CHECK(!ch.sealedNetwork);
    ch = rp::apply(parse("AmbiVision4 SET_CURRENT_TIME={2026-11-30} \n SET_CLOCK={21:5} \n").settings, cfg);
    CHECK(ch.date == "2026-11-30"); CHECK(ch.clock == "21:5");

    // HUE_LIGHTS without a space after the 4; names with spaces, capitals and "="
    ch = rp::apply(parse("AmbiVision4HUE_LIGHTS=h{Spot TV=A}{3}{40}{45}{120}{880}\nh{Lamp}{5}{10}{15}{0}{0}\n").settings, cfg);
    CHECK(ch.hue); CHECK_EQ(cfg.hueLights.size(), size_t(2));
    // size of the picture zone: read, sent back, kept when an older remote does not send it
    {
        DeviceConfig z = cfg;
        rp::apply(parse("AmbiVision4HUE_LIGHTS=h{A}{3}{40}{45}{120}{880}{250}{700}\nh{B}{5}{1}{2}{0}{0}{0}{0}\n").settings, z);
        CHECK_EQ(z.hueLights.size(), size_t(2)); CHECK_EQ(z.hueLights[0].w, 250); CHECK_EQ(z.hueLights[0].h, 700); CHECK_EQ(z.hueLights[1].w, 0);
        rp::apply(parse("AmbiVision4HUE_LIGHTS=h{A}{3}{40}{45}{130}{880}\n").settings, z);
        CHECK_EQ(z.hueLights[0].x, 130); CHECK_EQ(z.hueLights[0].w, 250); CHECK_EQ(z.hueLights[0].h, 700);
    }
    CHECK(cfg.hueLights[0].name == "Spot TV=A"); CHECK_EQ(cfg.hueLights[0].to, 45); CHECK_EQ(cfg.hueLights[1].id, 5);

    ch = rp::apply(parse("AmbiVision4UPDATE_CAMERA_VIEW\n").settings, cfg);
    CHECK(ch.updateCameraView);
    ch = rp::apply(parse("AmbiVision4 SET_DEFAULT\n").settings, cfg);
    CHECK(ch.factoryReset);
    ch = rp::apply(parse("AmbiVision4 ZONE_GAINS= l{90}{100}{110} b{100}{95}{80}\n").settings, cfg);
    CHECK_EQ(cfg.zoneGain[0][2], 110); CHECK_EQ(cfg.zoneGain[3][1], 95); CHECK_EQ(cfg.zoneGain[1][0], 100);
    // MIRE= {index}: colour of the test pattern served by the device; outside any() (nothing saved); state line
    {
        DeviceConfig w;
        rp::Changes m = rp::apply(parse("AmbiVision4 MIRE= {10}\n").settings, w);
        CHECK_EQ(m.mire, 10); CHECK(!m.any()); CHECK(m.ignored.empty());
        CHECK_EQ(rp::apply(parse("AmbiVision4 MIRE= {40}\n").settings, w).mire, 11);
        CHECK_EQ(rp::apply(parse("AmbiVision4 OVERALL_BRIGHTNESS={5}\n").settings, w).mire, -1);
        Runtime rt;
        CHECK(settingsFrame(w, rt).find("MIRE=") == std::string::npos); // not listening
        rt.mirePort = 8080; rt.mireColour = 2; rt.mireSeq = 7;
        CHECK(settingsFrame(w, rt).find(" MIRE= {2} p{8080} a{7}\n") != std::string::npos);
        // pattern cast by the web remote of the box: request, search, device (an identifier, or nothing for Off)
        m = rp::apply(parse("AmbiVision4 MIRE_WANT= {1}\n").settings, w);
        CHECK_EQ(m.mireWant, 1); CHECK_EQ(m.mire, -1); CHECK(!m.any()); CHECK(m.ignored.empty());
        CHECK_EQ(rp::apply(parse("AmbiVision4 MIRE_WANT= {2}\n").settings, w).mireWant, 2);
        CHECK_EQ(rp::apply(parse("AmbiVision4 MIRE_WANT= {0}\n").settings, w).mireWant, 0);
        CHECK_EQ(rp::apply(parse("AmbiVision4 MIRE= {1}\n").settings, w).mireWant, -1);
        CHECK(rp::apply(parse("AmbiVision4 CAST_SCAN={}\n").settings, w).castScan);
        m = rp::apply(parse("AmbiVision4 CAST_DEVICE= {0a-F9}\n").settings, w);
        CHECK(m.castDeviceSet); CHECK(m.castDevice == "0a-F9"); CHECK(!m.any());
        m = rp::apply(parse("AmbiVision4 CAST_DEVICE= {}\n").settings, w);
        CHECK(m.castDeviceSet); CHECK(m.castDevice.empty());
        CHECK(!rp::apply(parse("AmbiVision4 CAST_DEVICE= {a\"b}\n").settings, w).castDeviceSet);
        CHECK(!rp::apply(parse("AmbiVision4 CAST_DEVICE= {" + std::string(65, 'a') + "}\n").settings, w).castDeviceSet);
        CHECK(settingsFrame(w, rt).find("CAST") == std::string::npos); // no web remote running on the box
        rt.castRunning = true; rt.castId = "ab"; rt.castName = "Salon {1}"; rt.castState = "shown"; rt.castShown = 7;
        rt.castFound = {{"ab", "Salon", "Google TV|x"}, {"cd", "T\xC3\xA9l\xC3\xA9", ""}};
        const std::string f = settingsFrame(w, rt);
        CHECK(f.find(" CAST= d{ab} n{Salon (1)} s{shown} q{7} e{}\n") != std::string::npos);
        CHECK(f.find(" CAST_FOUND= s{0} d{ab|Salon|Google TV x} d{cd|T\xE9l\xE9|}\n") != std::string::npos);
    }
    // LED_WHITE= k{2000..8000}: white balance of the WLED strip as a colour temperature (MagicLink: its own shaping)
    {
        DeviceConfig w;
        CHECK(settingsFrame(w, Runtime()).find(" LED_WHITE= k{6600} t{0} r{100} g{100} b{100}\n") != std::string::npos);
        CHECK(settingsFrame(w, Runtime()).find("LED_GAMMA") == std::string::npos);
        ch = rp::apply(parse("AmbiVision4 LED_WHITE= k{4800}\n").settings, w);
        CHECK(ch.colors); CHECK(ch.ignored.empty());
        CHECK_EQ(w.wledWhiteK, 4800);
        ch = rp::apply(parse("AmbiVision4 LED_WHITE= k{900}\n").settings, w); // clamped
        CHECK_EQ(w.wledWhiteK, 2000);
        // t: tint, green (-50) .. magenta (+50), clamped; the temperature is kept
        ch = rp::apply(parse("AmbiVision4 LED_WHITE= t{20}\n").settings, w);
        CHECK(ch.colors); CHECK_EQ(w.wledTint, 20); CHECK_EQ(w.wledWhiteK, 2000);
        rp::apply(parse("AmbiVision4 LED_WHITE= t{-90}\n").settings, w); CHECK_EQ(w.wledTint, -50);
        w.wledTint = 0;
        // r g b: gains measured by CALIBRATE={strip} (%, 15..100), also settable by hand
        ch = rp::apply(parse("AmbiVision4 LED_WHITE= r{100} g{76} b{5}\n").settings, w);
        CHECK_EQ(w.wledGain[1], 76); CHECK_EQ(w.wledGain[2], 15); CHECK_EQ(w.wledWhiteK, 2000);
        CHECK(settingsFrame(w, Runtime()).find(" LED_WHITE= k{2000} t{0} r{100} g{76} b{15}\n") != std::string::npos);
        w.wledWhiteK = 50000;
        rp::sanitize(w);
        CHECK_EQ(w.wledWhiteK, 8000);
        ch = rp::apply(parse("AmbiVision4 LED_GAMMA= {28}\n").settings, w); // removed (builds 112-116): ignored
        CHECK(!ch.ignored.empty());
    }
    // WLED_SCAN={}: mDNS search for WLED controllers (outside any(): nothing to save); results in "5"
    {
        DeviceConfig z;
        ch = rp::apply(parse("AmbiVision4 WLED_SCAN={}\n").settings, z);
        CHECK(ch.wledScan); CHECK(!ch.any()); CHECK(ch.ignored.empty());
        Runtime rt;
        CHECK(settingsFrame(z, rt).find("WLED_FOUND") == std::string::npos); // no search yet
        rt.wledScanState = 1;
        CHECK(settingsFrame(z, rt).find(" WLED_FOUND= s{1}\n") != std::string::npos);
        rt.wledScanState = 2;
        rt.wledFound.push_back({"192.168.1.18", "Salon {TV}|x", "a1b2c3d4e5f6", 421});
        rt.wledFound.push_back({"192.168.1.40", "Bureau", "112233445566", 60});
        CHECK(settingsFrame(z, rt).find(" WLED_FOUND= s{0} d{192.168.1.18|Salon TV x|421|a1b2c3d4e5f6} d{192.168.1.40|Bureau|60|112233445566}\n") != std::string::npos);
        // WLED= ... m{mac}: the controller's identity, to follow it when DHCP gives it a new address
        ch = rp::apply(parse("AmbiVision4 WLED= e{1} a{192.168.1.18} m{A1:B2:C3:D4:E5:F6}\n").settings, z);
        CHECK(z.wledEnabled); CHECK(z.wledMac == "a1b2c3d4e5f6");
        ch = rp::apply(parse("AmbiVision4 WLED= e{1} a{192.168.1.40}\n").settings, z); // new address, no m{}: identity forgotten
        CHECK(z.wledMac.empty());
    }
    ch = rp::apply(parse("AmbiVision4 BEZIER_CURVE_RED= F{1} S{2}\n").settings, cfg);
    CHECK_EQ(ch.ignored.size(), size_t(1));

    // Corner sorting: same results as sortTrackingPoints() in public/protocol.js (node)
    {
        const int in[3][8] = {{475, 121, 78, 322, 620, 278, 173, 173}, {600, 400, 40, 60, 30, 420, 610, 50}, {320, 100, 100, 240, 540, 240, 320, 400}};
        const int want[3][8] = {{78, 322, 173, 173, 475, 121, 620, 278}, {30, 420, 40, 60, 610, 50, 600, 400}, {100, 240, 320, 100, 540, 240, 320, 400}};
        for (int k = 0; k < 3; ++k) {
            Point p[4];
            for (int i = 0; i < 4; ++i) p[i] = Point(in[k][2 * i], in[k][2 * i + 1]);
            sortTrackingPoints(p);
            for (int i = 0; i < 4; ++i) { CHECK_EQ(p[i].x, want[k][2 * i]); CHECK_EQ(p[i].y, want[k][2 * i + 1]); }
        }
    }

    // Extensions
    ch = rp::apply(parse("AmbiVision4 SSH_ENABLED={0}\n UPDATE_URL={http://192.168.1.10:8000/ambi}\n MAGIC_LINK_ADDR={00:11:22:33:44:55}\n").settings, cfg);
    CHECK(!cfg.sshEnabled); CHECK(cfg.updateUrl == "http://192.168.1.10:8000/ambi"); CHECK(cfg.magicLinkAddr == "00:11:22:33:44:55");
    ch = rp::apply(parse("AmbiVision4 UPDATE_URL={file:///etc/passwd}\n MAGIC_LINK_ADDR={00:21;rm -rf}\n").settings, cfg);
    CHECK_EQ(ch.ignored.size(), size_t(2)); CHECK(cfg.updateUrl == "http://192.168.1.10:8000/ambi");

    // Parsing robustness: absurd numbers, empty braces, signs
    CHECK_EQ(toInt("99999999999999999999"), 2147483647);
    CHECK_EQ(toInt("-99999999999999999999"), -2147483647 - 1);
    CHECK_EQ(toInt("", 7), 7); CHECK_EQ(toInt("-", 7), 7); CHECK_EQ(toInt("+12"), 12); CHECK_EQ(toInt(" -3"), -3);
    {
        DeviceConfig z;
        rp::apply(parse("AmbiVision4 OVERALL_BRIGHTNESS={99999999999999} \n").settings, z);
        CHECK_EQ(z.overallBrigthness, 100);
        rp::apply(parse("AmbiVision4 OVERALL_BRIGHTNESS={} \n").settings, z);
        CHECK_EQ(z.overallBrigthness, 100); // empty braces: value unchanged
        // Incomplete corners: ignored (no corner at (0, 0)), orientation taken anyway
        ch = rp::apply(parse("AmbiVision4 TRACKING_POINTS=J{2} A{83} Z{316} B{174} Y{175}\n").settings, z);
        CHECK_EQ(z.screenTrackA.x, 0); CHECK_EQ(z.tvOrientation, 2); CHECK_EQ(ch.ignored.size(), size_t(1));
        // Inverted gain range: put back in order
        rp::apply(parse("AmbiVision4 CAMERA_EXPERIMENTAL= r{100} g{100} b{100} l{200} h{50}\n").settings, z);
        CHECK_EQ(z.gainRangeMin, 50); CHECK_EQ(z.gainRangeMax, 200);
        // Settings without immediate effect but to be saved: reported as changed
        CHECK(rp::apply(parse("AmbiVision4 MOOD_SPEED= {50}\n").settings, z).any());
        CHECK(rp::apply(parse("AmbiVision4 SCREEN_TYPE={2}\n").settings, z).any());
        CHECK(rp::apply(parse("AmbiVision4 NETWORK_PING= n{0} i{1} \n").settings, z).any());
        CHECK(rp::apply(parse("AmbiVision4 FIRMWARE_AUTO_UPDATE={1}\n").settings, z).any());
        CHECK(rp::apply(parse("AmbiVision4 WALL_SELECTED_COLOR={4}\n").settings, z).any());
        CHECK(rp::apply(parse("AmbiVision4 SET_CLOCK={21:05} \n").settings, z).any());
        CHECK_EQ(z.moodSpeed, 50); CHECK_EQ(z.selectedScreenType, 2); CHECK(!z.pingLocal); CHECK(z.autoUpdate);
        // Hue lights: invalid id discarded, segment clamped
        rp::apply(parse("AmbiVision4HUE_LIGHTS=h{A}{0}{1}{2}{0}{0}\nh{B}{4}{-5}{140}{0}{0}\n").settings, z);
        CHECK_EQ(z.hueLights.size(), size_t(1)); CHECK_EQ(z.hueLights[0].from, 0); CHECK_EQ(z.hueLights[0].to, 100);
        // Empty SSID refused
        ch = rp::apply(parse("AmbiVision4 CONNECTION_PROP={}{x} \n").settings, z);
        CHECK(!ch.network);
    }

    // Splitting of a TCP stream: commands stuck together, split, split prefix, prefix inside a value
    {
        std::string buf = "AmbiVision21AmbiVision5AmbiVision4 OVERALL_BRIGHTNESS={80} \n";
        std::vector<std::string> v = splitStream(buf, false);
        CHECK_EQ(v.size(), size_t(3)); CHECK(buf.empty());
        CHECK(v[0] == "AmbiVision21"); CHECK(v[1] == "AmbiVision5");
        buf = "AmbiVision4 BRIGHTNESS= l{60}";
        CHECK_EQ(splitStream(buf, false).size(), size_t(0)); // incomplete: pending
        buf += "\n t{45}\n r{50}\n b{100}\nAmbiVi";
        v = splitStream(buf, false);
        CHECK_EQ(v.size(), size_t(0));                        // split prefix: command not closed yet
        buf += "sion33";
        v = splitStream(buf, false);
        CHECK_EQ(v.size(), size_t(2));
        DeviceConfig z;
        rp::apply(parse(v[0]).settings, z);
        CHECK_EQ(z.cBottomBrightness, 100);
        CHECK(parse(v[1]).type == Cmd::Submode);
        buf = "AmbiVision2";
        CHECK_EQ(splitStream(buf, false).size(), size_t(0)); // "2" without its digit: wait
        buf += "4";
        v = splitStream(buf, false);
        CHECK_EQ(v.size(), size_t(1)); CHECK_EQ(parse(v[0]).arg, 4);
        buf = "AmbiVision4 CONNECTION_PROP={AmbiVisionPro}{AmbiVision1} \n";
        v = splitStream(buf, false);
        CHECK_EQ(v.size(), size_t(1));
        CHECK(rp::apply(parse(v[0]).settings, z).ssid == "AmbiVisionPro");
        buf = "parasite\r\nAmbiVisionPing";
        v = splitStream(buf, false);
        CHECK_EQ(v.size(), size_t(1)); CHECK(parse(v[0]).type == Cmd::Ping);
        buf = "xxxxxxxxxxxxxxxxxxxxAmbi";
        CHECK_EQ(splitStream(buf, false).size(), size_t(0)); CHECK(buf == "xxxxxAmbi");
        buf = "AmbiVision4 GAMMAS=r{1} g{2}";
        v = splitStream(buf, true); // silence: returned as is
        CHECK_EQ(v.size(), size_t(1)); CHECK(buf.empty());
        buf = "AmbiVision4 GAMMAS=r{1";
        CHECK_EQ(splitStream(buf, true).size(), size_t(0)); // open brace: wait despite the silence
        buf = "AmbiVision2";
        CHECK_EQ(splitStream(buf, true).size(), size_t(0)); // missing digit: same
        buf += "1";
        CHECK_EQ(splitStream(buf, true).size(), size_t(1));
        buf = std::string(MAX_PENDING + 10, 'x');
        splitStream(buf, false);
        CHECK(buf.size() < 16);
    }

    // Settings read back from the file: out-of-range values corrected
    {
        DeviceConfig z;
        z.currentMode = 9; z.preprevMode = MODE_OFF; z.captureMode = 0; z.cLEDtype = 3; z.overallBrigthness = 250;
        z.gainRangeMin = 300; z.gainRangeMax = 20; z.tvOrientation = 0; z.screenTrackB = Point(900, -4); z.generalFPS = 0;
        HueLight l; l.id = 0; z.hueLights.push_back(l);
        sanitize(z);
        CHECK_EQ(z.currentMode, 1); CHECK_EQ(z.preprevMode, 1); CHECK_EQ(z.captureMode, 2); CHECK_EQ(z.cLEDtype, 2);
        CHECK_EQ(z.overallBrigthness, 100); CHECK_EQ(z.gainRangeMin, 20); CHECK_EQ(z.gainRangeMax, 300);
        CHECK_EQ(z.tvOrientation, 1); CHECK_EQ(z.screenTrackB.x, 639); CHECK_EQ(z.screenTrackB.y, 0);
        CHECK_EQ(z.generalFPS, 48); CHECK_EQ(z.hueLights.size(), size_t(0));
        DeviceConfig ok = sample();
        sanitize(ok);
        CHECK_EQ(ok.cOffsetLED, 34); CHECK_EQ(ok.cameraGainB, 160); CHECK_EQ(ok.hueLights.size(), size_t(1));
    }

    // Answer to "5": free text without brace or newline; NEED_SYSTEM_TIME in capitals
    {
        Runtime rt; rt.networkName = "Box{x}\n"; rt.needSystemTime = true;
        DeviceConfig z;
        HueLight l; l.name = "Lamp}\n"; l.id = 2; z.hueLights.push_back(l);
        const std::string f = settingsFrame(z, rt);
        CHECK(f.find("NETWORK_NAME= {Boxx}") != std::string::npos);
        CHECK(f.find("NEED_SYSTEM_TIME") != std::string::npos);
        CHECK(f.find("h{Lamp}{2}") != std::string::npos);
    }

    // SSH_PASSWORD: validated, never stored in the configuration nor sent back, refusal without the content
    {
        DeviceConfig z;
        const std::string before = settingsFrame(z, Runtime());
        ch = rp::apply(parse("AmbiVision4 SSH_PASSWORD={MonMotDePasse42!} \n").settings, z);
        CHECK(ch.sshPassword); CHECK(ch.sshPasswordValue == "MonMotDePasse42!"); CHECK(ch.sshPasswordOld.empty()); CHECK(!ch.any());
        CHECK(settingsFrame(z, Runtime()) == before); // nothing stored
        // Change: {new}{old}
        ch = rp::apply(parse("AmbiVision4 SSH_PASSWORD={Nouveau:2026}{MonMotDePasse42!} \n").settings, z);
        CHECK(ch.sshPassword); CHECK(ch.sshPasswordValue == "Nouveau:2026"); CHECK(ch.sshPasswordOld == "MonMotDePasse42!");
        CHECK(ch.ignored.empty());
        const char *bad[] = {"AmbiVision4 SSH_PASSWORD={short} \n", "AmbiVision4 SSH_PASSWORD={} \n",
                             "AmbiVision4 SSH_PASSWORD={My pass word 42!} \n",            // space forbidden
                             "AmbiVision4 SSH_PASSWORD={NewGood12}{short} \n",              // invalid old password
                             "AmbiVision4 SSH_PASSWORD={NewGood12}{OldGood12}{Three333} \n",
                             "AmbiVision4 SSH_PASSWORD={with{brace} \n", "AmbiVision4 SSH_PASSWORD={accentu\xe9\xe9\xe9} \n",
                             "AmbiVision4 SSH_PASSWORD={0123456789012345678901234567890123456789012345678901234567890123x} \n"};
        for (const char *b : bad) {
            ch = rp::apply(parse(b).settings, z);
            CHECK(!ch.sshPassword); CHECK(ch.sshPasswordValue.empty()); CHECK_EQ(ch.ignored.size(), size_t(1));
            CHECK(ch.ignored.empty() || ch.ignored[0].find("short") == std::string::npos);
        }
        CHECK(validSshPassword(std::string(64, 'a'))); CHECK(!validSshPassword(std::string(65, 'a')));
        CHECK(!validSshPassword("abcdefgh\n")); CHECK(!validSshPassword("abc}defgh")); CHECK(!validSshPassword("abcd efgh"));
        CHECK(validSshPassword("!~:abcdefgh"));
        Runtime rt; rt.sshPasswordSet = true;
        CHECK(settingsFrame(z, rt).find("SSH_PASSWORD_SET= {1}") != std::string::npos);
        CHECK(settingsFrame(z, Runtime()).find("SSH_PASSWORD_SET= {0}") != std::string::npos);
        CHECK(settingsFrame(z, Runtime()).find(" UPDATE_STATE= {idle}\n") != std::string::npos);
        Runtime ru; ru.updateState = "downloading 104";
        CHECK(settingsFrame(z, ru).find(" UPDATE_STATE= {downloading 104}\n") != std::string::npos);
        Runtime rr; rr.sshSeq = 3; rr.sshCode = 5;
        CHECK(settingsFrame(z, rr).find(" SSH_PASSWORD_RESULT= {3}{5}\n") != std::string::npos);
        CHECK(settingsFrame(z, Runtime()).find("SSH_PASSWORD_RESULT") == std::string::npos);
        Runtime rb; rb.build = 102;
        CHECK(settingsFrame(z, rb).find(" BUILD= {102}\n") != std::string::npos);
        CHECK(settingsFrame(z, Runtime()).find("BUILD=") == std::string::npos);
        Runtime rs; rs.wifiSeal = std::string(64, 'a');
        CHECK(settingsFrame(z, rs).find(" WIFI_SEAL= {" + std::string(64, 'a') + "}\n") != std::string::npos);
        CHECK(settingsFrame(z, Runtime()).find("WIFI_SEAL") == std::string::npos);
    }

    // CAMERA_HD: 1280×720 by default
    {
        DeviceConfig z;
        CHECK(z.cameraHd);
        CHECK(settingsFrame(z, Runtime()).find(" CAMERA_HD={1}\n") != std::string::npos);
        ch = rp::apply(parse("AmbiVision4 CAMERA_HD={0}\n").settings, z);
        CHECK(!z.cameraHd); CHECK(ch.any());
    }

    // LENS_DISTORTION: k{1000 + k·1000} x{cx·10} y{cy·10}; k·1000 clamped to −1000..300
    {
        DeviceConfig z;
        CHECK_EQ(z.lensDistortion, 0);
        CHECK(settingsFrame(z, Runtime()).find(" LENS_DISTORTION= k{1000} x{3200} y{2400}\n") != std::string::npos);
        ch = rp::apply(parse("AmbiVision4 LENS_DISTORTION= k{850}\n").settings, z); // old frame: centre unchanged
        CHECK_EQ(z.lensDistortion, -150); CHECK_EQ(z.lensCenterX, 3200); CHECK(ch.any());
        ch = rp::apply(parse("AmbiVision4 LENS_DISTORTION= k{185} x{3376} y{2557}\n").settings, z);
        CHECK_EQ(z.lensDistortion, -815); CHECK_EQ(z.lensCenterX, 3376); CHECK_EQ(z.lensCenterY, 2557);
        CHECK(settingsFrame(z, Runtime()).find(" LENS_DISTORTION= k{185} x{3376} y{2557}\n") != std::string::npos);
        ch = rp::apply(parse("AmbiVision4 LENS_DISTORTION= k{0} x{9999} y{0}\n").settings, z);
        CHECK_EQ(z.lensDistortion, -1000); CHECK_EQ(z.lensCenterX, 4200); CHECK_EQ(z.lensCenterY, 1400);
    }

    // Protocol text: UTF-8 -> latin-1, separators neutralised
    CHECK(protoText("é {a|b} — x…") == std::string("\xE9 (a b) - x..."));
    {
        DeviceConfig z;
        Runtime rt;
        rt.calibActive = true; rt.calibStep = "exposure"; rt.calibPct = 40; rt.calibWaiting = true;
        rt.calibAsk = "Show the grey pattern"; rt.calibLog = {"line 1", "line 2"};
        const std::string f = settingsFrame(z, rt);
        CHECK(f.find(" CALIBRATION= a{1} s{exposure} {40} c{0} w{1}\n") != std::string::npos);
        CHECK(f.find(" CALIBRATION_ASK= {Show the grey pattern}\n") != std::string::npos);
        CHECK(f.find(" CALIBRATION_LOG= {line 1|line 2}\n") != std::string::npos);
    }

    // CAMERA_EXPOSURE: exposure in ‰ of the frame, clamped to 50..1000
    {
        DeviceConfig z;
        CHECK(settingsFrame(z, Runtime()).find(" CAMERA_EXPOSURE= {887}\n") != std::string::npos);
        ch = rp::apply(parse("AmbiVision4 CAMERA_EXPOSURE= {760}\n").settings, z);
        CHECK_EQ(z.cameraExposure, 760); CHECK(ch.any());
        ch = rp::apply(parse("AmbiVision4 CAMERA_EXPOSURE= {5000}\n").settings, z);
        CHECK_EQ(z.cameraExposure, 1000);
    }

    // GAIN_REF / DARK_BOOST / DLP_PERIOD: real-time gain and projector wheel
    {
        DeviceConfig z;
        const std::string f = settingsFrame(z, Runtime());
        CHECK(f.find(" GAIN_REF= {24}\n") != std::string::npos);
        CHECK(f.find("DARK_BOOST") == std::string::npos); // removed
        CHECK(f.find(" DARK_FLOOR= {8}\n") != std::string::npos);
        CHECK(f.find(" DLP_PERIOD= {4167}\n") != std::string::npos);
        ch = rp::apply(parse("AmbiVision4 DARK_BOOST= {60}\n GAIN_REF= {31}\n DLP_PERIOD= {5000}\n").settings, z);
        CHECK_EQ(z.gainRef, 31); CHECK_EQ(z.dlpPeriodUs, 5000); CHECK(ch.any());
        ch = rp::apply(parse("AmbiVision4 DARK_BOOST= {500}\n GAIN_REF= {0}\n").settings, z);
        CHECK_EQ(z.gainRef, 1);
        rp::apply(parse("AmbiVision4 DARK_FLOOR= {20}\n").settings, z); CHECK_EQ(z.darkFloor, 20);
        rp::apply(parse("AmbiVision4 DARK_FLOOR= {99}\n").settings, z); CHECK_EQ(z.darkFloor, 40);
    }

    // CALIB_DONE: calibration steps done, kept by the device
    {
        DeviceConfig z;
        CHECK(settingsFrame(z, Runtime()).find(" CALIB_DONE= {0}\n") != std::string::npos);
        ch = rp::apply(parse("AmbiVision4 CALIB_DONE= {3}\n").settings, z);
        CHECK_EQ(z.calibDone, 3); CHECK(ch.any());
        CHECK(settingsFrame(z, Runtime()).find(" CALIB_DONE= {3}\n") != std::string::npos);
    }

    // WLED_OUTPUT: anti-flicker threshold h{30..200} (hundredths of a level)
    {
        DeviceConfig z;
        CHECK(settingsFrame(z, Runtime()).find(" WLED_OUTPUT= h{80}\n") != std::string::npos);
        ch = rp::apply(parse("AmbiVision4 WLED_OUTPUT= h{5}\n").settings, z);
        CHECK_EQ(z.wledHold, 30); CHECK(ch.any());
        ch = rp::apply(parse("AmbiVision4 WLED_OUTPUT= h{120} d{1}\n").settings, z); // d{} of build 142: ignored
        CHECK_EQ(z.wledHold, 120);
        z.wledHold = 999; sanitize(z); CHECK_EQ(z.wledHold, 200);
    }

    // LED_SMOOTH: spatial smoothing widths l{} c{} in 1/10000 of the strip, 0..500; absent = unchanged
    {
        DeviceConfig z;
        CHECK(settingsFrame(z, Runtime()).find(" LED_SMOOTH= l{71} c{143}\n") != std::string::npos);
        ch = rp::apply(parse("AmbiVision4 LED_SMOOTH= l{0} c{999}\n").settings, z);
        CHECK_EQ(z.smoothLight, 0); CHECK_EQ(z.smoothColour, 500); CHECK(ch.any());
        ch = rp::apply(parse("AmbiVision4 LED_SMOOTH= l{120}\n").settings, z);
        CHECK_EQ(z.smoothLight, 120); CHECK_EQ(z.smoothColour, 500);
        z.smoothColour = -3; sanitize(z); CHECK_EQ(z.smoothColour, 0);
    }

    // MOTION_STANDBY: motion threshold t{1..20}, delay s{10..600}; clamped; sent back by "5"
    {
        DeviceConfig z;
        CHECK_EQ(z.motionThreshold, 4);
        CHECK_EQ(z.idleOffSeconds, 60);
        CHECK(settingsFrame(z, Runtime()).find(" MOTION_STANDBY= t{4} s{60} a{1} m{15}\n") != std::string::npos);
        ch = rp::apply(parse("AmbiVision4 MOTION_STANDBY= t{5} s{90}\n").settings, z);
        CHECK_EQ(z.motionThreshold, 5); CHECK_EQ(z.idleOffSeconds, 90); CHECK(ch.any());
        ch = rp::apply(parse("AmbiVision4 MOTION_STANDBY= t{99} s{1}\n").settings, z);
        CHECK_EQ(z.motionThreshold, 20); CHECK_EQ(z.idleOffSeconds, 10);
        CHECK(settingsFrame(z, Runtime()).find(" MOTION_STANDBY= t{20} s{10} a{1} m{15}\n") != std::string::npos);
        // adaptive threshold: a{0/1}, margin m{0..50} (tenths); absent = unchanged
        ch = rp::apply(parse("AmbiVision4 MOTION_STANDBY= t{3} s{60} a{0} m{10}\n").settings, z);
        CHECK(!z.motionAdapt); CHECK_EQ(z.motionMargin, 10);
        ch = rp::apply(parse("AmbiVision4 MOTION_STANDBY= t{3} s{60} m{99}\n").settings, z);
        CHECK(!z.motionAdapt); CHECK_EQ(z.motionMargin, 50);
        z.motionMargin = -4; sanitize(z); CHECK_EQ(z.motionMargin, 0);
        DeviceConfig back;
        z.motionAdapt = true; z.motionMargin = 25;
        rp::apply(parseSettings(settingsFrame(z, Runtime()).substr(sizeof(PREFIX) - 1)), back);
        CHECK(back.motionAdapt); CHECK_EQ(back.motionMargin, 25); CHECK_EQ(back.motionThreshold, 3);
    }

    // MOTION_LIVE: only once the detector has run
    {
        DeviceConfig z;
        CHECK(settingsFrame(z, Runtime()).find("MOTION_LIVE") == std::string::npos);
        Runtime rt; rt.motionValid = true; rt.motionActive = true; rt.motionM100 = 412; rt.motionFloor100 = 409; rt.motionThr100 = 559; rt.motionGain = 250;
        const std::string f = settingsFrame(z, rt);
        CHECK(f.find(" MOTION_LIVE= m{412} f{409} t{559} a{1} g{250}\n") != std::string::npos);
        CHECK(f.find("MOTION_LIVE") < f.find("HUE_LIGHTS="));
    }

    // MAGIC_LINK_PACING (removed: a single pacing): ignored, no longer sent back by "5"
    {
        DeviceConfig z;
        CHECK(settingsFrame(z, Runtime()).find("MAGIC_LINK_PACING") == std::string::npos);
        ch = rp::apply(parse("AmbiVision4 MAGIC_LINK_PACING={2} \n").settings, z);
        CHECK(!ch.any()); CHECK_EQ(ch.ignored.size(), size_t(1));
    }

    // MATTER: only when a bridge is installed; the code keeps its digits only (no protocol separator)
    {
        DeviceConfig z;
        CHECK(settingsFrame(z, Runtime()).find("MATTER=") == std::string::npos);
        Runtime rt; rt.matterInstalled = true;
        CHECK(settingsFrame(z, rt).find(" MATTER= r{0} p{0} f{0} m{} q{}\n") != std::string::npos);
        rt.matterRunning = true; rt.matterPaired = true; rt.matterFabrics = 2; rt.matterCode = "0044-771-6094}";
        rt.matterQr = "MT:Y.K90AFN003RO456L00} x{";
        const std::string f = settingsFrame(z, rt);
        CHECK(f.find(" MATTER= r{1} p{1} f{2} m{00447716094} q{MT:Y.K90AFN003RO456L00}\n") != std::string::npos);
        CHECK(f.find("MATTER=") < f.find("HUE_LIGHTS="));
    }

    // SYNC_STATS: only present when provided, negative values brought back to 0
    {
        DeviceConfig z;
        CHECK(settingsFrame(z, Runtime()).find("SYNC_STATS") == std::string::npos);
        Runtime rt; rt.syncValid = true; rt.syncFps = 24; rt.syncFrameMs = 9; rt.syncAgeMs = 31; rt.syncPacketPause = 12;
        const std::string f = settingsFrame(z, rt);
        CHECK(f.find(" SYNC_STATS= m{24}{9}{31}{0}{12} c{0}{0}{0}{0}\n") != std::string::npos);
        CHECK(f.find("SYNC_STATS") < f.find("HUE_LIGHTS=")); // HUE_LIGHTS stays the last key
        rt.syncAgeMs = -5;
        CHECK(settingsFrame(z, rt).find(" SYNC_STATS= m{24}{9}{0}{0}{12} c{0}{0}{0}{0}\n") != std::string::npos);
        // Unknown key in the input (answer sent back as is): ignored, nothing modified
        ch = rp::apply(parse("AmbiVision4 SYNC_STATS= m{1}{2}{3}{4}{5}\n").settings, z);
        CHECK(!ch.any()); CHECK_EQ(ch.ignored.size(), size_t(1));
    }

    // MAGIC_LINK_WIFI / MAGIC_LINK_ADDR: link configuration, no forced reconnect()
    {
        DeviceConfig z;
        ch = rp::apply(parse("AmbiVision4 MAGIC_LINK_WIFI={1} \n").settings, z);
        CHECK(ch.magicLink); CHECK(!ch.restartMagicLink); CHECK(ch.any()); CHECK_EQ(z.magicLinkStartupMode, 1);
        ch = rp::apply(parse("AmbiVision4 MAGIC_LINK_ADDR={00:11:22:33:44:55} \n").settings, z);
        CHECK(ch.magicLink); CHECK(!ch.restartMagicLink); CHECK(z.magicLinkAddr == "00:11:22:33:44:55");
        ch = rp::apply(parse("AmbiVision4 RESTART_MAGIC_LINK_POSITION \n").settings, z);
        CHECK(ch.restartMagicLink); CHECK(!ch.magicLink);
        // "5": the address, and s{1} while the device searches for its controller (no address known)
        CHECK(settingsFrame(z, Runtime()).find(" MAGIC_LINK_ADDR= {00:11:22:33:44:55}\n") != std::string::npos);
        ch = rp::apply(parse("AmbiVision4 MAGIC_LINK_ADDR={} \n").settings, z);
        CHECK(ch.magicLink); CHECK(z.magicLinkAddr.empty());
        Runtime rt;
        rt.magicLinkSearch = true;
        CHECK(settingsFrame(z, rt).find(" MAGIC_LINK_ADDR= {} s{1}\n") != std::string::npos);
    }

    // WLED= e{0|1} a{IPv4}: WLED output (DDP) instead of the MagicLink; sent back with the live state
    {
        DeviceConfig z;
        CHECK(settingsFrame(z, Runtime()).find(" WLED= e{0} a{} o{0} n{0} v{}\n") != std::string::npos);
        ch = rp::apply(parse("AmbiVision4 WLED= e{1} a{192.168.1.50}\n").settings, z);
        CHECK(ch.magicLink); CHECK(ch.any()); CHECK(ch.ignored.empty());
        CHECK(z.wledEnabled); CHECK(z.wledAddr == "192.168.1.50");
        // only e{}: the address is kept (switching back to the MagicLink and again to WLED)
        ch = rp::apply(parse("AmbiVision4 WLED= e{0}\n").settings, z);
        CHECK(!z.wledEnabled); CHECK(z.wledAddr == "192.168.1.50");
        // invalid address: refused, nothing changed; enabling without any address: refused
        ch = rp::apply(parse("AmbiVision4 WLED= e{1} a{wled.local}\n").settings, z);
        CHECK(!ch.magicLink); CHECK_EQ(ch.ignored.size(), size_t(1)); CHECK(!z.wledEnabled);
        DeviceConfig y;
        ch = rp::apply(parse("AmbiVision4 WLED= e{1}\n").settings, y);
        CHECK(!y.wledEnabled); CHECK_EQ(ch.ignored.size(), size_t(1));
        // LED ceiling: 511 with the MagicLink, ddp::MAX_LEDS (2048) with WLED
        ch = rp::apply(parse("AmbiVision4 LEDS_COUNT= u{1} l{120} t{215} r{120} b{215} o{0}\n").settings, z);
        CHECK(!ch.leds);
        ch = rp::apply(parse("AmbiVision4 WLED= e{1}\n LEDS_COUNT= u{1} l{120} t{215} r{120} b{215} o{0}\n").settings, z);
        CHECK(ch.leds); CHECK_EQ(z.cTopLED, 215);
        ch = rp::apply(parse("AmbiVision4 LEDS_COUNT= u{1} l{600} t{600} r{600} b{600} o{0}\n").settings, z);
        CHECK(!ch.leds);
        // the sanitizer keeps a 670-LED WLED layout
        rp::sanitize(z);
        CHECK_EQ(z.cTopLED, 215);
        Runtime rt;
        rt.wledOnline = true; rt.wledLeds = 670; rt.wledVersion = "0.15.3";
        CHECK(settingsFrame(z, rt).find(" WLED= e{1} a{192.168.1.50} o{1} n{670} v{0.15.3}\n") != std::string::npos);
        // back to the MagicLink with 670 LEDs: its 511 maximum spread over the sides, address kept
        ch = rp::apply(parse("AmbiVision4 WLED= e{0}\n").settings, z);
        CHECK(ch.magicLink); CHECK(ch.leds); CHECK(!z.wledEnabled);
        CHECK_EQ(rp::ledTotal(z), 511);
        CHECK(z.wledAddr == "192.168.1.50");
        // a settings file with WLED off and too many LEDs (edited by hand): brought back under 511 at load
        DeviceConfig x;
        x.cLeftLED = x.cRightLED = 200; x.cTopLED = x.cBottomLED = 300;
        rp::sanitize(x);
        CHECK(rp::ledTotal(x) <= 511 && rp::ledTotal(x) > 0);
    }

    // DEBUG_LOG: persistent detailed log (0/1), sent back by "5" with the effective state a{...}
    {
        DeviceConfig z;
        CHECK(!z.debugLog);
        CHECK(settingsFrame(z, Runtime()).find(" DEBUG_LOG= {0} a{0}\n") != std::string::npos);
        ch = rp::apply(parse("AmbiVision4 DEBUG_LOG={1} \n").settings, z);
        CHECK(z.debugLog); CHECK(ch.debugLog); CHECK(ch.any()); CHECK(ch.ignored.empty());
        Runtime rt; rt.debugActive = true;
        const std::string f = settingsFrame(z, rt);
        CHECK(f.find(" DEBUG_LOG= {1} a{1}\n") != std::string::npos);
        CHECK(f.find("DEBUG_LOG") < f.find("HUE_LIGHTS="));
        // Round trip through our own parser: the persistent value (first group)
        DeviceConfig back;
        rp::apply(parseSettings(f.substr(PREFIX_LEN)), back);
        CHECK(back.debugLog);
        ch = rp::apply(parse("AmbiVision4 DEBUG_LOG={0} \n").settings, z);
        CHECK(!z.debugLog); CHECK(ch.debugLog);
        // Invalid value: refused, nothing modified
        const char *bad[] = {"AmbiVision4 DEBUG_LOG={2} \n", "AmbiVision4 DEBUG_LOG={} \n", "AmbiVision4 DEBUG_LOG={oui} \n"};
        for (const char *b : bad) {
            z.debugLog = true;
            ch = rp::apply(parse(b).settings, z);
            CHECK(z.debugLog); CHECK(!ch.debugLog); CHECK(!ch.any()); CHECK_EQ(ch.ignored.size(), size_t(1));
        }
        // DEBUG_OUTPUTS_ON_NOW: one-shot action, does not touch the persistent value
        z.debugLog = false;
        ch = rp::apply(parse("AmbiVision4 DEBUG_OUTPUTS_ON_NOW \n").settings, z);
        CHECK(ch.debugOutputs); CHECK(!ch.debugLog); CHECK(!z.debugLog);
    }

    // Commands without argument and stream splitting (copy-free path)
    {
        CHECK(parse("AmbiVision6").type == Cmd::UpdateFirmware);
        CHECK(parse("AmbiVision7").type == Cmd::SetDefault);
        CHECK(parse("AmbiVision").type == Cmd::None);
        CHECK(parse("AmbiVisionX").type == Cmd::None);
        std::string buf = "xxAmbiVision21AmbiVision4 OVERALL_BRIGHTNESS={5";
        std::vector<std::string> cmds = splitStream(buf, true);
        CHECK_EQ(cmds.size(), size_t(1)); CHECK(cmds[0] == "AmbiVision21");
        CHECK(buf == "AmbiVision4 OVERALL_BRIGHTNESS={5"); // open brace: pending
        buf += "0} \n";
        cmds = splitStream(buf, false);
        CHECK_EQ(cmds.size(), size_t(1)); CHECK(cmds[0] == "AmbiVision4 OVERALL_BRIGHTNESS={50} \n"); CHECK(buf.empty());
    }

    // SSH_PASSWORD anti brute force: 3 failures -> refused for 5 min; a success resets
    {
        SshPasswordGuard g;
        CHECK(!g.blocked(1000));
        g.failed(1000); g.failed(2000); CHECK(!g.blocked(2000));
        g.succeeded(); g.failed(3000); g.failed(4000); CHECK(!g.blocked(4000)); // reset by the success
        g.failed(5000); CHECK(g.blocked(5000)); CHECK(g.blocked(5000 + 299999));
        g.failed(6000); CHECK(g.blocked(5000 + 299999));                        // no endless extension
        CHECK(!g.blocked(5000 + 300000));
        g.failed(400000); g.failed(400001); CHECK(!g.blocked(400001)); g.failed(400002); CHECK(g.blocked(400002));
        SshPasswordGuard z0; z0.failed(0); z0.failed(0); z0.failed(0); CHECK(z0.blocked(0)); // monotonic clock close to 0
    }

    // Update rollback (bootGuard)
    {
        bool reject = false;
        BootState s = parseBootState("");
        CHECK_EQ(s.fails, 0); CHECK(!s.pending);
        // Successful boots (even very short ones afterwards): never set aside
        for (int i = 0; i < 10; ++i) {
            s = bootStarted(s, reject); CHECK(!reject);
            s = bootSucceeded();
        }
        CHECK_EQ(s.fails, 0);
        // Clean stops before the success point (SIGTERM, reboot, restart after an update): do not count
        for (int i = 0; i < 10; ++i) {
            s = bootStarted(s, reject); CHECK(!reject);
            s = parseBootState(formatBootState(bootCleanExit(s)));
        }
        CHECK_EQ(s.fails, 0);
        // Crashes / power cuts before the success point: at the 3rd following restart, set aside
        s = bootStarted(s, reject); CHECK(!reject);                       // 1st boot, crashes
        s = parseBootState(formatBootState(s));
        s = bootStarted(s, reject); CHECK(!reject); CHECK_EQ(s.fails, 1); // crashes again
        s = bootStarted(parseBootState(formatBootState(s)), reject); CHECK(!reject); CHECK_EQ(s.fails, 2);
        s = bootStarted(parseBootState(formatBootState(s)), reject); CHECK(reject); CHECK_EQ(s.fails, 3);
        // A successful boot between two crashes resets the counter
        s = bootStarted(BootState(), reject); s = bootStarted(s, reject); CHECK_EQ(s.fails, 1);
        s = bootSucceeded(); s = bootStarted(s, reject); s = bootStarted(s, reject); CHECK_EQ(s.fails, 1); CHECK(!reject);
        // A crash after a clean stop: the counter resumes where it was
        s = bootCleanExit(s); s = bootStarted(s, reject); CHECK_EQ(s.fails, 1);
        // Old format (counter only, written by the previous version): boot in progress
        s = parseBootState("2"); CHECK_EQ(s.fails, 2); CHECK(s.pending);
        s = bootStarted(s, reject); CHECK(reject);
        CHECK(formatBootState(BootState()) == "0 0\n");
        s = parseBootState("n'importe quoi"); CHECK_EQ(s.fails, 0); CHECK(!s.pending);
    }

    // Answers
    CHECK(pingReply("abc123_V.36", 12345678, 7, true) == "AmbiVision(abc123_V.36) MagicLink(12345678v7)\n");
    CHECK(pingReply("x", 0, 0, false) == "AmbiVision(x) MagicLink not found\n");
    DeviceConfig s = sample();
    CHECK(calibResult(s) == "Calib_resultJ{3} A{78} Z{322} B{173} Y{173} C{475} X{121} D{620} V{278}");

    // Round trip: the "5" answer read back by our own parser gives the configuration back
    std::string frame = settingsFrame(s, Runtime());
    DeviceConfig back;
    rp::apply(parseSettings(frame.substr(sizeof(PREFIX) - 1)), back);
    CHECK_EQ(back.cBottomLED, 69); CHECK_EQ(back.cOffsetLED, 34); CHECK_EQ(back.screenTrackC.y, 121);
    CHECK_EQ(back.cameraGainR, 56); CHECK_EQ(back.hueLights.size(), size_t(1));

    // Hue lights: merge of the bridge list (the bridge is authoritative, placements are kept)
    {
        std::vector<HueLight> ls;
        HueLight placed; placed.name = "Ancien nom"; placed.id = 3; placed.from = 10; placed.to = 15; placed.x = 120; placed.y = 400;
        HueLight gone; gone.name = "Disparue"; gone.id = 9; gone.from = 50; gone.to = 55;
        ls = {placed, gone};
        CHECK(mergeHueLights(ls, {{5, "Office"}, {3, "Living room left"}, {5, "duplicate"}, {0, "invalid"}, {7, ""}}));
        CHECK_EQ(ls.size(), size_t(3));                       // 3, 5, 7; 9 disappeared from the bridge
        CHECK_EQ(ls[0].id, 3); CHECK(ls[0].name == "Living room left");
        CHECK_EQ(ls[0].from, 10); CHECK_EQ(ls[0].to, 15); CHECK_EQ(ls[0].x, 120); CHECK_EQ(ls[0].y, 400); // place kept
        CHECK_EQ(ls[1].id, 5); CHECK(ls[1].name == "Office"); CHECK_EQ(ls[1].from, 0); CHECK_EQ(ls[1].to, 0); // unplaced
        CHECK_EQ(ls[2].id, 7); CHECK(ls[2].name == "Light 7");  // empty name -> default name
        CHECK(!mergeHueLights(ls, {{3, "Living room left"}, {5, "Office"}, {7, ""}})); // nothing changed
        // Round trip through the protocol: an unplaced light stays unplaced
        DeviceConfig h = sample(); h.hueLights = ls;
        DeviceConfig hb;
        const std::string f = settingsFrame(h, Runtime());
        rp::apply(parseSettings(f.substr(sizeof(PREFIX) - 1)), hb);
        CHECK_EQ(hb.hueLights.size(), size_t(3)); CHECK_EQ(hb.hueLights[1].from, 0); CHECK_EQ(hb.hueLights[1].to, 0);
        CHECK(hb.hueLights[0].name == "Living room left");
        // At most 50 lights
        std::vector<std::pair<int, std::string>> many;
        for (int i = 1; i <= 60; ++i) many.emplace_back(i, "L");
        std::vector<HueLight> big;
        mergeHueLights(big, many); CHECK_EQ(big.size(), size_t(50));
    }

    // Initial LED distribution: reference values produced by the original JS function
    // (public/protocol.js autoDistributeLeds, run with node)
    {
        auto D = [](int t, bool m, int l, int tp, int r, int b, int o) {
            DeviceConfig c;
            c.userDefinedNumberOfLeds = false;
            autoDistributeLeds(c, t, m);
            CHECK_EQ(c.cLeftLED, l); CHECK_EQ(c.cTopLED, tp); CHECK_EQ(c.cRightLED, r);
            CHECK_EQ(c.cBottomLED, b); CHECK_EQ(c.cOffsetLED, o); CHECK(c.userDefinedNumberOfLeds);
        };
        D(108, true, 19, 34, 19, 36, 18);
        D(210, true, 37, 67, 37, 69, 34); // = factory configuration of a real device
        D(209, true, 37, 66, 37, 69, 34);
        D(209, false, 37, 66, 37, 69, 0);
        D(1, false, 0, 0, 0, 1, 0);
        D(37, true, 6, 11, 6, 14, 7);
        D(300, true, 54, 96, 54, 96, 48);
        D(511, false, 91, 163, 91, 166, 0);
        DeviceConfig c;
        CHECK(autoDistributeLeds(c, 210, true));
        CHECK(!autoDistributeLeds(c, 210, true)); // already distributed: nothing changes
        CHECK(!autoDistributeLeds(c, 0, true));
    }
    {
        // Firmware calibration: CALIBRATE= read (outside any), CALIBRATION= emitted when active
        DeviceConfig cc;
        Changes chc = rp::apply(parse("AmbiVision4CALIBRATE={camera}").settings, cc);
        CHECK(chc.calibrate); CHECK(chc.calibName == "camera"); CHECK(!chc.any());
        Runtime rc; rc.calibActive = true; rc.calibStep = "camera"; rc.calibPct = 40; rc.calibCode = 0;
        CHECK(settingsFrame(cc, rc).find("CALIBRATION= a{1} s{camera} {40} c{0}") != std::string::npos);
        // no CALIBRATION= line when inactive
        Runtime ri;
        CHECK(settingsFrame(cc, ri).find("CALIBRATION=") == std::string::npos);
    }
    // Factory reset: everything back to defaults except the MagicLink pairing (the kit's strip controller)
    {
        DeviceConfig c;
        c.magicLinkAddr = "00:21:08:35:71:84";
        c.magicLinkID = 7;
        c.magicLinkStartupMode = 1;
        c.cLeftLED = 37;
        c.hueUser = "key";
        const DeviceConfig d = store::factoryDefaults(c);
        CHECK(d.magicLinkAddr == "00:21:08:35:71:84" && d.magicLinkID == 7 && d.magicLinkStartupMode == 1);
        CHECK(d.cLeftLED == DeviceConfig().cLeftLED && d.hueUser.empty());
    }

    return report("remote");
}
