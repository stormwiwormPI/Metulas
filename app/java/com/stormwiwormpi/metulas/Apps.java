package com.stormwiwormpi.metulas;

import android.app.Activity;
import android.content.ComponentName;
import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;
import android.content.pm.ApplicationInfo;
import android.content.pm.PackageManager;
import android.content.pm.ResolveInfo;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.graphics.Canvas;
import android.graphics.drawable.Drawable;

import org.json.JSONArray;
import org.json.JSONObject;

import java.io.File;
import java.io.FileOutputStream;
import java.util.ArrayList;
import java.util.Collections;
import java.util.HashMap;
import java.util.HashSet;
import java.util.List;
import java.util.Locale;

/** The apps installed on the headset (plus previously uninstalled v41 greyed-out tiles): shown in the App Library. */
final class Apps {
    static final class App {
        String pkg, label, storeId;
        ComponentName component;
        boolean vr, unknownSource, system, uninstalled;
        long sizeBytes, installTime;
        Bitmap icon, blur, banner;      // icon, blurred copy, and official landscape banner
        int tint = 0xFF3B3B3B;          // darkened average icon colour
    }

    // Store artwork, one file per shape: wide cover, tall cover, square cover
    static final int WIDE = 0, TALL = 1, SQUARE = 2;
    private static final String[] ART_EXT = {".jpg", ".tall", ".square"};
    private static final int[] ART_MAX = {720, 520, 520};
    private final java.util.LinkedHashMap<String, Bitmap> artMem = new java.util.LinkedHashMap<String, Bitmap>(32, 0.75f, true) {
        @Override protected boolean removeEldestEntry(java.util.Map.Entry<String, Bitmap> e) { return size() > 48; }
    };
    private final HashSet<String> artBusy = new HashSet<>();
    private final java.util.concurrent.ExecutorService artPool = java.util.concurrent.Executors.newFixedThreadPool(4);
    private final java.util.concurrent.atomic.AtomicInteger artTries = new java.util.concurrent.atomic.AtomicInteger();
    private volatile boolean artRunning;

    private static final String VR_CATEGORY = "com.oculus.intent.category.VR";
    private static final String OPENXR_CATEGORY = "org.khronos.openxr.intent.category.IMMERSIVE_HMD";
    private static final String[] STORE_INSTALLERS = {"com.oculus.ocms", "com.oculus.store", "com.oculus.horizon",
            "com.android.vending", "com.meta.store", "com.oculus.updater", "com.stormwiwormpi.metulas"};
    private static final String PREF_KNOWN = "known_apps_v1";

    private final Activity activity;
    private final SharedPreferences prefs;
    private final Runnable onChanged;
    private final HashMap<String, Intent> lastLaunchIntents = new HashMap<>();
    private final java.util.concurrent.atomic.AtomicBoolean refreshRunning = new java.util.concurrent.atomic.AtomicBoolean(false);
    private volatile long lastRefreshAt = 0;
    volatile List<App> apps = Collections.emptyList();
    volatile boolean loading = true;

    Apps(Activity activity, Runnable onChanged) {
        this.activity = activity;
        this.prefs = activity.getSharedPreferences("v40shell", Context.MODE_PRIVATE);
        this.onChanged = onChanged;
    }

    void refresh() {
        if (!refreshRunning.compareAndSet(false, true)) return;
        loading = apps.isEmpty();
        new Thread(() -> {
            try { load(); }
            finally { lastRefreshAt = System.currentTimeMillis(); refreshRunning.set(false); }
        }, "v44-apps").start();
    }

    /** Refreshes installed apps only if never loaded or older than minAgeMs (prevents lag/OOM on rapid Meta/Resume toggles). */
    void refreshIfStale(long minAgeMs) {
        if (apps.isEmpty() || System.currentTimeMillis() - lastRefreshAt >= minAgeMs) refresh();
    }

    /** Save a Store banner directly for a package so freshly installed SideQuest apps immediately show their cover art. */
    void saveStoreBanner(String pkg, Bitmap banner) {
        if (pkg == null || pkg.isEmpty() || banner == null) return;
        try {
            File f = new File(bannerDir(), pkg + ".jpg");
            try (FileOutputStream fo = new FileOutputStream(f)) {
                banner.compress(Bitmap.CompressFormat.JPEG, 92, fo);
            }
            new File(bannerDir(), pkg + ".none").delete();
        } catch (Throwable ignored) { }
    }

    /** Remember an app as previously installed (e.g. right when installed from Store or before uninstall). */
    void rememberApp(String pkg, String label, boolean vr, boolean unknownSource, String storeId) {
        if (pkg == null || pkg.isEmpty()) return;
        try {
            JSONObject map = new JSONObject(prefs.getString(PREF_KNOWN, "{}"));
            JSONObject o = map.optJSONObject(pkg);
            if (o == null) o = new JSONObject();
            o.put("label", label != null && !label.isEmpty() ? label : o.optString("label", pkg));
            o.put("vr", vr);
            o.put("unk", unknownSource);
            if (storeId != null && !storeId.isEmpty()) o.put("sid", storeId);
            map.put(pkg, o);
            prefs.edit().putString(PREF_KNOWN, map.toString()).apply();
        } catch (Throwable ignored) { }
    }

    /** Permanently hides an uninstalled app from the Library. */
    void forgetUninstalled(String pkg) {
        if (pkg == null || pkg.isEmpty()) return;
        try {
            JSONObject map = new JSONObject(prefs.getString(PREF_KNOWN, "{}"));
            map.remove(pkg);
            prefs.edit().putString(PREF_KNOWN, map.toString()).apply();
        } catch (Throwable ignored) { }
        refresh();
    }

    private File bannerDir() {
        File d = new File(activity.getFilesDir(), "art_v4");
        if (!d.isDirectory() && d.mkdirs()) {
            // The old folder holds square app icons saved as covers. Keep only what still helps: the launcher icons of removed apps.
            File old = new File(activity.getFilesDir(), "banners_v2");
            File[] fs = old.listFiles();
            if (fs != null) for (File f : fs) {
                if (f.getName().endsWith(".ico.png")) f.renameTo(new File(d, f.getName()));
                else f.delete();
            }
            old.delete();
        }
        return d;
    }

    private void load() {
        PackageManager pm = activity.getPackageManager();
        HashMap<String, App> byPkg = new HashMap<>();
        HashSet<String> vr = new HashSet<>();
        try {
            for (ResolveInfo ri : pm.queryIntentActivities(new Intent(Intent.ACTION_MAIN).addCategory(VR_CATEGORY), 0)) {
                vr.add(ri.activityInfo.packageName);
                add(pm, byPkg, ri, true);
            }
            for (ResolveInfo ri : pm.queryIntentActivities(new Intent(Intent.ACTION_MAIN).addCategory(OPENXR_CATEGORY), 0)) {
                vr.add(ri.activityInfo.packageName);
                add(pm, byPkg, ri, true);
            }
            for (ResolveInfo ri : pm.queryIntentActivities(new Intent(Intent.ACTION_MAIN).addCategory(Intent.CATEGORY_INFO), 0)) {
                vr.add(ri.activityInfo.packageName);
                add(pm, byPkg, ri, true);
            }
            for (ResolveInfo ri : pm.queryIntentActivities(new Intent(Intent.ACTION_MAIN).addCategory(Intent.CATEGORY_LAUNCHER), 0))
                add(pm, byPkg, ri, vr.contains(ri.activityInfo.packageName));
        } catch (Exception ignored) {
        }

        // Ensure Metulas's built-in Quest system apps (Browser, Files, Camera, Explore, Store, People, Settings)
        // ALWAYS appear in App Library even on Android phones / tablets / non-Quest headsets!
        String[][] builtIns = {
                {"com.oculus.browser", "Browser"},
                {"com.oculus.files", "Files"},
                {"com.oculus.camera", "Camera"},
                {"com.oculus.explore", "Explore"},
                {"com.oculus.store", "Store"},
                {"com.oculus.socialplatform", "People"},
                {"com.oculus.settings", "Settings"}
        };
        for (String[] bi : builtIns) {
            boolean exists = byPkg.containsKey(bi[0]);
            if (!exists) {
                for (App ex : byPkg.values()) {
                    if (ex.system && ex.label != null && ex.label.equalsIgnoreCase(bi[1])) { exists = true; break; }
                }
            }
            if (!exists) {
                App sa = new App();
                sa.pkg = bi[0];
                sa.label = bi[1];
                sa.vr = true;
                sa.system = true;
                sa.unknownSource = false;
                byPkg.put(sa.pkg, sa);
            }
        }

        // Persist seen user apps & restore any previously installed apps that were deleted as v41 "Not Installed" tiles
        File bdir = bannerDir();
        try {
            JSONObject known = new JSONObject(prefs.getString(PREF_KNOWN, "{}"));
            boolean changed = false;
            for (App a : byPkg.values()) {
                if (a.system) continue;
                JSONObject o = known.optJSONObject(a.pkg);
                if (o == null) { o = new JSONObject(); changed = true; }
                if (!a.label.equals(o.optString("label"))) { o.put("label", a.label); changed = true; }
                // If installed from our Store, treat as official Store app (unknownSource = false)
                if (!a.unknownSource && o.optBoolean("unk", false)) { o.put("unk", false); changed = true; }
                else if (o.has("sid") && !o.optString("sid", "").isEmpty()) a.unknownSource = false;
                o.put("vr", a.vr);
                o.put("unk", a.unknownSource);
                if (a.storeId != null && !a.storeId.isEmpty()) o.put("sid", a.storeId);
                else a.storeId = o.optString("sid", "");
                known.put(a.pkg, o);
                // Save small icon copy once so uninstalled tiles still have artwork even without a banner
                File icoF = new File(bdir, a.pkg + ".ico.png");
                if (a.icon != null && !icoF.isFile()) {
                    try (FileOutputStream fo = new FileOutputStream(icoF)) {
                        a.icon.compress(Bitmap.CompressFormat.PNG, 90, fo);
                    } catch (Throwable ignored) { }
                }
            }
            if (changed) prefs.edit().putString(PREF_KNOWN, known.toString()).apply();

            java.util.Iterator<String> keys = known.keys();
            while (keys.hasNext()) {
                String pkg = keys.next();
                if (byPkg.containsKey(pkg) || pkg.equals(activity.getPackageName())) continue;
                if (isInstalled(pkg)) continue;
                JSONObject o = known.optJSONObject(pkg);
                if (o == null) continue;
                App ua = new App();
                ua.pkg = pkg;
                ua.label = o.optString("label", pkg);
                ua.vr = o.optBoolean("vr", true);
                ua.unknownSource = o.optBoolean("unk", false);
                ua.storeId = o.optString("sid", "");
                ua.uninstalled = true;
                File bf = new File(bdir, pkg + ".jpg");
                if (bf.isFile()) ua.banner = decodeArt(bf, WIDE);
                File icf = new File(bdir, pkg + ".ico.png");
                if (icf.isFile()) {
                    ua.icon = BitmapFactory.decodeFile(icf.getPath());
                    if (ua.icon != null) {
                        ua.tint = tileColor(ua.icon);
                        ua.blur = Bitmap.createScaledBitmap(Bitmap.createScaledBitmap(ua.icon, 6, 4, true), 48, 27, true);
                    }
                }
                byPkg.put(pkg, ua);
            }
        } catch (Throwable ignored) { }

        ArrayList<App> list = new ArrayList<>(byPkg.values());
        Collections.sort(list, (a, b) -> a.label.compareToIgnoreCase(b.label));
        apps = list;
        loading = false;
        onChanged.run();
        fetchMissingBanners(list);
    }

    /** A cover in the wanted shape, or null while it loads / when the store has none. */
    Bitmap art(App a, int shape, Runnable onReady) {
        if (a == null || a.pkg == null) return null;
        if (shape == WIDE && a.banner != null && !a.banner.isRecycled()) return a.banner;
        final String key = a.pkg + ART_EXT[shape];
        synchronized (artMem) {
            Bitmap b = artMem.get(key);
            if (b != null) return b;
            if (artMem.containsKey(key) || !artBusy.add(key)) return null;
        }
        artPool.execute(() -> {
            File f = new File(bannerDir(), key);
            Bitmap b = f.isFile() ? decodeArt(f, shape) : null;
            if (b == null && shape == TALL) {       // no tall cover in the store: set the wide one on a tall card, like Steam does
                File wf = new File(bannerDir(), a.pkg + ART_EXT[WIDE]);
                Bitmap w = wf.isFile() ? decodeArt(wf, WIDE) : null;
                if (w != null) try { b = tallAround(w); } catch (Throwable ignored) { }
            }
            if (shape == WIDE && b != null) a.banner = b;
            synchronized (artMem) { if (shape != WIDE || b == null) artMem.put(key, b); artBusy.remove(key); }
            if (b != null && onReady != null) onReady.run();
        });
        return null;
    }

    private static Bitmap decodeArt(File f, int shape) {
        try {
            BitmapFactory.Options o = new BitmapFactory.Options();
            o.inJustDecodeBounds = true;
            BitmapFactory.decodeFile(f.getPath(), o);
            if (o.outWidth <= 0) return null;
            int s = 1;
            while (o.outWidth / (s * 2) >= ART_MAX[shape]) s *= 2;
            o = new BitmapFactory.Options();
            o.inSampleSize = s;
            o.inPreferredConfig = Bitmap.Config.RGB_565;
            return BitmapFactory.decodeFile(f.getPath(), o);
        } catch (Throwable t) { return null; }
    }

    /** What a lookup ended with. Only a real "no such app" is remembered; a network problem is tried again soon. */
    private static final int FOUND = 0, NO_ART = 1, OFFLINE = 2;

    private void fetchMissingBanners(List<App> list) {
        if (artRunning) return;
        final ArrayList<App> todo = new ArrayList<>();
        File dir = bannerDir();
        for (App a : list) {
            if (a.system) continue;
            if (new File(dir, a.pkg + ".jpg").isFile()) continue;
            File none = new File(dir, a.pkg + ".none");
            if (none.isFile() && System.currentTimeMillis() - none.lastModified() < 2L * 86_400_000L) continue;
            todo.add(a);
        }
        if (todo.isEmpty()) return;
        artRunning = true;
        final java.util.concurrent.atomic.AtomicInteger left = new java.util.concurrent.atomic.AtomicInteger(todo.size()), off = new java.util.concurrent.atomic.AtomicInteger();
        for (App a : todo) artPool.execute(() -> {
            try {
                int r = fetchArt(a, dir);
                if (r == FOUND) {
                    synchronized (artMem) { for (String x : ART_EXT) artMem.remove(a.pkg + x); }
                    onChanged.run();
                } else if (r == NO_ART) {
                    try { new FileOutputStream(new File(dir, a.pkg + ".none")).close(); } catch (Exception ignored) { }
                } else off.incrementAndGet();
            } catch (Throwable t) { off.incrementAndGet(); }
            if (left.decrementAndGet() == 0) {
                artRunning = false;
                if (off.get() > 0 && artTries.incrementAndGet() <= 8) {      // offline or a server hiccup: try again, a little later each time
                    new android.os.Handler(android.os.Looper.getMainLooper()).postDelayed(() -> fetchMissingBanners(apps), 15_000L * artTries.get());
                }
            }
        });
    }

    private static final ThreadLocal<int[]> httpCode = ThreadLocal.withInitial(() -> new int[1]);
    /** True when the last request got an answer from the server, even "not found". */
    private static boolean answered() { int c = httpCode.get()[0]; return c == 200 || (c >= 400 && c < 500 && c != 408 && c != 429); }

    /** Looks an app up by its exact package name first, so it never gets another app's cover. */
    private int fetchArt(App a, File dir) throws Exception {
        boolean sure = true;
        String id = a.storeId != null && a.storeId.matches("\\d{6,}") ? a.storeId : "";
        JSONObject meta = null;
        if (id.isEmpty()) {
            String s = httpGetString("https://oculusdb.rui2015.me/api/v1/packagename/" + a.pkg);
            sure = answered();
            if (s != null && s.startsWith("{")) id = new JSONObject(s).optString("id", "");
        }
        // 1. Meta's own store page: always has fresh links, in every shape
        if (!id.isEmpty()) {
            int got = saveFromStorePage(id, a, dir);
            if (got == FOUND) return FOUND;
            if (got == OFFLINE) sure = false;
        }
        // 2. Public list of store artwork by package name (also knows apps Meta has delisted)
        String s = httpGetString("https://raw.githubusercontent.com/threethan/MetaMetadata/main/data/common/" + a.pkg + ".json");
        if (!answered()) sure = false;
        if (s != null && s.startsWith("{")) {
            meta = new JSONObject(s);
            boolean wide = save(meta.optString("landscape"), a, dir, WIDE) || save(meta.optString("hero"), a, dir, WIDE);
            save(meta.optString("portrait"), a, dir, TALL);
            save(meta.optString("square"), a, dir, SQUARE);
            if (wide) return FOUND;
        }
        // 3. SideQuest, for apps that were never in Meta's store
        String sq = findSideQuestBannerStrict(a);
        if (!answered()) sure = false;
        if (sq != null && save(sq, a, dir, WIDE)) return FOUND;
        // 4. No cover anywhere, but the store has a big square picture: build a wide cover around it
        if (!id.isEmpty()) {
            byte[] b = httpGetBytes("https://oculusdb.rui2015.me/cdn/images/" + id);
            Bitmap src = b == null || b.length < 1024 ? null : BitmapFactory.decodeByteArray(b, 0, b.length);
            if (src != null) {
                Bitmap w = src.getWidth() >= src.getHeight() * 1.5f && src.getWidth() <= src.getHeight() * 2.2f ? src : coverAround(src);
                try (FileOutputStream o = new FileOutputStream(new File(dir, a.pkg + ".jpg"))) { w.compress(Bitmap.CompressFormat.JPEG, 90, o); }
                a.banner = w;
                return FOUND;
            }
        }
        return sure ? NO_ART : OFFLINE;
    }

    private int saveFromStorePage(String id, App a, File dir) {
        String html = httpGetString("https://www.meta.com/experiences/" + id + "/");
        if (html == null) return answered() ? NO_ART : OFFLINE;
        java.util.regex.Matcher m = java.util.regex.Pattern.compile("(?:name|property)=[\"']og:image[\"'][^>]*content=[\"'](https://[^\"']+)[\"']").matcher(html);
        String og = m.find() ? m.group(1).replace("&amp;", "&") : "";
        boolean wide = save(og, a, dir, WIDE);
        // The page's own picture list holds the square and tall covers right after the wide one, before the screenshots
        String t = html.replace("\\/", "/").replace("\\u0026", "&").replace("&amp;", "&");
        HashSet<String> seen = new HashSet<>();
        seen.add(og.split("\\?")[0]);
        m = java.util.regex.Pattern.compile("\"@id\":\"(https://scontent[^\"\\s\\\\<>)]+)").matcher(t);
        boolean tall = false, square = false;
        for (int n = 0; m.find() && n < 4 && !(tall && square); ) {
            String u = m.group(1);
            if (u.contains(".mp4") || !seen.add(u.split("\\?")[0])) continue;
            n++;
            byte[] b = httpGetBytes(u);
            int[] d = b == null ? null : imageSize(b);
            if (d == null) continue;
            float k = d[0] / (float) d[1];
            if (!square && k > 0.95f && k < 1.05f) square = write(b, a, dir, SQUARE);
            else if (!tall && k < 0.85f) tall = write(b, a, dir, TALL);
            else if (!wide && k > 1.5f) wide = write(b, a, dir, WIDE);
        }
        return wide ? FOUND : NO_ART;
    }

    private boolean save(String url, App a, File dir, int shape) {
        if (url == null || !url.startsWith("http")) return false;
        byte[] b = httpGetBytes(url);
        return b != null && b.length > 1024 && imageSize(b) != null && write(b, a, dir, shape);
    }

    private boolean write(byte[] b, App a, File dir, int shape) {
        File f = new File(dir, a.pkg + ART_EXT[shape]), t = new File(f.getPath() + ".tmp");
        try (FileOutputStream o = new FileOutputStream(t)) { o.write(b); } catch (Exception e) { t.delete(); return false; }
        if (!t.renameTo(f)) return false;
        if (shape == WIDE) { Bitmap w = decodeArt(f, WIDE); if (w == null) { f.delete(); return false; } a.banner = w; }
        return true;
    }

    private static int[] imageSize(byte[] b) {
        BitmapFactory.Options o = new BitmapFactory.Options();
        o.inJustDecodeBounds = true;
        BitmapFactory.decodeByteArray(b, 0, b.length, o);
        return o.outWidth >= 120 && o.outHeight >= 80 ? new int[]{o.outWidth, o.outHeight} : null;
    }

    /** A 16:9 cover for a square picture: the picture itself in the middle, a soft blown-up copy of it around. */
    static Bitmap coverAround(Bitmap src) {
        Bitmap out = Bitmap.createBitmap(640, 360, Bitmap.Config.ARGB_8888);
        Canvas c = new Canvas(out);
        android.graphics.Paint p = new android.graphics.Paint(android.graphics.Paint.ANTI_ALIAS_FLAG | android.graphics.Paint.FILTER_BITMAP_FLAG);
        c.drawColor(tileColor(src));
        Bitmap soft = Bitmap.createScaledBitmap(Bitmap.createScaledBitmap(src, 9, 9, true), 80, 80, true);
        p.setAlpha(190);
        c.drawBitmap(soft, new android.graphics.Rect(0, 17, 80, 62), new android.graphics.RectF(0, 0, 640, 360), p);
        p.setAlpha(255);
        c.drawColor(0x30000000);
        float s = 264f, x = 320f - s / 2, y = 180f - s / 2;
        android.graphics.BitmapShader sh = new android.graphics.BitmapShader(src, android.graphics.Shader.TileMode.CLAMP, android.graphics.Shader.TileMode.CLAMP);
        android.graphics.Matrix m = new android.graphics.Matrix();
        float k = s / Math.min(src.getWidth(), src.getHeight());
        m.setScale(k, k);
        m.postTranslate(320f - src.getWidth() * k / 2, 180f - src.getHeight() * k / 2);
        sh.setLocalMatrix(m);
        p.setShader(sh);
        c.drawRoundRect(new android.graphics.RectF(x, y, x + s, y + s), 30f, 30f, p);
        return out;
    }

    /** A wide cover on a tall card: the picture across the middle, its own colours softly filling the rest. */
    static Bitmap tallAround(Bitmap src) {
        Bitmap out = Bitmap.createBitmap(400, 600, Bitmap.Config.RGB_565);
        Canvas c = new Canvas(out);
        android.graphics.Paint p = new android.graphics.Paint(android.graphics.Paint.ANTI_ALIAS_FLAG | android.graphics.Paint.FILTER_BITMAP_FLAG);
        int w = src.getWidth(), h = src.getHeight();
        Bitmap soft = Bitmap.createScaledBitmap(Bitmap.createScaledBitmap(src, 12, 7, true), 96, 56, true);
        float dh = 400f * h / w, y = 300f - dh / 2;
        c.drawBitmap(soft, new android.graphics.Rect(29, 0, 67, 56), new android.graphics.RectF(0, 0, 400, 600), p);
        c.drawColor(0x46000000);
        c.drawBitmap(src, null, new android.graphics.RectF(0, y, 400, y + dh), p);
        p.setShader(new android.graphics.LinearGradient(0, y - 46f, 0, y, 0x00000000, 0x59000000, android.graphics.Shader.TileMode.CLAMP));
        c.drawRect(0, y - 46f, 400, y, p);
        p.setShader(new android.graphics.LinearGradient(0, y + dh, 0, y + dh + 46f, 0x59000000, 0x00000000, android.graphics.Shader.TileMode.CLAMP));
        c.drawRect(0, y + dh, 400, y + dh + 46f, p);
        return out;
    }

    /** "Skibidi Taggers", "SkibidiTaggers" and "Skibidi-Taggers VR" are the same title. */
    private static String squash(String s) {
        String t = s == null ? "" : s.toLowerCase(Locale.ROOT).replaceAll("[^\\p{L}\\p{N}]+", "");
        String u = t.replaceAll("(vr|quest|edition|demo|beta)$", "");
        return u.length() >= 4 ? u : t;
    }

    private static String findSideQuestBannerStrict(App a) {
        String want = squash(a.label);
        if (want.length() < 3) return null;
        String spaced = a.label.replaceAll("(?<=[a-z])(?=[A-Z])", " ");
        try {
            for (String q : spaced.equals(a.label) ? new String[]{a.label} : new String[]{a.label, spaced}) {
                String json = httpGetString("https://api.sidequestvr.com/v2/apps?limit=8&sortOn=downloads&descending=true&search="
                        + java.net.URLEncoder.encode(q, "UTF-8").replace("+", "%20"));
                if (json == null || !json.startsWith("[")) continue;
                JSONArray arr = new JSONArray(json);
                for (int i = 0; i < arr.length(); i++) {
                    JSONObject o = arr.optJSONObject(i);
                    if (o == null || !squash(o.optString("name", "")).equals(want)) continue;
                    String img = o.optString("image_url", "");
                    if (img.startsWith("http")) return img;
                }
                for (int i = 0; i < Math.min(4, arr.length()); i++) {   // renamed apps: compare the package name instead
                    JSONObject o = arr.optJSONObject(i);
                    String aid = o == null ? "" : o.optString("apps_id", "");
                    String det = aid.isEmpty() ? null : httpGetString("https://api.sidequestvr.com/v2/apps/" + aid);
                    if (det == null || !det.startsWith("{")) continue;
                    JSONObject d = new JSONObject(det);
                    String img = d.optString("image_url", o.optString("image_url", ""));
                    if (a.pkg.equalsIgnoreCase(d.optString("packagename")) && img.startsWith("http")) return img;
                }
            }
        } catch (Throwable ignored) { }
        return null;
    }

    private static byte[] httpGetBytes(String u) {
        int[] code = httpCode.get();
        code[0] = 0;
        java.net.HttpURLConnection c = null;
        try {
            c = (java.net.HttpURLConnection) new java.net.URL(u).openConnection();
            c.setConnectTimeout(6000);
            c.setReadTimeout(9000);
            c.setRequestProperty("User-Agent", "Mozilla/5.0 (Linux; Android 12; Quest 2) AppleWebKit/537.36");
            code[0] = c.getResponseCode();
            if (code[0] != 200) return null;
            java.io.ByteArrayOutputStream baos = new java.io.ByteArrayOutputStream();
            try (java.io.InputStream in = c.getInputStream()) {
                byte[] buf = new byte[16384];
                int r;
                while ((r = in.read(buf)) != -1) { baos.write(buf, 0, r); if (baos.size() > 12_000_000) return null; }
            }
            return baos.toByteArray();
        } catch (Throwable t) { code[0] = 0; return null; }
        finally { if (c != null) c.disconnect(); }
    }

    private static String httpGetString(String u) {
        byte[] b = httpGetBytes(u);
        return b == null ? null : new String(b, java.nio.charset.StandardCharsets.UTF_8);
    }

    private void add(PackageManager pm, HashMap<String, App> byPkg, ResolveInfo ri, boolean vr) {
        String pkg = ri.activityInfo.packageName;
        if (byPkg.containsKey(pkg) || pkg.equals(activity.getPackageName())) return;
        if (pkg.startsWith("com.android.") && !pkg.equals("com.android.settings")) return;
        if (pkg.equals("com.oculus.chats") || pkg.equals("com.oculus.messenger") || pkg.equals("com.facebook.orca")) return;
        CharSequence rawLbl = ri.loadLabel(pm);
        String lblStr = rawLbl == null ? pkg : rawLbl.toString();
        if (lblStr.equalsIgnoreCase("Chats") && pkg.startsWith("com.oculus.")) return;
        App a = new App();
        a.pkg = pkg;
        a.component = new ComponentName(pkg, ri.activityInfo.name);
        a.vr = vr;
        a.label = lblStr;
        try {
            ApplicationInfo ai = pm.getApplicationInfo(pkg, 0);
            boolean system = (ai.flags & ApplicationInfo.FLAG_SYSTEM) != 0;
            String installer = null;
            try { installer = pm.getInstallSourceInfo(pkg).getInstallingPackageName(); } catch (Exception ignored) { }
            boolean fromStore = false;
            if (installer != null) for (String s : STORE_INSTALLERS) if (s.equals(installer)) fromStore = true;
            a.unknownSource = !system && !fromStore;
            a.system = system;
            // Real on-disk storage footprint (base APK + splits + OBB + external data) & install date
            long sz = 0L;
            if (ai.publicSourceDir != null) {
                File f = new File(ai.publicSourceDir);
                if (f.isFile()) sz += f.length();
            } else if (ai.sourceDir != null) {
                File f = new File(ai.sourceDir);
                if (f.isFile()) sz += f.length();
            }
            if (ai.splitPublicSourceDirs != null) {
                for (String sp : ai.splitPublicSourceDirs) {
                    if (sp != null) { File f = new File(sp); if (f.isFile()) sz += f.length(); }
                }
            }
            File obbDir = new File(android.os.Environment.getExternalStorageDirectory(), "Android/obb/" + pkg);
            if (obbDir.isDirectory()) sz += dirSize(obbDir, 0);
            File extData = new File(android.os.Environment.getExternalStorageDirectory(), "Android/data/" + pkg);
            if (extData.isDirectory()) sz += dirSize(extData, 0);
            a.sizeBytes = sz;
            try {
                android.content.pm.PackageInfo pi = pm.getPackageInfo(pkg, 0);
                a.installTime = pi.lastUpdateTime > 0 ? pi.lastUpdateTime : pi.firstInstallTime;
            } catch (Throwable ignored) { }
        } catch (Exception ignored) {
        }
        try {
            a.icon = toBitmap(ri.loadIcon(pm), 192);
            a.tint = tileColor(a.icon);
            a.blur = Bitmap.createScaledBitmap(Bitmap.createScaledBitmap(a.icon, 6, 4, true), 48, 27, true);
        } catch (Exception ignored) {
        }
        try {   // 1. store cover on disk, 2. the app's own banner
            File cached = new File(bannerDir(), pkg + ".jpg");
            if (cached.isFile()) a.banner = decodeArt(cached, WIDE);
            Drawable bd = a.banner == null ? ri.activityInfo.loadBanner(pm) : null;
            if (bd == null && a.banner == null) bd = ri.activityInfo.applicationInfo.loadBanner(pm);
            if (bd != null) {
                Bitmap bb = Bitmap.createBitmap(512, 288, Bitmap.Config.ARGB_8888);
                bd.setBounds(0, 0, 512, 288);
                bd.draw(new Canvas(bb));
                a.banner = bb;
            }
        } catch (Throwable ignored) { }
        byPkg.put(pkg, a);
    }

    private static long dirSize(File d, int depth) {
        if (d == null || depth > 4) return 0L;
        if (d.isFile()) return d.length();
        File[] ch = d.listFiles();
        if (ch == null) return 0L;
        long sum = 0L;
        for (File c : ch) sum += dirSize(c, depth + 1);
        return sum;
    }

    static int tileColor(Bitmap b) {
        long r = 0, g = 0, bl = 0, n = 0;
        for (int y = 0; y < b.getHeight(); y += 6)
            for (int x = 0; x < b.getWidth(); x += 6) {
                int p = b.getPixel(x, y);
                if ((p >>> 24) < 200) continue;
                r += (p >> 16) & 255; g += (p >> 8) & 255; bl += p & 255; n++;
            }
        if (n == 0) return 0xFF3B3B3B;
        float k = 0.55f;
        return 0xFF000000 | ((int) (r / n * k) << 16) | ((int) (g / n * k) << 8) | (int) (bl / n * k);
    }

    static Bitmap toBitmap(Drawable d, int size) {
        Bitmap b = Bitmap.createBitmap(size, size, Bitmap.Config.ARGB_8888);
        d.setBounds(0, 0, size, size);
        d.draw(new Canvas(b));
        return b;
    }

    boolean isInstalled(String pkg) {
        try { activity.getPackageManager().getPackageInfo(pkg, 0); return true; }
        catch (PackageManager.NameNotFoundException e) { return false; }
    }

    boolean launchPackage(String pkg) {
        if (pkg == null || pkg.isEmpty()) return false;
        PackageManager pm = activity.getPackageManager();
        // 1. Prefer Quest VR / OpenXR immersive entrypoints
        String[] cats = {VR_CATEGORY, OPENXR_CATEGORY, Intent.CATEGORY_LAUNCHER, Intent.CATEGORY_INFO};
        for (String cat : cats) {
            try {
                Intent q = new Intent(Intent.ACTION_MAIN).addCategory(cat).setPackage(pkg);
                List<ResolveInfo> r = pm.queryIntentActivities(q, 0);
                if (r != null && !r.isEmpty()) {
                    ResolveInfo pick = r.get(0);
                    Intent i = new Intent(Intent.ACTION_MAIN)
                            .addCategory(cat)
                            .setComponent(new ComponentName(pkg, pick.activityInfo.name))
                            .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_RESET_TASK_IF_NEEDED);
                    lastLaunchIntents.put(pkg, new Intent(i));
                    if (start(i)) return true;
                }
            } catch (Throwable ignored) { }
        }
        // 2. Standard Android launcher intent
        try {
            Intent i = pm.getLaunchIntentForPackage(pkg);
            if (i != null) {
                i.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_RESET_TASK_IF_NEEDED);
                lastLaunchIntents.put(pkg, new Intent(i));
                if (start(i)) return true;
            }
        } catch (Throwable ignored) { }
        // 3. Any exported ACTION_MAIN activity in the package
        try {
            List<ResolveInfo> r = pm.queryIntentActivities(new Intent(Intent.ACTION_MAIN).setPackage(pkg), 0);
            if (r != null) {
                for (ResolveInfo ri : r) {
                    if (ri.activityInfo == null || !ri.activityInfo.exported) continue;
                    Intent i = new Intent(Intent.ACTION_MAIN)
                            .setComponent(new ComponentName(pkg, ri.activityInfo.name))
                            .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_RESET_TASK_IF_NEEDED);
                    lastLaunchIntents.put(pkg, new Intent(i));
                    if (start(i)) return true;
                }
            }
        } catch (Throwable ignored) { }
        // 4. Last resort: inspect package manifest activities for exported main/entry activity
        try {
            android.content.pm.PackageInfo pi = pm.getPackageInfo(pkg, PackageManager.GET_ACTIVITIES);
            if (pi != null && pi.activities != null) {
                for (android.content.pm.ActivityInfo ai : pi.activities) {
                    if (!ai.exported || !ai.enabled) continue;
                    Intent i = new Intent(Intent.ACTION_MAIN)
                            .setComponent(new ComponentName(pkg, ai.name))
                            .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_RESET_TASK_IF_NEEDED);
                    if (start(i)) return true;
                }
            }
        } catch (Throwable ignored) { }
        return false;
    }

    boolean launch(App a) { return launch(a, false); }

    boolean launch(App a, boolean fresh) {
        if (a == null || a.uninstalled) return false;
        if (a.component != null && GameHost.here(activity, a)) {
            new Thread(() -> {                                      // the first time its libraries are read
                final boolean phone = PhoneVr.phone(activity);      // there the game's own loader already finds the menu
                final Intent in = GameHost.open(activity, a.pkg, a.component, !phone);
                final boolean files = GameHost.noObb(a.pkg);
                activity.runOnUiThread(() -> {
                    if (files) {                                    // Android shows a game's data files only to apps that may install others
                        android.widget.Toast.makeText(activity, "Allow Metulas to install apps, so that " + a.label + " can read its data files. Then open the game again.", android.widget.Toast.LENGTH_LONG).show();
                        Shell.pauseMetaForSystemDialog(60_000);
                        start(new Intent(android.provider.Settings.ACTION_MANAGE_UNKNOWN_APP_SOURCES, android.net.Uri.parse("package:" + activity.getPackageName())));
                        return;
                    }
                    if (in != null) {
                        if (phone) PhoneVr.dress(activity, in);
                        prefs.edit().putString("inside_now", a.pkg).putLong("inside_at", System.currentTimeMillis()).apply();
                        start(in);
                        return;
                    }
                    if (phone) { android.widget.Toast.makeText(activity, a.label + " can't run on this phone.", android.widget.Toast.LENGTH_LONG).show(); return; }
                    GameHost.mark(activity, a.pkg, GameHost.UNFIT);
                    launch(a, fresh);
                });
            }, "metulas-inside").start();
            return true;
        }
        if (a.component != null) {
            Intent i = new Intent(Intent.ACTION_MAIN).setComponent(a.component);
            i.addCategory(a.vr ? VR_CATEGORY : Intent.CATEGORY_LAUNCHER);
            if (fresh) i.addFlags(Intent.FLAG_ACTIVITY_CLEAR_TASK);
            else i.addFlags(Intent.FLAG_ACTIVITY_RESET_TASK_IF_NEEDED);
            lastLaunchIntents.put(a.pkg, new Intent(i));
            if (start(i)) return true;
            // Retry without explicit category (e.g. OpenXR IMMERSIVE_HMD / INFO-only activities)
            Intent i2 = new Intent(Intent.ACTION_MAIN).setComponent(a.component);
            if (fresh) i2.addFlags(Intent.FLAG_ACTIVITY_CLEAR_TASK);
            else i2.addFlags(Intent.FLAG_ACTIVITY_RESET_TASK_IF_NEEDED);
            lastLaunchIntents.put(a.pkg, new Intent(i2));
            if (start(i2)) return true;
        }
        return launchPackage(a.pkg);
    }

    boolean isProcessAlive(String pkg) {
        if (pkg == null || pkg.isEmpty()) return false;
        try {
            android.app.ActivityManager am = (android.app.ActivityManager) activity.getSystemService(Context.ACTIVITY_SERVICE);
            if (am == null) return false;
            List<android.app.ActivityManager.RunningAppProcessInfo> procs = am.getRunningAppProcesses();
            if (procs != null) {
                for (android.app.ActivityManager.RunningAppProcessInfo p : procs) {
                    if (pkg.equals(p.processName)) return true;
                    if (p.pkgList != null) {
                        for (String sp : p.pkgList) if (pkg.equals(sp)) return true;
                    }
                }
            }
        } catch (Throwable ignored) { }
        return false;
    }

    /** Resumes an already-running game/app without restarting its activity or resetting its task stack. */
    boolean resume(final App a) { return resume(a, false); }

    boolean resume(final App a, boolean directInGame) {
        if (a == null || a.uninstalled) return false;
        if (GameHost.here(activity, a)) return GameHost.runs(activity) && start(GameHost.back(activity)) || launch(a);      // it may have ended meanwhile
        // 1. Pure task switch via ActivityManager if the OS exposes a live running task (zero Intent sent, zero restart risk)
        try {
            android.app.ActivityManager am = (android.app.ActivityManager) activity.getSystemService(Context.ACTIVITY_SERVICE);
            if (am != null) {
                @SuppressWarnings("deprecation")
                List<android.app.ActivityManager.RunningTaskInfo> tasks = am.getRunningTasks(30);
                if (tasks != null) {
                    for (android.app.ActivityManager.RunningTaskInfo ti : tasks) {
                        if (ti.numActivities <= 0) continue;
                        String top = ti.topActivity != null ? ti.topActivity.getPackageName() : null;
                        String base = ti.baseActivity != null ? ti.baseActivity.getPackageName() : null;
                        if (a.pkg.equals(top) || a.pkg.equals(base)) {
                            final int tid = ti.id;
                            activity.runOnUiThread(() -> {
                                try {
                                    am.moveTaskToFront(tid, android.app.ActivityManager.MOVE_TASK_NO_USER_ACTION);
                                    activity.overridePendingTransition(0, 0);
                                } catch (Throwable ignored) { }
                            });
                            return true;
                        }
                    }
                }
            }
        } catch (Throwable ignored) { }

        // 2. If Metulas was opened directly over this running game and Android 13/14 hid getRunningTasks,
        //    move Metulas to back so the underlying game task resumes untouched with zero Intent sent.
        if (directInGame && isProcessAlive(a.pkg)) {
            final boolean[] moved = {false};
            final java.util.concurrent.CountDownLatch latch = new java.util.concurrent.CountDownLatch(1);
            activity.runOnUiThread(() -> {
                try {
                    moved[0] = activity.moveTaskToBack(true);
                    activity.overridePendingTransition(0, 0);
                } catch (Throwable ignored) { }
                latch.countDown();
            });
            try { latch.await(150, java.util.concurrent.TimeUnit.MILLISECONDS); } catch (InterruptedException ignored) { }
            if (moved[0]) return true;
        }

        // 3. Fallback: bring existing task to front WITHOUT FLAG_ACTIVITY_RESET_TASK_IF_NEEDED, CLEAR_TASK, or REORDER_TO_FRONT
        //    so standard/singleTop OpenXR activities are never duplicated or restarted.
        return startResumeIntent(a);
    }

    private boolean startResumeIntent(App a) {
        if (a == null || a.uninstalled) return false;
        Intent base = lastLaunchIntents.get(a.pkg);
        Intent i;
        if (base != null) {
            i = new Intent(base);
        } else if (a.component != null) {
            i = new Intent(Intent.ACTION_MAIN).setComponent(a.component);
            i.addCategory(a.vr ? VR_CATEGORY : Intent.CATEGORY_LAUNCHER);
        } else {
            PackageManager pm = activity.getPackageManager();
            i = pm.getLaunchIntentForPackage(a.pkg);
            if (i == null) return false;
        }
        i.setFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_SINGLE_TOP | Intent.FLAG_ACTIVITY_NO_ANIMATION);
        return start(i);
    }

    void release() { Shell.quit(artPool); }

    boolean start(Intent i) {
        i.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
        if (activity.getPackageManager().resolveActivity(i, 0) == null) return false;
        if (i.getComponent() != null && PhoneVr.onPhone(activity) && OverlayBridgeServer.isShimActive() && !android.provider.Settings.canDrawOverlays(activity)) {
            OverlayBridgeServer.startFromGame(i);
            return true;
        }
        if (android.os.Looper.myLooper() == android.os.Looper.getMainLooper()) {
            try {
                activity.startActivity(i);
                activity.overridePendingTransition(0, 0);
                return true;
            } catch (Throwable e) {
                android.util.Log.w("Metulas", "startActivity failed for " + i, e);
                return false;
            }
        }
        final boolean[] ok = {false};
        final java.util.concurrent.CountDownLatch latch = new java.util.concurrent.CountDownLatch(1);
        activity.runOnUiThread(() -> {
            try {
                activity.startActivity(i);
                activity.overridePendingTransition(0, 0);
                ok[0] = true;
            } catch (Throwable e) {
                android.util.Log.w("Metulas", "startActivity failed for " + i, e);
            } finally {
                latch.countDown();
            }
        });
        try { latch.await(450, java.util.concurrent.TimeUnit.MILLISECONDS); } catch (InterruptedException ignored) { }
        return ok[0];
    }
}
