package io.github.ambivisionopen.remote;

import android.util.Base64;

import com.getcapacitor.JSArray;
import com.getcapacitor.JSObject;
import com.getcapacitor.Plugin;
import com.getcapacitor.PluginCall;
import com.getcapacitor.PluginMethod;
import com.getcapacitor.annotation.CapacitorPlugin;

import java.io.OutputStream;
import java.net.DatagramPacket;
import java.net.DatagramSocket;
import java.net.Inet4Address;
import java.net.InetAddress;
import java.net.InetSocketAddress;
import java.net.InterfaceAddress;
import java.net.NetworkInterface;
import java.net.Socket;
import java.util.Collections;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;

/**
 * AmbiNet: the little bit of networking the remote needs on a phone (the desktop uses Node's dgram/net).
 *   open()                          UDP socket on a random local port, broadcast allowed; datagrams received
 *                                   are sent to JS as "message" events { from, data (base64) }
 *   send({ host, port, data })      one datagram (data in base64)
 *   interfaces()                    { list: [{ address, netmask }] } of the IPv4 interfaces that are up
 *   tcpSend({ host, port, data, timeout })  connect, write, close (Wi-Fi setup of the device)
 */
@CapacitorPlugin(name = "AmbiNet")
public class AmbiNetPlugin extends Plugin {
    private DatagramSocket socket;
    private Thread receiver;
    private final ExecutorService io = Executors.newSingleThreadExecutor();

    @PluginMethod
    public void open(PluginCall call) {
        try {
            if (socket == null || socket.isClosed()) {
                socket = new DatagramSocket(0);
                socket.setBroadcast(true);
                socket.setReceiveBufferSize(1 << 20);
                final DatagramSocket s = socket;
                receiver = new Thread(() -> {
                    byte[] buf = new byte[65536];
                    while (!s.isClosed()) {
                        try {
                            DatagramPacket p = new DatagramPacket(buf, buf.length);
                            s.receive(p);
                            JSObject ev = new JSObject();
                            ev.put("from", p.getAddress().getHostAddress());
                            ev.put("data", Base64.encodeToString(p.getData(), p.getOffset(), p.getLength(), Base64.NO_WRAP));
                            notifyListeners("message", ev);
                        } catch (Exception e) {
                            if (s.isClosed()) break;
                        }
                    }
                }, "ambinet-rx");
                receiver.setDaemon(true);
                receiver.start();
            }
            JSObject r = new JSObject();
            r.put("port", socket.getLocalPort());
            call.resolve(r);
        } catch (Exception e) {
            call.reject(e.getMessage());
        }
    }

    @PluginMethod
    public void send(PluginCall call) {
        final String host = call.getString("host");
        final int port = call.getInt("port", 45457);
        final byte[] data = Base64.decode(call.getString("data", ""), Base64.DEFAULT);
        if (socket == null || host == null) { call.reject("socket not open"); return; }
        io.execute(() -> {
            try {
                socket.send(new DatagramPacket(data, data.length, InetAddress.getByName(host), port));
                call.resolve();
            } catch (Exception e) {
                call.reject(e.getMessage());
            }
        });
    }

    @PluginMethod
    public void interfaces(PluginCall call) {
        JSArray list = new JSArray();
        try {
            for (NetworkInterface ni : Collections.list(NetworkInterface.getNetworkInterfaces())) {
                if (!ni.isUp() || ni.isLoopback()) continue;
                for (InterfaceAddress ia : ni.getInterfaceAddresses()) {
                    if (!(ia.getAddress() instanceof Inet4Address)) continue;
                    int bits = ia.getNetworkPrefixLength();
                    long mask = bits == 0 ? 0 : (0xFFFFFFFFL << (32 - bits)) & 0xFFFFFFFFL;
                    JSObject o = new JSObject();
                    o.put("address", ia.getAddress().getHostAddress());
                    o.put("netmask", ((mask >> 24) & 255) + "." + ((mask >> 16) & 255) + "." + ((mask >> 8) & 255) + "." + (mask & 255));
                    list.put(o);
                }
            }
        } catch (Exception ignored) { }
        JSObject r = new JSObject();
        r.put("list", list);
        call.resolve(r);
    }

    @PluginMethod
    public void tcpSend(PluginCall call) {
        final String host = call.getString("host");
        final int port = call.getInt("port", 45457);
        final int timeout = call.getInt("timeout", 4000);
        final byte[] data = Base64.decode(call.getString("data", ""), Base64.DEFAULT);
        new Thread(() -> {
            try (Socket s = new Socket()) {
                s.connect(new InetSocketAddress(host, port), timeout);
                OutputStream out = s.getOutputStream();
                out.write(data);
                out.flush();
                Thread.sleep(300);
                call.resolve();
            } catch (Exception e) {
                call.reject(e.getMessage());
            }
        }).start();
    }

    @Override
    protected void handleOnDestroy() {
        if (socket != null) socket.close();
        io.shutdownNow();
    }
}
