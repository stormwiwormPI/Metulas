package com.stormwiwormpi.metulas;

import android.app.Activity;
import android.app.Application;
import android.app.Instrumentation;
import android.content.ComponentName;
import android.content.ContentProvider;
import android.content.Context;
import android.content.ContextWrapper;
import android.content.Intent;
import android.content.ServiceConnection;
import android.content.SharedPreferences;
import android.content.pm.ActivityInfo;
import android.content.pm.ApplicationInfo;
import android.content.pm.PackageInfo;
import android.content.pm.PackageManager;
import android.content.pm.ProviderInfo;
import android.content.res.AssetManager;
import android.content.res.Resources;
import android.database.DatabaseErrorHandler;
import android.database.sqlite.SQLiteDatabase;
import android.os.Bundle;
import android.os.Process;
import android.system.Os;
import android.util.Log;
import android.view.ContextThemeWrapper;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileNotFoundException;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.lang.reflect.Field;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Collections;
import java.util.HashSet;
import java.util.List;
import java.util.Set;
import java.util.zip.ZipEntry;
import java.util.zip.ZipFile;

/**
 * Opens an installed VR game inside Metulas, so that the menu is in it while the game itself stays as it came: nothing is patched, copied or installed again.
 *
 * The game's own code runs from its own APK, in the process ":game" of Metulas. Android starts HostActivity there; HostStart (the first thing that runs in
 * the process) has put HostStarter in its place, which creates the game's activity instead. The game sees its own package name, resources and libraries, and
 * a private folder of its own in Metulas' storage. Before anything else the menu library is loaded under the name of the OpenXR loader; the game's own
 * loader comes behind it.
 *
 * Android runs an app either with 32 or with 64 bits. 32-bit games therefore run in a second app that Metulas brings along (games32), in the same way and
 * with this same class; "helper" below is that app.
 *
 * To the system and to servers such a game is Metulas, and nothing here says otherwise. Games that ask Meta whether they were bought get no for an answer.
 */
final class GameHost {
    static final String PKG = "metulas_game", CLS = "metulas_game_cls", LIBS = "metulas_game_libs";
    private static final String TAG = "MetulasGame", SHIM = "libopenxr_loader.so", REAL = "libopenxr_real19.so";

    /** The app for 32-bit games, and what it is told besides the game. */
    static final String P32 = "com.stormwiwormpi.metulas.games32";
    private static final String WALLS = "metulas_game_walls";
    /** The folder of the libraries this process can use. */
    private static final String ABI = Process.is64Bit() ? "lib/arm64-v8a/" : "lib/armeabi-v7a/";
    static boolean bits32(Context c, String pkg) { try { return c.getPackageManager().getApplicationInfo(pkg, 0).nativeLibraryDir.endsWith("/arm"); } catch (Throwable t) { return false; } }
    /** The helper is there, and as new as Metulas. */
    static boolean helper(Context c) {
        try { return c.getPackageManager().getPackageInfo(P32, 0).getLongVersionCode() == c.getPackageManager().getPackageInfo(c.getPackageName(), 0).getLongVersionCode(); } catch (Throwable t) { return false; }
    }
    private static Intent at32() { return new Intent("com.stormwiwormpi.metulas.GAME").setClassName(P32, HostActivity.class.getName()).addCategory("com.oculus.intent.category.VR"); }
    /** The 32-bit game that was opened last, as long as its menu is connected. */
    private static boolean runs32(Context c) { final String p = prefs(c).getString("inside_now", null); return p != null && p.equals(OverlayBridgeServer.activePackage()) && bits32(c, p); }

    private GameHost() { }

    // ---------------------------------------------------------------- in Metulas

    private static SharedPreferences prefs(Context c) { return c.getSharedPreferences("v40shell", Context.MODE_PRIVATE); }
    /** What is known about single games: "usual:" why one opens as its own app, "look:" its files were looked at, "keep:" the owner wants it inside, "mute:" no more notice. */
    private static SharedPreferences book(Context c) { return c.getSharedPreferences("inside", Context.MODE_PRIVATE); }

    /** Why a game opens as its own app instead of inside Metulas. */
    static final String CHECKS = "checks", ASKS = "asks", UNFIT = "unfit", BROKE = "broke", OWNER = "owner";
    /** Online games that look at who runs them. Metulas leaves them alone: they open the way the headset opens them, with their own account, saves and servers. */
    private static final Set<String> KNOWN = new HashSet<>(Arrays.asList("com.AnotherAxiom.GorillaTag", "com.playgilla.gilla", "woosterGames.animalCompany", "com.vrchat.oculus.quest", "com.AgainstGravity.RecRoom"));
    /** Libraries that watch over a game. */
    private static final String[] WATCHERS = {"libgmw.so", "libeasyanticheat.so", "libEasyAntiCheat.so", "libpairipcore.so"};

    private static long updated(Context c, String pkg) { try { return c.getPackageManager().getPackageInfo(pkg, 0).lastUpdateTime; } catch (Throwable t) { return 0; } }
    private static String versions(Context c, String pkg) { return updated(c, pkg) + "|" + updated(c, c.getPackageName()); }

    /** One of the reasons above, or null: the game opens inside Metulas. */
    static String usual(Context c, String pkg) {
        if (pkg == null) return UNFIT;
        if (KNOWN.contains(pkg)) return CHECKS;
        final String[] s = book(c).getString("usual:" + pkg, "").split("\\|");
        if (s[0].isEmpty()) return null;
        if (s[0].equals(OWNER)) return OWNER;
        if (s.length < 3 || !s[1].equals(String.valueOf(updated(c, pkg)))) return null;                     // the game is another one now
        return s[0].equals(CHECKS) || s[0].equals(ASKS) || s[2].equals(String.valueOf(updated(c, c.getPackageName()))) ? s[0] : null;       // a new Metulas may do better
    }
    static void mark(Context c, String pkg, String why) {
        book(c).edit().putString("usual:" + pkg, why + "|" + versions(c, pkg)).remove("keep:" + pkg).apply();
        new Thread(() -> tidy(c), "metulas-tidy").start();
    }
    static boolean on(Context c, String pkg) { return usual(c, pkg) == null; }
    /** On a phone VR games always do: only there is a headset for them. */
    static boolean here(Context c, Apps.App a) { return a.vr && (PhoneVr.onPhone(c) || !a.system && on(c, a.pkg)); }
    static void set(Context c, String pkg, boolean on) {
        if (on) book(c).edit().remove("usual:" + pkg).putBoolean("keep:" + pkg, true).apply(); else mark(c, pkg, OWNER);
    }
    static boolean muted(Context c, String pkg) { return book(c).getBoolean("mute:" + pkg, false); }
    static void mute(Context c, String pkg) { book(c).edit().putBoolean("mute:" + pkg, true).apply(); }
    static boolean looked(Context c, String pkg) { return versions(c, pkg).equals(book(c).getString("look:" + pkg, null)); }
    /** Looks through the game's files, once for each version of it: can it run inside Metulas, and may it? Not on the main thread. */
    static void look(Context c, String pkg) {
        final boolean keep = book(c).getBoolean("keep:" + pkg, false);
        if (!keep && watched(c, pkg)) mark(c, pkg, CHECKS);
        else if (unfit(c, pkg) != null) mark(c, pkg, UNFIT);
        book(c).edit().putString("look:" + pkg, versions(c, pkg)).apply();
    }
    private static boolean watched(Context c, String pkg) {
        try {
            final ApplicationInfo ai = c.getPackageManager().getApplicationInfo(pkg, 0);
            for (String w : WATCHERS) {
                if (new File(ai.nativeLibraryDir, w).isFile()) return true;
                for (String f : files(ai)) try (ZipFile z = new ZipFile(f)) { if (z.getEntry("lib/arm64-v8a/" + w) != null) return true; }
            }
        } catch (Throwable ignored) { }
        return false;
    }
    static File home(Context c, String pkg) { return new File(c.getFilesDir(), "games/" + pkg); }

    /** The game's big data files. Android shows them to apps that may install others. */
    static File obb(String pkg) { return new File(android.os.Environment.getExternalStorageDirectory(), "Android/obb/" + pkg); }
    static boolean noObb(String pkg) { File f = obb(pkg); return f.isDirectory() && f.list() == null; }

    private static List<String> files(ApplicationInfo ai) {
        List<String> l = new ArrayList<>(); l.add(ai.sourceDir);
        if (ai.splitSourceDirs != null) l.addAll(Arrays.asList(ai.splitSourceDirs));
        return l;
    }
    /** Why this game can't run inside Metulas, or null. Reads the APK: not on the main thread. */
    static String unfit(Context c, String pkg) {
        try {
            if (around(c, pkg)) return "It goes around the menu, whichever way it is opened.";
            boolean xr = false, arm64 = false, old = false, xr32 = false, old32 = false;
            for (String f : files(c.getPackageManager().getApplicationInfo(pkg, 0))) try (ZipFile z = new ZipFile(f)) {
                xr |= z.getEntry("lib/arm64-v8a/" + SHIM) != null; old |= z.getEntry("lib/arm64-v8a/libvrapi.so") != null;
                xr32 |= z.getEntry("lib/armeabi-v7a/" + SHIM) != null; old32 |= z.getEntry("lib/armeabi-v7a/libvrapi.so") != null;
                for (java.util.Enumeration<? extends ZipEntry> e = z.entries(); !arm64 && e.hasMoreElements(); ) arm64 = e.nextElement().getName().startsWith("lib/arm64-v8a/");
            }
            if (!arm64 && xr32 && !PhoneVr.onPhone(c) && android.os.Build.SUPPORTED_32_BIT_ABIS.length > 0) return null;       // in the helper
            return !arm64 && !old32 ? "It's a 32-bit game." : !arm64 ? "It's a 32-bit game that uses Oculus' old VR system." : xr ? null : old ? "It uses Oculus' old VR system." : "It doesn't have the standard OpenXR loader.";
        } catch (Throwable t) { return "Its files can't be read."; }
    }

    /** The menu library found out that this version of the game uses another loader (walls.h): inside Metulas it would have no menu and no boundary. */
    private static boolean around(Context c, String pkg) {
        try { return new File(home(c, pkg), "lib/around").lastModified() > c.getPackageManager().getPackageInfo(pkg, 0).lastUpdateTime; } catch (Throwable t) { return false; }
    }

    /** Makes ready what the game needs and gives the intent that opens it; null when it can't be opened this way. Not on the main thread. */
    static Intent open(Context c, String pkg, ComponentName given, boolean withMenu) {
        final ComponentName act = scene(c, given);
        if (withMenu && bits32(c, pkg)) stop(c, null);              // Metulas talks with one game at a time
        if (withMenu && bits32(c, pkg)) return helper(c) ? at32().putExtra(PKG, pkg).putExtra(CLS, act.getClassName()).putExtra(WALLS, Guard.forGame(c)).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_CLEAR_TASK) : null;
        try {
            File lib = new File(home(c, pkg), "lib");
            if (!lib.isDirectory() && !lib.mkdirs()) return null;
            if (withMenu && (around(c, pkg) || !ready(c, pkg, lib))) return null;
            if (stop(c, null)) for (int i = 0; i < 60 && pid(c) != 0; i++) Thread.sleep(50);        // else Android starts the new game in the process that is just going, and Meta's loading screen never ends
            return new Intent("com.stormwiwormpi.metulas.GAME").setClass(c, HostActivity.class).addCategory("com.oculus.intent.category.VR")
                    .putExtra(PKG, pkg).putExtra(CLS, act.getClassName()).putExtra(LIBS, withMenu ? lib.getPath() : null)
                    .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_CLEAR_TASK);
        } catch (Throwable t) { Log.w(TAG, "can't open " + pkg, t); return null; }
    }
    /** Some apps (YouTube) give their flat window as a VR screen as well, before the real one. A flat window draws nothing in VR, so that one is skipped. */
    private static ComponentName scene(Context c, ComponentName act) {
        final List<String> flat = screens(c, act.getPackageName(), "com.oculus.intent.category.2D");
        if (flat.contains(act.getClassName())) for (String s : screens(c, act.getPackageName(), "com.oculus.intent.category.VR")) if (!flat.contains(s)) return new ComponentName(act.getPackageName(), s);
        return act;
    }
    private static List<String> screens(Context c, String pkg, String category) {
        final List<String> l = new java.util.ArrayList<>();
        for (android.content.pm.ResolveInfo r : c.getPackageManager().queryIntentActivities(new Intent(Intent.ACTION_MAIN).addCategory(category).setPackage(pkg), 0)) l.add(r.activityInfo.name);
        return l;
    }
    /**
     * The game's libraries in a folder of our own, in which the OpenXR loader is ours. All of them are copies: engines look for a library beside the file
     * their own one really lies in, and one that is loaded from two places is there twice. Done once for each version of the game and of Metulas.
     */
    private static boolean ready(Context c, String pkg, File lib) throws Exception {
        PackageManager pm = c.getPackageManager(); ApplicationInfo ai = pm.getApplicationInfo(pkg, 0);
        final byte[] note = (pm.getPackageInfo(pkg, 0).lastUpdateTime + " " + pm.getPackageInfo(c.getPackageName(), 0).lastUpdateTime + " " + ai.nativeLibraryDir).getBytes(StandardCharsets.UTF_8);
        final File done = new File(lib, "done");
        if (done.length() == note.length) try (InputStream in = new FileInputStream(done)) { if (Arrays.equals(all(in), note)) return true; }
        clear(lib);
        final Set<String> have = new HashSet<>();
        final File[] its = new File(ai.nativeLibraryDir).listFiles();
        if (its != null) for (File f : its) if (f.isFile() && have.add(f.getName())) try (InputStream in = new FileInputStream(f)) { copy(in, new File(lib, f.getName())); }
        for (String f : files(ai)) try (ZipFile z = new ZipFile(f)) {              // games of today leave them in the APK
            for (java.util.Enumeration<? extends ZipEntry> e = z.entries(); e.hasMoreElements(); ) {
                ZipEntry n = e.nextElement(); String name = n.getName();
                if (!name.startsWith(ABI) || !name.endsWith(".so") || !have.add(name = name.substring(name.lastIndexOf('/') + 1))) continue;
                try (InputStream in = z.getInputStream(n)) { copy(in, new File(lib, name)); }
            }
        }
        if (!have.contains(SHIM)) { clear(lib); return false; }
        // a game with an old Metulas menu built in has the menu in it already; its own loader is beside it under our second name
        byte[] own; try (InputStream in = new FileInputStream(new File(lib, have.contains(REAL) ? REAL : SHIM))) { own = all(in); }
        name(own); put(new File(lib, REAL), own);
        if (Process.is64Bit()) put(new File(lib, SHIM), AssetVault.readAsset(c, "shim/libopenxr_loader.so"));
        else try (InputStream in = new FileInputStream(new File(c.getApplicationInfo().nativeLibraryDir, "libmetulas_menu.so"))) { copy(in, new File(lib, SHIM)); }
        put(done, note);
        return true;
    }
    private static void copy(InputStream in, File to) throws java.io.IOException {
        byte[] b = new byte[1 << 18];
        try (FileOutputStream o = new FileOutputStream(to)) { for (int n; (n = in.read(b)) > 0; ) o.write(b, 0, n); }
    }
    private static void clear(File lib) { File[] l = lib.listFiles(); if (l != null) for (File f : l) if (!f.getName().equals("around")) f.delete(); }
    /** The copies of games that no longer open here or are gone; what they saved stays. */
    private static void tidy(Context c) {
        File[] l = new File(c.getFilesDir(), "games").listFiles();
        if (l != null) for (File g : l) if (!on(c, g.getName()) || updated(c, g.getName()) == 0) clear(new File(g, "lib"));
    }
    /** The library's name for itself: two with the same one in a process would be taken for each other. */
    private static void name(byte[] so) {
        byte[] a = SHIM.getBytes(StandardCharsets.US_ASCII), b = REAL.getBytes(StandardCharsets.US_ASCII);
        out: for (int i = 0; i + a.length < so.length; i++) {
            for (int k = 0; k < a.length; k++) if (so[i + k] != a[k]) continue out;
            if (so[i + a.length] == 0 && (i == 0 || so[i - 1] == 0)) System.arraycopy(b, 0, so, i, b.length);
        }
    }
    private static byte[] all(InputStream in) throws java.io.IOException {
        ByteArrayOutputStream o = new ByteArrayOutputStream(); byte[] b = new byte[65536];
        for (int n; (n = in.read(b)) > 0; ) o.write(b, 0, n);
        return o.toByteArray();
    }
    private static void put(File f, byte[] d) throws java.io.IOException {
        if (f.length() == d.length) try (InputStream in = new FileInputStream(f)) { if (Arrays.equals(all(in), d)) return; }
        File t = new File(f.getPath() + ".new");
        try (FileOutputStream o = new FileOutputStream(t)) { o.write(d); }
        if (!t.renameTo(f)) throw new java.io.IOException("rename " + f);
    }

    /** Brings the running game to the front as it is. */
    static Intent back(Context c) {
        if (runs32(c)) return at32().addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_REORDER_TO_FRONT | Intent.FLAG_ACTIVITY_SINGLE_TOP | Intent.FLAG_ACTIVITY_NO_ANIMATION);
        return new Intent("com.stormwiwormpi.metulas.GAME").setClass(c, HostActivity.class).addCategory("com.oculus.intent.category.VR").addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_REORDER_TO_FRONT
                | Intent.FLAG_ACTIVITY_SINGLE_TOP | Intent.FLAG_ACTIVITY_NO_ANIMATION);
    }

    static boolean runs(Context c) { return pid(c) != 0 || runs32(c); }
    private static int pid(Context c) {
        List<android.app.ActivityManager.RunningAppProcessInfo> l = ((android.app.ActivityManager) c.getSystemService(Context.ACTIVITY_SERVICE)).getRunningAppProcesses();
        if (l != null) for (android.app.ActivityManager.RunningAppProcessInfo p : l) if (p.processName.equals(c.getPackageName() + ":game")) return p.pid;
        return 0;
    }
    /** Did the game hear from Meta, right before it ended, that nobody bought it? Meta sees Metulas there, not the game. */
    private static boolean refused(int pid, long end) {
        try {
            final java.lang.Process p = new ProcessBuilder("logcat", "-d", "-v", "epoch", "--pid=" + pid).redirectErrorStream(true).start();
            long last = 0;
            try (java.io.BufferedReader r = new java.io.BufferedReader(new java.io.InputStreamReader(p.getInputStream()))) {
                for (String l; (l = r.readLine()) != null; ) {
                    final String s = l.toLowerCase(java.util.Locale.ROOT);
                    if (s.contains("not entitled") || s.contains("entitlement check failed") || s.contains("does not have app in library")) try { last = (long) (Double.parseDouble(l.trim().split("\\s+")[0]) * 1000); } catch (NumberFormatException ignored) { }
                }
            }
            return last != 0 && end - last < 20_000;
        } catch (Throwable t) { return false; }
    }
    /** The game that was opened here last, when it closed itself or broke off soon after; says so once. Games that ask Meta whether they were bought do that: they are remembered. */
    static String gaveUp(Context c) {
        final SharedPreferences s = prefs(c);
        final long at = s.getLong("inside_at", 0); final String pkg = s.getString("inside_now", null);
        if (at == 0 || pkg == null || android.os.Build.VERSION.SDK_INT < 30 || pid(c) != 0) return null;
        for (android.app.ApplicationExitInfo e : ((android.app.ActivityManager) c.getSystemService(Context.ACTIVITY_SERVICE)).getHistoricalProcessExitReasons(null, 0, 12)) {
            if (!e.getProcessName().equals(c.getPackageName() + ":game") || e.getTimestamp() < at) continue;
            s.edit().remove("inside_at").apply();
            final int why = e.getReason(); final long ran = e.getTimestamp() - at;
            final boolean self = why == android.app.ApplicationExitInfo.REASON_EXIT_SELF, crash = why == android.app.ApplicationExitInfo.REASON_CRASH || why == android.app.ApplicationExitInfo.REASON_CRASH_NATIVE;
            if ((self || crash) && ran < 300_000 && refused(e.getPid(), e.getTimestamp())) { mark(c, pkg, ASKS); return pkg; }
            return crash && ran < 100_000 || self && ran < 15_000 ? pkg : null;
        }
        return null;
    }
    /** Closes the game that runs inside Metulas; {@code pkg} only when it is that one. */
    static boolean stop(Context c, String pkg) {
        if (pkg == null || pkg.equals(prefs(c).getString("inside_now", null))) prefs(c).edit().remove("inside_at").apply();
        if (runs32(c) && (pkg == null || pkg.equals(OverlayBridgeServer.activePackage()))) {
            OverlayBridgeServer.quitInGameApp();
            try { for (int i = 0; i < 30 && runs32(c); i++) Thread.sleep(50); } catch (InterruptedException ignored) { }
            ((android.app.ActivityManager) c.getSystemService(Context.ACTIVITY_SERVICE)).killBackgroundProcesses(P32);
            if (pkg != null) return true;
        }
        int p = pid(c);
        if (p == 0 || pkg != null && !pkg.equals(prefs(c).getString("inside_now", null))) return false;
        for (android.app.ActivityManager.AppTask t : ((android.app.ActivityManager) c.getSystemService(Context.ACTIVITY_SERVICE)).getAppTasks()) try {
            Intent i = t.getTaskInfo().baseIntent;
            if (i != null && i.getComponent() != null && i.getComponent().getClassName().equals(HostActivity.class.getName())) t.finishAndRemoveTask();
        } catch (Throwable ignored) { }
        Process.killProcess(p);
        return true;
    }

    // ---------------------------------------------------------------- in the process of the game

    static Object get(Class<?> c, Object o, String n) throws Exception { Field f = c.getDeclaredField(n); f.setAccessible(true); return f.get(o); }
    static void set(Class<?> c, Object o, String n, Object v) { try { Field f = c.getDeclaredField(n); f.setAccessible(true); f.set(o, v); } catch (Throwable t) { Log.w(TAG, n + ": " + t); } }

    /** The game that runs in this process. */
    static final class Game {
        final Context own, ctx; final String pkg; final ApplicationInfo info; final ClassLoader loader; final File home, out; Application app;

        Game(Context own, String pkg, String activity, String libs, String given) throws Exception {
            this.own = own; this.pkg = pkg;
            ctx = own.createPackageContext(pkg, Context.CONTEXT_INCLUDE_CODE | Context.CONTEXT_IGNORE_SECURITY);
            loader = ctx.getClassLoader();
            // Android aborts when a library comes into a loader that has no class yet. The activity need not be the game's own (NativeActivity is Android's), a proxy always is.
            loader.loadClass(activity);
            java.lang.reflect.Proxy.getProxyClass(loader, Runnable.class);
            home = home(own, pkg);
            out = new File(own.getExternalFilesDir(null), "games/" + pkg);
            info = new ApplicationInfo(ctx.getApplicationInfo());
            info.uid = Process.myUid(); info.dataDir = home.getPath(); info.deviceProtectedDataDir = home.getPath();
            for (File f : new File[]{home, out}) if (!f.isDirectory()) f.mkdirs();
            Os.setenv("METULAS_GAME_PKG", pkg, true);
            Os.setenv("METULAS_GAME_SELF", new Intent(Intent.ACTION_MAIN).setClass(own, HostActivity.class).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_REORDER_TO_FRONT
                    | Intent.FLAG_ACTIVITY_SINGLE_TOP | Intent.FLAG_ACTIVITY_NO_ANIMATION).toUri(Intent.URI_INTENT_SCHEME), true);
            if (libs == null) PhoneVr.answer(own);          // the game's own loader finds the menu and the phone's headset through it
            else {
                Os.setenv("METULAS_GAME_XR", libs + "/" + REAL, true);
                String walls = given != null ? given : Guard.forGame(own);
                if (walls != null) Os.setenv("METULAS_GAME_WALLS", walls, true);
                info.nativeLibraryDir = libs;
                first(new File(libs));
                load(libs + "/" + SHIM);
                if (Process.is64Bit()) try { PhoneVr.answer(own); } catch (Exception e) { Log.w(TAG, "no answer for the game's own loader", e); }
            }
        }

        /** System.loadLibrary of the game looks here before it looks in the game's own folder. */
        private void first(File dir) {
            try {
                Object paths = get(Class.forName("dalvik.system.BaseDexClassLoader"), loader, "pathList");
                Field f = paths.getClass().getDeclaredField("nativeLibraryPathElements"); f.setAccessible(true);
                Object[] was = (Object[]) f.get(paths);
                java.lang.reflect.Constructor<?> k = was.getClass().getComponentType().getDeclaredConstructor(File.class); k.setAccessible(true);
                Object[] now = (Object[]) java.lang.reflect.Array.newInstance(was.getClass().getComponentType(), was.length + 1);
                now[0] = k.newInstance(dir); System.arraycopy(was, 0, now, 1, was.length);
                f.set(paths, now);
            } catch (Throwable t) { Log.w(TAG, "library path: " + t); }
        }

        /** Loads the menu under the loader's name into the game's own library space: whoever asks for the OpenXR loader from now on gets it. */
        private void load(String path) throws Exception {
            java.lang.reflect.Method m = Runtime.class.getDeclaredMethod("nativeLoad", String.class, ClassLoader.class);
            m.setAccessible(true);
            Object no = m.invoke(null, path, loader);
            if (no != null) throw new UnsatisfiedLinkError(String.valueOf(no));
            Log.i(TAG, "menu library in place");
        }

        /** What Android does before the first activity: the application, its providers, its onCreate. */
        void begin(Instrumentation in) throws Exception {
            Context base = new Ctx(ctx, this);
            String cls = info.className == null ? "android.app.Application" : info.className;
            app = Instrumentation.newApplication(loader.loadClass(cls), base);
            try {
                Object at = Class.forName("android.app.ActivityThread").getMethod("currentActivityThread").invoke(null);
                set(at.getClass(), at, "mInitialApplication", app);
            } catch (Throwable t) { Log.w(TAG, "application: " + t); }
            try {       // contexts that Android makes from the game's package ask their package for the application (Hilt, so YouTube, stops without it)
                Object apk = get(Class.forName("android.app.ContextImpl"), ctx, "mPackageInfo");
                set(apk.getClass(), apk, "mApplication", app);
            } catch (Throwable t) { Log.w(TAG, "package: " + t); }
            PackageInfo pi = own.getPackageManager().getPackageInfo(pkg, PackageManager.GET_PROVIDERS);
            if (pi.providers != null) for (ProviderInfo p : pi.providers) {
                if (!p.enabled || p.processName != null && !p.processName.equals(info.processName)) continue;
                try {
                    p.applicationInfo = info;
                    ((ContentProvider) loader.loadClass(p.name).getDeclaredConstructor().newInstance()).attachInfo(app, p);
                } catch (Throwable t) { Log.w(TAG, "without " + p.name + ": " + t); }
            }
            in.callApplicationOnCreate(app);
        }
    }
    static Game game;

    /** The game's view of Android: its own name, resources and folders, Metulas' rights. */
    static final class Ctx extends ContextWrapper {
        private final Game g; private final Context own;
        Ctx(Context base, Game g) { super(base); this.g = g; own = g.own; }

        @Override public Context getApplicationContext() { return g.app != null ? g.app : this; }
        /** Set by the menu library (xr_shim.cpp, AsMetulas) while Meta's runtime looks at what this process may do: that is Metulas' to answer, the process is its own. */
        static volatile int asMetulas;
        @Override public String getPackageName() { return asMetulas != 0 && asMetulas == Process.myTid() ? own.getPackageName() : g.pkg; }
        @Override public String getOpPackageName() { return own.getOpPackageName(); }
        @Override public ApplicationInfo getApplicationInfo() { return g.info; }
        @Override public ClassLoader getClassLoader() { return g.loader; }
        @Override public String getPackageCodePath() { return g.info.sourceDir; }
        @Override public String getPackageResourcePath() { return g.info.sourceDir; }
        @Override public Resources getResources() { return g.ctx.getResources(); }
        @Override public AssetManager getAssets() { return g.ctx.getAssets(); }

        private static File dir(File f) { if (!f.isDirectory()) f.mkdirs(); return f; }
        @Override public File getDataDir() { return g.home; }
        @Override public File getFilesDir() { return dir(new File(g.home, "files")); }
        @Override public File getNoBackupFilesDir() { return dir(new File(g.home, "no_backup")); }
        @Override public File getCacheDir() { return dir(new File(g.home, "cache")); }
        @Override public File getCodeCacheDir() { return dir(new File(g.home, "code_cache")); }
        @Override public File getDir(String n, int m) { return dir(new File(g.home, "app_" + n)); }
        @Override public File getExternalFilesDir(String t) { File f = new File(g.out, "files"); return dir(t == null ? f : new File(f, t)); }
        @Override public File[] getExternalFilesDirs(String t) { return new File[]{getExternalFilesDir(t)}; }
        @Override public File getExternalCacheDir() { return dir(new File(g.out, "cache")); }
        @Override public File[] getExternalCacheDirs() { return new File[]{getExternalCacheDir()}; }
        @Override public File[] getExternalMediaDirs() { return new File[]{dir(new File(g.out, "media"))}; }
        @Override public File getObbDir() { return obb(g.pkg); }
        @Override public File[] getObbDirs() { return new File[]{getObbDir()}; }
        @Override public File getFileStreamPath(String n) { return new File(getFilesDir(), n); }
        @Override public FileInputStream openFileInput(String n) throws FileNotFoundException { return new FileInputStream(getFileStreamPath(n)); }
        @Override public FileOutputStream openFileOutput(String n, int m) throws FileNotFoundException { return new FileOutputStream(getFileStreamPath(n), (m & Context.MODE_APPEND) != 0); }
        @Override public boolean deleteFile(String n) { return getFileStreamPath(n).delete(); }
        @Override public String[] fileList() { String[] l = getFilesDir().list(); return l == null ? new String[0] : l; }
        private String mine(String n) { return "game_" + g.pkg + "_" + n; }
        @Override public SharedPreferences getSharedPreferences(String n, int m) { return own.getSharedPreferences(mine(n), Context.MODE_PRIVATE); }
        @Override public boolean deleteSharedPreferences(String n) { return own.deleteSharedPreferences(mine(n)); }
        @Override public boolean moveSharedPreferencesFrom(Context c, String n) { return true; }
        @Override public File getDatabasePath(String n) { return n.startsWith("/") ? new File(n) : new File(dir(new File(g.home, "databases")), n); }
        @Override public SQLiteDatabase openOrCreateDatabase(String n, int m, SQLiteDatabase.CursorFactory f) { return own.openOrCreateDatabase(getDatabasePath(n).getPath(), Context.MODE_PRIVATE, f); }
        @Override public SQLiteDatabase openOrCreateDatabase(String n, int m, SQLiteDatabase.CursorFactory f, DatabaseErrorHandler h) { return own.openOrCreateDatabase(getDatabasePath(n).getPath(), Context.MODE_PRIVATE, f, h); }
        @Override public boolean deleteDatabase(String n) { return SQLiteDatabase.deleteDatabase(getDatabasePath(n)); }
        @Override public String[] databaseList() { String[] l = new File(g.home, "databases").list(); return l == null ? new String[0] : l; }
        @Override public boolean moveDatabaseFrom(Context c, String n) { return true; }

        /** Android's services check who asks: that is Metulas, whose process this is. Only layouts belong to the game. */
        @Override public Object getSystemService(String n) {
            if (Context.LAYOUT_INFLATER_SERVICE.equals(n)) { Object o = super.getSystemService(n); return o instanceof android.view.LayoutInflater ? ((android.view.LayoutInflater) o).cloneInContext(this) : o; }
            Object o = own.getSystemService(n);
            return o != null ? o : super.getSystemService(n);
        }

        @Override public Context createDeviceProtectedStorageContext() { return this; }
        @Override public Context createPackageContext(String p, int f) throws PackageManager.NameNotFoundException { return g.pkg.equals(p) ? this : super.createPackageContext(p, f); }

        /** Games ask for the old storage permission before they open their data files. Metulas can't hold it any more, it has access to all files instead. */
        private int files(String perm, int is) {
            return is != PackageManager.PERMISSION_GRANTED && (perm.equals(android.Manifest.permission.READ_EXTERNAL_STORAGE) || perm.equals(android.Manifest.permission.WRITE_EXTERNAL_STORAGE))
                    && android.os.Environment.isExternalStorageManager() ? PackageManager.PERMISSION_GRANTED : is;
        }
        @Override public int checkPermission(String p, int pid, int uid) { int is = super.checkPermission(p, pid, uid); return uid == Process.myUid() ? files(p, is) : is; }
        @Override public int checkSelfPermission(String p) { return files(p, super.checkSelfPermission(p)); }
        @Override public int checkCallingOrSelfPermission(String p) { return files(p, super.checkCallingOrSelfPermission(p)); }

        private boolean mineToo(Intent i) { return i.getComponent() != null ? g.pkg.equals(i.getComponent().getPackageName()) : g.pkg.equals(i.getPackage()); }
        @Override public void startActivity(Intent i) { super.startActivity(redirect(i)); }
        @Override public void startActivity(Intent i, Bundle o) { super.startActivity(redirect(i), o); }
        // services of the game itself would start outside, as the installed game
        @Override public ComponentName startService(Intent i) { if (!mineToo(i)) return super.startService(i); Log.w(TAG, "without service " + i.getComponent()); return null; }
        @Override public ComponentName startForegroundService(Intent i) { if (!mineToo(i)) return super.startForegroundService(i); Log.w(TAG, "without service " + i.getComponent()); return null; }
        @Override public boolean stopService(Intent i) { return !mineToo(i) && super.stopService(i); }
        @Override public boolean bindService(Intent i, ServiceConnection c, int f) { if (!mineToo(i)) return super.bindService(i, c, f); Log.w(TAG, "without service " + i.getComponent()); return false; }
    }
    /** Another activity of the same game opens inside Metulas too. */
    static Intent redirect(Intent i) {
        Game g = game;
        if (g == null || i == null || i.getComponent() == null || !g.pkg.equals(i.getComponent().getPackageName())) return i;
        Intent n = new Intent(i);
        n.setClass(g.own, HostActivity.class).putExtra(PKG, g.pkg).putExtra(CLS, i.getComponent().getClassName());
        return n;
    }

    /** Stands where Android creates activities, and makes the game's out of HostActivity. */
    static final class Starter extends Instrumentation {
        private final Context own; private final Instrumentation before;
        Starter(Context own, Instrumentation before) { this.own = own; this.before = before; }

        @Override public Activity newActivity(ClassLoader cl, String cls, Intent i) throws InstantiationException, IllegalAccessException, ClassNotFoundException {
            if (!cls.equals(HostActivity.class.getName())) return (Activity) cl.loadClass(cls).newInstance();
            final String pkg = i.getStringExtra(PKG), name = i.getStringExtra(CLS);
            if (pkg == null || name == null) return new HostActivity();         // Android brings back an old window; there is nothing to play in it
            if (game != null && !game.pkg.equals(pkg)) { Process.killProcess(Process.myPid()); }        // one game in one process
            try {
                if (game == null) {
                    String libs = i.getStringExtra(LIBS);
                    if (P32.equals(own.getPackageName())) {                 // the helper: nobody could make the libraries ready before
                        final File lib = new File(home(own, pkg), "lib");
                        if (!lib.isDirectory() && !lib.mkdirs() || !ready(own, pkg, lib)) throw new IllegalStateException("no libraries");
                        libs = lib.getPath();
                    }
                    game = new Game(own, pkg, real(own, pkg, name), libs, i.getStringExtra(WALLS)); game.begin(this);
                }
                Log.i(TAG, "starts " + pkg + "/" + name);
                ours(game.app);
                return (Activity) game.loader.loadClass(real(own, pkg, name)).newInstance();
            } catch (Throwable t) { Log.e(TAG, "can't start " + pkg, t); game = null; return new HostActivity(); }
        }
        @Override public void callActivityOnCreate(Activity a, Bundle b) { dress(a); if (game != null) ours(null); super.callActivityOnCreate(a, null); }
        @Override public void callActivityOnCreate(Activity a, Bundle b, android.os.PersistableBundle p) { dress(a); if (game != null) ours(null); super.callActivityOnCreate(a, null, p); }

        /** Apps can give a screen a second name in their manifest (an alias). There is no code under that one. */
        private static String real(Context c, String pkg, String name) {
            try { final String t = c.getPackageManager().getActivityInfo(new ComponentName(pkg, name), 0).targetActivity; return t != null ? t : name; } catch (Throwable t) { return name; }
        }

        private Object was;
        /** While Android puts an activity together it belongs to Metulas' package. Some (Hilt) ask that package for their application right then: it has to be the game's. */
        private void ours(Application app) {
            try {
                Context c = own;
                while (c instanceof ContextWrapper) c = ((ContextWrapper) c).getBaseContext();
                Object apk = get(Class.forName("android.app.ContextImpl"), c, "mPackageInfo");
                if (was == null) was = get(apk.getClass(), apk, "mApplication");
                set(apk.getClass(), apk, "mApplication", app != null ? app : was);
            } catch (Throwable t) { Log.w(TAG, "own package: " + t); }
        }

        private void dress(Activity a) {
            final Game g = game;
            if (g == null || a instanceof HostActivity) return;
            Intent i = new Intent(a.getIntent());
            final ComponentName me = new ComponentName(g.pkg, real(g.own, g.pkg, i.getStringExtra(CLS))), asked = new ComponentName(g.pkg, i.getStringExtra(CLS));
            i.setComponent(asked);
            if (i.getAction() == null || i.getAction().equals("com.stormwiwormpi.metulas.GAME")) i.setAction(Intent.ACTION_MAIN);
            for (String x : new String[]{PKG, CLS, LIBS, WALLS}) i.removeExtra(x);
            set(ContextWrapper.class, a, "mBase", new Ctx(a.getBaseContext(), g));
            set(ContextThemeWrapper.class, a, "mResources", null);
            a.setTheme((Resources.Theme) null);
            set(ContextThemeWrapper.class, a, "mInflater", null);
            set(Activity.class, a, "mApplication", g.app);
            set(Activity.class, a, "mComponent", me);
            a.setIntent(i);
            try {
                ActivityInfo ai = a.getPackageManager().getActivityInfo(asked, PackageManager.GET_META_DATA);
                ai.applicationInfo = g.info;
                set(Activity.class, a, "mActivityInfo", ai);
                if (ai.getThemeResource() != 0) a.setTheme(ai.getThemeResource());
            } catch (Throwable t) { Log.w(TAG, "activity: " + t); }
        }

        /** Hidden in the SDK, but the way every activity starts another one. */
        public ActivityResult execStartActivity(Context who, android.os.IBinder thread, android.os.IBinder token, Activity target, Intent i, int code, Bundle o) {
            try { Os.setenv("METULAS_GAME_OPENS", String.valueOf(android.os.SystemClock.uptimeMillis()), true); } catch (Throwable ignored) { }     // for the menu library
            try {
                java.lang.reflect.Method m = Instrumentation.class.getDeclaredMethod("execStartActivity", Context.class, android.os.IBinder.class, android.os.IBinder.class, Activity.class, Intent.class, int.class, Bundle.class);
                m.setAccessible(true);
                return (ActivityResult) m.invoke(before, own, thread, token, target, redirect(i), code, o);
            } catch (java.lang.reflect.InvocationTargetException e) { if (e.getCause() instanceof RuntimeException) throw (RuntimeException) e.getCause(); throw new RuntimeException(e.getCause()); }
            catch (ReflectiveOperationException e) { throw new RuntimeException(e); }
        }
    }

    /** Intents for later (alarms, notifications) carry the name of who made them. Android only takes the name that goes with this process: Metulas'. */
    private static void senders(final String own) {
        try {
            Object single = get(android.app.ActivityManager.class, null, "IActivityManagerSingleton");
            final Object am = Class.forName("android.util.Singleton").getMethod("get").invoke(single);
            set(Class.forName("android.util.Singleton"), single, "mInstance", java.lang.reflect.Proxy.newProxyInstance(GameHost.class.getClassLoader(), new Class<?>[]{Class.forName("android.app.IActivityManager")}, (p, m, a) -> {
                Game g = game;
                if (g != null && a != null && m.getName().startsWith("getIntentSender")) for (int i = 0; i < a.length; i++) {
                    if (g.pkg.equals(a[i])) a[i] = own;
                    else if (a[i] instanceof Intent[]) { Intent[] l = ((Intent[]) a[i]).clone(); for (int k = 0; k < l.length; k++) l[k] = redirect(l[k]); a[i] = l; }
                }
                try { return m.invoke(am, a); } catch (java.lang.reflect.InvocationTargetException e) { throw e.getCause(); }
            }));
        } catch (Throwable t) { Log.w(TAG, "senders: " + t); }
    }

    /** From HostStart: everything after this is the game's. */
    static void enter(Context c) {
        try {
            Object at = Class.forName("android.app.ActivityThread").getMethod("currentActivityThread").invoke(null);
            set(at.getClass(), at, "mInstrumentation", new Starter(c, (Instrumentation) get(at.getClass(), at, "mInstrumentation")));
        } catch (Throwable t) { Log.e(TAG, "no way in", t); }
        try { android.webkit.WebView.setDataDirectorySuffix("game"); } catch (Throwable t) { Log.w(TAG, "web folder: " + t); }     // two processes may not share one
        senders(c.getPackageName());
    }
}
