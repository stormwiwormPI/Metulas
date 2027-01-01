package com.stormwiwormpi.metulas;

import android.graphics.Bitmap;
import android.graphics.BitmapFactory;

import org.json.JSONArray;
import org.json.JSONObject;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.net.HttpURLConnection;
import java.net.URL;
import java.net.URLEncoder;
import java.util.ArrayList;
import java.util.Collections;
import java.util.HashMap;
import java.util.HashSet;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.Set;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;
import java.util.regex.Matcher;
import java.util.regex.Pattern;

/**
 * Real Steam library artwork and announcements for the SteamVR menu.
 * Only an exact title match counts, so an app never gets another game's cover; without a match the
 * caller draws the app's own icon. Everything is cached on disk.
 */
final class SteamArt {
    static final int HEADER = 0, CAPSULE = 1, HERO = 2;
    private static final String[] FILES = {"header.jpg", "library_600x900.jpg", "library_hero.jpg"};
    private static final int[] MAX_W = {460, 400, 1000};
    private static final String CDN = "https://cdn.cloudflare.steamstatic.com/steam/apps/";
    static final int STEAMVR_APPID = 250820;

    static final class Post {
        String game, title, kicker, summary = "";
        long dateSec;
        int appId;
        String imageUrl;
    }

    private static final ExecutorService POOL = Executors.newFixedThreadPool(3);
    private static final Map<String, Integer> IDS = new HashMap<>();           // title -> app id, 0 = not on Steam
    private static final Set<String> BUSY = Collections.synchronizedSet(new HashSet<>());
    private static final Set<String> FAILED = Collections.synchronizedSet(new HashSet<>());
    private static final Map<String, Bitmap> MEM = new LinkedHashMap<String, Bitmap>(48, 0.75f, true) {
        @Override protected boolean removeEldestEntry(Map.Entry<String, Bitmap> e) { return size() > 40; }
    };
    private static final Pattern CLAN_IMG = Pattern.compile("\\{STEAM_CLAN_IMAGE\\}(/[^\\s\\[\\]\"'<>]+\\.(?:png|jpg|jpeg))", Pattern.CASE_INSENSITIVE);
    private static volatile List<Post> posts = Collections.emptyList();
    private static volatile boolean postsBusy;
    private static volatile long postsAt;
    private static volatile String postsKey = "";
    private static File dir;

    private SteamArt() { }

    static synchronized void init(File cacheDir) {
        if (dir != null) return;
        dir = new File(cacheDir, "steam_art");
        dir.mkdirs();
    }

    static String norm(String s) {
        return s == null ? "" : s.toLowerCase(Locale.ROOT).replaceAll("[™®©]", "").replaceAll("\\s*\\([^)]*\\)", "")
                .replaceAll("[^\\p{L}\\p{N}]+", " ").trim();
    }

    /** Known app id, or -1 while it is being looked up, or 0 when the title is not on Steam. */
    static int appId(String title, Runnable onUpdate) {
        final String key = norm(title);
        if (key.length() < 2 || dir == null) return 0;
        synchronized (IDS) { Integer v = IDS.get(key); if (v != null) return v; }
        if (BUSY.add("id:" + key)) POOL.execute(() -> {
            try {
                Integer id = findId(title, key);
                if (id == null) return;                      // offline: ask again later
                synchronized (IDS) { IDS.put(key, id); }
                if (onUpdate != null) onUpdate.run();
            } finally {
                if (IDS.containsKey(key)) BUSY.remove("id:" + key);
                else retryLater("id:" + key);
            }
        });
        return -1;
    }

    private static Integer findId(String title, String key) {
        File f = new File(dir, Integer.toHexString(key.hashCode()) + "_" + key.length() + ".id");
        byte[] c = read(f);
        if (c != null) try {
            int v = Integer.parseInt(new String(c, "UTF-8").trim());
            if (v > 0 || System.currentTimeMillis() - f.lastModified() < 7L * 86_400_000L) return v;
        } catch (Exception ignored) { }
        try {
            byte[] raw = http("https://store.steampowered.com/api/storesearch/?l=english&cc=US&term=" + URLEncoder.encode(key, "UTF-8"));
            if (raw == null) return null;
            JSONArray items = new JSONObject(new String(raw, "UTF-8")).optJSONArray("items");
            int id = 0;
            for (int i = 0; items != null && i < items.length() && id == 0; i++) {
                String n = norm(items.getJSONObject(i).optString("name", ""));
                if (n.equals(key) || n.equals(key + " vr") || (n + " vr").equals(key)) id = items.getJSONObject(i).optInt("id", 0);
            }
            write(f, String.valueOf(id).getBytes("UTF-8"));
            return id;
        } catch (Exception e) {
            return null;
        }
    }

    /** Library artwork for a title, or null while loading / when there is none. */
    static Bitmap get(String title, int kind, Runnable onUpdate) {
        int id = appId(title, onUpdate);
        return id > 0 ? byId(id, kind, onUpdate) : null;
    }

    static Bitmap byId(int id, int kind, Runnable onUpdate) {
        return image(id + "_" + FILES[kind], CDN + id + "/" + FILES[kind], MAX_W[kind], onUpdate);
    }

    static Bitmap postImage(Post p, Runnable onUpdate) {
        Bitmap b = p.imageUrl == null ? null
                : image("post_" + Integer.toHexString(p.imageUrl.hashCode()) + ".img", p.imageUrl, 460, onUpdate);
        return b != null ? b : byId(p.appId, HEADER, onUpdate);
    }

    private static Bitmap image(String name, String url, int maxW, Runnable onUpdate) {
        synchronized (MEM) { Bitmap b = MEM.get(name); if (b != null) return b; }
        if (dir == null || FAILED.contains(name) || !BUSY.add(name)) return null;
        POOL.execute(() -> {
            boolean ok = false;
            try {
                File f = new File(dir, name);
                byte[] raw = read(f);
                if (raw == null) { raw = http(url); if (raw != null) write(f, raw); }
                Bitmap b = raw == null ? null : decode(raw, maxW);
                if (b != null) {
                    synchronized (MEM) { MEM.put(name, b); }
                    ok = true;
                    if (onUpdate != null) onUpdate.run();
                }
            } catch (Throwable ignored) {
            } finally {
                if (ok) BUSY.remove(name);
                else { FAILED.add(name); BUSY.remove(name); }
            }
        });
        return null;
    }

    private static void retryLater(final String key) {
        POOL.execute(() -> {
            try { Thread.sleep(4000); } catch (InterruptedException ignored) { }
            BUSY.remove(key);
        });
    }

    /** Newest announcements for the given installed games plus SteamVR itself, newest first. */
    static List<Post> news(final List<String> titles, final Runnable onUpdate) {
        final String key = titles.toString();
        long age = System.currentTimeMillis() - postsAt;
        if (dir != null && !postsBusy && (age > 1_800_000L || (!key.equals(postsKey) && age > 5_000L))) {
            postsBusy = true;
            postsAt = System.currentTimeMillis();
            postsKey = key;
            POOL.execute(() -> {
                try {
                    ArrayList<Post> out = new ArrayList<>();
                    fetchPosts(STEAMVR_APPID, "SteamVR", 4, out);
                    for (String t : titles) {
                        String k = norm(t);
                        if (k.length() < 2) continue;
                        Integer id;
                        synchronized (IDS) { id = IDS.get(k); }
                        if (id == null) id = findId(t, k);
                        if (id != null && id > 0) fetchPosts(id, t, 2, out);
                    }
                    Collections.sort(out, (a, b) -> Long.compare(b.dateSec, a.dateSec));
                    if (!out.isEmpty()) posts = out;
                    else postsAt = System.currentTimeMillis() - 1_800_000L + 30_000L;   // offline: retry in 30 s
                    if (onUpdate != null) onUpdate.run();
                } catch (Throwable ignored) {
                } finally {
                    postsBusy = false;
                }
            });
        }
        return posts;
    }

    static boolean newsLoading() { return postsBusy; }

    private static void fetchPosts(int id, String game, int max, List<Post> out) {
        try {
            byte[] raw = http("https://api.steampowered.com/ISteamNews/GetNewsForApp/v2/?feeds=steam_community_announcements&count=" + max + "&appid=" + id);
            if (raw == null) return;
            JSONObject root = new JSONObject(new String(raw, "UTF-8")).optJSONObject("appnews");
            JSONArray arr = root == null ? null : root.optJSONArray("newsitems");
            for (int i = 0; arr != null && i < arr.length(); i++) {
                JSONObject o = arr.getJSONObject(i);
                Post p = new Post();
                p.game = game;
                p.appId = id;
                p.title = o.optString("title", "").replace("&amp;", "&").replace("&quot;", "\"").replace("&#39;", "'").trim();
                p.dateSec = o.optLong("date", 0L);
                JSONArray tags = o.optJSONArray("tags");
                p.kicker = tags != null && tags.toString().contains("patchnotes") ? "REGULAR UPDATE" : "NEWS";
                p.summary = o.optString("contents", "").replaceAll("\\{STEAM_CLAN_IMAGE\\}\\S*", " ").replaceAll("https?://\\S+", " ")
                        .replaceAll("\\[/?[^\\]]*\\]", " ").replaceAll("<[^>]*>", " ").replace("&amp;", "&").replace("&quot;", "\"").replace("&#39;", "'").replaceAll("\\s+", " ").trim();
                if (p.summary.length() > 320) p.summary = p.summary.substring(0, 320);
                Matcher m = CLAN_IMG.matcher(o.optString("contents", ""));
                if (m.find()) p.imageUrl = "https://clan.cloudflare.steamstatic.com/images" + m.group(1);
                if (!p.title.isEmpty() && p.dateSec > 0) out.add(p);
            }
        } catch (Exception ignored) { }
    }

    private static Bitmap decode(byte[] raw, int maxW) {
        BitmapFactory.Options o = new BitmapFactory.Options();
        o.inJustDecodeBounds = true;
        BitmapFactory.decodeByteArray(raw, 0, raw.length, o);
        if (o.outWidth <= 0) return null;
        o.inJustDecodeBounds = false;
        o.inSampleSize = 1;
        while (o.outWidth / (o.inSampleSize * 2) >= maxW) o.inSampleSize *= 2;
        o.inPreferredConfig = Bitmap.Config.RGB_565;
        return BitmapFactory.decodeByteArray(raw, 0, raw.length, o);
    }

    private static byte[] read(File f) {
        if (!f.isFile() || f.length() == 0) return null;
        try (InputStream in = new FileInputStream(f)) { return all(in, 6_000_000); } catch (Exception e) { return null; }
    }

    private static void write(File f, byte[] b) {
        File t = new File(f.getPath() + "." + Thread.currentThread().getId() + ".tmp");
        try (FileOutputStream o = new FileOutputStream(t)) { o.write(b); } catch (Exception e) { t.delete(); return; }
        if (!t.renameTo(f)) t.delete();
    }

    private static byte[] all(InputStream in, int cap) throws java.io.IOException {
        ByteArrayOutputStream o = new ByteArrayOutputStream();
        byte[] buf = new byte[16384];
        int n;
        while ((n = in.read(buf)) > 0) { o.write(buf, 0, n); if (o.size() > cap) return null; }
        return o.toByteArray();
    }

    private static byte[] http(String url) {
        HttpURLConnection c = null;
        try {
            c = (HttpURLConnection) new URL(url).openConnection();
            c.setConnectTimeout(8000);
            c.setReadTimeout(8000);
            if (c.getResponseCode() != 200) return null;
            try (InputStream in = c.getInputStream()) { return all(in, 6_000_000); }
        } catch (Exception e) {
            return null;
        } finally {
            if (c != null) c.disconnect();
        }
    }
}
