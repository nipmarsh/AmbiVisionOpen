#include "magiclink.h"
#include "log.h"
#include "system.h"
#include <algorithm>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <arpa/inet.h>
#include <fcntl.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <termios.h>
#include <unistd.h>

constexpr int MagicLink::ML_UDP_PORT;
constexpr int MagicLink::HOLD_MS;

// Monotonic clock: delays must not jump when the system time is set
// (time set by the app, NTP at boot).
static int64_t monoMs()
{
    timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return int64_t(ts.tv_sec) * 1000 + ts.tv_nsec / 1000000;
}

MagicLink::MagicLink()
{
    luts_.identity();
    memset(&peer_, 0, sizeof peer_);
    // Wake-up pipe: submit()/configure()/shutdown() interrupt the thread's poll()
    if (::pipe2(wakeFd_, O_NONBLOCK | O_CLOEXEC) != 0) {
        wakeFd_[0] = wakeFd_[1] = -1; // fallback: bounded waits (≤ 200 ms)
    }
}

MagicLink::~MagicLink()
{
    shutdown();
    // RFCOMM open (Bluetooth connection) in progress: it may block for a long time. The thread must not
    // outlive the object (members, wakeFd_): beyond 3 s, the process ends immediately
    // (core::Thread::stuck, see thread.h)
    stopWait(3000, "MagicLink");
    for (int fd : wakeFd_)
        if (fd >= 0) ::close(fd);
}

void MagicLink::wake()
{
    if (wakeFd_[1] >= 0 && !wakePending_.exchange(true)) {
        const char c = 1;
        if (::write(wakeFd_[1], &c, 1) < 0) wakePending_ = false;
    }
}

void MagicLink::configure(const Setup &s)
{
    {
        std::lock_guard<std::mutex> l(mutex_);
        // The link change (Wi-Fi / Bluetooth, address, port) is decided by run(), which compares the new
        // link with the one actually open (see run()).
        setup_ = s;
        setupChanged_ = true;
    }
    wake();
}

void MagicLink::submit(const uint8_t *rgb, size_t n)
{
    {
        std::lock_guard<std::mutex> l(mutex_);
        if (hasPending_ && connected_) ++replaced_;
        pending_.assign(rgb, rgb + n); // capacity kept: no allocation
        pendingAtMs_ = monoMs();
        hasPending_ = true;
    }
    wake();
}

void MagicLink::shutdown()
{
    quit_ = true;
    wake();
}

void MagicLink::reconnect()
{
    {
        std::lock_guard<std::mutex> l(mutex_);
        reopen_ = true;
    }
    wake();
}

MagicLink::Stats MagicLink::stats() const
{
    std::lock_guard<std::mutex> l(mutex_);
    // Safety net: measurements older than two periods (thread blocked in an RFCOMM open, for example)
    // -> zeros rather than frozen numbers
    if (lastStatsAtMs_ && monoMs() - lastStatsAtMs_ > 65000) {
        Stats z;
        z.pacing = lastStats_.pacing;
        return z;
    }
    return lastStats_;
}

int MagicLink::effectivePacing() const
{
    if (envPacing_ >= 0) return envPacing_;
    return std::max(0, std::min(int(ml::PACING_AUTO), cur_.pacing));
}

bool MagicLink::openPort()
{
    const Setup &s = cur_;
    openLink_ = LinkKey(s);
    udp_ = s.wifi;
    havePeer_ = false;
    scanner_.buf.clear();
    if (udp_) {
        // MagicLink Wi-Fi: port 45450 on both sides, discovery by broadcast
        fd_ = ::socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
        if (fd_ < 0) return false;
        const int one = 1;
        setsockopt(fd_, SOL_SOCKET, SO_BROADCAST, &one, sizeof one);
        setsockopt(fd_, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
        sockaddr_in a;
        memset(&a, 0, sizeof a);
        a.sin_family = AF_INET;
        a.sin_port = htons(ML_UDP_PORT);
        a.sin_addr.s_addr = htonl(INADDR_ANY);
        if (::bind(fd_, reinterpret_cast<sockaddr *>(&a), sizeof a) < 0) {
            logw("MagicLink Wi-Fi: UDP port %d unavailable (%s)", ML_UDP_PORT, strerror(errno));
            ::close(fd_);
            fd_ = -1;
            return false;
        }
        lastSearchMs_ = 0;
        logi("MagicLink Wi-Fi: searching on port %d", ML_UDP_PORT);
        return true;
    }
    if (!s.btAddr.empty() && s.device.compare(0, 11, "/dev/rfcomm") == 0) sys::bindRfcomm(s.btAddr);
    // Opening the bound RFCOMM device triggers the Bluetooth connection (blocking).
    // O_CLOEXEC: a child process must not keep the link open.
    fd_ = ::open(s.device.c_str(), O_RDWR | O_NOCTTY | O_NONBLOCK | O_CLOEXEC);
    if (fd_ < 0) {
        // Logged once per cause (new attempt every 5 s)
        if (errno != lastOpenErrno_) logw("MagicLink: cannot open %s (%s)", s.device.c_str(), strerror(errno));
        lastOpenErrno_ = errno;
        return false;
    }
    lastOpenErrno_ = 0;
    termios t;
    if (tcgetattr(fd_, &t) == 0) {
        cfmakeraw(&t);
        cfsetispeed(&t, B921600);
        cfsetospeed(&t, B921600);
        t.c_cflag |= CLOCAL | CREAD;
        t.c_cflag &= ~(CSTOPB | PARENB | CRTSCTS);
        tcsetattr(fd_, TCSANOW, &t);
    }
    tcflush(fd_, TCIOFLUSH);
    logi("MagicLink: %s open (%s)", s.device.c_str(), s.btAddr.empty() ? "serial" : s.btAddr.c_str());
    return true;
}

void MagicLink::closePort(int retryMs)
{
    const int64_t now = monoMs();
    if (fd_ >= 0) ::close(fd_);
    fd_ = -1;
    scanner_.buf.clear();
    havePeer_ = false;
    lastFrame_.clear();
    nextOpenMs_ = std::max(nextOpenMs_, now + retryMs);
    // No more sync: SYNC_STATS at zero (fps 0) until the first period after reconnection,
    // instead of the numbers of the last connected period
    {
        std::lock_guard<std::mutex> l(mutex_);
        Stats z;
        z.pacing = effectivePacing();
        lastStats_ = z;
        lastStatsAtMs_ = 0;
        replaced_ = 0;
    }
    stFrames_ = stUnchanged_ = stStalls_ = 0;
    stFrameMs_ = stAgeMs_ = 0;
    if (connected_) {
        connected_ = false;
        // Auto mode: a link loss slows the pacing down
        if (effectivePacing() == ml::PACING_AUTO) auto_.trouble(now, status_.delay);
        auto_.windowStartMs = -1;
        if (statusChanged_) statusChanged_(false, firmware_, 0);
    }
}

// Waits at most `timeoutMs` for a wake-up (submit, configure...) or data from the controller, and
// processes the latter (status frames), including during the pauses between packets.
void MagicLink::pollIo(int timeoutMs)
{
    pollfd p[2];
    int n = 0;
    p[n++] = pollfd{wakeFd_[0], POLLIN, 0};
    if (fd_ >= 0) p[n++] = pollfd{fd_, POLLIN, 0};
    if (wakeFd_[0] < 0) timeoutMs = std::min(timeoutMs, 200);
    if (::poll(p, nfds_t(n), std::max(0, timeoutMs)) <= 0) return;
    if (p[0].revents & POLLIN) {
        // Drain the pipe UNTIL EAGAIN, and ONLY THEN lower the flag. In the reverse order, a concurrent
        // wake() could write its byte in between, byte immediately drained here: flag raised and pipe
        // empty, no wake() would write any more -> wake-ups lost for good (100 ms waits, ~10 frames/s
        // ceiling). In this order no event is lost:
        //  - a wake() that sees the flag still raised (before the reset) writes nothing, but its state
        //    (pending_, setup_, quit_...) is written BEFORE and read again by run() after pollIo;
        //  - a wake() after the reset writes a byte: the next poll() wakes up;
        //  - at worst one byte stays in the pipe with the flag lowered: one wake-up too many.
        char b[64];
        for (;;) {
            const ssize_t r = ::read(wakeFd_[0], b, sizeof b);
            if (r > 0 || (r < 0 && errno == EINTR)) continue;
            break; // 0 (impossible: write end open) or EAGAIN: pipe empty
        }
        wakePending_ = false;
    }
    if (n > 1 && p[1].revents) {
        if (udp_) readUdp();
        else readTty(p[1].revents);
    }
}

void MagicLink::readTty(short revents)
{
    bool lost = (revents & (POLLERR | POLLHUP | POLLNVAL)) != 0;
    if (revents & POLLIN) {
        uint8_t b[256];
        for (;;) {
            const ssize_t n = ::read(fd_, b, sizeof b);
            if (n > 0) {
                uint8_t fw = uint8_t(firmware_);
                for (const ml::Status &st : scanner_.feed(b, size_t(n), fw)) {
                    handleStatus(st);
                    if (fd_ < 0) return;
                }
                if (size_t(n) < sizeof b) break;
                continue;
            }
            if (n == 0) lost = true; // end of file: link hung up
            else if (errno == EINTR) continue;
            else if (errno != EAGAIN && errno != EWOULDBLOCK) lost = true;
            break;
        }
    }
    if (lost) {
        logw("MagicLink : liaison perdue");
        closePort(2000);
    }
}

// Broadcast of MAGIC_LINK_ARE_YOU_THERE on each network every 3 s, as long as no controller answered
// MAGIC_LINK_SEARCH_RESPONSE.
void MagicLink::searchUdp()
{
    static const char Q[] = "MAGIC_LINK_ARE_YOU_THERE";
    ifaddrs *ifs = nullptr;
    if (getifaddrs(&ifs) == 0) {
        for (ifaddrs *i = ifs; i; i = i->ifa_next) {
            if (!i->ifa_broadaddr || !i->ifa_addr || i->ifa_addr->sa_family != AF_INET || !(i->ifa_flags & IFF_BROADCAST)) continue;
            sockaddr_in b = *reinterpret_cast<sockaddr_in *>(i->ifa_broadaddr);
            b.sin_port = htons(ML_UDP_PORT);
            ::sendto(fd_, Q, sizeof Q - 1, 0, reinterpret_cast<sockaddr *>(&b), sizeof b);
        }
        freeifaddrs(ifs);
    }
}

void MagicLink::readUdp()
{
    uint8_t buf[1500];
    for (int k = 0; k < 32 && fd_ >= 0; ++k) {
        sockaddr_in from;
        socklen_t fl = sizeof from;
        const ssize_t n = ::recvfrom(fd_, buf, sizeof buf, 0, reinterpret_cast<sockaddr *>(&from), &fl);
        if (n <= 0) return;
        static const char RESP[] = "MAGIC_LINK_SEARCH_RESPONSE";
        if (std::search(buf, buf + n, RESP, RESP + sizeof RESP - 1) != buf + n) {
            if (!havePeer_ || peer_.sin_addr.s_addr != from.sin_addr.s_addr)
                logi("MagicLink Wi-Fi: controller at %s:%d", inet_ntoa(from.sin_addr), ntohs(from.sin_port));
            peer_ = from;
            havePeer_ = true;
            continue;
        }
        if (havePeer_ && from.sin_addr.s_addr == peer_.sin_addr.s_addr) {
            for (ssize_t i = 0; i + 15 <= n; ++i) {
                const ml::Status st = ml::parseStatus15(buf + i, 15);
                if (st.valid) {
                    handleStatus(st);
                    break;
                }
            }
        }
    }
}

void MagicLink::handleStatus(const ml::Status &st)
{
    const int64_t now = monoMs();
    const bool first = !connected_;
    status_ = st;
    lastStatusMs_ = now;
    firmware_ = st.firmware;
    opts_.firmware = st.firmware;
    // Frame options:
    // fw >= 5: bit 7 of the sub-code + CRC; 4-bit mask in 24-bit mode
    opts_.smoothingFlag = st.firmware >= 5;
    opts_.crcFlag = st.firmware >= 5;
    opts_.mask4bit = st.color24bit;
    const bool flag40 = udp_ && (st.config & 0x40); // Wi-Fi state only
    if (first) {
        delay_ = ml::DelayAnalyzer(); // pause 8 on connection
        configTries_ = 0;
        lastConfigMs_ = now - 600000;
        lastFrame_.clear();
        // Sleep (pause + 15) ms before the first frame
        slotAtMs_ = now + delay_.pause + 15;
        statsStartMs_ = now;
        stFrames_ = stUnchanged_ = stStalls_ = 0;
        stFrameMs_ = stAgeMs_ = 0;
        connected_ = true;
        logi("MagicLink: connected, firmware %d, %u LEDs known, %s, half=%u, pacing %s", st.firmware, st.ledCount,
             st.color24bit ? "24 bits" : "16 bits", st.halving, ml::pacingName(effectivePacing()));
        if (statusChanged_) statusChanged_(true, st.firmware, int(st.ledCount));
    }
    // Original pacing: DelayAnalyzer
    const int before = delay_.pause;
    if (delay_.update(now / 1000, st.delay, st.firmware, flag40) && delay_.pause != before)
        logd("MagicLink : pause %d -> %d ms (compteur d'incidents +%u)", before, delay_.pause, delay_.lastDelta);
    linkQuality_ = delay_.linkQuality(st.hwFlags);
    if (effectivePacing() == ml::PACING_AUTO) {
        const int r = auto_.onStatus(now, st.delay, ml::errorThreshold(st.firmware, flag40));
        if (r > 0) logd("MagicLink: auto pacing faster, level %d/%d", auto_.level, ml::AUTO_MAX_LEVEL);
        else if (r < 0) logi("MagicLink: auto pacing slower (incidents reported), level %d/%d", auto_.level, ml::AUTO_MAX_LEVEL);
    }
}

ml::Config MagicLink::desiredConfig() const
{
    ml::Config c;
    c.colorCurve = cur_.colorCurve;
    c.color24bit = cur_.want24bit && opts_.firmware >= 5;
    c.advanced = opts_.firmware >= 5;
    return c;
}

// Should the configuration be resent?
// At most every 2 s, then every 60 s if the controller does not adopt it.
bool MagicLink::configDue(int64_t now)
{
    const unsigned total = std::min(cur_.layout.total(), ml::MAX_LEDS);
    if (total == 0) return false; // layout still unknown: do not announce 0 LEDs
    // The controller announces the FULL LED count, even in "half" mode (see ml::configAdopted)
    if (ml::configAdopted(status_, opts_.firmware, desiredConfig().byte(), total)) {
        configTries_ = 0;
        return false;
    }
    return now - lastConfigMs_ >= (configTries_ < 5 ? 2000 : 60000);
}

void MagicLink::sendConfig(int64_t now)
{
    lastConfigMs_ = now;
    const unsigned total = std::min(cur_.layout.total(), ml::MAX_LEDS);
    const uint8_t want = desiredConfig().byte();
    const unsigned known = ml::hwLedCount(status_.ledCount, opts_.firmware, total);
    // Same length as an LED frame (the controller expects every request to have that length)
    const size_t len = size_t(ml::payloadLeds(status_, opts_.firmware, total)) * (status_.color24bit ? 3 : 2);
    if (++configTries_ <= 5 || configTries_ % 10 == 0) {
        logi("MagicLink: configuration %02x -> %02x, LEDs %u -> %u%s", status_.config, want, known, total,
             configTries_ == 5 ? " (not adopted: new attempt every minute)" : "");
        if (cur_.layout.total() > ml::MAX_LEDS)
            logw("MagicLink: %u LEDs, the controller handles at most %u", cur_.layout.total(), ml::MAX_LEDS);
    }
    // Configuration postponed (output queue full): configDue will request it again at the next attempt
    transmit(ml::configFrame(opts_, uint16_t(total), want, len), total);
    lastFrame_.clear();
}

// Colour tables: rebuilt when the settings, the 16/24-bit mode or the controller version change (the
// version changes buildLuts: white balance for fw < 4, 8 bits only for fw >= 5).
void MagicLink::prepareLuts()
{
    LutKey k;
    k.gen = setupGen_;
    k.use24 = status_.color24bit;
    k.fw = opts_.firmware;
    if (!(k != lutKey_)) return;
    lutKey_ = k;
    ml::buildLuts(luts_, cur_.luts, k.use24, k.fw, cur_.layout.rgbw);
    ml::applyZoneGains(luts_, cur_.zoneGain, k.use24 && k.fw >= 5 ? 255 : 31);
    lastFrame_.clear();
}

// Active wait of the thread (controller statuses processed), immune to wake-ups.
void MagicLink::sleepIo(int ms)
{
    const int64_t end = monoMs() + ms;
    for (int64_t now = monoMs(); now < end && !quit_ && fd_ >= 0; now = monoMs())
        pollIo(int(std::min<int64_t>(end - now, 50)));
}

// Complete write of a packet. Buffer full (EAGAIN): wait for POLLOUT, at most 1 s.
bool MagicLink::writeAll(const uint8_t *p, size_t n)
{
    const int64_t deadline = monoMs() + 1000;
    size_t off = 0;
    while (off < n) {
        const ssize_t w = ::write(fd_, p + off, n - off);
        if (w > 0) {
            off += size_t(w);
            continue;
        }
        if (w < 0 && errno == EINTR) continue;
        if (w < 0 && errno != EAGAIN && errno != EWOULDBLOCK) {
            logw("MagicLink: write failed (%s)", strerror(errno));
            closePort(2000);
            return false;
        }
        const int64_t left = deadline - monoMs();
        if (left <= 0 || quit_) {
            stalled_ = true;
            return false;
        }
        pollfd q{fd_, POLLOUT, 0};
        if (::poll(&q, 1, int(std::min<int64_t>(left, 50))) > 0 && (q.revents & (POLLERR | POLLHUP | POLLNVAL))) {
            logw("MagicLink: link lost during the write");
            closePort(2000);
            return false;
        }
    }
    return true;
}

// tty output queue not empty? On RFCOMM, TIOCOUTQ may return the whole MTU as soon as a single byte
// waits: only the empty / not empty distinction is reliable. ioctl error: "empty".
bool MagicLink::outQueued() const
{
    int q = 0;
    return ::ioctl(fd_, TIOCOUTQ, &q) == 0 && q > 0;
}

// Waits until the kernel has transmitted what was written (RFCOMM queue empty), at most `maxMs`, while
// processing status frames. Replaces tcdrain(), which on RFCOMM waits forever if the remote module stops
// granting credits. Returns false if the queue is still not empty.
bool MagicLink::drainOut(int maxMs)
{
    const int64_t end = monoMs() + maxMs;
    while (outQueued()) {
        const int64_t left = end - monoMs();
        if (left <= 0 || quit_ || fd_ < 0) return false;
        usleep(unsigned(std::min<int64_t>(left, 1)) * 1000);
    }
    return true;
}

// Sends a frame according to the chosen pacing and sets the opening of the next slot:
// end of write + pause of the last packet + silence before the frame.
//
// Slow link (RFCOMM credits exhausted): a frame started then abandoned midway is lost anyway (the
// controller drops the truncated frame and resyncs on the next AB CD header) and occupied the link for
// nothing. A frame is therefore only STARTED if the tty output queue is empty (wait bounded to 100 ms);
// otherwise it is postponed without writing a byte (Result::Deferred). Once started, it is written to the
// end: the drain wait after each packet (pacing) no longer interrupts it, only a kernel buffer full for 1 s
// (writeAll, link almost dead) still abandons it.
MagicLink::Result MagicLink::transmit(const ml::Bytes &f, unsigned leds)
{
    const int pacing = effectivePacing();
    ml::plan(plan_, pacing, auto_.level, f.size(), leds, delay_.pause, udp_);
    const ml::PacingPlan &plan = plan_;
    if (udp_) {
        // Wi-Fi: one frame = one datagram, after (pause + 15) ms
        if (havePeer_) ::sendto(fd_, f.data(), f.size(), 0, reinterpret_cast<const sockaddr *>(&peer_), sizeof peer_);
        slotAtMs_ = monoMs() + plan.preGapMs;
        return Result::Sent;
    }
    // Rest of the previous frame still in the queue: do not start this one
    if (!drainOut(100)) {
        if (fd_ < 0 || quit_) return Result::Failed;
        ++stStalls_;
        if (!stWarned_) logw("MagicLink: output queue still full, frame postponed (slow link)");
        stWarned_ = true;
        if (pacing == ml::PACING_AUTO) auto_.trouble(monoMs(), status_.delay);
        slotAtMs_ = monoMs() + 20;
        return Result::Deferred;
    }
    stalled_ = false;
    bool slow = false;
    int tail = 0;
    size_t off = 0, i = 0;
    while (off < f.size()) {
        const size_t n = std::min(ml::PACKET, f.size() - off);
        if (!writeAll(f.data() + off, n)) break;
        // Pacing: the pause counts from the actual departure of the packet. Drain too slow: noted, but
        // the frame continues (abandoning it would lose it anyway).
        if (!drainOut(100)) slow = true;
        if (fd_ < 0 || quit_) return Result::Failed;
        off += n;
        tail = i < plan.pauses.size() ? plan.pauses[i] : 15;
        ++i;
        if (off < f.size()) sleepIo(tail);
        if (fd_ < 0 || quit_) return Result::Failed;
    }
    if (fd_ < 0) return Result::Failed;
    if (stalled_) {
        // Kernel buffer full for 1 s: frame abandoned (the controller resyncs on the next AB CD
        // header)
        ++stStalls_;
        logw("MagicLink: write blocked, frame abandoned");
        if (pacing == ml::PACING_AUTO) auto_.trouble(monoMs(), status_.delay);
        slotAtMs_ = monoMs() + 200;
        lastFrame_.clear();
        return Result::Failed;
    }
    if (slow) {
        ++stStalls_;
        if (!stWarned_) logw("MagicLink: slow output queue drain (> 100 ms per packet)");
        stWarned_ = true;
        if (pacing == ml::PACING_AUTO) auto_.trouble(monoMs(), status_.delay);
    }
    slotAtMs_ = monoMs() + tail + plan.preGapMs;
    return Result::Sent;
}

// Takes the most recent picture when the slot opens, encodes and sends it.
void MagicLink::sendLatest(int64_t now)
{
    std::vector<uint8_t> &rgb = sending_;
    int64_t at;
    {
        std::lock_guard<std::mutex> l(mutex_);
        rgb.swap(pending_); // buffer swap: no copy or allocation
        at = pendingAtMs_;
        hasPending_ = false;
    }
    if (rgb.empty()) return;
    (void)now;
    ml::StripLayout layout = cur_.layout;
    const bool use24 = status_.color24bit;
    // "Half" mode: encoding on (n+1)/2 LEDs and length halved (ml::payloadLeds)
    const bool halve = ml::halvingActive(status_, opts_.firmware);
    layout.halving = halve ? status_.halving : 1;
    ml::encodeLeds(layout, luts_, rgb.data(), rgb.size(), use24, cur_.colorCurve, encoded_);
    // Picture of another size (layout being changed): nothing rather than a black frame
    if (encoded_.empty()) return;
    const size_t len = size_t(ml::payloadLeds(status_, opts_.firmware, layout.total())) * (use24 ? 3 : 2);
    if (len == 0) return;
    ml::ledFrame(opts_, encoded_, len, cur_.smoothing, frame_);
    const ml::Bytes &f = frame_;
    // Frame identical to the last one SENT: no need to resend it, except for the keep-alive. The delay is
    // measured between the SUBMISSION times of the two pictures (not from the end of the write): Engine
    // emits its keep-alive (black) once per second according to its own emission times, and waiting for
    // the slot or writing must not drop one keep-alive out of two (black reaffirmed only every ~2 s).
    // 900 ms leave 100 ms of jitter to Engine.
    if (f == lastFrame_ && at - lastSentAtMs_ < HOLD_MS) {
        ++stUnchanged_;
        return;
    }
    const int64_t t0 = monoMs();
    const Result r = transmit(f, layout.total());
    if (r == Result::Deferred) {
        // Nothing was sent: the picture remains to be sent, unless a more recent one arrived
        std::lock_guard<std::mutex> l(mutex_);
        if (!hasPending_) {
            pending_.swap(rgb);
            pendingAtMs_ = at;
            hasPending_ = true;
        }
        return;
    }
    // Failure (write abandoned, link lost): the frame is NOT considered sent (lastFrame_ cleared by
    // transmit/closePort): the next identical picture, e.g. Engine's black keep-alive, goes out again
    // instead of being dropped as "already sent".
    if (r != Result::Sent) return;
    const int64_t t1 = monoMs();
    lastFrame_.swap(frame_); // both buffers keep their capacity
    lastSentAtMs_ = at;
    ++stFrames_;
    stFrameMs_ += t1 - t0;
    stAgeMs_ += t1 - at;
    auto_.frameSent();
}

void MagicLink::maybeLogStats(int64_t now)
{
    if (now - statsStartMs_ < 30000) return;
    const double dt = double(now - statsStartMs_) / 1000.0;
    Stats s;
    s.fps = stFrames_ / dt;
    s.frameMs = stFrames_ ? int(stFrameMs_ / stFrames_) : 0;
    s.ageMs = stFrames_ ? int(stAgeMs_ / stFrames_) : 0;
    s.unchanged = stUnchanged_;
    s.stalls = stStalls_;
    s.pacing = effectivePacing();
    s.level = auto_.level;
    s.packetPause = delay_.pause;
    {
        std::lock_guard<std::mutex> l(mutex_);
        s.replaced = replaced_;
        replaced_ = 0;
        lastStats_ = s;
        lastStatsAtMs_ = now;
    }
    stWarned_ = false;
    if ((stFrames_ || stUnchanged_ || s.replaced) && ambilog::enabled(ambilog::Info)) {
        char lvl[24] = "";
        if (s.pacing == ml::PACING_AUTO) snprintf(lvl, sizeof lvl, " level %d", s.level);
        logi("MagicLink: %.1f frames/s (pacing %s%s, pause %d), write %d ms, age %d ms, "
             "%d pictures replaced, %d identical not resent, %d stalls",
             s.fps, ml::pacingName(s.pacing), lvl, s.packetPause, s.frameMs, s.ageMs, s.replaced, s.unchanged, s.stalls);
    }
    statsStartMs_ = now;
    stFrames_ = stUnchanged_ = stStalls_ = 0;
    stFrameMs_ = stAgeMs_ = 0;
}

void MagicLink::run()
{
    const char *fast = std::getenv("AMBI_ML_FAST");
    const char *pac = std::getenv("AMBI_ML_PACING");
    if (fast && std::strcmp(fast, "1") == 0) {
        envPacing_ = ml::PACING_FIXED2;
    } else if (pac && *pac) {
        char *end = nullptr;
        const long p = std::strtol(pac, &end, 10);
        if (end && *end == '\0' && p >= 0 && p <= ml::PACING_AUTO) envPacing_ = int(p);
    }
    while (!quit_) {
        int64_t now = monoMs();
        // Reopen decided here, under the lock, according to the link ACTUALLY open: the order of the
        // reconnect() / configure() calls on the App side does not matter (a reconnect() right before a
        // configure() that changes the link does not reopen the old one without coming back to the new
        // one: both requests are consumed together, with the most recent configuration, and an open link
        // that no longer matches setup_ is always closed).
        bool reopen, linkChanged;
        {
            std::lock_guard<std::mutex> l(mutex_);
            if (setupChanged_) {
                const unsigned oldTotal = cur_.layout.total();
                cur_ = setup_;
                setupChanged_ = false;
                ++setupGen_;
                // LED count changed (e.g. recalibration by the strip): announce the configuration again
                // without waiting for the one-minute cycle, so that the controller adopts the right total fast
                if (connected_ && cur_.layout.total() != oldTotal) {
                    configTries_ = 0;
                    lastConfigMs_ = monoMs() - 600000;
                }
            }
            linkChanged = fd_ >= 0 && !(LinkKey(cur_) == openLink_);
            reopen = reopen_ || linkChanged;
            reopen_ = false;
        }
        if (reopen && fd_ >= 0) {
            logi("MagicLink: %s", linkChanged ? "link change" : "reconnection requested");
            closePort(0);
        }
        if (fd_ < 0) {
            if (now >= nextOpenMs_ && !openPort()) nextOpenMs_ = now + 5000;
            if (fd_ < 0) {
                {
                    std::lock_guard<std::mutex> l(mutex_);
                    hasPending_ = false;
                }
                pollIo(int(std::min<int64_t>(200, std::max<int64_t>(1, nextOpenMs_ - monoMs()))));
                continue;
            }
            now = monoMs();
        }
        if (udp_ && !havePeer_ && now - lastSearchMs_ > 3000) {
            lastSearchMs_ = now;
            searchUdp();
        }
        // No status frame for 10 s: the controller is considered lost and the link reopened
        if (connected_ && now - lastStatusMs_ > 10000) {
            logw("MagicLink: no news from the controller");
            closePort(2000);
            continue;
        }
        if (!connected_) {
            // Nothing is sent before the first status frame; pictures are forgotten
            {
                std::lock_guard<std::mutex> l(mutex_);
                hasPending_ = false;
            }
            pollIo(50);
            continue;
        }
        prepareLuts();
        maybeLogStats(now);
        if (now < slotAtMs_) {
            pollIo(int(slotAtMs_ - now));
            continue;
        }
        if (configDue(now)) {
            sendConfig(now);
            continue;
        }
        bool pending;
        {
            std::lock_guard<std::mutex> l(mutex_);
            pending = hasPending_;
        }
        if (!pending) {
            pollIo(100);
            continue;
        }
        sendLatest(now);
    }
    closePort(0);
}
