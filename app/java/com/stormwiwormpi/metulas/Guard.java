package com.stormwiwormpi.metulas;

import android.content.Context;
import android.content.SharedPreferences;
import android.content.pm.FeatureInfo;
import android.content.pm.PackageManager;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.PorterDuff;
import android.graphics.PorterDuffXfermode;
import android.graphics.RectF;
import android.graphics.Typeface;
import android.media.MediaPlayer;

import java.util.ArrayList;

/**
 * Metulas' own boundary: the pages that set it up, saving it, and the "come back" window. Drawing and measuring is done by the renderer (guard.h).
 *
 * Every menu shows the pages of its own headset, with that headset's words, films, sizes and sounds:
 *  v1        guardian_dialog and the guardian_* texts of VrShell, films of GuardianResources (2019)
 *  v17       the system dialog and guardian_* texts of SystemUX, films of GuardianResources (2020)
 *  v44, 50, 57  the GuardianDialogDefinitions of Guardian.apk and the system dialog of SystemUX
 *  Rift      the nux/laguna pages of Dash
 *  SteamVR   Valve's own page; it calls room() (see SteamLink)
 */
final class Guard {
    private static final int NONE = 0, INTRO = 1, KIND = 2, SINK = 3, FLOOR = 4, DRAW = 5, SMALL = 6, FAIR = 7, GOOD = 8, STATION = 9, FORWARD = 10, SET = 11, SKIP = 12, OUT = 13, ROOM = 14;
    // the renderer's modes
    private static final int OFF = 0, WATCH = 1, M_FLOOR = 2, M_DRAW = 3, SHOW = 4, BRUSH = 5;
    static final int W = 1200, H = 1270;
    static final float CIRCLE = 1f;         // metres from you to the line of a stationary boundary

    private final Shell s;
    private final float[] st = new float[14];       // see nativeGuardState
    private int page, before, sent = -1, room = -1;
    private double at, outAt, seenAt = -1;
    private static boolean checked;                 // this start's look around
    private double backAt;                      // since when Metulas is in front again; 0 when that is long ago
    private boolean first, loaded, circle, on, alone, wasDrawing, filmSeen, setup;
    private Runnable after;
    private MediaPlayer back, pen, bell;
    private RectF box = new RectF(0, 0, W, H);
    private float dark = 1f;

    Guard(Shell shell) { s = shell; }

    // ------------------------------------------------------------------ what there is

    boolean active() { return page != NONE && page != ROOM; }
    boolean inSetup() { return setup && active(); }
    /** The renderer draws a boundary that was made here. */
    boolean on() { return on; }
    /** The headset's own boundary is switched off for this app (a line in the manifest), so this one is always there. */
    boolean alone() { return alone; }
    String mode() { return circle ? "Stationary" : "Roomscale"; }
    boolean drawing() { return st[8] > .5f; }
    boolean outside() { return st[5] > .5f; }
    boolean near() { return st[11] > .05f; }
    float floor() { return on && !s.phoneMode ? s.prefs.getFloat("guard_floor", 0f) : 0f; }
    float size() { return st[2]; }

    /** What a game inside Metulas needs for the same boundary (walls.h): circle, sensitivity, floor, colour, corners. Null where Meta's own one is there. */
    static String forGame(Context c) {
        if (!featureOff(c) || PhoneVr.onPhone(c)) return null;
        SharedPreferences p = c.getSharedPreferences("v40shell", Context.MODE_PRIVATE);
        return (p.getBoolean("guard_circle", true) ? "1 " : "0 ") + p.getFloat("guard_sens", 1f) + " " + p.getFloat("guard_floor", 0f) + " " + p.getString("guard_rgb", "0.11 0.45 1.0") + " " + p.getString("guard_pts", "");
    }

    static boolean featureOff(Context c) {
        try {
            FeatureInfo[] f = c.getPackageManager().getPackageInfo(c.getPackageName(), PackageManager.GET_CONFIGURATIONS).reqFeatures;
            if (f != null) for (FeatureInfo i : f) if ("com.oculus.feature.BOUNDARYLESS_APP".equals(i.name)) return true;
        } catch (Throwable ignored) { }
        return false;
    }

    private void load() {
        loaded = true;
        SharedPreferences p = s.prefs;
        alone = featureOff(s.act) && !s.phoneMode;
        on = p.getBoolean("guard_on", false) || alone;
        circle = p.getBoolean("guard_circle", true);
        MainActivity.nativeGuardDo(5, p.getFloat("guard_sens", 1f));
        String t = p.getString("guard_pts", "");
        float[] v = new float[0];
        if (!circle && !t.isEmpty()) try {
            String[] n = t.split(" ");
            v = new float[n.length];
            for (int i = 0; i < n.length; i++) v[i] = Float.parseFloat(n[i]);
        } catch (Throwable e) { v = new float[0]; }
        if (v.length < 6) { v = new float[0]; circle = true; }
        MainActivity.nativeGuardSet(v, circle, p.getFloat("guard_floor", 0f));
        first = circle;                             // a circle is put around you as soon as the headset knows where you are
    }

    private void save(boolean round) {
        float[] v = MainActivity.nativeGuardPoints();
        StringBuilder b = new StringBuilder();
        if (!round) for (float f : v) { if (b.length() > 0) b.append(' '); b.append(Math.round(f * 1000) / 1000f); }
        circle = round;
        on = true;
        first = false;
        checked = true;
        s.prefs.edit().putBoolean("guard_on", true).putBoolean("guard_circle", round).putFloat("guard_floor", st[4]).putString("guard_pts", b.toString()).apply();
    }

    /** Settings: Clear Boundary History. */
    void forget() {
        s.prefs.edit().remove("guard_on").remove("guard_circle").remove("guard_pts").remove("guard_floor").apply();
        load();
        s.refreshAll();
    }
    void sensitivity(float v) { s.prefs.edit().putFloat("guard_sens", v).apply(); MainActivity.nativeGuardDo(5, v); }

    // ------------------------------------------------------------------ the way through the pages

    private boolean old() { return s.menuVer == 3; }
    private boolean rift() { return s.isRiftFamily(); }
    private boolean words57() { return s.menuVer == 1 || s.menuVer == 7; }

    /** done: called when it is over (also when it was cancelled); null = opened from a menu. */
    void start(Runnable done) {
        after = done;
        setup = done != null;
        open(setup ? (old() ? SINK : FLOOR) : rift() || old() ? INTRO : KIND);
        s.powerScreen(true);
        loop(true);
    }

    /** One of the two kinds straight away (v1's bar has a button for each). */
    void start(boolean round) {
        start(null);
        open(round ? STATION : old() ? SINK : FLOOR);
    }

    private void open(int p) {
        if (page == DRAW && p != DRAW) stopPen();
        before = page;
        page = p;
        at = s.t;
        if (p == SINK) lift();
        if (p == DRAW) MainActivity.nativeGuardDo(2, 0);
        if (p == STATION) MainActivity.nativeGuardDo(1, CIRCLE);
        look();
        if (before == DRAW || before == OUT) s.centre();
        filmSeen = false;
        s.markDirty(Shell.P_MAIN);
    }
    private void go(int p) { s.snd.play(Sounds.SELECT); open(p); }
    /** The grid comes up to the hands; from there a controller pushes it down to the floor. */
    private void lift() { MainActivity.nativeGuardDo(3, 1.05f); }

    private void done(boolean keep) {
        if (page == NONE) return;
        page = NONE;
        s.gpuVideo.stop();
        loop(false);
        stopPen();
        if (!keep) load();                          // back to what there was
        look();
        s.powerScreen(false);
        Runnable r = after;
        after = null;
        if (r != null) r.run();
        s.refreshAll();
    }
    private void finish(boolean round) {
        save(round);
        s.snd.play(Sounds.SELECT);
        if (rift()) ring("r_done", .9f);
        done(true);
    }
    private void cancel() { s.snd.play(Sounds.BACK); done(false); }

    /** B or the menu button. True when it was for this window. */
    boolean back() {
        if (!active()) return false;
        if (page == OUT) return false;
        Pg p = pg();
        if (p.back != null) { s.snd.play(Sounds.BACK); p.back.run(); } else if (!setup) cancel();
        return true;
    }

    /** Menu thread, every frame. How much of the home is still there: 1 all of it, 0 nothing (a phone has no cameras to show the room with). */
    float tick(float dt, boolean bootDone, boolean visible) {
        if (!loaded) { if (!bootDone) return 1f; load(); }
        MainActivity.nativeGuardState(st);
        if (st[10] > .5f && !s.phoneMode && seenAt < 0) seenAt = s.t;
        if (first && seenAt >= 0 && s.t - seenAt > .8 && !active()) { first = false; if (on) MainActivity.nativeGuardDo(1, CIRCLE); }
        // the headset may have put the room somewhere else since last time: a drawn line has to be looked at before it can be trusted
        if (alone && on && !circle && !checked && seenAt >= 0 && s.t - seenAt > 1.2 && visible && !active() && !s.setup.active() && (!s.isSteam() || s.steamUi != null && s.steamUi.ready)) {
            checked = true;
            if (s.isSteam()) s.launchGuardian(); else { start((Runnable) null); open(rift() || old() ? GOOD : SET); }
        }
        int want;
        if (page == SINK || page == FLOOR) want = M_FLOOR;
        else if (page == DRAW) want = M_DRAW;
        else if (page >= SMALL && page <= SKIP) want = SHOW;
        else if (page == ROOM) want = room;
        else want = on && !first ? WATCH : OFF;
        if (want != sent) MainActivity.nativeGuardMode(sent = want);

        if (page == DRAW || page == GOOD || page == FAIR) {
            boolean d = drawing();
            if (d != wasDrawing) { wasDrawing = d; if (d) startPen(); else stopPen(); at = Math.min(at, s.t - .15); s.markDirty(Shell.P_MAIN); }
            if (page == DRAW && st[1] > 2.5f && !d) {
                ring(rift() ? "r_complete" : "complete", 1f);
                open(st[2] < 1f ? SMALL : st[2] < 2f ? FAIR : GOOD);
            } else if (!d && page != DRAW && s.t - at > .3) {           // a piece was added or taken away
                int p = st[2] < 1f ? SMALL : st[2] < 2f ? FAIR : GOOD;
                if (p != page) { ring(rift() ? "r_complete" : "complete", 1f); open(p); }
            }
        }
        // back from a game: a circle belongs where you are now, not where you were when you left
        if (!visible) backAt = -1;
        else if (backAt < 0) backAt = s.t;
        else if (backAt > 0 && s.t - backAt > .4) { backAt = 0; if (on && circle && !first && outside() && !s.isSteam()) MainActivity.nativeGuardDo(1, CIRCLE); }
        // you walked out, or came back
        if (page == NONE && backAt == 0 && on && outside() && !rift() && !s.isSteam() && visible) {
            if (outAt == 0) outAt = s.t;
            if (s.t - outAt > .25) { open(OUT); s.powerScreen(true); }
            // in a game the question can't be seen, but it did keep every button of the menu from working
        } else if (page == OUT && (!outside() || !visible)) { page = NONE; s.gpuVideo.stop(); s.powerScreen(false); }
        else if (!outside()) outAt = 0;
        if (page == OUT && st[12] < .55f && s.t - at > 1.2) { at = s.t; s.centre(); }        // the window comes along when you look elsewhere

        if (active()) {
            boolean v = s.gpuVideo.visible();
            if (v != filmSeen) { filmSeen = v; s.markDirty(Shell.P_MAIN); }
            if (s.t - at < .5) s.markDirty(Shell.P_MAIN);
        }
        boolean black = (active() || page == ROOM) && !s.cameras();
        dark = black ? Math.max(0f, dark - dt / .3f) : Math.min(1f, dark + dt / .4f);
        return dark;
    }
    float window() { return drawing() ? 0f : (float) Math.max(0, Math.min(1, (s.t - at) / .25)); }
    boolean cameras() { return (active() || page == ROOM) && s.cameras(); }
    RectF solid() { return box; }

    // ------------------------------------------------------------------ SteamVR: Valve's page tells what happens

    /** m: 0 over, 1 only the floor, 2 floor and brush, 3 the circle, 4 a drawn line. */
    void room(int m) {
        boolean was = page == ROOM;
        if (m == 0) { page = NONE; if (was) look(); return; }
        page = ROOM;
        room = m == 1 ? M_FLOOR : m == 2 ? BRUSH : m == 4 ? M_DRAW : SHOW;
        look();
    }
    /** SteamVR's Quick Calibrate: a new circle where you are now. */
    void quick() { MainActivity.nativeGuardDo(1, CIRCLE); MainActivity.nativeGuardState(st); save(true); look(); s.refreshAll(); }
    /** For Valve's page: 1 the walls can be seen, 2 the cameras are on because you are outside. */
    int status() { return on ? (near() ? 1 : 0) | (outside() ? 2 : 0) : 0; }
    /** What Valve's page saves: the floor only, or the floor and the outline. */
    void keep(boolean outline) {
        MainActivity.nativeGuardState(st);
        if (outline) save(st[13] > .5f); else { on = true; s.prefs.edit().putBoolean("guard_on", true).putFloat("guard_floor", st[4]).apply(); }
    }
    void reload() { load(); }

    // ------------------------------------------------------------------ looks

    private static final float[] BLUE = {.114f, .294f, .980f}, CYAN = {.051f, .929f, .980f}, MAGENTA = {.933f, .071f, .902f}, PURPLE = {.353f, .220f, .984f};
    /** What the first Quests draw their boundary with (libvrruntimeservice of v1, libvrguardianservice of v17). */
    private static final float[] TEAL = {.23f, .898f, .827f};
    private static final float[] TEAL_R = {.051f, .851f, .984f}, MID_R = {.518f, .012f, .957f}, HOT_R = {.980f, .055f, .898f}, PURPLE_R = {.455f, .059f, .980f};

    void look() {
        float[] f = new float[17];
        boolean floor = page == SINK || page == FLOOR;
        float[][] c;
        if (s.isSteam()) {
            s.steamGuard(f);
            c = null;
        } else if (rift()) {
            f[0] = 1; f[1] = .2f; f[2] = .010f; f[3] = .17f; f[4] = 2.4f;
            c = new float[][]{TEAL_R, MID_R, HOT_R, PURPLE_R};
        } else if (old()) {
            f[0] = 5; f[1] = .2f; f[2] = .018f; f[3] = floor ? .52f : .16f; f[4] = 2.4f;
            c = new float[][]{TEAL, TEAL, TEAL, TEAL};
        } else if (s.menuVer == 2) {
            f[0] = 6; f[1] = .2f; f[2] = .020f; f[3] = .16f; f[4] = 2.4f;
            c = new float[][]{CYAN, BLUE, MAGENTA, PURPLE};
        } else {
            f[1] = .2f; f[2] = .018f; f[3] = .15f; f[4] = 2.4f;
            c = new float[][]{CYAN, BLUE, PURPLE, MAGENTA};
            int k = s.prefs.getInt("guard_color", 0);
            if (k == 1) { c[0] = new float[]{.62f, .35f, 1f}; c[1] = PURPLE; }
            else if (k == 2) { c[0] = new float[]{1f, .84f, .20f}; c[1] = new float[]{1f, .62f, .10f}; }
            else if (k == 3) { c[0] = new float[]{.10f, .95f, .78f}; c[1] = new float[]{.05f, .70f, .72f}; }
        }
        if (c != null) for (int i = 0; i < 4; i++) System.arraycopy(floor && i < 2 && !old() ? c[i + 2] : c[i], 0, f, 5 + i * 3, 3);
        MainActivity.nativeGuardLook(f);
        if (!floor) { String now = f[5] + " " + f[6] + " " + f[7]; if (!now.equals(s.prefs.getString("guard_rgb", ""))) s.prefs.edit().putString("guard_rgb", now).apply(); }
        MainActivity.nativeGuardDo(6, s.isSteam() ? s.steamGuardRange() : 0f);
        MainActivity.nativeGuardDo(8, s.isSteam() ? s.steamGuardFloor() : rift() && s.prefs.getBoolean("r2_glance_floor", true) ? 1 : 0);
    }

    // ------------------------------------------------------------------ sounds

    private MediaPlayer play(String n, boolean again, float vol) {
        if (!s.prefs.getBoolean("sounds", true)) return null;
        try {
            MediaPlayer m = new MediaPlayer();
            m.setDataSource(AssetVault.createMediaDataSource(s.act, "setup/guard/snd/" + n + ".ogg"));
            m.setLooping(again);
            m.setVolume(vol, vol);
            m.setOnPreparedListener(MediaPlayer::start);
            m.prepareAsync();
            return m;
        } catch (Throwable e) { return null; }
    }
    private void ring(String n, float vol) { if (bell != null) bell.release(); bell = play(n, false, vol); }
    private void loop(boolean run) {
        if (back != null) { back.release(); back = null; }
        if (run && !old()) back = play(rift() ? "r_back" : "back", true, 1f);
    }
    private void startPen() { stopPen(); pen = play(rift() ? "r_draw" : "draw", true, 1f); }
    private void stopPen() { if (pen != null) { pen.release(); pen = null; } }
    void release() { loop(false); stopPen(); if (bell != null) { bell.release(); bell = null; } }

    // ------------------------------------------------------------------ the pages

    private static final class Pg {
        String title, body, film, alert;
        String n1, n2, n3; Runnable r1, r2, r3, back;       // 1 the blue button, 2 the grey one left of it, 3 the words under them
        Pg(String film, String title, String body) { this.film = film; this.title = title; this.body = body; }
        Pg main(String n, Runnable r) { n1 = n; r1 = r; return this; }
        Pg other(String n, Runnable r) { n2 = n; r2 = r; return this; }
        Pg link(String n, Runnable r) { n3 = n; r3 = r; return this; }
        Pg back(Runnable r) { back = r; return this; }
    }

    private Pg pg() {
        if (rift()) return riftPage();
        return old() ? page2019() : quest();
    }

    /** v17, v44, v50 and v57. */
    private Pg quest() {
        final boolean n = words57(), a = s.menuVer == 2;
        final String dir = a ? "v17/" : "v57/";
        Pg p;
        switch (page) {
            case KIND:
                p = n ? new Pg(null, "Draw or place your own boundary", "Draw a Roomscale boundary for experiences that require you to move around. Or, place a Stationary boundary for seated or standing experiences.")
                        : new Pg(null, "Create Guardian Boundary", "Choose what kind of boundary you want to create.");
                p.main("Roomscale", () -> go(FLOOR)).other("Stationary", () -> go(STATION));
                if (alone) p.link("Cancel", this::cancel); else p.link("Use the headset's own boundary setup", () -> { done(false); s.headsetBoundary(); });
                return p.back(this::cancel);
            case FLOOR:
                p = new Pg(dir + "02_SET_FLOOR", n ? "Confirm floor level" : "Confirm Floor Level",
                        n ? "If the grid is lined up with the floor, select <b>Confirm</b>.\n\nIf not, select <b>Redo</b>. Move the grid by moving the thumbstick or touching the floor with your controller."
                                : "Look down at the virtual grid. If it appears to be at floor level, select <b>Confirm</b>.\n\nIf not, select <b>Reset</b>. Move the grid down by gently touching the floor with your controller before confirming.")
                        .main("Confirm", () -> go(DRAW)).other(n ? "Redo" : "Reset", () -> { s.snd.play(Sounds.SELECT); lift(); });
                if (!setup) p.link("Cancel", this::cancel).back(() -> open(KIND));
                return p;
            case DRAW:
                return new Pg(dir + "03_DRAW", n ? "Draw a Roomscale boundary" : "Define Play Area",
                        n ? "Point your controller at the floor, then press and hold the trigger button to draw a boundary for your cleared space.\n\nWe recommend 2m x 2m or bigger so you can safely move around your boundary."
                                : "Point your controller at the floor, then press and hold the trigger to draw along the boundary of your cleared play area.\n\nWe recommend a play area size of 2m x 2m or greater for roomscale experiences.")
                        .other(n ? "Switch to Stationary boundary" : "Switch to stationary boundary", () -> go(STATION)).back(() -> open(FLOOR));
            case SMALL:
                return n ? new Pg(dir + "04_DRAW_ADD", "Boundary too small", "Your boundary is smaller than 1m x 1m.\n\nTo fix this:\n\u2022 Use a Stationary boundary, which is for when you're sitting or standing in one place.\n\u2022 Or, clear more space and draw a bigger boundary.")
                        .main("Use Stationary boundary", () -> go(STATION)).other("Redraw", () -> go(DRAW)).back(() -> open(DRAW))
                        : new Pg(dir + "04_DRAW_ADD", "Define Play Area", "Your play area is less than the minimum required size of 1m x 1m. You can clear more space and redraw your play area or continue with a boundary for sitting or standing experiences only.")
                        .main("Continue", () -> go(STATION)).other("Redraw", () -> go(DRAW)).back(() -> open(DRAW));
            case FAIR:
                return new Pg(dir + "04_DRAW_ADD", n ? "Draw a Roomscale boundary" : "Define Play Area", "Your play area is less than the recommended size of 2m x 2m. You can clear more space and redraw your play area or continue with what you have.")
                        .main("Continue", () -> go(SET)).other("Redraw", () -> go(DRAW)).back(() -> open(DRAW));
            case GOOD:
                return (n ? new Pg(dir + "06_CONFIRMATION", "Confirm Roomscale boundary", "Make sure your boundary is clear to avoid bumping into anything. If your boundary looks good, select <b>Confirm</b>.")
                        : new Pg(dir + "06_CONFIRMATION", "Confirm Play Area", "Your play area meets the recommended size of 2m x 2m or greater. You can use any roomscale, standing or seated experience in this space."))
                        .main("Confirm", () -> { if (n) finish(false); else go(SET); }).other("Redraw", () -> go(DRAW)).back(() -> open(DRAW));
            case SET:
                return new Pg(dir + "06_CONFIRMATION", n ? "Confirm Boundary" : "Confirm Guardian Boundary",
                        "Look around to check that " + (a ? "your" : "this") + " boundary is correctly positioned and clear of any obstructions, including anything you could hit with your arms outstretched.\n\n"
                                + (a ? "" : "This can be used for all sitting or standing experiences. ") + "If you get too close to the edge of your play area, your " + (n ? "" : "Guardian ") + "boundary will be visible in your VR experience to alert you.")
                        .main("Confirm", () -> finish(false)).other("Redraw", () -> go(DRAW)).back(() -> open(DRAW));
            case STATION:
                return new Pg(a ? "v17/05_STATIONARY" : "v57/STATIONARY_V2_SETUP", n ? "Confirm Stationary boundary" : "Confirm Stationary Boundary",
                        n ? "Look around and make sure there's nothing you can hit with your arms or legs. Stationary boundaries are only for when you're sitting or standing in one place.\n\nWhen you get close to the boundary edge, Passthrough will fade in, and you'll see a real-time view of your physical surroundings."
                                : "Look around to check that this boundary is clear of obstructions, including anything you could hit with your arms outstretched.\n\nThis stationary Guardian is for sitting or standing experiences only. When your headset gets close to the edge of your play area, Passthrough will fade in and you'll see a real-time view of your physical environment.")
                        .main("Confirm", () -> finish(true)).link(n ? "Switch to Roomscale boundary" : "Switch to roomscale boundary", () -> go(FLOOR)).back(() -> open(setup ? FLOOR : KIND));
            default:
                p = new Pg(null, n ? "Return to your boundary" : "Return to Play Area", n ? "You've left your boundary. Please return to it now or create a new one." : "You've left your Guardian boundary. Please return or create a new boundary.");
                return again(p, n ? "Create new boundary" : "Create Guardian", "Use Stationary boundary");
        }
    }

    /** The window for when you are outside. */
    private Pg again(Pg p, String create, String here) {
        return p.main(create, () -> { s.snd.play(Sounds.SELECT); page = NONE; start((Runnable) null); if (page == INTRO) open(SINK); })
                .other(here, () -> { s.snd.play(Sounds.SELECT); MainActivity.nativeGuardDo(1, CIRCLE); save(true); });
    }

    /** The first Quest. */
    private Pg page2019() {
        switch (page) {
            case INTRO:
                return new Pg("v1/Controller_1", "Welcome to the Guardian System Setup", "The Guardian System helps you stay within your cleared play area. To begin setup, pick up your controllers and press Continue.")
                        .main("Continue", () -> go(SINK)).link(alone ? "Cancel" : "Use the headset's own boundary setup", alone ? this::cancel : () -> { done(false); s.headsetBoundary(); });
            case SINK:
                return new Pg("v1/FloorFinder", "Set Floor", "Touch your controller to the floor, then stand up and press Continue.").main("Continue", () -> go(FLOOR)).back(setup ? null : () -> open(INTRO));
            case FLOOR:
                return new Pg("v1/ConfirmFloor", "Confirm Floor", "Check that the grid is level with your floor. If not, touch your controller to the floor, then stand up and press Continue.")
                        .main("Continue", () -> go(DRAW)).link("Reset", () -> { s.snd.play(Sounds.SELECT); lift(); }).back(() -> open(SINK));
            case DRAW:
                return new Pg("v1/Draw", "Define Play Area", "Using your controller, point your laser toward the floor and hold down any button to draw along the boundary of your cleared area.")
                        .link("Stationary", () -> go(STATION)).back(() -> open(FLOOR));
            case SMALL:
                return new Pg("v1/Draw", "Define Play Area", "Your play area should be at least [1m x 1m]. Please clear more space and try again, or Continue with your current play area for a modified experience.")
                        .main("Redraw", () -> go(DRAW)).link("Continue", () -> go(STATION)).back(() -> open(DRAW));
            case FAIR:
                return new Pg("v1/Draw", "Define Play Area", "Your play area should be at least [2m x 2m]. Try clearing more space and redrawing your boundary, or select Skip for a modified experience.")
                        .main("Redraw", () -> go(DRAW)).link("Skip", () -> go(GOOD2())).back(() -> open(DRAW));
            case GOOD:
                return new Pg("v1/GuardianWallUp", "Guardian System complete", "Check that this boundary is correctly positioned from the center of your play area.\n\nYou'll get a warning if you get close to the edge of this area. If you leave your play area, you'll need to reset your Guardian System.")
                        .main("Continue", () -> go(FORWARD)).link("Redraw", () -> go(DRAW)).back(() -> open(DRAW));
            case FORWARD:
                return new Pg("v1/FrontWall_1", "Set Forward Direction", "Select your preferred forward-facing direction.").main("Continue", () -> { s.centre(); go(SET); }).back(() -> open(GOOD2()));
            case SET:
                return st[1] > 2.5f && circleNow ? new Pg("v1/StationaryWallUp", "Stationary Play Area Set", "You'll use a fixed standing or seated position for all VR experiences. You can adjust this at any time in your settings.").main("Done", () -> finish(true))
                        : new Pg("v1/GuardianWallUp", "Guardian System Boundary Set", "This is your Guardian System boundary. Make sure this area is clear each time you enter VR. You can adjust this at any time in your settings.").main("Done", () -> finish(false));
            case STATION:
                circleNow = true;
                return new Pg("v1/StationaryPlay", "Guardian System complete", "Check that this boundary is correctly positioned from a standing or seated position in the center of your play area.\n\nIf you leave your play area, you'll be asked to set a new boundary.")
                        .main("Continue", () -> go(SET)).link("Roomscale", () -> { circleNow = false; go(SINK); }).back(() -> { circleNow = false; open(setup ? SINK : INTRO); });
            default:
                return again(new Pg(null, "Outside Guardian Bounds", circle ? "We have detected that you have moved outside of your Guardian area. Please return to the safety of Guardian or recenter your experience to your current location. You may also chose to switch to a roomscale experience at this time."
                        : "We have detected that you have moved outside of your Guardian area. Please return to the safety of Guardian or create a new Guardian where you are."), circle ? "Roomscale" : "Create", circle ? "Recenter" : "Stationary");
        }
    }
    private boolean circleNow;
    private int GOOD2() { circleNow = false; return GOOD; }

    /** Dash on the Rift. */
    private Pg riftPage() {
        Pg p;
        switch (page) {
            case INTRO:
                return new Pg("rift/PICKUP_CONTROLLER", "Guardian Setup", "Guardian helps you stay within your cleared play area. If you get too close to the edge of your play area, the Guardian boundary you set up will be visible in your VR experience.")
                        .main("Continue", () -> go(FLOOR)).other("Cancel", this::cancel).back(this::cancel);
            case FLOOR:
                p = new Pg("rift/SET_FLOOR", "Set Floor Level", "Look down at the virtual grid. Move the grid down by gently touching the floor with your controller, then stand up and continue.")
                        .main("Continue", () -> { ring("r_floor", 1f); go(DRAW); }).other("Reset", () -> { s.snd.play(Sounds.SELECT); lift(); });
                return setup ? p : p.back(() -> open(INTRO));
            case DRAW:
                return new Pg("rift/DRAW_GUARDIAN", "Define Play Area", "Point your controller at the floor, then press and hold the trigger to draw along the boundary of your cleared play area. We recommend a playspace size of 2m x 2m or greater for roomscale experiences.")
                        .other("Skip", () -> go(SKIP)).back(() -> open(FLOOR));
            case SMALL:
                p = new Pg("rift/DRAW_ADD", "Define Play Area", null).main("Continue", () -> go(SKIP)).other("Redraw", () -> go(DRAW)).back(() -> open(DRAW));
                p.alert = "Your play area should be at least 1m x 1m. Please clear more space and redraw, or continue to skip this step.";
                return p;
            case FAIR:
                p = new Pg("rift/DRAW_ADD", "Define Play Area", null).main("Continue", () -> go(SET)).other("Redraw", () -> go(DRAW)).back(() -> open(DRAW));
                p.alert = "You have the minimum required play area, but some apps recommend at least a 2m x 2m play area for the best experience. Add to your play area if you have more space or continue with the current boundary.";
                return p;
            case GOOD:
                return new Pg("rift/DRAW_ADD", "Define Play Area", "You have the recommended play area for roomscale experiences.\nIf you can create additional space, add it to your play area now, or continue to complete play area setup.")
                        .main("Continue", () -> go(SET)).other("Redraw", () -> go(DRAW)).back(() -> open(DRAW));
            case SKIP:
                return new Pg(null, "Skip Guardian Setup", "Guardian is an important safety feature that helps you stay in your play area. Without it, you will not be alerted when you get close to the edge of your play area. By selecting Acknowledge, you accept that this may increase your risk of property damage or physical injury.")
                        .main("Acknowledge", () -> { s.snd.play(Sounds.SELECT); if (alone) { MainActivity.nativeGuardDo(1, CIRCLE); save(true); done(true); } else done(false); }).other("Go Back", () -> go(DRAW)).back(() -> open(DRAW));
            default:
                return new Pg("rift/GUARDIAN_WALL_UP", "Guardian Set", "This is your play area boundary. You\u2019ll get a warning if you get close to the edge of this area.\nLook around the room to check that this boundary is correctly positioned and clear of any obstructions.")
                        .main("Finish", () -> finish(false)).back(() -> open(before == SET ? GOOD : before));
        }
    }

    // ------------------------------------------------------------------ drawing

    private static final Paint HOLE = new Paint(Paint.ANTI_ALIAS_FLAG), IN = new Paint(Paint.ANTI_ALIAS_FLAG);
    static { HOLE.setXfermode(new PorterDuffXfermode(PorterDuff.Mode.CLEAR)); }

    private static final class Word { String t; boolean b; float x, w; Word(String t, boolean b) { this.t = t; this.b = b; } }

    /** Breaks a text into lines; <b>words</b> stay bold, an empty line is a gap. */
    private ArrayList<ArrayList<Word>> rows(String body, float w, float size, Typeface reg, Typeface bold) {
        ArrayList<ArrayList<Word>> out = new ArrayList<>();
        if (body == null) return out;
        boolean b = false;
        final float gap = s.measure(" ", size, reg);
        for (String par : body.split("\n", -1)) {
            ArrayList<Word> line = new ArrayList<>();
            float x = 0, in = par.startsWith("\u2022 ") ? size * 1.1f : 0;
            for (String raw : par.split(" ")) {
                boolean from = raw.contains("<b>") || b;
                String t = raw.replace("<b>", "").replace("</b>", "");
                b = raw.contains("</b>") ? false : from;
                Word d = new Word(t, from);
                d.w = s.measure(t, size, from ? bold : reg);
                if (!line.isEmpty() && x + d.w > w) { out.add(line); line = new ArrayList<>(); x = in; }
                d.x = x;
                x += "\u2022".equals(t) ? in : d.w + gap;
                line.add(d);
            }
            out.add(line);
        }
        return out;
    }
    private float text(Canvas c, ArrayList<ArrayList<Word>> l, float x, float y, float w, float size, float lineH, int color, Typeface reg, Typeface bold, boolean centre) {
        for (ArrayList<Word> r : l) {
            Word e = r.isEmpty() ? null : r.get(r.size() - 1);
            float o = centre && e != null ? (w - e.x - e.w) / 2 : 0;
            for (Word d : r) if (!d.t.isEmpty()) s.txt(c, d.t, x + o + d.x, y + lineH / 2 + size * .36f, size, color, d.b ? bold : reg, Paint.Align.LEFT, 0);
            y += lineH;
        }
        return y;
    }

    /** The film shows through a hole in the window; until its first picture comes the hole is black. */
    private void film(Canvas c, String name, RectF r, float rad) {
        if (name == null) { s.gpuVideo.stop(); return; }
        String a = "setup/guard/" + name + ".mp4";
        if (!s.gpuVideo.isCurrent(a)) { s.gpuVideo.play(s.act, a, 0f, true); filmSeen = false; }
        s.gpuVideo.under = true;
        float[] m = new float[9];
        c.getMatrix().getValues(m);
        s.gpuVideo.place(Shell.P_MAIN, new RectF(m[0] * r.left + m[2], m[4] * r.top + m[5], m[0] * r.right + m[2], m[4] * r.bottom + m[5]), c.getWidth(), c.getHeight(), 1f, 0f);
        if (s.gpuVideo.visible()) c.drawRoundRect(r, rad, rad, HOLE); else { IN.setColor(0xFF000000); c.drawRoundRect(r, rad, rad, IN); }
    }

    private void arrow(Canvas c, float cx, float cy, float u, float size, int ink, Runnable go) {
        RectF r = new RectF(cx - 24 * u, cy - 24 * u, cx + 24 * u, cy + 24 * u);
        s.button(c, Shell.P_MAIN, "gn:back", r, 24 * u, 0, 0x22FFFFFF, () -> { s.snd.play(Sounds.BACK); go.run(); });
        s.drawIcon(c, "arrow_left_filled_24", cx, cy, size * u, ink);
    }

    void draw(Canvas c) {
        Pg p = pg();
        final Paint wipe = HOLE;
        c.drawRect(0, 0, W, H, wipe);
        if (rift()) drawRift(c, p); else if (old()) draw2019(c, p); else drawQuest(c, p);
    }

    /** system_dialog: 512 wide; the film, 12, the title in 48, 12, the text, 12, buttons of 40, 24. In v17 the gaps are 24 and the sides 32. */
    private void drawQuest(Canvas c, Pg p) {
        final boolean a = s.menuVer == 2;
        final Typeface reg = s.tfRegular, bold = Typeface.create("sans-serif", Typeface.BOLD);
        final float side = a ? 32 : 24;
        float u = 2f, h = 0;
        ArrayList<ArrayList<Word>> body = null;
        final float filmH = p.film == null ? 0 : a ? 310 : 512 * 388f / 640f;
        for (int k = 0; k < 2; k++) {
            body = rows(p.body, (512 - 2 * side) * u, 14 * u, reg, bold);
            h = filmH + (a ? 24 + 28 + 24 : (filmH > 0 ? 12 : 24) + 48 + 12) + body.size() * 20 + (a ? 24 : 12) + (p.n1 != null || p.n2 != null ? 40 : -12) + (p.n3 != null ? (a ? 8 : 12) + 40 : 0) + 24;
            if (h * u <= H) break;
            u = H / h;
        }
        final float w = 512 * u, x = (W - w) / 2, y = (H - h * u) / 2, rad = (a ? 12 : 12) * u;
        box = new RectF(x, y, x + w, y + h * u);
        IN.setColor(s.C_PANEL | 0xFF000000);
        c.drawRoundRect(box, rad, rad, IN);
        s.outline(c, new RectF(x + .5f, y + .5f, x + w - .5f, y + h * u - .5f), rad, a ? 0xFF3B3B3B : 0x22FFFFFF, u);
        film(c, p.film, new RectF(x, y, x + w, y + filmH * u), rad);
        float ty = y + filmH * u + (a ? 24 : filmH > 0 ? 12 : 24) * u, th = (a ? 28 : 48) * u;
        s.txt(c, p.title, W / 2f, ty + th / 2 + 24 * u * .36f, 24 * u, s.C_TEXT, bold, Paint.Align.CENTER, w - 2 * (24 + 60) * u);
        if (p.back != null) arrow(c, x + (side + 24) * u, ty + th / 2, u, 24, s.C_SUB, p.back);
        ty += th + (a ? 24 : 12) * u;
        ty = text(c, body, x + side * u, ty, w - 2 * side * u, 14 * u, 20 * u, s.C_TEXT, reg, bold, false) + (a ? 24 : 12) * u;
        final float br = (s.roundButtons() ? 20 : 4) * u, x0 = x + side * u, x1 = x + w - side * u, gap = (a ? 8 : 12) * u;
        final boolean two = p.n1 != null && p.n2 != null;
        final float mid = (x0 + x1) / 2;
        if (p.n2 != null) {
            RectF r = new RectF(x0, ty, two ? mid - gap / 2 : x1, ty + 40 * u);
            s.button(c, Shell.P_MAIN, "gn:2", r, br, s.C_CARD, s.C_HOVER, p.r2);
            s.txt(c, p.n2, r.centerX(), r.centerY() + 5 * u, 14 * u, s.C_TEXT, s.tfMedium, Paint.Align.CENTER, r.width() - 24 * u);
        }
        if (p.n1 != null) {
            RectF r = new RectF(two ? mid + gap / 2 : x0, ty, x1, ty + 40 * u);
            s.button(c, Shell.P_MAIN, "gn:1", r, br, s.C_BLUE, s.C_ACCENT, p.r1);
            s.txt(c, p.n1, r.centerX(), r.centerY() + 5 * u, 14 * u, 0xFFFFFFFF, s.tfMedium, Paint.Align.CENTER, r.width() - 24 * u);
        }
        ty += (p.n1 != null || p.n2 != null ? 40 : 0) * u + gap;
        if (p.n3 != null) {
            float tw = s.measure(p.n3, 14 * u, s.tfMedium) / 2 + 20 * u;
            RectF r = new RectF(mid - tw, ty, mid + tw, ty + 40 * u);
            s.button(c, Shell.P_MAIN, "gn:3", r, br, 0, 0x22FFFFFF, p.r3);
            s.txt(c, p.n3, mid, r.centerY() + 5 * u, 14 * u, 0xFFC1C1C1, s.tfMedium, Paint.Align.CENTER, 0);
        }
    }

    /** guardian_dialog: 355 wide, a place of 200 for the film above it, then title, text and buttons of 28 below each other. */
    private void draw2019(Canvas c, Pg p) {
        final float u = 2.2f, w = 355 * u, x = (W - w) / 2, in = 25 * u;
        final Typeface reg = s.tfRegular, bold = Typeface.create("sans-serif", Typeface.BOLD);
        ArrayList<ArrayList<Word>> tl = rows(p.title, w - 2 * in - 48 * u, 20 * u, bold, bold), bl = rows(p.body, w - 20 * u, 15 * u, reg, bold);
        float dh = 15 + tl.size() * 24 + 12 + 5 + bl.size() * 18 + 15 + (p.n1 != null ? 33 : 0) + (p.n2 != null ? 33 : 0) + (p.n3 != null ? 23 : 0) + 15, fh = p.film != null ? 200 + 29 : 0;
        final float y = (H - (dh + fh) * u) / 2;
        box = new RectF(x, y, x + w, y + (dh + fh) * u);
        film(c, p.film, new RectF(x, y, x + w, y + 200 * u), 3 * u);
        final float dy = y + fh * u;
        s.rrect(c, x, dy, x + w, dy + dh * u, 3 * u, 0xFF111111);
        if (p.back != null) {
            RectF r = new RectF(x + in, dy + 21 * u, x + in + 24 * u, dy + 45 * u);
            s.button(c, Shell.P_MAIN, "gn:back", r, 12 * u, 0, 0x22FFFFFF, () -> { s.snd.play(Sounds.BACK); p.back.run(); });
            s.drawIcon(c, "arrow_left_filled_24", r.centerX(), r.centerY(), 24 * u, 0xFFDDDDDD);
        }
        float ty = text(c, tl, x + in + 24 * u, dy + 15 * u, w - 2 * in - 48 * u, 20 * u, 24 * u, 0xFFDDDDDD, bold, bold, true) + 17 * u;
        ty = text(c, bl, x + 10 * u, ty, w - 20 * u, 15 * u, 18 * u, 0xFFDDDDDD, reg, bold, true) + 15 * u;
        String[] n = {p.n1, p.n2};
        Runnable[] go = {p.r1, p.r2};
        for (int i = 0; i < 2; i++) {
            if (n[i] == null) continue;
            RectF r = new RectF(x + 50 * u, ty, x + w - 50 * u, ty + 28 * u);
            s.button(c, Shell.P_MAIN, "gn:" + (i + 1), r, 4 * u, 0xFF005BB7, 0xFF0880FA, go[i]);
            s.txt(c, n[i], r.centerX(), r.centerY() + 5.4f * u, 15 * u, 0xFFEEEEEE, reg, Paint.Align.CENTER, r.width() - 12 * u);
            ty += 33 * u;
        }
        if (p.n3 != null) {
            float tw = s.measure(p.n3, 15 * u, reg) / 2 + 12 * u;
            RectF r = new RectF(W / 2f - tw, ty - 2 * u, W / 2f + tw, ty + 20 * u);
            boolean hot = "gn:3".equals(s.hoverId);
            s.button(c, Shell.P_MAIN, "gn:3", r, 4 * u, 0, 0, p.r3);
            s.txt(c, p.n3, W / 2f, r.centerY() + 5.4f * u, 15 * u, hot ? 0xFFFFFFFF : 0xFF419FFF, reg, Paint.Align.CENTER, 0);
        }
    }

    /** Dash: 600 wide; the film 363, 38, title of 28 next to the arrow, 14, text of 18, 33, buttons of 48, 40. */
    private void drawRift(Canvas c, Pg p) {
        s.loadRiftFonts();
        final Typeface reg = s.tfRiftReg != null ? s.tfRiftReg : s.tfRegular, bold = s.tfRiftBold != null ? s.tfRiftBold : s.tfMedium;
        final float fh = p.film != null ? 363 : 0;
        float u = 1.8f, h = 0;
        ArrayList<ArrayList<ArrayList<Word>>> par = null;
        ArrayList<ArrayList<Word>> al = null;
        for (int k = 0; k < 2; k++) {
            par = new ArrayList<>();
            float t = 0;
            if (p.body != null) for (String b : p.body.split("\n")) { ArrayList<ArrayList<Word>> r = rows(b, 520 * u, 18 * u, reg, bold); t += r.size() * (par.isEmpty() ? 22 : 26) + (par.isEmpty() ? 0 : 16); par.add(r); }
            al = rows(p.alert, (520 - 74) * u, 18 * u, reg, bold);
            if (p.alert != null) t += Math.max(24, al.size() * 22) + 30;
            h = fh + 38 + 48 + 14 + t + 33 + 48 + 40;
            if (h * u <= H) break;
            u = H / h;
        }
        final float w = 600 * u, x = (W - w) / 2, y = (H - h * u) / 2, rad = 8 * u;
        box = new RectF(x, y, x + w, y + h * u);
        IN.setColor(0xFF111111);
        c.drawRoundRect(box, rad, rad, IN);
        film(c, p.film, new RectF(x, y, x + w, y + fh * u), p.film == null ? 0 : rad);
        float ty = y + (fh + 38) * u;
        s.txt(c, p.title, W / 2f + (p.back != null ? 18 * u : 0), ty + 24 * u + 10 * u, 28 * u, 0xFFEEEEEE, reg, Paint.Align.CENTER, w - 160 * u);
        if (p.back != null) arrow(c, x + (40 - 12 + 24) * u, ty + 24 * u, u, 24, 0xFFEEEEEE, p.back);
        ty += (48 + 14) * u;
        if (p.alert != null) {
            float ah = Math.max(24, al.size() * 22) + 30;
            s.rrect(c, x + 40 * u, ty, x + 560 * u, ty + ah * u, 0, 0xFF222222);
            s.drawIcon(c, "warning_filled_24", x + (40 + 15 + 10 + 12) * u, ty + ah / 2 * u, 24 * u, 0xFFECAE00);
            text(c, al, x + (40 + 15 + 44) * u, ty + (ah - al.size() * 22) / 2 * u, (520 - 74) * u, 18 * u, 22 * u, 0xFFEEEEEE, reg, bold, true);
            ty += ah * u;
        }
        for (int i = 0; i < par.size(); i++) { if (i > 0) ty += 16 * u; ty = text(c, par.get(i), x + 40 * u, ty, 520 * u, 18 * u, (i == 0 ? 22 : 26) * u, 0xFFEEEEEE, reg, bold, true); }
        ty = y + (h - 88) * u;
        final boolean two = p.n1 != null && p.n2 != null;
        for (int i = 0; i < 2; i++) {
            String n = i == 0 ? p.n2 : p.n1;
            if (n == null) continue;
            RectF r = two ? new RectF(x + (40 + i * 268) * u, ty, x + (40 + i * 268 + 252) * u, ty + 48 * u) : new RectF(x + 40 * u, ty, x + 560 * u, ty + 48 * u);
            s.button(c, Shell.P_MAIN, "gn:" + (i == 0 ? 2 : 1), r, 4 * u, i == 0 ? 0xFF333333 : 0xFF005BB7, i == 0 ? 0xFF666666 : 0xFF0880FA, i == 0 ? p.r2 : p.r1);
            s.txt(c, n, r.centerX(), r.centerY() + 6.5f * u, 18 * u, 0xFFEEEEEE, reg, Paint.Align.CENTER, r.width() - 30 * u);
        }
    }
}
