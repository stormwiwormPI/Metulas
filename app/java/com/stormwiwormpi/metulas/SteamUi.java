package com.stormwiwormpi.metulas;

import android.app.Activity;
import android.app.Presentation;
import android.content.Context;
import android.content.pm.ApplicationInfo;
import android.content.res.AssetFileDescriptor;
import android.graphics.Bitmap;
import android.graphics.Color;
import android.graphics.PixelFormat;
import android.graphics.SurfaceTexture;
import android.graphics.drawable.ColorDrawable;
import android.hardware.display.DisplayManager;
import android.hardware.display.VirtualDisplay;
import android.net.Uri;
import android.os.SystemClock;
import android.util.Log;
import android.view.InputDevice;
import android.view.MotionEvent;
import android.view.Surface;
import android.view.ViewGroup;
import android.view.Window;
import android.webkit.JavascriptInterface;
import android.webkit.RenderProcessGoneDetail;
import android.webkit.WebChromeClient;
import android.webkit.WebResourceRequest;
import android.webkit.WebResourceResponse;
import android.webkit.WebSettings;
import android.webkit.WebView;
import android.webkit.WebViewClient;

import org.json.JSONArray;

import java.io.ByteArrayInputStream;
import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.RandomAccessFile;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.channels.FileChannel;
import java.nio.charset.StandardCharsets;
import java.util.Collections;
import java.util.HashMap;
import java.util.Map;
import java.util.zip.GZIPInputStream;

/**
 * Valve's own SteamVR menu (the pages of a Steam Frame), running in a web view inside Metulas.
 *
 * The web view is never copied: it draws on a private display whose surface is a texture of the renderer. All surfaces of
 * the menu (window, bar, pop-ups, keyboard...) lie next to each other on one page of W x H; the page tells where each one
 * belongs in the room ("layers") and main.cpp draws them there. Nothing is loaded from the internet: every address the
 * page asks for is answered from steamos.pak or by Metulas (SteamLink).
 */
final class SteamUi {
    private static final String TAG = "SteamUi", HOST = "steamloopback.host", HOME = "https://" + HOST + "/";
    static final int W = 2200, H = 2350, MAX_LAYERS = 40, N = 29;
    private static final int DPI = 240;
    private static final float K = DPI / 160f;                  // screen pixels per page pixel
    static final int PX_W = Math.round(W * K), PX_H = Math.round(H * K);

    private final Activity act;
    private final Shell shell;
    final SteamLink link;

    private volatile boolean wanted, released, frameWaiting, haveFrame, loaded;
    /** The page has started and shown its first window. */
    volatile boolean ready;
    volatile long startedAt;
    private volatile String startPath = "";

    // render thread
    private SurfaceTexture st;
    private Surface surface;
    private int texId;
    private final float[] mat = new float[16];

    // where every surface of the page stands in the room: N numbers each, see list() in scene.js
    private volatile float[] layers = new float[0];
    // head, both hands and both pointers (place, turn), the hand in use and its stick: from the renderer, for the page
    private final float[] pose = new float[38];

    // UI thread
    private VirtualDisplay display;
    private Presentation pres;
    private WebView web;
    private int errors;
    private long downTime;
    private float downX, downY;
    private boolean down;

    SteamUi(Activity act, Shell shell) {
        this.act = act;
        this.shell = shell;
        link = new SteamLink(act, shell, this);
        for (int i = 0; i < 5; i++) { pose[i * 7 + 1] = 1.6f; pose[i * 7 + 3] = 1f; }                    // somebody standing there, until the renderer knows better
        pose[35] = 3f;
    }

    /** False when this build has no Steam pages in it. */
    static boolean available(Context c) { return pak(c) != null; }

    void want(boolean on) {
        if (wanted == on) return;
        wanted = on;
        if (on && startedAt == 0) startedAt = SystemClock.uptimeMillis();
    }

    // the menu over a running game (SteamFlat): that window gets the picture while it is there
    private volatile Surface flat;
    void flat(Surface s) {
        flat = s;
        if (s != null) want(true);
        act.runOnUiThread(() -> { final Surface to = flat != null ? flat : surface; if (display != null) show(to); else if (to != null) open(to); });
    }
    /** The picture goes to another surface. Android fills that only when something on the page changes, so the page is painted anew a few times. */
    private void show(Surface s) {
        display.setSurface(s);
        if (s != null && web != null) for (int ms : new int[]{0, 40, 120, 300, 700}) web.postDelayed(() -> { if (web != null) web.invalidate(); }, ms);
    }
    // ---- a VR game on a headset has the menu open: its own compositor shows the page, and the game says where the head and the hands are (steam_game.h)
    private volatile Surface game;
    private final float[] back = new float[9];                 // the window that is carried in the game: its number, place, turn, frames
    private volatile float[] sentFrom, sent = NONE;
    private boolean inGame() { return game != null && flat == game; }
    /** The game's surface, or null when the game is gone. */
    void game(Surface s, boolean open) { final boolean was = inGame(); game = s; if (s == null ? was : open) flat(s); if (s == null && was) wake(); }
    /** The menu opens in the game. */
    void gameOpen() { if (game != null) { flat(game); js("window.__room&&__room.latch&&__room.latch()"); wake(); } }
    /** Metulas is in front again: the page belongs there. */
    void home() { if (inGame()) flat(null); wake(); }

    // ---- after a game the page may stand still: its clock was stopped, it thinks that nobody sees it, or its picture goes nowhere. Then every button seems dead.
    /** Valve's page is there: nobody may stop the clock of all pages. */
    static volatile SteamUi alive;
    private int beat;                                           // UI thread
    private volatile int beatSeen, pics;
    private volatile long tickAt;
    private void wake() { act.runOnUiThread(() -> wake(0, beat + 1, SystemClock.uptimeMillis())); }
    /** {@code first}: any answer to this question or a later one shows that the page is alive; right after a game the headset is busy, and it may take seconds. */
    private void wake(int step, int first, long since) {
        if (web == null || !ready) return;
        final int n = ++beat, seen = pics;
        web.resumeTimers(); web.onResume(); web.invalidate();
        web.evaluateJavascript("setTimeout(()=>requestAnimationFrame(()=>MetulasSteam.call('beat','[" + n + "]')),20)", null);
        web.postDelayed(() -> {
            if (web == null || released || beat != n || !ready) return;
            final boolean page = beatSeen >= first, pic = flat != null || pics != seen || SystemClock.uptimeMillis() - tickAt > 200;     // a game has its own picture, and nobody looks while Metulas is away
            if (page && pic) { if (step > 0) Log.w(TAG, "page is back after step " + step); return; }
            final long gone = SystemClock.uptimeMillis() - since;
            Log.w(TAG, "page stands still (" + (page ? "" : "clock ") + (pic ? "" : "picture ") + ") for " + gone + " ms, step " + (step + 1));
            if (step == 0) { display.setSurface(null); web.postDelayed(() -> { if (display != null) { show(flat != null ? flat : surface); wake(1, first, since); } }, 60); }
            else if (step == 1) { remake = true; web.postDelayed(() -> wake(2, first, since), 120); }
            else if (gone < (page ? 6_000 : 15_000)) wake(step + 1, first, since);         // starting it all over takes longer than that
            else { Log.w(TAG, "page is loaded again"); startedAt = SystemClock.uptimeMillis(); ready = false; layers = new float[0]; web.loadUrl(HOME + startPath); }     // no reload(): the page changes its own address (/routes/...), and there is no such file
        }, 1000);
    }
    /** The render thread makes a new surface for the picture. */
    private volatile boolean remake;
    void gamePose(java.nio.ByteBuffer b) {
        if (b.remaining() < (pose.length + 9) * 4) return;
        synchronized (pose) { for (int i = 0; i < pose.length; i++) pose[i] = b.getFloat(); }
        synchronized (back) { for (int i = 0; i < 9; i++) back[i] = b.getFloat(); }
    }
    // ---- a photo or a video in a game shows the menu too, and nobody can read back what the compositor shows
    private static android.os.Handler copier;
    /** The page as it looks now, at 1/part of its size. done gets null when it can't be had, and may only use the picture until it returns. */
    void copy(int part, java.util.function.Consumer<android.graphics.Bitmap> done) {
        act.runOnUiThread(() -> {
            final Window w = pres == null || !inGame() ? null : pres.getWindow();
            if (w == null) { done.accept(null); return; }
            copy(w, null, PX_W / part, PX_H / part, done);
        });
    }
    static void copy(Window w, Surface s, int wide, int high, java.util.function.Consumer<android.graphics.Bitmap> done) {
        synchronized (SteamUi.class) { if (copier == null) { final android.os.HandlerThread t = new android.os.HandlerThread("metulas-copy"); t.start(); copier = new android.os.Handler(t.getLooper()); } }
        try {
            final android.graphics.Bitmap b = android.graphics.Bitmap.createBitmap(wide, high, android.graphics.Bitmap.Config.ARGB_8888);
            final android.view.PixelCopy.OnPixelCopyFinishedListener got = r -> { try { done.accept(r == android.view.PixelCopy.SUCCESS ? b : null); } finally { b.recycle(); } };
            if (w != null) android.view.PixelCopy.request(w, b, got, copier); else android.view.PixelCopy.request(s, b, got, copier);
        } catch (Throwable e) { Log.w(TAG, "copy", e); done.accept(null); }
    }

    /** What the game draws: the same numbers as tick() gives, or null when nothing changed since the last call. */
    byte[] gameLayers(boolean again) {
        final float[] l = inGame() ? layers() : NONE;
        if (l == sentFrom && !again) return null;
        sentFrom = l;
        final int n = Math.min(l.length / N, MAX_LAYERS);
        final java.nio.ByteBuffer b = java.nio.ByteBuffer.allocate(12 + n * N * 4).order(java.nio.ByteOrder.LITTLE_ENDIAN);
        b.putInt(n).putFloat(W).putFloat(H);
        final float[] f = new float[n * N];
        System.arraycopy(l, 0, f, 0, f.length);
        corners(f, 0, n);
        for (float v : f) b.putFloat(v);
        return b.array();
    }
    /** x, y, w, h on the page -> two corners, 0..1. */
    private static void corners(float[] f, int at, int n) {
        for (int i = 0; i < n; i++) {
            final int s = at + i * N + 12;
            final float x = f[s], y = f[s + 1], w = f[s + 2], h = f[s + 3];
            f[s] = x / W; f[s + 1] = y / H; f[s + 2] = (x + w) / W; f[s + 3] = (y + h) / H;
        }
    }

    float[] layers() { return ready ? layers : NONE; }
    private static final float[] NONE = new float[0];
    float[] head() { synchronized (pose) { return new float[]{pose[0], pose[1], pose[2]}; } }

    /** Opens the first-time setup of the Steam Frame instead of the menu. */
    void startAt(String query) { startPath = query == null ? "" : query; act.runOnUiThread(() -> { if (web != null) { ready = false; layers = new float[0]; web.loadUrl(HOME + startPath); } }); }

    // ------------------------------------------------------------------ render thread

    /** Once per frame: f holds the poses and gets the texture matrix, the page size and the layers. Returns their number, or -1 while the page isn't there. */
    int tick(int tex, boolean srgb, float[] f) {
        if (!wanted || released) return -1;
        synchronized (pose) { System.arraycopy(f, 0, pose, 0, pose.length); }
        tickAt = SystemClock.uptimeMillis();
        if (texId != tex || st == null || remake) {
            remake = false;
            if (st != null) { try { surface.release(); st.release(); } catch (Throwable ignored) { } }
            texId = tex;
            haveFrame = false;
            st = new SurfaceTexture(tex);
            st.setDefaultBufferSize(Math.round(W * K), Math.round(H * K));
            st.setOnFrameAvailableListener(s -> frameWaiting = true);
            final Surface s = surface = new Surface(st);
            act.runOnUiThread(() -> { if (flat != null) return; if (display != null) show(s); else open(s); });
        }
        if (frameWaiting) {
            frameWaiting = false;
            try { st.updateTexImage(); st.getTransformMatrix(mat); haveFrame = true; pics++; } catch (Throwable e) { return -1; }
        }
        if (!haveFrame || !ready) return -1;
        float[] l = layers;
        int n = Math.min(l.length / N, MAX_LAYERS);
        System.arraycopy(mat, 0, f, 0, 16);
        f[16] = W; f[17] = H;
        System.arraycopy(l, 0, f, 18, n * N);
        corners(f, 18, n);
        return n;
    }

    // ------------------------------------------------------------------ page

    private void open(Surface s) {
        if (released) return;
        try {
            DisplayManager dm = (DisplayManager) act.getSystemService(Context.DISPLAY_SERVICE);
            display = dm.createVirtualDisplay("metulas-steam", Math.round(W * K), Math.round(H * K), DPI, s,
                    DisplayManager.VIRTUAL_DISPLAY_FLAG_OWN_CONTENT_ONLY | DisplayManager.VIRTUAL_DISPLAY_FLAG_PRESENTATION);
            pres = new Presentation(act, display.getDisplay(), android.R.style.Theme_Translucent_NoTitleBar_Fullscreen);
            Window w = pres.getWindow();
            w.setBackgroundDrawable(new ColorDrawable(Color.TRANSPARENT));
            w.setFormat(PixelFormat.TRANSLUCENT);
            w.setDimAmount(0f);
            w.addFlags(android.view.WindowManager.LayoutParams.FLAG_HARDWARE_ACCELERATED | android.view.WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE);
            makeWeb();
            pres.show();
        } catch (Throwable e) { Log.e(TAG, "open", e); }
    }

    private void makeWeb() {
        if ((act.getApplicationInfo().flags & ApplicationInfo.FLAG_DEBUGGABLE) != 0) WebView.setWebContentsDebuggingEnabled(true);
        web = new WebView(pres.getContext());
        alive = this;
        web.resumeTimers();
        web.setBackgroundColor(Color.TRANSPARENT);
        web.setVerticalScrollBarEnabled(false);
        web.setHorizontalScrollBarEnabled(false);
        web.setOverScrollMode(WebView.OVER_SCROLL_NEVER);
        WebSettings s = web.getSettings();
        s.setJavaScriptEnabled(true);
        s.setDomStorageEnabled(true);
        s.setMediaPlaybackRequiresUserGesture(false);
        s.setAllowFileAccess(false);
        s.setAllowContentAccess(false);
        s.setSupportZoom(false);
        s.setTextZoom(100);
        s.setCacheMode(WebSettings.LOAD_DEFAULT);
        web.setRendererPriorityPolicy(WebView.RENDERER_PRIORITY_IMPORTANT, false);
        web.addJavascriptInterface(new Bridge(), "MetulasSteam");
        web.setWebChromeClient(new WebChromeClient() {
            @Override public boolean onConsoleMessage(android.webkit.ConsoleMessage m) {
                if (m.messageLevel() == android.webkit.ConsoleMessage.MessageLevel.ERROR && errors++ < 60) Log.w(TAG, "page: " + m.message().substring(0, Math.min(300, m.message().length())) + " (" + m.lineNumber() + ")");
                return false;
            }
            @Override public boolean onJsBeforeUnload(WebView v, String url, String message, android.webkit.JsResult r) { r.confirm(); return true; }      // nobody sees a question of Android's here
            @Override public android.graphics.Bitmap getDefaultVideoPoster() { return android.graphics.Bitmap.createBitmap(2, 2, android.graphics.Bitmap.Config.ARGB_8888); }      // nothing, instead of Android's grey play picture
        });
        web.setWebViewClient(new WebViewClient() {
            @Override public boolean shouldOverrideUrlLoading(WebView v, WebResourceRequest r) { return !HOST.equals(r.getUrl().getHost()); }
            @Override public WebResourceResponse shouldInterceptRequest(WebView v, WebResourceRequest r) { return answer(r.getUrl(), r.getRequestHeaders()); }
            @Override public boolean onRenderProcessGone(WebView v, RenderProcessGoneDetail d) {
                Log.e(TAG, "page process gone, crashed=" + d.didCrash());
                ready = loaded = false;
                layers = new float[0];
                if (v != web) return true;
                web = null;
                try { ((ViewGroup) v.getParent()).removeView(v); v.destroy(); } catch (Throwable ignored) { }
                if (!released) shell.act.getWindow().getDecorView().postDelayed(() -> { if (web == null && !released && pres != null) makeWeb(); }, 500);
                return true;
            }
        });
        pres.setContentView(web, new ViewGroup.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));
        web.loadUrl(HOME + startPath);
    }

    /** Runs a line of script in the page. */
    void js(String code) { act.runOnUiThread(() -> { if (web != null) web.evaluateJavascript(code, null); }); }

    /** The answer comes on the main thread, as JSON. */
    void ask(String code, android.webkit.ValueCallback<String> to) { act.runOnUiThread(() -> { if (web != null) web.evaluateJavascript(code, to); }); }

    /** window.name(args...) with values as JSON. */
    void fire(String fn, Object... args) {
        StringBuilder b = new StringBuilder("try{").append(fn).append('(');
        for (int i = 0; i < args.length; i++) b.append(i == 0 ? "" : ",").append(json(args[i]));
        js(b.append(")}catch(e){console.error('fire " ).append(fn).append(" '+e.stack)}").toString());
    }

    static String json(Object o) {
        if (o == null) return "null";
        if (o instanceof String) return org.json.JSONObject.quote((String) o).replace("</", "<\\/");
        return o.toString();
    }

    private final class Bridge {
        @JavascriptInterface public String call(String name, String args) {
            try {
                if ("scene".equals(name)) { setLayers(args); return null; }
                JSONArray a = new JSONArray(args == null || args.isEmpty() ? "[]" : args);
                if ("pose".equals(name)) return poses();
                if ("navAt".equals(name)) { final float nx = (float) a.optDouble(0), ny = (float) a.optDouble(1); shell.post(() -> shell.nav.at(nx, ny)); return null; }
                if ("beat".equals(name)) { beatSeen = a.optInt(0); return null; }
                if ("grab".equals(name)) {                                      // a window is picked up by its bar: the renderer moves it from here on
                    JSONArray v = a.getJSONArray(0);
                    float[] f = new float[14];
                    for (int i = 0; i < 14; i++) f[i] = (float) v.optDouble(i);
                    grabAt = SystemClock.uptimeMillis();
                    carrying = true;
                    if (inGame()) OverlayBridgeServer.steamGrab(f); else MainActivity.nativeSteamGrab(f);
                    return null;
                }
                if ("grabEnd".equals(name)) {
                    carrying = false;
                    float[] f = inGame() ? gameGrabEnd(a.optInt(0)) : MainActivity.nativeSteamGrabEnd(a.optInt(0));
                    if (f == null) return null;
                    Log.i(TAG, "window carried " + (SystemClock.uptimeMillis() - grabAt) + " ms, " + (int) f[7] + " frames");
                    JSONArray o = new JSONArray();
                    for (int i = 0; i < 7; i++) o.put(f[i]);
                    return o.toString();
                }
                if ("ready".equals(name)) { ready = true; link.ready(); Log.i(TAG, "ready after " + (SystemClock.uptimeMillis() - startedAt) + " ms"); return null; }
                Object r = link.call(name, a);
                return r == null ? null : json(r);
            } catch (Throwable e) { Log.e(TAG, name + " " + args, e); return null; }
        }
    }

    private float[] gameGrabEnd(int id) { synchronized (back) { return Math.round(back[0]) != id ? null : java.util.Arrays.copyOfRange(back, 1, 9); } }

    private long grabAt;
    private volatile boolean carrying;

    /** "[[1,2.5,...]]" -> numbers, without the detour over objects: this comes with every frame while something moves. */
    private void setLayers(String s) {
        float[] l = new float[MAX_LAYERS * N];
        int n = 0;
        for (int i = 0, e = s.length(); i < e && n < l.length; ) {
            char c = s.charAt(i);
            if (c != '-' && (c < '0' || c > '9')) { if (c == 'n') l[n++] = 0f; i++; if (c == 'n') i += 3; continue; }       // null
            boolean neg = c == '-';
            if (neg) i++;
            long v = 0; int dec = 0; boolean dot = false;
            for (; i < e; i++) {
                c = s.charAt(i);
                if (c >= '0' && c <= '9') { v = v * 10 + c - '0'; if (dot) dec++; }
                else if (c == '.') dot = true;
                else break;
            }
            double d = v;
            for (; dec > 0; dec--) d /= 10;
            if (i < e && (c == 'e' || c == 'E')) { int j = i + 1; while (j < e && "+-0123456789".indexOf(s.charAt(j)) >= 0) j++; d *= Math.pow(10, Integer.parseInt(s.substring(i + 1, j).replace("+", ""))); i = j; }
            l[n++] = (float) (neg ? -d : d);
        }
        layers = java.util.Arrays.copyOf(l, n / N * N);
    }

    /** Head h, hands l and r, their pointers a and b, the hand in use n (2 left, 3 right), its stick y. */
    private String poses() {
        float[] p;
        synchronized (pose) { p = pose.clone(); }
        StringBuilder b = new StringBuilder(420).append('{');
        for (int i = 0; i < 5; i++) {
            b.append('"').append("hlrab".charAt(i)).append("\":[");
            for (int k = 0; k < 7; k++) b.append(k == 0 ? "" : ",").append(Float.isFinite(p[i * 7 + k]) ? p[i * 7 + k] : 0f);
            b.append("],");
        }
        return b.append("\"n\":").append(Math.round(p[35])).append(",\"y\":").append(p[36]).append(",\"t\":").append(p[37] > .5f).append('}').toString();
    }

    // ------------------------------------------------------------------ pointer (shell thread), x and y in page pixels

    private boolean lastTrig, inside;
    private float lx, ly;

    /** Pointer on one of the surfaces. The page sees a mouse that hovers and a finger that presses, so dragging scrolls. */
    void pointer(float x, float y, boolean trig, float scroll) {
        final float px = x * K, py = y * K;
        final boolean was = lastTrig;
        final boolean moved = Math.abs(x - lx) + Math.abs(y - ly) > 0.6f && !(carrying && trig);       // a carried window comes along with the pointer: nothing for the page
        lastTrig = trig;
        if (!trig && !was) carrying = false;
        boolean enter = !inside;
        inside = true;
        if (moved) { lx = x; ly = y; }
        if (carrying && trig) scroll = 0f;                                      // the stick pulls the window closer now
        final float roll = scroll;
        if (trig == was && !moved && !enter && roll == 0f) return;
        act.runOnUiThread(() -> {
            if (web == null) return;
            if (trig && !was) { down = true; downTime = SystemClock.uptimeMillis(); downX = x; downY = y; web.evaluateJavascript("window.__room&&__room.down&&__room.down(" + x + "," + y + ")", null); touch(MotionEvent.ACTION_DOWN, px, py); }
            else if (trig) { if (down && moved) touch(MotionEvent.ACTION_MOVE, px, py); }
            else if (was) {
                if (down) touch(MotionEvent.ACTION_UP, px, py);
                if (down && !carrying && SystemClock.uptimeMillis() - downTime > 380 && Math.hypot(x - downX, y - downY) < 14)
                    web.evaluateJavascript("window.__room&&__room.late&&__room.late(" + x + "," + y + ")", null);
                down = false;
            }
            else if (enter || moved) mouse(enter ? MotionEvent.ACTION_HOVER_ENTER : MotionEvent.ACTION_HOVER_MOVE, px, py, 0f);
            if (roll != 0f) mouse(MotionEvent.ACTION_SCROLL, px, py, roll);
        });
    }

    /** The pointer is somewhere else now. */
    void leave() {
        if (!inside) return;
        inside = false;
        final boolean was = lastTrig;
        lastTrig = false;
        final float px = lx * K, py = ly * K;
        act.runOnUiThread(() -> {
            if (web == null) return;
            if (was && down) { touch(MotionEvent.ACTION_CANCEL, px, py); down = false; }
            mouse(MotionEvent.ACTION_HOVER_MOVE, W * K - 2, H * K - 2, 0f);      // an empty corner of the page
        });
    }

    private void touch(int action, float x, float y) { send(action, x, y, 0f, false); }
    private void mouse(int action, float x, float y, float scroll) { send(action, x, y, scroll, true); }

    private void send(int action, float x, float y, float scroll, boolean mouse) {
        MotionEvent.PointerProperties[] pp = {new MotionEvent.PointerProperties()};
        pp[0].id = 0;
        pp[0].toolType = mouse ? MotionEvent.TOOL_TYPE_MOUSE : MotionEvent.TOOL_TYPE_FINGER;
        MotionEvent.PointerCoords[] pc = {new MotionEvent.PointerCoords()};
        pc[0].x = x; pc[0].y = y;
        pc[0].pressure = mouse ? 0f : 1f; pc[0].size = mouse ? 0f : 0.05f;
        if (action == MotionEvent.ACTION_SCROLL) pc[0].setAxisValue(MotionEvent.AXIS_VSCROLL, scroll);
        long now = SystemClock.uptimeMillis();
        MotionEvent e = MotionEvent.obtain(mouse ? now : downTime, now, action, 1, pp, pc, 0, 0, 1f, 1f, 0, 0,
                mouse ? InputDevice.SOURCE_MOUSE : InputDevice.SOURCE_TOUCHSCREEN, 0);
        try { if (mouse) web.dispatchGenericMotionEvent(e); else web.dispatchTouchEvent(e); } catch (Throwable ignored) { }
        e.recycle();
    }

    void onPause(boolean pause) {
        act.runOnUiThread(() -> { if (web != null) { if (pause) web.onPause(); else web.onResume(); } });
    }

    void release() {
        released = true;
        if (alive == this) alive = null;
        ready = false;
        link.files.release();
        act.runOnUiThread(() -> {
            try { if (web != null) web.destroy(); } catch (Throwable ignored) { }
            try { if (pres != null) pres.dismiss(); } catch (Throwable ignored) { }
            try { if (display != null) display.release(); } catch (Throwable ignored) { }
            web = null; pres = null; display = null;
        });
    }

    /** Render thread, after release. */
    void releaseGl() { try { if (surface != null) surface.release(); if (st != null) st.release(); } catch (Throwable ignored) { } }

    // ------------------------------------------------------------------ files

    private static final class Pak {
        final HashMap<String, long[]> files = new HashMap<>();   // offset, length, packed
        FileChannel ch;
    }
    private static volatile Pak pak;
    private static volatile boolean pakTried;

    private static Pak pak(Context c) {
        if (pakTried) return pak;
        synchronized (SteamUi.class) {
            if (pakTried) return pak;
            Pak p = new Pak();
            try {
                long base = 0;
                File dev = new File(c.getFilesDir(), "steamos.pak");      // a pack copied next to the app's data goes first
                if (dev.exists()) p.ch = new RandomAccessFile(dev, "r").getChannel();
                else {
                    try (AssetFileDescriptor a = c.getAssets().openFd("steamos.pak")) { base = a.getStartOffset(); }
                    p.ch = new RandomAccessFile(c.getApplicationInfo().sourceDir, "r").getChannel();
                }
                ByteBuffer h = read(p.ch, base, 8);
                if (h.getInt(0) != 0x31495553) throw new IOException("not a steamos pack");
                int n = h.getInt(4);
                ByteBuffer t = read(p.ch, base + 8, Math.min(1 << 20, (int) Math.min(p.ch.size() - base - 8, 1 << 20)));
                byte[] name = new byte[1024];
                for (int i = 0; i < n; i++) {
                    int l = t.getShort();
                    t.get(name, 0, l);
                    int z = t.get();
                    long off = t.getInt() & 0xFFFFFFFFL, len = t.getInt() & 0xFFFFFFFFL;
                    p.files.put(new String(name, 0, l, StandardCharsets.UTF_8), new long[]{base + off, len, z});
                }
                pak = p;
            } catch (Throwable e) { Log.i(TAG, "no Steam pages: " + e); }
            pakTried = true;
            return pak;
        }
    }

    private static ByteBuffer read(FileChannel ch, long pos, int len) throws IOException {
        ByteBuffer b = ByteBuffer.allocate(len).order(ByteOrder.LITTLE_ENDIAN);
        while (b.hasRemaining()) { int r = ch.read(b, pos + b.position()); if (r <= 0) throw new IOException("short read"); }
        b.flip();
        return b;
    }

    static boolean has(Context c, String path) { Pak p = pak(c); return p != null && p.files.containsKey(path); }

    static InputStream open(Context c, String path) throws IOException {
        Pak p = pak(c);
        long[] f = p == null ? null : p.files.get(path);
        if (f == null) throw new IOException("no " + path);
        byte[] b = read(p.ch, f[0], (int) f[1]).array();
        if (f[2] != 1) return new ByteArrayInputStream(b);
        int n = b.length, size = (b[n - 1] & 255) << 24 | (b[n - 2] & 255) << 16 | (b[n - 3] & 255) << 8 | b[n - 4] & 255, at = 0;   // the last four bytes of a gzip file
        byte[] o = new byte[size];
        try (GZIPInputStream in = new GZIPInputStream(new ByteArrayInputStream(b), 1 << 16)) { while (at < size) { int r = in.read(o, at, size - at); if (r <= 0) break; at += r; } }
        return new ByteArrayInputStream(o, 0, at);
    }

    private static final Map<String, String> TYPES = new HashMap<>();
    static {
        String[] t = {"html", "text/html", "js", "text/javascript", "css", "text/css", "json", "application/json", "png", "image/png", "jpg", "image/jpeg", "jpeg", "image/jpeg",
                "svg", "image/svg+xml", "webm", "video/webm", "mp4", "video/mp4", "wav", "audio/wav", "m4a", "audio/mp4", "ttf", "font/ttf", "woff2", "font/woff2", "gif", "image/gif", "vrsettings", "application/json"};
        for (int i = 0; i < t.length; i += 2) TYPES.put(t[i], t[i + 1]);
    }

    private static final Map<String, String> HEAD = Collections.singletonMap("Access-Control-Allow-Origin", "*"), KEEP = new HashMap<>();
    static { KEEP.put("Access-Control-Allow-Origin", "*"); KEEP.put("Cache-Control", "public, max-age=31536000, immutable"); }   // every pop-up uses the same big style sheet

    private WebResourceResponse reply(String type, InputStream in) { return reply(type, in, HEAD); }

    private WebResourceResponse reply(String type, InputStream in, Map<String, String> head) {
        boolean text = type.startsWith("text/") || type.endsWith("json") || type.endsWith("xml");
        return new WebResourceResponse(type, text ? "utf-8" : null, 200, "OK", head, in);
    }

    private WebResourceResponse answer(Uri u, Map<String, String> ask) {
        try {
            if ("data".equals(u.getScheme()) || "blob".equals(u.getScheme())) return null;
            if (HOST.equals(u.getHost())) {
                String p = u.getPath() == null || u.getPath().isEmpty() || "/".equals(u.getPath()) ? "/index.html" : u.getPath();
                if (p.startsWith("/__media/")) { WebResourceResponse m = link.files.serve(p, ask, HEAD); if (m != null) return m; }
                Object o = link.picture(p, u);
                if (o instanceof Bitmap) {
                    Bitmap b = (Bitmap) o;
                    ByteArrayOutputStream bo = new ByteArrayOutputStream(1 << 16);
                    boolean a = b.hasAlpha();
                    synchronized (b) { b.compress(a ? Bitmap.CompressFormat.PNG : Bitmap.CompressFormat.JPEG, 92, bo); }
                    return reply(a ? "image/png" : "image/jpeg", new ByteArrayInputStream(bo.toByteArray()));
                }
                if ("/__blocked".equals(p)) return reply("application/json", new ByteArrayInputStream("{}".getBytes(StandardCharsets.UTF_8)));
                if ("/fonts/get_font".equals(p) || "/custom_fonts/clientui.uifont".equals(p)) {
                    String q = String.valueOf(u.getQuery()).toLowerCase(java.util.Locale.ROOT);
                    p = "/fonts/MotivaSans-" + (q.contains("bold") || q.contains("black") ? "Bold" : q.contains("medium") ? "Medium" : q.contains("light") || q.contains("thin") ? "Light" : "Regular") + ".ttf";
                }
                if (p.startsWith("/__m/")) {                                // scripts being worked on, only in test builds
                    File d = new File(act.getFilesDir(), p.substring(1));
                    if (d.exists() && (act.getApplicationInfo().flags & ApplicationInfo.FLAG_DEBUGGABLE) != 0) return reply("text/javascript", new FileInputStream(d));
                }
                if (has(act, p)) {
                    String ext = p.substring(p.lastIndexOf('.') + 1).toLowerCase(java.util.Locale.ROOT), t = TYPES.get(ext);
                    return reply(t == null ? "application/octet-stream" : t, open(act, p), KEEP);
                }
                Log.d(TAG, "missing " + p);
            } else Log.d(TAG, "blocked " + u.getHost());
        } catch (Throwable e) { Log.w(TAG, "answer " + u.getPath() + " " + e); }
        return new WebResourceResponse("text/plain", "utf-8", 404, "Not Found", HEAD, new ByteArrayInputStream(new byte[0]));
    }
}
