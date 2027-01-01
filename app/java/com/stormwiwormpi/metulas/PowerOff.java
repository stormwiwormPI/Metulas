package com.stormwiwormpi.metulas;

import android.accessibilityservice.AccessibilityService;
import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.RectF;
import android.graphics.Typeface;
import android.media.MediaPlayer;

/**
 * Turning the headset off: the question, and the window that says goodbye. Both hang in a black room with nothing but the controllers in it.
 * Sizes, colours, words and the sound come from the Quest's own system (ShutdownThread, alert_dialog_oculus and ic_logo_fg_oculus in framework-res).
 *
 * It also comes by itself when the battery is empty, or when the headset tells its apps that it goes off.
 * An app may not turn a headset off, so after the goodbye the headset's own power menu opens for the last step.
 */
final class PowerOff {
    private static final int NONE = 0, ASK = 1, DOWN = 2;
    private static final float U = Shell.DP;
    static final int W = 1100, H = 640;
    /** The Oculus logo, 100 x 61. */
    private static final String LOGO = "M75.38,38.22C74.04,39.14 72.57,39.69 70.98,39.95C69.4,40.2 67.82,40.15 66.23,40.15L33.52,40.15C31.93,40.15 30.35,40.2 28.76,39.95C27.17,39.69 25.7,39.13 24.37,38.22C21.7,36.37 20.09,33.36 20.09,30.11C20.1,26.86 21.7,23.85 24.37,22.01C25.7,21.09 27.18,20.54 28.77,20.28C30.35,20.03 31.93,20.08 33.52,20.08L66.23,20.08C67.82,20.08 69.4,20.03 70.99,20.29C72.57,20.54 74.05,21.1 75.38,22.02C78.05,23.86 79.66,26.87 79.65,30.12C79.65,33.37 78.05,36.38 75.38,38.22M88.57,6.82C85.05,4 81.04,2.05 76.66,1C74.16,0.4 71.65,0.13 69.08,0.05C67.18,-0.01 65.29,0 63.39,0L36.36,0C34.46,0 32.56,-0.01 30.66,0.05C28.09,0.13 25.59,0.4 23.08,1C18.71,2.06 14.69,4 11.18,6.82C4.11,12.49 -0,21.06 0,30.12C0,39.18 4.12,47.74 11.18,53.41C14.69,56.23 18.71,58.18 23.09,59.23C25.59,59.83 28.1,60.1 30.66,60.18C32.56,60.25 34.46,60.23 36.36,60.23L63.39,60.23C65.29,60.23 67.19,60.25 69.09,60.18C71.65,60.1 74.16,59.83 76.67,59.23C81.04,58.18 85.06,56.23 88.57,53.41C95.64,47.74 99.75,39.17 99.75,30.11C99.75,21.05 95.63,12.49 88.57,6.82z";
    private static final String GLYPH = "M18,19.95C16.9,19.95 16,19.06 16,17.95L16,2C16,0.9 16.9,0 18,0C19.1,0 20,0.9 20,2L20,17.95C20,19.06 19.1,19.95 18,19.95z"
            + "M18,38C8.07,38 0,29.93 0,20C0,14.12 2.89,8.59 7.72,5.23L10.01,8.51C6.25,11.13 4,15.43 4,20C4,27.72 10.28,34 18,34C25.72,34 32,27.72 32,20C32,15.43 29.75,11.13 25.99,8.51L28.28,5.23C33.11,8.59 36,14.12 36,20C36,29.93 27.93,38 18,38z";

    private final Shell s;
    private int state;
    private double at, drawn;
    private boolean restart;        // "Restart" was pressed instead of "Power off"
    private boolean ask;            // the headset's own power menu still has to open
    private boolean empty;          // came by itself, because the battery is empty
    private boolean refused;        // the user closed it at this charge: not again until it was charged
    private float room = 1f;
    private MediaPlayer chime;
    private Path logo, glyph;

    PowerOff(Shell shell) { s = shell; }

    private final BroadcastReceiver off = new BroadcastReceiver() {
        @Override public void onReceive(Context c, Intent i) { s.post(() -> { if (state != DOWN) down(Intent.ACTION_REBOOT.equals(i.getAction()), false); }); }
    };
    void listen(Context c) {
        IntentFilter f = new IntentFilter(Intent.ACTION_SHUTDOWN);
        f.addAction(Intent.ACTION_REBOOT);
        try { if (android.os.Build.VERSION.SDK_INT >= 33) c.registerReceiver(off, f, Context.RECEIVER_EXPORTED); else c.registerReceiver(off, f); } catch (Throwable ignored) { }
    }
    void release(Context c) {
        try { c.unregisterReceiver(off); } catch (Throwable ignored) { }
        if (chime != null) { chime.release(); chime = null; }
    }

    boolean active() { return state != NONE; }
    /** Nothing can be pointed at any more. */
    boolean gone() { return state == DOWN; }

    /** "Power off" was pressed somewhere: asks first, as the headset does. */
    void question() {
        state = ASK;
        at = s.t;
        s.snd.play(Sounds.APPEAR2);
        s.powerScreen(true);
    }

    void down(boolean again, boolean openMenu) {
        restart = again;
        ask = openMenu;
        empty = false;
        boolean first = state == NONE;
        state = DOWN;
        at = s.t;
        play();
        if (first) s.powerScreen(true); else s.markDirty(Shell.P_MAIN);
    }

    private void end() {
        if (state == NONE) return;
        if (empty) refused = true;
        state = NONE;
        empty = ask = false;
        if (chime != null) { chime.release(); chime = null; }
        s.powerScreen(false);
    }

    /** B, back or the menu button. True when it was for this window. */
    boolean back() {
        if (state == NONE) return false;
        s.snd.play(Sounds.BACK);
        end();
        return true;
    }

    private void play() {
        if (!s.prefs.getBoolean("sounds", true)) return;
        try {
            if (chime != null) chime.release();
            chime = new MediaPlayer();
            chime.setDataSource(AssetVault.createMediaDataSource(s.act, "setup/shutdown.ogg"));
            chime.setOnPreparedListener(MediaPlayer::start);
            chime.prepareAsync();
        } catch (Throwable ignored) { }
    }

    /** Menu thread, every frame. How much of the room is still there: 1 all of it, 0 only black. */
    float tick(float dt) {
        if (s.battery > 3 || s.charging) refused = false;
        if (state == NONE && !refused && s.battery >= 0 && s.battery <= 1 && !s.charging) { down(false, false); empty = true; }
        else if (empty && s.charging) end();
        double el = s.t - at;
        if (state == DOWN && !empty) {
            if (ask && el > 2.6) {
                ask = false;
                if (!AppCloserService.global(AccessibilityService.GLOBAL_ACTION_POWER_DIALOG)) {
                    s.showToast(restart ? "Hold the headset's power button, then choose Restart" : "Hold the headset's power button to turn it off");
                    at = s.t - 10;
                }
            }
            if (el > 14) end();         // it's still on: the last step was not taken
        }
        if (state != NONE && s.t - drawn > .03) s.markDirty(Shell.P_MAIN);
        room = state == NONE ? Math.min(1f, room + dt / .5f) : Math.max(0f, room - dt / .3f);
        return room;
    }
    float window() { return state == NONE ? 0f : (float) Math.max(0, Math.min(1, (s.t - at) / .25 + (state == DOWN ? .4 : 0))); }

    // ---- drawing

    private static float height(boolean ask, boolean msg) { return ask ? (55 + 34 + 24 + (msg ? 48 : 0) + 64 + 10) : (24 + 24 + 24 + 34 + 24 + 24 + 48); }

    void draw(Canvas c) {
        drawn = s.t;
        boolean steam = s.isSteam(), v1 = s.menuVer == 3;
        float size = s.menuVer == 2 || s.menuVer == 0 ? 24 * U : 28 * U;
        Typeface black = Typeface.create("sans-serif-black", Typeface.NORMAL), reg = Typeface.create("sans-serif", Typeface.NORMAL);
        if (steam) { black = s.tfSteamBold != null ? s.tfSteamBold : black; reg = s.tfSteamReg != null ? s.tfSteamReg : reg; }
        float cx = W / 2f;
        if (state == ASK) {
            float w = 520 * U, h = height(true, v1) * U, x = cx - w / 2, y = (H - h) / 2;
            s.rrect(c, x, y, x + w, y + h, 10 * U, steam ? 0xFF171D25 : 0xFF111111);
            if (v1) {
                s.rrect(c, cx - 36 * U, y - 36 * U, cx + 36 * U, y + 36 * U, 36 * U, 0xFFD8D8D8);
                s.rrect(c, cx - 32 * U, y - 32 * U, cx + 32 * U, y + 32 * U, 32 * U, 0xFF000000);
                shape(c, glyph == null ? glyph = parse(GLYPH) : glyph, cx - 18 * U, y - 19 * U, U, 0xFFD8D8D8);
            }
            s.txt(c, "Power off", cx, y + 55 * U + 26 * U, size, 0xFFDDDDDD, black, Paint.Align.CENTER, 0);
            if (v1) s.txt(c, "Do you want to shut down?", cx, y + 55 * U + 34 * U + 24 * U + 19 * U, 20 * U, 0xFFDDDDDD, reg, Paint.Align.CENTER, 0);
            float by = y + h - (12 + 40 + 22) * U, bx = x + 24 * U, bw = (w - 48 * U) / 3;
            String[] n = {"Cancel", "Restart", "Power off"};
            Runnable[] go = {this::back, () -> { s.snd.play(Sounds.SELECT); down(true, true); }, () -> { s.snd.play(Sounds.SELECT); down(false, true); }};
            for (int i = 0; i < 3; i++) {
                RectF r = new RectF(bx + i * bw + 6 * U, by, bx + (i + 1) * bw - 6 * U, by + 40 * U);
                s.button(c, Shell.P_MAIN, "pw:" + i, r, 4.5f * U, i == 2 ? (steam ? 0xFF1A9FFF : 0xFF005BB7) : 0xFF363636, i == 2 ? 0xFF0880FA : 0xFF555555, go[i]);
                s.txt(c, n[i], r.centerX(), r.centerY() + 5 * U, 14 * U, 0xFFFFFFFF, s.tfMedium, Paint.Align.CENTER, r.width() - 12 * U);
            }
            return;
        }
        float w = 320 * U, h = height(false, false) * U, x = cx - w / 2, y = (H - h) / 2;
        s.rrect(c, x, y, x + w, y + h, 10 * U, steam ? 0xFF171D25 : 0xFF111111);
        // the logo breathes: 1.5 s down, 1.5 s up
        double p = (s.t - at) % 3.0 / 1.5;
        float a = (float) (p < 1 ? 1 - p : p - 1);
        a = .5f - .5f * (float) Math.cos(a * Math.PI);
        int ink = Color.argb(Math.round(255 * a), 0xDD, 0xDD, 0xDD);
        if (steam) s.drawSteamIcon(c, "vr_steam", cx, y + 36 * U, 34 * U, ink);
        else shape(c, logo == null ? logo = parse(LOGO) : logo, cx - 20 * U, y + 24 * U, 40 * U / 100f, ink);
        s.txt(c, restart ? "Restart" : "Power off", cx, y + 72 * U + 26 * U, size, 0xFFDDDDDD, black, Paint.Align.CENTER, 0);
        s.txt(c, restart ? "Restarting\u2026" : "Shutting down\u2026", cx, y + 130 * U + 18 * U, 20 * U, 0xFFDDDDDD, reg, Paint.Align.CENTER, 0);
    }

    private static void shape(Canvas c, Path p, float x, float y, float k, int color) {
        Paint q = new Paint(Paint.ANTI_ALIAS_FLAG);
        q.setColor(color);
        c.save();
        c.translate(x, y);
        c.scale(k, k);
        c.drawPath(p, q);
        c.restore();
    }

    /** Only what these two shapes use: M, L, C with absolute numbers, and z. */
    private static Path parse(String d) {
        Path p = new Path();
        java.util.regex.Matcher m = java.util.regex.Pattern.compile("([MLC])([^MLCz]*)|z").matcher(d);
        while (m.find()) {
            if (m.group(1) == null) { p.close(); continue; }
            String[] n = m.group(2).trim().split("[ ,]+");
            float[] v = new float[n.length];
            for (int i = 0; i < n.length; i++) v[i] = Float.parseFloat(n[i]);
            char k = m.group(1).charAt(0);
            if (k == 'M') { if (!p.isEmpty()) p.close(); p.moveTo(v[0], v[1]); }
            else if (k == 'L') for (int i = 0; i + 1 < v.length; i += 2) p.lineTo(v[i], v[i + 1]);
            else for (int i = 0; i + 5 < v.length; i += 6) p.cubicTo(v[i], v[i + 1], v[i + 2], v[i + 3], v[i + 4], v[i + 5]);
        }
        p.setFillType(Path.FillType.EVEN_ODD);
        return p;
    }
}
