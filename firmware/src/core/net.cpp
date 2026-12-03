#include "net.h"
#include <arpa/inet.h>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/epoll.h>
#include <sys/socket.h>
#include <unistd.h>

namespace core {

static sockaddr_in toSa(uint32_t ip, uint16_t port)
{
    sockaddr_in sa{};
    sa.sin_family = AF_INET;
    sa.sin_port = htons(port);
    sa.sin_addr.s_addr = htonl(ip);
    return sa;
}

std::string Addr::str() const
{
    char b[16];
    std::snprintf(b, sizeof b, "%u.%u.%u.%u", ip >> 24, (ip >> 16) & 255, (ip >> 8) & 255, ip & 255);
    return b;
}

bool Addr::parse(const std::string &s, uint32_t &ip)
{
    in_addr a{};
    if (inet_pton(AF_INET, s.c_str(), &a) != 1) return false;
    ip = ntohl(a.s_addr);
    return true;
}

std::string resolveIPv4(const std::string &host)
{
    uint32_t ip;
    if (Addr::parse(host, ip)) return host;
    addrinfo hints{}, *res = nullptr;
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    if (getaddrinfo(host.c_str(), nullptr, &hints, &res) != 0 || !res) return {};
    char b[INET_ADDRSTRLEN] = {0};
    inet_ntop(AF_INET, &reinterpret_cast<sockaddr_in *>(res->ai_addr)->sin_addr, b, sizeof b);
    freeaddrinfo(res);
    return b;
}

// ---------- UDP ----------
UdpSocket::UdpSocket(Loop *loop) : loop_(loop ? loop : Loop::current()) {}
UdpSocket::~UdpSocket() { close(); }

bool UdpSocket::create()
{
    if (fd_ >= 0) return true;
    fd_ = socket(AF_INET, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (fd_ < 0) return false;
    loop_->watch(fd_, EPOLLIN, [this](uint32_t) { readAll(); });
    return true;
}

bool UdpSocket::open() { return create(); }

bool UdpSocket::bind(uint16_t port, bool reuse, uint32_t ip)
{
    close();
    if (!create()) return false;
    const int one = 1;
    if (reuse) setsockopt(fd_, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    const sockaddr_in sa = toSa(ip, port);
    if (::bind(fd_, reinterpret_cast<const sockaddr *>(&sa), sizeof sa) != 0) {
        close();
        return false;
    }
    return true;
}

void UdpSocket::setBroadcast(bool on)
{
    if (!create()) return;
    const int v = on;
    setsockopt(fd_, SOL_SOCKET, SO_BROADCAST, &v, sizeof v);
}

bool UdpSocket::joinMulticast(uint32_t group)
{
    if (!create()) return false;
    ip_mreq m{};
    m.imr_multiaddr.s_addr = htonl(group);
    m.imr_interface.s_addr = htonl(INADDR_ANY);
    return setsockopt(fd_, IPPROTO_IP, IP_ADD_MEMBERSHIP, &m, sizeof m) == 0;
}

bool UdpSocket::sendTo(const void *data, size_t len, const Addr &to)
{
    if (!create()) return false;
    const sockaddr_in sa = toSa(to.ip, to.port);
    return sendto(fd_, data, len, MSG_NOSIGNAL, reinterpret_cast<const sockaddr *>(&sa), sizeof sa) == ssize_t(len);
}

uint16_t UdpSocket::localPort() const
{
    sockaddr_in sa{};
    socklen_t l = sizeof sa;
    if (fd_ < 0 || getsockname(fd_, reinterpret_cast<sockaddr *>(&sa), &l) != 0) return 0;
    return ntohs(sa.sin_port);
}

void UdpSocket::readAll()
{
    if (buf_.size() != 65536) buf_.resize(65536); // reused buffer
    for (int i = 0; i < 64 && fd_ >= 0; ++i) {      // bound: lets the rest of the loop breathe
        sockaddr_in sa{};
        socklen_t l = sizeof sa;
        const ssize_t n = recvfrom(fd_, &buf_[0], buf_.size(), 0, reinterpret_cast<sockaddr *>(&sa), &l);
        if (n < 0) break;
        Addr from;
        from.ip = ntohl(sa.sin_addr.s_addr);
        from.port = ntohs(sa.sin_port);
        if (cb_) cb_(buf_.data(), size_t(n), from);
    }
}

void UdpSocket::close()
{
    if (fd_ < 0) return;
    loop_->unwatch(fd_);
    ::close(fd_);
    fd_ = -1;
}

// ---------- TCP ----------
TcpConn::TcpConn(Loop *loop, int fd, const Addr &peer, bool connecting)
    : loop_(loop ? loop : Loop::current()), fd_(fd), peer_(peer), connecting_(connecting)
{
}

TcpConn::~TcpConn()
{
    if (fd_ >= 0) {
        loop_->unwatch(fd_);
        ::close(fd_);
    }
}

TcpConn::Ptr TcpConn::adopt(Loop *loop, int fd, const Addr &peer)
{
    setNonBlocking(fd);
    const int one = 1;
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
    Ptr p(new TcpConn(loop, fd, peer, false));
    p->arm();
    return p;
}

TcpConn::Ptr TcpConn::connectTo(Loop *loop, const Addr &to)
{
    const int fd = socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    Ptr p(new TcpConn(loop, fd, to, true));
    if (fd < 0) {
        // onClosed called later (never during connectTo: the caller has not set its callbacks yet)
        const std::string e = std::string("socket failed: ") + std::strerror(errno);
        p->loop_->post([p, e]() { p->fail(e); });
        return p;
    }
    const sockaddr_in sa = toSa(to.ip, to.port);
    if (::connect(fd, reinterpret_cast<const sockaddr *>(&sa), sizeof sa) == 0) {
        p->connecting_ = false;
        p->loop_->post([p]() {
            if (p->connected_ && p->isOpen()) { const auto f = p->connected_; f(); }
        });
    } else if (errno != EINPROGRESS) {
        const std::string e = std::strerror(errno);
        p->loop_->post([p, e]() { p->fail(e); });
        return p;
    }
    p->arm();
    return p;
}

void TcpConn::arm()
{
    if (fd_ < 0) return;
    // Weak pointer: the loop does not extend the connection's lifetime
    std::weak_ptr<TcpConn> w = shared_from_this();
    uint32_t ev = EPOLLIN | EPOLLRDHUP;
    if (connecting_ || outSize_) ev |= EPOLLOUT;
    loop_->watch(fd_, ev, [w](uint32_t e) {
        if (Ptr p = w.lock()) p->event(e);
    });
}

void TcpConn::event(uint32_t ev)
{
    Ptr self = shared_from_this(); // callbacks may drop the last reference
    if (connecting_) {
        int err = 0;
        socklen_t l = sizeof err;
        getsockopt(fd_, SOL_SOCKET, SO_ERROR, &err, &l);
        if (err) return fail(std::strerror(err));
        if (!(ev & (EPOLLOUT | EPOLLERR | EPOLLHUP))) return;
        connecting_ = false;
        const int one = 1;
        setsockopt(fd_, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
        loop_->modify(fd_, EPOLLIN | EPOLLRDHUP | (outSize_ ? uint32_t(EPOLLOUT) : 0u));
        // Copy: the callback may replace or clear its own std::function (onConnected(nullptr))
        if (connected_) { const auto f = connected_; f(); }
        if (fd_ < 0) return;
    }
    if (ev & EPOLLOUT) flush();
    if (fd_ < 0) return;
    if (ev & (EPOLLIN | EPOLLRDHUP | EPOLLHUP | EPOLLERR)) {
        char buf[16384];
        for (;;) {
            const ssize_t n = read(fd_, buf, sizeof buf);
            if (n > 0) {
                // Copy (one or two captures): the callback may clear its own std::function
                if (data_) { const auto f = data_; f(buf, size_t(n)); }
                if (fd_ < 0) return;
                continue;
            }
            if (n == 0) return fail("");
            if (errno == EINTR) continue;
            if (errno == EAGAIN || errno == EWOULDBLOCK) break;
            return fail(std::strerror(errno));
        }
        if (ev & (EPOLLHUP | EPOLLERR)) return fail(ev & EPOLLERR ? "socket error" : "");
    }
}

void TcpConn::write(const void *d, size_t n)
{
    if (fd_ < 0 || n == 0) return;
    out_.emplace_back(static_cast<const char *>(d), n);
    outSize_ += n;
    if (!connecting_) flush();
}

void TcpConn::flush()
{
    while (fd_ >= 0 && !out_.empty()) {
        const std::string &f = out_.front();
        const ssize_t n = send(fd_, f.data() + outOffset_, f.size() - outOffset_, MSG_NOSIGNAL);
        if (n < 0) {
            if (errno == EINTR) continue;
            if (errno == EAGAIN || errno == EWOULDBLOCK) break;
            return fail(std::strerror(errno));
        }
        outOffset_ += size_t(n);
        outSize_ -= size_t(n);
        if (outOffset_ == f.size()) {
            out_.pop_front();
            outOffset_ = 0;
        }
    }
    if (fd_ < 0) return;
    if (out_.empty()) {
        if (wantShutdown_) ::shutdown(fd_, SHUT_WR);
        if (closeWhenDone_) return close();
    }
    loop_->modify(fd_, EPOLLIN | EPOLLRDHUP | (out_.empty() ? 0u : uint32_t(EPOLLOUT)));
}

void TcpConn::shutdownWrite()
{
    wantShutdown_ = true;
    if (fd_ >= 0 && out_.empty() && !connecting_) ::shutdown(fd_, SHUT_WR);
}

void TcpConn::closeAfterWrite()
{
    closeWhenDone_ = true;
    if (out_.empty() && !connecting_) close();
}

void TcpConn::fail(const std::string &err)
{
    // A single close notification, including for a connection that never had a socket (socket() refused:
    // EMFILE...), otherwise its owner would wait for onClosed forever
    if (closedNotified_) return;
    closedNotified_ = true;
    if (fd_ >= 0) {
        loop_->unwatch(fd_);
        ::close(fd_);
        fd_ = -1;
    }
    out_.clear();
    outSize_ = 0;
    auto cb = std::move(closed_);
    closed_ = nullptr;
    if (cb) cb(err);
}

void TcpConn::close() { fail(""); }

TcpServer::TcpServer(Loop *loop) : loop_(loop ? loop : Loop::current()) {}
TcpServer::~TcpServer() { close(); }

void TcpServer::arm()
{
    loop_->watch(fd_, EPOLLIN, [this](uint32_t) { acceptAll(); });
}

void TcpServer::acceptAll()
{
    for (int i = 0; i < 64 && fd_ >= 0; ++i) { // bound: lets the rest of the loop breathe
        sockaddr_in sa2{};
        socklen_t l = sizeof sa2;
        const int c = accept4(fd_, reinterpret_cast<sockaddr *>(&sa2), &l, SOCK_NONBLOCK | SOCK_CLOEXEC);
        if (c < 0) {
            if (errno == EINTR || errno == ECONNABORTED || errno == EPROTO) continue;
            if (errno == EMFILE || errno == ENFILE || errno == ENOBUFS || errno == ENOMEM) {
                // Out of descriptors: the connection stays in the kernel queue and the listening fd would stay
                // "ready" (level-triggered epoll: 100 % CPU). Watching suspended for a second, until
                // descriptors are freed.
                if (!pauseTimer_) {
                    loop_->unwatch(fd_);
                    pauseTimer_ = loop_->after(PAUSE_MS, [this]() {
                        pauseTimer_ = 0;
                        if (fd_ >= 0) arm();
                    });
                }
            }
            return; // EAGAIN or error: wait for the next event
        }
        Addr peer;
        peer.ip = ntohl(sa2.sin_addr.s_addr);
        peer.port = ntohs(sa2.sin_port);
        TcpConn::Ptr p = TcpConn::adopt(loop_, c, peer);
        if (accept_) accept_(p);
    }
}

bool TcpServer::listen(uint16_t port, uint32_t ip, int backlog)
{
    close();
    fd_ = socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (fd_ < 0) return false;
    const int one = 1;
    setsockopt(fd_, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    const sockaddr_in sa = toSa(ip, port);
    if (::bind(fd_, reinterpret_cast<const sockaddr *>(&sa), sizeof sa) != 0 || ::listen(fd_, backlog) != 0) {
        close();
        return false;
    }
    arm();
    return true;
}

uint16_t TcpServer::localPort() const
{
    sockaddr_in sa{};
    socklen_t l = sizeof sa;
    if (fd_ < 0 || getsockname(fd_, reinterpret_cast<sockaddr *>(&sa), &l) != 0) return 0;
    return ntohs(sa.sin_port);
}

void TcpServer::close()
{
    if (pauseTimer_) loop_->cancel(pauseTimer_);
    pauseTimer_ = 0;
    if (fd_ < 0) return;
    loop_->unwatch(fd_);
    ::close(fd_);
    fd_ = -1;
}

} // namespace core
