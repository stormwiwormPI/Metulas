package com.stormwiwormpi.metulas;

import android.content.Context;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.os.SystemClock;
import android.util.Log;

import java.io.ByteArrayOutputStream;
import java.io.DataInputStream;
import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.net.InetAddress;
import java.net.ServerSocket;
import java.net.Socket;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.charset.StandardCharsets;
import java.util.Arrays;

/**
 * High-speed loopback IPC bridge (127.0.0.1:44041) between Metulas's real Shell and the in-game
 * 3D Menu + Controller + Hands shims (OpenXR libopenxr_loader.so AND legacy 32/64-bit VrApi libvrapi.so).
 *
 * Uses a dedicated non-blocking 72Hz TX thread + row-diff + 32-bit RLE compression (type 16) so
 * panel updates shrink from ~5.76 MB to ~5-90 KB (< 0.5 ms over loopback) and Shell animations run
 * at full 60-90 FPS with zero pointer input stalls.
 */
final class OverlayBridgeServer {
    private static final int PORT = 44041;
    private static final long AUTH_SECRET = 0x5A3F91C7B2E48D19L;
    private static final Object LOCK = new Object();
    private static volatile boolean running = false;
    private static volatile boolean clientConnected = false;
    private static volatile String activeShimPkg = null;
    private static volatile boolean shimMenuOpen = false;
    private static volatile Socket activeSocket = null;
    private static volatile boolean forceFullSync = false;
    private static volatile boolean silentV1NextPhoto = false;
    private static volatile java.util.concurrent.CountDownLatch v1PhotoLatch = null;
    private static final Object SEND_LOCK = new Object();
    private static Thread acceptThread;

    private static final String[][] CTRL_ASSETS = {
            {"controllers/controllers.bin",      "controllers/controller_l.png",      "controllers/controller_r.png"},
            {"controllers/controllers_q1.bin",   "controllers/controller_q1.png",     null},
            {"controllers/controllers_q3.bin",   "controllers/controller_q3_l.png",   "controllers/controller_q3_r.png"},
            {"controllers/controllers_qpro.bin", "controllers/controller_qpro_l.png", "controllers/controller_qpro_r.png"},
            {"controllers/controllers_cv1.bin",  "controllers/controller_cv1_l.png",  "controllers/controller_cv1_r.png"},
            {"controllers/controllers_go.bin",   "controllers/controller_go.png",     null},
            {"controllers/controllers_steam.bin","controllers/controller_steam_l.png","controllers/controller_steam_r.png"},
            {"controllers/controllers_frame.bin","controllers/controller_frame_l.png","controllers/controller_frame_r.png"},
    };

    static boolean isShimActive() { return clientConnected; }
    static boolean isShimMenuOpen() { return clientConnected && shimMenuOpen; }
    static String activePackage() { return activeShimPkg; }

    static void ensureStarted() {
        synchronized (LOCK) {
            if (running && acceptThread != null && acceptThread.isAlive()) return;
            setShimActivePkg(null);
            running = true;
            acceptThread = new Thread(OverlayBridgeServer::acceptLoop, "metulas-xr-bridge");
            acceptThread.setDaemon(true);
            acceptThread.start();
        }
    }

    static void closeInGameMenu() {
        shimMenuOpen = false;
        Shell sh = Shell.instance;
        if (sh != null) {
            sh.post(() -> sh.onShimMenuToggle(false, activeShimPkg));
            sendState(sh, false);
        }
    }

    /** Lets the game in front start an app, because Metulas itself lies in the background. */
    static void startFromGame(android.content.Intent i) { sendPacket(22, i.toUri(android.content.Intent.URI_INTENT_SCHEME).getBytes(StandardCharsets.UTF_8)); }

    static void quitInGameApp() {
        shimMenuOpen = false;
        sendPacket(12, new byte[0]);
    }

    private static long computeAuthToken(long nonce) {
        long x = nonce ^ AUTH_SECRET;
        x ^= (x >>> 33);
        x *= 0xff51afd7ed558ccdL;
        x ^= (x >>> 33);
        x *= 0xc4ceb9fe1a85ec53L;
        x ^= (x >>> 33);
        return x;
    }

    private static void setShimActivePkg(String pkg) {
        try {
            Shell sh = Shell.instance;
            if (sh == null || sh.act == null) return;
            File f = new File(sh.act.getFilesDir(), "shim_active");
            if (pkg != null && !pkg.isEmpty()) {
                try (FileOutputStream fo = new FileOutputStream(f)) { fo.write(pkg.getBytes(StandardCharsets.UTF_8)); }
            } else {
                f.delete();
            }
        } catch (Throwable ignored) { }
    }

    private static void acceptLoop() {
        ServerSocket ss = null;
        while (running) {
            try {
                if (ss == null || ss.isClosed()) {
                    ss = new ServerSocket(PORT, 4, InetAddress.getByName("127.0.0.1"));
                    ss.setReuseAddress(true);
                    Log.w("Metulas", "OverlayBridgeServer listening on 127.0.0.1:" + PORT);
                }
                Socket sock = ss.accept();
                sock.setTcpNoDelay(true);
                try { sock.setSendBufferSize(2 * 1024 * 1024); } catch (Throwable ignored) { }
                try { sock.setReceiveBufferSize(2 * 1024 * 1024); } catch (Throwable ignored) { }
                Thread t = new Thread(() -> handleClient(sock), "metulas-xr-client");         // one for each game: one that waits in the background must not keep the line busy
                t.setDaemon(true);
                t.start();
            } catch (Throwable e) {
                try { if (ss != null) ss.close(); } catch (Throwable ignored) { }
                ss = null;
                try { Thread.sleep(1000); } catch (InterruptedException ie) { return; }
            }
        }
        try { if (ss != null) ss.close(); } catch (Throwable ignored) { }
    }

    private static final Object LINE = new Object();
    /** The game in front has the line. A game that waits in the background gets it when it comes back, or when the other one is gone. */
    private static boolean takeLine(Socket sock, String pkg) throws InterruptedException {
        synchronized (LINE) {
            while (running && !sock.isClosed()) {
                Socket now = activeSocket;
                Shell sh = Shell.instance;
                String front = sh == null ? null : sh.launchedPkg();
                if (now == null || now.isClosed() || pkg.equals(activeShimPkg) || !pkg.isEmpty() && pkg.equals(front) || front == null || !front.equals(activeShimPkg)) {
                    activeSocket = sock;
                    if (now != null && now != sock) try { now.close(); } catch (Throwable ignored) { }
                    return true;
                }
                LINE.wait(400);
            }
        }
        return false;
    }

    /** Games in the background. They hold a line that is only there to tell them that they were closed. */
    private static final java.util.Map<String, Socket> AWAY = new java.util.concurrent.ConcurrentHashMap<>();
    private static void waitsAway(Socket sock, String pkg, long nonce) throws java.io.IOException {
        try {
            byte[] ok = new byte[13];
            ByteBuffer.wrap(ok).order(ByteOrder.LITTLE_ENDIAN).put((byte) 9).putInt(8).putLong(computeAuthToken(nonce));
            sock.getOutputStream().write(ok);
            AWAY.put(pkg, sock);
            while (sock.getInputStream().read() >= 0) { }
        } finally { AWAY.remove(pkg, sock); try { sock.close(); } catch (Throwable ignored) { } }
    }
    /** Closes a game that has our library in it, wherever it is. Off the main thread. */
    static void closeGame(String pkg) {
        for (int i = 0; i < 6; i++) {           // the way into the background takes the game a moment
            Socket s = AWAY.get(pkg);
            if (s != null) { try { s.getOutputStream().write(new byte[]{12, 0, 0, 0, 0}); } catch (Throwable ignored) { } return; }
            if (i > 1 && pkg.equals(activeShimPkg)) break;          // Unity stands still in the background and keeps the line it had
            try { Thread.sleep(300); } catch (InterruptedException e) { return; }
        }
        if (pkg.equals(activeShimPkg)) sendPacket(12, new byte[0]);
    }

    // ---- Valve's page in a game on a headset. The game makes a surface that its compositor shows and brings it to WindowLink; the ticket says that we asked.
    private static final java.security.SecureRandom RND = new java.security.SecureRandom();
    private static volatile long steamAsked;
    private static long steamUntil;
    private static void askSurface(Shell sh) {
        final String pkg = activeShimPkg;
        if (pkg == null || pkg.isEmpty()) return;
        long t; do t = RND.nextLong(); while (t == 0);
        steamAsked = t;
        // a game that isn't inside Metulas can't see Metulas' provider until it is told about it
        try { sh.act.grantUriPermission(pkg, android.net.Uri.parse("content://com.stormwiwormpi.metulas.windows/steam"), android.content.Intent.FLAG_GRANT_READ_URI_PERMISSION); } catch (Throwable e) { Log.w("Metulas", "steam: " + e); }
        sendPacket(32, ByteBuffer.allocate(16).order(ByteOrder.LITTLE_ENDIAN).putLong(t).putInt(SteamUi.PX_W).putInt(SteamUi.PX_H).array());
    }
    /** From WindowLink: the surface of the game that we asked. */
    static boolean steamSurface(long ticket, android.view.Surface s) {
        final Shell sh = Shell.instance;
        if (ticket != 0 && ticket == liveAsked && s != null && s.isValid()) { liveSurf = s; Log.i("Metulas", "live: the game has a surface"); return true; }
        if (ticket == 0 || ticket != steamAsked || s == null || !s.isValid() || sh == null || sh.steamUi == null) return false;
        sh.steamUi.game(s, shimMenuOpen);
        Log.i("Metulas", "steam: the game has a surface");
        return true;
    }
    // ---- a live picture (the PC's screen) in a window of the menu in a game: a second surface of the game, shown behind a hole in that window
    private static volatile long liveAsked, liveSince;
    private static volatile android.view.Surface liveSurf;
    private static volatile int liveW, liveH, livePanel = -1;
    private static volatile android.graphics.RectF liveRect;
    /** The menu is open in a game: that game draws it, not Metulas. */
    static boolean inGame() { return clientConnected && shimMenuOpen && activeShimPkg != null; }
    /** The game's surface for a picture of this size, or null while it is still being made. */
    static synchronized android.view.Surface live(int w, int h) {
        final Shell sh = Shell.instance;
        final String pkg = activeShimPkg;
        if (pkg == null || sh == null || w < 16 || h < 16) return null;
        if (liveAsked == 0 || w != liveW || h != liveH) {
            liveSurf = null; liveW = w; liveH = h;
            long t; do t = RND.nextLong(); while (t == 0);
            try { sh.act.grantUriPermission(pkg, android.net.Uri.parse("content://com.stormwiwormpi.metulas.windows/steam"), android.content.Intent.FLAG_GRANT_READ_URI_PERMISSION); } catch (Throwable ignored) { }
            liveSince = SystemClock.uptimeMillis();
            liveAsked = t;
        }
        return liveSurf;
    }
    static android.view.Surface liveNow() { return liveSurf; }
    /** The game was asked and never answered: its graphics can't do it. */
    static boolean liveRefused() { return inGame() && liveAsked != 0 && liveSurf == null && SystemClock.uptimeMillis() - liveSince > 5000; }
    /** Where the picture stands in a window (0..1 of its whole picture), or -1 for nowhere. */
    static void livePlace(int panel, android.graphics.RectF r) { liveRect = r; livePanel = r == null ? -1 : panel; }
    private static byte[] livePacket() {
        final android.graphics.RectF r = liveRect;
        final int p = r == null ? -1 : livePanel;
        final ByteBuffer b = ByteBuffer.allocate(36).order(ByteOrder.LITTLE_ENDIAN).putLong(liveAsked).putInt(liveW).putInt(liveH).putInt(p);
        if (r != null) b.putFloat(r.left).putFloat(r.top).putFloat(r.right).putFloat(r.bottom);
        return b.array();
    }
    private static void liveEnd() { liveAsked = 0; liveSurf = null; liveW = liveH = 0; livePlace(-1, null); }

    // ---- photos and videos in a game: the game paints the menu into them, and needs Valve's page and the PC's screen for that
    private static final java.util.concurrent.atomic.AtomicInteger copying = new java.util.concurrent.atomic.AtomicInteger();
    private static volatile long copiedAt;
    private static void picture(int kind, android.graphics.Bitmap b) {
        if (b == null) return;
        final ByteBuffer p = ByteBuffer.allocate(12 + b.getByteCount()).order(ByteOrder.LITTLE_ENDIAN).putInt(kind).putInt(b.getWidth()).putInt(b.getHeight());
        b.copyPixelsToBuffer(p);
        sendPacket(34, p.array());
    }
    /** Sends both as they are now, then calls done. */
    private static void pictures(Shell sh, int part, Runnable done) {
        final SteamUi ui = sh.steamInGames();
        final android.view.Surface film = livePanel >= 0 ? liveSurf : null;
        final Runnable second = () -> {
            if (film == null || !film.isValid()) { done.run(); return; }
            SteamUi.copy(null, film, Math.max(2, liveW / part), Math.max(2, liveH / part), b -> { picture(1, b); done.run(); });
        };
        if (ui == null) second.run(); else ui.copy(part, b -> { picture(0, b); second.run(); });
    }
    /** A photo of the game: first what it can't see itself, then the picture is taken. */
    static void photo(Shell sh, Runnable take) {
        if (!shimMenuOpen) { take.run(); return; }
        final java.util.concurrent.atomic.AtomicBoolean once = new java.util.concurrent.atomic.AtomicBoolean();
        final Runnable t = () -> { if (once.compareAndSet(false, true)) take.run(); };
        sh.act.getWindow().getDecorView().postDelayed(t, 1500);         // whatever happens, there is a photo
        pictures(sh, 2, t);
    }
    /** Twelve times a second while a video is made or the view is shared. */
    private static void film(Shell sh, long now) {
        if (now - copiedAt < 80 || !copying.compareAndSet(0, 1)) return;
        copiedAt = now;
        pictures(sh, 3, () -> copying.set(0));
    }

    static void steamGrab(float[] f) {
        final ByteBuffer b = ByteBuffer.allocate(56).order(ByteOrder.LITTLE_ENDIAN);
        for (int i = 0; i < 14; i++) b.putFloat(f[i]);
        sendPacket(31, b.array());
    }

    private static void handleClient(Socket sock) {
        final byte[] hello;
        final String from;
        try {               // [type 1][length] [u64 nonce][utf8 pkg]
            sock.setSoTimeout(5000);
            DataInputStream first = new DataInputStream(sock.getInputStream());
            byte[] h = new byte[5];
            first.readFully(h);
            int n = ByteBuffer.wrap(h, 1, 4).order(ByteOrder.LITTLE_ENDIAN).getInt();
            if (h[0] != 1 && h[0] != 20 || n < 0 || n > 4096) throw new java.io.IOException("hello");
            hello = new byte[n];
            first.readFully(hello);
            sock.setSoTimeout(0);
            String p = n > 8 ? new String(hello, 8, n - 8, StandardCharsets.UTF_8).trim() : "";
            from = p.indexOf(':') > 0 ? p.substring(0, p.indexOf(':')) : p;
            if (h[0] == 20) { if (n > 8) waitsAway(sock, from, ByteBuffer.wrap(hello, 0, 8).order(ByteOrder.LITTLE_ENDIAN).getLong()); return; }
            if (!takeLine(sock, from)) return;
        } catch (Throwable e) { try { sock.close(); } catch (Throwable ignored) { } return; }
        clientConnected = true;
        steamAsked = 0;
        copying.set(0);
        shimMenuOpen = false;
        activeShimPkg = null;
        liveEnd();
        forceFullSync = true;

        final boolean[] txAlive = {true};
        final int[] lastSentCtrlModel = {-1};
        final int[] lastSentMenuVer = {-1};
        final int[][] shadowPx = new int[Shell.NP][];
        final int[] shadowH = new int[Shell.NP];

        // Dedicated high-speed TX & Shell-animation pump thread (atomic per-panel int[] RLE -> zero tearing/lag!)
        Thread txThread = new Thread(() -> {
            android.os.Process.setThreadPriority(android.os.Process.THREAD_PRIORITY_DISPLAY);
            long lastTickMs = SystemClock.uptimeMillis();
            long lastStateMs = 0L;
            int lastCapFlags = -1;
            byte[] lastLive = new byte[0];
            int maxPx = Shell.PW[Shell.P_MAIN] * Shell.PH[Shell.P_MAIN];
            byte[] pktBuf = new byte[9 + maxPx * 4];
            int[] dirtyRows = new int[Shell.NP * 2];
            while (txAlive[0] && running && !sock.isClosed()) {
                try {
                    Shell sh = Shell.instance;
                    if (sh == null) { Thread.sleep(16); continue; }
                    long now = SystemClock.uptimeMillis();
                    boolean menuNow = shimMenuOpen;
                    boolean counting = sh.hasPendingCountdown();
                    int capFlags = sh.currentShimCaptureFlags();

                    if (menuNow || counting) {
                        float dt = Math.max(0.004f, Math.min(0.05f, (now - lastTickMs) * 0.001f));
                        lastTickMs = now;
                        sh.renderFrame(dt, 0f);
                    } else {
                        lastTickMs = now;
                    }

                    final SteamUi steam = sh.steamInGames();
                    if (steam == null) steamAsked = 0;
                    else {
                        if (steamAsked == 0) askSurface(sh);
                        if (menuNow) steamUntil = now + 600;            // closing it, the page fades out
                        final byte[] places = now < steamUntil ? steam.gameLayers(forceFullSync) : null;
                        if (places != null) sendPacket(30, places);
                    }

                    if (liveAsked != 0) {
                        final byte[] lp = livePacket();
                        if (!java.util.Arrays.equals(lp, lastLive)) { lastLive = lp; sendPacket(33, lp); }
                    }

                    if (menuNow && (capFlags & 3) != 0 && (steam != null || livePanel >= 0)) film(sh, now);

                    if (sh.consumeShimPhotoRequest()) {
                        sendPacket(17, new byte[0]);
                    }

                    if (!menuNow) {
                        if (capFlags != lastCapFlags || now - lastStateMs >= 160) {
                            lastCapFlags = capFlags;
                            lastStateMs = now;
                            sendState(sh, false);
                        }
                        Thread.sleep(counting ? 16 : 30);
                        continue;
                    }

                    boolean full = forceFullSync;
                    if (full) {
                        forceFullSync = false;
                        for (int i = 0; i < Shell.NP; i++) shadowH[i] = 0;
                    }

                    int cm = sh.currentCtrlModel();
                    if (cm != lastSentCtrlModel[0]) {
                        sendControllerModel(sh.act, cm);
                        lastSentCtrlModel[0] = cm;
                    }

                    int mv = sh.layoutMenuVer();
                    if (mv != lastSentMenuVer[0]) {
                        lastSentMenuVer[0] = mv;
                        full = true;
                    }
                    if (full || capFlags != lastCapFlags || now - lastStateMs >= 14) {
                        lastCapFlags = capFlags;
                        lastStateMs = now;
                        sendState(sh, true);
                    }

                    pktBuf = pushPanelsAtomic(sh, shadowPx, shadowH, pktBuf, dirtyRows, full);

                    long elapsed = SystemClock.uptimeMillis() - now;
                    long sleepMs = 8L - elapsed;
                    if (sleepMs > 0) Thread.sleep(sleepMs);
                } catch (InterruptedException ie) {
                    break;
                } catch (Throwable ignored) {
                    try { Thread.sleep(16); } catch (InterruptedException ie) { break; }
                }
            }
        }, "metulas-bridge-tx");
        txThread.setDaemon(true);
        txThread.start();

        try {
            DataInputStream in = new DataInputStream(sock.getInputStream());
            byte[] hdr = new byte[5];
            boolean greeted = false;
            while (running && !sock.isClosed()) {
                int type, len;
                byte[] body;
                if (!greeted) { greeted = true; type = 1; body = hello; len = hello.length; }
                else {
                    in.readFully(hdr);
                    type = hdr[0] & 0xFF;
                    len = ByteBuffer.wrap(hdr, 1, 4).order(ByteOrder.LITTLE_ENDIAN).getInt();
                    if (len < 0 || len > 8 * 1024 * 1024) break;
                    body = len > 0 ? new byte[len] : new byte[0];
                    if (len > 0) in.readFully(body);
                }

                Shell sh = Shell.instance;
                if (type == 1) { // HELLO ([u64 nonce][utf8 pkg])
                    long nonce = 0L;
                    int nameOff = 0;
                    if (len >= 8) {
                        nonce = ByteBuffer.wrap(body, 0, 8).order(ByteOrder.LITTLE_ENDIAN).getLong();
                        nameOff = 8;
                    }
                    byte[] authPay = new byte[8];
                    ByteBuffer.wrap(authPay).order(ByteOrder.LITTLE_ENDIAN).putLong(0, computeAuthToken(nonce));
                    sendPacket(9, authPay);

                    String pkg = new String(body, nameOff, Math.max(0, len - nameOff), StandardCharsets.UTF_8).trim();
                    int colon = pkg.indexOf(':');
                    if (colon > 0) pkg = pkg.substring(0, colon);
                    activeShimPkg = pkg;
                    setShimActivePkg(pkg);
                    Log.w("Metulas", "OverlayBridgeServer: game with the menu connected -> " + pkg);
                    if (sh != null) {
                        final String fp = pkg;
                        sh.post(() -> sh.onShimConnected(fp));
                        int cm = sh.currentCtrlModel();
                        sendControllerModel(sh.act, cm);
                        lastSentCtrlModel[0] = cm;
                        sendHandPoses(sh.act);
                    }
                } else if (type == 2 && len >= 1) { // MENU_TOGGLE (0=close, 1=open in-game, 2=v1 return to Home paused card!)
                    int opCode = body[0] & 0xFF;
                    if (opCode == 2) {
                        shimMenuOpen = false;
                        final String fp = activeShimPkg;
                        Log.w("Metulas", "OverlayBridgeServer: v1 pause -> Home (" + fp + ")");
                        if (sh != null) {
                            if (fp != null && !fp.isEmpty() && sh.act != null) ReturnService.setInGame(sh.act, fp);
                            sh.post(() -> sh.onV1PauseToHome(fp));
                        }
                    } else {
                        boolean open = opCode != 0;
                        shimMenuOpen = open;            // first of all: until then the other thread keeps telling the game the opposite
                        Log.w("Metulas", "OverlayBridgeServer: in-game 3D menu -> " + (open ? "OPEN" : "CLOSED"));
                        if (sh != null) {
                            final String fp = activeShimPkg;
                            final java.util.concurrent.CountDownLatch latch = new java.util.concurrent.CountDownLatch(1);
                            sh.post(() -> {
                                try {
                                    sh.onShimMenuToggle(open, fp);
                                    sh.stateOut = sh.frame(0.016f);
                                    sh.solidOut = sh.solidRects();
                                } finally {
                                    latch.countDown();
                                }
                            });
                            try { latch.await(200, java.util.concurrent.TimeUnit.MILLISECONDS); } catch (InterruptedException ignored) { }
                            sendState(sh, shimMenuOpen);
                            if (open) forceFullSync = true;
                        }
                    }
                } else if (type == 3 && len >= 21) { // POINTER (non-blocking!)
                    ByteBuffer bb = ByteBuffer.wrap(body).order(ByteOrder.LITTLE_ENDIAN);
                    int panel = bb.getInt(0);
                    float px = bb.getFloat(4);
                    float py = bb.getFloat(8);
                    boolean trig = body[12] != 0;
                    float scroll = bb.getFloat(13);
                    if (sh != null && shimMenuOpen) {
                        int pr = sh.renderPointer(panel, px, py, trig, scroll);
                        if (pr != 0) {
                            byte[] fb = new byte[8];
                            ByteBuffer fbb = ByteBuffer.wrap(fb).order(ByteOrder.LITTLE_ENDIAN);
                            fbb.putInt(0, pr);
                            fbb.putFloat(4, sh.currentHaptics());
                            sendPacket(14, fb);
                        }
                    }
                } else if (type == 18 && len >= 18) { // the sticks, A and X, the hand that points
                    ByteBuffer bb = ByteBuffer.wrap(body).order(ByteOrder.LITTLE_ENDIAN);
                    if (sh != null) sh.nav.sticks(bb.getFloat(0), bb.getFloat(4), bb.getFloat(8), bb.getFloat(12), body[16], body[17]);
                } else if (type == 30) { // the head and the hands, for Valve's page
                    final SteamUi ui = sh == null ? null : sh.steamUi;
                    if (ui != null) ui.gamePose(ByteBuffer.wrap(body).order(ByteOrder.LITTLE_ENDIAN));
                } else if (type == 4) { // BACK
                    if (sh != null && shimMenuOpen) sh.post(sh::back);
                } else if (type == 5) { // BYE
                    break;
                } else if (type == 7 && len >= 8) { // SWAP_WINDOWS
                    ByteBuffer bb = ByteBuffer.wrap(body).order(ByteOrder.LITTLE_ENDIAN);
                    int pA = bb.getInt(0), pB = bb.getInt(4);
                    if (sh != null) {
                        sh.post(() -> sh.swapWindows(pA, pB));
                        forceFullSync = true;
                    }
                } else if (type == 20 && len >= 5) { // CAPTURE_FRAME ([u8 mask:1=share,2=rec,4=photo,8=v1_silent_pause_shot][u16 w][u16 h][RGBA])
                    int mask = body[0] & 0xFF;
                    int cw = (body[1] & 0xFF) | ((body[2] & 0xFF) << 8);
                    int ch = (body[3] & 0xFF) | ((body[4] & 0xFF) << 8);
                    int need = cw * ch * 4;
                    if (sh != null && cw > 0 && ch > 0 && len >= 5 + need) {
                        byte[] rgba = new byte[need];
                        System.arraycopy(body, 5, rgba, 0, need);
                        if ((mask & 8) != 0) sh.onV1PauseShot(activeShimPkg, rgba, cw, ch);
                        if ((mask & 4) != 0) {
                            if (silentV1NextPhoto) {
                                silentV1NextPhoto = false;
                                sh.onV1PauseShot(activeShimPkg, rgba, cw, ch);
                                java.util.concurrent.CountDownLatch l = v1PhotoLatch;
                                if (l != null) l.countDown();
                            } else {
                                sh.onPhoto(rgba, cw, ch);
                            }
                        }
                        if ((mask & 1) != 0) sh.onShareFrame(rgba, cw, ch);
                        if ((mask & 2) != 0) sh.onShimVideoFrame(rgba, cw, ch);
                    }
                }
            }
        } catch (Throwable ignored) {
        } finally {
            txAlive[0] = false;
            txThread.interrupt();
            final boolean mine;
            synchronized (LINE) { mine = activeSocket == sock; if (mine) activeSocket = null; }
            if (mine) {
                clientConnected = false;
                shimMenuOpen = false;
                activeShimPkg = null;
                setShimActivePkg(null);
                liveEnd();
                Shell shEnd = Shell.instance;
                if (shEnd != null && shEnd.steamUi != null) shEnd.steamUi.game(null, false);
                if (shEnd != null) shEnd.post(shEnd::onShimDisconnected);
            }
            synchronized (LINE) { LINE.notifyAll(); }
            try { sock.close(); } catch (Throwable ignored) { }
            Log.w("Metulas", "OverlayBridgeServer: game with the menu disconnected");
        }
    }

    private static void sendState(Shell sh, boolean menuOpen) {
        float[] st = sh.stateOut;
        float dockA  = (st != null && st.length > 3)  ? st[3]  : (menuOpen ? 1f : 0f);
        float mainA  = (st != null && st.length > 4)  ? st[4]  : (menuOpen ? 1f : 0f);
        float keyA   = (st != null && st.length > 7)  ? st[7]  : 0f;
        float leftA  = (st != null && st.length > 11) ? st[11] : 0f;
        float rightA = (st != null && st.length > 12) ? st[12] : 0f;
        float toastA = (st != null && st.length > 25) ? st[25] : 0f;
        int cm = sh.currentCtrlModel();
        boolean fv = sh.currentFullView();
        float[] solid = sh.currentSolidRects();
        int solidCount = Shell.NP * 16;

        byte[] payload = new byte[92 + solidCount * 4];
        ByteBuffer bb = ByteBuffer.wrap(payload).order(ByteOrder.LITTLE_ENDIAN);
        bb.put(0, (byte) (menuOpen ? 1 : 0));
        bb.put(1, (byte) cm);
        bb.putFloat(2, dockA);
        bb.putFloat(6, mainA);
        bb.putFloat(10, leftA);
        bb.putFloat(14, rightA);
        bb.putFloat(18, keyA);
        bb.putFloat(22, toastA);
        bb.putFloat(26, sh.slotUsedW(0));
        bb.putFloat(30, sh.slotUsedH(0));
        bb.putFloat(34, sh.slotUsedW(1));
        bb.putFloat(38, sh.slotUsedH(1));
        bb.putFloat(42, sh.slotUsedW(2));
        bb.putFloat(46, sh.slotUsedH(2));
        bb.putFloat(50, sh.currentHaptics());
        bb.put(54, (byte) ((fv ? 1 : 0) | ((sh.shimMenuVer() & 7) << 1)));
        bb.put(55, (byte) sh.currentShimCaptureFlags());
        if (solid != null && solid.length >= solidCount) {
            for (int i = 0; i < solidCount; i++) bb.putFloat(56 + i * 4, solid[i]);
        }
        String pkg = activeShimPkg;
        int ex = 56 + solidCount * 4;
        bb.putFloat(ex + 0, sh.effectiveWorldScaleFor(pkg));
        bb.putFloat(ex + 4, sh.effectiveFovScaleFor(pkg));
        bb.putFloat(ex + 8, sh.effectiveResScaleFor(pkg));
        // v20 Extended Display / Comfort / Capture state (Night Display, Color Filter, Refresh Hz, Recenter, Height, Video Flags, Brightness Dim, Cap Eye)
        int dispBits = (sh.shimNightDisplay() ? 1 : 0)
                | ((sh.shimColorFilter() & 7) << 1)
                | ((sh.shimCapEye() & 1) << 4)
                | ((sh.shimVideoFlagsFor(pkg) & 0xFF) << 8);
        bb.putInt(ex + 12, dispBits);
        bb.putFloat(ex + 16, sh.shimRefreshHz(pkg));
        bb.putInt(ex + 20, sh.shimRecenterSeq());
        bb.putFloat(ex + 24, sh.shimHeightOfs());
        bb.putFloat(ex + 28, sh.shimBrightnessDim());
        sendPacket(10, payload);
    }

    /**
     * Atomic zero-tear 90Hz panel uploader:
     * - Consumes Shell's exact dirty row mask (0 work for unchanged panels!)
     * - Trims exact changed top/bottom rows against shadowPx (never skips rows, never tears mid-panel!)
     * - Encodes the ENTIRE dirty band into ONE atomic RLE packet (type 16), shrinking 9.8MB -> ~80-350KB. That is native code: in Java
     *   it took seconds the first time the menu opened in a game, before Android had compiled it.
     *   with automatic raw fallback (type 11) so the VR render thread NEVER sees halved or half-updated textures!
     */
    private static byte[] pushPanelsAtomic(Shell sh, int[][] shadowPx, int[] shadowH,
                                           byte[] pktBuf, int[] dirtyRows, boolean forceAll) {
        int dirtyMask = sh.takeShimUploads(dirtyRows);
        if (!forceAll && dirtyMask == 0) return pktBuf;

        float[] st = sh.stateOut;
        int[] panels = {Shell.P_DOCK, Shell.P_MAIN, Shell.P_KEY, Shell.P_LEFT, Shell.P_RIGHT, Shell.P_TOAST};
        for (int p : panels) {
            boolean pDirty = (dirtyMask & (1 << p)) != 0;
            if (!forceAll && !pDirty) continue;
            if (!forceAll && st != null) {
                if (p == Shell.P_KEY   && st.length > 7  && st[7]  <= 0.01f) continue;
                if (p == Shell.P_LEFT  && st.length > 11 && st[11] <= 0.01f) continue;
                if (p == Shell.P_RIGHT && st.length > 12 && st[12] <= 0.01f) continue;
                if (p == Shell.P_TOAST && st.length > 25 && st[25] <= 0.01f) continue;
            }
            int[] fr = sh.front[p];
            if (fr == null) continue;
            int w = Shell.PW[p], h = Shell.PH[p];
            int sendH = h;
            if (p == Shell.P_MAIN)       sendH = Math.min(h, Math.max(64, (int) Math.ceil(sh.slotUsedH(0))));
            else if (p == Shell.P_LEFT)  sendH = Math.min(h, Math.max(64, (int) Math.ceil(sh.slotUsedH(1))));
            else if (p == Shell.P_RIGHT) sendH = Math.min(h, Math.max(64, (int) Math.ceil(sh.slotUsedH(2))));

            int[] prev = shadowPx[p];
            boolean full = forceAll || prev == null || prev.length < w * h || shadowH[p] != sendH;
            if (prev == null || prev.length < w * h) {
                prev = new int[w * h];
                shadowPx[p] = prev;
                full = true;
            }
            int maxScanH = full ? h : Math.min(h, Math.max(sendH, shadowH[p]));
            int yMin = full ? 0 : Math.max(0, Math.min(maxScanH - 1, dirtyRows[p * 2]));
            int yMax = full ? (h - 1) : Math.max(yMin, Math.min(maxScanH - 1, dirtyRows[p * 2 + 1]));
            int bytes = 9 + w * (yMax - yMin + 1) * 4;
            if (pktBuf.length < bytes) pktBuf = new byte[bytes];
            final long r;
            synchronized (fr) { r = MainActivity.nativePack(fr, prev, w, yMin, yMax, full, pktBuf); }
            shadowH[p] = sendH;
            if (r < 0) continue;                    // nothing changed
            pktBuf[0] = (byte) p;
            putU16(pktBuf, 1, w);
            putU16(pktBuf, 3, h);
            putU16(pktBuf, 5, (int) (r >> 48));
            putU16(pktBuf, 7, (int) (r >> 32) & 0xFFFF);
            sendPacketSlice((r & 0x80000000L) != 0 ? 11 : 16, pktBuf, 9 + (int) (r & 0x7FFFFFFF) * 4);
        }
        return pktBuf;
    }

    private static void putU16(byte[] b, int o, int v) {
        b[o]     = (byte) (v & 0xFF);
        b[o + 1] = (byte) ((v >>> 8) & 0xFF);
    }

    private static void putU32(byte[] b, int o, int v) {
        b[o]     = (byte) (v & 0xFF);
        b[o + 1] = (byte) ((v >>> 8) & 0xFF);
        b[o + 2] = (byte) ((v >>> 16) & 0xFF);
        b[o + 3] = (byte) ((v >>> 24) & 0xFF);
    }

    private static void sendHandPoses(Context ctx) {
        if (ctx == null) return;
        try {
            String rel = "controllers/hand_poses.bin";
            byte[] raw = readAssetBytes(ctx, rel);
            if (raw == null) return;
            byte[] bin = decryptM4x1(rel, raw);
            if (bin.length > 16) {
                sendPacket(15, bin);
                Log.w("Metulas", "OverlayBridgeServer: streamed hand_poses.bin (" + bin.length + " bytes)");
            }
        } catch (Throwable e) {
            Log.w("Metulas", "sendHandPoses failed", e);
        }
    }

    private static void sendControllerModel(Context ctx, int ctrlIdx) {
        if (ctx == null) return;
        int idx = (ctrlIdx >= 0 && ctrlIdx < CTRL_ASSETS.length) ? ctrlIdx : 0;
        try {
            String binRel = CTRL_ASSETS[idx][0];
            byte[] rawBin = readAssetBytes(ctx, binRel);
            if (rawBin == null) return;
            byte[] bin = decryptM4x1(binRel, rawBin);
            if (bin.length < 16) return;

            final int tw = idx == 7 ? 768 : 256, th = idx == 7 ? 512 : 256;     // the Steam Frame buttons have small letters
            byte[] rgbaL = decodeAssetRgba(ctx, CTRL_ASSETS[idx][1], tw, th);
            byte[] rgbaR = CTRL_ASSETS[idx][2] != null ? decodeAssetRgba(ctx, CTRL_ASSETS[idx][2], tw, th) : rgbaL;
            if (rgbaL == null || rgbaR == null) return;

            byte[] pay = new byte[1 + 4 + bin.length + 2 + 2 + rgbaL.length + rgbaR.length];
            ByteBuffer bb = ByteBuffer.wrap(pay).order(ByteOrder.LITTLE_ENDIAN);
            bb.put(0, (byte) idx);
            bb.putInt(1, bin.length);
            System.arraycopy(bin, 0, pay, 5, bin.length);
            int off = 5 + bin.length;
            bb.putShort(off, (short) tw);
            bb.putShort(off + 2, (short) th);
            System.arraycopy(rgbaL, 0, pay, off + 4, rgbaL.length);
            System.arraycopy(rgbaR, 0, pay, off + 4 + rgbaL.length, rgbaR.length);
            sendPacket(13, pay);
            Log.w("Metulas", "OverlayBridgeServer: streamed 3D controller model #" + idx + " (" + pay.length + " bytes)");
        } catch (Throwable e) {
            Log.w("Metulas", "sendControllerModel(" + idx + ") failed", e);
        }
    }

    private static byte[] readAssetBytes(Context ctx, String rel) throws IOException {
        return AssetVault.readAsset(ctx, rel);
    }

    private static byte[] decodeAssetRgba(Context ctx, String rel, int tw, int th) {
        try {
            byte[] raw = AssetVault.readAsset(ctx, rel);
            Bitmap src = BitmapFactory.decodeByteArray(raw, 0, raw.length);
            if (src == null) return null;
            Bitmap scaled = (src.getWidth() == tw && src.getHeight() == th && src.getConfig() == Bitmap.Config.ARGB_8888)
                    ? src : Bitmap.createScaledBitmap(src, tw, th, true);
            if (scaled != src) src.recycle();
            Bitmap argb = scaled.getConfig() == Bitmap.Config.ARGB_8888
                    ? scaled : scaled.copy(Bitmap.Config.ARGB_8888, false);
            if (argb != scaled) scaled.recycle();
            byte[] out = new byte[tw * th * 4];
            argb.copyPixelsToBuffer(ByteBuffer.wrap(out));
            argb.recycle();
            return out;
        } catch (Throwable ignored) {
            return null;
        }
    }

    private static byte[] decryptM4x1(String relPath, byte[] raw) {
        if (raw.length < 8 || raw[0] != 'M' || raw[1] != '4' || raw[2] != 'X' || raw[3] != '1') return raw;
        int salt = ByteBuffer.wrap(raw, 4, 4).order(ByteOrder.LITTLE_ENDIAN).getInt();
        long h = 0xcbf29ce484222325L;
        byte[] pb = relPath.getBytes(StandardCharsets.UTF_8);
        for (byte b : pb) {
            h ^= (b & 0xFFL);
            h *= 0x100000001b3L;
        }
        long st = h ^ ((salt & 0xFFFFFFFFL) * 0x9E3779B97F4A7C15L) ^ 0xA54FF53A5F1D36F1L;
        int n = raw.length - 8;
        byte[] out = new byte[n];
        int i = 0;
        while (i < n) {
            st += 0x9E3779B97F4A7C15L;
            long z = st;
            z = (z ^ (z >>> 30)) * 0xBF58476D1CE4E5B9L;
            z = (z ^ (z >>> 27)) * 0x94D049BB133111EBL;
            z ^= (z >>> 31);
            int take = Math.min(8, n - i);
            for (int k = 0; k < take; k++) {
                out[i + k] = (byte) ((raw[8 + i + k] & 0xFF) ^ ((int) (z >>> (k * 8)) & 0xFF));
            }
            i += take;
        }
        return out;
    }

    private static void sendPacket(int type, byte[] payload) {
        sendPacketSlice(type, payload, payload != null ? payload.length : 0);
    }

    private static void sendPacketSlice(int type, byte[] payload, int len) {
        synchronized (SEND_LOCK) {
            Socket sock = activeSocket;
            if (sock == null || sock.isClosed()) return;
            try {
                OutputStream os = sock.getOutputStream();
                byte[] hdr = new byte[5];
                hdr[0] = (byte) type;
                putU32(hdr, 1, len);
                os.write(hdr);
                if (len > 0) os.write(payload, 0, len);
                os.flush();
            } catch (IOException e) {
                try { sock.close(); } catch (Throwable ignored) { }
            }
        }
    }
}
