package com.stormwiwormpi.metulas;

import android.content.Context;
import android.content.pm.ApplicationInfo;
import android.content.pm.PackageInfo;

import org.json.JSONArray;
import org.json.JSONObject;

import java.io.File;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.util.ArrayList;
import java.util.List;
import java.util.concurrent.ConcurrentHashMap;
import java.util.zip.ZipFile;

/** Until v13 Metulas could build its menu into a game and kept the game's own files. This finds those games and gives the files back. */
final class Original {
    private static final ConcurrentHashMap<String, long[]> seen = new ConcurrentHashMap<>();       // package: last update, 1 when changed

    private Original() { }

    /** Does the installed game still have an old Metulas menu built in? */
    static boolean changed(Context c, String pkg) {
        try {
            PackageInfo pi = c.getPackageManager().getPackageInfo(pkg, 0);
            long[] was = seen.get(pkg);
            if (was != null && was[0] == pi.lastUpdateTime) return was[1] != 0;
            List<String> files = new ArrayList<>();
            ApplicationInfo ai = pi.applicationInfo;
            files.add(ai.sourceDir);
            if (ai.splitSourceDirs != null) files.addAll(java.util.Arrays.asList(ai.splitSourceDirs));
            boolean yes = false;
            for (String f : files) try (ZipFile z = new ZipFile(f)) { yes |= z.getEntry("assets/metulas_xr_patched.txt") != null; }
            seen.put(pkg, new long[]{pi.lastUpdateTime, yes ? 1 : 0});
            return yes;
        } catch (Throwable t) { return false; }
    }

    private static File list(Context c) { return new File(c.getFilesDir(), "plugins/plugins.json"); }
    private static JSONArray read(Context c) {
        try { return new JSONArray(new String(Files.readAllBytes(list(c).toPath()), StandardCharsets.UTF_8)); } catch (Throwable t) { return new JSONArray(); }
    }

    /** The game's own APKs as they were before, or null when they weren't kept. */
    static synchronized File[] files(Context c, String pkg) {
        JSONArray l = read(c);
        for (int i = 0; i < l.length(); i++) {
            JSONObject o = l.optJSONObject(i); JSONArray f = o == null ? null : o.optJSONArray("origApkPaths");
            if (f == null || f.length() == 0 || !pkg.equals(o.optString("pkg"))) continue;
            File[] out = new File[f.length()]; boolean all = true;
            for (int k = 0; k < out.length; k++) { out[k] = new File(f.optString(k)); all &= out[k].isFile(); }
            if (all) return out;
        }
        return null;
    }

    /** The original is back, or the game was installed anew: the kept files can go. A game that isn't installed right now keeps them. */
    static synchronized void tidy(Context c) {
        JSONArray l = read(c), left = new JSONArray();
        for (int i = 0; i < l.length(); i++) {
            JSONObject o = l.optJSONObject(i);
            if (o == null) continue;
            String pkg = o.optString("pkg");
            boolean here;
            try { c.getPackageManager().getPackageInfo(pkg, 0); here = true; } catch (Throwable t) { here = false; }
            if (here ? changed(c, pkg) : files(c, pkg) != null) { left.put(o); continue; }
            for (String k : new String[]{"apkPath", "iconPath"}) if (!o.optString(k).isEmpty()) new File(o.optString(k)).delete();
            for (String k : new String[]{"patchedApkPaths", "origApkPaths"}) { JSONArray f = o.optJSONArray(k); for (int n = 0; f != null && n < f.length(); n++) new File(f.optString(n)).delete(); }
        }
        if (left.length() != l.length()) try { Files.write(list(c).toPath(), left.toString().getBytes(StandardCharsets.UTF_8)); } catch (Throwable ignored) { }
    }
}
