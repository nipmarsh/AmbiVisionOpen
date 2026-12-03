// Linux-specific core tests (epoll...): loop, timers, cross-thread calls, signals, UDP, TCP, HTTP against
// a small local server, processes, audio (missing device handled).
// Run: armhf containers (Debian), see tools/test-firmware.sh.
#include "../../src/core/audio.h"
#include "../../src/core/http.h"
#include "../../src/core/loop.h"
#include "../../src/core/net.h"
#include "../../src/core/process.h"
#include "../../src/core/thread.h"
#include "../../src/kabi.h"
#include "../check.h"
#include <atomic>
#include <csignal>
#include <cstring>
#include <fcntl.h>
#include <linux/input.h>
#include <linux/videodev2.h>
#include <memory>
#include <netinet/in.h>
#include <sys/resource.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>

using namespace core;

static constexpr uint32_t LOCALHOST = 0x7F000001;

// Runs the loop until cond() or timeout
template <class F> static bool spin(Loop &l, F cond, int ms = 3000)
{
    const int64_t end = nowMs() + ms;
    while (!cond() && nowMs() < end) l.processOnce(20);
    return cond();
}

static void testTimers()
{
    Loop l;
    std::vector<int> order;
    const int64_t t0 = nowMs();
    l.after(60, [&]() { order.push_back(60); });
    l.after(20, [&]() { order.push_back(20); });
    const auto c = l.after(40, [&]() { order.push_back(40); });
    l.cancel(c);
    int ticks = 0;
    Loop::TimerId per = 0;
    per = l.every(15, [&]() { if (++ticks == 4) l.cancel(per); });
    CHECK(spin(l, [&]() { return order.size() == 2 && ticks == 4; }));
    CHECK((order == std::vector<int>{20, 60}));
    const int64_t dt = nowMs() - t0;
    CHECK(dt >= 60 && dt < 400);
    // RAII timer: stop, restart, single shot
    Timer t(&l);
    int n = 0;
    t.setSingleShot(true);
    t.setCallback([&]() { ++n; });
    t.start(10);
    t.start(30); // restart: a single trigger
    CHECK(t.isActive());
    spin(l, [&]() { return false; }, 80);
    CHECK_EQ(n, 1);
    CHECK(!t.isActive());
    {
        Timer t2(&l);
        t2.setCallback([&]() { n += 100; });
        t2.start(5);
    } // destroyed: must never trigger
    spin(l, [&]() { return false; }, 30);
    CHECK_EQ(n, 1);
}

static void testPostAndQuit()
{
    Loop l;
    std::atomic<int> sum{0};
    std::vector<std::thread> ts;
    for (int i = 0; i < 4; ++i)
        ts.emplace_back([&l, &sum]() {
            for (int k = 0; k < 250; ++k) l.post([&sum]() { sum += 1; });
        });
    for (auto &t : ts) t.join();
    std::thread q([&l]() {
        usleep(50000);
        l.quit(7);
    });
    const int code = l.run();
    q.join();
    CHECK_EQ(code, 7);
    CHECK_EQ(sum.load(), 1000);
    CHECK(Loop::current() == &l || Loop::current() != nullptr);
}

static void testSignal()
{
    Loop l;
    bool got = false;
    CHECK(l.onSignal(SIGUSR1, [&]() { got = true; }));
    kill(getpid(), SIGUSR1);
    CHECK(spin(l, [&]() { return got; }));
}

static void testUdp()
{
    Loop l;
    UdpSocket srv(&l), cli(&l);
    CHECK(srv.bind(0));
    const uint16_t port = srv.localPort();
    CHECK(port != 0);
    std::string got;
    Addr from;
    srv.onRead([&](const char *d, size_t n, const Addr &a) {
        got.assign(d, n);
        from = a;
        srv.sendTo(std::string("Ok:") + got, a);
    });
    std::string back;
    cli.onRead([&](const char *d, size_t n, const Addr &) { back.assign(d, n); });
    Addr to;
    to.ip = LOCALHOST;
    to.port = port;
    CHECK(cli.sendTo("AmbiVisionPing", to));
    CHECK(spin(l, [&]() { return !back.empty(); }));
    CHECK(got == "AmbiVisionPing");
    CHECK(back == "Ok:AmbiVisionPing");
    CHECK(from.ip == LOCALHOST && from.port == cli.localPort());
    CHECK((Addr{0x0A2A0001, 0}.str() == "10.42.0.1"));
    uint32_t ip = 0;
    CHECK(Addr::parse("192.168.1.20", ip) && ip == 0xC0A80114);
    CHECK(!Addr::parse("192.168.1", ip));
}

static void testTcp()
{
    Loop l;
    TcpServer srv(&l);
    CHECK(srv.listen(0, LOCALHOST));
    std::vector<TcpConn::Ptr> conns;
    std::string serverGot;
    bool serverSawClose = false;
    srv.onAccept([&](TcpConn::Ptr c) {
        conns.push_back(c);
        c->onData([&, c](const char *d, size_t n) {
            serverGot.append(d, n);
            if (serverGot.find('\n') != std::string::npos) c->write(std::string(200000, 'x')); // large send: EPOLLOUT
        });
        c->onClosed([&](const std::string &) { serverSawClose = true; });
    });
    Addr a;
    a.ip = LOCALHOST;
    a.port = srv.localPort();
    auto cli = TcpConn::connectTo(&l, a);
    bool connected = false;
    size_t received = 0;
    cli->onConnected([&]() { connected = true; });
    cli->onData([&](const char *, size_t n) {
        received += n;
        if (received == 200000) cli->close();
    });
    cli->write("Ambi"); // before the connection: queued
    cli->write("Vision5\n");
    CHECK(spin(l, [&]() { return received == 200000 && serverSawClose; }));
    CHECK(connected);
    CHECK(serverGot == "AmbiVision5\n");
    // Connection refused: onClosed with an error
    TcpServer tmp(&l);
    tmp.listen(0, LOCALHOST);
    a.port = tmp.localPort();
    tmp.close();
    auto bad = TcpConn::connectTo(&l, a);
    std::string err = "-";
    bad->onClosed([&](const std::string &e) { err = e; });
    CHECK(spin(l, [&]() { return err != "-"; }));
    CHECK(!err.empty());
}

// Small test HTTP server: answers depending on the path
static void httpServer(TcpServer &srv, std::vector<TcpConn::Ptr> &keep, std::string &lastRequest)
{
    srv.onAccept([&](TcpConn::Ptr c) {
        keep.push_back(c);
        auto buf = std::make_shared<std::string>();
        c->onData([&, c, buf](const char *d, size_t n) {
            buf->append(d, n);
            const size_t he = buf->find("\r\n\r\n");
            if (he == std::string::npos) return;
            const size_t cl = buf->find("Content-Length: ");
            const size_t blen = cl == std::string::npos ? 0 : size_t(std::atoi(buf->c_str() + cl + 16));
            if (buf->size() < he + 4 + blen) return;
            lastRequest = *buf;
            const std::string path = buf->substr(buf->find(' ') + 1, buf->find(' ', buf->find(' ') + 1) - buf->find(' ') - 1);
            if (path == "/api/config") {
                c->write("HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: 15\r\n\r\n{\"name\":\"Hue\"}\n");
            } else if (path == "/chunked") {
                c->write("HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n5\r\nhello\r\n");
                c->write("6\r\n world\r\n0\r\n\r\n");
            } else if (path == "/chunked-many") {
                // 300 chunks sent separately (incremental decoding), with an extension
                c->write("HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n");
                for (int i = 0; i < 300; ++i) c->write("a;x=y\r\n0123456789\r\n");
                c->write("0\r\nX-Fin: 1\r\n\r\n");
            } else if (path == "/chunked-bad") {
                c->write("HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\nzz\r\nhello\r\n0\r\n\r\n");
            } else if (path == "/close") {
                c->write("HTTP/1.0 200 OK\r\n\r\nuntil the close");
                c->closeAfterWrite();
                return;
            } else if (path == "/big") {
                c->write("HTTP/1.1 200 OK\r\nContent-Length: 5000000\r\n\r\n");
            } else if (path == "/slow") {
                return; // never answers
            } else if (path == "/echo") {
                c->write("HTTP/1.1 201 Created\r\nContent-Length: " + std::to_string(blen) + "\r\n\r\n" + buf->substr(he + 4));
            } else {
                c->write("HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\n\r\n");
            }
            buf->clear();
        });
    });
}

static void testHttp()
{
    std::string h, p;
    uint16_t port = 0;
    CHECK(http::parseUrl("http://192.168.1.2/api/x?y=1", h, port, p) && h == "192.168.1.2" && port == 80 && p == "/api/x?y=1");
    CHECK(http::parseUrl("http://maj.example:8080", h, port, p) && h == "maj.example" && port == 8080 && p == "/");
    CHECK(!http::parseUrl("https://x/", h, port, p));
    CHECK(!http::parseUrl("http://u:p@x/", h, port, p));
    CHECK(!http::parseUrl("http://x:99999/", h, port, p));

    Loop l;
    TcpServer srv(&l);
    CHECK(srv.listen(0, LOCALHOST));
    std::vector<TcpConn::Ptr> keep;
    std::string lastReq;
    httpServer(srv, keep, lastReq);
    const std::string base = "http://127.0.0.1:" + std::to_string(srv.localPort());

    auto get = [&](http::Request rq) {
        http::Response out;
        bool done = false;
        http::send(&l, rq, [&](const http::Response &r) { out = r; done = true; });
        CHECK(!done); // never during the call
        spin(l, [&]() { return done; }, 5000);
        CHECK(done);
        return out;
    };
    http::Request rq;
    rq.url = base + "/api/config";
    auto r = get(rq);
    CHECK(r.ok() && r.status == 200 && r.body == "{\"name\":\"Hue\"}\n" && r.headers["content-type"] == "application/json");
    CHECK(lastReq.find("GET /api/config HTTP/1.1\r\nHost: 127.0.0.1:") == 0);
    rq.url = base + "/chunked";
    r = get(rq);
    CHECK(r.ok() && r.body == "hello world");
    rq.url = base + "/chunked-many";
    r = get(rq);
    CHECK(r.ok() && r.body.size() == 3000 && r.body.compare(0, 20, "01234567890123456789") == 0);
    rq.url = base + "/chunked-bad";
    r = get(rq);
    CHECK(r.error == "invalid chunked response");
    rq.url = base + "/chunked-many";
    rq.maxBytes = 1000;
    r = get(rq);
    CHECK(r.error == "response too large");
    rq.maxBytes = 1 << 20;
    rq.url = base + "/close";
    r = get(rq);
    CHECK(r.ok() && r.body == "until the close");
    rq.url = base + "/nope";
    r = get(rq);
    CHECK(r.error.empty() && r.status == 404 && !r.ok());
    rq.method = "PUT";
    rq.url = base + "/echo";
    rq.contentType = "application/json";
    rq.body = "{\"on\":true}";
    r = get(rq);
    CHECK(r.status == 201 && r.body == rq.body);
    CHECK(lastReq.find("Content-Type: application/json\r\n") != std::string::npos);
    rq = http::Request();
    rq.url = base + "/big";
    rq.maxBytes = 64 * 1024;
    r = get(rq);
    CHECK(r.error == "response too large");
    rq.url = base + "/slow";
    rq.timeoutMs = 300;
    const int64_t t0 = nowMs();
    r = get(rq);
    CHECK(r.error == "timeout" && nowMs() - t0 < 1500);
    // Closed port
    TcpServer tmp(&l);
    tmp.listen(0, LOCALHOST);
    rq.url = "http://127.0.0.1:" + std::to_string(tmp.localPort()) + "/";
    tmp.close();
    rq.timeoutMs = 2000;
    r = get(rq);
    CHECK(!r.error.empty() && r.status == 0);
    // Abandon
    rq.url = base + "/slow";
    rq.timeoutMs = 5000;
    std::string aerr;
    auto hdl = http::send(&l, rq, [&](const http::Response &x) { aerr = x.error; });
    spin(l, [&]() { return false; }, 50);
    http::abort(hdl);
    CHECK(aerr == "aborted");
    // Abort whose callback drops the last reference (case of ~Updater: req_.reset() in the callback) then
    // still reads the response: the Call must survive until the end of the callback
    {
        http::Handle only;
        std::string seen;
        only = http::send(&l, rq, [&](const http::Response &x) {
            only.reset();
            seen = x.error; // read AFTER the last Handle was released
        });
        spin(l, [&]() { return false; }, 30);
        http::abort(only);
        CHECK(seen == "aborted" && !only);
    }
    // Host name resolved in a thread (localhost: /etc/hosts)
    rq.url = "http://localhost:" + std::to_string(srv.localPort()) + "/api/config";
    r = get(rq);
    CHECK(r.ok());
    // Loop destroyed during the resolution: the DNS thread must not post to it
    for (int i = 0; i < 5; ++i) {
        auto l2 = std::make_unique<Loop>();
        http::Request rq2;
        rq2.url = "http://localhost:" + std::to_string(srv.localPort()) + "/api/config";
        bool called = false;
        http::send(l2.get(), rq2, [&](const http::Response &) { called = true; });
        l2.reset();
        CHECK(!called);
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(300)); // the DNS threads end here
}

// No descriptor left (EMFILE): connectTo reports the close; accepting does not spin at 100 % CPU and
// resumes when descriptors are freed
static void testFdExhaustion()
{
    Loop l;
    TcpServer srv(&l);
    CHECK(srv.listen(0, LOCALHOST));
    int accepted = 0;
    std::vector<TcpConn::Ptr> keep;
    srv.onAccept([&](TcpConn::Ptr c) { ++accepted; keep.push_back(c); });
    const int cli = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    CHECK(cli >= 0);
    rlimit old{};
    getrlimit(RLIMIT_NOFILE, &old);
    rlimit low = old;
    low.rlim_cur = 64;
    CHECK(setrlimit(RLIMIT_NOFILE, &low) == 0);
    std::vector<int> fill;
    for (int d; (d = dup(cli)) >= 0;) fill.push_back(d);
    CHECK(errno == EMFILE && !fill.empty());

    // connectTo without a possible socket: onClosed called (never during the call)
    Addr a;
    a.ip = LOCALHOST;
    a.port = srv.localPort();
    auto c = TcpConn::connectTo(&l, a);
    std::string err = "-";
    c->onClosed([&](const std::string &e) { err = e; });
    CHECK(err == "-");
    CHECK(spin(l, [&]() { return err != "-"; }, 1000));
    CHECK(err.find("socket failed") == 0);

    // Connection waiting to be accepted, no free descriptor
    sockaddr_in sa{};
    sa.sin_family = AF_INET;
    sa.sin_port = htons(srv.localPort());
    sa.sin_addr.s_addr = htonl(LOCALHOST);
    CHECK(::connect(cli, reinterpret_cast<sockaddr *>(&sa), sizeof sa) == 0);
    int turns = 0;
    const int64_t end = nowMs() + 400;
    while (nowMs() < end) {
        l.processOnce(20);
        ++turns;
    }
    std::printf("EMFILE: %d loop turns in 400 ms\n", turns);
    CHECK(turns < 100); // without pause: tens of thousands
    CHECK(accepted == 0);
    for (int d : fill) ::close(d);
    setrlimit(RLIMIT_NOFILE, &old);
    CHECK(spin(l, [&]() { return accepted == 1; }, TcpServer::PAUSE_MS + 1500));
    ::close(cli);
}

// Thread that does not stop: stopWait ends the process (never a destruction under the thread)
struct Sleeper : core::Thread {
    int ms;
    explicit Sleeper(int m) : ms(m) {}
    ~Sleeper() override { stopWait(3000, "sleeper"); }
    void run() override { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }
};

static void stuckExit42(const char *) { ::_exit(42); }

static int forkStatus(void (*body)())
{
    const pid_t pid = fork();
    if (pid == 0) {
        body();
        ::_exit(0);
    }
    int st = 0;
    waitpid(pid, &st, 0);
    return WIFEXITED(st) ? WEXITSTATUS(st) : -1;
}

static void testThread()
{
    {
        Sleeper s(50);
        s.start();
    } // ~Sleeper: normal end within the delay
    const int64_t t0 = nowMs();
    CHECK(forkStatus([]() {
              Sleeper *s = new Sleeper(5000);
              s->start();
              s->stopWait(100, "test"); // default handler: _exit(1)
          }) == 1);
    CHECK(forkStatus([]() {
              core::Thread::setStuckHandler(stuckExit42);
              Sleeper *s = new Sleeper(5000);
              s->start();
              s->stopWait(100, "test");
          }) == 42);
    CHECK(nowMs() - t0 < 2000);
}

// 32-bit kernel layout (V4L2 camera, IR input): see src/kabi.h
static void testKabi()
{
    CHECK(sizeof(kabi::V4l2Buffer32) == 68 && sizeof(kabi::InputEvent32) == 16);
    CHECK(kabi::VIDIOC_QUERYBUF_32 == 0xC0445609u && kabi::VIDIOC_QBUF_32 == 0xC044560Fu && kabi::VIDIOC_DQBUF_32 == 0xC0445611u);
    CHECK(_IOC_NR(kabi::VIDIOC_QUERYBUF_32) == _IOC_NR(VIDIOC_QUERYBUF) && _IOC_NR(kabi::VIDIOC_QBUF_32) == _IOC_NR(VIDIOC_QBUF) &&
          _IOC_NR(kabi::VIDIOC_DQBUF_32) == _IOC_NR(VIDIOC_DQBUF));
    std::printf("kabi: header v4l2_buffer %zu bytes (VIDIOC_QBUF 0x%08lx), 32-bit kernel 68 (0x%08lx); "
                "header input_event %zu bytes, 32-bit kernel 16\n",
                sizeof(v4l2_buffer), (unsigned long)VIDIOC_QBUF, kabi::VIDIOC_QBUF_32, sizeof(input_event));
#if defined(__arm__)
    // musl (64-bit time_t): the header numbers are NOT the 32-bit kernel ones — reason for kabi.h
    CHECK(sizeof(v4l2_buffer) == 80 && (unsigned long)VIDIOC_QBUF != kabi::VIDIOC_QBUF_32);
    CHECK(sizeof(input_event) == sizeof(kabi::InputEvent32)); // 4.19 headers + musl __USE_TIME_BITS64
#endif
    // 32-bit number on a descriptor that is not V4L2: refused (ENOTTY), structure intact
    int p[2];
    CHECK(pipe2(p, O_CLOEXEC) == 0);
    kabi::V4l2Buffer32 b;
    memset(&b, 0x5A, sizeof b);
    errno = 0;
    CHECK(ioctl(p[0], kabi::VIDIOC_QBUF_32, &b) == -1 && errno == ENOTTY);
    CHECK(b.index == 0x5A5A5A5Au && b.reserved == 0x5A5A5A5Au);
    ::close(p[0]);
    ::close(p[1]);
}

static void testProcess()
{
    Loop l;
    proc::Result res;
    bool done = false;
    proc::Options o;
    proc::run(&l, {"sh", "-c", "echo hello; echo error >&2; exit 3"}, o, [&](const proc::Result &r) { res = r; done = true; });
    CHECK(spin(l, [&]() { return done; }));
    CHECK(res.started && res.code == 3 && res.out == "hello\n");
    // Standard input (secret never as an argument)
    done = false;
    o.input = "ligne1\nsecret\n";
    proc::run(&l, {"cat"}, o, [&](const proc::Result &r) { res = r; done = true; });
    CHECK(spin(l, [&]() { return done; }));
    CHECK(res.code == 0 && res.out == "ligne1\nsecret\n");
    // Timeout: forced stop
    done = false;
    o = proc::Options();
    o.timeoutMs = 200;
    const int64_t t0 = nowMs();
    proc::run(&l, {"sleep", "5"}, o, [&](const proc::Result &r) { res = r; done = true; });
    CHECK(spin(l, [&]() { return done; }));
    CHECK(res.timedOut && res.code == -1 && nowMs() - t0 < 1500);
    // Programme absent
    done = false;
    proc::run(&l, {"/nonexistent/prog"}, proc::Options(), [&](const proc::Result &r) { res = r; done = true; });
    CHECK(spin(l, [&]() { return done; }));
    CHECK(!res.started && res.code == -1);
    // Child that closes its output but keeps running for a while
    done = false;
    proc::run(&l, {"sh", "-c", "exec >&-; sleep 0.2; exit 4"}, proc::Options(), [&](const proc::Result &r) { res = r; done = true; });
    CHECK(spin(l, [&]() { return done; }));
    CHECK(res.code == 4);
    // stderr merged; blocking version
    o = proc::Options();
    o.mergeStderr = true;
    auto s = proc::runSync({"sh", "-c", "echo a; echo b >&2"}, o);
    CHECK(s.code == 0 && s.out == "a\nb\n");
    o.timeoutMs = 200;
    s = proc::runSync({"sleep", "3"}, o);
    CHECK(s.timedOut && s.code == -1);
    // Signals blocked for the loop (signalfd): the child must receive them normally
    Loop::blockSignals({SIGTERM});
    o = proc::Options();
    o.timeoutMs = 3000;
    s = proc::runSync({"sh", "-c", "kill -TERM $$; sleep 1; exit 0"}, o);
    CHECK(s.code == -1 && !s.timedOut); // killed by SIGTERM
}

static void testAudio()
{
    // No sound card in the container: clean failure; the ALSA "null" device (if the system
    // configuration is present) allows checking opening and reading.
    Loop l;
    AudioCapture a(&l);
    size_t frames = 0;
    const bool ok = a.start(22050, 1, [&](const int16_t *, size_t n) { frames += n; }, "hw:9,9");
    CHECK(!ok && !a.lastError().empty());
    if (a.start(22050, 1, [&](const int16_t *, size_t n) { frames += n; }, "null")) {
        std::printf("audio: \"null\" open, %u Hz, %u channel(s)\n", a.rate(), a.channels());
        spin(l, [&]() { return frames > 0; }, 500);
        a.stop();
    } else {
        std::printf("audio: \"null\" unavailable here (%s)\n", a.lastError().c_str());
    }
}

int main()
{
    signal(SIGPIPE, SIG_IGN);
    testThread(); // first: fork() before the threads of the other tests are created
    testKabi();
    testTimers();
    testPostAndQuit();
    testSignal();
    testUdp();
    testTcp();
    testHttp();
    testFdExhaustion();
    testProcess();
    testAudio();
    return report("core (Linux)");
}
