package com.stormwiwormpi.metulas;

import android.graphics.Bitmap;
import android.graphics.BitmapFactory;

import org.json.JSONArray;
import org.json.JSONObject;

import java.io.ByteArrayOutputStream;
import java.io.InputStream;
import java.net.HttpURLConnection;
import java.net.URL;
import java.net.URLEncoder;
import java.util.ArrayList;
import java.util.Collections;
import java.util.HashMap;
import java.util.HashSet;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.Set;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;
import java.util.regex.Matcher;
import java.util.regex.Pattern;

/**
 * Live Steam Community, News, Reviews, Player Count, and Steam Workshop client.
 * Searches any Quest/Store game name against official Steam servers in the background
 * (zero login required) and streams real community posts, patch notes, reviews, and Workshop items.
 */
final class SteamCommunity {
    static final class NewsItem {
        String title, author, contents, url;
        long dateSec;
    }

    static final class ReviewItem {
        String text, playtime;
        boolean positive;
        int votesUp;
    }

    static final class WorkshopItem {
        String id, title, desc, previewUrl, pageUrl;
        volatile Bitmap thumb;
        volatile boolean thumbLoading;
    }

    static final class GameHub {
        final String queryName;
        volatile boolean loading = true;
        volatile boolean done = false;
        volatile int appId = 0;
        volatile String steamName = "";
        volatile int livePlayers = -1;
        volatile String reviewSummary = "";
        volatile int totalReviews = 0;
        final List<NewsItem> news = Collections.synchronizedList(new ArrayList<>());
        final List<ReviewItem> reviews = Collections.synchronizedList(new ArrayList<>());
        final List<WorkshopItem> workshop = Collections.synchronizedList(new ArrayList<>());

        GameHub(String q) { this.queryName = q; }
    }

    private static final ExecutorService POOL = Executors.newFixedThreadPool(3);
    private static final Map<String, GameHub> CACHE = new HashMap<>();
    private static final Set<String> SUBSCRIBED = Collections.synchronizedSet(new HashSet<>());
    private static final Pattern WS_ENTRY = Pattern.compile(
            "publishedfileid\\\\?\"\\s*:\\s*\\\\?\"(\\d+)\\\\?\".{0,900}?preview_url\\\\?\"\\s*:\\s*\\\\?\"([^\"\\\\]+?)\\\\?\".{0,260}?title\\\\?\"\\s*:\\s*\\\\?\"((?:[^\"\\\\]|\\\\.)*?)\\\\?\"(?:.{0,120}?short_description\\\\?\"\\s*:\\s*\\\\?\"((?:[^\"\\\\]|\\\\.)*?)\\\\?\")?",
            Pattern.DOTALL);

    static boolean isSubscribed(String id) { return id != null && SUBSCRIBED.contains(id); }

    static boolean toggleSubscribe(String id) {
        if (id == null) return false;
        if (SUBSCRIBED.contains(id)) { SUBSCRIBED.remove(id); return false; }
        SUBSCRIBED.add(id);
        return true;
    }

    static GameHub getOrFetch(String gameTitle, Runnable onUpdate) {
        if (gameTitle == null) return null;
        String key = gameTitle.trim().toLowerCase(Locale.ROOT);
        if (key.isEmpty()) return null;
        synchronized (CACHE) {
            GameHub existing = CACHE.get(key);
            if (existing != null) return existing;
            final GameHub hub = new GameHub(gameTitle.trim());
            CACHE.put(key, hub);
            POOL.execute(() -> fetchAll(hub, onUpdate));
            return hub;
        }
    }

    static void ensureThumb(final WorkshopItem item, final Runnable onUpdate) {
        if (item == null || item.thumb != null || item.thumbLoading || item.previewUrl == null || item.previewUrl.isEmpty()) return;
        item.thumbLoading = true;
        POOL.execute(() -> {
            try {
                byte[] bytes = httpBytes(item.previewUrl + "?imw=268&imh=151&ima=fit&impolicy=Letterbox", 8000);
                if (bytes != null && bytes.length > 64) {
                    BitmapFactory.Options o = new BitmapFactory.Options();
                    o.inPreferredConfig = Bitmap.Config.RGB_565;
                    Bitmap b = BitmapFactory.decodeByteArray(bytes, 0, bytes.length, o);
                    if (b != null) {
                        item.thumb = b;
                        if (onUpdate != null) onUpdate.run();
                    }
                }
            } catch (Throwable ignored) { }
        });
    }

    private static String cleanTitle(String raw) {
        String s = raw.replace("™", "").replace("®", "").replace("©", "")
                .replaceAll("\\s*\\([^)]*\\)", "")
                .replaceAll("(?i)\\s*[-–:]\\s*(quest|vr edition|nomad|standalone|demo|trial).*$", "")
                .trim();
        return s.isEmpty() ? raw.trim() : s;
    }

    private static void fetchAll(GameHub hub, Runnable onUpdate) {
        try {
            String cleaned = cleanTitle(hub.queryName);
            int id = searchSteamAppId(cleaned, hub);
            if (id <= 0 && cleaned.contains(":")) {
                id = searchSteamAppId(cleaned.substring(0, cleaned.indexOf(':')).trim(), hub);
            }
            if (id <= 0) {
                String[] words = cleaned.split("\\s+");
                if (words.length >= 2) {
                    id = searchSteamAppId(words[0] + " " + words[1], hub);
                }
            }
            hub.appId = id;
            if (onUpdate != null) onUpdate.run();
            if (id > 0) {
                fetchPlayers(hub);
                fetchNews(hub);
                if (onUpdate != null) onUpdate.run();
                fetchReviews(hub);
                if (onUpdate != null) onUpdate.run();
                fetchWorkshop(hub, onUpdate);
            }
        } catch (Throwable ignored) {
        } finally {
            hub.loading = false;
            hub.done = true;
            if (onUpdate != null) onUpdate.run();
        }
    }

    private static int searchSteamAppId(String term, GameHub hub) {
        try {
            String url = "https://store.steampowered.com/api/storesearch/?term=" + URLEncoder.encode(term, "UTF-8") + "&l=english&cc=US";
            String js = httpGet(url, 8000);
            if (js == null || js.isEmpty()) return 0;
            JSONObject root = new JSONObject(js);
            JSONArray items = root.optJSONArray("items");
            if (items == null || items.length() == 0) return 0;
            String want = term.toLowerCase(Locale.ROOT);
            JSONObject best = items.getJSONObject(0);
            for (int i = 0; i < Math.min(6, items.length()); i++) {
                JSONObject it = items.getJSONObject(i);
                String nm = it.optString("name", "").toLowerCase(Locale.ROOT);
                if (nm.equals(want) || nm.equals(want + " vr")) { best = it; break; }
            }
            hub.steamName = best.optString("name", term);
            return best.optInt("id", 0);
        } catch (Throwable t) {
            return 0;
        }
    }

    private static void fetchPlayers(GameHub hub) {
        try {
            String js = httpGet("https://api.steampowered.com/ISteamUserStats/GetNumberOfCurrentPlayers/v1/?appid=" + hub.appId, 6000);
            if (js == null) return;
            JSONObject resp = new JSONObject(js).optJSONObject("response");
            if (resp != null && resp.optInt("result", 0) == 1) {
                hub.livePlayers = resp.optInt("player_count", -1);
            }
        } catch (Throwable ignored) { }
    }

    private static void fetchNews(GameHub hub) {
        try {
            String js = httpGet("https://api.steampowered.com/ISteamNews/GetNewsForApp/v2/?appid=" + hub.appId + "&count=8&maxlength=240", 8000);
            if (js == null) return;
            JSONObject appnews = new JSONObject(js).optJSONObject("appnews");
            if (appnews == null) return;
            JSONArray arr = appnews.optJSONArray("newsitems");
            if (arr == null) return;
            for (int i = 0; i < arr.length(); i++) {
                JSONObject o = arr.getJSONObject(i);
                NewsItem n = new NewsItem();
                n.title = stripMarkup(o.optString("title", "Announcement"));
                n.author = o.optString("author", "Steam");
                if (n.author.isEmpty()) n.author = o.optString("feedlabel", "Steam News");
                n.contents = stripMarkup(o.optString("contents", ""));
                n.url = o.optString("url", "https://steamcommunity.com/app/" + hub.appId);
                n.dateSec = o.optLong("date", 0L);
                hub.news.add(n);
            }
        } catch (Throwable ignored) { }
    }

    private static void fetchReviews(GameHub hub) {
        try {
            String js = httpGet("https://store.steampowered.com/appreviews/" + hub.appId + "?json=1&filter=all&language=english&num_per_page=8", 8000);
            if (js == null) return;
            JSONObject root = new JSONObject(js);
            JSONObject qs = root.optJSONObject("query_summary");
            if (qs != null) {
                hub.reviewSummary = qs.optString("review_score_desc", "");
                hub.totalReviews = qs.optInt("total_reviews", 0);
            }
            JSONArray arr = root.optJSONArray("reviews");
            if (arr == null) return;
            for (int i = 0; i < arr.length(); i++) {
                JSONObject o = arr.getJSONObject(i);
                ReviewItem r = new ReviewItem();
                r.positive = o.optBoolean("voted_up", true);
                r.votesUp = o.optInt("votes_up", 0);
                String txt = stripMarkup(o.optString("review", "")).trim();
                if (txt.length() > 220) txt = txt.substring(0, 217) + "…";
                r.text = txt;
                JSONObject au = o.optJSONObject("author");
                int mins = au != null ? au.optInt("playtime_forever", 0) : 0;
                r.playtime = String.format(Locale.US, "%.1f hrs on record", mins / 60.0);
                if (!r.text.isEmpty()) hub.reviews.add(r);
            }
        } catch (Throwable ignored) { }
    }

    private static void fetchWorkshop(GameHub hub, Runnable onUpdate) {
        try {
            String html = httpGet("https://steamcommunity.com/workshop/browse/?appid=" + hub.appId + "&browsesort=trend&section=readytouseitems&p=1", 10000);
            if (html == null || html.isEmpty()) return;
            Matcher m = WS_ENTRY.matcher(html);
            Set<String> seen = new HashSet<>();
            while (m.find() && hub.workshop.size() < 12) {
                String id = m.group(1);
                if (id == null || !seen.add(id)) continue;
                WorkshopItem w = new WorkshopItem();
                w.id = id;
                w.previewUrl = unescapeJson(m.group(2));
                w.title = unescapeJson(m.group(3));
                w.desc = m.group(4) != null ? stripMarkup(unescapeJson(m.group(4))) : "";
                if (w.desc.length() > 110) w.desc = w.desc.substring(0, 107) + "…";
                w.pageUrl = "https://steamcommunity.com/sharedfiles/filedetails/?id=" + id;
                if (w.title != null && !w.title.isEmpty()) {
                    hub.workshop.add(w);
                    if (hub.workshop.size() <= 6) ensureThumb(w, onUpdate);
                }
            }
        } catch (Throwable ignored) { }
    }

    private static String unescapeJson(String s) {
        if (s == null) return "";
        return s.replace("\\/", "/").replace("\\\"", "\"").replace("\\\\", "\\")
                .replace("\\n", " ").replace("\\r", " ").replace("\\t", " ").trim();
    }

    private static String stripMarkup(String s) {
        if (s == null) return "";
        return s.replaceAll("<[^>]+>", " ")
                .replaceAll("\\[/?[a-zA-Z0-9=*#_/\\-]+\\]", "")
                .replace("&amp;", "&").replace("&quot;", "\"").replace("&#39;", "'")
                .replace("&lt;", "<").replace("&gt;", ">")
                .replaceAll("\\s+", " ").trim();
    }

    private static String httpGet(String urlStr, int timeoutMs) {
        byte[] b = httpBytes(urlStr, timeoutMs);
        if (b == null) return null;
        try { return new String(b, "UTF-8"); } catch (Throwable t) { return null; }
    }

    private static byte[] httpBytes(String urlStr, int timeoutMs) {
        HttpURLConnection c = null;
        try {
            c = (HttpURLConnection) new URL(urlStr).openConnection();
            c.setConnectTimeout(timeoutMs);
            c.setReadTimeout(timeoutMs);
            c.setRequestProperty("User-Agent", "Mozilla/5.0 (Linux; Android 12) AppleWebKit/537.36 Chrome/120.0 Mobile Safari/537.36");
            c.setRequestProperty("Accept-Language", "en-US,en;q=0.9");
            if (c.getResponseCode() != 200) return null;
            InputStream in = c.getInputStream();
            ByteArrayOutputStream bos = new ByteArrayOutputStream();
            byte[] buf = new byte[8192];
            int n;
            while ((n = in.read(buf)) > 0) {
                bos.write(buf, 0, n);
                if (bos.size() > 650_000) break;
            }
            in.close();
            return bos.toByteArray();
        } catch (Throwable t) {
            return null;
        } finally {
            if (c != null) try { c.disconnect(); } catch (Throwable ignored) { }
        }
    }
}
