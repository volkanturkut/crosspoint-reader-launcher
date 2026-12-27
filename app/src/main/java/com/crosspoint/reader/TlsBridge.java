package com.crosspoint.reader;

import android.util.Log;

import java.io.ByteArrayInputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.net.InetSocketAddress;
import java.net.Socket;
import java.net.SocketTimeoutException;
import java.nio.charset.StandardCharsets;
import java.security.KeyStore;
import java.security.SecureRandom;
import java.security.cert.Certificate;
import java.security.cert.CertificateFactory;
import java.security.cert.X509Certificate;
import java.util.Collection;
import java.util.Map;
import java.util.concurrent.ConcurrentHashMap;
import java.util.concurrent.atomic.AtomicInteger;

import javax.net.ssl.SSLContext;
import javax.net.ssl.SSLParameters;
import javax.net.ssl.SSLSocket;
import javax.net.ssl.TrustManager;
import javax.net.ssl.TrustManagerFactory;
import javax.net.ssl.X509TrustManager;

/**
 * TLS transport for the firmware's SecureNet client (freeink::SecureClient)
 * built on Android's javax.net.ssl SSLSocket. The firmware reads/writes bytes
 * on a Client interface; this bridge behaves like a socket with a short read
 * poll timeout so the firmware's non-blocking read loops (available() then
 * read()) keep working.
 */
final class TlsBridge {
    private static final String TAG = "CrossPointTls";

    /** Poll timeout for reads once the handshake is done: read() returns 0 after this. */
    private static final int READ_POLL_TIMEOUT_MS = 5;

    private static final class Conn {
        SSLSocket sock;
        InputStream in;
        OutputStream out;
        boolean hasPush = false;
        byte push = 0;
        boolean eof = false;
        boolean closed = false;
    }

    private static final Map<Integer, Conn> conns = new ConcurrentHashMap<>();
    private static final AtomicInteger nextId = new AtomicInteger(1);
    private static volatile String lastError = "";

    private TlsBridge() {}

    static String lastError() {
        return lastError;
    }

    private static X509TrustManager trustAllManager() {
        return new X509TrustManager() {
            @Override public void checkClientTrusted(X509Certificate[] chain, String authType) {}
            @Override public void checkServerTrusted(X509Certificate[] chain, String authType) {}
            @Override public X509Certificate[] getAcceptedIssuers() {
                return new X509Certificate[0];
            }
        };
    }

    private static SSLContext contextFor(boolean insecure, String caPem) throws Exception {
        if (insecure) {
            SSLContext ctx = SSLContext.getInstance("TLS");
            ctx.init(null, new TrustManager[] {trustAllManager()}, new SecureRandom());
            return ctx;
        }
        if (caPem != null && !caPem.isEmpty()) {
            CertificateFactory cf = CertificateFactory.getInstance("X.509");
            Collection<? extends Certificate> certs =
                    cf.generateCertificates(new ByteArrayInputStream(caPem.getBytes(StandardCharsets.UTF_8)));
            KeyStore ks = KeyStore.getInstance(KeyStore.getDefaultType());
            ks.load(null, null);
            int i = 0;
            for (Certificate c : certs) ks.setCertificateEntry("ca" + (i++), c);
            TrustManagerFactory tmf = TrustManagerFactory.getInstance(TrustManagerFactory.getDefaultAlgorithm());
            tmf.init(ks);
            SSLContext ctx = SSLContext.getInstance("TLS");
            ctx.init(null, tmf.getTrustManagers(), new SecureRandom());
            return ctx;
        }
        return SSLContext.getDefault();
    }

    private static Conn conn(int id) {
        return conns.get(id);
    }

    private static int plainAvailable(Conn c) {
        try {
            return c.in.available();
        } catch (IOException e) {
            c.eof = true;
            return 0;
        }
    }

    /**
     * Connects and performs the TLS handshake to host:port. insecure skips
     * certificate and hostname verification (the firmware's setInsecure());
     * caPem verifies against a PEM root. Returns a connection id (>0) or -1.
     */
    static int connect(String host, int port, boolean insecure, String caPem, int timeoutMs) {
        lastError = "";
        final int t = Math.max(1000, timeoutMs);
        Socket plain = null;
        try {
            SSLContext ctx = contextFor(insecure, caPem);
            plain = new Socket();
            plain.connect(new InetSocketAddress(host, port), t);
            plain.setTcpNoDelay(true);
            SSLSocket sock = (SSLSocket) ctx.getSocketFactory().createSocket(plain, host, port, true);
            plain = null;  // owned by the SSLSocket now
            sock.setSoTimeout(t);
            try {
                sock.setEnabledProtocols(new String[] {"TLSv1.3", "TLSv1.2"});
            } catch (IllegalArgumentException e) {
                Log.w(TAG, "protocol set not fully supported: " + e);
            }
            SSLParameters params = sock.getSSLParameters();
            if (!insecure) params.setEndpointIdentificationAlgorithm("HTTPS");
            sock.setSSLParameters(params);
            sock.startHandshake();
            sock.setSoTimeout(READ_POLL_TIMEOUT_MS);

            Conn c = new Conn();
            c.sock = sock;
            c.in = sock.getInputStream();
            c.out = sock.getOutputStream();
            int id = nextId.getAndIncrement();
            conns.put(id, c);
            Log.i(TAG, "TLS connected to " + host + ":" + port + " (" + sock.getSession().getProtocol() + ", "
                    + sock.getSession().getCipherSuite() + ")");
            return id;
        } catch (Throwable e) {
            lastError = e.toString();
            Log.w(TAG, "TLS connect to " + host + ":" + port + " failed: " + e);
            try {
                if (plain != null) plain.close();
            } catch (IOException ignored) {
            }
            return -1;
        }
    }

    static int write(int id, byte[] buf, int off, int len) {
        Conn c = conn(id);
        if (c == null || c.closed) return -1;
        try {
            c.out.write(buf, off, len);
            c.out.flush();
            return len;
        } catch (IOException e) {
            lastError = e.toString();
            c.eof = true;
            return -1;
        }
    }

    /**
     * Bytes readable without waiting. When the TLS stream has nothing decrypted
     * yet, one short blocking read primes a pushback byte so callers polling
     * available() see data that has arrived on the socket.
     */
    static int available(int id) {
        Conn c = conn(id);
        if (c == null || c.closed) return 0;
        if (c.hasPush) return 1 + plainAvailable(c);
        int n = plainAvailable(c);
        if (n > 0 || c.eof) return n;
        try {
            int b = c.in.read();
            if (b < 0) {
                c.eof = true;
                return 0;
            }
            c.push = (byte) b;
            c.hasPush = true;
            return 1;
        } catch (SocketTimeoutException te) {
            return 0;
        } catch (IOException e) {
            c.eof = true;
            return 0;
        }
    }

    /** Returns bytes read (>0), 0 when nothing arrived within the poll timeout, -1 on EOF/closed. */
    static int read(int id, byte[] buf, int off, int len) {
        Conn c = conn(id);
        if (c == null || c.closed || len <= 0) return -1;
        int got = 0;
        if (c.hasPush) {
            buf[off] = c.push;
            c.hasPush = false;
            got = 1;
        }
        if (got >= len) return got;
        int av = plainAvailable(c);
        if (av > 0) {
            try {
                int n = c.in.read(buf, off + got, Math.min(len - got, av));
                if (n > 0) got += n;
                else if (n < 0) c.eof = true;
            } catch (IOException e) {
                c.eof = true;
            }
        } else if (got == 0 && !c.eof) {
            try {
                int n = c.in.read(buf, off, Math.min(len, 2048));
                if (n > 0) got = n;
                else if (n < 0) c.eof = true;
            } catch (SocketTimeoutException te) {
                // nothing yet
            } catch (IOException e) {
                c.eof = true;
            }
        }
        if (got == 0) return c.eof ? -1 : 0;
        return got;
    }

    static int peek(int id) {
        Conn c = conn(id);
        if (c == null || c.closed) return -1;
        if (!c.hasPush) {
            if (c.eof) return -1;
            try {
                int b = c.in.read();
                if (b < 0) {
                    c.eof = true;
                    return -1;
                }
                c.push = (byte) b;
                c.hasPush = true;
            } catch (SocketTimeoutException te) {
                return -1;
            } catch (IOException e) {
                c.eof = true;
                return -1;
            }
        }
        return c.push & 0xFF;
    }

    static boolean connected(int id) {
        Conn c = conn(id);
        if (c == null || c.closed || c.eof) return false;
        return c.sock.isConnected() && !c.sock.isClosed();
    }

    static void close(int id) {
        Conn c = conns.remove(id);
        if (c == null) return;
        c.closed = true;
        try {
            c.sock.close();
        } catch (IOException ignored) {
        }
    }
}
