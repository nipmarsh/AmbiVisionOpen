// Application: 45457 server (UDP + TCP), configuration, glue between the modules
// (capture, MagicLink, Hue, microphone, IR, front LEDs, updates, maintenance).
#pragma once
#include "core/loop.h"
#include "bt_finder.h"
#include "core/net.h"
#include "mire.h"
#include "model.h"
#include "remote_proto.h"
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

class Engine;
class MagicLink;
class Wled;
class Hue;
class AudioInput;
class IrReceiver;
class Updater;
struct ScreenResult;

class App {
public:
    App(const std::string &settingsPath, core::Loop *loop);
    ~App();
    App(const App &) = delete;
    App &operator=(const App &) = delete;
    bool start(uint16_t port = 45457);

private:
    using Reply = std::function<void(const std::string &)>;
    // TCP client: command splitting buffer and silence timer (probable end of command)
    struct TcpClient {
        core::TcpConn::Ptr sock;
        std::string buf;
        core::Timer idle;
        int idleMs = 0;   // timer delay (50 ms, or 2 s for an obviously truncated command)
    };

    void readUdp(const char *data, size_t n, const core::Addr &from);
    void newTcp(core::TcpConn::Ptr s);
    void newMireHttp(core::TcpConn::Ptr s);
    void readTcp(TcpClient *c, const char *data, size_t n, bool flush);
    void dropClient(TcpClient *c);
    void onPhoto();
    void saveNow();
    void onIr(int code);
    void onScreen(const ScreenResult &r);
    void ledTick();
    void updateLeds();
    void handle(const std::string &command, const Reply &reply);
    void logCommand(const rp::Command &cmd) const;
    void applyConfig();
    void adoptLinkLedCount(int firmware, int hwLeds); // strip (re)connected: its LED count is authoritative
    void adoptWledLedCount(int leds);                 // WLED answered /json/info: same rule, on a new count
    // Strip controller search (no Bluetooth address known, see bt_finder.h)
    bool linkSearchWanted() const;
    void linkSearchTick();
    void adoptLinkAddr(const std::string &btAddr);    // a device sent a status frame: it is the controller
    void applyLogLevel();
    void setMode(int mode);
    void nextSubmode();
    void sendCalibResult(const Reply &reply);
    void sendLogs(const Reply &reply);
    void changeSshPassword(rp::Changes &ch);
    void applyAudio();
    void applyMoodAutoOff();
    void updateHueDriving(); // combines hueEnabled/mode/activity -> Hue::setDriving (snapshot/restore)
    void setupHotspotIfNeeded(bool force = false); // setup access point (10 min)
    void joinWifi(const std::string &ssid, const std::string &password); // leaves the access point, reopens it on failure
    void factoryReset();                           // erase everything, forget the Wi-Fi, restart the box
    void renewSealKey();                           // new X25519 pair for CONNECTION_SEALED (seal.h)
    rp::Runtime runtime() const;

    core::Loop *loop_;
    std::string path_;
    DeviceConfig cfg_;
    // Modules (destroyed with the application)
    std::unique_ptr<Engine> engine_;
    std::unique_ptr<MagicLink> link_;
    std::unique_ptr<Hue> hue_;
    std::unique_ptr<Wled> wled_;            // WLED output (DDP) instead of the MagicLink when enabled
    std::unique_ptr<AudioInput> audio_;
    std::unique_ptr<IrReceiver> ir_;
    std::unique_ptr<Updater> updater_;
    core::UdpSocket udp_;
    core::TcpServer tcp_;
    core::Timer saveTimer_, ledTimer_, irTimer_, moodOffTimer_, linkSearchTimer_;
    core::Loop::TimerId photoTimeout_ = 0, irFlashTimer_ = 0;
    std::vector<Reply> photoWaiters_;
    // Test pattern page served over HTTP (mire.h, port mire::PORT): colour set by MIRE=, sequence bumped on each set
    core::TcpServer mireHttp_;
    bool mireListening_ = false;
    int mireColour_ = 0;
    unsigned mireSeq_ = 1;
    mire::Want mireWant_;                   // pattern wanted on the Cast device (MIRE_WANT=)
    int64_t castScanUntil_ = 0;             // CAST_SCAN=: asked of the web remote of the box for a few seconds
    bool castDeviceSet_ = false;            // CAST_DEVICE= received since the start (the web remote keeps it)
    std::string castDevice_;
    struct MireConn { core::TcpConn::Ptr sock; std::string buf; };
    std::vector<std::unique_ptr<MireConn>> mireConns_;
    void dropMireConn(MireConn *c);
    std::string name_;                      // "<board>_V.<version>" (ping, VERSION), computed once
    std::string magicLinkDev_;              // $AMBI_MAGICLINK_DEV (read once)
    std::string wifi_;
    std::string timezone_;   // device time zone (timedatectl), refreshed with the Wi-Fi name
    bool ntpSynced_ = false;
    int64_t wifiChecked_ = -1;   // monotonic clock (nowMs); -1 = never
    unsigned hotspotGen_ = 0;    // bumped at each access point opening / Wi-Fi attempt: stale timers do nothing
    std::string lastJoinId_;     // SHA-256 of the last Wi-Fi request (SSID \0 password), to drop its UDP/TCP twin
    int64_t lastJoinMs_ = 0;
    int sshSeq_ = 0, sshCode_ = 0; // SSH_PASSWORD_RESULT: requests handled, result of the last one
    bool resetting_ = false, rebooting_ = false; // factory reset in progress
    bool joinBusy_ = false, hasPendingJoin_ = false; // a Wi-Fi attempt is running / another one waits
    std::pair<std::string, std::string> pendingJoin_;
    uint8_t sealPriv_[32] = {}, sealPub_[32] = {}; // device key for sealed Wi-Fi credentials (never saved)
    int irProgramming_ = 0;   // apprentissage IR : appuis restants (6..1)
    int64_t irFlashUntil_ = 0;
    bool ledPhase_ = false;                 // red LED blinking (IR learning)
    int ledRed_ = -1;                       // last written state of the red LED (-1 = unknown)
    bool sshApplied_ = false, sshState_ = false;
    bool sshPasswordSet_ = false;
    bool sshPasswordBusy_ = false;          // one change at a time (no bursts of attempts)
    rp::SshPasswordGuard sshGuard_;         // 3 failures -> refused for 5 min
    bool envDebug_ = false;                 // AMBI_DEBUG=1: detailed log no matter what
    bool debugNow_ = false;                 // DEBUG_OUTPUTS_ON_NOW: detailed log until restart
    bool hueDriving_ = false;               // last "sync drives the lights" state sent to Hue
    bool audioWanted_ = false;              // audio mode requested at the last applyConfig
    int64_t audioTry_ = -1;                 // last attempt to open the microphone (ms; -1 = never)
    int moodOffArmed_ = -1;                 // AUTO_OFF_MOOD of the armed timer (-1 = not in mood mode)
    std::vector<std::unique_ptr<TcpClient>> clients_; // TCP clients, oldest first
    // Last configuration sent to the MagicLink (avoids resending the tables on every setting)
    std::vector<int> linkSig_;
    std::string linkSigText_;
    int wledSeenLeds_ = 0;                  // last LED count announced by WLED (0: none since enabled)
    btf::Finder linkFinder_;                // strip controller search (empty magicLinkAddr)
    std::shared_ptr<bool> alive_ = std::make_shared<bool>(true); // async callbacks after destruction
};
