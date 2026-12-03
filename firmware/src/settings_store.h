// Reading/writing DeviceConfig in the settings file (QSettings-compatible INI format, implemented by
// core::IniFile, group [DeviceSettings]). Unknown keys in the file are preserved.
#pragma once
#include "model.h"
#include <string>

namespace store {
std::string defaultPath();                   // $AMBI_SETTINGS or /home/lufa/ZXY_AmbiVisionPRO_Settings
DeviceConfig load(const std::string &path);
void save(const std::string &path, const DeviceConfig &c);
DeviceConfig factoryDefaults(const DeviceConfig &current); // everything back to defaults (as new)
}
