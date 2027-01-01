package com.stormwiwormpi.metulas;

import android.content.Context;
import android.graphics.Bitmap;
import android.graphics.PixelFormat;
import android.graphics.SurfaceTexture;
import android.opengl.GLES11Ext;
import android.opengl.GLES20;
import android.opengl.GLSurfaceView;
import android.opengl.GLUtils;
import android.view.MotionEvent;
import android.view.Surface;

import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.FloatBuffer;

import javax.microedition.khronos.egl.EGLConfig;
import javax.microedition.khronos.opengles.GL10;

/**
 * Valve's SteamVR windows in one ordinary Android window, for the menu that hangs over a game which has nothing of Metulas in it.
 * Lays the windows of the page (SteamUi.layers) flat, where the player would see them around the dashboard, and sends touches back to them.
 */
final class SteamFlat extends GLSurfaceView implements GLSurfaceView.Renderer {
    private static final int N = SteamUi.N;
    private static final String VS = "attribute vec2 aP; attribute vec2 aT; uniform mat4 uM; varying vec2 vT; void main(){ gl_Position=vec4(aP,0.,1.); vT=(uM*vec4(aT,0.,1.)).xy; }";
    private static final String FS_PAGE = "#extension GL_OES_EGL_image_external : require\nprecision highp float; varying vec2 vT; uniform samplerExternalOES uT; uniform vec4 uC; void main(){ gl_FragColor=texture2D(uT,vT)*vec4(uC.rgb*uC.a,uC.a); }";
    private static final String FS_OWN = "precision highp float; varying vec2 vT; uniform sampler2D uT; uniform vec4 uC; void main(){ gl_FragColor=texture2D(uT,vT)*vec4(uC.rgb*uC.a,uC.a); }";

    private final Shell shell;
    private final SteamUi ui;
    private final FloatBuffer buf = ByteBuffer.allocateDirect(4 * 4 * 4).order(ByteOrder.nativeOrder()).asFloatBuffer();
    private final float[] mat = new float[16], one = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    private volatile boolean waiting, haveFrame, ownDirty = true;
    private int page, own, pPage, pOwn, vw = 1, vh = 1;
    private SurfaceTexture st;
    private Surface surface;

    /** One window: its colour, its place on the page and where it lies in this view (-1..1, y up). */
    private static final class Win { int own; boolean hit; float a, r, g, b, sx, sy, sw, sh, x0, x1, y0, y1; }
    private volatile Win[] wins = new Win[0];
    private float[] seen;
    private float cx, cy, k;                  // where the view looks and how big

    SteamFlat(Context c, Shell shell, SteamUi ui) {
        super(c);
        this.shell = shell;
        this.ui = ui;
        setEGLContextClientVersion(2);
        setEGLConfigChooser(8, 8, 8, 8, 0, 0);
        getHolder().setFormat(PixelFormat.TRANSLUCENT);
        setZOrderOnTop(true);
        setRenderer(this);
        setRenderMode(RENDERMODE_WHEN_DIRTY);
        setFocusable(true);
    }

    /** Once per frame on the UI thread: draws again when something changed. */
    void tick(boolean own) {
        if (own) ownDirty = true;
        final float[] l = ui.layers();
        if (l != seen) { seen = l; place(l); requestRender(); }
        else if (waiting || own) requestRender();
    }

    // ------------------------------------------------------------------ where the windows are

    private void place(float[] l) {
        final int n = l.length / N;
        int main = -1; float most = 0;
        for (int i = 0; i < n; i++) {                                           // the biggest window in the room is what we look at
            final int o = i * N;
            if ((Math.round(l[o + 1]) >> 4 & 3) != 0 || l[o + 2] < .05f) continue;
            final float s = (float) Math.sqrt(l[o + 16] * l[o + 16] + l[o + 17] * l[o + 17] + l[o + 18] * l[o + 18]), area = (l[o + 9] - l[o + 8]) * (l[o + 11] - l[o + 10]) * s * s;
            if (area > most) { most = area; main = i; }
        }
        if (main < 0) { wins = new Win[0]; return; }
        final float[] c = point(l, main * N, (l[main * N + 8] + l[main * N + 9]) / 2, (l[main * N + 10] + l[main * N + 11]) / 2), e = ui.head();
        float fx = c[0] - e[0], fy = c[1] - e[1], fz = c[2] - e[2], d = (float) Math.sqrt(fx * fx + fy * fy + fz * fz);
        if (d < .3f) return;
        fx /= d; fy /= d; fz /= d;
        final float h = Math.max(1e-3f, (float) Math.hypot(fx, fz)), rx = -fz / h, rz = fx / h;                  // to the right, level
        final float ux = -rz * fy, uy = rz * fx - rx * fz, uz = rx * fy;                                         // up = right x forward
        final java.util.ArrayList<Win> out = new java.util.ArrayList<>();
        float x0 = 9, x1 = -9, y0 = 9, y1 = -9;
        for (int i = 0; i < n; i++) {
            final int o = i * N, fl = Math.round(l[o + 1]);
            if ((fl >> 4 & 3) != 0 || (fl & 4) != 0 || (fl & 2) != 0 || l[o + 2] < .02f) continue;               // what hangs on a hand and the bars to drag windows with have no use here
            final Win w = new Win();
            w.hit = (fl & 1) != 0; w.own = fl >> 6 & 15; w.a = l[o + 2]; w.r = l[o + 3]; w.g = l[o + 4]; w.b = l[o + 5];
            w.sx = l[o + 12]; w.sy = l[o + 13]; w.sw = l[o + 14]; w.sh = l[o + 15];
            final float[] p = point(l, o, (l[o + 8] + l[o + 9]) / 2, (l[o + 10] + l[o + 11]) / 2);
            final float px = p[0] - e[0], py = p[1] - e[1], pz = p[2] - e[2], z = px * fx + py * fy + pz * fz, x = px * rx + pz * rz, y = px * ux + py * uy + pz * uz, far = (float) Math.hypot(x, z);
            if (z < .1f) continue;
            final float sc = (float) Math.sqrt(l[o + 16] * l[o + 16] + l[o + 17] * l[o + 17] + l[o + 18] * l[o + 18]) / far, w2 = (l[o + 9] - l[o + 8]) * sc / 2, h2 = (l[o + 11] - l[o + 10]) * sc / 2, ang = (float) Math.atan2(x, z);
            w.x0 = ang - w2; w.x1 = ang + w2; w.y0 = y / far - h2; w.y1 = y / far + h2;                          // the round wall of windows, rolled out
            if (w.hit) { x0 = Math.min(x0, w.x0); x1 = Math.max(x1, w.x1); y0 = Math.min(y0, w.y0 - .035f); y1 = Math.max(y1, w.y1); }     // hints come and go, they get a strip at the bottom
            out.add(w);
        }
        if (out.isEmpty() || x1 < x0) { wins = new Win[0]; return; }
        final float asp = vw / (float) vh, want = Math.min(asp * 1.96f / (x1 - x0), 1.96f / (y1 - y0)), mx = (x0 + x1) / 2, my = (y0 + y1) / 2;      // everything fits
        final float s = k == 0 ? 1f : .25f;
        cx += (mx - cx) * s; cy += (my - cy) * s; k += (want - k) * s;
        if (Math.abs(want - k) + Math.abs(mx - cx) + Math.abs(my - cy) > .004f) seen = null;                    // not there yet: once more in the next frame
        for (Win w : out) { w.x0 = (w.x0 - cx) * k / asp; w.x1 = (w.x1 - cx) * k / asp; w.y0 = (w.y0 - cy) * k; w.y1 = (w.y1 - cy) * k; }
        wins = out.toArray(new Win[0]);
    }

    /** A point of a window (its own metres) in the room; the window can be curved and tilted. */
    private static float[] point(float[] l, int o, float x, float y) {
        final float R = l[o + 6], p = l[o + 7], cp = (float) Math.cos(p), sp = (float) Math.sin(p);
        float lx, ly = y * cp, lz = y * sp;
        if (R > 0) { final float a = x / R, sa = (float) Math.sin(a), ca = (float) Math.cos(a), z = lz; lx = R * sa - z * sa; lz = R * (1 - ca) + z * ca; } else lx = x;
        final int m = o + 16;
        return new float[]{l[m] * lx + l[m + 3] * ly + l[m + 6] * lz + l[m + 9], l[m + 1] * lx + l[m + 4] * ly + l[m + 7] * lz + l[m + 10], l[m + 2] * lx + l[m + 5] * ly + l[m + 8] * lz + l[m + 11]};
    }

    // ------------------------------------------------------------------ drawing (GL thread)

    private static int program(String fs) {
        final int p = GLES20.glCreateProgram();
        for (int i = 0; i < 2; i++) {
            final int s = GLES20.glCreateShader(i == 0 ? GLES20.GL_VERTEX_SHADER : GLES20.GL_FRAGMENT_SHADER);
            GLES20.glShaderSource(s, i == 0 ? VS : fs);
            GLES20.glCompileShader(s);
            GLES20.glAttachShader(p, s);
        }
        GLES20.glBindAttribLocation(p, 0, "aP");
        GLES20.glBindAttribLocation(p, 1, "aT");
        GLES20.glLinkProgram(p);
        return p;
    }

    @Override public void onSurfaceCreated(GL10 gl, EGLConfig config) {
        final int[] t = new int[2];
        GLES20.glGenTextures(2, t, 0);
        page = t[0]; own = t[1];
        for (int i = 0; i < 2; i++) {
            final int k = i == 0 ? GLES11Ext.GL_TEXTURE_EXTERNAL_OES : GLES20.GL_TEXTURE_2D;
            GLES20.glBindTexture(k, t[i]);
            GLES20.glTexParameteri(k, GLES20.GL_TEXTURE_MIN_FILTER, GLES20.GL_LINEAR);
            GLES20.glTexParameteri(k, GLES20.GL_TEXTURE_MAG_FILTER, GLES20.GL_LINEAR);
            GLES20.glTexParameteri(k, GLES20.GL_TEXTURE_WRAP_S, GLES20.GL_CLAMP_TO_EDGE);
            GLES20.glTexParameteri(k, GLES20.GL_TEXTURE_WRAP_T, GLES20.GL_CLAMP_TO_EDGE);
        }
        pPage = program(FS_PAGE); pOwn = program(FS_OWN);
        haveFrame = false;
        ownDirty = true;
        st = new SurfaceTexture(page);
        st.setDefaultBufferSize(SteamUi.PX_W, SteamUi.PX_H);
        st.setOnFrameAvailableListener(s -> waiting = true);
        surface = new Surface(st);
        ui.flat(surface);
    }

    @Override public void onSurfaceChanged(GL10 gl, int w, int h) {
        vw = Math.max(1, w); vh = Math.max(1, h);
        GLES20.glViewport(0, 0, w, h);
        seen = null; k = 0;
    }

    @Override public void onDrawFrame(GL10 gl) {
        GLES20.glClearColor(0, 0, 0, 0);
        GLES20.glClear(GLES20.GL_COLOR_BUFFER_BIT);
        if (waiting) { waiting = false; try { st.updateTexImage(); st.getTransformMatrix(mat); haveFrame = true; } catch (Throwable ignored) { } }
        if (!haveFrame) return;
        GLES20.glEnable(GLES20.GL_BLEND);
        GLES20.glBlendFunc(GLES20.GL_ONE, GLES20.GL_ONE_MINUS_SRC_ALPHA);
        for (Win w : wins) {
            final boolean mine = w.own > 0;
            float u0, v0, u1, v1;                                               // left, top, right, bottom of its picture, 0..1 from the top
            if (mine) {
                final Bitmap b = shell.panelBitmap(w.own - 1);
                if (b == null || b.isRecycled()) continue;
                GLES20.glBindTexture(GLES20.GL_TEXTURE_2D, own);
                if (ownDirty) synchronized (b) { GLUtils.texImage2D(GLES20.GL_TEXTURE_2D, 0, b, 0); }
                u0 = v0 = 0; u1 = Math.min(1f, shell.overlaySlotW() / b.getWidth()); v1 = Math.min(1f, shell.overlaySlotH() / b.getHeight());
            } else {
                GLES20.glBindTexture(GLES11Ext.GL_TEXTURE_EXTERNAL_OES, page);
                u0 = w.sx / SteamUi.W; u1 = (w.sx + w.sw) / SteamUi.W; v0 = w.sy / SteamUi.H; v1 = (w.sy + w.sh) / SteamUi.H;
            }
            buf.clear();
            for (int q = 0; q < 4; q++) {
                final boolean right = (q & 1) != 0, top = q > 1; final float v = top ? v0 : v1;
                buf.put(right ? w.x1 : w.x0).put(top ? w.y1 : w.y0).put(right ? u1 : u0).put(mine ? v : 1 - v);     // the page's texture stands upside down
            }
            final int p = mine ? pOwn : pPage;
            GLES20.glUseProgram(p);
            GLES20.glUniformMatrix4fv(GLES20.glGetUniformLocation(p, "uM"), 1, false, mine ? one : mat, 0);
            GLES20.glUniform4f(GLES20.glGetUniformLocation(p, "uC"), w.r, w.g, w.b, w.a);
            buf.position(0); GLES20.glVertexAttribPointer(0, 2, GLES20.GL_FLOAT, false, 16, buf); GLES20.glEnableVertexAttribArray(0);
            buf.position(2); GLES20.glVertexAttribPointer(1, 2, GLES20.GL_FLOAT, false, 16, buf); GLES20.glEnableVertexAttribArray(1);
            GLES20.glDrawArrays(GLES20.GL_TRIANGLE_STRIP, 0, 4);
        }
        ownDirty = false;
    }

    /** The page's picture goes back to where it came from. */
    void close() { ui.flat(null); }

    // ------------------------------------------------------------------ touch

    private Win held;
    private final float[] uv = new float[2];

    private static boolean within(Win w, float x, float y, float[] uv, boolean any) {
        if (!any && (x < w.x0 || x > w.x1 || y < w.y0 || y > w.y1)) return false;
        uv[0] = (x - w.x0) / (w.x1 - w.x0); uv[1] = (w.y1 - y) / (w.y1 - w.y0);
        return true;
    }

    private boolean point(MotionEvent e, boolean down, float scroll) {
        final float x = e.getX() / getWidth() * 2 - 1, y = 1 - e.getY() / getHeight() * 2;
        Win w = held;
        if (w != null) within(w, x, y, uv, true);
        else {
            final Win[] all = wins;
            for (int i = all.length - 1; i >= 0 && w == null; i--) if (all[i].hit && all[i].a > .1f && within(all[i], x, y, uv, false)) w = all[i];
        }
        if (down && held == null) held = w;
        if (!down) held = null;
        if (w == null) { shell.renderPointer(-1, 0, 0, down, scroll); return false; }
        if (w.own > 0) shell.renderPointer(w.own - 1, uv[0] * shell.overlaySlotW(), uv[1] * shell.overlaySlotH(), down, scroll);
        else shell.renderPointer(64, w.sx + uv[0] * w.sw, w.sy + uv[1] * w.sh, down, scroll);
        return true;
    }

    @Override public boolean onTouchEvent(MotionEvent e) {
        final int a = e.getActionMasked();
        if (a == MotionEvent.ACTION_DOWN && !point(e, false, 0)) return true;
        point(e, a == MotionEvent.ACTION_DOWN || a == MotionEvent.ACTION_MOVE && held != null, 0);
        return true;
    }
    @Override public boolean onHoverEvent(MotionEvent e) {
        if (e.getActionMasked() == MotionEvent.ACTION_HOVER_EXIT) { if (held == null) shell.renderPointer(-1, 0, 0, false, 0); } else point(e, held != null, 0);
        return true;
    }
    @Override public boolean onGenericMotionEvent(MotionEvent e) {
        if (e.getActionMasked() != MotionEvent.ACTION_SCROLL) return super.onGenericMotionEvent(e);
        point(e, held != null, e.getAxisValue(MotionEvent.AXIS_VSCROLL));
        return true;
    }
}
