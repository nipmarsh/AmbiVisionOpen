// Reading/writing DeviceConfig in the settings file (QSettings-compatible INI format, implemented by
// core::IniFile, group [DeviceSettings]). Unknown keys in the file are preserved.
#pragma once
#include "model.h"
#include <string>

namespace store {
std::string defaultPath();                   // $AMBI_SETTINGS or /home/lufa/ZXY_AmbiVisionPRO_Settings
DeviceConfig load(const std::string &path);
void save(const std::string &path, const DeviceConfig &c);

// Back to new, like a device fresh from the factory (resale): EVERYTHING returns to defaults (LEDs, corners,
// calibrations, IR remote, Hue pairing, SSH off), except the pairing with the MagicLink. The strip
// controller ships with the box as one kit and nothing in the remote can find its Bluetooth address again:
// erasing it left the box with no LEDs at all, and with no strip to read the LED count from. Wi-Fi networks
// are forgotten by App (system level), not here.
inline DeviceConfig factoryDefaults(const DeviceConfig &current)
{
    DeviceConfig c;
    c.magicLinkAddr = current.magicLinkAddr;
    c.magicLinkID = current.magicLinkID;
    c.magicLinkStartupMode = current.magicLinkStartupMode;
    return c;
}
}
