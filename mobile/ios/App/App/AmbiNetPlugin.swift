import Foundation
import Network
import Capacitor

/// AmbiNet: the little bit of networking the remote needs on a phone (the desktop uses Node's dgram/net).
///   open()                         UDP socket on a random local port; datagrams received are sent to JS as
///                                  "message" events { from, data (base64) }
///   send({ host, port, data })     one datagram (data in base64). Broadcasts need Apple's multicast
///                                  entitlement: without it they fail, and the JS side finds the box by
///                                  sweeping the subnet in unicast instead
///   interfaces()                   { list: [{ address, netmask }] } of the IPv4 interfaces that are up
///   tcpSend({ host, port, data, timeout })  connect, write, close (Wi-Fi setup of the device)
@objc(AmbiNetPlugin)
public class AmbiNetPlugin: CAPPlugin, CAPBridgedPlugin {
    public let identifier = "AmbiNetPlugin"
    public let jsName = "AmbiNet"
    public let pluginMethods: [CAPPluginMethod] = [
        CAPPluginMethod(name: "open", returnType: CAPPluginReturnPromise),
        CAPPluginMethod(name: "send", returnType: CAPPluginReturnPromise),
        CAPPluginMethod(name: "interfaces", returnType: CAPPluginReturnPromise),
        CAPPluginMethod(name: "tcpSend", returnType: CAPPluginReturnPromise),
    ]
    private var fd: Int32 = -1
    private let fdLock = NSLock()
    private let rxQueue = DispatchQueue(label: "ambinet.rx", attributes: .concurrent)
    private let txQueue = DispatchQueue(label: "ambinet.tx")

    // While the app is suspended iOS "defuncts" its sockets (Apple TN2277). A write to such a socket raises
    // SIGPIPE, whose default action killed the app on reopen (no crash report; under Xcode lldb catches it).
    // So: SO_NOSIGPIPE turns that into an error, and a dead socket is closed and replaced by a new one. The local
    // port changes then, which is harmless: the box answers the source of each datagram.
    private func makeSocket() -> Int32? {
        let s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP)
        if s < 0 { return nil }
        var on: Int32 = 1
        setsockopt(s, SOL_SOCKET, SO_NOSIGPIPE, &on, socklen_t(MemoryLayout<Int32>.size))
        setsockopt(s, SOL_SOCKET, SO_BROADCAST, &on, socklen_t(MemoryLayout<Int32>.size))
        var size: Int32 = 1 << 20
        setsockopt(s, SOL_SOCKET, SO_RCVBUF, &size, socklen_t(MemoryLayout<Int32>.size))
        var addr = sockaddr_in()
        addr.sin_family = sa_family_t(AF_INET)
        addr.sin_port = 0
        addr.sin_addr.s_addr = INADDR_ANY
        let ok = withUnsafePointer(to: &addr) {
            $0.withMemoryRebound(to: sockaddr.self, capacity: 1) { bind(s, $0, socklen_t(MemoryLayout<sockaddr_in>.size)) }
        }
        if ok != 0 { close(s); return nil }
        rxQueue.async { [weak self] in self?.receiveLoop(s) }
        return s
    }

    /// The open socket, created if there is none (first use, or the previous one died).
    private func socketFd() -> Int32? {
        fdLock.lock(); defer { fdLock.unlock() }
        if fd < 0, let s = makeSocket() { fd = s }
        return fd >= 0 ? fd : nil
    }

    /// Forgets a dead socket (if it is still the current one) so the next use makes a new one. Only its receive
    /// loop closes it, once shutdown() has woken it: closing it here could hand its number to the new socket while
    /// the old loop still reads it.
    private func drop(_ s: Int32) {
        fdLock.lock(); defer { fdLock.unlock() }
        if fd == s { fd = -1; shutdown(s, SHUT_RDWR) }
    }

    private func isCurrent(_ s: Int32) -> Bool {
        fdLock.lock(); defer { fdLock.unlock() }
        return fd == s
    }

    @objc func open(_ call: CAPPluginCall) {
        guard let s = socketFd() else { call.reject("socket() or bind() failed: \(errno)"); return }
        var addr = sockaddr_in()
        var len = socklen_t(MemoryLayout<sockaddr_in>.size)
        _ = withUnsafeMutablePointer(to: &addr) {
            $0.withMemoryRebound(to: sockaddr.self, capacity: 1) { getsockname(s, $0, &len) }
        }
        call.resolve(["port": Int(UInt16(bigEndian: addr.sin_port))])
    }

    private func receiveLoop(_ s: Int32) {
        var buf = [UInt8](repeating: 0, count: 65536)
        while true {
            var from = sockaddr_in()
            var len = socklen_t(MemoryLayout<sockaddr_in>.size)
            let n = withUnsafeMutablePointer(to: &from) {
                $0.withMemoryRebound(to: sockaddr.self, capacity: 1) { recvfrom(s, &buf, buf.count, 0, $0, &len) }
            }
            if n < 0 && errno == EINTR { continue }
            if n < 0 || !isCurrent(s) { drop(s); close(s); return } // defunct or dropped: the next send makes a new one
            if n == 0 { continue }
            var ip = [CChar](repeating: 0, count: Int(INET_ADDRSTRLEN))
            var a = from.sin_addr
            inet_ntop(AF_INET, &a, &ip, socklen_t(INET_ADDRSTRLEN))
            let data = Data(buf[0..<n]).base64EncodedString()
            notifyListeners("message", data: ["from": String(cString: ip), "data": data])
        }
    }

    @objc func send(_ call: CAPPluginCall) {
        guard let host = call.getString("host"), let b64 = call.getString("data"),
              let bytes = Data(base64Encoded: b64) else { call.reject("bad arguments"); return }
        let port = UInt16(call.getInt("port") ?? 45457)
        txQueue.async {
            var addr = sockaddr_in()
            addr.sin_family = sa_family_t(AF_INET)
            addr.sin_port = port.bigEndian
            if inet_pton(AF_INET, host, &addr.sin_addr) != 1 { call.reject("bad address \(host)"); return }
            func once(_ s: Int32) -> Int {
                bytes.withUnsafeBytes { raw in
                    withUnsafePointer(to: &addr) {
                        $0.withMemoryRebound(to: sockaddr.self, capacity: 1) {
                            sendto(s, raw.baseAddress, bytes.count, 0, $0, socklen_t(MemoryLayout<sockaddr_in>.size))
                        }
                    }
                }
            }
            guard let s = self.socketFd() else { call.reject("socket() or bind() failed: \(errno)"); return }
            var n = once(s)
            if n < 0, [EPIPE, ENOTCONN, ECONNABORTED, EBADF, ENOTSOCK].contains(errno) {
                self.drop(s) // the socket died while the app was suspended: a new one, and one more try
                if let s2 = self.socketFd() { n = once(s2) }
            }
            if n < 0 { call.reject(String(cString: strerror(errno))) } else { call.resolve() }
        }
    }

    @objc func interfaces(_ call: CAPPluginCall) {
        var list: [[String: String]] = []
        var ifaddr: UnsafeMutablePointer<ifaddrs>?
        if getifaddrs(&ifaddr) == 0 {
            var p = ifaddr
            while let i = p {
                let flags = Int32(i.pointee.ifa_flags)
                if let a = i.pointee.ifa_addr, let m = i.pointee.ifa_netmask, a.pointee.sa_family == UInt8(AF_INET),
                   (flags & IFF_UP) != 0, (flags & IFF_LOOPBACK) == 0 {
                    list.append(["address": Self.ntop(a), "netmask": Self.ntop(m)])
                }
                p = i.pointee.ifa_next
            }
            freeifaddrs(ifaddr)
        }
        call.resolve(["list": list])
    }

    private static func ntop(_ sa: UnsafeMutablePointer<sockaddr>) -> String {
        var buf = [CChar](repeating: 0, count: Int(INET_ADDRSTRLEN))
        sa.withMemoryRebound(to: sockaddr_in.self, capacity: 1) {
            var a = $0.pointee.sin_addr
            inet_ntop(AF_INET, &a, &buf, socklen_t(INET_ADDRSTRLEN))
        }
        return String(cString: buf)
    }

    @objc func tcpSend(_ call: CAPPluginCall) {
        guard let host = call.getString("host"), let b64 = call.getString("data"),
              let bytes = Data(base64Encoded: b64), let port = NWEndpoint.Port(rawValue: UInt16(call.getInt("port") ?? 45457))
        else { call.reject("bad arguments"); return }
        let timeout = Double(call.getInt("timeout") ?? 4000) / 1000
        let conn = NWConnection(host: NWEndpoint.Host(host), port: port, using: .tcp)
        var finished = false
        let finish: (String?) -> Void = { err in
            if finished { return }
            finished = true
            conn.cancel()
            if let err = err { call.reject(err) } else { call.resolve() }
        }
        conn.stateUpdateHandler = { state in
            switch state {
            case .ready:
                conn.send(content: bytes, completion: .contentProcessed { e in
                    DispatchQueue.global().asyncAfter(deadline: .now() + 0.3) { finish(e?.localizedDescription) }
                })
            case .failed(let e): finish(e.localizedDescription)
            default: break
            }
        }
        conn.start(queue: txQueue)
        txQueue.asyncAfter(deadline: .now() + timeout) { finish("timeout") }
    }
}

/// Bridge view controller that registers the local AmbiNet plugin.
class AmbiBridgeViewController: CAPBridgeViewController {
    override open func capacitorDidLoad() {
        bridge?.registerPluginInstance(AmbiNetPlugin())
    }
}
