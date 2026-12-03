#include "http.h"
#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <thread>

namespace core::http {

bool parseUrl(const std::string &url, std::string &host, uint16_t &port, std::string &path)
{
    static const std::string scheme = "http://";
    if (url.compare(0, scheme.size(), scheme) != 0) return false;
    const size_t start = scheme.size();
    size_t end = url.find_first_of("/?#", start);
    if (end == std::string::npos) end = url.size();
    std::string hostport = url.substr(start, end - start);
    if (hostport.find('@') != std::string::npos || hostport.empty()) return false; // no credentials in the URL
    port = 80;
    const size_t colon = hostport.rfind(':');
    if (colon != std::string::npos) {
        const std::string p = hostport.substr(colon + 1);
        if (p.empty() || p.size() > 5 || p.find_first_not_of("0123456789") != std::string::npos) return false;
        const long v = std::strtol(p.c_str(), nullptr, 10);
        if (v < 1 || v > 65535) return false;
        port = uint16_t(v);
        hostport.resize(colon);
    }
    if (hostport.empty() || hostport.find_first_of(" \t\r\n") != std::string::npos) return false;
    host = hostport;
    path = end < url.size() ? url.substr(end) : "/";
    if (path[0] != '/') path = "/" + path;
    const size_t hash = path.find('#');
    if (hash != std::string::npos) path.resize(hash);
    return path.find_first_of(" \r\n") == std::string::npos;
}

class Call : public std::enable_shared_from_this<Call> {
public:
    Call(Loop *loop, Request rq, Done done) : loop_(loop), rq_(std::move(rq)), done_(std::move(done)) {}
    ~Call() { loop_->cancel(timer_); }

    void start()
    {
        std::string host, path;
        uint16_t port = 0;
        if (!parseUrl(rq_.url, host, port, path)) return finishLater("invalid URL");
        path_ = path;
        hostHeader_ = port == 80 ? host : host + ":" + std::to_string(port);
        port_ = port;
        auto self = shared_from_this();
        timer_ = loop_->after(rq_.timeoutMs, [self]() { self->finish("timeout"); });
        uint32_t ip;
        if (Addr::parse(host, ip)) {
            loop_->post([self, ip]() { self->connect(ip); });
            return;
        }
        // Host name: resolved in a detached thread. The thread only holds weak references:
        //  - to the loop (LoopRef: post() has no effect if the loop was destroyed meanwhile);
        //  - to the Call (otherwise its destruction, last reference dropped in that thread, would call
        //    loop_->cancel() outside the loop thread, possibly on a destroyed loop).
        // The Call stays alive during resolution thanks to the timeout timer (captures `self`).
        std::weak_ptr<Call> weak = self;
        std::shared_ptr<LoopRef> ref = loop_->ref();
        std::thread([weak, host, ref]() {
            std::string a = resolveIPv4(host);
            ref->post([weak, a]() {
                const auto c = weak.lock();
                if (!c) return; // aborted and freed meanwhile
                uint32_t ip2;
                if (a.empty() || !Addr::parse(a, ip2)) return c->finish("unknown host name");
                c->connect(ip2);
            });
        }).detach();
    }

    void finish(const std::string &err)
    {
        if (finished_) return;
        // The final callback may drop the last reference to the Call (e.g. Updater: req_.reset() in the callback,
        // called by abort(req_)): resp_, read by that callback, must stay valid until the end
        const auto keep = shared_from_this();
        finished_ = true;
        loop_->cancel(timer_);
        resp_.error = err;
        if (!err.empty()) resp_.status = err == "aborted" || resp_.status == 0 ? 0 : resp_.status;
        if (conn_) {
            // The connection callbacks are NOT reset here: finish() may be called from one of them
            // (onData -> received -> finish), which would then be destroyed while running. They only hold a
            // weak_ptr and ignore a finished Call; close() prevents any further call (the onClosed callback,
            // moved by TcpConn before the call, sees finished_).
            auto c = std::move(conn_);
            conn_.reset();
            c->close();
        }
        auto d = std::move(done_);
        done_ = nullptr;
        if (d) d(resp_);
    }

private:
    Loop *loop_;
    Request rq_;
    Done done_;
    Response resp_;
    TcpConn::Ptr conn_;
    Loop::TimerId timer_ = 0;
    std::string path_, hostHeader_, in_;
    uint16_t port_ = 80;
    bool finished_ = false, headersDone_ = false, chunked_ = false;
    long long contentLength_ = -1;
    size_t bodyStart_ = 0;
    // "chunked": body decoded on the fly (in_ only keeps what is not decoded yet)
    std::string chunkedBody_;
    size_t chunkLeft_ = 0;        // bytes left to copy in the current chunk
    bool inChunk_ = false;        // header of the current chunk read

    void finishLater(const std::string &e)
    {
        auto self = shared_from_this();
        loop_->post([self, e]() { self->finish(e); });
    }

    void connect(uint32_t ip)
    {
        if (finished_) return;
        Addr a;
        a.ip = ip;
        a.port = port_;
        conn_ = TcpConn::connectTo(loop_, a);
        std::weak_ptr<Call> w = shared_from_this();
        conn_->onConnected([w]() { if (auto s = w.lock()) s->sendRequest(); });
        conn_->onData([w](const char *d, size_t n) { if (auto s = w.lock()) s->received(d, n); });
        conn_->onClosed([w](const std::string &e) { if (auto s = w.lock()) s->closed(e); });
    }

    void sendRequest()
    {
        std::string r = rq_.method + " " + path_ + " HTTP/1.1\r\nHost: " + hostHeader_ + "\r\nConnection: close\r\n";
        if (!rq_.contentType.empty()) r += "Content-Type: " + rq_.contentType + "\r\n";
        for (const auto &h : rq_.headers) r += h.first + ": " + h.second + "\r\n";
        if (!rq_.body.empty() || rq_.method == "POST" || rq_.method == "PUT")
            r += "Content-Length: " + std::to_string(rq_.body.size()) + "\r\n";
        r += "\r\n";
        r += rq_.body;
        conn_->write(r);
    }

    void received(const char *d, size_t n)
    {
        if (finished_) return;
        in_.append(d, n);
        if (in_.size() > rq_.maxBytes + 16384) return finish("response too large");
        if (!headersDone_ && !parseHeaders()) return;
        tryComplete(false);
    }

    void closed(const std::string &e)
    {
        if (finished_) return;
        conn_.reset();
        if (!e.empty()) return finish(e);
        if (!headersDone_) return finish("connection closed without a response");
        tryComplete(true);
        if (!finished_) finish("incomplete response");
    }

    bool parseHeaders()
    {
        const size_t end = in_.find("\r\n\r\n");
        if (end == std::string::npos) {
            if (in_.size() > 65536) finish("headers too large");
            return false;
        }
        const std::string head = in_.substr(0, end);
        bodyStart_ = end + 4;
        size_t ls = head.find("\r\n");
        const std::string status = head.substr(0, ls);
        // "HTTP/1.x 200 Reason"
        if (status.compare(0, 5, "HTTP/") != 0 || status.size() < 12) { finish("invalid HTTP response"); return false; }
        resp_.status = std::atoi(status.c_str() + 9);
        while (ls != std::string::npos) {
            const size_t s = ls + 2;
            ls = head.find("\r\n", s);
            const std::string line = head.substr(s, ls == std::string::npos ? std::string::npos : ls - s);
            const size_t c = line.find(':');
            if (c == std::string::npos) continue;
            std::string k = line.substr(0, c), v = line.substr(c + 1);
            std::transform(k.begin(), k.end(), k.begin(), [](unsigned char ch) { return char(std::tolower(ch)); });
            const size_t b = v.find_first_not_of(" \t"), e2 = v.find_last_not_of(" \t");
            v = b == std::string::npos ? std::string() : v.substr(b, e2 - b + 1);
            resp_.headers[k] = v;
        }
        headersDone_ = true;
        const auto te = resp_.headers.find("transfer-encoding");
        if (te != resp_.headers.end()) {
            std::string t = te->second;
            std::transform(t.begin(), t.end(), t.begin(), [](unsigned char ch) { return char(std::tolower(ch)); });
            chunked_ = t.find("chunked") != std::string::npos;
        }
        const auto cl = resp_.headers.find("content-length");
        if (!chunked_ && cl != resp_.headers.end()) {
            contentLength_ = std::atoll(cl->second.c_str());
            if (contentLength_ < 0) { finish("Content-Length invalide"); return false; }
            if (size_t(contentLength_) > rq_.maxBytes) { finish("response too large"); return false; }
            in_.reserve(bodyStart_ + size_t(contentLength_)); // a single allocation for the body
        }
        if (resp_.status == 204 || resp_.status == 304 || (resp_.status >= 100 && resp_.status < 200) || rq_.method == "HEAD")
            contentLength_ = 0;
        return true;
    }

    void tryComplete(bool eof)
    {
        if (finished_) return;
        if (chunked_) return decodeChunks();
        const size_t have = in_.size() - bodyStart_;
        if (contentLength_ >= 0) {
            if (have >= size_t(contentLength_)) {
                // Body taken in place (no copy: up to 64 MB for an update)
                in_.resize(bodyStart_ + size_t(contentLength_));
                in_.erase(0, bodyStart_);
                resp_.body = std::move(in_);
                in_.clear();
                finish("");
            }
            return;
        }
        if (have > rq_.maxBytes) return finish("response too large");
        if (eof) {
            in_.erase(0, bodyStart_);
            resp_.body = std::move(in_);
            in_.clear();
            finish("");
        }
    }

    // Incremental decoding: each received byte is examined once; decoded data leaves in_ (a single erase at
    // the front per arrival).
    void decodeChunks()
    {
        size_t p = bodyStart_;
        for (;;) {
            if (inChunk_) {
                const size_t take = std::min(chunkLeft_, in_.size() - p);
                chunkedBody_.append(in_, p, take);
                p += take;
                chunkLeft_ -= take;
                if (chunkLeft_ > 0) break;          // wait for the rest of the chunk
                if (in_.size() - p < 2) break;      // end-of-chunk CRLF not there yet
                if (in_.compare(p, 2, "\r\n") != 0) return finish("invalid chunked response");
                p += 2;
                inChunk_ = false;
                continue;
            }
            const size_t le = in_.find("\r\n", p);
            if (le == std::string::npos) {
                if (in_.size() - p > 1024) return finish("invalid chunked response"); // endless chunk header
                break;
            }
            // Hexadecimal size, extensions (";name=value") ignored
            const char *h = in_.c_str() + p;
            if (!std::isxdigit(static_cast<unsigned char>(*h))) return finish("invalid chunked response");
            char *end = nullptr;
            const unsigned long long sz = std::strtoull(h, &end, 16);
            if (sz > rq_.maxBytes || chunkedBody_.size() + sz > rq_.maxBytes) return finish("response too large");
            p = le + 2;
            if (sz == 0) {
                // Last chunk (trailer fields ignored)
                resp_.body = std::move(chunkedBody_);
                chunkedBody_.clear();
                return finish("");
            }
            chunkLeft_ = size_t(sz);
            inChunk_ = true;
        }
        in_.erase(0, p);
        bodyStart_ = 0;
    }
};

Handle send(Loop *loop, const Request &rq, Done done)
{
    if (!loop) loop = Loop::current();
    auto c = std::make_shared<Call>(loop, rq, std::move(done));
    c->start();
    return c;
}

void abort(const Handle &h)
{
    // Copy: `h` may be the very member that the callback resets (Updater::req_)
    if (const Handle keep = h) keep->finish("aborted");
}

} // namespace core::http
