package com.stormwiwormpi.metulas;

import android.app.Activity;
import android.content.pm.PackageInfo;
import android.content.pm.PackageInstaller;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.Rect;
import android.graphics.RectF;
import android.media.MediaMetadataRetriever;
import android.media.MediaScannerConnection;
import android.media.ThumbnailUtils;
import android.os.Environment;
import android.os.SystemClock;
import android.util.Log;
import android.util.Size;
import android.webkit.WebResourceResponse;

import org.json.JSONArray;
import org.json.JSONException;
import org.json.JSONObject;

import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.util.ArrayList;
import java.util.Collections;
import java.util.HashMap;
import java.util.HashSet;
import java.util.List;
import java.util.Map;
import java.util.Set;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;
import java.util.regex.Matcher;
import java.util.regex.Pattern;

/** The headset's pictures, videos and downloads for Valve's Media and Downloads pages. */
final class SteamFiles {
    private static final String TAG = "SteamFiles";
    /** Captures are called package-date-time by the Quest and by Metulas. */
    private static final Pattern NAME = Pattern.compile("^((?:[A-Za-z][\\w]*\\.)+[\\w]+)-(\\d{8})-(\\d{6}).*");

    private static final class Shot { int h, w, t; File f; String pkg; boolean video; long at, size, dur; }

    private final Activity act;
    private final Shell sh;
    private final SteamLink link;
    private final ExecutorService pool = Executors.newFixedThreadPool(2);
    void release() { Shell.quit(pool); }
    private final HashMap<String, long[]> meta = new HashMap<>();              // file, time and size -> width, height, length
    private volatile List<Shot> shots = Collections.emptyList();
    private volatile boolean scanning, dirty = true;
    private volatile String seen = "";
    private long nextScan, nextSessions;
    private final HashMap<Integer, PackageInstaller.SessionInfo> sessions = new HashMap<>();
    private final HashMap<Integer, Bitmap> art = new HashMap<>();
    private final Set<Integer> launch = new HashSet<>();                        // to be started as soon as they are installed

    SteamFiles(Activity act, Shell sh, SteamLink link) {
        this.act = act; this.sh = sh; this.link = link;
        Downloads.listen(link::soon);
    }

    static boolean allowed() {
        try { return Environment.isExternalStorageManager(); } catch (Throwable e) { return false; }
    }

    // ------------------------------------------------------------------ pictures and videos

    void scanNow() { nextScan = 0; }

    /** Shell thread, several times a second. */
    void tick() {
        long now = SystemClock.uptimeMillis();
        if (now >= nextScan && !scanning) {
            nextScan = now + 2500;
            scanning = true;
            pool.execute(() -> { try { scan(); } catch (Throwable e) { Log.w(TAG, "scan", e); } finally { scanning = false; } });
        }
    }

    private void scan() {
        ArrayList<File> all = new ArrayList<>();
        StringBuilder s = new StringBuilder();
        for (File dir : Media.folders()) {
            File[] fs = dir.listFiles();
            if (fs == null) continue;
            for (File f : fs) {
                String n = f.getName().toLowerCase(java.util.Locale.ROOT);
                if (!n.endsWith(".jpg") && !n.endsWith(".jpeg") && !n.endsWith(".png") && !n.endsWith(".mp4") || n.startsWith(".") || f.length() == 0) continue;
                all.add(f);
                s.append(f.getName()).append(f.lastModified()).append(f.length());
            }
        }
        if (s.toString().equals(seen)) return;
        ArrayList<Shot> out = new ArrayList<>();
        HashSet<Integer> used = new HashSet<>();
        boolean again = false;
        for (File f : all) {
            Shot o = new Shot();
            o.f = f; o.at = f.lastModified(); o.size = f.length();
            o.video = f.getName().toLowerCase(java.util.Locale.ROOT).endsWith(".mp4");
            Matcher m = NAME.matcher(f.getName());
            o.pkg = m.matches() ? m.group(1) : "";
            String k = f.getPath() + o.at + "/" + o.size;
            long[] v = meta.get(k);
            if (v == null) {
                v = o.video ? video(f) : picture(f);
                if (v[0] > 0) meta.put(k, v);
            }
            if (v[0] <= 0) { again |= System.currentTimeMillis() - o.at < 60_000; continue; }       // still being written
            o.w = (int) v[0]; o.t = (int) v[1]; o.dur = v[2];
            o.h = (f.getName().hashCode() & 0x3FFFFFFF) | 1;
            while (!used.add(o.h)) o.h += 2;
            out.add(o);
        }
        Collections.sort(out, (a, b) -> Long.compare(b.at, a.at));
        shots = out;
        dirty = true;
        if (!again) seen = s.toString();
        link.soon();
    }

    private static long[] picture(File f) {
        BitmapFactory.Options o = new BitmapFactory.Options();
        o.inJustDecodeBounds = true;
        BitmapFactory.decodeFile(f.getPath(), o);
        return new long[]{o.outWidth, o.outHeight, 0};
    }

    private static long[] video(File f) {
        MediaMetadataRetriever r = new MediaMetadataRetriever();
        try {
            r.setDataSource(f.getPath());
            long w = num(r, MediaMetadataRetriever.METADATA_KEY_VIDEO_WIDTH), h = num(r, MediaMetadataRetriever.METADATA_KEY_VIDEO_HEIGHT);
            boolean turned = num(r, MediaMetadataRetriever.METADATA_KEY_VIDEO_ROTATION) % 180 != 0;
            return new long[]{turned ? h : w, turned ? w : h, num(r, MediaMetadataRetriever.METADATA_KEY_DURATION)};
        } catch (Throwable e) { return new long[]{0, 0, 0}; }
        finally { try { r.release(); } catch (Throwable ignored) { } }
    }

    private static long num(MediaMetadataRetriever r, int k) {
        try { return Long.parseLong(r.extractMetadata(k)); } catch (Throwable e) { return 0; }
    }

    private String media = "{}";
    private boolean could;
    private int had;

    /** What the Media page shows, as JSON. Shell thread. */
    String media() throws JSONException {
        boolean can = allowed();
        int n = sh.apps.apps.size();
        if (dirty || can != could || n != had) {
            dirty = false;
            had = n;
            could = can;
            JSONArray l = new JSONArray();
            HashMap<String, Apps.App> known = new HashMap<>();
            for (Apps.App a : sh.apps.apps) if (a.pkg != null) known.put(a.pkg, a);
            for (Shot o : shots) {
                Apps.App a = known.get(o.pkg);
                l.put(new JSONObject().put("h", o.h).put("g", SteamLink.idOf(o.pkg.isEmpty() ? "metulas.media" : o.pkg)).put("n", a != null ? a.label : name(o.pkg)).put("a", a != null)
                        .put("v", o.video).put("w", o.w).put("t", o.t).put("d", o.at / 1000).put("s", o.size).put("l", o.dur).put("p", o.f.getPath()));
            }
            media = new JSONObject().put("ok", can).put("list", l).toString();
        }
        return media;
    }

    private String name(String pkg) {
        if (pkg.equals(act.getPackageName())) return "Metulas";
        if (pkg.isEmpty()) return "Other";
        if (pkg.startsWith("com.oculus.vrshell") || pkg.startsWith("com.oculus.shell") || pkg.startsWith("com.oculus.systemux")) return "Quest Home";
        try { return String.valueOf(act.getPackageManager().getApplicationLabel(act.getPackageManager().getApplicationInfo(pkg, 0))); } catch (Throwable e) { return pkg.substring(pkg.lastIndexOf('.') + 1); }
    }

    private Shot shot(int h) { for (Shot o : shots) if (o.h == h) return o; return null; }

    /** /__media/p/number.jpg a picture, /t/ the first picture of a video, /v/number.mp4 the video itself. */
    WebResourceResponse serve(String p, Map<String, String> ask, Map<String, String> head) throws IOException {
        String[] s = p.split("/");
        if (s.length < 4) return null;
        String n = s[3];
        int dot = n.indexOf('.');
        Shot o = shot(Integer.parseInt(dot < 0 ? n : n.substring(0, dot)));
        if (o == null || !o.f.exists()) return null;
        HashMap<String, String> h = new HashMap<>(head);
        if ("t".equals(s[2])) {
            File t = new File(act.getCacheDir(), "mt_" + o.h + "_" + o.at + ".jpg");
            if (!t.exists()) {
                Bitmap b = ThumbnailUtils.createVideoThumbnail(o.f, new Size(854, 480), null);
                try (FileOutputStream w = new FileOutputStream(t)) { b.compress(Bitmap.CompressFormat.JPEG, 88, w); }
            }
            return new WebResourceResponse("image/jpeg", null, 200, "OK", h, new FileInputStream(t));
        }
        if ("p".equals(s[2])) return new WebResourceResponse(o.f.getName().toLowerCase(java.util.Locale.ROOT).endsWith(".png") ? "image/png" : "image/jpeg", null, 200, "OK", h, new FileInputStream(o.f));
        // a video: the WebView itself moves to the place that was asked for, but wants to be told that this is only a part
        String r = null;
        for (Map.Entry<String, String> e : ask.entrySet()) if ("range".equalsIgnoreCase(e.getKey())) r = e.getValue();
        h.put("Accept-Ranges", "bytes");
        Matcher m = r == null ? null : Pattern.compile("bytes=(\\d+)-(\\d*)").matcher(r);
        InputStream in = new FileInputStream(o.f);
        if (m == null || !m.find()) return new WebResourceResponse("video/mp4", null, 200, "OK", h, in);
        long from = Long.parseLong(m.group(1)), to = m.group(2).isEmpty() ? o.size - 1 : Math.min(o.size - 1, Long.parseLong(m.group(2)));
        h.put("Content-Range", "bytes " + from + "-" + to + "/" + o.size);
        return new WebResourceResponse("video/mp4", null, 206, "Partial Content", h, in);
    }

    private boolean delete(int h) {
        Shot o = shot(h);
        if (o == null) return true;
        boolean ok = o.f.delete();
        if (ok) {
            MediaScannerConnection.scanFile(act, new String[]{o.f.getPath()}, null, null);
            ArrayList<Shot> l = new ArrayList<>(shots);
            l.remove(o);
            shots = l;
            dirty = true;
            sh.post(() -> { sh.stMediaChanged(); link.soon(); });
        }
        return ok;
    }

    private long installedAt(String pkg) {
        if (pkg == null || pkg.isEmpty()) return 0;
        try { return act.getPackageManager().getPackageInfo(pkg, 0).lastUpdateTime; } catch (Throwable e) { return 0; }
    }

    // ------------------------------------------------------------------ downloads

    private String hidden() { return sh.prefs.getString("st_dl_hidden", ""); }

    /** Everything on its way, and what arrived lately. Shell thread. */
    JSONObject downloads() throws JSONException {
        boolean moving = Downloads.sample();
        long now = System.currentTimeMillis();
        HashMap<String, Apps.App> known = new HashMap<>();
        for (Apps.App a : sh.apps.apps) if (a.pkg != null && !a.uninstalled) known.put(a.pkg, a);
        if (SystemClock.uptimeMillis() >= nextSessions) { nextSessions = SystemClock.uptimeMillis() + 900; sessions(); }

        JSONArray l = new JSONArray();
        HashSet<Integer> used = new HashSet<>();
        Downloads.Job first = Downloads.first();
        for (Downloads.Job j : Downloads.jobs) {
            Apps.App a = j.pkg == null ? null : known.get(j.pkg);
            boolean apk = j.key.startsWith("store.") || j.key.startsWith("update");
            if (j.done && apk && (a != null && a.installTime >= j.doneAt - 3000 || installedAt(j.pkg) >= j.doneAt - 3000)) {          // installed: from now on it is an app like the others
                if (launch.remove(j.id)) sh.stLaunch(j.pkg);
                Downloads.jobs.remove(j);
                continue;
            }
            PackageInstaller.SessionInfo in = j.done && j.pkg != null ? sessions.remove(SteamLink.idOf(j.pkg)) : null;
            if (in == null && j.done && apk) in = sessions.remove(-1);
            String st = j.error != null ? "error" : j.done ? apk ? in != null ? "install" : "ready" : "done" : j.paused ? "pause" : j == first || !Downloads.oneByOne ? "load" : "wait";
            used.add(j.id);
            l.put(new JSONObject().put("id", j.id).put("name", j.name).put("st", st).put("got", j.got).put("total", Math.max(j.total, 0)).put("rate", j.rate).put("peak", j.peak)
                    .put("start", j.startedAt / 1000).put("done", j.doneAt / 1000).put("had", a != null).put("file", !apk).put("err", j.error).put("pct", in != null ? Math.round(in.getProgress() * 100) : j.percent())
                    .put("art", j.art != null ? 2 : 1).put("go", launch.contains(j.id)));
        }
        // what other programs on the headset install, the Meta Store among them: Android tells how far they are, nothing more
        for (Map.Entry<Integer, PackageInstaller.SessionInfo> e : sessions.entrySet()) {
            PackageInstaller.SessionInfo in = e.getValue();
            if (e.getKey() < 0 || in.getAppPackageName() == null || !used.add(e.getKey())) continue;
            Apps.App a = known.get(in.getAppPackageName());
            long size = Math.max(in.getSize(), 0);
            CharSequence n = in.getAppLabel();
            l.put(new JSONObject().put("id", e.getKey()).put("name", a != null ? a.label : n != null ? n.toString() : name(in.getAppPackageName())).put("st", "install").put("got", (long) (size * in.getProgress())).put("total", size)
                    .put("rate", 0).put("peak", 0).put("start", now / 1000).put("done", 0).put("had", a != null).put("file", false).put("pct", Math.round(in.getProgress() * 100)).put("art", 1).put("other", true));
        }
        ArrayList<Apps.App> late = new ArrayList<>(known.values());
        Collections.sort(late, (a, b) -> Long.compare(b.installTime, a.installTime));
        String hide = hidden();
        int n = 0;
        for (Apps.App a : late) {
            int id = SteamLink.idOf(a.pkg);
            if (n >= 10 || now - a.installTime > 60L * 86400_000L) break;
            if (a.system || a.pkg.startsWith("metulas.") || a.pkg.equals(act.getPackageName()) || used.contains(id) || hide.contains(id + "@" + a.installTime / 1000 + ";")) continue;
            n++;
            l.put(new JSONObject().put("id", id).put("name", a.label).put("st", "done").put("got", a.sizeBytes).put("total", a.sizeBytes).put("rate", 0).put("peak", 0)
                    .put("start", 0).put("done", a.installTime / 1000).put("had", true).put("app", true).put("pct", 100));
        }
        JSONArray h = new JSONArray();
        long from = now / 1000 - 125;
        for (Downloads.Sample s : Downloads.history()) if (s.at >= from) h.put(new JSONArray().put(s.id).put(s.at).put(s.rate));
        return new JSONObject().put("stopped", Downloads.stopped).put("items", l).put("hist", moving || l.length() > 0 ? h : new JSONArray());
    }

    boolean busy() { return Downloads.first() != null || !sessions.isEmpty(); }

    private void sessions() {
        sessions.clear();
        try {
            for (PackageInstaller.SessionInfo s : act.getPackageManager().getPackageInstaller().getAllSessions()) {
                if (!s.isActive() || s.isStaged()) continue;
                String p = s.getAppPackageName();
                int id = p == null ? act.getPackageName().equals(s.getInstallerPackageName()) ? -1 : -2 : SteamLink.idOf(p);
                sessions.put(id, s);
                if (id > 0 && s.getAppIcon() != null) art.put(id, s.getAppIcon());
            }
        } catch (Throwable e) { Log.w(TAG, "sessions " + e); }
    }

    /** The picture of something that is not installed yet, cut to the asked size. */
    Bitmap picture(int id, int w, int h) {
        Downloads.Job j = Downloads.find(id);
        Bitmap b = j != null ? j.art : art.get(id);
        if (j == null && b == null) return null;
        Bitmap o = Bitmap.createBitmap(w, h, Bitmap.Config.ARGB_8888);
        o.setHasAlpha(false);
        Canvas c = new Canvas(o);
        c.drawColor(0xFF23262E);
        Paint p = new Paint(Paint.ANTI_ALIAS_FLAG | Paint.FILTER_BITMAP_FLAG);
        if (b != null && !b.isRecycled()) {
            float s = Math.max(w / (float) b.getWidth(), h / (float) b.getHeight());
            c.drawBitmap(b, new Rect(0, 0, b.getWidth(), b.getHeight()), new RectF((w - b.getWidth() * s) / 2, (h - b.getHeight() * s) / 2, (w + b.getWidth() * s) / 2, (h + b.getHeight() * s) / 2), p);
        } else if (j != null) {
            String e = j.name == null || j.name.lastIndexOf('.') < 0 ? "FILE" : j.name.substring(j.name.lastIndexOf('.') + 1).toUpperCase(java.util.Locale.ROOT);
            p.setColor(0xFFB8BCBF); p.setTextAlign(Paint.Align.CENTER); p.setTextSize(Math.min(w / 4f, h / 3f));
            c.drawText(e.length() > 5 ? "FILE" : e, w / 2f, h / 2f + p.getTextSize() * .35f, p);
        }
        return o;
    }

    /** Opens what has been fetched: installs an app, shows a file. */
    boolean open(int id) {
        Downloads.Job j = Downloads.find(id);
        if (j == null) return false;
        if (j.done && j.file != null) sh.post(() -> { if (j.open != null) j.open.run(); else sh.stFile(j.file); });
        else sh.post(() -> Downloads.top(j));
        return true;
    }

    // ------------------------------------------------------------------ calls from the pages (any thread)

    static final Object NOT_MINE = new Object();

    Object call(String f, JSONArray a) throws JSONException {
        final int id = a.opt(0) instanceof Number || a.opt(0) instanceof String ? a.optInt(0) : 0;
        final Downloads.Job j = Downloads.find(id);
        switch (f) {
            case "dlTop": if (j != null && j.done) open(id); else if (j != null) Downloads.top(j); break;
            case "dlQueue": if (j != null) { j.paused = false; Downloads.move(j, 999); } break;
            case "dlPause": if (j != null) Downloads.pause(j, true); break;
            case "dlStop": Downloads.stopped = Boolean.TRUE.equals(a.opt(0)); Downloads.changed(); break;
            case "dlIndex": if (j != null) { j.paused = false; Downloads.move(j, a.optInt(1)); } break;
            case "dlRemove":
                if (j != null) Downloads.cancel(j);
                else for (Apps.App p : sh.apps.apps) if (p.pkg != null && SteamLink.idOf(p.pkg) == id) {
                    String s = hidden() + id + "@" + p.installTime / 1000 + ";";
                    sh.prefs.edit().putString("st_dl_hidden", s.length() > 4000 ? s.substring(s.length() - 4000) : s).apply();
                }
                break;
            case "dlLaunch": if (Boolean.TRUE.equals(a.opt(1))) launch.add(id); else launch.remove(id); break;
            case "mediaDel": {
                JSONArray bad = new JSONArray(), l = a.getJSONArray(0);
                for (int i = 0; i < l.length(); i++) if (!delete(l.optInt(i))) bad.put(l.optInt(i));
                return bad;
            }
            case "mediaShare": { final ArrayList<File> l = new ArrayList<>(); JSONArray p = a.getJSONArray(0); for (int i = 0; i < p.length(); i++) for (Shot o : shots) if (o.f.getPath().equals(p.optString(i))) l.add(o.f); sh.post(() -> sh.stShare(l)); break; }
            case "mediaFolder": { Shot o = shot(id); final File d = o != null ? o.f.getParentFile() : shots.isEmpty() ? Media.folders()[0] : shots.get(0).f.getParentFile(); sh.post(() -> sh.stFolder(d)); break; }
            case "mediaLook": scanNow(); break;
            default: return NOT_MINE;
        }
        link.soon();
        return null;
    }
}
