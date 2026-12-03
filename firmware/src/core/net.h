// Non-blocking sockets on the event loop. IPv4 only.
#pragma once
#include "loop.h"
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <string>

namespace core {

struct Addr {
    uint32_t ip = 0;   // host byte order
    uint16_t port = 0;
    std::string str() const; // "a.b.c.d"
    static bool parse(const std::string &s, uint32_t &ip); // strict "a.b.c.d"
    bool operator==(const Addr &o) const { return ip == o.ip && port == o.port; }
};

// Name resolution (blocking: getaddrinfo); empty on failure. Literal IPv4 address: immediate.
std::string resolveIPv4(const std::string &host);

class UdpSocket {
public:
    using ReadCallback = std::function<void(const char *data, size_t len, const Addr &from)>;
    explicit UdpSocket(Loop *loop = nullptr);
    ~UdpSocket();
    UdpSocket(const UdpSocket &) = delete;
    UdpSocket &operator=(const UdpSocket &) = delete;

    // port 0: ephemeral port. reuse: SO_REUSEADDR
    bool bind(uint16_t port, bool reuse = true, uint32_t ip = 0);
    bool open(); // unbound socket (send only; the kernel picks the port at the first send)
    void setBroadcast(bool on);
    bool joinMulticast(uint32_t group);
    void onRead(ReadCallback cb) { cb_ = std::move(cb); }
    // True if the whole datagram was sent
    bool sendTo(const void *data, size_t len, const Addr &to);
    bool sendTo(const std::string &d, const Addr &to) { return sendTo(d.data(), d.size(), to); }
    uint16_t localPort() const;
    int fd() const { return fd_; }
    void close();

private:
    Loop *loop_;
    int fd_ = -1;
    ReadCallback cb_;
    std::string buf_;
    bool create();
    void readAll();
};

// TCP connection (server side after accept, or client with connectTo)
class TcpConn : public std::enable_shared_from_this<TcpConn> {
public:
    using Ptr = std::shared_ptr<TcpConn>;
    static Ptr adopt(Loop *loop, int fd, const Addr &peer);
    static Ptr connectTo(Loop *loop, const Addr &to); // non-blocking: onConnected / onClosed
    ~TcpConn();

    void onConnected(std::function<void()> f) { connected_ = std::move(f); }
    void onData(std::function<void(const char *, size_t)> f) { data_ = std::move(f); }
    // Closing (peer, error or close()): called once; `error` empty on a normal close
    void onClosed(std::function<void(const std::string &error)> f) { closed_ = std::move(f); }

    void write(const void *d, size_t n);
    void write(const std::string &s) { write(s.data(), s.size()); }
    size_t pendingWrite() const { return outSize_; }
    void shutdownWrite();              // after sending what is left (FIN)
    void close();                       // immediate; onClosed("") is called
    void closeAfterWrite();             // closes once everything is sent
    bool isOpen() const { return fd_ >= 0; }
    const Addr &peer() const { return peer_; }
    int fd() const { return fd_; }

private:
    TcpConn(Loop *loop, int fd, const Addr &peer, bool connecting);
    Loop *loop_;
    int fd_;
    Addr peer_;
    bool connecting_, wantShutdown_ = false, closeWhenDone_ = false, closedNotified_ = false;
    std::deque<std::string> out_;
    size_t outOffset_ = 0, outSize_ = 0;
    std::function<void()> connected_;
    std::function<void(const char *, size_t)> data_;
    std::function<void(const std::string &)> closed_;
    void arm();
    void event(uint32_t ev);
    void flush();
    void fail(const std::string &err);
};

class TcpServer {
public:
    explicit TcpServer(Loop *loop = nullptr);
    ~TcpServer();
    bool listen(uint16_t port, uint32_t ip = 0, int backlog = 16);
    void onAccept(std::function<void(TcpConn::Ptr)> f) { accept_ = std::move(f); }
    uint16_t localPort() const;
    void close();
    static constexpr int PAUSE_MS = 1000; // accept pause when descriptors run out

private:
    Loop *loop_;
    int fd_ = -1;
    Loop::TimerId pauseTimer_ = 0;
    std::function<void(TcpConn::Ptr)> accept_;
    void arm();
    void acceptAll();
};

} // namespace core
