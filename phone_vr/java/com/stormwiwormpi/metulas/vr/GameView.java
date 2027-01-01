package com.stormwiwormpi.metulas.vr;

import android.app.Activity;
import android.app.Application;
import android.content.Intent;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.PixelFormat;
import android.graphics.RectF;
import android.graphics.Typeface;
import android.os.Build;
import android.os.Bundle;
import android.os.VibrationEffect;
import android.os.Vibrator;
import android.util.DisplayMetrics;
import android.view.Display;
import android.view.Gravity;
import android.view.InputDevice;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.Surface;
import android.view.SurfaceHolder;
import android.view.SurfaceView;
import android.view.View;
import android.view.Window;
import android.view.WindowManager;
import android.widget.FrameLayout;

import java.lang.reflect.InvocationHandler;
import java.lang.reflect.InvocationTargetException;
import java.lang.reflect.Method;
import java.lang.reflect.Proxy;

/**
 * What the phone shows while a VR game runs in Metulas: the game's picture, and on it the buttons of two Touch controllers. Lives inside the game's
 * own process (libmetulas_xr.so carries this class), in a window over the game's activity.
 */
public final class GameView {
    static native void nSurface(Surface s);
    static native void nPause(boolean paused);
    static native void nScreen(int w, int h, int rotation, float hz);
    static native void nLook(float yaw, float pitch);
    static native void nStick(int hand, float x, float y);
    static native void nAnalog(int hand, float trigger, float grip);
    static native void nButtons(int bits);
    static native void nPoint(boolean on, float x, float y);
    static native void nReach(int hand, float x, float y, float z, float yaw, float pitch);
    static native void nMode(boolean gyro, boolean viewer, float[] lens);
    static native void nRecenter();
    static native void nPad(boolean used);
    /** The Metulas menu over the game: 1 opens or closes it, 0 asks. 0 = it can't show in this game now, 1 = closed, 2 = open, 3 = it is a window of Metulas. */
    static native int nMenu(int toggle);
    static native boolean nHit(float x, float y);

    static final int A = 1, B = 2, X = 4, Y = 8, MENU = 16, LS = 32, RS = 64;
    private static final String METULAS = "com.stormwiwormpi.metulas";
    private static final int GLASS = 0xB814171C, EDGE = 0x2EFFFFFF, ACCENT = 0xFF0A78F0, TEXT = 0xFFF2F4F7, DIM = 0xFFB8BEC8;

    private final Activity act;
    private FrameLayout root;
    private Pad pad;
    private volatile boolean picture, ended;
    private boolean menu;           // the Metulas menu is open over the game: a finger works in it
    private boolean gyro = true, viewer, pads = true, hidden;
    private float[] lens = {63, .14f, .04f, 1, 0, .55f, .82f};
    private boolean resumed = true;

    /** Called by the runtime when the game asks for a headset, on any thread. */
    static GameView open(Activity a) {
        final GameView v = new GameView(a);
        v.screen();
        a.runOnUiThread(v::build);
        return v;
    }

    private GameView(Activity a) {
        act = a;
        Intent i = a.getIntent();
        if (i != null) try {
            gyro = i.getBooleanExtra("metulas.gyro", true);
            viewer = i.getBooleanExtra("metulas.viewer", false);
            pads = i.getBooleanExtra("metulas.pads", true);
            float[] l = i.getFloatArrayExtra("metulas.lens");
            if (l != null && l.length >= 7) lens = l;
        } catch (Throwable ignored) { }
        nMode(gyro, viewer, lens);
    }

    @SuppressWarnings("deprecation")
    private void screen() {
        try {
            Display d = act.getWindowManager().getDefaultDisplay();
            DisplayMetrics m = new DisplayMetrics();
            d.getRealMetrics(m);
            int r = d.getRotation();
            nScreen(m.widthPixels, m.heightPixels, m.widthPixels >= m.heightPixels ? r : Surface.ROTATION_90, d.getRefreshRate());
        } catch (Throwable t) { nScreen(1920, 1080, 1, 60); }
    }

    private void build() {
        try {
            // phones hold a VR game sideways; games made for headsets do not say so themselves
            act.setRequestedOrientation(android.content.pm.ActivityInfo.SCREEN_ORIENTATION_SENSOR_LANDSCAPE);
            act.getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
            immersive(act.getWindow().getDecorView());
        } catch (Throwable ignored) { }
        act.getApplication().registerActivityLifecycleCallbacks(new Application.ActivityLifecycleCallbacks() {
            @Override public void onActivityCreated(Activity a, Bundle b) { }
            @Override public void onActivityStarted(Activity a) { }
            @Override public void onActivityResumed(Activity a) { if (a == act) { resumed = true; if (pad != null) pad.invalidate(); nPause(false); immersive(act.getWindow().getDecorView()); } }
            @Override public void onActivityPaused(Activity a) { if (a == act) { resumed = false; if (pad != null) pad.releaseAll(); nPause(true); } }
            @Override public void onActivityStopped(Activity a) { }
            @Override public void onActivitySaveInstanceState(Activity a, Bundle b) { }
            @Override public void onActivityDestroyed(Activity a) { if (a == act) { act.getApplication().unregisterActivityLifecycleCallbacks(this); close(); } }
        });
        gamepad();
        attach(0);
    }

    private void attach(int tries) {
        if (root != null || act.isFinishing() || act.isDestroyed()) return;
        View decor = act.getWindow() == null ? null : act.getWindow().getDecorView();
        if (decor == null || decor.getWindowToken() == null) { if (tries < 200) new android.os.Handler(android.os.Looper.getMainLooper()).postDelayed(() -> attach(tries + 1), 40); return; }
        FrameLayout f = new FrameLayout(act);
        f.setBackgroundColor(0xFF000000);
        SurfaceView sv = new SurfaceView(act);
        sv.getHolder().addCallback(new SurfaceHolder.Callback() {
            @Override public void surfaceCreated(SurfaceHolder h) { }
            @Override public void surfaceChanged(SurfaceHolder h, int format, int w, int hh) {
                float hz = 60; int rot = 1;
                try { Display d = act.getWindowManager().getDefaultDisplay(); hz = d.getRefreshRate(); rot = d.getRotation(); } catch (Throwable ignored) { }
                if (w >= hh) nScreen(w, hh, rot, hz);
                nSurface(h.getSurface());
            }
            @Override public void surfaceDestroyed(SurfaceHolder h) { nSurface(null); }
        });
        pad = new Pad();
        f.addView(sv, new FrameLayout.LayoutParams(-1, -1));
        f.addView(pad, new FrameLayout.LayoutParams(-1, -1));
        WindowManager.LayoutParams lp = new WindowManager.LayoutParams(-1, -1, WindowManager.LayoutParams.TYPE_APPLICATION_PANEL,
                WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE | WindowManager.LayoutParams.FLAG_LAYOUT_IN_SCREEN | WindowManager.LayoutParams.FLAG_LAYOUT_NO_LIMITS
                        | WindowManager.LayoutParams.FLAG_HARDWARE_ACCELERATED | WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON, PixelFormat.TRANSLUCENT);
        lp.token = decor.getWindowToken();
        lp.gravity = Gravity.TOP | Gravity.START;
        if (Build.VERSION.SDK_INT >= 28) lp.layoutInDisplayCutoutMode = WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES;
        try { act.getWindowManager().addView(f, lp); root = f; immersive(f); } catch (Throwable t) { android.util.Log.e("MetulasVR", "window", t); }
    }

    private void close() {
        if (root != null) try { act.getWindowManager().removeViewImmediate(root); } catch (Throwable ignored) { }
        root = null;
    }

    @SuppressWarnings("deprecation")
    private static void immersive(View v) {
        v.setSystemUiVisibility(View.SYSTEM_UI_FLAG_LAYOUT_STABLE | View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION | View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN
                | View.SYSTEM_UI_FLAG_FULLSCREEN | View.SYSTEM_UI_FLAG_HIDE_NAVIGATION | View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY);
    }

    /** The first picture is there. */
    void onPicture() { picture = true; if (later) { later = false; act.runOnUiThread(this::home); } if (pad != null) pad.postInvalidate(); }

    /** The game says it is done. */
    void onEnded() { ended = true; act.runOnUiThread(this::toMetulas); }

    void buzz(int hand, float strength, long ms) {
        try {
            Vibrator v = (Vibrator) act.getSystemService(android.content.Context.VIBRATOR_SERVICE);
            if (v != null && v.hasVibrator()) v.vibrate(VibrationEffect.createOneShot(Math.max(8, Math.min(ms, 400)), Math.max(1, Math.min(255, (int) (strength * 160)))));
        } catch (Throwable ignored) { }       // a game without the vibrate permission stays quiet
    }

    /** The menu over the game opened or closed (also from inside it, with Resume). */
    void onMenu(boolean on) { act.runOnUiThread(() -> { menu = on; if (pad != null) pad.releaseAll(); }); }

    /** The Metulas button: the menu opens over the game. Only when it can't (Metulas isn't running, or the game shows nothing) this goes to Metulas itself. */
    private void home() {
        int m = ended ? 0 : nMenu(1);
        if (m == 3) try {           // the real SteamVR menu
            act.startActivity(new Intent().setClassName(METULAS, METULAS + ".OverlayActivity").putExtra("in_game_pkg", act.getPackageName()).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_NO_ANIMATION));
            return;
        } catch (Throwable t) { m = 0; }
        if (m != 0) return;
        if (!ended && !picture && !later) { later = true; return; }          // still loading: it opens with the first picture. Pressed again it goes to Metulas
        later = false;
        toMetulas();
    }
    private volatile boolean later;
    private void back() {
        padBits |= B; send();
        new android.os.Handler(android.os.Looper.getMainLooper()).postDelayed(() -> { padBits &= ~B; send(); }, 90);
    }

    /** Back to Metulas; the game waits behind it, and Metulas offers to resume it. */
    private void toMetulas() {
        try {
            Intent i = new Intent().setClassName(METULAS, METULAS + ".MainActivity").addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_REORDER_TO_FRONT)
                    .addFlags(Intent.FLAG_ACTIVITY_NO_ANIMATION);
            if (!ended) i.putExtra("metulas_in_game", act.getPackageName());        // ReturnService.EXTRA_IN_GAME: Metulas shows the game's card with Resume
            act.startActivity(i);
        } catch (Throwable t) { act.moveTaskToBack(true); }
    }

    // ---------------------------------------------------------------- a real gamepad

    private float padT0, padT1, padG0, padG1;
    private int padBits;

    private void gamepad() {
        final Window w = act.getWindow();
        final Window.Callback before = w.getCallback();
        if (before == null) return;
        InvocationHandler h = new InvocationHandler() {
            @Override public Object invoke(Object p, Method m, Object[] a) throws Throwable {
                if (a != null && a.length == 1) {
                    if (a[0] instanceof KeyEvent && m.getName().equals("dispatchKeyEvent") && key((KeyEvent) a[0])) return true;
                    if (a[0] instanceof MotionEvent && m.getName().equals("dispatchGenericMotionEvent") && axes((MotionEvent) a[0])) return true;
                }
                try { return m.invoke(before, a); } catch (InvocationTargetException e) { throw e.getCause(); }
            }
        };
        w.setCallback((Window.Callback) Proxy.newProxyInstance(Window.Callback.class.getClassLoader(), new Class<?>[]{Window.Callback.class}, h));
        if (Build.VERSION.SDK_INT >= 33) try {          // games made for Android 16 get no Back key any more, only this call
            act.getOnBackInvokedDispatcher().registerOnBackInvokedCallback(android.window.OnBackInvokedDispatcher.PRIORITY_OVERLAY, () -> { if (menu) back(); else home(); });
        } catch (Throwable ignored) { }
    }

    private boolean key(KeyEvent e) {
        int c = e.getKeyCode(), bit = 0; boolean down = e.getAction() == KeyEvent.ACTION_DOWN;
        if (c == KeyEvent.KEYCODE_BACK && (e.getSource() & InputDevice.SOURCE_GAMEPAD) != InputDevice.SOURCE_GAMEPAD) { if (!down) { if (menu) back(); else home(); } return true; }
        if (!KeyEvent.isGamepadButton(c)) return false;
        nPad(true);
        switch (c) {
            case KeyEvent.KEYCODE_BUTTON_A: bit = A; break;
            case KeyEvent.KEYCODE_BUTTON_B: bit = B; break;
            case KeyEvent.KEYCODE_BUTTON_X: bit = X; break;
            case KeyEvent.KEYCODE_BUTTON_Y: bit = Y; break;
            case KeyEvent.KEYCODE_BUTTON_START: bit = MENU; break;
            case KeyEvent.KEYCODE_BUTTON_THUMBL: bit = LS; break;
            case KeyEvent.KEYCODE_BUTTON_THUMBR: bit = RS; break;
            case KeyEvent.KEYCODE_BUTTON_L1: padG0 = down ? 1 : 0; break;
            case KeyEvent.KEYCODE_BUTTON_R1: padG1 = down ? 1 : 0; break;
            case KeyEvent.KEYCODE_BUTTON_L2: padT0 = down ? 1 : 0; break;
            case KeyEvent.KEYCODE_BUTTON_R2: padT1 = down ? 1 : 0; break;
            case KeyEvent.KEYCODE_BUTTON_SELECT: case KeyEvent.KEYCODE_BUTTON_MODE: if (!down) home(); return true;
            default: return true;
        }
        padBits = down ? padBits | bit : padBits & ~bit;
        send();
        return true;
    }

    private float lookX, lookY;
    private final Runnable looking = new Runnable() {
        @Override public void run() { if (lookX == 0 && lookY == 0 || pad == null) return; nLook(-lookX * .03f, lookY * .022f); pad.postOnAnimation(this); }
    };
    private static float dead(float v) { return Math.abs(v) < .14f ? 0 : (v - Math.signum(v) * .14f) / .86f; }
    private boolean axes(MotionEvent e) {
        if ((e.getSource() & InputDevice.SOURCE_JOYSTICK) != InputDevice.SOURCE_JOYSTICK) return false;
        nStick(0, dead(e.getAxisValue(MotionEvent.AXIS_X)), -dead(e.getAxisValue(MotionEvent.AXIS_Y)));
        float rx = dead(e.getAxisValue(MotionEvent.AXIS_Z)), ry = -dead(e.getAxisValue(MotionEvent.AXIS_RZ));
        nStick(1, menu ? 0 : rx, menu ? 0 : ry);
        if (menu && lookX == 0 && lookY == 0 && (rx != 0 || ry != 0) && pad != null) pad.postOnAnimation(looking);
        lookX = menu ? rx : 0; lookY = menu ? ry : 0;           // in the menu the right stick turns the head, and the hand with it
        nPad(true);
        padT0 = Math.max(e.getAxisValue(MotionEvent.AXIS_LTRIGGER), e.getAxisValue(MotionEvent.AXIS_BRAKE));
        padT1 = Math.max(e.getAxisValue(MotionEvent.AXIS_RTRIGGER), e.getAxisValue(MotionEvent.AXIS_GAS));
        send();
        return true;
    }

    /** The buttons on the screen and a gamepad's together. */
    private void send() {
        float t0 = padT0, t1 = padT1, g0 = padG0, g1 = padG1; int b = padBits;
        if (pad != null) { t0 = Math.max(t0, pad.held(Pad.TRIG_L)); t1 = Math.max(t1, Math.max(pad.held(Pad.TRIG_R), pad.tapping ? 1 : 0)); g0 = Math.max(g0, pad.held(Pad.GRIP_L)); g1 = Math.max(g1, pad.held(Pad.GRIP_R)); b |= pad.bits(); }
        nAnalog(0, t0, g0); nAnalog(1, t1, g1); nButtons(b);
    }

    // ---------------------------------------------------------------- the buttons on the screen

    private final class Pad extends View {
        static final int HOME = 0, BMENU = 1, TOUCH = 2, CTRL = 3, CENTER = 4, VIEWER = 5, HIDE = 6, GYRO = 7, TRIG_L = 8, GRIP_L = 9, TRIG_R = 10, GRIP_R = 11, BX = 12, BY = 13, BA = 14, BB = 15, STICK_L = 16, STICK_R = 17, HAND_L = 18, HAND_R = 19, N = 20;
        final RectF[] r = new RectF[N];
        final int[] by = new int[N];                    // which finger holds it, -1 none
        final float[][] knob = new float[2][2];
        final long[] stickUp = new long[2]; final boolean[] click = new boolean[2]; final float[][] stickAt = new float[2][2];
        final Paint p = new Paint(Paint.ANTI_ALIAS_FLAG);
        final float dp;
        final Path path = new Path();
        int look = -1, handDrag = -1; float lx, ly, downX, downY; long downAt; boolean moved, tapping;
        long lastTouch;

        Pad() {
            super(act);
            dp = Math.min(act.getResources().getDisplayMetrics().density, 4f);
            for (int i = 0; i < N; i++) { r[i] = new RectF(); by[i] = -1; }
            p.setTypeface(Typeface.create("sans-serif-medium", Typeface.NORMAL));
        }

        float held(int i) { return by[i] >= 0 ? 1 : 0; }
        int bits() { return (by[BA] >= 0 ? A : 0) | (by[BB] >= 0 ? B : 0) | (by[BX] >= 0 ? GameView.X : 0) | (by[BY] >= 0 ? GameView.Y : 0) | (by[BMENU] >= 0 ? menu ? B : MENU : 0) | (click[0] ? LS : 0) | (click[1] ? RS : 0); }

        @Override protected void onSizeChanged(int w, int h, int ow, int oh) {
            float m = 16 * dp, s = 46 * dp, g = 8 * dp, k = Math.min(1, h / (360 * dp));
            float side = Math.max(m, 0);
            if (Build.VERSION.SDK_INT >= 28 && getRootWindowInsets() != null && getRootWindowInsets().getDisplayCutout() != null) side = Math.max(side, Math.max(getRootWindowInsets().getDisplayCutout().getSafeInsetLeft(), getRootWindowInsets().getDisplayCutout().getSafeInsetRight()) + 4 * dp);
            r[HOME].set(side, 12 * dp, side + s, 12 * dp + s);
            r[BMENU].set(r[HOME].right + g, 12 * dp, r[HOME].right + g + s, 12 * dp + s);
            float c = w / 2f, tw = 118 * dp;
            r[TOUCH].set(c - tw, 12 * dp, c, 12 * dp + s); r[CTRL].set(c, 12 * dp, c + tw, 12 * dp + s);
            float x = w - side;
            for (int i : new int[]{HIDE, VIEWER, GYRO, CENTER}) { r[i].set(x - s, 12 * dp, x, 12 * dp + s); x -= s + g; }
            float st = 126 * dp * k, by0 = h - m;
            r[STICK_L].set(side, by0 - st, side + st, by0); r[STICK_R].set(w - side - st, by0 - st, w - side, by0);
            float ty = by0 - st - g - 50 * dp;
            r[TRIG_L].set(side, ty, side + 104 * dp, ty + 50 * dp); r[GRIP_L].set(side + 112 * dp, ty, side + 180 * dp, ty + 50 * dp);
            r[TRIG_R].set(w - side - 104 * dp, ty, w - side, ty + 50 * dp); r[GRIP_R].set(w - side - 180 * dp, ty, w - side - 112 * dp, ty + 50 * dp);
            float bx = side + st + 10 * dp, b = 50 * dp;
            r[BY].set(bx, by0 - 2 * b - g, bx + b, by0 - b - g); r[BX].set(bx, by0 - b, bx + b, by0);
            bx = w - side - st - 10 * dp - b;
            r[BB].set(bx, by0 - 2 * b - g, bx + b, by0 - b - g); r[BA].set(bx, by0 - b, bx + b, by0);
            float hx = side + st + 10 * dp + b + 10 * dp;
            r[HAND_L].set(hx, by0 - b, hx + 74 * dp, by0); r[HAND_R].set(w - hx - 74 * dp, by0 - b, w - hx, by0);
        }

        boolean shown(int i) {
            if (!resumed) return false;             // the SteamVR menu lies over the game
            if (hidden || viewer) return i == HIDE && !viewer || i == VIEWER && viewer && android.os.SystemClock.uptimeMillis() - lastTouch < 3000 || i == HOME && viewer && android.os.SystemClock.uptimeMillis() - lastTouch < 3000;
            if (menu) return i == HOME || i == BMENU || i >= CENTER && i <= GYRO && i != HIDE;
            return i <= GYRO || pads;
        }

        // ---- drawing

        private void glass(Canvas c, RectF b, float rad, int fill) {
            p.setStyle(Paint.Style.FILL); p.setColor(fill); c.drawRoundRect(b, rad, rad, p);
            p.setStyle(Paint.Style.STROKE); p.setStrokeWidth(1.2f * dp); p.setColor(EDGE); c.drawRoundRect(b, rad, rad, p); p.setStyle(Paint.Style.FILL);
        }
        private void word(Canvas c, String s, RectF b, float size, int col) { p.setTextSize(size * dp); p.setTextAlign(Paint.Align.CENTER); p.setColor(col); c.drawText(s, b.centerX(), b.centerY() - (p.ascent() + p.descent()) / 2, p); }
        private void line(float w) { p.setStyle(Paint.Style.STROKE); p.setStrokeWidth(w * dp); p.setStrokeCap(Paint.Cap.ROUND); p.setStrokeJoin(Paint.Join.ROUND); p.setColor(TEXT); }

        private void icon(Canvas c, int i, RectF b) {
            float x = b.centerX(), y = b.centerY(), u = dp;
            line(2);
            path.reset();
            switch (i) {
                case HOME:      // the loop of the old Oculus button
                    path.moveTo(x, y); path.cubicTo(x - 4 * u, y - 7 * u, x - 11 * u, y - 7 * u, x - 11 * u, y + 1 * u); path.cubicTo(x - 11 * u, y + 8 * u, x - 5 * u, y + 7 * u, x, y);
                    path.cubicTo(x + 5 * u, y - 7 * u, x + 11 * u, y - 7 * u, x + 11 * u, y + 1 * u); path.cubicTo(x + 11 * u, y + 8 * u, x + 4 * u, y + 7 * u, x, y); c.drawPath(path, p); break;
                case BMENU: if (menu) { c.drawLine(x + 3 * u, y - 7 * u, x - 4 * u, y, p); c.drawLine(x - 4 * u, y, x + 3 * u, y + 7 * u, p); break; }
                    for (int k = -1; k <= 1; k++) c.drawLine(x - 8 * u, y + k * 6 * u, x + 8 * u, y + k * 6 * u, p); break;
                case CENTER: c.drawCircle(x, y, 7 * u, p); for (int k = 0; k < 4; k++) { float dx = k == 0 ? 1 : k == 1 ? -1 : 0, dy = k == 2 ? 1 : k == 3 ? -1 : 0; c.drawLine(x + dx * 7 * u, y + dy * 7 * u, x + dx * 11 * u, y + dy * 11 * u, p); } p.setStyle(Paint.Style.FILL); c.drawCircle(x, y, 2 * u, p); break;
                case VIEWER: path.addRoundRect(x - 11 * u, y - 6 * u, x + 11 * u, y + 7 * u, 4 * u, 4 * u, Path.Direction.CW); c.drawPath(path, p); c.drawCircle(x - 5 * u, y, 2.4f * u, p); c.drawCircle(x + 5 * u, y, 2.4f * u, p); break;
                case GYRO: c.save(); c.rotate(-24, x, y); c.drawRoundRect(x - 5 * u, y - 9 * u, x + 5 * u, y + 9 * u, 2 * u, 2 * u, p); c.restore(); c.drawArc(x - 12 * u, y - 12 * u, x + 12 * u, y + 12 * u, -40, 50, false, p); c.drawArc(x - 12 * u, y - 12 * u, x + 12 * u, y + 12 * u, 140, 50, false, p); break;
                case HIDE: float d = hidden ? -1 : 1; c.drawLine(x - 7 * u, y + 3.5f * u * d, x, y - 3.5f * u * d, p); c.drawLine(x, y - 3.5f * u * d, x + 7 * u, y + 3.5f * u * d, p); break;
            }
            p.setStyle(Paint.Style.FILL);
        }

        @Override protected void onDraw(Canvas c) {
            if (!picture) {             // three dots until the game draws
                long t = android.os.SystemClock.uptimeMillis();
                for (int k = 0; k < 3; k++) { float a = (float) (.5 + .5 * Math.sin(t / 260.0 - k * .9)); p.setColor(((int) (70 + 185 * a) << 24) | 0xFFFFFF); c.drawCircle(getWidth() / 2f + (k - 1) * 22 * dp, getHeight() / 2f, (4 + 2 * a) * dp, p); }
                postInvalidateDelayed(16);
            }
            for (int i = 0; i < N; i++) {
                if (!shown(i)) continue;
                RectF b = r[i]; boolean on = by[i] >= 0;
                if (i == TOUCH) {
                    RectF both = new RectF(r[TOUCH].left, b.top, r[CTRL].right, b.bottom); glass(c, both, 23 * dp, GLASS);
                    RectF sel = new RectF(pads ? r[CTRL] : r[TOUCH]); sel.inset(3 * dp, 3 * dp); p.setColor(ACCENT); c.drawRoundRect(sel, 20 * dp, 20 * dp, p);
                    word(c, "Touch", r[TOUCH], 14, pads ? DIM : 0xFFFFFFFF); word(c, "Controller", r[CTRL], 14, pads ? 0xFFFFFFFF : DIM);
                } else if (i == CTRL) continue;
                else if (i == STICK_L || i == STICK_R) {
                    int h = i - STICK_L; float rad = b.width() / 2; glass(c, b, rad, 0x5014171C);
                    float kx = b.centerX() + knob[h][0] * rad * .58f, ky = b.centerY() - knob[h][1] * rad * .58f;
                    p.setColor(click[h] ? ACCENT : on ? 0xFFF2F4F7 : 0xE0C9CDD6); c.drawCircle(kx, ky, rad * .42f, p);
                    p.setTextSize(13 * dp); p.setTextAlign(Paint.Align.CENTER); p.setColor(click[h] ? 0xFFFFFFFF : 0xFF22262E); c.drawText(h == 0 ? "Move" : "Turn", kx, ky - (p.ascent() + p.descent()) / 2, p);
                } else if (i <= GYRO) { glass(c, b, b.height() / 2, i == GYRO && gyro || i == VIEWER && viewer ? ACCENT : on ? 0xE0383E48 : GLASS); icon(c, i, b); }
                else {
                    String s = i == TRIG_L || i == TRIG_R ? "Trigger" : i == GRIP_L || i == GRIP_R ? "Grip" : i == BX ? "X" : i == BY ? "Y" : i == BA ? "A" : i == BB ? "B" : "Hand";
                    boolean trig = i == TRIG_L || i == TRIG_R;
                    glass(c, b, b.height() / 2, on ? ACCENT : trig ? 0xD00A5FC4 : GLASS); word(c, s, b, 14, TEXT);
                }
            }
        }

        // ---- fingers

        private int at(float x, float y) {
            float e = 6 * dp;
            for (int i = 0; i < N; i++) if (shown(i) && x >= r[i].left - e && x <= r[i].right + e && y >= r[i].top - e && y <= r[i].bottom + e) return i;
            return -1;
        }
        void releaseAll() { for (int i = 0; i < N; i++) by[i] = -1; look = -1; tapping = false; for (int h = 0; h < 2; h++) { knob[h][0] = knob[h][1] = 0; click[h] = false; nStick(h, 0, 0); } nPoint(false, 0, 0); send(); invalidate(); }

        private void stick(int h, float x, float y) {
            RectF b = r[STICK_L + h]; float rad = b.width() / 2 * .62f, dx = (x - b.centerX()) / rad, dy = -(y - b.centerY()) / rad, l = (float) Math.hypot(dx, dy);
            if (l > 1) { dx /= l; dy /= l; }
            knob[h][0] = dx; knob[h][1] = dy;
            nStick(h, dead(dx), dead(dy));
        }
        private void point(float x, float y) { nPoint(true, x / getWidth() * 2 - 1, 1 - y / getHeight() * 2); }

        @Override public boolean onTouchEvent(MotionEvent e) {
            int a = e.getActionMasked(), k = e.getActionIndex(), id = e.getPointerId(k); long t = android.os.SystemClock.uptimeMillis();
            lastTouch = t; nPad(false);
            if (viewer) postInvalidateDelayed(3050);
            if (a == MotionEvent.ACTION_CANCEL) { releaseAll(); return true; }
            if (a == MotionEvent.ACTION_DOWN || a == MotionEvent.ACTION_POINTER_DOWN) {
                float x = e.getX(k), y = e.getY(k); int i = at(x, y);
                if (viewer && i < 0) { by[TRIG_R] = id; send(); invalidate(); return true; }          // in a phone viewer the screen (or its button) is the trigger
                if (i >= 0) {
                    by[i] = id;
                    if (i >= BMENU && i != STICK_L && i != STICK_R) performHapticFeedback(android.view.HapticFeedbackConstants.VIRTUAL_KEY);
                    if (i == STICK_L || i == STICK_R) { int h = i - STICK_L; click[h] = t - stickUp[h] < 260; stickAt[h][0] = x; stickAt[h][1] = y; stick(h, x, y); }
                    if (i == HAND_L || i == HAND_R) { stickAt[i - HAND_L][0] = x; stickAt[i - HAND_L][1] = y; }
                    send();
                } else if (look < 0) {
                    look = id; lx = downX = x; ly = downY = y; downAt = t; moved = false;
                    onMenu = menu && nHit(x / getWidth() * 2 - 1, 1 - y / getHeight() * 2);
                    if (onMenu) { point(x, y); tapping = false; postDelayed(grab, 60); }        // first there, then pressed: a finger moves on and scrolls or drags
                    else if (!pads && !menu) { point(x, y); tapping = false; postDelayed(hold, 160); }
                }
                invalidate();
            } else if (a == MotionEvent.ACTION_MOVE) {
                for (int q = 0; q < e.getPointerCount(); q++) {
                    int f = e.getPointerId(q); float x = e.getX(q), y = e.getY(q);
                    for (int h = 0; h < 2; h++) {
                        if (by[STICK_L + h] == f) stick(h, x, y);
                        if (by[HAND_L + h] == f) {          // the hand follows the finger; with its Grip or Trigger held as well, it turns
                            float dx = (x - stickAt[h][0]) / (260 * dp), dy = -(y - stickAt[h][1]) / (260 * dp); stickAt[h][0] = x; stickAt[h][1] = y;
                            nReach(h, dx * .8f, dy * .8f, dy * .5f, 0, 0);
                        }
                    }
                    if (f == look) {
                        if (onMenu) { point(x, y); continue; }
                        if (!moved && Math.hypot(x - downX, y - downY) > 9 * dp) { moved = true; lx = x; ly = y; if (!tapping && !pads) { removeCallbacks(hold); nPoint(false, 0, 0); } }
                        if (tapping) point(x, y);           // held first, then moved: drags a thing in the game
                        else if (moved) { float s = 1.35f / getHeight(); nLook((x - lx) * s, (y - ly) * s); }
                        lx = x; ly = y;
                    }
                }
                invalidate();
            } else if (a == MotionEvent.ACTION_UP || a == MotionEvent.ACTION_POINTER_UP) {
                float x = e.getX(k), y = e.getY(k);
                for (int i = 0; i < N; i++) if (by[i] == id) {
                    by[i] = -1;
                    if (i == STICK_L || i == STICK_R) { int h = i - STICK_L; knob[h][0] = knob[h][1] = 0; nStick(h, 0, 0); if (!click[h] && Math.hypot(x - stickAt[h][0], y - stickAt[h][1]) < 12 * dp) stickUp[h] = t; click[h] = false; }
                    else if (i <= GYRO && i != BMENU && at(x, y) == i) press(i);
                }
                if (id == look) {
                    look = -1; removeCallbacks(hold); removeCallbacks(grab);
                    if (tapping) { tapping = false; postDelayed(() -> { if (look < 0) nPoint(false, 0, 0); }, 120); }
                    else if (onMenu || !moved && !pads && !menu) { tapping = true; send(); postDelayed(() -> { tapping = false; send(); postDelayed(() -> { if (look < 0) nPoint(false, 0, 0); }, 120); }, 110); }       // a tap: point there, then pull the trigger
                }
                send();
                invalidate();
            }
            return true;
        }
        boolean onMenu;
        private final Runnable grab = () -> { if (look >= 0 && onMenu) { tapping = true; send(); } };
        private final Runnable hold = () -> { if (look >= 0 && !moved && !pads) { tapping = true; send(); } };

        private void press(int i) {
            switch (i) {
                case HOME: home(); break;
                case TOUCH: pads = false; releaseAll(); break;
                case CTRL: pads = true; releaseAll(); break;
                case CENTER: nRecenter(); break;
                case GYRO: gyro = !gyro; nMode(gyro, viewer, null); nRecenter(); break;
                case VIEWER: viewer = !viewer; releaseAll(); nMode(gyro, viewer, lens); nRecenter(); break;
                case HIDE: hidden = !hidden; releaseAll(); break;
            }
            invalidate();
        }
    }
}
