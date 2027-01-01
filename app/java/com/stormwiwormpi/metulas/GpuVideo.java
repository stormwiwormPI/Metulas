package com.stormwiwormpi.metulas;

import android.content.Context;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.graphics.RectF;
import android.graphics.SurfaceTexture;
import android.media.MediaPlayer;
import android.opengl.GLES30;
import android.os.Handler;
import android.os.HandlerThread;
import android.os.SystemClock;
import android.view.Surface;

import java.nio.ByteBuffer;
import java.nio.ByteOrder;

/**
 * A video that goes from the decoder straight to the graphics chip and is drawn onto a panel, every headset frame.
 * No pictures are copied through the menu thread, so it can't stutter when the menus are busy loading.
 * It also plays "sheets" (all frames of a short loop in one picture), used for SteamVR's idle logo.
 *
 * Menu thread: play / place / sheet / stop. Render thread: tick only.
 */
final class GpuVideo {
    /** What the renderer gets: 0..15 texture matrix, 16 panel, 17..20 rect (0..1 of the panel), 21 alpha, 22 corner radius,
     *  23 sheet texture, 24..27 sheet cell (u, v, width, height), 28..29 rect size in panel pixels, 30 behind the panel's own picture. */
    static final int OUT = 32;
    private static final int NONE = 0, VIDEO = 1, SHEET = 2;

    private final Handler h;
    private MediaPlayer mp;                         // only touched on the handler thread
    private int gen;
    volatile boolean completed, failed, playing;
    volatile long startedAtMs, completedAtMs;
    volatile int width, height, durationMs;
    private volatile String current;
    volatile boolean under;                         // the panel's own picture goes over the film
    volatile int positionMs;
    volatile boolean looped;                        // the end of the segment was reached once
    private volatile int segA, segB;

    // where to draw: {panel, x0, y0, x1, y1, alpha, radius, rectW, rectH}; replaced as a whole, never changed in place
    private volatile float[] place;
    private volatile long sheetStart;               // 0 = show the video, else show the sheet since this time

    // render thread
    private volatile Surface surface;
    private SurfaceTexture st;
    private int texId;
    private volatile boolean frameWaiting, haveFrame;
    private final float[] mat = new float[16];

    // sheet
    private volatile ByteBuffer sheetPix;
    private volatile int sheetW, sheetH, sheetCols, sheetRows;
    private volatile String sheetName;
    private volatile boolean sheetDrop;
    private int sheetTex, sheetRow;
    private volatile boolean sheetReady;

    GpuVideo() {
        HandlerThread t = new HandlerThread("metulas-video", android.os.Process.THREAD_PRIORITY_DISPLAY);
        t.start();
        h = new Handler(t.getLooper());
    }

    /** Starts a video from the start. The last picture of the previous one stays until the first new picture is there. */
    void play(Context ctx, String asset, float volume, boolean loop) {
        final int g;
        synchronized (this) { g = ++gen; }
        completed = failed = playing = false;
        startedAtMs = completedAtMs = 0L;
        durationMs = positionMs = segA = segB = 0;
        looped = false;
        current = asset;
        sheetStart = 0L;
        h.post(() -> open(ctx, asset, volume, loop, g, 0));
    }

    private volatile Runnable liveEnd;              // whoever fills the surface at the moment
    /** Someone else (a video decoder) fills the picture from now on. end is called, on the player thread, before a film needs the surface back. */
    void live(String name, Runnable end) {
        synchronized (this) { gen++; }
        completed = failed = false;
        sheetStart = 0L;
        segA = segB = 0;
        haveFrame = false;
        liveReady = false;
        current = name;
        playing = true;
        h.post(() -> { drop(); if (name.equals(current)) { liveEnd = end; liveReady = true; } });
    }
    private volatile boolean liveReady;
    Surface liveSurface() { return liveReady ? surface : null; }
    /** A film is playing or about to. */
    boolean busy() { return current != null; }

    /** Plays to the second moment, then goes on between the two. Call right after play. */
    void segment(int fromMs, int toMs) { segA = fromMs; segB = toMs; }

    /** Player thread: knows where the film is, and turns back at the end of a segment. */
    private void watch(int g) {
        synchronized (this) { if (g != gen) return; }
        MediaPlayer m = mp;
        if (m == null) return;
        try {
            int p = m.getCurrentPosition();
            positionMs = p;
            if (segB > 0 && p >= segB) { looped = true; m.seekTo(segA, MediaPlayer.SEEK_CLOSEST); }
        } catch (Throwable ignored) { }
        h.postDelayed(() -> watch(g), 40);
    }

    private void open(Context ctx, String asset, float volume, boolean loop, int g, int tries) {
        synchronized (this) { if (g != gen) return; }
        if (surface == null) {      // the renderer makes the surface on its next frame
            if (tries > 200) { fail(g); return; }
            h.postDelayed(() -> open(ctx, asset, volume, loop, g, tries + 1), 10);
            return;
        }
        drop();
        try {
            MediaPlayer m = mp = new MediaPlayer();
            m.setDataSource(AssetVault.createMediaDataSource(ctx, asset));
            m.setSurface(surface);
            m.setLooping(loop);
            m.setVolume(volume, volume);
            m.setOnVideoSizeChangedListener((p, w, hh) -> { if (w > 0 && hh > 0) { width = w; height = hh; } });
            m.setOnPreparedListener(p -> {
                synchronized (this) { if (g != gen) return; }
                durationMs = p.getDuration();
                haveFrame = false;
                frameWaiting = false;
                p.start();
                startedAtMs = SystemClock.uptimeMillis();
                playing = true;
                watch(g);
            });
            m.setOnCompletionListener(p -> {
                synchronized (this) { if (g != gen) return; }
                completedAtMs = SystemClock.uptimeMillis();
                completed = true;
            });
            m.setOnErrorListener((p, a, b) -> { fail(g); return true; });
            m.prepareAsync();
        } catch (Throwable e) { fail(g); }
    }

    private void fail(int g) {
        synchronized (this) { if (g != gen) return; }
        completedAtMs = SystemClock.uptimeMillis();
        failed = true;
    }

    private void drop() {
        Runnable e = liveEnd;
        liveEnd = null;
        liveReady = false;
        if (e != null) try { e.run(); } catch (Throwable ignored) { }
        MediaPlayer m = mp;
        mp = null;
        if (m != null) try { m.release(); } catch (Throwable ignored) { }
    }

    /** True when this video is on (or about to come on) the screen. */
    boolean isCurrent(String asset) { return asset != null && asset.equals(current); }

    /** True once a picture of the current video can be seen. */
    boolean visible() { return haveFrame && playing; }

    void place(int panel, RectF r, float panelW, float panelH, float alpha, float radius) {
        place = new float[]{panel, r.left / panelW, r.top / panelH, r.right / panelW, r.bottom / panelH, alpha, radius, r.width(), r.height()};
    }

    void hide() { place = null; }

    void pause(boolean on) {
        h.post(() -> { try { if (mp != null) { if (on) mp.pause(); else mp.start(); } } catch (Throwable ignored) { } });
    }

    void stop() {
        synchronized (this) { gen++; }
        place = null;
        current = null;
        playing = false;
        sheetStart = 0L;
        under = false;
        sheetDrop = true;
        h.post(this::drop);
    }

    /** Render thread: the menu this belonged to is gone. */
    void releaseGl() {
        if (sheetTex != 0) GLES30.glDeleteTextures(1, new int[]{sheetTex}, 0);
        sheetTex = 0;
        if (st != null) st.release();
        final Surface s = surface;
        h.post(() -> { drop(); if (s != null) s.release(); h.getLooper().quitSafely(); });
    }

    /** Reads a sheet of cols x rows pictures in the background; the renderer uploads it a strip at a time. */
    void loadSheet(Context ctx, String asset, int cols, int rows) {
        if (asset.equals(sheetName) && !sheetDrop) return;
        sheetName = asset;
        sheetDrop = false;
        h.post(() -> {
            try {
                byte[] raw = AssetVault.readAsset(ctx, asset);
                BitmapFactory.Options o = new BitmapFactory.Options();
                o.inScaled = false;
                Bitmap b = BitmapFactory.decodeByteArray(raw, 0, raw.length, o);
                ByteBuffer px = ByteBuffer.allocateDirect(b.getWidth() * b.getHeight() * 4).order(ByteOrder.nativeOrder());
                b.copyPixelsToBuffer(px);
                sheetW = b.getWidth(); sheetH = b.getHeight(); sheetCols = cols; sheetRows = rows;
                b.recycle();
                if (!sheetDrop) sheetPix = px;
            } catch (Throwable ignored) { }
        });
    }

    /** From this moment show the looping sheet (60 pictures a second) instead of the video. */
    void sheet(long startMs) { sheetStart = startMs; }

    // ---- render thread

    int tick(int extTex, boolean srgb, float[] f) {
        if (extTex != texId || st == null) {
            texId = extTex;
            if (st != null) try { st.release(); } catch (Throwable ignored) { }
            Surface old = surface;
            st = new SurfaceTexture(extTex);
            st.setOnFrameAvailableListener(s -> frameWaiting = true, h);
            final Surface now = new Surface(st);
            surface = now;
            sheetTex = 0; sheetReady = false; haveFrame = false;
            h.post(() -> { try { if (mp != null) mp.setSurface(now); } catch (Throwable ignored) { } if (old != null) old.release(); });
        }
        if (frameWaiting) {
            frameWaiting = false;
            try { st.updateTexImage(); if (playing) haveFrame = true; } catch (Throwable ignored) { }
        }
        uploadSheet(srgb);
        float[] p = place;
        if (p == null) return NONE;
        f[16] = p[0]; f[17] = p[1]; f[18] = p[2]; f[19] = p[3]; f[20] = p[4]; f[21] = p[5]; f[22] = p[6]; f[28] = p[7]; f[29] = p[8]; f[30] = under ? 1f : 0f;
        long s = sheetStart;
        if (s > 0L && sheetReady) {
            int n = (int) ((Math.max(0L, SystemClock.uptimeMillis() - s) * 60L / 1000L) % (sheetCols * sheetRows));
            f[23] = sheetTex;
            f[24] = (n % sheetCols) / (float) sheetCols; f[25] = (n / sheetCols) / (float) sheetRows;
            f[26] = 1f / sheetCols; f[27] = 1f / sheetRows;
            return SHEET;
        }
        if (!haveFrame) return NONE;
        st.getTransformMatrix(mat);      // only takes a list of exactly 16
        System.arraycopy(mat, 0, f, 0, 16);
        return VIDEO;
    }

    private void uploadSheet(boolean srgb) {
        if (sheetDrop) {
            if (sheetTex != 0) GLES30.glDeleteTextures(1, new int[]{sheetTex}, 0);
            sheetTex = 0; sheetReady = false; sheetPix = null; sheetName = null; sheetDrop = false;
            return;
        }
        ByteBuffer px = sheetPix;
        if (px == null || sheetReady) return;
        int w = sheetW, hh = sheetH, step = hh / sheetRows;
        if (sheetTex == 0) {
            int[] t = new int[1];
            GLES30.glGenTextures(1, t, 0);
            sheetTex = t[0]; sheetRow = 0;
            GLES30.glBindTexture(GLES30.GL_TEXTURE_2D, sheetTex);
            GLES30.glTexStorage2D(GLES30.GL_TEXTURE_2D, 1, srgb ? GLES30.GL_SRGB8_ALPHA8 : GLES30.GL_RGBA8, w, hh);
            GLES30.glTexParameteri(GLES30.GL_TEXTURE_2D, GLES30.GL_TEXTURE_MIN_FILTER, GLES30.GL_LINEAR);
            GLES30.glTexParameteri(GLES30.GL_TEXTURE_2D, GLES30.GL_TEXTURE_MAG_FILTER, GLES30.GL_LINEAR);
            GLES30.glTexParameteri(GLES30.GL_TEXTURE_2D, GLES30.GL_TEXTURE_WRAP_S, GLES30.GL_CLAMP_TO_EDGE);
            GLES30.glTexParameteri(GLES30.GL_TEXTURE_2D, GLES30.GL_TEXTURE_WRAP_T, GLES30.GL_CLAMP_TO_EDGE);
        } else GLES30.glBindTexture(GLES30.GL_TEXTURE_2D, sheetTex);
        px.position(sheetRow * step * w * 4);
        GLES30.glPixelStorei(GLES30.GL_UNPACK_ALIGNMENT, 4);
        GLES30.glTexSubImage2D(GLES30.GL_TEXTURE_2D, 0, 0, sheetRow * step, w, step, GLES30.GL_RGBA, GLES30.GL_UNSIGNED_BYTE, px);
        GLES30.glBindTexture(GLES30.GL_TEXTURE_2D, 0);
        if (++sheetRow >= sheetRows) { sheetReady = true; sheetPix = null; }
    }
}
