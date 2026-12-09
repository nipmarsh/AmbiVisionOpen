// System commands (no shell: arguments are passed as is, never interpreted). The program runs as user lufa;
// privileged commands are prefixed with sudo -n (never waits for a password) when not root.
// Commands started from the main thread are asynchronous (runAsync): nmcli can take 45 s, systemctl several
// seconds; the event loop (network 45457, Hue, front LEDs) must not stall meanwhile.
#pragma once
#include <functional>
#include <string>
#include <vector>

namespace sys {
using Args = std::vector<std::string>;
// Runs the command and waits for it; returns the exit code (-1 on failure), output in `out`.
// Blocking: for worker threads and short commands only.
int run(const std::string &program, const Args &args, std::string *out = nullptr, int timeoutMs = 10000, bool privileged = false);
// Asynchronous version (main loop thread): `done(code, output)` at the end, code -1 on failure or timeout.
// `input` is written to standard input then closed (secrets: never as an argument, visible in ps).
using Done = std::function<void(int code, const std::string &out)>;
void runAsync(const std::string &program, const Args &args, int timeoutMs = 10000, bool privileged = false,
              const Done &done = Done(), const std::string &input = std::string());

void bindRfcomm(const std::string &btAddr);       // rfcomm release all + rfcomm bind rfcomm0 <addr> (blocking)
// Bluetooth Classic scan (bluetoothctl, async, about 15 s; no sudo: the D-Bus policy of bluez lets any user
// talk to bluetoothd): done(output of "scan bredr" followed by "devices"), to parse with btf::parseScan
void scanBluetooth(const std::function<void(const std::string &out)> &done);
void setDateTime(const std::string &date, const std::string &clock); // timedatectl (async); ignored when NTP-synced
void enableNtp();                                                    // timedatectl set-ntp 1 (systemd-timesyncd, async)
void setTimezone(const std::string &tz);                             // timedatectl set-timezone (async)
void timeInfo(const std::function<void(const std::string &tz, bool ntp)> &done); // time zone, NTP-synced
// nmcli (async): closes the setup access point, rescans, connects; done(true) once connected
void connectWifi(const std::string &ssid, const std::string &password, const std::function<void(bool)> &done = {});
void wifiName(const std::function<void(const std::string &)> &done); // current SSID (nmcli, async)
void savedWifi(const std::function<void(std::vector<std::string>)> &done); // saved Wi-Fi networks (except the hotspot)
void startHotspot();                          // open access point "ambivisionpro" (10.42.0.1)
void stopHotspot();
void forgetWifi(const std::function<void()> &done = {}); // forgets every saved network (factory reset)
void reboot();                                // sudo reboot (factory reset)
void resetSshPassword();                      // locks lufa's password again (ambi-ssh-password --reset)
void enableDebugAccess();                     // sshd + serial console (DEBUG_OUTPUTS_ON_NOW)
std::string boardId();                        // board identifier (SoC serial number)
// fsync of a file or a directory (dir = true): data on the medium before an atomic rename
bool fsyncPath(const std::string &path, bool dir = false);
void setLed(const char *name, bool on);       // front LED: "red_led" (PA17), "green_led" (PL10)
void setSsh(bool on);                         // sshd (systemctl start/stop ssh)
// Password of user lufa (SSH_PASSWORD): sudo -n /usr/local/sbin/ambi-ssh-password, new then old (empty if
// none) on standard input, two lines, never as an argument. The script checks the old one against
// /etc/shadow. `done(code)`: 0 success, 5 old password missing or wrong, other = failure. Nothing of the
// secret is logged.
constexpr int SSH_PASSWORD_BAD_OLD = 5;
void setSshPassword(const std::string &password, const std::string &oldPassword, const std::function<void(int)> &done);

// Small file helpers
bool fileExists(const std::string &path);
bool readFile(const std::string &path, std::string &out, size_t maxBytes = 16 << 20);
bool writeFile(const std::string &path, const std::string &data, bool sync = false); // truncates
std::string dirName(const std::string &path);   // "/a/b/c" -> "/a/b"; "c" -> "."
std::string env(const char *name);              // "" when unset
std::string trim(const std::string &s);
std::string executablePath();                   // /proc/self/exe
}
