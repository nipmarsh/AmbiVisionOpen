// Device configuration (plain C++). Field names follow the keys of the settings file
// /home/lufa/ZXY_AmbiVisionPRO_Settings ([DeviceSettings]) so that an existing configuration is
// taken over as is (see settings_store.cpp).
// Values are stored as transmitted on the network (no scale conversion).
#pragma once
#include <string>
#include <vector>

struct Point {
    int x = 0, y = 0;
    constexpr Point() = default;
    constexpr Point(int x_, int y_) : x(x_), y(y_) {}
};

struct HueLight {
    std::string name;
    int id = 0;
    int from = 0, to = 0;   // tracked segment of the perimeter, in %
    int x = 0, y = 0;       // position in the editor (×1000)
};

enum Mode { MODE_CAPTURE = 1, MODE_MOOD = 2, MODE_AUDIO = 3, MODE_OFF = 4 };

struct DeviceConfig {
    // Modes
    int currentMode = MODE_CAPTURE, prevMode = MODE_CAPTURE;
    int captureMode = 2, moodMode = 2, audioMode = 1;
    int currentMoodColorR = 255, currentMoodColorG = 140, currentMoodColorB = 60;
    int moodSpeed = 0;

    // LED
    bool userDefinedNumberOfLeds = true;
    int cLeftLED = 0, cTopLED = 0, cRightLED = 0, cBottomLED = 0, cOffsetLED = 0;
    int cLEDtype = 2;                     // 1 = RGBW, 2 = RGB
    int cLeftBrightness = 50, cTopBrightness = 50, cRightBrightness = 50, cBottomBrightness = 50;
    int overallBrigthness = 80;           // (sic) orthographe d'origine
    int gammaRed = 100, gammaGreen = 100, gammaBlue = 100;
    int reductionRed = 255, reductionGreen = 255, reductionBlue = 255; // SCALE
    int wallMode = 0, wallManualColor = 0;
    int colorsStabilization = 0;
    // Extension: gain per side and per channel in % (left, top, right, bottom × R, G, B)
    // WLED strip only: white balance (LED_WHITE, K, 6600 = neutral). WLED's own gamma stays off (its 2.8 spoilt the
    // colours): the output gamma is GAMMAS above, shared with the MagicLink (1.5 chosen by eye on the box).
    int wledWhiteK = 6600;
    // WLED_OUTPUT (extension): anti-flicker threshold of the fine output in hundredths of a level, ordered dither
    int wledHold = 80;
    bool wledDither = true;
    int wledGain[3] = {100, 100, 100}; // measured by CALIBRATE={strip} (LED_WHITE r g b, %)
    // Measured by the camera calibration on the grey pattern (the camera's per-side colour shading): it corrects
    // captured colours only, never the fixed colours of the other modes (a white would turn green)
    int zoneGain[4][3] = {{100, 100, 100}, {100, 100, 100}, {100, 100, 100}, {100, 100, 100}};

    // Screen and capture
    Point screenTrackA, screenTrackB, screenTrackC, screenTrackD; // corners (640×480 frame)
    int tvOrientation = 1;                // J{n}, n = 1..4
    int screenCalibrationState = 0;
    int selectedScreenType = 0;
    // Capture zones, in %: explicit factory default 2 % / 23 % (0 width = up to the centre)
    int aSidesOffset = 2, aSidesWidth = 23, aTopBottomOffset = 2, aTopBottomWidth = 23;
    bool blackBars = true;
    bool cameraHd = true;   // 1280×720 capture (16:9 band of the field at double resolution); otherwise 640×480
    int lensDistortion = 0; // lens distortion k × 1000 (−1000..300, < 0 = barrel), see lens.h
    int lensCenterX = 3200; // optical centre, tenths of a logical pixel (2200..4200)
    int lensCenterY = 2400; // (1400..3400)

    // Camera
    int cameraGainR = 100, cameraGainG = 100, cameraGainB = 100; // gain + 100
    int gainRangeMin = 25, gainRangeMax = 145, gainSmoothing = 2;
    int cameraExposure = 887; // (legacy) exposure in ‰ of the frame: superseded by dlpPeriodUs
    // Colour wheel period of the DLP projector (µs; 0 = no locking, whole frame). The exposure is the largest
    // whole number of periods within the frame, whatever the mode (30 or 60 fps): otherwise colour bands.
    // Measured by step 0; 4167 = 240 Hz.
    int dlpPeriodUs = 4167;
    // Real-time gain: the REFERENCE gain is the one that brings the screen white to its normal level (measured
    // by step 0); colours are scaled down like the picture when the gain goes beyond fx::darkThreshold
    // (darkBoost 0: from the reference gain, LEDs faithful to the picture brightness; 100: never).
    int gainRef = 24;
    int darkBoost = 50;
    int darkFloor = 8;   // DARK_FLOOR: residual white of dark scenes (0 = black, 40 max)

    // Capture profiles
    int generalEyestrainDeadzone = 60, generalSmoothing = 15, generalMixingRatio = 30, generalFPS = 48;
    int userEyestrainDeadzone = 20, userSmoothing = 5, userMixingRatio = 50, userFPS = 44;

    // Automations (raw thresholds 0..100, 50 = factory setting)
    int turnOffThreshold = 50, turnOnThreshold = 50, turnOnLightThreshold = 50;
    // Standby on moving pictures: motion threshold (1..20, raw metric), delay without content (10..600 s)
    int motionThreshold = 4, idleOffSeconds = 60; // raw metric threshold: camera noise ≈ 2..3
    // Adaptive threshold: margin above the measured camera noise (tenths, 0..50) and on/off (activity.h)
    int motionMargin = 15;
    bool motionAdapt = true;
    // LED_SMOOTH (extension): spatial smoothing widths, sigmas in 1/10000 of the strip (0 = off); 71 / 143 = 3 / 6 of 421
    int smoothLight = 71, smoothColour = 143;
    int calibDone = 0; // calibration steps done (bits: 1 exposure, 2 camera)
    bool nightLight = false, standbyInDaylight = false, workInDark = false;
    bool applyThresholdsToAllModes = false, switchToMood = false, moodAutoOff = true;

    // Network, system
    bool pingLocal = true, pingInternet = true, autoUpdate = false;

    // Hue
    bool hueEnabled = false;
    int hueBrigthness = 0, hueDeadZone = 0, hueSmoothing = 0;
    std::string hueUser, hueBridge;
    std::vector<HueLight> hueLights;

    // MagicLink
    std::string magicLinkAddr;
    long magicLinkID = 0;
    int magicLinkStartupMode = 0;         // 0 = Bluetooth/serial, 1 = Wi-Fi (UDP 45450)

    // WLED output (extension, ddp.h): colours sent over DDP to an ESP32 running WLED instead of the MagicLink
    bool wledEnabled = false;
    std::string wledAddr;                 // IPv4 of the WLED controller (kept when switching back to the MagicLink)
    std::string wledMac;                  // its MAC (12 lower-case hex): followed by mDNS when DHCP moves it

    // IR remote: two learnt codes per action (0 = none)
    int irChangeMode = 0, irChangeMode2 = 0, irChangeSubmode = 0, irChangeSubmode2 = 0, irDisable = 0, irDisable2 = 0;
    int preprevMode = MODE_CAPTURE;       // mode restored after "off"

    // Maintenance
    bool sshEnabled = true;               // sshd left running
    std::string updateUrl;                // folder containing latest.json (empty = no updates)
    bool debugLog = false;                // DEBUG_LOG: persistent detailed log (info + debug)
};
