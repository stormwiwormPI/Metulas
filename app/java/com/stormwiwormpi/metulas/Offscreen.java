package com.stormwiwormpi.metulas;

import android.app.Activity;
import android.app.Presentation;
import android.content.Context;
import android.graphics.Bitmap;
import android.graphics.Color;
import android.graphics.PixelFormat;
import android.hardware.display.DisplayManager;
import android.hardware.display.VirtualDisplay;
import android.media.Image;
import android.media.ImageReader;
import android.os.Handler;
import android.os.HandlerThread;
import android.os.SystemClock;
import android.view.InputDevice;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.Surface;
import android.view.View;
import android.view.ViewGroup;

import java.nio.ByteBuffer;

/**
 * Runs a real Android view (a WebView, a video) on a private virtual display and hands its frames to the
 * shell as bitmaps. The system compositor does the drawing (hardware video, GPU web content), so anything
 * that works in a normal app works here. Input from the pointer is injected as touch / mouse-wheel events.
 */
final class Offscreen {
    final int w, h;
    private final Activity act;
    private final Runnable onFrame;
    private final HandlerThread thread;
    private final ImageReader reader;
    private final VirtualDisplay display;
    private Presentation presentation;          // UI thread
    private final Object lock = new Object();
    private final Bitmap[] bufs = new Bitmap[3];
    private Bitmap front, inUse;                // guarded by lock
    private ByteBuffer tmp;
    private long downTime;
    private volatile boolean released;

    Offscreen(Activity act, int w, int h, Runnable onFrame) {
        this.act = act;
        this.w = w;
        this.h = h;
        this.onFrame = onFrame;
        thread = new HandlerThread("metulas-offscreen");
        thread.start();
        reader = ImageReader.newInstance(w, h, PixelFormat.RGBA_8888, 3);
        reader.setOnImageAvailableListener(this::onImage, new Handler(thread.getLooper()));
        VirtualDisplay vd = null;
        try {
            DisplayManager dm = (DisplayManager) act.getSystemService(Context.DISPLAY_SERVICE);
            if (dm != null) {
                vd = dm.createVirtualDisplay("metulas-offscreen", w, h, 240, reader.getSurface(),
                        DisplayManager.VIRTUAL_DISPLAY_FLAG_OWN_CONTENT_ONLY);
            }
        } catch (Throwable ignored) { }
        display = vd;
    }

    private volatile int remote = -1;           // the display Android's shell user made for us, with another app on it
    private boolean isRemote;

    /** Another installed app instead of a view of our own (see {@link WindowServer}); {@code failed} runs when Android refuses. */
    Offscreen(Activity act, int w, int h, Runnable onFrame, String component, Runnable failed) {
        this.act = act;
        this.w = w;
        this.h = h;
        this.onFrame = onFrame;
        isRemote = true;
        display = null;
        thread = new HandlerThread("metulas-app-window");
        thread.start();
        reader = ImageReader.newInstance(w, h, PixelFormat.RGBA_8888, 3);
        Handler hd = new Handler(thread.getLooper());
        reader.setOnImageAvailableListener(this::onImage, hd);
        hd.post(() -> {
            int id = WindowLink.open(reader.getSurface(), w, h, 240, component);
            if (released) { if (id >= 0) WindowLink.close(id); return; }
            if (id < 0) failed.run(); else remote = id;
        });
    }

    /** Shows a view on the virtual display. The factory runs on the UI thread. */
    void show(java.util.function.Function<Context, View> factory) {
        act.runOnUiThread(() -> {
            if (released || display == null || display.getDisplay() == null) return;
            try {
                presentation = new Presentation(act, display.getDisplay());
                View v = factory.apply(presentation.getContext());
                if (presentation.getWindow() != null && presentation.getWindow().getDecorView() != null) {
                    presentation.getWindow().getDecorView().setBackgroundColor(Color.BLACK);
                }
                presentation.setContentView(v, new ViewGroup.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));
                presentation.show();
            } catch (Throwable ignored) {
                presentation = null;
            }
        });
    }

    private void onImage(ImageReader r) {
        try (Image img = r.acquireLatestImage()) {
            if (img == null || released) return;
            Image.Plane p = img.getPlanes()[0];
            int rowPx = p.getRowStride() / p.getPixelStride();
            ByteBuffer src = p.getBuffer();
            int need = p.getRowStride() * h;
            if (tmp == null || tmp.capacity() < need) tmp = ByteBuffer.allocateDirect(need);
            tmp.clear();
            src.rewind();
            tmp.put(src);
            tmp.rewind();
            Bitmap target;
            synchronized (lock) {
                int k = 0;
                while (k < bufs.length && (bufs[k] == front || bufs[k] == inUse) && bufs[k] != null) k++;
                if (k == bufs.length) return;
                if (bufs[k] == null || bufs[k].getWidth() != rowPx) bufs[k] = Bitmap.createBitmap(rowPx, h, Bitmap.Config.ARGB_8888);
                target = bufs[k];
            }
            target.copyPixelsFromBuffer(tmp);
            synchronized (lock) { front = target; }
            onFrame.run();
        } catch (Exception ignored) {
        }
    }

    /** The newest frame (only the left w columns are content); call {@link #release(Bitmap)} after drawing it. */
    Bitmap acquire() { synchronized (lock) { inUse = front; return front; } }

    void release(Bitmap b) { synchronized (lock) { if (inUse == b) inUse = null; } }

    /** Pointer input in content pixels: MotionEvent.ACTION_DOWN / MOVE / UP. */
    void touch(int action, float x, float y) {
        if (isRemote) { if (remote >= 0) WindowLink.touch(remote, action, x, y); return; }
        act.runOnUiThread(() -> {
            if (presentation == null) return;
            long now = SystemClock.uptimeMillis();
            if (action == MotionEvent.ACTION_DOWN) downTime = now;
            MotionEvent e = MotionEvent.obtain(downTime, now, action, x, y, 0);
            e.setSource(InputDevice.SOURCE_TOUCHSCREEN);
            presentation.getWindow().getDecorView().dispatchTouchEvent(e);
            e.recycle();
        });
    }

    /** Mouse-wheel scroll at (x, y); positive amount scrolls the content down. */
    void scroll(float x, float y, float amount) {
        if (isRemote) { if (remote >= 0) WindowLink.scroll(remote, x, y, amount); return; }
        act.runOnUiThread(() -> {
            if (presentation == null) return;
            MotionEvent.PointerProperties pp = new MotionEvent.PointerProperties();
            pp.id = 0;
            pp.toolType = MotionEvent.TOOL_TYPE_MOUSE;
            MotionEvent.PointerCoords pc = new MotionEvent.PointerCoords();
            pc.x = x;
            pc.y = y;
            pc.setAxisValue(MotionEvent.AXIS_VSCROLL, -amount);
            long now = SystemClock.uptimeMillis();
            MotionEvent e = MotionEvent.obtain(now, now, MotionEvent.ACTION_SCROLL, 1, new MotionEvent.PointerProperties[]{pp},
                    new MotionEvent.PointerCoords[]{pc}, 0, 0, 1f, 1f, 0, 0, InputDevice.SOURCE_MOUSE, 0);
            presentation.getWindow().getDecorView().dispatchGenericMotionEvent(e);
            e.recycle();
        });
    }

    void key(KeyEvent e) {
        if (isRemote) { if (remote >= 0) WindowLink.key(remote, e); return; }
        act.runOnUiThread(() -> { if (presentation != null) presentation.getWindow().getDecorView().dispatchKeyEvent(e); });
    }

    void runOnUi(Runnable r) { act.runOnUiThread(r); }

    private volatile Surface curXrSurface;
    private volatile int curXrW, curXrH;

    /** Switches the virtual display directly onto a zero-copy GPU SurfaceTexture at full WebXR resolution. */
    void enterXrMode(final Surface xrSurface, final int xrW, final int xrH) {
        if (isRemote || released || xrSurface == null) return;
        curXrSurface = xrSurface;
        curXrW = xrW;
        curXrH = xrH;
        act.runOnUiThread(() -> {
            if (released) return;
            try {
                display.resize(xrW, xrH, 160); // dpi=160 -> devicePixelRatio=1.0 so CSS pixels == hardware pixels 1:1
                display.setSurface(xrSurface);
                if (presentation != null && presentation.getWindow() != null) {
                    presentation.getWindow().setLayout(xrW, xrH);
                    presentation.getWindow().getDecorView().invalidate();
                }
            } catch (Throwable ignored) { }
        });
    }

    /** Restores the virtual display back to normal ImageReader browsing resolution. */
    void exitXrMode() {
        if (released || isRemote) return;
        curXrSurface = null;
        act.runOnUiThread(() -> {
            if (released) return;
            try {
                display.resize(w, h, 240);
                display.setSurface(reader.getSurface());
                if (presentation != null && presentation.getWindow() != null) {
                    presentation.getWindow().setLayout(w, h);
                    presentation.getWindow().getDecorView().invalidate();
                }
            } catch (Throwable ignored) { }
        });
    }

    /** Re-binds the active VirtualDisplay surface & forces a fresh compositor draw after activity pause/resume. */
    void wakeDisplay() {
        if (released || isRemote) return;
        final Surface xs = curXrSurface;
        final int xw = curXrW, xh = curXrH;
        act.runOnUiThread(() -> {
            if (released) return;
            try {
                if (xs != null && xs.isValid()) {
                    display.resize(xw > 0 ? xw : w, xh > 0 ? xh : h, 160);
                    display.setSurface(xs);
                } else {
                    display.setSurface(reader.getSurface());
                }
                if (presentation != null && presentation.getWindow() != null) {
                    View dv = presentation.getWindow().getDecorView();
                    dv.requestLayout();
                    dv.invalidate();
                }
            } catch (Throwable ignored) { }
        });
    }

    void release() {
        released = true;
        if (isRemote) {
            if (remote >= 0) WindowLink.close(remote);
            remote = -1;
            new Handler(thread.getLooper()).postDelayed(() -> { try { reader.close(); } catch (Exception ignored) { } thread.quitSafely(); }, 300);
            return;
        }
        act.runOnUiThread(() -> {
            try { if (presentation != null) presentation.dismiss(); } catch (Exception ignored) { }
            presentation = null;
            try { display.release(); } catch (Exception ignored) { }
            try { reader.close(); } catch (Exception ignored) { }
            thread.quitSafely();
        });
    }
}
