package com.stormwiwormpi.metulas;

import android.app.Activity;
import android.content.Context;
import android.content.Intent;
import android.content.pm.ApplicationInfo;
import android.os.Build;

import java.io.File;
import java.util.Enumeration;
import java.util.zip.ZipEntry;
import java.util.zip.ZipFile;

/**
 * VR games on a phone, and on a headset those that have the OpenXR loader inside a library of their own. A game with the standard OpenXR loader asks Android which library is this device's "headset", through a content provider. In the process
 * of a game that runs inside Metulas (GameHost) that question stays in the process and comes here: the answer is libmetulas_menu.so (made by
 * phone_vr/build.py), the menu that opens over the game, and behind it libmetulas_xr.so, which puts the game's picture, a head and two controllers on the phone.
 * It isn't in the manifest: Horizon OS has an app of its own with that name, and a headset refuses to install a second one.
 */
public final class PhoneVr extends android.content.ContentProvider {          // public: Android creates it
    /** True on a phone or tablet, never on a headset. */
    static boolean phone(Context c) { return c instanceof MainActivity && ((MainActivity) c).phoneMode; }

    /** The same from anywhere, as Metulas found it at its last start. */
    static boolean onPhone(Context c) { return prefs(c).getBoolean("vr_phone", false); }
    private static android.content.SharedPreferences prefs(Context c) { return c.getSharedPreferences("v40shell", Context.MODE_PRIVATE); }

    /** Metulas has found out what it runs on. */
    static void note(Context c, boolean phone) { prefs(c).edit().putBoolean("vr_phone", phone).apply(); }

    /** In the process of a game: from now on questions for the headset come here. */
    static void answer(Context own) throws Exception {
        android.content.pm.ProviderInfo p = new android.content.pm.ProviderInfo();
        p.name = PhoneVr.class.getName(); p.packageName = own.getPackageName(); p.applicationInfo = own.getApplicationInfo(); p.processName = p.applicationInfo.processName;
        p.authority = "org.khronos.openxr.runtime_broker;org.khronos.openxr.system_runtime_broker"; p.enabled = p.grantUriPermissions = true;
        Object at = Class.forName("android.app.ActivityThread").getMethod("currentActivityThread").invoke(null);
        for (java.lang.reflect.Method m : at.getClass().getDeclaredMethods()) if (m.getName().equals("installProvider") && m.getParameterTypes().length == 6) {
            m.setAccessible(true);
            m.invoke(at, own, null, p, false, true, true);
            return;
        }
        java.lang.reflect.Method m = at.getClass().getDeclaredMethod("installContentProviders", Context.class, java.util.List.class);
        m.setAccessible(true);
        m.invoke(at, own, new java.util.ArrayList<>(java.util.Collections.singletonList(p)));
    }

    @Override public boolean onCreate() { return true; }

    @Override public android.database.Cursor query(android.net.Uri uri, String[] what, String where, String[] args, String order) {
        java.util.List<String> s = uri.getPathSegments();           // openxr/1/abi/arm64-v8a/runtimes/active
        if (s.size() < 6 || !s.get(0).equals("openxr") || !s.get(1).equals("1") || !s.get(3).equals("arm64-v8a")) return null;
        // On a headset most games have the menu as their loader already (GameHost). A game with the loader inside a library of its own (YouTube) gets it here, in front of Meta's VR system.
        if (android.system.Os.getenv("METULAS_GAME_XR") != null ? android.system.Os.getenv("METULAS_GAME_ASKS") != null : !onPhone(getContext())) return null;
        if (!s.get(5).equals("active")) return new android.database.MatrixCursor(new String[]{"function_name", "symbol_name"});
        ApplicationInfo a = getContext().getApplicationInfo();
        String dir = new File(a.nativeLibraryDir, LIB).isFile() ? a.nativeLibraryDir : a.sourceDir + "!/lib/arm64-v8a";
        android.database.MatrixCursor c = new android.database.MatrixCursor(new String[]{"package_name", "native_lib_dir", "so_filename", "has_functions"});
        c.addRow(new Object[]{a.packageName, dir, LIB, 0});
        return c;
    }
    private static final String LIB = "libmetulas_menu.so";           // the menu over the game (cpp/xr_shim.cpp); it passes everything on to libmetulas_xr.so
    @Override public String getType(android.net.Uri u) { return null; }
    @Override public android.net.Uri insert(android.net.Uri u, android.content.ContentValues v) { return null; }
    @Override public int delete(android.net.Uri u, String w, String[] a) { return 0; }
    @Override public int update(android.net.Uri u, android.content.ContentValues v, String w, String[] a) { return 0; }

    private static java.util.List<String> files(Context c, String pkg) throws android.content.pm.PackageManager.NameNotFoundException {
        ApplicationInfo ai = c.getPackageManager().getApplicationInfo(pkg, 0);
        java.util.ArrayList<String> files = new java.util.ArrayList<>();
        files.add(ai.sourceDir);
        if (ai.splitSourceDirs != null) java.util.Collections.addAll(files, ai.splitSourceDirs);
        return files;
    }

    /** Why this game cannot run on a phone, or null when it can be tried. */
    static String unfit(Context c, String pkg) {
        boolean arm64 = false, arm32 = false, xr = false, old = false;
        try {
            for (String s : files(c, pkg)) try (ZipFile z = new ZipFile(s)) {
                for (Enumeration<? extends ZipEntry> e = z.entries(); e.hasMoreElements(); ) {
                    String n = e.nextElement().getName();
                    if (!n.startsWith("lib/") || !n.endsWith(".so")) continue;
                    if (n.startsWith("lib/armeabi")) arm32 = true;
                    if (!n.startsWith("lib/arm64-v8a/")) continue;
                    arm64 = true;
                    if (n.contains("openxr")) xr = true;
                    if (n.endsWith("/libvrapi.so")) old = true;
                }
            }
        } catch (Throwable t) { return null; }
        if (arm32 && !arm64) return " is a 32-bit game. Those can't run on a phone yet.";
        if (old && !xr) return " uses Meta's old VR system from before 2022. That can't run on a phone yet.";
        return null;
    }

    /** What the game's screen should be like: the same way of looking and the same lenses as in Metulas. */
    static void dress(Activity act, Intent i) {
        if (!(act instanceof MainActivity)) return;
        MainActivity a = (MainActivity) act;
        i.putExtra("metulas.gyro", a.gyroOn).putExtra("metulas.viewer", a.vrBoxOn).putExtra("metulas.pads", a.ctrlUiOn || a.camHandsOn)
                .putExtra("metulas.lens", new float[]{a.vrBoxIpdMm, a.vrBoxDistort, a.vrBoxDistort2, a.vrBoxLensScale, a.vrBoxVertShift, a.vrBoxLensShape, a.vrBoxEyeFov});
    }
}
