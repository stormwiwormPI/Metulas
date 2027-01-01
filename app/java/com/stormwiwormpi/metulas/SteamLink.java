package com.stormwiwormpi.metulas;

import android.app.Activity;
import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.LinearGradient;
import android.graphics.Paint;
import android.graphics.RectF;
import android.graphics.Shader;
import android.graphics.Typeface;
import android.net.Uri;
import android.os.Environment;
import android.os.StatFs;
import android.os.SystemClock;
import android.util.Log;

import org.json.JSONArray;
import org.json.JSONException;
import org.json.JSONObject;

import java.util.ArrayList;
import java.util.HashMap;
import java.util.Iterator;
import java.util.List;
import java.util.Map;
import java.util.concurrent.ConcurrentHashMap;

/**
 * What stands behind Valve's menu pages: the Quest apps are its library, Metulas' friends its friends, and every setting
 * of the pages changes the headset or Metulas. Pages call in through call(); changes go out as window.__mx(key, value).
 */
final class SteamLink {
    private static final String TAG = "SteamLink", VALS = "steamvr_values";
    private final Activity act;
    private final Shell sh;
    private final SteamUi ui;
    final SteamFiles files;

    SteamLink(Activity act, Shell shell, SteamUi ui) {
        files = new SteamFiles(act, shell, this);
        this.act = act;
        sh = shell;
        this.ui = ui;
        try { vals = new JSONObject(sh.prefs.getString(VALS, "{}")); } catch (JSONException e) { vals = new JSONObject(); }
    }

    // ------------------------------------------------------------------ state for the pages

    private final Map<String, String> pkgOf = new ConcurrentHashMap<>();        // app number in the pages -> package
    private final Map<String, String> last = new ConcurrentHashMap<>();         // what the page was told last
    private final Map<String, Integer> artVer = new ConcurrentHashMap<>();
    private volatile boolean first;
    private double nextTick;

    /** The number an app has in Steam's pages; stays the same as long as the package name does. */
    static int idOf(String pkg) {
        int h = pkg.hashCode();
        h ^= h >>> 15;
        return 1_000_000_000 + ((h & 0x7FFFFFFF) % 1_000_000_000);
    }

    String pkg(Object id) { String s = String.valueOf(id); return pkgOf.get(s.startsWith("steam.app.") ? s.substring(10) : s); }

    /** Shell thread, every frame. */
    void tick(double t) {
        if (t < nextTick) return;
        nextTick = t + (files.busy() ? 0.4 : 0.7);
        files.tick();
        try { collect(); } catch (Throwable e) { Log.w(TAG, "collect", e); }
    }

    /** At once: whether the dashboard is open. */
    void dash(boolean on) { put("dash", on); }

    /** Asks for an update at the next frame. */
    void soon() { nextTick = 0; }
    /** A game was closed: the page hears what runs now even when Metulas thinks that it knows already. */
    void gameClosed() { last.remove("running"); nextTick = 0; }

    private void put(String k, Object v) {
        String s = String.valueOf(v);
        if (s.equals(last.put(k, s)) || !ui.ready) return;
        ui.js("window.__mx&&__mx(" + JSONObject.quote(k) + "," + s.replace("</", "<\\/") + ")");
    }

    /** The page is up: what changed while it was loading goes out now. */
    void ready() { for (Map.Entry<String, String> e : last.entrySet()) ui.js("window.__mx&&__mx(" + JSONObject.quote(e.getKey()) + "," + e.getValue().replace("</", "<\\/") + ")"); }

    private void collect() throws JSONException {
        put("me", new JSONObject().put("name", sh.stName()).put("av", sh.stPfpVersion()));
        JSONArray apps = new JSONArray();
        for (Apps.App a : sh.apps.apps) {
            if (a.pkg == null || a.pkg.startsWith("metulas.") || a.pkg.equals(act.getPackageName())) continue;
            int id = idOf(a.pkg);
            pkgOf.put(String.valueOf(id), a.pkg);
            long[] use = sh.stUse(a.pkg);                                       // minutes, last start (s), place in the history
            Integer v = artVer.get(a.pkg);
            apps.put(new JSONObject().put("id", id).put("name", a.label).put("mins", use[0]).put("last", use[1]).put("mru", use[2])
                    .put("size", a.sizeBytes).put("installed", a.installTime / 1000).put("vr", a.vr).put("tool", sh.stIsTool(a)).put("side", a.unknownSource).put("art", v == null ? 1 : v).put("inside", sh.insideState(a)).put("over", sh.overGame(a.pkg)));
        }
        put("apps", apps);
        String run = sh.stRunning();
        put("running", run == null ? 0 : idOf(run));
        put("friends", sh.stFriends());
        put("power", sh.stBattery());
        put("hmd", sh.stDisplay());
        put("sound", new JSONObject().put("volume", r2(sh.stVolume())).put("mic", sh.stMicMuted()));
        put("room", sh.stRoom());
        put("chap", sh.guard.status());
        put("clock24", sh.is24h());
        put("dnd", sh.prefs.getBoolean("dnd", false));
        put("sleep", sh.stSleep());
        put("dash", !ui.ready || sh.stShown());       // open while it loads: a closed one shows no windows and would never be ready
        put("panel", sh.stPanel());
        put("dl", files.downloads());
        put("media", files.media());
        put("tabs", sh.stTabs());
        put("extra", sh.stExtra());
        put("net", sh.stNet());
        if (last.get("disk") == null || Math.random() < 0.02) {
            StatFs f = new StatFs(Environment.getDataDirectory().getPath());
            put("disk", new JSONObject().put("total", f.getTotalBytes()).put("free", f.getAvailableBytes()));
            put("sys", sh.stSystem());
        }
        first = true;
    }

    static double r2(double v) { return Math.round(v * 100) / 100.0; }

    /** All of it at once, for a page that has just been loaded. */
    private String all() throws Exception {
        for (int i = 0; i < 60 && !first; i++) Thread.sleep(50);
        StringBuilder b = new StringBuilder("{");
        for (Map.Entry<String, String> e : last.entrySet()) b.append(b.length() > 1 ? "," : "").append(JSONObject.quote(e.getKey())).append(':').append(e.getValue());
        return b.append('}').toString();
    }

    // ------------------------------------------------------------------ calls from the pages (any thread)

    /** Returns null or a value; Raw text is JSON already. */
    Object call(String f, JSONArray a) throws Exception {
        final Object v = a.opt(0);
        switch (f) {
            case "state": return new JSONObject(all());
            case "launch": case "resume": { final String p = pkg(v); if (p == null && files.open(a.optInt(0))) return null; sh.post(() -> sh.stLaunch(p)); return null; }
            case "stopApp": case "quitApp": { final String p = v == null ? sh.stRunning() : pkg(v); sh.post(() -> sh.stQuit(p)); return null; }
            case "uninstall": { final String p = pkg(v); sh.post(() -> sh.stUninstall(p)); return null; }
            case "inside": { final String p = pkg(v), w = a.optString(1); final boolean on = a.optBoolean(2); sh.post(() -> sh.stInside(p, w, on)); return null; }
            case "appInfo": { final String p = pkg(v); sh.post(() -> sh.stAppInfo(p)); return null; }
            case "tab": sh.post(() -> { sh.stTab(((Number) v).intValue()); soon(); }); return null;
            case "action": { final Object on = a.opt(1); sh.post(() -> { sh.stAction(((Number) v).intValue(), on instanceof Boolean ? (Boolean) on : null); soon(); }); return null; }
            case "brightness": sh.post(() -> sh.stBrightness(((Number) v).floatValue())); return null;
            case "hmd": hmd((JSONObject) v); return null;
            case "volume": sh.post(() -> sh.stVolume(((Number) v).floatValue())); return null;
            case "getVolume": return r2(sh.stVolume());
            case "micMute": sh.post(() -> { if (sh.stMicMuted() != Boolean.TRUE.equals(v)) sh.stToggleMic(); soon(); }); return null;
            case "micMuted": return sh.stMicMuted();
            case "text": sh.post(() -> sh.stText(String.valueOf(v))); return null;
            case "textDone": sh.post(sh::closeKeyboard); return null;
            case "open": sh.post(() -> sh.stOpen(String.valueOf(v))); return null;
            case "pref": { final Object x = a.opt(1); sh.post(() -> { sh.stPref(String.valueOf(v), x); soon(); }); return null; }
            case "dim": MainActivity.nativeSetDim(((Number) v).floatValue()); return null;
            case "sleep": sh.post(() -> sh.stSleep(((Number) v).intValue())); return null;
            case "setupDone": Setup.done(sh.prefs); return null;
            case "restart": sh.post(sh::stRestart); return null;
            case "version": return "2.15.4";
            case "vrValues": return values();
            case "vrset": set(String.valueOf(v), a.isNull(1) ? null : a.opt(1)); return null;
            case "vrInfo": return sh.stDisplay();
            case "vrApps": return vrApps();
            case "vrAppGet": { final String p = pkg(v); return sh.stAppVideoGet(p == null ? "" : p); }
            case "vrAppSet": { final JSONObject o = (JSONObject) v; final String k = o.optString("app"), p = k.isEmpty() ? "" : pkg(k); if (p != null) { o.put("app", p); sh.post(() -> sh.stAppVideoSet(o)); } return null; }
            case "playArea": return sh.stPlayArea();
            case "bounds": bounds = Boolean.TRUE.equals(v); MainActivity.nativeGuardDo(7, bounds ? 1 : 0); return null;
            case "guard": { final String w = String.valueOf(v); final int n = a.optInt(1); final boolean no = a.optBoolean(2); sh.post(() -> { guardCall(w, n, no); soon(); }); return null; }
            case "hideDash": sh.post(() -> sh.stHide(String.valueOf(v))); return null;
            case "web": sh.post(() -> sh.stWeb(String.valueOf(v))); return null;
            default: { Object r = files.call(f, a); return r == SteamFiles.NOT_MINE ? null : r; }
        }
    }

    private JSONArray vrApps() throws JSONException {
        JSONArray o = new JSONArray();
        String run = sh.stRunning();
        for (Apps.App a : sh.apps.apps) {
            if (a.pkg == null || !a.vr || a.pkg.startsWith("metulas.") || sh.stIsTool(a)) continue;
            o.put(new JSONObject().put("key", "steam.app." + idOf(a.pkg)).put("name", a.label).put("is_autolaunch", false).put("current_scene_process", a.pkg.equals(run))
                    .put("is_dashboard_overlay", false).put("image_path", "/assets/" + idOf(a.pkg) + "/header.jpg").put("image_path_capsule", "/assets/" + idOf(a.pkg) + "/library_600x900.jpg"));
        }
        return o;
    }

    private void hmd(JSONObject q) {
        sh.post(() -> {
            if (q.has("user_brightness_value")) sh.stBrightness((float) q.optDouble("user_brightness_value", 1));
            if (q.has("refresh_rate_value")) sh.stRate((float) q.optDouble("refresh_rate_value", 90));
            if (q.has("supersample_manual_override")) sh.stRes(q.optBoolean("supersample_manual_override"), -1f);
            if (q.has("supersample_scale_value")) sh.stRes(true, (float) q.optDouble("supersample_scale_value", 1));
            if (q.has("perf_graph_in_hmd")) sh.stPref("st_perf_overlay", q.optBoolean("perf_graph_in_hmd"));
            if (q.has("motion_smoothing")) sh.stPref("st_motion_smooth", q.optBoolean("motion_smoothing"));
            soon();
        });
    }

    // ------------------------------------------------------------------ SteamVR's own settings: every value is kept, the ones below also do something

    private JSONObject vals;
    private volatile boolean bounds;

    private double num(String k, double d) { synchronized (this) { return vals.optDouble("/settings/" + k, d); } }
    private boolean flag(String k, boolean d) { synchronized (this) { return vals.optBoolean("/settings/" + k, d); } }
    private String str(String k, String d) { synchronized (this) { return vals.optString("/settings/" + k, d); } }

    private JSONObject values() throws JSONException {
        JSONObject o;
        synchronized (this) { o = new JSONObject(vals.toString()); }
        JSONObject d = sh.stDisplay();
        o.put("/settings/steamvr/analogGain", Math.pow(d.optDouble("brightness", 1), 2.2));      // the gain of the panels, not what the slider shows
        o.put("/settings/steamvr/nightmode", sh.prefs.getBoolean("night", false));
        o.put("/settings/steamvr/preferredRefreshRate", d.optDouble("rate", 90));
        o.put("/settings/steamvr/supersampleManualOverride", d.optBoolean("manual"));
        o.put("/settings/steamvr/supersampleScale", d.optDouble("scale", 1));
        o.put("/settings/steamvr/motionSmoothing", sh.prefs.getBoolean("st_motion_smooth", false));
        o.put("/settings/notifications/DoNotDisturb", sh.prefs.getBoolean("dnd", false));
        o.put("/settings/camera/enableCamera", true);
        return o;
    }

    private void set(String key, Object v) {
        synchronized (this) {
            if (v == null) vals.remove(key);
            else try { vals.put(key, v); } catch (JSONException ignored) { }
            sh.prefs.edit().putString(VALS, vals.toString()).apply();
        }
        final String k = key.startsWith("/settings/") ? key.substring(10) : key;
        sh.post(() -> { apply(k, v); soon(); });
    }

    private void apply(String k, Object v) {
        boolean on = Boolean.TRUE.equals(v);
        double n = v instanceof Number ? ((Number) v).doubleValue() : 0;
        switch (k) {
            case "steamvr/analogGain": sh.stBrightness(v == null ? 1f : (float) Math.pow(Math.max(0, n), 1 / 2.2)); return;
            case "steamvr/nightmode": sh.stPref("night", on); return;
            case "steamvr/preferredRefreshRate": sh.stRate(v == null ? 90f : (float) n); return;
            case "steamvr/supersampleManualOverride": sh.stRes(on, -1f); return;
            case "steamvr/supersampleScale": if (v != null) sh.stRes(true, (float) n); return;
            case "steamvr/motionSmoothing": sh.stPref("st_motion_smooth", on); return;
            case "steamvr/allowSupersampleFiltering": sh.stPref("st_supersample", v == null || on); return;
            case "steamvr/overlayRenderQuality_2": sh.stPref("st_overlay_qual", v == null ? 0 : (int) n); return;
            case "steamvr/doNotFadeToGrid": sh.stPref("st_fade_grid", !on); return;
            case "notifications/DoNotDisturb": sh.stPref("dnd", on); return;
            case "perfcheck/perfGraphInHMD": sh.stPref("st_perf_overlay", on); return;
            case "camera/roomView": if (v != null && n == 0 && sh.stRoom()) sh.stRoom(false); pushEnv(); return;        // only allows it; the button in the bar switches it
            case "dashboard/showDesktop": sh.stPref("st_show_desk", on); return;
            case "dashboard/showPowerOptions": sh.stPref("st_show_power", v == null || on); return;
            case "dashboard/allowAppQuitting": sh.stPref("st_allow_quit", v == null || on); return;
            case "dashboard/position": case "dashboard/dashboardScale": sh.stDashboard(str("dashboard/position", ""), (float) num("dashboard/dashboardScale", 1)); return;
            default:
                if (k.startsWith("collisionBounds/")) sh.guard.look();
                else if (k.startsWith("steamvr/") || k.startsWith("camera/")) pushEnv();
        }
    }

    // ------------------------------------------------------------------ the play area (Valve's page asks, Guard and the renderer do it)

    private void guardCall(String w, int n, boolean cancelled) {
        Guard g = sh.guard;
        switch (w) {
            case "erase": MainActivity.nativeGuardDo(2, 0); return;
            case "radius": MainActivity.nativeGuardDo(1, Guard.CIRCLE); return;
            case "floor": if (n == 1) MainActivity.nativeGuardDo(3, 1.05f); return;                          // 1 = start again; the others are what we do anyway
            case "step":                                                                                      // 7 all on one page, 2 and 3 the floor, 4 the circle, 5 a drawn line
                if (n == 0 && cancelled) g.reload();
                g.room(n == 7 ? 2 : n == 2 || n == 3 ? 1 : n == 4 ? 3 : n == 5 ? 4 : 0);
                return;
            case "keep": g.keep(n == 1); return;
            case "quick": g.quick(); return;
            case "clear": g.forget(); return;
            default:
        }
    }

    /** Dense, medium, squares, sparse, floor only; the colour's fourth number is how solid the wall is. */
    void guard(float[] f) {
        int k = (int) num("collisionBounds/CollisionBoundsStyle", 2);
        f[0] = k == 4 ? 4 : k == 2 ? 3 : 2;
        f[1] = k == 0 ? .10f : k == 3 ? .50f : .25f;
        f[2] = .005f / f[1];
        f[3] = (float) num("collisionBounds/CollisionBoundsColorGammaA", 153) / 255f;
        f[4] = (float) num("collisionBounds/CollisionBoundsWallHeight", 2.4);
        String[] n = {"R", "G", "B"};
        for (int i = 0; i < 3; i++) for (int c = 0; c < 4; c++) f[5 + c * 3 + i] = (float) num("collisionBounds/CollisionBoundsColorGamma" + n[i], i == 0 ? 0 : 255) / 255f;
    }
    static void guardDefault(float[] f) { float[] d = {3, .25f, .02f, .6f, 2.4f, 0, 1, 1, 0, 1, 1, 0, 1, 1, 0, 1, 1}; System.arraycopy(d, 0, f, 0, 17); }
    boolean guardFloor() { return flag("collisionBounds/CollisionBoundsGroundPerimeterOn", false); }
    float guardRange() { return (float) num("collisionBounds/CollisionBoundsFadeDistance", .7); }

    // ------------------------------------------------------------------ the Steam Frame's environment

    /** Aurora colours of SteamVR 2.15 for the Steam Frame, as sRGB: north, east, south, west. */
    private static final int[][] PALETTES = {
            {0x0056D6, 0x0056D6, 0xBE20B8, 0xBE20B8}, {0xD13434, 0xD13434, 0x4C67EB, 0x4C67EB}, {0x13BA60, 0x13BA60, 0x0056D6, 0x0056D6}, {0xAC6210, 0xAC6210, 0xBE20B8, 0xBE20B8},
            {0x1B8979, 0x1B8979, 0xAC6210, 0xAC6210}, {0x7F7F7F, 0x7F7F7F, 0x333333, 0x333333}, {0x00A2FF, 0xAC6210, 0x662500, 0xAC6210}, {0xD97200, 0x157FB8, 0x044366, 0x157FB8},
            {0xD97200, 0x730539, 0x172172, 0x730539}, {0x13BA60, 0x660463, 0x172172, 0x660463}, {0xBE20B8, 0x154D13, 0x172172, 0x154D13}, {0xD13434, 0x907313, 0x1B8979, 0x913FED},
            {0xD13434, 0xD13434, 0x580E0E, 0x580E0E}, {0xBD5215, 0xBD5215, 0x4E1D03, 0x4E1D03}, {0xAC6210, 0xAC6210, 0x462402, 0x462402}, {0x907313, 0x907313, 0x3A2C03, 0x3A2C03},
            {0x6E8117, 0x6E8117, 0x2A3305, 0x2A3305}, {0x3D8B39, 0x3D8B39, 0x143713, 0x143713}, {0x1B8979, 0x1B8979, 0x06362F, 0x06362F}, {0x157FB8, 0x157FB8, 0x03324C, 0x03324C},
            {0x4C67EB, 0x4C67EB, 0x172172, 0x172172}, {0x913FED, 0x913FED, 0x3C0B6A, 0x3C0B6A}, {0xBE20B8, 0xBE20B8, 0x4F034D, 0x4F034D}, {0xD11F72, 0xD11F72, 0x58042C, 0x58042C}};
    private static final int USER_PALETTE = 1000;
    private String skyShown = "";

    /** The four aurora colours in use, sRGB 0..1. */
    private float[] colours() {
        int p = (int) num("steamvr/auroraPalette", 0);
        float[] o = new float[12];
        if (p == USER_PALETTE) {
            String h = str("steamvr/auroraUserColor", "").replaceAll("[^0-9a-fA-F]", "");
            if (h.length() >= 6) {
                for (int i = 0; i < 12; i++) {
                    int at = i / 3 * 6 + i % 3 * 2;
                    if (at + 2 > h.length()) at = i % 3 * 2;
                    o[i] = Integer.parseInt(h.substring(at, at + 2), 16) / 255f;
                }
                return o;
            }
            p = 0;
        }
        int[] c = PALETTES[Math.max(0, Math.min(PALETTES.length - 1, p))];
        for (int i = 0; i < 12; i++) o[i] = (c[i / 3] >> (16 - 8 * (i % 3)) & 255) / 255f;
        return o;
    }

    /** Tells the renderer what the room looks like: the aurora or a picture, its colours, and the look of the cameras. */
    void pushEnv() {
        float[] c = colours(), f = new float[24];
        boolean picture = (int) num("steamvr/environmentMode", 1) == 0;
        f[0] = picture ? 2 : 1;
        System.arraycopy(c, 0, f, 1, 12);
        f[13] = 0;
        f[14] = (float) num("steamvr/auroraSpeed", 1);
        f[15] = (float) num("steamvr/auroraHeight", 1);
        f[16] = (float) num("steamvr/auroraColorBrightness", .85);
        f[17] = flag("steamvr/auroraLightShafts", true) ? 1 : 0;
        f[18] = (float) num("steamvr/auroraHueAnimSpeed", 0);
        f[19] = (float) num("steamvr/envBrightnessNominal", 1);
        f[20] = .5f;
        f[21] = (float) num("steamvr/backgroundCameraHeight", 1.6);
        f[22] = flag("steamvr/backgroundUseDomeProjection", true) ? (float) num("steamvr/backgroundDomeRadius", 22) : 0;
        f[23] = 0;
        MainActivity.nativeSetFrameEnv(f);
        if (picture) sky(str("steamvr/background", "backgrounds/skybox_dome_blue.png"));
        // Room View: the Frame's cameras see black and white, and its vrcompositor multiplies that by one colour
        int style = (int) num("camera/roomViewStyle", 0);                       // 1 coloured edges, 2 coloured ghosts, 3 see-through, 0 and 4 opaque
        boolean lines = style == 1 || style == 2;
        boolean tint = !sh.prefs.getBoolean("steam_pt_real", false);        // Metulas' own switch: the real colours of a Quest 3
        float[] tc = frameTint((float) num("camera/monochromeTintHue", .67));
        if (flag("steamvr/contentAwareRoomviewMonochromeTint", true)) {
            // the Frame lets the colours of the window in front run into the room around it; the Quest can only tint the whole picture, so this is a share of it
            float[] w = new float[3];
            for (int i = 0; i < 4; i++) { float[] q = paleTint(c[i * 3], c[i * 3 + 1], c[i * 3 + 2]); for (int k = 0; k < 3; k++) w[k] += q[k] / 4; }
            for (int k = 0; k < 3; k++) tc[k] += (w[k] - tc[k]) * .2f;
        }
        float[] rv = {tint || lines ? 1 : 2, tc[0], tc[1], tc[2], lines ? (style == 1 ? 0f : .16f) : style == 3 ? .6f : 1f, style == 1 ? 1f : style == 2 ? .8f : 0f};
        MainActivity.nativeSetRoomView(rv);
    }

    /** The Frame's own sums (vrcompositor of SteamVR 2.15), in linear light: every colour gets the same brightness, .65. */
    private static float[] evenTint(float r, float g, float b) {
        float k = .65f / Math.max(.1f, .3f * r + .5f * g + .2f * b);
        return new float[]{r * k, g * k, b * k};
    }
    /** The colour of "Camera Color Tint": this hue at .85 saturation. */
    static float[] frameTint(float hue) {
        float h = (hue - (float) Math.floor(hue)) * 6, s = .85f; int i = (int) h; float f = h - i, p = 1 - s, q = 1 - s * f, u = 1 - s * (1 - f);
        switch (i) {
            case 0: return evenTint(1, u, p);
            case 1: return evenTint(q, 1, p);
            case 2: return evenTint(p, 1, u);
            case 3: return evenTint(p, q, 1);
            case 4: return evenTint(u, p, 1);
            default: return evenTint(1, p, q);
        }
    }
    /** A colour of the content: no more than .25 saturation, from sRGB. */
    private static float[] paleTint(float r, float g, float b) {
        float hi = Math.max(r, Math.max(g, b)), lo = Math.min(r, Math.min(g, b)), l = (hi + lo) / 2, room = 1 - Math.abs(2 * l - 1), s = room < 1e-4f ? 0 : (hi - lo) / room, k = s > .25f ? .25f / s : 1;
        return evenTint(light(l + (r - l) * k), light(l + (g - l) * k), light(l + (b - l) * k));
    }
    private static float light(float v) { return v <= .04045f ? v / 12.92f : (float) Math.pow((v + .055f) / 1.055f, 2.4); }

    private void sky(String name) {
        if (name.equals(skyShown)) return;
        skyShown = name;
        String n = name.substring(name.lastIndexOf('/') + 1).replaceAll("\\.\\w+$", "");
        new Thread(() -> {
            try {
                String p = SteamUi.has(act, "/bg/" + n + ".jpg") ? "/bg/" + n + ".jpg" : "/bg/" + n + ".png";
                Bitmap b;
                if (SteamUi.has(act, p)) b = android.graphics.BitmapFactory.decodeStream(SteamUi.open(act, p));
                else b = android.graphics.BitmapFactory.decodeFile(name);
                if (b == null) return;
                int[] px = new int[b.getWidth() * b.getHeight()];
                b.getPixels(px, 0, b.getWidth(), 0, 0, b.getWidth(), b.getHeight());
                MainActivity.nativeSetFrameSky(px, b.getWidth(), b.getHeight());
            } catch (Throwable e) { Log.w(TAG, "background " + name + " " + e); }
        }, "metulas-sky").start();
    }

    // ------------------------------------------------------------------ pictures the pages ask for

    /** A picture made by Metulas, or null when the address is one of Valve's files. */
    Object picture(String p, Uri u) {
        if (p.startsWith("/overlays/thumbnail")) return sh.stTabIcon(String.valueOf(u.getQueryParameter("key")));
        if (p.startsWith("/avatars/")) return sh.stAvatar(p);
        if (!p.startsWith("/assets/") && !p.startsWith("/customimages/")) return null;
        String rest = p.substring(p.indexOf('/', 1) + 1);
        int e = 0;
        while (e < rest.length() && Character.isDigit(rest.charAt(e))) e++;
        final String pkg = pkgOf.get(rest.substring(0, e));
        final Apps.App a = pkg == null ? null : sh.stApp(pkg);
        String kind = rest.substring(e);
        if (kind.contains("logo")) return null;
        if (a == null) return e == 0 ? null : files.picture(Integer.parseInt(rest.substring(0, e)), kind.contains("icon") ? 128 : kind.contains("hero") ? 960 : kind.contains("600x900") || kind.matches("/?p\\..*") ? 400 : 460, kind.contains("icon") ? 128 : kind.contains("hero") ? 310 : kind.contains("600x900") || kind.matches("/?p\\..*") ? 600 : 215);
        if (kind.contains("icon")) return icon(a);
        int k = kind.contains("hero") ? SteamArt.HERO : kind.contains("600x900") || kind.matches("/?p\\..*") ? SteamArt.CAPSULE : SteamArt.HEADER;
        Runnable again = () -> { artVer.merge(pkg, 1, Integer::sum); sh.post(this::soon); };
        SteamArt.init(act.getCacheDir());
        Bitmap b = sh.stCustomThumb(pkg);
        if (b == null && !a.system) b = SteamArt.get(a.label, k, again);
        if (b == null && !a.system && k != SteamArt.HERO) b = sh.apps.art(a, k == SteamArt.CAPSULE ? Apps.TALL : Apps.WIDE, again);
        return b != null ? b : drawn(a, k);
    }

    private Bitmap icon(Apps.App a) {
        Bitmap b = sh.stIcon(a);
        return b;
    }

    /** Apps without artwork: their own icon on a dark cover with their name. */
    private Bitmap drawn(Apps.App a, int kind) {
        int w = kind == SteamArt.CAPSULE ? 400 : kind == SteamArt.HERO ? 960 : 460, h = kind == SteamArt.CAPSULE ? 600 : kind == SteamArt.HERO ? 310 : 215;
        Bitmap o = Bitmap.createBitmap(w, h, Bitmap.Config.ARGB_8888);
        o.setHasAlpha(false);
        Canvas c = new Canvas(o);
        Paint p = new Paint(Paint.ANTI_ALIAS_FLAG | Paint.FILTER_BITMAP_FLAG);
        p.setShader(new LinearGradient(0, 0, 0, h, 0xFF32373F, 0xFF1A2027, Shader.TileMode.CLAMP));
        c.drawRect(0, 0, w, h, p);
        p.setShader(null);
        Bitmap bl = a.blur;
        if (bl != null && !bl.isRecycled()) {
            p.setAlpha(kind == SteamArt.HERO ? 120 : 80);
            float s = Math.max(w / (float) bl.getWidth(), h / (float) bl.getHeight());
            c.drawBitmap(bl, null, new RectF((w - bl.getWidth() * s) / 2, (h - bl.getHeight() * s) / 2, (w + bl.getWidth() * s) / 2, (h + bl.getHeight() * s) / 2), p);
            p.setAlpha(255);
            p.setShader(new LinearGradient(0, h * .35f, 0, h, 0x00000000, 0xB0000000, Shader.TileMode.CLAMP));
            c.drawRect(0, 0, w, h, p);
            p.setShader(null);
        }
        Bitmap ic = sh.stIcon(a);
        float sz = kind == SteamArt.HERO ? h * .5f : Math.min(w * .5f, h * .46f), cy = kind == SteamArt.HERO ? h * .5f : h * .42f;
        if (ic != null) c.drawBitmap(ic, null, new RectF(w / 2f - sz / 2, cy - sz / 2, w / 2f + sz / 2, cy + sz / 2), p);
        if (kind != SteamArt.HERO && a.label != null) {
            p.setColor(0xFFDCDEDF);
            p.setTypeface(Typeface.DEFAULT_BOLD);
            p.setTextAlign(Paint.Align.CENTER);
            float ts = kind == SteamArt.CAPSULE ? 34 : 24;
            p.setTextSize(ts);
            float tw = p.measureText(a.label);
            if (tw > w - 30) p.setTextSize(Math.max(15, ts * (w - 30) / tw));
            c.drawText(a.label, w / 2f, h - h * .09f, p);
        }
        return o;
    }
}
