package com.stormwiwormpi.metulas;

import android.content.Context;
import android.content.SharedPreferences;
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
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.Collections;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Locale;
import java.util.concurrent.ConcurrentHashMap;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;

/**
 * Live Quest Store client backed by SideQuest servers (https://api.sidequestvr.com/v2/)
 * with persistent disk catalog & banner caching, live search, wishlist, and background APK downloads.
 */
final class Store {
    static final String API = "https://api.sidequestvr.com/v2";

    static final String[] FILTER_NAMES = {"Genre", "Rating", "Play Mode", "Player Mode", "Deals & Sales"};
    static final String[] FILTER_GENRES = {"All", "Action", "Adventure", "Arcade", "Shooter", "Simulation", "Puzzle", "Rhythm", "Social", "Sports", "Survival", "Media", "Utilities"};
    static final String[] FILTER_RATINGS = {"All", "Top Rated", "Most Downloaded", "Direct APK"};
    static final String[] FILTER_PLAY = {"All", "Sitting", "Standing", "Roomscale"};
    static final String[] FILTER_PLAYERS = {"All", "Single User", "Multiplayer", "Co-op"};
    static final String[] FILTER_DEALS = {"All", "Direct Install", "Free", "External Link"};

    interface ApkInstallCallback {
        void onDownloaded(Item it, File apkFile);
        void onExternal(Item it, String url);
        void onError(Item it, String msg);
    }

    static final class Item {
        String id, name, pkg, publisher, priceFormatted, desc, releaseDate, sizeFormatted, imageUrl, category, comfort;
        String apkUrl, webUrl, versionName;
        double priceNum;
        float rating;
        int downloads;
        boolean onSale, hasTrial, appLab, multiplayer, coop, sitting, standing, roomscale, hasDirectApk, detailsLoaded;
        volatile boolean downloading;
        volatile int downloadProgress; // 0..100
        volatile String statusMsg;
        volatile Downloads.Job job;
        final ArrayList<String> genres = new ArrayList<>();
        final ArrayList<String> screenshotUrls = new ArrayList<>();
        volatile Bitmap banner;

        String subtitle() {
            String g = genres.isEmpty() ? "" : genres.get(0);
            return g.isEmpty() ? category : (category + " | " + g);
        }

        String priceTag() {
            if (downloading) return downloadProgress + "%";
            if (priceNum <= 0.001) return "Free";
            return (priceFormatted != null && !priceFormatted.isEmpty() && !priceFormatted.equals("0.00") && !priceFormatted.equals("€0.00") && !priceFormatted.equals("$0.00"))
                    ? priceFormatted : String.format(Locale.US, "$%.2f", priceNum);
        }

        String playModesLabel() {
            StringBuilder sb = new StringBuilder();
            if (sitting) sb.append("Sitting");
            if (standing) { if (sb.length() > 0) sb.append(", "); sb.append("Standing"); }
            if (roomscale) { if (sb.length() > 0) sb.append(", "); sb.append("Roomscale"); }
            return sb.length() == 0 ? "Sitting, Standing" : sb.toString();
        }

        String playerModesLabel() {
            if (multiplayer && coop) return "Single User, Multiplayer, Co-op";
            if (multiplayer) return "Single User, Multiplayer";
            return "Single User";
        }
    }

    private final Context ctx;
    private final SharedPreferences prefs;
    private final Runnable onChanged;
    private final File cacheDir;
    private final File apkDir;
    private final ExecutorService netPool = Executors.newFixedThreadPool(4);
    /** Pictures: what was asked for last (what is on screen now) comes first. */
    private final ExecutorService imgPool = new java.util.concurrent.ThreadPoolExecutor(4, 4, 0, java.util.concurrent.TimeUnit.SECONDS, new java.util.concurrent.LinkedBlockingDeque<Runnable>() {
        @Override public boolean offer(Runnable r) { return super.offerFirst(r); }
    });
    private final ExecutorService prePool = Executors.newFixedThreadPool(2);

    final ConcurrentHashMap<String, Item> byId = new ConcurrentHashMap<>();
    private final LinkedHashMap<String, Bitmap> bannersLru = new LinkedHashMap<String, Bitmap>(48, 0.75f, true) {
        @Override protected boolean removeEldestEntry(java.util.Map.Entry<String, Bitmap> eldest) {
            if (size() <= 40) return false;
            Item it = byId.get(eldest.getKey());
            if (it != null) it.banner = null;           // comes back from the disk when it is drawn again
            return true;
        }
    };
    private final java.util.Set<String> imgFetching = Collections.newSetFromMap(new ConcurrentHashMap<>());
    private final LinkedHashMap<String, Item> wishlist = new LinkedHashMap<>();

    volatile List<Item> catalog = Collections.emptyList();
    volatile List<Item> itchCatalog = Collections.emptyList();
    volatile List<Item> searchResults = Collections.emptyList();
    volatile List<Item> itchSearchResults = Collections.emptyList();
    volatile boolean loadingCatalog = false;
    volatile boolean loadingItch = false;
    volatile boolean loadingMore = false;
    volatile boolean loadingMoreItch = false;
    volatile boolean hasMoreCatalog = true;
    volatile boolean hasMoreItch = true;
    private volatile int catalogSkip = 64;
    private volatile int itchPage = 1;
    volatile boolean searching = false;
    volatile boolean searchingItch = false;
    volatile String lastSearchQuery = "";
    volatile String lastItchSearchQuery = "";
    private volatile boolean catalogStarted = false;
    private volatile boolean itchStarted = false;

    Store(Context ctx, SharedPreferences prefs, Runnable onChanged) {
        this.ctx = ctx.getApplicationContext();
        this.prefs = prefs;
        this.onChanged = onChanged;
        this.cacheDir = new File(this.ctx.getFilesDir(), "store_sq_cache");
        this.cacheDir.mkdirs();
        File ext = this.ctx.getExternalFilesDir("apks");
        this.apkDir = ext != null ? ext : new File(this.ctx.getFilesDir(), "apks");
        this.apkDir.mkdirs();
        loadCacheAndWishlist();
    }

    void ensureLoaded() {
        if (!catalogStarted) {
            catalogStarted = true;
            refreshCatalog();
        }
        ensureItchLoaded();
    }

    void ensureItchLoaded() {
        if (itchStarted) return;
        itchStarted = true;
        refreshItchCatalog();
    }

    void refreshItchCatalog() {
        loadingItch = true;
        onChanged.run();
        new Thread(() -> {
            LinkedHashMap<String, Item> ordered = new LinkedHashMap<>();
            String[] feeds = {
                    "https://itch.io/games/platform-android/tag-oculus-quest.xml",
                    "https://itch.io/games/platform-android/tag-virtual-reality.xml",
                    "https://itch.io/games/platform-web/tag-vr.xml"
            };
            for (String url : feeds) {
                String xml = httpGetString(url);
                if (xml == null || xml.isEmpty()) continue;
                int before = ordered.size();
                try {
                    parseItchRss(xml, ordered);
                } catch (Throwable ignored) { }
                if (ordered.size() == before) continue;
                itchCatalog = new ArrayList<>(ordered.values());
                for (Item it : itchCatalog) {
                    byId.put(it.id, it);
                    prefetch(it);
                }
                onChanged.run();
            }
            loadingItch = false;
            itchPage = 1;
            hasMoreItch = true;
            onChanged.run();
        }, "metulas-itch-cat").start();
    }

    void loadMoreItch() {
        if (loadingItch || loadingMoreItch || !hasMoreItch || itchPage >= 12) return;
        loadingMoreItch = true;
        onChanged.run();
        final int nextPage = ++itchPage;
        new Thread(() -> {
            LinkedHashMap<String, Item> merged = new LinkedHashMap<>();
            for (Item it : itchCatalog) merged.put(it.id, it);
            int before = merged.size();
            String[] feeds = {
                    "https://itch.io/games/platform-android/tag-oculus-quest.xml?page=" + nextPage,
                    "https://itch.io/games/platform-android/tag-virtual-reality.xml?page=" + nextPage,
                    "https://itch.io/games/platform-web/tag-vr.xml?page=" + nextPage
            };
            for (String url : feeds) {
                String xml = httpGetString(url);
                if (xml == null || xml.isEmpty()) continue;
                try { parseItchRss(xml, merged); } catch (Throwable ignored) { }
            }
            if (merged.size() > before) {
                itchCatalog = new ArrayList<>(merged.values());
                for (Item it : itchCatalog) {
                    byId.put(it.id, it);
                    if (it.banner == null) prefetch(it);
                }
            } else {
                hasMoreItch = false;
            }
            loadingMoreItch = false;
            onChanged.run();
        }, "metulas-itch-more").start();
    }

    void loadMoreCatalog() {
        if (loadingCatalog || loadingMore || !hasMoreCatalog || catalogSkip > 900) return;
        loadingMore = true;
        onChanged.run();
        final int skip = catalogSkip;
        catalogSkip += 36;
        new Thread(() -> {
            LinkedHashMap<String, Item> merged = new LinkedHashMap<>();
            for (Item it : catalog) merged.put(it.id, it);
            int before = merged.size();
            String[] feeds = {
                    API + "/apps?limit=36&skip=" + skip + "&has_apk=true&sortOn=downloads&descending=true",
                    API + "/apps?limit=24&skip=" + skip + "&has_apk=true&sortOn=hot_sort_rating&descending=true"
            };
            for (String url : feeds) {
                String body = httpGetString(url);
                if (body != null && body.startsWith("[")) {
                    try {
                        JSONArray arr = new JSONArray(body);
                        for (int i = 0; i < arr.length(); i++) {
                            Item it = parseListJson(arr.optJSONObject(i), "Games");
                            if (it != null && !merged.containsKey(it.id)) merged.put(it.id, it);
                        }
                    } catch (Throwable ignored) { }
                }
            }
            if (merged.size() > before) {
                catalog = new ArrayList<>(merged.values());
                for (Item it : catalog) {
                    byId.put(it.id, it);
                    if (it.banner == null) prefetch(it);
                }
            } else {
                hasMoreCatalog = false;
            }
            loadingMore = false;
            onChanged.run();
        }, "metulas-cat-more").start();
    }

    private void parseItchRss(String xml, LinkedHashMap<String, Item> out) throws Exception {
        org.xmlpull.v1.XmlPullParser p = android.util.Xml.newPullParser();
        p.setInput(new java.io.StringReader(xml));
        boolean inItem = false;
        String tag = null;
        String title = "", plainTitle = "", link = "", imageUrl = "", price = "", desc = "", pubDate = "";
        int ev = p.getEventType();
        while (ev != org.xmlpull.v1.XmlPullParser.END_DOCUMENT) {
            if (ev == org.xmlpull.v1.XmlPullParser.START_TAG) {
                tag = p.getName();
                if ("item".equalsIgnoreCase(tag)) {
                    inItem = true;
                    title = plainTitle = link = imageUrl = price = desc = pubDate = "";
                }
            } else if (ev == org.xmlpull.v1.XmlPullParser.TEXT && inItem && tag != null) {
                String txt = p.getText();
                if (txt != null) {
                    if ("title".equalsIgnoreCase(tag)) title += txt;
                    else if ("plainTitle".equalsIgnoreCase(tag)) plainTitle += txt;
                    else if ("link".equalsIgnoreCase(tag)) link += txt;
                    else if ("imageurl".equalsIgnoreCase(tag)) imageUrl += txt;
                    else if ("price".equalsIgnoreCase(tag)) price += txt;
                    else if ("description".equalsIgnoreCase(tag)) desc += txt;
                    else if ("pubDate".equalsIgnoreCase(tag)) pubDate += txt;
                }
            } else if (ev == org.xmlpull.v1.XmlPullParser.END_TAG) {
                String endTag = p.getName();
                if ("item".equalsIgnoreCase(endTag) && inItem) {
                    inItem = false;
                    String cleanLink = link.trim();
                    String name = plainTitle.trim().isEmpty() ? title.replaceAll("\\s*\\[[^\\]]*\\]", "").trim() : plainTitle.trim();
                    if (!cleanLink.isEmpty() && !name.isEmpty()) {
                        String id = "itch_" + Integer.toHexString(cleanLink.hashCode());
                        if (!out.containsKey(id)) {
                            Item it = new Item();
                            it.id = id;
                            it.name = name;
                            it.category = "itch.io";
                            it.webUrl = cleanLink;
                            it.imageUrl = imageUrl.trim();
                            if (it.imageUrl.isEmpty()) {
                                java.util.regex.Matcher im = java.util.regex.Pattern.compile("src=\"(https://img\\.itch\\.zone/[^\"]+)\"").matcher(desc);
                                if (im.find()) it.imageUrl = im.group(1);
                            }
                            // Extract developer from https://<dev>.itch.io/...
                            java.util.regex.Matcher dm = java.util.regex.Pattern.compile("https?://([^./]+)\\.itch\\.io").matcher(cleanLink);
                            it.publisher = dm.find() ? dm.group(1) : "itch.io Creator";
                            String pr = price.trim();
                            if (pr.isEmpty() || pr.equals("$0.00") || pr.equals("0.00")) {
                                it.priceNum = 0;
                                it.priceFormatted = "Free";
                            } else {
                                it.priceFormatted = pr;
                                try { it.priceNum = Double.parseDouble(pr.replaceAll("[^0-9.]", "")); } catch (Throwable ignored) { it.priceNum = 0; }
                            }
                            it.desc = desc.replaceAll("<[^>]+>", " ").replace("&amp;", "&").replace("&quot;", "\"").replace("&#39;", "'").replaceAll("\\s+", " ").trim();
                            if (it.desc.isEmpty()) it.desc = "VR experience hosted on itch.io.";
                            String pd = pubDate.trim();
                            if (pd.length() > 16) pd = pd.substring(5, 16).trim();
                            it.releaseDate = pd.isEmpty() ? "itch.io" : pd;
                            it.sizeFormatted = "itch.io";
                            it.rating = 4.6f;
                            it.standing = true;
                            it.sitting = true;
                            it.comfort = "Comfortable";
                            // Extract bracket genres from title e.g. [Free] [Action] [Android]
                            java.util.regex.Matcher gm = java.util.regex.Pattern.compile("\\[([^\\]]+)\\]").matcher(title);
                            while (gm.find()) {
                                String g = gm.group(1).trim();
                                if (!g.equalsIgnoreCase("Free") && !g.equalsIgnoreCase("Windows") && !g.equalsIgnoreCase("macOS")
                                        && !g.equalsIgnoreCase("Linux") && !g.equalsIgnoreCase("Android") && !g.equalsIgnoreCase("Web")
                                        && !g.startsWith("$") && it.genres.size() < 3) {
                                    it.genres.add(g);
                                }
                            }
                            if (it.genres.isEmpty()) it.genres.add("VR");
                            out.put(id, it);
                        }
                    }
                }
                tag = null;
            }
            ev = p.next();
        }
    }

    void refreshCatalog() {
        loadingCatalog = true;
        onChanged.run();
        new Thread(() -> {
            // Fetch top SideQuest Games, Apps, and Entertainment feeds (using real sortOn=downloads & hot_sort_rating)
            String[] feeds = {
                    API + "/apps?limit=32&has_apk=true&sortOn=hot_sort_rating&descending=true",
                    API + "/apps?limit=32&has_apk=true&sortOn=downloads&descending=true",
                    API + "/apps?limit=16&has_apk=true&sortOn=downloads&descending=true&search=launcher",
                    API + "/apps?limit=16&has_apk=true&sortOn=downloads&descending=true&search=tool",
                    API + "/apps?limit=16&has_apk=true&sortOn=downloads&descending=true&search=video",
                    API + "/apps?limit=16&has_apk=true&sortOn=downloads&descending=true&search=music",
                    API + "/apps?limit=32&has_apk=true&sortOn=downloads&descending=true&search=custom+home",
                    API + "/apps?limit=24&has_apk=true&sortOn=downloads&descending=true&search=home+environment"
            };
            // all lists at once; every one that arrives is shown right away, the saved ones stay behind it until the last is there
            final List<Item> saved = catalog;
            final List<List<Item>> got = new ArrayList<>();
            for (int i = 0; i < feeds.length; i++) got.add(null);
            Thread[] th = new Thread[feeds.length];
            for (int fi = 0; fi < feeds.length; fi++) {
                final int n = fi;
                final String forcedCat = (fi == 2 || fi == 3) ? "Apps"
                        : (fi == 4 || fi == 5) ? "Entertainment"
                        : (fi == 6 || fi == 7) ? "Homes"
                        : "Games";
                th[fi] = new Thread(() -> {
                    String body = httpGetString(feeds[n]);
                    if (body == null || !body.startsWith("[")) return;
                    ArrayList<Item> l = new ArrayList<>();
                    try {
                        JSONArray arr = new JSONArray(body);
                        for (int i = 0; i < arr.length(); i++) {
                            Item it = parseListJson(arr.optJSONObject(i), forcedCat);
                            if (it != null) l.add(it);
                        }
                    } catch (Throwable ignored) { }
                    synchronized (got) {
                        got.set(n, l);
                        catalog = merge(got, saved);
                    }
                    for (Item it : l) prefetch(byId.getOrDefault(it.id, it));
                    onChanged.run();
                }, "metulas-sq-" + fi);
                th[fi].start();
            }
            for (Thread t : th) { try { t.join(); } catch (InterruptedException ignored) { } }
            synchronized (got) {
                List<Item> l = merge(got, Collections.emptyList());
                if (!l.isEmpty()) catalog = l;
            }
            if (!catalog.isEmpty()) {
                saveCatalogCache();
                saveWishlist();
            }
            loadingCatalog = false;
            onChanged.run();
        }, "metulas-sq-cat").start();
    }

    /** The lists in their order, each app once; what was known about an app (its download, its picture) is kept. */
    private List<Item> merge(List<List<Item>> got, List<Item> saved) {
        LinkedHashMap<String, Item> all = new LinkedHashMap<>();
        for (List<Item> l : got) if (l != null) for (Item it : l) {
            Item prev = all.get(it.id);
            if (prev == null) prev = byId.get(it.id);
            if (prev != null && prev != it) {
                if (prev.banner != null) it.banner = prev.banner;
                if (prev.detailsLoaded) {
                    it.apkUrl = prev.apkUrl;
                    it.pkg = prev.pkg;
                    it.desc = prev.desc;
                    it.detailsLoaded = true;
                }
            }
            all.put(it.id, it);
            byId.put(it.id, it);
            synchronized (wishlist) {
                if (wishlist.containsKey(it.id)) wishlist.put(it.id, it);
            }
        }
        for (Item it : saved) all.putIfAbsent(it.id, it);
        return new ArrayList<>(all.values());
    }

    void searchItch(final String rawQuery) {
        final String q = rawQuery == null ? "" : rawQuery.trim();
        lastItchSearchQuery = q;
        if (q.isEmpty()) {
            itchSearchResults = Collections.emptyList();
            searchingItch = false;
            onChanged.run();
            return;
        }
        searchingItch = true;
        onChanged.run();
        netPool.submit(() -> {
            try {
                String enc = URLEncoder.encode(q, "UTF-8");
                String[] urls = {
                        "https://itch.io/search?q=" + enc + "&classification=game",
                        "https://itch.io/games/platform-android?q=" + enc
                };
                LinkedHashMap<String, Item> found = new LinkedHashMap<>();
                for (String u : urls) {
                    String html = httpGetString(u);
                    if (html != null && !html.isEmpty()) parseItchSearchHtml(html, found);
                    if (found.size() >= 24) break;
                }
                ArrayList<Item> out = new ArrayList<>(found.values());
                for (Item it : out) {
                    Item ex = byId.get(it.id);
                    if (ex != null && ex.banner != null) it.banner = ex.banner;
                    byId.put(it.id, it);
                    prefetch(it);
                }
                if (q.equals(lastItchSearchQuery)) {
                    itchSearchResults = out;
                    searchingItch = false;
                    onChanged.run();
                }
            } catch (Throwable ignored) {
                if (q.equals(lastItchSearchQuery)) {
                    searchingItch = false;
                    onChanged.run();
                }
            }
        });
    }

    private static String unescapeHtml(String s) {
        if (s == null) return "";
        return s.replace("&amp;", "&").replace("&quot;", "\"").replace("&#39;", "'")
                .replace("&#x27;", "'").replace("&lt;", "<").replace("&gt;", ">").trim();
    }

    private void parseItchSearchHtml(String html, LinkedHashMap<String, Item> out) {
        String[] cells = html.split("class=\"game_cell[\\s\"]");
        java.util.regex.Pattern pUrl = java.util.regex.Pattern.compile("href=\"(https://[^\"]+\\.itch\\.io/[^\"]+)\"");
        java.util.regex.Pattern pImg = java.util.regex.Pattern.compile("(?:data-lazy_src|src)=\"(https://img\\.itch\\.zone/[^\"]+)\"");
        java.util.regex.Pattern pTitle = java.util.regex.Pattern.compile("class=\"title game_link\"[^>]*>([^<]+)<");
        java.util.regex.Pattern pAuth = java.util.regex.Pattern.compile("class=\"game_author\"[^>]*>.*?<a[^>]*>([^<]+)<", java.util.regex.Pattern.DOTALL);
        java.util.regex.Pattern pPrice = java.util.regex.Pattern.compile("class=\"price_value\"[^>]*>([^<]+)<");
        java.util.regex.Pattern pText = java.util.regex.Pattern.compile("class=\"game_text\"[^>]*>([^<]+)<");
        for (int i = 1; i < cells.length && out.size() < 45; i++) {
            String cell = cells[i];
            if (cell.length() > 4500) cell = cell.substring(0, 4500);
            java.util.regex.Matcher mu = pUrl.matcher(cell);
            java.util.regex.Matcher mt = pTitle.matcher(cell);
            if (!mu.find() || !mt.find()) continue;
            String link = mu.group(1).trim();
            String name = unescapeHtml(mt.group(1));
            if (link.isEmpty() || name.isEmpty()) continue;
            String id = "itch_" + Integer.toHexString(link.hashCode());
            if (out.containsKey(id)) continue;
            Item it = new Item();
            it.id = id;
            it.name = name;
            it.category = "itch.io";
            it.webUrl = link;
            java.util.regex.Matcher mi = pImg.matcher(cell);
            if (mi.find()) it.imageUrl = mi.group(1).trim();
            java.util.regex.Matcher ma = pAuth.matcher(cell);
            if (ma.find()) it.publisher = unescapeHtml(ma.group(1));
            else {
                java.util.regex.Matcher dm = java.util.regex.Pattern.compile("https?://([^./]+)\\.itch\\.io").matcher(link);
                it.publisher = dm.find() ? dm.group(1) : "itch.io Creator";
            }
            java.util.regex.Matcher mp = pPrice.matcher(cell);
            if (mp.find()) {
                String pr = unescapeHtml(mp.group(1));
                it.priceFormatted = pr;
                try { it.priceNum = Double.parseDouble(pr.replaceAll("[^0-9.]", "")); } catch (Throwable ignored) { it.priceNum = 0; }
            } else {
                it.priceNum = 0;
                it.priceFormatted = "Free";
            }
            java.util.regex.Matcher mx = pText.matcher(cell);
            it.desc = mx.find() ? unescapeHtml(mx.group(1)) : "Game hosted on itch.io.";
            it.releaseDate = "itch.io";
            it.sizeFormatted = "itch.io";
            it.rating = 4.6f;
            it.standing = true;
            it.sitting = true;
            it.hasDirectApk = it.priceNum <= 0.001;
            it.comfort = "Comfortable";
            it.genres.add("VR");
            out.put(id, it);
        }
    }

    private static String[] httpGetWithCookies(String u, String inCookie) {
        try {
            HttpURLConnection c = (HttpURLConnection) new URL(u).openConnection();
            c.setConnectTimeout(9000);
            c.setReadTimeout(12_000);
            c.setInstanceFollowRedirects(true);
            c.setRequestProperty("User-Agent", "Mozilla/5.0 (Linux; Android 12; Quest 2) AppleWebKit/537.36");
            if (inCookie != null && !inCookie.isEmpty()) c.setRequestProperty("Cookie", inCookie);
            int code = c.getResponseCode();
            StringBuilder ck = new StringBuilder();
            if (inCookie != null && !inCookie.isEmpty()) ck.append(inCookie);
            java.util.Map<String, List<String>> hdrs = c.getHeaderFields();
            if (hdrs != null) {
                for (java.util.Map.Entry<String, List<String>> e : hdrs.entrySet()) {
                    if (e.getKey() != null && e.getKey().equalsIgnoreCase("Set-Cookie") && e.getValue() != null) {
                        for (String sc : e.getValue()) {
                            int semi = sc.indexOf(';');
                            String kv = semi > 0 ? sc.substring(0, semi) : sc;
                            if (ck.length() > 0) ck.append("; ");
                            ck.append(kv);
                        }
                    }
                }
            }
            if (code < 200 || code >= 300) { c.disconnect(); return null; }
            ByteArrayOutputStream out = new ByteArrayOutputStream();
            try (InputStream in = c.getInputStream()) {
                byte[] buf = new byte[8192]; int r;
                while ((r = in.read(buf)) != -1) out.write(buf, 0, r);
            }
            return new String[]{out.toString("UTF-8"), ck.toString()};
        } catch (Throwable ignored) { return null; }
    }

    private static String httpPostJsonUrl(String u, String csrf, String referer, String cookie) {
        try {
            HttpURLConnection c = (HttpURLConnection) new URL(u).openConnection();
            c.setRequestMethod("POST");
            c.setDoOutput(true);
            c.setConnectTimeout(9000);
            c.setReadTimeout(12_000);
            c.setRequestProperty("User-Agent", "Mozilla/5.0 (Linux; Android 12; Quest 2) AppleWebKit/537.36");
            c.setRequestProperty("X-Requested-With", "XMLHttpRequest");
            c.setRequestProperty("Content-Type", "application/x-www-form-urlencoded");
            if (referer != null) c.setRequestProperty("Referer", referer);
            if (cookie != null && !cookie.isEmpty()) c.setRequestProperty("Cookie", cookie);
            byte[] body = (csrf != null && !csrf.isEmpty())
                    ? ("csrf_token=" + URLEncoder.encode(csrf, "UTF-8")).getBytes(StandardCharsets.UTF_8)
                    : new byte[0];
            try (java.io.OutputStream os = c.getOutputStream()) { os.write(body); }
            if (c.getResponseCode() < 200 || c.getResponseCode() >= 300) { c.disconnect(); return null; }
            ByteArrayOutputStream out = new ByteArrayOutputStream();
            try (InputStream in = c.getInputStream()) {
                byte[] buf = new byte[4096]; int r;
                while ((r = in.read(buf)) != -1) out.write(buf, 0, r);
            }
            JSONObject jo = new JSONObject(out.toString("UTF-8"));
            String resUrl = jo.optString("url", "").trim();
            return resUrl.startsWith("http") ? resUrl : null;
        } catch (Throwable ignored) { return null; }
    }

    private static String extractCsrf(String html) {
        if (html == null) return null;
        java.util.regex.Matcher m = java.util.regex.Pattern.compile("name=\"csrf_token\"\\s+(?:value|content)=\"([^\"]+)\"").matcher(html);
        if (m.find()) return m.group(1);
        m = java.util.regex.Pattern.compile("(?:value|content)=\"([^\"]+)\"\\s+name=\"csrf_token\"").matcher(html);
        return m.find() ? m.group(1) : null;
    }

    private static String findBestItchAndroidUploadId(String html) {
        if (html == null) return null;
        java.util.regex.Matcher m = java.util.regex.Pattern.compile("data-upload_id=\"(\\d+)\"").matcher(html);
        String apkId = null, androidId = null, questZipId = null;
        while (m.find()) {
            String uid = m.group(1);
            int s = Math.max(0, m.start() - 160), e = Math.min(html.length(), m.end() + 480);
            String snip = html.substring(s, e).toLowerCase(Locale.ROOT);
            if (snip.contains(".apk")) { apkId = uid; break; }
            if (androidId == null && (snip.contains("icon-android") || snip.contains("android") || snip.contains("quest"))) androidId = uid;
            if (questZipId == null && snip.contains(".zip")) questZipId = uid;
        }
        return apkId != null ? apkId : (androidId != null ? androidId : questZipId);
    }

    /** Resolves a fresh direct APK download URL directly from an itch.io game page (no browser redirect needed!). */
    private String resolveItchApkUrl(Item it) {
        if (it == null || it.webUrl == null || !it.webUrl.startsWith("http")) return null;
        String base = it.webUrl.replaceAll("/+$", "");
        String[] page = httpGetWithCookies(base, null);
        if (page == null || page[0] == null) return null;
        String html = page[0], cookies = page[1];
        String csrf = extractCsrf(html);
        String uid = findBestItchAndroidUploadId(html);
        String refUrl = base;
        if (uid == null) {
            // Free "Download Now" modal (name-your-own-price): fetch /download_url -> download page -> find Android APK upload
            String dlPageUrl = httpPostJsonUrl(base + "/download_url", csrf, base, cookies);
            if (dlPageUrl != null) {
                String[] dlPage = httpGetWithCookies(dlPageUrl, cookies);
                if (dlPage != null && dlPage[0] != null) {
                    html = dlPage[0];
                    cookies = dlPage[1];
                    String c2 = extractCsrf(html);
                    if (c2 != null) csrf = c2;
                    uid = findBestItchAndroidUploadId(html);
                    refUrl = dlPageUrl;
                }
            }
        }
        if (uid == null) return null;
        return httpPostJsonUrl(base + "/file/" + uid + "?source=game_download&as_props=1", csrf, refUrl, cookies);
    }

    /** If an itch.io download is a .zip bundle containing an .apk inside, extracts the .apk cleanly. */
    private File ensureApkFromArchive(File downloaded, String id) {
        try (java.util.zip.ZipFile zf = new java.util.zip.ZipFile(downloaded)) {
            if (zf.getEntry("AndroidManifest.xml") != null) return downloaded;
            java.util.Enumeration<? extends java.util.zip.ZipEntry> en = zf.entries();
            while (en.hasMoreElements()) {
                java.util.zip.ZipEntry ze = en.nextElement();
                if (!ze.isDirectory() && ze.getName().toLowerCase(Locale.ROOT).endsWith(".apk")) {
                    File extApk = new File(apkDir, "sq_" + id + "_inner.apk");
                    try (InputStream in = zf.getInputStream(ze); FileOutputStream fo = new FileOutputStream(extApk)) {
                        byte[] buf = new byte[32768]; int r;
                        while ((r = in.read(buf)) != -1) fo.write(buf, 0, r);
                    }
                    downloaded.delete();
                    return extApk;
                }
            }
        } catch (Throwable ignored) { }
        return null;
    }

    void search(final String rawQuery) {
        final String q = rawQuery == null ? "" : rawQuery.trim();
        lastSearchQuery = q;
        if (q.isEmpty()) {
            searchResults = Collections.emptyList();
            searching = false;
            itchSearchResults = Collections.emptyList();
            searchingItch = false;
            lastItchSearchQuery = "";
            onChanged.run();
            return;
        }
        searching = true;
        ensureItchLoaded();
        searchItch(q);
        onChanged.run();
        netPool.submit(() -> {
            try {
                String url = API + "/apps?limit=45&sortOn=downloads&descending=true&search=" + URLEncoder.encode(q, "UTF-8").replace("+", "%20");
                String body = httpGetString(url);
                ArrayList<Item> out = new ArrayList<>();
                if (body != null && body.startsWith("[")) {
                    JSONArray arr = new JSONArray(body);
                    java.util.HashSet<String> seen = new java.util.HashSet<>();
                    for (int i = 0; i < arr.length() && out.size() < 45; i++) {
                        Item it = parseListJson(arr.optJSONObject(i), null);
                        if (it == null || !seen.add(it.id)) continue;
                        Item existing = byId.get(it.id);
                        if (existing != null) {
                            if (existing.banner != null) it.banner = existing.banner;
                            if (existing.detailsLoaded) {
                                it.apkUrl = existing.apkUrl;
                                it.pkg = existing.pkg;
                                it.desc = existing.desc;
                                it.detailsLoaded = true;
                            }
                        }
                        byId.put(it.id, it);
                        out.add(it);
                        prefetch(it);
                    }
                }
                if (q.equals(lastSearchQuery)) {
                    searchResults = out;
                    searching = false;
                    onChanged.run();
                }
            } catch (Throwable ignored) {
                if (q.equals(lastSearchQuery)) {
                    searching = false;
                    onChanged.run();
                }
            }
        });
    }

    void fetchDetails(final Item it) {
        if (it == null || it.detailsLoaded) return;
        netPool.submit(() -> {
            try {
                loadDetailsSync(it);
                onChanged.run();
            } catch (Throwable ignored) { }
        });
    }

    private void loadDetailsSync(Item it) {
        if (it.id != null && it.id.startsWith("itch_")) {
            // Fetch itch.io game page HTML to extract gallery screenshots
            if (it.webUrl != null && it.webUrl.startsWith("http")) {
                String html = httpGetString(it.webUrl);
                if (html != null && !html.isEmpty()) {
                    java.util.LinkedHashSet<String> shots = new java.util.LinkedHashSet<>();
                    if (it.imageUrl != null && !it.imageUrl.isEmpty()) shots.add(it.imageUrl);
                    java.util.regex.Matcher sm = java.util.regex.Pattern.compile("https://img\\.itch\\.zone/[^\"'\\s<>]+\\.(?:png|jpg|jpeg|webp)").matcher(html);
                    while (sm.find() && shots.size() < 6) {
                        String u = sm.group(0);
                        if (!u.contains("32x32") && !u.contains("16x16") && !u.contains("50x50")) shots.add(u);
                    }
                    synchronized (it.screenshotUrls) {
                        it.screenshotUrls.clear();
                        it.screenshotUrls.addAll(shots);
                    }
                }
            }
            it.detailsLoaded = true;
            return;
        }
        String body = httpGetString(API + "/apps/" + it.id);
        if (body == null || !body.startsWith("{")) return;
        try {
            JSONObject d = new JSONObject(body);
            String pkg = d.optString("packagename", "").trim();
            if (!pkg.isEmpty() && !"null".equals(pkg)) it.pkg = pkg;
            String ver = d.optString("versionname", "").trim();
            if (!ver.isEmpty() && !"null".equals(ver)) it.versionName = ver;
            String fullDesc = cleanMarkdown(d.optString("description", ""));
            if (!fullDesc.isEmpty()) it.desc = fullDesc;
            String dev = d.optString("developer_name", "").trim();
            if (dev.isEmpty() || "null".equals(dev)) dev = d.optString("author_name", "").trim();
            if (!dev.isEmpty() && !"null".equals(dev)) it.publisher = dev;
            long szBytes = d.optLong("apk_size", 0);
            if (szBytes <= 0) szBytes = d.optLong("size", 0);
            if (szBytes > 0) {
                double mb = szBytes / (1024.0 * 1024.0);
                it.sizeFormatted = mb >= 1024 ? String.format(Locale.US, "%.2f GB", mb / 1024.0) : String.format(Locale.US, "%.0f MB", mb);
            }
            JSONArray shots = d.optJSONArray("screenshots");
            if (shots != null) {
                synchronized (it.screenshotUrls) {
                    it.screenshotUrls.clear();
                    for (int i = 0; i < shots.length() && i < 6; i++) {
                        String su = shots.optString(i, "").trim();
                        if (!su.startsWith("http")) {
                            JSONObject so = shots.optJSONObject(i);
                            if (so != null) su = so.optString("url", so.optString("image_url", "")).trim();
                        }
                        if (su.startsWith("http")) it.screenshotUrls.add(su);
                    }
                }
            }
            JSONArray urls = d.optJSONArray("urls");
            String foundApk = null, foundWeb = null;
            if (urls != null) {
                for (int i = 0; i < urls.length(); i++) {
                    JSONObject u = urls.optJSONObject(i);
                    if (u == null) continue;
                    String prov = u.optString("provider", "");
                    String rawLink = u.optString("link_url", "").trim();
                    if (rawLink.isEmpty() || "null".equals(rawLink)) continue;
                    String parsed = extractApkLink(rawLink);
                    if (parsed != null && (prov.equalsIgnoreCase("APK") || parsed.toLowerCase(Locale.ROOT).contains(".apk"))) {
                        foundApk = parsed;
                        break;
                    }
                    if (foundWeb == null && rawLink.startsWith("http")) foundWeb = rawLink;
                }
            }
            if (foundApk != null) {
                it.apkUrl = foundApk;
                it.hasDirectApk = true;
            }
            if (it.webUrl == null || it.webUrl.isEmpty()) {
                it.webUrl = foundWeb != null ? foundWeb : ("https://sidequestvr.com/app/" + it.id);
            }
            it.detailsLoaded = true;
        } catch (Throwable ignored) { }
    }

    private static String extractApkLink(String raw) {
        if (raw == null || raw.isEmpty()) return null;
        if (raw.startsWith("{")) {
            try {
                JSONObject m = new JSONObject(raw);
                java.util.Iterator<String> keys = m.keys();
                String first = null;
                while (keys.hasNext()) {
                    String val = m.optString(keys.next(), "").trim();
                    if (val.startsWith("http")) {
                        if (val.toLowerCase(Locale.ROOT).contains(".apk")) return val;
                        if (first == null) first = val;
                    }
                }
                return first;
            } catch (Throwable ignored) { }
        }
        return raw.startsWith("http") ? raw : null;
    }

    /** Downloads the APK in the background with live progress and triggers installation. */
    void downloadAndInstall(final Item it, final ApkInstallCallback cb) {
        if (it == null || it.downloading) return;
        it.downloading = true;
        it.downloadProgress = 0;
        it.statusMsg = "Fetching package…";
        final Downloads.Job j = it.job = Downloads.add("store." + it.id, it.name);
        j.pkg = it.pkg;
        j.art = it.banner;
        j.retry = () -> downloadAndInstall(it, cb);
        onChanged.run();
        new Thread(() -> {
            try {
                boolean isItch = it.id != null && it.id.startsWith("itch_");
                String url;
                if (isItch) {
                    it.statusMsg = "Finding APK…";
                    onChanged.run();
                    url = resolveItchApkUrl(it);
                    if (url != null) it.hasDirectApk = true;
                } else {
                    if (!it.detailsLoaded) loadDetailsSync(it);
                    url = it.apkUrl;
                }
                if (url == null || url.isEmpty()) {
                    Downloads.cancel(j);
                    it.downloading = false;
                    it.statusMsg = null;
                    onChanged.run();
                    String ext = (it.webUrl != null && !it.webUrl.isEmpty()) ? it.webUrl : ("https://sidequestvr.com/app/" + it.id);
                    cb.onExternal(it, ext);
                    return;
                }
                // Follow redirects & verify we are downloading an APK binary (not an HTML release page)
                HttpURLConnection conn = openFollowRedirects(url, 0);
                if (conn == null) {
                    Downloads.fail(j, "Couldn't reach the download server");
                    it.downloading = false;
                    it.statusMsg = null;
                    onChanged.run();
                    cb.onError(it, "Couldn't reach download server");
                    return;
                }
                String ctype = conn.getContentType();
                if (ctype != null && ctype.toLowerCase(Locale.ROOT).contains("text/html")) {
                    conn.disconnect();
                    Downloads.cancel(j);
                    it.downloading = false;
                    it.statusMsg = null;
                    onChanged.run();
                    cb.onExternal(it, isItch && it.webUrl != null ? it.webUrl : url);
                    return;
                }
                File outFile = new File(apkDir, "sq_" + it.id + ".apk");
                File tmpFile = new File(apkDir, "sq_" + it.id + ".apk.part");
                it.statusMsg = "Downloading…";
                onChanged.run();
                final String from = url;
                Downloads.load(j, conn, at -> openFollowRedirects(isItch ? resolveItchApkUrl(it) : from, at), tmpFile, () -> {
                    it.downloadProgress = Math.min(99, j.percent());
                    it.statusMsg = j.total > 0 ? "Downloading… " + it.downloadProgress + "%" : String.format(Locale.US, "Downloading… %.1f MB", j.got / (1024f * 1024f));
                    onChanged.run();
                });
                if (outFile.exists()) outFile.delete();
                tmpFile.renameTo(outFile);
                if (isItch) {
                    File validApk = ensureApkFromArchive(outFile, it.id);
                    if (validApk == null) {
                        outFile.delete();
                        Downloads.cancel(j);
                        it.downloading = false;
                        it.statusMsg = null;
                        onChanged.run();
                        cb.onExternal(it, it.webUrl != null ? it.webUrl : url);
                        return;
                    }
                    outFile = validApk;
                }
                // Extract exact package name directly from downloaded APK so Library & Store stay 100% synced
                try {
                    android.content.pm.PackageInfo pi = ctx.getPackageManager().getPackageArchiveInfo(outFile.getAbsolutePath(), 0);
                    if (pi != null && pi.packageName != null && !pi.packageName.isEmpty()) {
                        it.pkg = j.pkg = pi.packageName;
                    }
                } catch (Throwable ignored) { }
                it.downloadProgress = 100;
                it.downloading = false;
                it.statusMsg = "Installing…";
                j.art = it.banner;
                Downloads.finish(j, outFile);
                onChanged.run();
                cb.onDownloaded(it, outFile);
            } catch (Throwable e) {
                it.downloading = false;
                it.statusMsg = null;
                it.downloadProgress = 0;
                onChanged.run();
                if (j.cancelled) return;
                Downloads.fail(j, String.valueOf(e.getMessage()));
                cb.onError(it, "Download failed");
            }
        }, "metulas-sq-dl").start();
    }

    private static HttpURLConnection openFollowRedirects(String startUrl, long from) throws Exception {
        if (startUrl == null) return null;
        String cur = startUrl;
        for (int hops = 0; hops < 6; hops++) {
            HttpURLConnection c = (HttpURLConnection) new URL(cur).openConnection();
            c.setInstanceFollowRedirects(false);
            c.setRequestProperty("Accept-Encoding", "identity");
            if (from > 0) c.setRequestProperty("Range", "bytes=" + from + "-");
            c.setConnectTimeout(10_000);
            c.setReadTimeout(20_000);
            c.setRequestProperty("User-Agent", "Mozilla/5.0 (Linux; Android 12; Quest 2) AppleWebKit/537.36");
            int code = c.getResponseCode();
            if (code == HttpURLConnection.HTTP_MOVED_PERM || code == HttpURLConnection.HTTP_MOVED_TEMP
                    || code == 307 || code == 308) {
                String loc = c.getHeaderField("Location");
                c.disconnect();
                if (loc == null || loc.isEmpty()) return null;
                cur = new URL(new URL(cur), loc).toString();
                continue;
            }
            if (code >= 200 && code < 300) return c;
            c.disconnect();
            return null;
        }
        return null;
    }

    /** Returns items for the given tab (0=Games, 1=Apps, 2=Entertainment, 3=Wishlist, 5=Homes, 6=itch.io) with active filters applied. */
    List<Item> getItems(int tab, String searchQ, int fGenre, int fRating, int fPlay, int fPlayers, int fDeals) {
        List<Item> src;
        if (searchQ != null && !searchQ.trim().isEmpty()) {
            if (tab == 6) {
                String ql = searchQ.trim().toLowerCase(Locale.ROOT);
                LinkedHashMap<String, Item> matched = new LinkedHashMap<>();
                for (Item it : itchSearchResults) matched.put(it.id, it);
                for (Item it : itchCatalog) {
                    if (matched.containsKey(it.id)) continue;
                    if ((it.name != null && it.name.toLowerCase(Locale.ROOT).contains(ql))
                            || (it.desc != null && it.desc.toLowerCase(Locale.ROOT).contains(ql))
                            || (it.publisher != null && it.publisher.toLowerCase(Locale.ROOT).contains(ql))) {
                        matched.put(it.id, it);
                    }
                }
                src = new ArrayList<>(matched.values());
            } else {
                String ql = searchQ.trim().toLowerCase(Locale.ROOT);
                LinkedHashMap<String, Item> matched = new LinkedHashMap<>();
                // Interleave SideQuest live results + itch.io live results so itch.io games appear right near the top!
                List<Item> sqLive = searchResults;
                List<Item> itLive = itchSearchResults;
                int si = 0, ii = 0;
                while (si < sqLive.size() || ii < itLive.size()) {
                    for (int k = 0; k < 2 && si < sqLive.size(); k++, si++) {
                        Item it = sqLive.get(si);
                        matched.put(it.id, it);
                    }
                    if (ii < itLive.size()) {
                        Item it = itLive.get(ii++);
                        matched.put(it.id, it);
                    }
                }
                for (Item it : catalog) {
                    if (matched.containsKey(it.id)) continue;
                    boolean hit = (it.name != null && it.name.toLowerCase(Locale.ROOT).contains(ql))
                            || (it.desc != null && it.desc.toLowerCase(Locale.ROOT).contains(ql))
                            || (it.publisher != null && it.publisher.toLowerCase(Locale.ROOT).contains(ql));
                    if (!hit && it.genres != null) {
                        for (String g : it.genres) {
                            if (g != null && g.toLowerCase(Locale.ROOT).contains(ql)) { hit = true; break; }
                        }
                    }
                    if (hit) matched.put(it.id, it);
                }
                for (Item it : itchCatalog) {
                    if (matched.containsKey(it.id)) continue;
                    boolean hit = (it.name != null && it.name.toLowerCase(Locale.ROOT).contains(ql))
                            || (it.desc != null && it.desc.toLowerCase(Locale.ROOT).contains(ql))
                            || (it.publisher != null && it.publisher.toLowerCase(Locale.ROOT).contains(ql));
                    if (!hit && it.genres != null) {
                        for (String g : it.genres) {
                            if (g != null && g.toLowerCase(Locale.ROOT).contains(ql)) { hit = true; break; }
                        }
                    }
                    if (hit) matched.put(it.id, it);
                }
                src = new ArrayList<>(matched.values());
            }
        } else if (tab == 3) {
            synchronized (wishlist) { src = new ArrayList<>(wishlist.values()); }
        } else if (tab == 6) {
            src = itchCatalog;
        } else {
            String wantCat = tab == 1 ? "Apps" : tab == 2 ? "Entertainment" : tab == 5 ? "Homes" : "Games";
            ArrayList<Item> catList = new ArrayList<>();
            for (Item it : catalog) {
                if (wantCat.equals(it.category)) catList.add(it);
            }
            src = catList;
        }
        ArrayList<Item> out = new ArrayList<>();
        for (Item it : src) {
            if (fGenre > 0) {
                String g = FILTER_GENRES[fGenre].toLowerCase(Locale.ROOT);
                boolean hit = false;
                for (String ig : it.genres) if (ig.toLowerCase(Locale.ROOT).contains(g)) { hit = true; break; }
                if (!hit && !it.desc.toLowerCase(Locale.ROOT).contains(g)) continue;
            }
            if (fRating == 1 && it.rating < 4.0f) continue;
            if (fRating == 2 && it.downloads < 1000) continue;
            if (fRating == 3 && !it.hasDirectApk) continue;
            if (fPlay == 1 && !it.sitting) continue;
            if (fPlay == 2 && !it.standing) continue;
            if (fPlay == 3 && !it.roomscale) continue;
            if (fPlayers == 1 && it.multiplayer && !it.desc.toLowerCase(Locale.ROOT).contains("single")) continue;
            if (fPlayers == 2 && !it.multiplayer) continue;
            if (fPlayers == 3 && !it.coop) continue;
            if (fDeals == 1 && !it.hasDirectApk) continue;
            if (fDeals == 2 && it.priceNum > 0.001) continue;
            if (fDeals == 3 && it.hasDirectApk) continue;
            out.add(it);
        }
        return out;
    }

    Item findByPackage(String pkg) {
        if (pkg == null || pkg.isEmpty()) return null;
        for (Item it : byId.values()) {
            if (pkg.equalsIgnoreCase(it.pkg)) return it;
        }
        return null;
    }

    boolean isWishlisted(String id) {
        synchronized (wishlist) { return id != null && wishlist.containsKey(id); }
    }

    int wishlistCount() {
        synchronized (wishlist) { return wishlist.size(); }
    }

    boolean toggleWishlist(Item it) {
        if (it == null || it.id == null) return false;
        boolean added;
        synchronized (wishlist) {
            if (wishlist.containsKey(it.id)) {
                wishlist.remove(it.id);
                added = false;
            } else {
                wishlist.put(it.id, it);
                added = true;
            }
        }
        saveWishlist();
        onChanged.run();
        return added;
    }

    /** Frees all in-memory Store banner bitmaps while playing a game (disk cache reloads them instantly on return). */
    void release() { Shell.quit(netPool); Shell.quit(imgPool); Shell.quit(prePool); }

    void trimMemory() {
        synchronized (bannersLru) { bannersLru.clear(); }
        for (Item it : byId.values()) it.banner = null;
        synchronized (wishlist) {
            for (Item it : wishlist.values()) it.banner = null;
        }
    }

    private static Bitmap decodeCapped(File f, byte[] raw, int maxW) {
        try {
            BitmapFactory.Options bo = new BitmapFactory.Options();
            bo.inJustDecodeBounds = true;
            if (f != null) BitmapFactory.decodeFile(f.getPath(), bo);
            else BitmapFactory.decodeByteArray(raw, 0, raw.length, bo);
            int sample = 1;
            while (bo.outWidth / sample > maxW * 2) sample <<= 1;
            BitmapFactory.Options o2 = new BitmapFactory.Options();
            o2.inSampleSize = sample;
            o2.inPreferredConfig = Bitmap.Config.RGB_565;
            return f != null ? BitmapFactory.decodeFile(f.getPath(), o2) : BitmapFactory.decodeByteArray(raw, 0, raw.length, o2);
        } catch (Throwable ignored) {
            return null;
        }
    }

    Bitmap getBanner(Item it) {
        if (it == null) return null;
        Bitmap b;
        synchronized (bannersLru) { b = bannersLru.get(it.id); }
        if (b == null && it.banner != null && !it.banner.isRecycled()) return it.banner;
        if (b != null && !b.isRecycled()) { it.banner = b; return b; }
        requestBanner(it);
        return null;
    }

    Bitmap getScreenshot(Item it, int idx) {
        if (it == null) return null;
        String url;
        synchronized (it.screenshotUrls) {
            if (idx < 0 || idx >= it.screenshotUrls.size()) return getBanner(it);
            url = it.screenshotUrls.get(idx);
        }
        String key = "ss_" + it.id + "_" + idx;
        Bitmap b;
        synchronized (bannersLru) { b = bannersLru.get(key); }
        if (b != null && !b.isRecycled()) return b;
        if (imgFetching.add(key)) {
            imgPool.submit(() -> {
                try {
                    File f = new File(cacheDir, key + ".jpg");
                    Bitmap dec = (f.isFile() && f.length() > 512) ? decodeCapped(f, null, 960) : null;
                    if (dec == null) {
                        byte[] raw = httpGetBytes(url);
                        if (raw != null && raw.length > 512) {
                            dec = decodeCapped(null, raw, 960);
                            if (dec != null) try (FileOutputStream fo = new FileOutputStream(f)) { fo.write(raw); }
                        }
                    }
                    if (dec != null) {
                        synchronized (bannersLru) { bannersLru.put(key, dec); }
                        onChanged.run();
                    }
                } catch (Throwable ignored) {
                } finally {
                    imgFetching.remove(key);
                }
            });
        }
        return getBanner(it);
    }

    /** Brings a picture to the disk in the background, for when it is scrolled to. */
    private void prefetch(final Item it) {
        if (it == null || it.id == null || it.imageUrl == null || it.imageUrl.isEmpty()) return;
        prePool.submit(() -> {
            File f = new File(cacheDir, "img_" + it.id + ".jpg");
            if (f.isFile() && f.length() > 512 || !imgFetching.add(it.id)) return;
            try {
                byte[] raw = httpGetBytes(it.imageUrl);
                if (raw != null && raw.length > 512) try (FileOutputStream fo = new FileOutputStream(f)) { fo.write(raw); } catch (java.io.IOException noDisk) { f.delete(); }
            } finally { imgFetching.remove(it.id); onChanged.run(); }
        });
    }

    void requestBanner(final Item it) {
        if (it == null || it.id == null) return;
        synchronized (bannersLru) { if (bannersLru.containsKey(it.id)) return; }
        if (it.imageUrl == null || it.imageUrl.isEmpty()) return;
        if (!imgFetching.add(it.id)) return;
        imgPool.submit(() -> {
            try {
                File f = new File(cacheDir, "img_" + it.id + ".jpg");
                if (f.isFile() && f.length() > 512) {
                    Bitmap b = decodeCapped(f, null, 720);
                    if (b != null) {
                        synchronized (bannersLru) { bannersLru.put(it.id, b); }
                        it.banner = b;
                        onChanged.run();
                        return;
                    }
                }
                byte[] raw = httpGetBytes(it.imageUrl);
                if (raw != null && raw.length > 512) {
                    Bitmap b = decodeCapped(null, raw, 720);
                    if (b != null) {
                        try (FileOutputStream fo = new FileOutputStream(f)) { fo.write(raw); } catch (java.io.IOException noDisk) { f.delete(); }
                        synchronized (bannersLru) { bannersLru.put(it.id, b); }
                        it.banner = b;
                        onChanged.run();
                    }
                }
            } catch (Throwable ignored) {
            } finally {
                imgFetching.remove(it.id);
            }
        });
    }

    private static Item parseListJson(JSONObject o, String forcedCat) {
        if (o == null) return null;
        String id = o.optString("apps_id", "").trim();
        String name = o.optString("name", "").trim();
        if (id.isEmpty() || name.isEmpty()) return null;
        Item it = new Item();
        it.id = id;
        it.name = name;
        String pkg = o.optString("packagename", "");
        it.pkg = "null".equals(pkg) ? "" : pkg;
        it.publisher = "SideQuest";
        it.priceFormatted = "Free";
        it.priceNum = 0;
        it.hasDirectApk = o.optBoolean("has_apk", true);
        it.downloads = o.optInt("downloads", 0);
        it.rating = (float) o.optDouble("rating", 4.5);
        if (it.rating <= 0f) it.rating = 4.5f;
        it.imageUrl = o.optString("image_url", "");
        String sum = o.optString("summary", "").trim();
        it.desc = cleanMarkdown(sum);
        String ext = o.optString("external_listing_url", "");
        String oc = o.optString("oculus_url", "");
        it.webUrl = (!oc.isEmpty() && !"null".equals(oc)) ? oc : (!ext.isEmpty() && !"null".equals(ext) ? ext : ("https://sidequestvr.com/app/" + id));
        String rd = o.optString("created_at", "");
        it.releaseDate = rd.length() >= 10 ? rd.substring(0, 10) : "Available Now";

        String low = (name + " " + sum).toLowerCase(Locale.ROOT);
        inferGenres(it, low);
        it.coop = low.contains("co-op") || low.contains("coop") || low.contains("team");
        it.multiplayer = it.coop || low.contains("multiplayer") || low.contains("pvp") || low.contains("online") || low.contains("friends");
        it.sitting = true;
        it.standing = true;
        it.roomscale = low.contains("roomscale") || low.contains("shooter") || low.contains("action") || low.contains("rhythm");
        it.comfort = (low.contains("racing") || low.contains("flight") || low.contains("intense") || low.contains("roller")) ? "Moderate" : "Comfortable";

        int catId = o.optInt("app_categories_id", 1);
        if (forcedCat != null) it.category = forcedCat;
        else if (catId == 2 || low.contains("utility") || low.contains("launcher") || low.contains("browser") || low.contains("tool")) it.category = "Apps";
        else if (catId == 3 || low.contains("video") || low.contains("cinema") || low.contains("media") || low.contains("relax")) it.category = "Entertainment";
        else it.category = "Games";
        return it;
    }

    private static void inferGenres(Item it, String low) {
        String[][] map = {
                {"Action", "action", "fight", "combat", "slash", "sword"},
                {"Shooter", "shoot", "gun", "fps", "sniper", "zombie"},
                {"Arcade", "arcade", "retro", "classic", "score"},
                {"Adventure", "adventure", "quest", "explore", "story"},
                {"Simulation", "sim", "flight", "driving", "racing"},
                {"Puzzle", "puzzle", "escape", "logic", "physics"},
                {"Rhythm", "rhythm", "music", "beat", "dance"},
                {"Social", "social", "chat", "hangout", "multiplayer"},
                {"Sports", "sport", "golf", "boxing", "tennis"},
                {"Survival", "surviv", "horror", "craft", "scary"},
                {"Media", "video", "movie", "player", "cinema"},
                {"Utilities", "utility", "tool", "launcher", "file"}
        };
        for (String[] row : map) {
            for (int i = 1; i < row.length; i++) {
                if (low.contains(row[i])) { it.genres.add(row[0]); break; }
            }
            if (it.genres.size() >= 2) break;
        }
        if (it.genres.isEmpty()) it.genres.add("VR");
    }

    private static String cleanMarkdown(String s) {
        if (s == null || s.isEmpty() || "null".equals(s)) return "";
        return s.replaceAll("!\\[[^\\]]*\\]\\([^)]*\\)", "")
                .replaceAll("\\[([^\\]]+)\\]\\([^)]*\\)", "$1")
                .replaceAll("(?m)^#+\\s*", "")
                .replace("**", "").replace("__", "")
                .replaceAll("\\n{3,}", "\n\n").trim();
    }

    private static JSONObject toJson(Item it) throws Exception {
        JSONObject o = new JSONObject();
        o.put("id", it.id); o.put("name", it.name); o.put("pkg", it.pkg); o.put("pub", it.publisher);
        o.put("pf", it.priceFormatted); o.put("pn", it.priceNum); o.put("desc", it.desc);
        o.put("rd", it.releaseDate); o.put("sz", it.sizeFormatted); o.put("img", it.imageUrl);
        o.put("cat", it.category); o.put("apk", it.apkUrl); o.put("web", it.webUrl);
        o.put("dapk", it.hasDirectApk); o.put("dl", it.downloads);
        o.put("mp", it.multiplayer); o.put("coop", it.coop);
        o.put("sit", it.sitting); o.put("std", it.standing); o.put("rm", it.roomscale);
        o.put("cmf", it.comfort == null ? "Comfortable" : it.comfort); o.put("rat", it.rating);
        JSONArray ga = new JSONArray();
        for (String g : it.genres) ga.put(g);
        o.put("g", ga);
        return o;
    }

    private static Item fromCacheJson(JSONObject o) {
        if (o == null) return null;
        String id = o.optString("id"), name = o.optString("name");
        if (id.isEmpty() || name.isEmpty()) return null;
        Item it = new Item();
        it.id = id; it.name = name; it.pkg = o.optString("pkg"); it.publisher = o.optString("pub", "SideQuest");
        it.priceFormatted = o.optString("pf", "Free"); it.priceNum = o.optDouble("pn", 0);
        it.desc = o.optString("desc"); it.releaseDate = o.optString("rd");
        it.sizeFormatted = o.optString("sz"); it.imageUrl = o.optString("img");
        it.category = o.optString("cat", "Games");
        it.apkUrl = o.optString("apk", ""); it.webUrl = o.optString("web", "");
        it.hasDirectApk = o.optBoolean("dapk", true); it.downloads = o.optInt("dl", 0);
        it.multiplayer = o.optBoolean("mp"); it.coop = o.optBoolean("coop");
        it.sitting = o.optBoolean("sit", true); it.standing = o.optBoolean("std", true); it.roomscale = o.optBoolean("rm", true);
        it.comfort = o.optString("cmf", "Comfortable"); it.rating = (float) o.optDouble("rat", 4.5);
        JSONArray ga = o.optJSONArray("g");
        if (ga != null) for (int i = 0; i < ga.length(); i++) it.genres.add(ga.optString(i));
        return it;
    }

    private void loadCacheAndWishlist() {
        try {
            File f = new File(cacheDir, "catalog.json");
            if (f.isFile()) {
                JSONArray arr = new JSONArray(new String(readAll(f), StandardCharsets.UTF_8));
                ArrayList<Item> list = new ArrayList<>();
                for (int i = 0; i < arr.length(); i++) {
                    Item it = fromCacheJson(arr.optJSONObject(i));
                    if (it != null) { byId.put(it.id, it); list.add(it); }
                }
                catalog = list;
            }
        } catch (Throwable ignored) { }
        try {
            String wl = prefs.getString("store_sq_wishlist", "");
            if (!wl.isEmpty()) {
                JSONArray arr = new JSONArray(wl);
                synchronized (wishlist) {
                    for (int i = 0; i < arr.length(); i++) {
                        Item it = fromCacheJson(arr.optJSONObject(i));
                        if (it != null) { wishlist.put(it.id, it); byId.putIfAbsent(it.id, it); }
                    }
                }
            }
        } catch (Throwable ignored) { }
    }

    private synchronized void saveCatalogCache() {
        try {
            JSONArray arr = new JSONArray();
            for (Item it : catalog) arr.put(toJson(it));
            try (FileOutputStream fo = new FileOutputStream(new File(cacheDir, "catalog.json"))) {
                fo.write(arr.toString().getBytes(StandardCharsets.UTF_8));
            }
        } catch (Throwable ignored) { }
    }

    private void saveWishlist() {
        try {
            JSONArray arr = new JSONArray();
            synchronized (wishlist) {
                for (Item it : wishlist.values()) arr.put(toJson(it));
            }
            prefs.edit().putString("store_sq_wishlist", arr.toString()).apply();
        } catch (Throwable ignored) { }
    }

    private static byte[] readAll(File f) throws Exception {
        try (FileInputStream in = new FileInputStream(f); ByteArrayOutputStream out = new ByteArrayOutputStream()) {
            byte[] buf = new byte[8192]; int r;
            while ((r = in.read(buf)) != -1) out.write(buf, 0, r);
            return out.toByteArray();
        }
    }

    private static byte[] httpGetBytes(String u) {
        try {
            HttpURLConnection c = (HttpURLConnection) new URL(u).openConnection();
            c.setConnectTimeout(7000);
            c.setReadTimeout(10_000);
            c.setRequestProperty("User-Agent", "Mozilla/5.0 (Linux; Android 12; Quest 2) AppleWebKit/537.36");
            if (c.getResponseCode() != 200) return null;
            try (InputStream in = c.getInputStream(); ByteArrayOutputStream out = new ByteArrayOutputStream()) {
                byte[] buf = new byte[8192]; int r;
                while ((r = in.read(buf)) != -1) out.write(buf, 0, r);
                return out.toByteArray();
            }
        } catch (Throwable ignored) { return null; }
    }

    private static String httpGetString(String u) {
        byte[] b = httpGetBytes(u);
        return b == null ? null : new String(b, StandardCharsets.UTF_8);
    }
}
