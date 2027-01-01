package com.stormwiwormpi.metulas;

import android.content.Context;
import android.content.SharedPreferences;
import android.media.AudioAttributes;
import android.media.AudioFormat;
import android.media.AudioTrack;
import android.media.MediaCodec;
import android.media.MediaFormat;
import android.os.Build;
import android.os.ParcelFileDescriptor;
import android.os.SystemClock;
import android.system.Os;
import android.system.OsConstants;
import android.util.Base64;
import android.view.Surface;

import org.json.JSONObject;

import java.io.BufferedInputStream;
import java.io.ByteArrayInputStream;
import java.io.ByteArrayOutputStream;
import java.io.DataInputStream;
import java.io.EOFException;
import java.io.IOException;
import java.io.OutputStream;
import java.math.BigInteger;
import java.net.InetSocketAddress;
import java.net.ServerSocket;
import java.net.Socket;
import java.nio.ByteBuffer;
import java.nio.charset.StandardCharsets;
import java.security.KeyFactory;
import java.security.KeyPair;
import java.security.KeyPairGenerator;
import java.security.KeyStore;
import java.security.MessageDigest;
import java.security.PrivateKey;
import java.security.SecureRandom;
import java.security.Signature;
import java.security.cert.Certificate;
import java.security.cert.CertificateFactory;
import java.security.spec.ECGenParameterSpec;
import java.security.spec.PKCS8EncodedKeySpec;
import java.text.SimpleDateFormat;
import java.util.Date;
import java.util.Locale;
import java.util.TimeZone;

import javax.net.ssl.KeyManagerFactory;
import javax.net.ssl.SSLContext;
import javax.net.ssl.SSLSocket;
import javax.net.ssl.SSLSocketFactory;

/**
 * The PC's screen without any program on the PC: the headset serves a small page, the PC's own browser shares its screen on it.
 * The browser packs the picture as video, this class unpacks it straight onto the graphics chip. Browsers only allow
 * sharing on an encrypted page, so the headset makes its own certificate (that's why the browser asks once if it's all right).
 * Runs only while a desktop page is open. Picture and sound only: a web page may not move the PC's mouse.
 */
final class WebShare {
    private static final int[] PORTS = {8443, 8444, 47813};
    static final String LIVE = "live:pc";

    volatile boolean connected, linked, seen;   // seen: the page has been opened on a PC; linked: it knows the code; connected: it shares its screen
    volatile int width, height, frames;
    volatile float fps;
    volatile String pcName = "", problem;

    private final Context ctx;
    private final SharedPreferences prefs;
    private final GpuVideo gpu;
    private final Runnable onChange;
    volatile Runnable onShared;                 // the PC just started to share
    private final SecureRandom rng = new SecureRandom();
    private volatile boolean running, paused;
    private volatile ServerSocket server;
    private volatile int port;
    private volatile Link link;
    private SSLSocketFactory tls;
    private int wrong;
    private long waitUntil;

    WebShare(Context c, SharedPreferences prefs, GpuVideo gpu, Runnable onChange) {
        ctx = c.getApplicationContext(); this.prefs = prefs; this.gpu = gpu; this.onChange = onChange;
    }

    // ---- what the menu shows

    /** The address to type, or null without a network. */
    private static String ownAddress() {
        try {
            String other = null;
            for (java.net.NetworkInterface n : java.util.Collections.list(java.net.NetworkInterface.getNetworkInterfaces())) {
                if (!n.isUp() || n.isLoopback()) continue;
                for (java.net.InetAddress a : java.util.Collections.list(n.getInetAddresses())) {
                    if (!(a instanceof java.net.Inet4Address) || a.isLinkLocalAddress()) continue;
                    if (n.getName().startsWith("wlan")) return a.getHostAddress();
                    other = a.getHostAddress();
                }
            }
            return other;
        } catch (Exception e) { return null; }
    }
    String address() { String ip = ownAddress(); return ip == null ? null : "https://" + ip + ":" + (port == 0 ? PORTS[0] : port); }

    synchronized String code() {
        String c = prefs.getString("webshare_code", "");
        if (c.length() != 4) { c = String.format(Locale.ROOT, "%04d", rng.nextInt(10000)); prefs.edit().putString("webshare_code", c).apply(); }
        return c;
    }
    synchronized void newCode() { prefs.edit().remove("webshare_code").apply(); wrong = 0; onChange.run(); }

    // ---- running only while a desktop page is open

    synchronized void start() {
        if (running) return;
        running = true;
        thread(this::acceptLoop, "webshare");
    }

    synchronized void stop() {
        if (!running) return;
        running = false;
        disconnect();
        close(server);
        server = null;
        seen = false;
    }

    int sharpness() { return Math.max(0, Math.min(2, prefs.getInt("pclink_sharp", 1))); }
    /** Pictures per second, 0 while nothing moves on the PC. */
    float rate() { Link l = link; return l == null || SystemClock.uptimeMillis() - l.fpsAt > 2500 ? 0 : fps; }

    void disconnect() { Link l = link; if (l != null) { l.tell("{\"t\":\"bye\"}"); l.shut(); } }

    void setPaused(boolean p) {
        if (paused == p) return;
        paused = p;
        Link l = link;
        if (l != null) { l.tell("{\"t\":\"pause\",\"on\":" + p + "}"); l.audioPause(p); }
    }

    void applySettings() { Link l = link; if (l != null) l.settings(); }

    private static void thread(Runnable r, String name) { Thread t = new Thread(r, name); t.setDaemon(true); t.start(); }
    private static void close(java.io.Closeable c) { try { if (c != null) c.close(); } catch (Exception ignored) { } }

    private void acceptLoop() {
        int at = 0;
        while (running) {
            try (ServerSocket s = new ServerSocket()) {
                s.setReuseAddress(true);
                s.bind(new InetSocketAddress(PORTS[at]));
                if (tls == null) tls = certificate();
                port = PORTS[at];
                problem = null;
                server = s;
                onChange.run();
                while (running) {
                    final Socket k = s.accept();
                    thread(() -> { try { serve(k); } catch (Throwable ignored) { } finally { close(k); } }, "webshare-page");
                }
            } catch (java.net.BindException e) {
                at = (at + 1) % PORTS.length;
                if (at == 0) SystemClock.sleep(1500);
            } catch (Exception e) {
                if (running) { problem = "The page couldn't be started: " + e.getMessage(); onChange.run(); SystemClock.sleep(2500); }
            }
        }
    }

    private void serve(Socket raw) throws Exception {
        raw.setTcpNoDelay(true);
        raw.setSoTimeout(12000);
        // people leave out "https://": a plain request is sent to the encrypted page
        byte[] first = new byte[1];
        try (ParcelFileDescriptor fd = ParcelFileDescriptor.fromSocket(raw)) {
            for (int i = 0; i < 40; i++) {
                int n;
                try { n = Os.recvfrom(fd.getFileDescriptor(), first, 0, 1, OsConstants.MSG_PEEK, null); }
                catch (android.system.ErrnoException e) { if (e.errno != OsConstants.EAGAIN) return; Thread.sleep(50); continue; }
                if (n <= 0) return;
                break;
            }
        }
        if (first[0] != 0x16) {
            String host = request(new DataInputStream(new BufferedInputStream(raw.getInputStream()))).host;
            if (host.isEmpty()) return;
            raw.getOutputStream().write(("HTTP/1.1 302 Found\r\nLocation: https://" + host + "/\r\nContent-Length: 0\r\nConnection: close\r\n\r\n").getBytes(StandardCharsets.US_ASCII));
            return;
        }
        SSLSocket k = (SSLSocket) tls.createSocket(raw, null, raw.getPort(), true);
        k.setUseClientMode(false);
        k.startHandshake();
        DataInputStream in = new DataInputStream(new BufferedInputStream(k.getInputStream(), 1 << 16));
        OutputStream out = k.getOutputStream();
        while (running) {
            Req q;
            try { q = request(in); } catch (EOFException | java.net.SocketTimeoutException e) { return; }
            if (q.key != null && q.path.startsWith("/ws")) { socket(q, raw, in, out); return; }
            if (!q.path.equals("/") && !q.path.startsWith("/?")) { answer(out, "404 Not Found", "text/plain", new byte[0]); continue; }
            if (!seen) { seen = true; onChange.run(); }
            answer(out, "200 OK", "text/html; charset=utf-8", AssetVault.readAsset(ctx, "pc/share.html"));
        }
    }

    private static final class Req { String path = "", host = "", origin = "", key; }

    private static Req request(DataInputStream in) throws IOException {
        Req q = new Req();
        String l = line(in);
        String[] p = l.split(" ");
        if (p.length < 2 || !p[0].equals("GET")) throw new EOFException();
        q.path = p[1];
        for (int i = 0; i < 80 && !(l = line(in)).isEmpty(); i++) {
            int c = l.indexOf(':');
            if (c < 0) continue;
            String v = l.substring(c + 1).trim();
            switch (l.substring(0, c).toLowerCase(Locale.ROOT)) {
                case "host": if (v.matches("[A-Za-z0-9.\\-:\\[\\]]{1,80}")) q.host = v; break;
                case "origin": q.origin = v; break;
                case "sec-websocket-key": q.key = v; break;
                default:
            }
        }
        return q;
    }

    private static String line(DataInputStream in) throws IOException {
        StringBuilder b = new StringBuilder();
        for (int c; (c = in.readUnsignedByte()) != '\n'; ) { if (b.length() > 4000) throw new IOException("too long"); if (c != '\r') b.append((char) c); }
        return b.toString();
    }

    private static void answer(OutputStream out, String st, String type, byte[] b) throws IOException {
        ByteArrayOutputStream o = new ByteArrayOutputStream();
        o.write(("HTTP/1.1 " + st + "\r\nContent-Type: " + type + "\r\nContent-Length: " + b.length + "\r\nCache-Control: no-store\r\nX-Content-Type-Options: nosniff\r\n"
                + "Content-Security-Policy: default-src 'self' 'unsafe-inline' blob: data:; connect-src 'self' wss:; frame-ancestors 'none'\r\n\r\n").getBytes(StandardCharsets.US_ASCII));
        o.write(b);
        out.write(o.toByteArray());
        out.flush();
    }

    // ---- the connection that carries the picture

    private void socket(Req q, Socket raw, DataInputStream in, OutputStream out) throws Exception {
        String accept = Base64.encodeToString(MessageDigest.getInstance("SHA-1").digest((q.key + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11").getBytes(StandardCharsets.US_ASCII)), Base64.NO_WRAP);
        if (!q.origin.equals("https://" + q.host)) { answer(out, "403 Forbidden", "text/plain", new byte[0]); return; }      // only our own page
        out.write(("HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: " + accept + "\r\n\r\n").getBytes(StandardCharsets.US_ASCII));
        out.flush();
        Link l = new Link(raw, in, out);
        String given = q.path.replaceAll("^.*[?&]code=([0-9]{0,8}).*$", "$1");
        String no = null;
        Link old = null;
        synchronized (this) {
            long now = SystemClock.elapsedRealtime();
            if (now < waitUntil) no = "wait";
            else if (!MessageDigest.isEqual(given.getBytes(StandardCharsets.US_ASCII), code().getBytes(StandardCharsets.US_ASCII))) {
                no = "code";
                if (++wrong >= 5) { wrong = 0; waitUntil = now + 30000; }        // guessing four digits takes forever this way
            } else { wrong = 0; old = link; link = l; }         // the newest one wins: the line it had may have died unnoticed
        }
        if (old != null) { old.tell("{\"t\":\"taken\"}"); old.shut(); }
        if (no != null) { l.tell("{\"t\":\"no\",\"why\":\"" + no + "\"}"); Thread.sleep(300); return; }
        raw.setSoTimeout(20000);                                                    // the page sends something every few seconds
        try { l.run(); }
        catch (EOFException | java.net.SocketException | java.net.SocketTimeoutException | javax.net.ssl.SSLException ignored) { }
        finally {
            l.end();
            synchronized (this) { if (link == l) { link = null; connected = linked = false; width = height = 0; } }
            onChange.run();
        }
    }

    private final class Link {
        final Socket sock;
        final DataInputStream in;
        final OutputStream out;
        final Object codecLock = new Object();
        MediaCodec codec;                       // guarded by codecLock
        Surface shownOn;
        String mime = "video/avc";
        int w, h;
        volatile boolean needKey = true, over, asked;
        volatile AudioTrack track;
        int rate, ch;
        long fpsAt = SystemClock.uptimeMillis();
        int fpsN, got;

        Link(Socket s, DataInputStream in, OutputStream out) { sock = s; this.in = in; this.out = out; }

        void shut() { over = true; close(sock); }

        void tell(String json) {
            final byte[] b = json.getBytes(StandardCharsets.UTF_8);
            Runnable r = () -> {
                synchronized (out) {
                    try {
                        ByteArrayOutputStream o = new ByteArrayOutputStream();
                        o.write(0x81);
                        if (b.length < 126) o.write(b.length); else { o.write(126); o.write(b.length >> 8); o.write(b.length); }
                        o.write(b);
                        out.write(o.toByteArray());
                        out.flush();
                    } catch (Exception ignored) { }
                }
            };
            if (android.os.Looper.myLooper() != null) thread(r, "webshare-tell"); else r.run();       // never from the menu's own thread
        }

        void settings() {
            int q = sharpness();
            tell("{\"t\":\"set\",\"w\":" + new int[]{1280, 1920, 2560}[q] + ",\"rate\":" + new int[]{7, 16, 30}[q]
                    + ",\"sound\":" + prefs.getBoolean("pclink_sound", true) + "}");
            tell("{\"t\":\"pause\",\"on\":" + paused + "}");
        }

        void run() throws Exception {
            tell("{\"t\":\"ok\"}");
            settings();
            linked = true;
            onChange.run();
            byte[] m = new byte[0];
            while (!over) {
                int a = in.readUnsignedByte(), b = in.readUnsignedByte(), op = a & 15;
                long n = b & 127;
                if (n == 126) n = in.readUnsignedShort(); else if (n == 127) n = in.readLong();
                if ((b & 128) == 0 || (a & 128) == 0 || n < 0 || n > 24_000_000) throw new EOFException();     // browsers always mask, and we never get pieces
                int key = in.readInt(), len = (int) n;
                if (m.length < len) m = new byte[len + len / 4 + 1024];
                in.readFully(m, 0, len);
                int i = 0;
                ByteBuffer bb = ByteBuffer.wrap(m);
                for (; i + 4 <= len; i += 4) bb.putInt(i, bb.getInt(i) ^ key);
                for (; i < len; i++) m[i] ^= (byte) (key >> (24 - 8 * (i & 3)));
                if (op == 8) return;
                if (op == 1) text(new JSONObject(new String(m, 0, len, StandardCharsets.UTF_8)));
                else if (op == 2 && len > 6) { if (m[0] == 'v') picture(m, len); else if (m[0] == 'a') sound(m, len); }
            }
        }

        private void text(JSONObject o) {
            switch (o.optString("t")) {
                case "video": {
                    String c = o.optString("codec");
                    String mm = c.startsWith("avc") ? "video/avc" : c.startsWith("hev") || c.startsWith("hvc") ? "video/hevc" : c.startsWith("vp09") ? "video/x-vnd.on2.vp9" : c.startsWith("av01") ? "video/av01" : "video/x-vnd.on2.vp8";
                    int nw = o.optInt("w"), nh = o.optInt("h");
                    if (nw < 16 || nh < 16 || nw > 4096 || nh > 4096) return;
                    if (!mm.equals(mime) || nw != w || nh != h) { drop(); mime = mm; w = nw; h = nh; }
                    width = nw; height = nh;
                    name(o);
                    connected = true;
                    onChange.run();
                    break;
                }
                case "sharing": {                       // someone chose a screen on the PC, or the line is back; the picture comes as soon as it can be seen
                    name(o);
                    connected = true;
                    onChange.run();
                    final Runnable r = onShared;
                    if (r != null && !o.optBoolean("again")) r.run();
                    break;
                }
                case "hello": name(o); onChange.run(); break;
                case "audio": rate = o.optInt("rate"); ch = o.optInt("ch"); break;
                case "stop": connected = false; w = h = width = height = 0; drop(); if (asked && gpu.isCurrent(LIVE)) gpu.stop(); onChange.run(); break;
                default:                                    // "still here"
            }
        }

        private void name(JSONObject o) {
            String n = o.optString("name", "PC").replaceAll("\\p{Cntrl}", " ");
            pcName = n.length() > 40 ? n.substring(0, 40) : n;
        }

        // ---- picture

        /** In a paused game the picture goes to a surface of that game, else to Metulas' own. */
        private Surface target() {
            if (OverlayBridgeServer.inGame()) return OverlayBridgeServer.live(w, h);
            if (!gpu.isCurrent(LIVE)) {
                if (gpu.busy()) return null;                 // a film is playing (the boundary's or the powering-off window)
                gpu.live(LIVE, () -> { if (!OverlayBridgeServer.inGame()) drop(); });
                asked = true;
            }
            return gpu.liveSurface();
        }

        /** The decoder needs the film surface; whoever plays a film in between gets it back first. */
        private boolean open() {
            if (paused || w == 0) return false;
            Surface s = target();
            if (s == null || !s.isValid()) return false;
            if (codec != null) {
                if (s != shownOn) { frames = 0; try { codec.setOutputSurface(s); shownOn = s; } catch (Exception e) { drop(); return false; } }
                return true;
            }
            try {
                MediaCodec c = MediaCodec.createDecoderByType(mime);
                MediaFormat f = MediaFormat.createVideoFormat(mime, w, h);
                f.setInteger(MediaFormat.KEY_PRIORITY, 0);
                f.setInteger(MediaFormat.KEY_FRAME_RATE, 60);
                f.setInteger(MediaFormat.KEY_OPERATING_RATE, 60);
                f.setInteger(MediaFormat.KEY_MAX_INPUT_SIZE, Math.max(1 << 20, w * h));
                if (Build.VERSION.SDK_INT >= 30) f.setInteger(MediaFormat.KEY_LOW_LATENCY, 1);
                f.setInteger("vendor.qti-ext-dec-low-latency.enable", 1);
                f.setInteger("vendor.qti-ext-dec-picture-order.enable", 1);
                c.configure(f, s, null, 0);
                c.start();
                codec = c; shownOn = s; needKey = true; frames = 0;
                thread(() -> show(c), "webshare-show");
                return true;
            } catch (Exception e) { problem = "This headset can't show the browser's video."; android.util.Log.w("WebShare", "decoder", e); return false; }
        }

        void drop() {
            MediaCodec c;
            synchronized (codecLock) { c = codec; codec = null; needKey = true; }
            if (c != null) { try { c.stop(); } catch (Exception ignored) { } try { c.release(); } catch (Exception ignored) { } }
        }

        private void picture(byte[] m, int len) {
            boolean key = m[1] != 0;
            got++;
            if ((got & 1) == 0) tell("{\"t\":\"ack\",\"n\":" + got + "}");             // so the page knows how far behind we are
            synchronized (codecLock) {
                if (!open()) { needKey = true; return; }
                if (needKey && !key) {
                    if (got % 20 == 1) tell("{\"t\":\"key\"}");
                    return;
                }
                needKey = false;
                try {
                    int i = codec.dequeueInputBuffer(60000);
                    if (i < 0) { needKey = true; tell("{\"t\":\"key\"}"); return; }
                    ByteBuffer b = codec.getInputBuffer(i);
                    b.clear();
                    int n = Math.min(len - 6, b.capacity());
                    b.put(m, 6, n);
                    codec.queueInputBuffer(i, 0, n, ((long) (ByteBuffer.wrap(m, 2, 4).getInt() & 0xFFFFFFFFL)) * 1000L, key ? MediaCodec.BUFFER_FLAG_KEY_FRAME : 0);
                } catch (Exception e) { android.util.Log.w("WebShare", "picture", e); needKey = true; final MediaCodec c = codec; codec = null; if (c != null) try { c.release(); } catch (Exception ignored) { } tell("{\"t\":\"key\"}"); }
            }
        }

        private void show(MediaCodec c) {
            MediaCodec.BufferInfo b = new MediaCodec.BufferInfo();
            try {
                while (!over) {
                    int i = c.dequeueOutputBuffer(b, 50000);
                    if (i < 0) { if (codec != c) return; continue; }
                    c.releaseOutputBuffer(i, true);
                    frames++;
                    fpsN++;
                    long now = SystemClock.uptimeMillis();
                    if (now - fpsAt >= 1000) { fps = fpsN * 1000f / (now - fpsAt); fpsN = 0; fpsAt = now; }
                    if (frames % 30 == 1) onChange.run();
                }
            } catch (IllegalStateException ignored) { }          // closed meanwhile
        }

        /** Asked by the menu when the page comes back in view: there may be no new picture on the way. */
        void wake() { tell("{\"t\":\"key\"}"); }

        // ---- sound

        private void sound(byte[] m, int len) {
            if (paused || rate < 8000 || rate > 192000 || ch < 1 || ch > 2) return;
            AudioTrack t = track;
            if (t == null || t.getSampleRate() != rate || t.getChannelCount() != ch) {
                if (t != null) t.release();
                int mask = ch == 2 ? AudioFormat.CHANNEL_OUT_STEREO : AudioFormat.CHANNEL_OUT_MONO;
                int min = AudioTrack.getMinBufferSize(rate, mask, AudioFormat.ENCODING_PCM_16BIT);
                track = t = new AudioTrack.Builder()
                        .setAudioAttributes(new AudioAttributes.Builder().setUsage(AudioAttributes.USAGE_MEDIA).setContentType(AudioAttributes.CONTENT_TYPE_MOVIE).build())
                        .setAudioFormat(new AudioFormat.Builder().setSampleRate(rate).setChannelMask(mask).setEncoding(AudioFormat.ENCODING_PCM_16BIT).build())
                        .setBufferSizeInBytes(Math.max(min, rate * ch * 2 / 4)).setTransferMode(AudioTrack.MODE_STREAM).build();
                t.play();
            }
            t.write(m, 2, len - 2 & ~(ch * 2 - 1), AudioTrack.WRITE_NON_BLOCKING);     // what no longer fits is left out, so it can't fall behind
        }

        void audioPause(boolean p) { AudioTrack t = track; if (t != null) try { if (p) { t.pause(); t.flush(); } else t.play(); } catch (Exception ignored) { } }

        void end() {
            over = true;
            drop();
            if (asked && gpu.isCurrent(LIVE)) gpu.stop();
            AudioTrack t = track;
            track = null;
            if (t != null) try { t.pause(); t.flush(); t.release(); } catch (Exception ignored) { }
        }
    }

    /** The menu thread calls this while the screen is drawn; true when there is a picture to show. */
    boolean showing() {
        Link l = link;
        if (l == null) return false;
        if (OverlayBridgeServer.inGame()) { if (frames > 0 && l.shownOn != null && l.shownOn == OverlayBridgeServer.liveNow()) return true; }
        else if (gpu.isCurrent(LIVE) && gpu.visible()) return true;
        long now = SystemClock.uptimeMillis();
        if (!paused && now - woke > 700) { woke = now; l.wake(); }
        return false;
    }
    private long woke;

    // ---- the headset's own certificate

    private SSLSocketFactory certificate() throws Exception {
        PrivateKey k;
        Certificate c;
        String sk = prefs.getString("webshare_key", ""), sc = prefs.getString("webshare_cert", "");
        CertificateFactory cf = CertificateFactory.getInstance("X.509");
        if (sk.isEmpty() || sc.isEmpty()) {
            KeyPairGenerator g = KeyPairGenerator.getInstance("EC");
            g.initialize(new ECGenParameterSpec("secp256r1"), rng);
            KeyPair p = g.generateKeyPair();
            byte[] der = selfSigned(p);
            k = p.getPrivate();
            c = cf.generateCertificate(new ByteArrayInputStream(der));
            prefs.edit().putString("webshare_key", Base64.encodeToString(k.getEncoded(), Base64.NO_WRAP)).putString("webshare_cert", Base64.encodeToString(der, Base64.NO_WRAP)).apply();
        } else {
            k = KeyFactory.getInstance("EC").generatePrivate(new PKCS8EncodedKeySpec(Base64.decode(sk, Base64.NO_WRAP)));
            c = cf.generateCertificate(new ByteArrayInputStream(Base64.decode(sc, Base64.NO_WRAP)));
        }
        KeyStore s = KeyStore.getInstance(KeyStore.getDefaultType());
        s.load(null, null);
        s.setKeyEntry("metulas", k, new char[0], new Certificate[]{c});
        KeyManagerFactory f = KeyManagerFactory.getInstance(KeyManagerFactory.getDefaultAlgorithm());
        f.init(s, new char[0]);
        SSLContext x = SSLContext.getInstance("TLS");
        x.init(f.getKeyManagers(), null, null);
        return x.getSocketFactory();
    }

    private static byte[] der(int tag, byte[]... parts) {
        ByteArrayOutputStream b = new ByteArrayOutputStream();
        for (byte[] p : parts) b.write(p, 0, p.length);
        byte[] v = b.toByteArray();
        ByteArrayOutputStream o = new ByteArrayOutputStream();
        o.write(tag);
        if (v.length < 128) o.write(v.length);
        else if (v.length < 256) { o.write(0x81); o.write(v.length); }
        else { o.write(0x82); o.write(v.length >> 8); o.write(v.length); }
        o.write(v, 0, v.length);
        return o.toByteArray();
    }

    private byte[] selfSigned(KeyPair p) throws Exception {
        final int SEQ = 0x30, SET = 0x31, OID = 6;
        byte[] alg = der(SEQ, der(OID, new byte[]{0x2A, (byte) 0x86, 0x48, (byte) 0xCE, 0x3D, 4, 3, 2}));                       // ecdsa-with-SHA256
        byte[] name = der(SEQ, der(SET, der(SEQ, der(OID, new byte[]{0x55, 4, 3}), der(0x0C, "Metulas headset".getBytes(StandardCharsets.UTF_8)))));
        SimpleDateFormat f = new SimpleDateFormat("yyMMddHHmmss'Z'", Locale.ROOT);
        f.setTimeZone(TimeZone.getTimeZone("UTC"));
        long now = System.currentTimeMillis(), day = 86400000L;
        byte[] time = der(SEQ, der(0x17, f.format(new Date(now - 2 * day)).getBytes(StandardCharsets.US_ASCII)), der(0x17, f.format(new Date(now + 3650 * day)).getBytes(StandardCharsets.US_ASCII)));
        byte[] san = der(SEQ, der(OID, new byte[]{0x55, 0x1D, 0x11}), der(4, der(SEQ, der(0x82, "metulas.local".getBytes(StandardCharsets.US_ASCII)))));
        byte[] tbs = der(SEQ, der(0xA0, der(2, new byte[]{2})), der(2, new BigInteger(120, rng).add(BigInteger.ONE).toByteArray()), alg, name, time, name, p.getPublic().getEncoded(), der(0xA3, der(SEQ, san)));
        Signature s = Signature.getInstance("SHA256withECDSA");
        s.initSign(p.getPrivate());
        s.update(tbs);
        return der(SEQ, tbs, alg, der(3, new byte[]{0}, s.sign()));
    }
}
