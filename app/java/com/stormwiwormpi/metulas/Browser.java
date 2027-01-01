package com.stormwiwormpi.metulas;

import android.app.Activity;
import android.app.DownloadManager;
import android.content.Context;
import android.content.SharedPreferences;
import android.graphics.Bitmap;
import android.net.Uri;
import android.os.Environment;
import android.view.KeyCharacterMap;
import android.view.KeyEvent;
import android.view.View;
import android.webkit.CookieManager;
import android.webkit.JavascriptInterface;
import android.webkit.PermissionRequest;
import android.webkit.URLUtil;
import android.webkit.WebChromeClient;
import android.webkit.WebResourceRequest;
import android.webkit.WebResourceResponse;
import android.webkit.WebSettings;
import android.webkit.WebStorage;
import android.webkit.WebView;
import android.webkit.WebViewClient;
import android.widget.FrameLayout;

import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;
import java.util.Locale;

/**
 * The port's Browser (Oculus Browser of 2022: tabs, back / reload, address field, bookmarks, history, downloads,
 * zoom). Real Chromium WebViews run offscreen on one virtual display; only the selected tab is visible.
 */
final class Browser {
    static final String NEW_TAB = "https://metulas.local/browser/newtab.html";
    static final String NEW_TAB_PRIVATE = "https://metulas.local/browser/newtab_private.html";

    static boolean isNewTab(String url) {
        return url == null || url.startsWith(NEW_TAB) || url.startsWith(NEW_TAB_PRIVATE);
    }

    static final class Tab {
        WebView web;                                // UI thread
        volatile String url = NEW_TAB, title = "New Tab";
        volatile int progress;
        volatile boolean canBack, canForward, loading, isPrivate, hasWebXr;
        volatile Bitmap icon;
    }

    static final int XR_W = 2048, XR_H = 1024; // 1024x1024 per eye: crisp 1:1 hardware pixels + fast 60-72fps on Adreno 650

    interface XrHandler {
        void onWebXrState(boolean active);
        android.view.Surface getWebXrSurface(int w, int h);
    }

    final Offscreen view;
    private final Activity act;
    private final Runnable onChange;
    private final XrHandler xrHandler;
    private final SharedPreferences prefs;
    private FrameLayout root;                       // UI thread
    private View fsVideoView;
    private WebChromeClient.CustomViewCallback fsVideoCb;
    final List<Tab> tabs = new java.util.concurrent.CopyOnWriteArrayList<>();
    volatile int current;
    volatile int zoom = 100;
    volatile boolean desktopMode = true;
    volatile boolean xrActive = false;
    private volatile int vw, vh;   // page size inside the offscreen display (the window's size)
    private volatile float spX = 0f, spY = 0f, spZ = -1.2f;
    private volatile boolean spMono = false;
    private volatile long lastSpatialPush = 0;
    private volatile String latestPoseCsv = "";
    volatile int lastCompletedSeq = 0;
    private final String webXrRuntimeJs;

    private static String loadAssetText(Activity act, String path) {
        try {
            return new String(AssetVault.readAsset(act, path), java.nio.charset.StandardCharsets.UTF_8);
        } catch (Throwable e) {
            return "";
        }
    }

    // Web Audio HRTF 3D spatializer: attaches to same-origin / MSE blob: media (YouTube, Twitch, etc.)
    // so Browser audio tracks the 3D window's real position relative to your head.
    private static final String SPATIAL_JS =
            "(function(){"
          + "if(window.__metulasSpatial)return;"
          + "var S={ctx:null,panner:null,x:0,y:0,z:-1.2,mono:false,wired:new WeakSet()};"
          + "function ensure(){"
          + "  if(S.ctx)return S.ctx;"
          + "  var AC=window.AudioContext||window.webkitAudioContext;if(!AC)return null;"
          + "  S.ctx=new AC();"
          + "  S.panner=S.ctx.createPanner();"
          + "  S.panner.panningModel='HRTF';"
          + "  S.panner.distanceModel='inverse';"
          + "  S.panner.refDistance=0.8;"
          + "  S.panner.maxDistance=12;"
          + "  S.panner.rolloffFactor=0.65;"
          + "  S.panner.coneInnerAngle=360;"
          + "  S.panner.connect(S.ctx.destination);"
          + "  applyPos();"
          + "  return S.ctx;"
          + "}"
          + "function applyPos(){"
          + "  if(!S.panner||!S.ctx)return;"
          + "  var t=S.ctx.currentTime;"
          + "  var px=S.mono?0:S.x, py=S.mono?0:S.y, pz=S.mono?-1.0:S.z;"
          + "  try{"
          + "    S.panner.positionX.setTargetAtTime(px,t,0.03);"
          + "    S.panner.positionY.setTargetAtTime(py,t,0.03);"
          + "    S.panner.positionZ.setTargetAtTime(pz,t,0.03);"
          + "  }catch(e){try{S.panner.setPosition(px,py,pz);}catch(e2){}}"
          + "}"
          + "function canSpatialize(el){"
          + "  var src=el.currentSrc||el.src||'';"
          + "  if(!src)return false;"
          + "  if(src.indexOf('blob:')===0||src.indexOf('data:')===0)return true;"
          + "  if(el.crossOrigin)return true;"
          + "  try{return new URL(src,location.href).origin===location.origin;}catch(e){return false;}"
          + "}"
          + "function wire(el){"
          + "  if(!el||S.wired.has(el)||!canSpatialize(el))return;"
          + "  try{"
          + "    var c=ensure();if(!c)return;"
          + "    var src=c.createMediaElementSource(el);"
          + "    src.connect(S.panner);"
          + "    S.wired.add(el);"
          + "    if(c.state==='suspended')c.resume();"
          + "  }catch(e){}"
          + "}"
          + "function scan(){document.querySelectorAll('video,audio').forEach(wire);}"
          + "document.addEventListener('play',function(e){wire(e.target);if(S.ctx&&S.ctx.state==='suspended')S.ctx.resume();},true);"
          + "document.addEventListener('loadeddata',function(e){wire(e.target);},true);"
          + "new MutationObserver(scan).observe(document.documentElement||document,{childList:true,subtree:true});"
          + "scan();"
          + "S.setPos=function(x,y,z,m){S.x=x;S.y=y;S.z=z;S.mono=!!m;applyPos();};"
          + "window.__metulasSpatial=S;"
          + "})();";

    void setSpatialPos(float x, float y, float z, boolean mono) {
        long now = android.os.SystemClock.uptimeMillis();
        if (Math.abs(x - spX) < 0.02f && Math.abs(y - spY) < 0.02f && Math.abs(z - spZ) < 0.02f && mono == spMono) return;
        if (now - lastSpatialPush < 40) return;
        lastSpatialPush = now;
        spX = x; spY = y; spZ = z; spMono = mono;
        final Tab cur = tab();
        if (cur == null || cur.web == null) return;
        final String js = String.format(Locale.US, "if(window.__metulasSpatial)window.__metulasSpatial.setPos(%.3f,%.3f,%.3f,%s);",
                x, y, z, mono ? "true" : "false");
        view.runOnUi(() -> {
            if (cur.web != null) cur.web.evaluateJavascript(js, null);
        });
    }

    Browser(Activity act, int w, int h, Runnable onChange, XrHandler xrHandler, String start) {
        this.act = act;
        this.onChange = onChange;
        this.xrHandler = xrHandler;
        this.webXrRuntimeJs = loadAssetText(act, "browser/webxr_runtime.js");
        prefs = act.getSharedPreferences("v40shell", Context.MODE_PRIVATE);
        zoom = prefs.getInt("browser_zoom", 100);
        desktopMode = prefs.getBoolean("browser_desktop", true);
        view = new Offscreen(act, w, h, onChange);
        vw = 1536;
        vh = h;
        view.show(ctx -> {
            root = new FrameLayout(ctx);
            return root;
        });
        newTab(start);
    }

    Tab tab() {
        List<Tab> t = tabs;
        if (t.isEmpty()) return null;
        return t.get(Math.max(0, Math.min(t.size() - 1, current)));
    }

    void newTab(String url) { newTab(url, false); }

    void newTab(String url, boolean isPrivate) {
        final Tab t = new Tab();
        t.isPrivate = isPrivate;
        t.url = (url != null && !url.isEmpty()) ? url : (isPrivate ? NEW_TAB_PRIVATE : NEW_TAB);
        if (isPrivate && isNewTab(t.url)) t.title = "Private Mode";
        tabs.add(t);
        current = tabs.size() - 1;
        final String first = t.url;
        view.runOnUi(() -> {
            if (root == null) { view.runOnUi(() -> createWeb(t, first)); return; }
            createWeb(t, first);
        });
        onChange.run();
    }

    private String userAgentFor(WebSettings s) {
        if (desktopMode) {
            return "Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/537.36 (KHTML, like Gecko) OculusBrowser/23.0.0.1.38.396523192 SamsungBrowser/4.0 Chrome/104.0.5112.111 VR Safari/537.36";
        }
        return "Mozilla/5.0 (Linux; Android 10; Quest 2) AppleWebKit/537.36 (KHTML, like Gecko) OculusBrowser/23.0.0.1.38.396523192 SamsungBrowser/4.0 Chrome/104.0.5112.111 Mobile VR Safari/537.36";
    }

    void toggleDesktopMode() {
        desktopMode = !desktopMode;
        prefs.edit().putBoolean("browser_desktop", desktopMode).apply();
        view.runOnUi(() -> {
            for (Tab t : tabs) {
                if (t.web != null) t.web.getSettings().setUserAgentString(userAgentFor(t.web.getSettings()));
            }
            Tab cur = tab();
            if (cur != null && cur.web != null && !isNewTab(cur.url)) cur.web.reload();
        });
        onChange.run();
    }

    /** v57 and v50 share the teal look. */
    private boolean tealMenu() {
        int v = prefs.getInt("menu_ver", 0);
        return v == 1 || v == 7;
    }

    void refreshTheme() {
        final int bg = tealMenu()
                ? (prefs.getInt("theme", 0) == 1 ? 0xFFD9E0E7 : 0xFF1C2B33)
                : (prefs.getInt("theme", 0) == 1 ? 0xFFC7C7C7 : 0xFF232323);
        view.runOnUi(() -> {
            for (Tab t : tabs) {
                if (t.web != null) {
                    t.web.setBackgroundColor(isNewTab(t.url) ? bg : 0xFFFFFFFF);
                    if (isNewTab(t.url)) {
                        t.web.evaluateJavascript("if(window.loadMyStuff)loadMyStuff();", null);
                    }
                }
            }
        });
        onChange.run();
    }

    void goHome() {
        Tab t = tab();
        go(t != null && t.isPrivate ? NEW_TAB_PRIVATE : NEW_TAB);
    }

    void triggerPageVr(final Runnable onNotFound) {
        final Tab cur = tab();
        if (cur == null || cur.web == null || isNewTab(cur.url)) {
            if (onNotFound != null) onNotFound.run();
            return;
        }
        view.runOnUi(() -> {
            if (cur.web == null) return;
            cur.web.evaluateJavascript(webXrRuntimeJs, null);
            cur.web.evaluateJavascript("window.__metulasTryEnterVr ? window.__metulasTryEnterVr() : 'none'", res -> {
                if (onNotFound != null && (res == null || res.contains("none"))) onNotFound.run();
            });
        });
    }

    void exitVr() {
        xrActive = false;
        view.exitXrMode();
        view.runOnUi(() -> {
            for (Tab t : tabs) if (t.web != null) t.web.setLayoutParams(new FrameLayout.LayoutParams(vw, vh));
            Tab cur = tab();
            if (cur != null && cur.web != null) cur.web.evaluateJavascript("if(window.__metulasXrEnd)window.__metulasXrEnd();", null);
        });
        if (xrHandler != null) xrHandler.onWebXrState(false);
        onChange.run();
    }

    /** Called lock-free on the OpenXR render thread; WebXR JS polls this synchronously inside rAF with zero IPC queue lag. */
    void updateXrPose(int seq, float[] pose) {
        if (pose == null || pose.length < 73) return;
        StringBuilder sb = new StringBuilder(500);
        sb.append(seq);
        for (int i = 0; i < 73; i++) {
            sb.append(',');
            float v = pose[i];
            if (Float.isNaN(v) || Float.isInfinite(v)) v = 0f;
            sb.append(Math.round(v * 10000f) / 10000f);
        }
        latestPoseCsv = sb.toString();
    }

    void clearHistory() {
        prefs.edit().remove("browser_history").apply();
        onChange.run();
    }

    private final class XrBridge {
        private final Tab owner;
        XrBridge(Tab owner) { this.owner = owner; }
        @JavascriptInterface public void markXr() {
            if (!owner.hasWebXr) { owner.hasWebXr = true; onChange.run(); }
        }
        @JavascriptInterface public String pollPose() {
            return latestPoseCsv;
        }
        @JavascriptInterface public void onFrameDone(int seq) {
            if (seq > 0) lastCompletedSeq = seq;
        }
        @JavascriptInterface public void onSessionStart(String mode) {
            lastCompletedSeq = 0;
            xrActive = true;
            owner.hasWebXr = true;
            android.view.Surface surf = xrHandler != null ? xrHandler.getWebXrSurface(XR_W, XR_H) : null;
            if (surf != null) {
                view.enterXrMode(surf, XR_W, XR_H);
                view.runOnUi(() -> {
                    if (owner.web != null) owner.web.setLayoutParams(new FrameLayout.LayoutParams(XR_W, XR_H));
                });
            }
            if (xrHandler != null) xrHandler.onWebXrState(true);
            onChange.run();
        }
        @JavascriptInterface public void onSessionEnd() {
            xrActive = false;
            view.exitXrMode();
            view.runOnUi(() -> {
                if (owner.web != null) owner.web.setLayoutParams(new FrameLayout.LayoutParams(vw, vh));
            });
            if (xrHandler != null) xrHandler.onWebXrState(false);
            onChange.run();
        }
        @JavascriptInterface public void enterVr(String url) {
            if (url != null && url.startsWith("http")) {
                view.runOnUi(() -> { if (owner.web != null) owner.web.loadUrl(url); });
            } else {
                triggerPageVr(null);
            }
        }
        @JavascriptInterface public String getNtpState() {
            try {
                org.json.JSONObject o = new org.json.JSONObject();
                o.put("theme", prefs.getInt("theme", 0));
                o.put("v57", tealMenu());
                org.json.JSONArray h = new org.json.JSONArray();
                for (String[] e : list(prefs, "browser_history")) {
                    org.json.JSONArray row = new org.json.JSONArray();
                    row.put(e[0]); row.put(e[1]); h.put(row);
                }
                o.put("history", h);
                org.json.JSONArray b = new org.json.JSONArray();
                for (String[] e : list(prefs, "browser_bookmarks")) {
                    org.json.JSONArray row = new org.json.JSONArray();
                    row.put(e[0]); row.put(e[1]); b.put(row);
                }
                o.put("bookmarks", b);
                o.put("saved", new org.json.JSONArray());
                return o.toString();
            } catch (Throwable e) {
                return "{\"theme\":0,\"history\":[],\"bookmarks\":[],\"saved\":[]}";
            }
        }
    }

    private void createWeb(Tab t, String first) {
        if (root == null) return;
        WebView web = new WebView(root.getContext());
        web.setBackgroundColor(tealMenu()
                ? (prefs.getInt("theme", 0) == 1 ? 0xFFD9E0E7 : 0xFF1C2B33)
                : (prefs.getInt("theme", 0) == 1 ? 0xFFC7C7C7 : 0xFF232323));
        try { web.setRendererPriorityPolicy(WebView.RENDERER_PRIORITY_IMPORTANT, false); } catch (Throwable ignored) { }
        web.setLayerType(View.LAYER_TYPE_HARDWARE, null);
        WebSettings s = web.getSettings();
        s.setJavaScriptEnabled(true);
        s.setDomStorageEnabled(true);
        s.setDatabaseEnabled(true);
        s.setMediaPlaybackRequiresUserGesture(false);
        s.setUseWideViewPort(true);
        s.setLoadWithOverviewMode(true);
        s.setSupportZoom(true);
        s.setBuiltInZoomControls(true);
        s.setDisplayZoomControls(false);
        s.setSupportMultipleWindows(true);
        s.setJavaScriptCanOpenWindowsAutomatically(true);
        s.setMixedContentMode(WebSettings.MIXED_CONTENT_COMPATIBILITY_MODE);
        s.setTextZoom(zoom);
        s.setUserAgentString(userAgentFor(s));
        CookieManager cm = CookieManager.getInstance();
        cm.setAcceptCookie(!t.isPrivate);
        cm.setAcceptThirdPartyCookies(web, !t.isPrivate);
        web.addJavascriptInterface(new XrBridge(t), "MetulasXR");
        web.setWebViewClient(new WebViewClient() {
            @Override public WebResourceResponse shouldInterceptRequest(WebView v, WebResourceRequest r) {
                // Decrypt M4X1-protected browser HTML/JS/image assets transparently for WebView via virtual HTTPS origin!
                try {
                    if (r != null && r.getUrl() != null) {
                        String uStr = r.getUrl().toString();
                        String rel = null;
                        if (uStr.startsWith("https://metulas.local/")) rel = uStr.substring("https://metulas.local/".length());
                        else if (uStr.startsWith("file:///android_asset/")) rel = uStr.substring("file:///android_asset/".length());
                        if (rel != null) {
                            int q = rel.indexOf('?');
                            if (q >= 0) rel = rel.substring(0, q);
                            int h = rel.indexOf('#');
                            if (h >= 0) rel = rel.substring(0, h);
                            byte[] dec = AssetVault.readAsset(act, rel);
                            String lowRel = rel.toLowerCase(Locale.ROOT);
                            String mime = lowRel.endsWith(".html") ? "text/html"
                                    : lowRel.endsWith(".js") ? "application/javascript"
                                    : lowRel.endsWith(".css") ? "text/css"
                                    : lowRel.endsWith(".png") ? "image/png"
                                    : (lowRel.endsWith(".jpg") || lowRel.endsWith(".jpeg")) ? "image/jpeg"
                                    : lowRel.endsWith(".svg") ? "image/svg+xml"
                                    : "application/octet-stream";
                            String enc = (mime.startsWith("text/") || mime.contains("javascript")) ? "UTF-8" : null;
                            java.util.Map<String, String> respH = new java.util.HashMap<>();
                            respH.put("Access-Control-Allow-Origin", "*");
                            respH.put("Cache-Control", "no-store");
                            return new WebResourceResponse(mime, enc, 200, "OK", respH, new java.io.ByteArrayInputStream(dec));
                        }
                    }
                } catch (Throwable ignored) { }
                // Inject our WebXR 1.0 runtime into embedded game iframes (itch.io, HeyVR, Construct Arcade, etc.)
                // BEFORE any game scripts run, so cross-origin WebXR games detect navigator.xr natively!
                try {
                    if (r != null && !r.isForMainFrame() && "GET".equalsIgnoreCase(r.getMethod()) && !webXrRuntimeJs.isEmpty()) {
                        Uri u = r.getUrl();
                        String url = u != null ? u.toString() : "";
                        String low = url.toLowerCase(Locale.ROOT);
                        java.util.Map<String, String> hdrs = r.getRequestHeaders();
                        String accept = hdrs != null ? hdrs.get("Accept") : null;
                        boolean isHtmlReq = accept != null && accept.contains("text/html");
                        boolean isGameHost = low.contains("itch.zone") || low.contains("hwcdn.net") || low.contains("heyvr.io")
                                || low.contains("constructarcade") || low.contains("playcanvas") || low.contains("simmer.io")
                                || low.contains("crazygames") || low.contains("poki") || low.contains("webxr")
                                || low.contains("sketchfab") || low.contains("viverse") || low.contains("github.io");
                        if (url.startsWith("http") && (isGameHost && (isHtmlReq || low.endsWith(".html") || low.endsWith("/") || low.contains("/html/")))) {
                            java.net.HttpURLConnection c = (java.net.HttpURLConnection) new java.net.URL(url).openConnection();
                            c.setConnectTimeout(6000);
                            c.setReadTimeout(8000);
                            c.setInstanceFollowRedirects(true);
                            if (hdrs != null) {
                                for (java.util.Map.Entry<String, String> e : hdrs.entrySet()) {
                                    if (!"Accept-Encoding".equalsIgnoreCase(e.getKey())) c.setRequestProperty(e.getKey(), e.getValue());
                                }
                            }
                            String cookie = CookieManager.getInstance().getCookie(url);
                            if (cookie != null && !cookie.isEmpty()) c.setRequestProperty("Cookie", cookie);
                            int code = c.getResponseCode();
                            String ct = c.getContentType();
                            if (code >= 200 && code < 300 && ct != null && ct.toLowerCase(Locale.ROOT).contains("text/html")) {
                                java.io.ByteArrayOutputStream bo = new java.io.ByteArrayOutputStream();
                                try (java.io.InputStream in = c.getInputStream()) {
                                    byte[] buf = new byte[8192]; int n;
                                    while ((n = in.read(buf)) != -1) bo.write(buf, 0, n);
                                }
                                String html = bo.toString("UTF-8");
                                String tag = "<script>" + webXrRuntimeJs + "</script>";
                                int hi = html.toLowerCase(Locale.ROOT).indexOf("<head");
                                String outHtml;
                                if (hi >= 0) {
                                    int gt = html.indexOf('>', hi);
                                    outHtml = gt > 0 ? (html.substring(0, gt + 1) + tag + html.substring(gt + 1)) : (tag + html);
                                } else outHtml = tag + html;
                                java.util.Map<String, String> respH = new java.util.HashMap<>();
                                respH.put("Access-Control-Allow-Origin", "*");
                                return new WebResourceResponse("text/html", "UTF-8", 200, "OK", respH,
                                        new java.io.ByteArrayInputStream(outHtml.getBytes(java.nio.charset.StandardCharsets.UTF_8)));
                            }
                            c.disconnect();
                        }
                    }
                } catch (Throwable ignored) { }
                return super.shouldInterceptRequest(v, r);
            }
            @Override public boolean shouldOverrideUrlLoading(WebView v, WebResourceRequest r) {
                Uri u = r.getUrl();
                String sc = u == null ? null : u.getScheme();
                if (sc != null && !sc.startsWith("http") && !sc.equals("about") && !sc.equals("data") && !sc.equals("file") && !sc.equals("blob")) {
                    if (sc.equals("webxr") || sc.equals("oculusbrowser")) {
                        String raw = u.toString();
                        String target = raw.replaceFirst("^(webxr|oculusbrowser)://", "https://");
                        v.loadUrl(target);
                        return true;
                    }
                    if (sc.equals("intent")) {
                        try {
                            android.content.Intent parsed = android.content.Intent.parseUri(u.toString(), android.content.Intent.URI_INTENT_SCHEME);
                            String fb = parsed.getStringExtra("browser_fallback_url");
                            if (fb != null && fb.startsWith("http")) { v.loadUrl(fb); return true; }
                            if (act.getPackageManager().resolveActivity(parsed, 0) != null) {
                                parsed.addFlags(android.content.Intent.FLAG_ACTIVITY_NEW_TASK);
                                Shell.pauseMetaForSystemDialog(30_000);
                                act.startActivity(parsed);
                            }
                        } catch (Throwable ignored) { }
                        return true;
                    }
                    if (sc.equals("oculusstore") || sc.equals("oculus.store") || sc.equals("oculus")) {
                        try {
                            android.content.Intent in = new android.content.Intent(android.content.Intent.ACTION_VIEW, u).addFlags(android.content.Intent.FLAG_ACTIVITY_NEW_TASK);
                            if (act.getPackageManager().resolveActivity(in, 0) != null) {
                                Shell.pauseMetaForSystemDialog(15_000);
                                act.startActivity(in);
                            }
                        } catch (Throwable ignored) { }
                    }
                    return true;
                }
                return false;
            }
            @Override public void onReceivedError(WebView v, WebResourceRequest r, android.webkit.WebResourceError err) {
                if (r != null && r.isForMainFrame() && r.getUrl() != null) {
                    String s = r.getUrl().toString();
                    if (s.startsWith("oculusstore://") || s.startsWith("oculus.store://")) {
                        v.stopLoading();
                        if (v.canGoBack()) v.goBack();
                    }
                }
            }
            @Override public void onPageStarted(WebView v, String u, Bitmap fav) {
                if (xrActive) { xrActive = false; if (xrHandler != null) xrHandler.onWebXrState(false); }
                t.loading = true; t.icon = null; t.hasWebXr = false;
                update(t, v, u);
                if (u != null && u.startsWith("http") && !isNewTab(u) && !webXrRuntimeJs.isEmpty()) v.evaluateJavascript(webXrRuntimeJs, null);
            }
            @Override public void onPageCommitVisible(WebView v, String u) {
                if (u != null && u.startsWith("http") && !isNewTab(u)) v.setBackgroundColor(0xFFFFFFFF);     // pages without a colour of their own count on white
                if (u != null && u.startsWith("http") && !isNewTab(u) && !webXrRuntimeJs.isEmpty()) v.evaluateJavascript(webXrRuntimeJs, null);
            }
            @Override public void onPageFinished(WebView v, String u) {
                t.loading = false;
                update(t, v, u);
                if (u != null && u.startsWith("http") && !isNewTab(u)) {
                    if (!t.isPrivate) addHistory(t.title, u);
                    if (!webXrRuntimeJs.isEmpty()) v.evaluateJavascript(webXrRuntimeJs, null);
                    v.evaluateJavascript(SPATIAL_JS, null);
                    String initPos = String.format(Locale.US, "if(window.__metulasSpatial)window.__metulasSpatial.setPos(%.3f,%.3f,%.3f,%s);",
                            spX, spY, spZ, spMono ? "true" : "false");
                    v.evaluateJavascript(initPos, null);
                }
            }
            @Override public void doUpdateVisitedHistory(WebView v, String u, boolean reload) { update(t, v, u); }
        });
        web.setWebChromeClient(new WebChromeClient() {
            @Override public void onProgressChanged(WebView v, int p) { t.progress = p; onChange.run(); }
            @Override public void onReceivedTitle(WebView v, String ti) { if (ti != null) t.title = ti; onChange.run(); }
            @Override public void onReceivedIcon(WebView v, Bitmap ic) { t.icon = ic; onChange.run(); }
            @Override public void onPermissionRequest(PermissionRequest req) {
                try { req.grant(req.getResources()); } catch (Throwable ignored) { }
            }
            @Override public void onShowCustomView(View view2, CustomViewCallback callback) {
                if (fsVideoView != null) {
                    try { callback.onCustomViewHidden(); } catch (Throwable ignored) { }
                    return;
                }
                fsVideoView = view2;
                fsVideoCb = callback;
                if (root != null) {
                    view2.setBackgroundColor(0xFF000000);
                    root.addView(view2, new FrameLayout.LayoutParams(
                            FrameLayout.LayoutParams.MATCH_PARENT, FrameLayout.LayoutParams.MATCH_PARENT));
                    view2.bringToFront();
                }
                onChange.run();
            }
            @Override public void onHideCustomView() {
                if (fsVideoView != null && root != null) {
                    root.removeView(fsVideoView);
                }
                fsVideoView = null;
                if (fsVideoCb != null) {
                    try { fsVideoCb.onCustomViewHidden(); } catch (Throwable ignored) { }
                    fsVideoCb = null;
                }
                onChange.run();
            }
            @Override public boolean onCreateWindow(WebView v, boolean isDialog, boolean isUserGesture, android.os.Message resultMsg) {
                WebView.HitTestResult hr = v.getHitTestResult();
                String extra = hr != null ? hr.getExtra() : null;
                if (extra != null && extra.startsWith("http")) {
                    newTab(extra, t.isPrivate);
                    return false;
                }
                // Create a lightweight redirect WebView to capture target URL for window.open()
                WebView tmp = new WebView(v.getContext());
                tmp.setWebViewClient(new WebViewClient() {
                    @Override public boolean shouldOverrideUrlLoading(WebView tv, WebResourceRequest req) {
                        if (req != null && req.getUrl() != null) newTab(req.getUrl().toString(), t.isPrivate);
                        tv.destroy();
                        return true;
                    }
                });
                ((WebView.WebViewTransport) resultMsg.obj).setWebView(tmp);
                resultMsg.sendToTarget();
                return true;
            }
        });
        web.setDownloadListener((url, ua, disp, mime, len) -> download(url, ua, disp, mime));
        t.web = web;
        root.addView(web, new FrameLayout.LayoutParams(vw, vh));
        web.loadUrl(first);
        showCurrent();
    }

    private void update(Tab t, WebView v, String u) {
        if (u != null) t.url = u;
        t.canBack = v.canGoBack();
        t.canForward = v.canGoForward();
        String ti = v.getTitle();
        if (u != null && u.startsWith(NEW_TAB_PRIVATE)) t.title = "Private Mode";
        else if (u != null && u.startsWith(NEW_TAB)) t.title = "New Tab";
        else if (ti != null && !ti.isEmpty()) t.title = ti;
        onChange.run();
    }

    private void showCurrent() {
        Tab cur = tab();
        for (Tab t : tabs) if (t.web != null) t.web.setVisibility(t == cur ? View.VISIBLE : View.GONE);
        if (cur != null && cur.web != null) cur.web.requestFocus();
    }

    /** The window was resized: the page reflows to w x h. */
    void setViewport(int w, int h) {
        if (w == vw && h == vh) return;
        vw = w;
        vh = h;
        if (xrActive) return;
        view.runOnUi(() -> { for (Tab t : tabs) if (t.web != null && !xrActive) t.web.setLayoutParams(new FrameLayout.LayoutParams(w, h)); });
    }

    void select(int i) {
        current = Math.max(0, Math.min(tabs.size() - 1, i));
        view.runOnUi(this::showCurrent);
        onChange.run();
    }

    /** Closes a tab; returns false when it was the last one. */
    boolean closeTab(int i) {
        if (i < 0 || i >= tabs.size()) return true;
        final Tab t = tabs.remove(i);
        view.runOnUi(() -> { if (t.web != null) { root.removeView(t.web); t.web.destroy(); } });
        if (tabs.isEmpty()) return false;
        current = Math.max(0, Math.min(tabs.size() - 1, current >= i ? current - 1 : current));
        view.runOnUi(this::showCurrent);
        onChange.run();
        return true;
    }

    void closeAllTabs() {
        while (tabs.size() > 1) closeTab(tabs.size() - 1);
        go(NEW_TAB);
    }

    /** Address field input: a URL, a bare domain, or words to search for. */
    void go(String input) {
        String s = input.trim();
        if (s.isEmpty()) return;
        final String target;
        if (s.contains("://")) target = s;
        else if (!s.contains(" ") && s.contains(".") && !s.endsWith(".")) target = "https://" + s;
        else target = "https://www.google.com/search?q=" + Uri.encode(s);
        final Tab t = tab();
        if (t == null) { newTab(target); return; }
        view.runOnUi(() -> { if (t.web != null) t.web.loadUrl(target); });
    }

    void back() { final Tab t = tab(); view.runOnUi(() -> { if (t != null && t.web != null && t.web.canGoBack()) t.web.goBack(); }); }
    void forward() { final Tab t = tab(); view.runOnUi(() -> { if (t != null && t.web != null && t.web.canGoForward()) t.web.goForward(); }); }

    void reload() {
        final Tab t = tab();
        view.runOnUi(() -> { if (t != null && t.web != null) { if (t.loading) t.web.stopLoading(); else t.web.reload(); } });
    }

    void setZoom(int z) {
        zoom = Math.max(50, Math.min(200, z));
        prefs.edit().putInt("browser_zoom", zoom).apply();
        view.runOnUi(() -> { for (Tab t : tabs) if (t.web != null) t.web.getSettings().setTextZoom(zoom); });
        onChange.run();
    }

    void clearBrowsingData() {
        view.runOnUi(() -> {
            CookieManager.getInstance().removeAllCookies(null);
            WebStorage.getInstance().deleteAllData();
            for (Tab t : tabs) if (t.web != null) { t.web.clearCache(true); t.web.clearHistory(); }
        });
        prefs.edit().remove("browser_history").apply();
    }

    // ---- bookmarks and history: "title\turl" lines in the shell's preferences
    static List<String[]> list(SharedPreferences p, String key) {
        ArrayList<String[]> out = new ArrayList<>();
        for (String line : p.getString(key, "").split("\n")) {
            int k = line.indexOf('\t');
            if (k > 0) out.add(new String[]{line.substring(0, k), line.substring(k + 1)});
        }
        return out;
    }

    private static void save(SharedPreferences p, String key, List<String[]> l) {
        StringBuilder b = new StringBuilder();
        for (String[] e : l) b.append(e[0].replace('\n', ' ').replace('\t', ' ')).append('\t').append(e[1]).append('\n');
        p.edit().putString(key, b.toString()).apply();
    }

    private void addHistory(String title, String url) {
        List<String[]> h = list(prefs, "browser_history");
        h.removeIf(e -> e[1].equals(url));
        h.add(0, new String[]{title == null || title.isEmpty() ? url : title, url});
        while (h.size() > 100) h.remove(h.size() - 1);
        save(prefs, "browser_history", h);
    }

    boolean isBookmarked(String url) {
        for (String[] e : list(prefs, "browser_bookmarks")) if (e[1].equals(url)) return true;
        return false;
    }

    /** Adds or removes the current page; returns whether it is bookmarked now. */
    boolean toggleBookmark() {
        Tab t = tab();
        if (t == null || isNewTab(t.url)) return false;
        List<String[]> b = list(prefs, "browser_bookmarks");
        boolean had = b.removeIf(e -> e[1].equals(t.url));
        if (!had) b.add(0, new String[]{t.title, t.url});
        save(prefs, "browser_bookmarks", b);
        onChange.run();
        return !had;
    }

    void removeBookmark(String url) {
        List<String[]> b = list(prefs, "browser_bookmarks");
        b.removeIf(e -> e[1].equals(url));
        save(prefs, "browser_bookmarks", b);
        onChange.run();
    }

    static final class DownloadItem {
        final long id;
        volatile String name;
        final String url;
        volatile String path;
        volatile long downloaded;
        volatile long total = -1;
        volatile boolean done;
        volatile boolean failed;
        volatile String error;
        Downloads.Job job;

        DownloadItem(long id, String name, String url) {
            this.id = id;
            this.name = name;
            this.url = url;
        }

        float fraction() {
            return total > 0 ? Math.max(0f, Math.min(1f, (float) downloaded / (float) total)) : -1f;
        }
    }

    static final java.util.concurrent.CopyOnWriteArrayList<DownloadItem> activeDownloads = new java.util.concurrent.CopyOnWriteArrayList<>();
    static volatile java.util.function.BiConsumer<String, Boolean> onDownloadNotice;

    private static String extractDispositionFilename(String disp) {
        if (disp == null || disp.isEmpty()) return null;
        try {
            // RFC 5987: filename*=UTF-8''My%20Game.apk
            java.util.regex.Matcher mStar = java.util.regex.Pattern.compile(
                    "filename\\*\\s*=\\s*(?:[A-Za-z0-9_\\-]+)?'(?:[A-Za-z0-9_\\-]*)?'([^;\\r\\n]+)",
                    java.util.regex.Pattern.CASE_INSENSITIVE).matcher(disp);
            if (mStar.find()) {
                String v = mStar.group(1).trim().replace("\"", "");
                v = java.net.URLDecoder.decode(v, "UTF-8");
                if (!v.isEmpty()) return v;
            }
            // Standard: filename="My Game.apk" or filename=MyGame.apk
            java.util.regex.Matcher m = java.util.regex.Pattern.compile(
                    "filename\\s*=\\s*\"([^\"]+)\"|filename\\s*=\\s*([^;\\r\\n]+)",
                    java.util.regex.Pattern.CASE_INSENSITIVE).matcher(disp);
            if (m.find()) {
                String v = m.group(1) != null ? m.group(1) : m.group(2);
                if (v != null) {
                    v = v.trim();
                    if (v.contains("%")) {
                        try { v = java.net.URLDecoder.decode(v, "UTF-8"); } catch (Throwable ignored) { }
                    }
                    if (!v.isEmpty()) return v;
                }
            }
        } catch (Throwable ignored) { }
        return null;
    }

    private static String sanitizeDownloadName(String raw) {
        if (raw == null) return null;
        int sl = Math.max(raw.lastIndexOf('/'), raw.lastIndexOf('\\'));
        if (sl >= 0) raw = raw.substring(sl + 1);
        raw = raw.replaceAll("[\\x00-\\x1F\\\\/:*?\"<>|]", "_").trim();
        while (raw.startsWith(".")) raw = raw.substring(1).trim();
        return raw.isEmpty() ? null : raw;
    }

    private static String resolveDownloadFileName(String url, String disposition, String mime) {
        String cand = sanitizeDownloadName(extractDispositionFilename(disposition));
        // Also check response-content-disposition or filename query param (S3 / GitHub / R2 signed URLs)
        if (cand == null && url != null) {
            try {
                Uri u = Uri.parse(url);
                String rcd = u.getQueryParameter("response-content-disposition");
                if (rcd != null) cand = sanitizeDownloadName(extractDispositionFilename(rcd));
                if (cand == null) {
                    String qf = u.getQueryParameter("filename");
                    if (qf != null) cand = sanitizeDownloadName(qf);
                }
                if (cand == null) {
                    String seg = u.getLastPathSegment();
                    if (seg != null && seg.contains(".") && !seg.endsWith(".")) {
                        String s = sanitizeDownloadName(seg);
                        if (s != null && !s.toLowerCase(Locale.ROOT).endsWith(".php")
                                && !s.toLowerCase(Locale.ROOT).endsWith(".html")
                                && !s.toLowerCase(Locale.ROOT).endsWith(".htm")) {
                            cand = s;
                        }
                    }
                }
            } catch (Throwable ignored) { }
        }
        String guessed = null;
        try { guessed = sanitizeDownloadName(URLUtil.guessFileName(url, disposition, mime)); } catch (Throwable ignored) { }
        String name = (cand != null && !cand.isEmpty()) ? cand : guessed;
        if (name == null || name.isEmpty()) name = "download_" + System.currentTimeMillis() + ".bin";

        String lower = name.toLowerCase(Locale.ROOT);
        // Strip spurious ".bin" appended by URLUtil onto real extensions like ".apk.bin" or ".zip.bin"
        if (lower.endsWith(".apk.bin")) name = name.substring(0, name.length() - 4);
        else if (lower.endsWith(".zip.bin")) name = name.substring(0, name.length() - 4);
        else if (lower.endsWith(".obb.bin")) name = name.substring(0, name.length() - 4);
        else if (lower.endsWith(".xapk.bin")) name = name.substring(0, name.length() - 4);

        lower = name.toLowerCase(Locale.ROOT);
        boolean isApkMime = mime != null && mime.toLowerCase(Locale.ROOT).contains("android.package-archive");
        boolean isApkUrl = url != null && url.toLowerCase(Locale.ROOT).contains(".apk");
        if ((isApkMime || isApkUrl) && !lower.endsWith(".apk")) {
            if (lower.endsWith(".bin")) name = name.substring(0, name.length() - 4) + ".apk";
            else name = name + ".apk";
        }
        return name;
    }

    static boolean isApkArchiveFile(java.io.File f) {
        if (f == null || !f.isFile() || f.length() < 100) return false;
        try (java.io.FileInputStream fi = new java.io.FileInputStream(f)) {
            byte[] hdr = new byte[4];
            if (fi.read(hdr) != 4 || hdr[0] != 'P' || hdr[1] != 'K' || hdr[2] != 3 || hdr[3] != 4) return false;
        } catch (Throwable ignored) { return false; }
        try (java.util.zip.ZipFile zf = new java.util.zip.ZipFile(f)) {
            return zf.getEntry("AndroidManifest.xml") != null;
        } catch (Throwable ignored) {
            return false;
        }
    }

    private static java.io.File uniqueDownloadFile(java.io.File dlDir, String name) {
        java.io.File out = new java.io.File(dlDir, name);
        if (out.exists()) {
            int dot = name.lastIndexOf('.');
            String base = dot > 0 ? name.substring(0, dot) : name;
            String ext = dot > 0 ? name.substring(dot) : "";
            for (int n = 1; n < 200 && out.exists(); n++) out = new java.io.File(dlDir, base + " (" + n + ")" + ext);
        }
        return out;
    }

    private void download(String url, String ua, String disposition, String mime) {
        final String userAgent = (ua != null && !ua.isEmpty()) ? ua
                : "Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/537.36 (KHTML, like Gecko) OculusBrowser/23.0.0.1.33 Chrome/104.0.5112.97 Safari/537.36";
        final String initialName = resolveDownloadFileName(url, disposition, mime);
        final String cookies = CookieManager.getInstance().getCookie(url);
        final Tab cur = tab();
        final String referer = cur != null ? cur.url : null;
        final DownloadItem item = new DownloadItem(System.currentTimeMillis(), initialName, url);
        final Downloads.Job job = item.job = Downloads.add("web." + url, initialName);
        job.retry = () -> download(url, ua, disposition, mime);
        activeDownloads.add(0, item);
        while (activeDownloads.size() > 12) activeDownloads.remove(activeDownloads.size() - 1);
        lastDownload = initialName;
        onChange.run();
        java.util.function.BiConsumer<String, Boolean> notice = onDownloadNotice;
        if (notice != null) notice.accept("Downloading " + initialName + "…", false);

        new Thread(() -> {
            java.net.HttpURLConnection conn = null;
            String finalName = initialName;
            try {
                String curUrl = url;
                for (int hop = 0; hop < 8; hop++) {
                    conn = (java.net.HttpURLConnection) new java.net.URL(curUrl).openConnection();
                    conn.setInstanceFollowRedirects(false);
                    conn.setConnectTimeout(15000);
                    conn.setReadTimeout(30000);
                    conn.setRequestProperty("User-Agent", userAgent);
                    String hopCookies = CookieManager.getInstance().getCookie(curUrl);
                    String ck = (hopCookies != null && !hopCookies.isEmpty()) ? hopCookies : cookies;
                    if (ck != null && !ck.isEmpty()) conn.setRequestProperty("Cookie", ck);
                    if (referer != null && !referer.isEmpty()) conn.setRequestProperty("Referer", referer);
                    int code = conn.getResponseCode();
                    if (code == 301 || code == 302 || code == 303 || code == 307 || code == 308) {
                        String loc = conn.getHeaderField("Location");
                        conn.disconnect();
                        if (loc == null || loc.isEmpty()) break;
                        curUrl = new java.net.URL(new java.net.URL(curUrl), loc).toString();
                        continue;
                    }
                    break;
                }
                int code = conn != null ? conn.getResponseCode() : -1;
                if (code < 200 || code >= 300) throw new java.io.IOException("HTTP " + code);
                long contentLen = conn.getContentLengthLong();
                item.total = contentLen;

                // Re-resolve filename from the FINAL redirected URL & response headers (fixes itch.io/GitHub/CDN ".bin" downloads!)
                String respDisp = conn.getHeaderField("Content-Disposition");
                String respMime = conn.getContentType();
                if (respMime != null && respMime.contains(";")) respMime = respMime.substring(0, respMime.indexOf(';')).trim();
                String betterName = resolveDownloadFileName(curUrl,
                        (respDisp != null && !respDisp.isEmpty()) ? respDisp : disposition,
                        (respMime != null && !respMime.isEmpty()) ? respMime : mime);
                boolean initWeak = initialName.toLowerCase(Locale.ROOT).endsWith(".bin") || initialName.startsWith("download");
                if (betterName != null && !betterName.isEmpty() && (initWeak || !betterName.toLowerCase(Locale.ROOT).endsWith(".bin"))) {
                    finalName = betterName;
                    item.name = job.name = finalName;
                    lastDownload = finalName;
                    onChange.run();
                }

                java.io.File dlDir = Environment.getExternalStoragePublicDirectory(Environment.DIRECTORY_DOWNLOADS);
                if (!dlDir.exists()) dlDir.mkdirs();
                java.io.File out = uniqueDownloadFile(dlDir, finalName);
                item.path = out.getAbsolutePath();
                final String from = curUrl;
                Downloads.load(job, conn, at -> {
                    java.net.HttpURLConnection c = (java.net.HttpURLConnection) new java.net.URL(from).openConnection();
                    c.setConnectTimeout(15000);
                    c.setReadTimeout(30000);
                    c.setRequestProperty("User-Agent", userAgent);
                    c.setRequestProperty("Accept-Encoding", "identity");
                    String ck = CookieManager.getInstance().getCookie(from);
                    if (ck != null && !ck.isEmpty()) c.setRequestProperty("Cookie", ck);
                    if (referer != null && !referer.isEmpty()) c.setRequestProperty("Referer", referer);
                    if (at > 0) c.setRequestProperty("Range", "bytes=" + at + "-");
                    return c;
                }, out, () -> { item.downloaded = job.got; onChange.run(); });
                item.downloaded = item.total = job.got;

                // Content-sniff safeguard: if the server gave no filename/MIME and it ended up as .bin (or extensionless),
                // check whether it's actually an Android APK (ZIP with AndroidManifest.xml) and rename it to .apk!
                String outLower = out.getName().toLowerCase(Locale.ROOT);
                if (!outLower.endsWith(".apk") && (outLower.endsWith(".bin") || !outLower.contains(".")) && isApkArchiveFile(out)) {
                    String base = outLower.endsWith(".bin") ? out.getName().substring(0, out.getName().length() - 4) : out.getName();
                    java.io.File apkOut = uniqueDownloadFile(dlDir, base + ".apk");
                    if (out.renameTo(apkOut)) {
                        out = apkOut;
                        finalName = out.getName();
                        item.name = job.name = finalName;
                        item.path = out.getAbsolutePath();
                        lastDownload = finalName;
                    }
                }

                item.done = true;
                Downloads.finish(job, out);
                android.media.MediaScannerConnection.scanFile(act, new String[]{out.getAbsolutePath()}, null, null);
                onChange.run();
                java.util.function.BiConsumer<String, Boolean> nDone = onDownloadNotice;
                if (nDone != null) nDone.accept("Downloaded " + out.getName(), true);
            } catch (Throwable e) {
                if (job.cancelled) { activeDownloads.remove(item); onChange.run(); return; }
                // Fallback to silent Android DownloadManager if direct write failed (e.g. missing storage permission)
                try {
                    String dmMime = finalName.toLowerCase(Locale.ROOT).endsWith(".apk")
                            ? "application/vnd.android.package-archive" : mime;
                    DownloadManager.Request r = new DownloadManager.Request(Uri.parse(url))
                            .setMimeType(dmMime)
                            .addRequestHeader("Cookie", String.valueOf(cookies))
                            .setNotificationVisibility(DownloadManager.Request.VISIBILITY_HIDDEN)
                            .setDestinationInExternalPublicDir(Environment.DIRECTORY_DOWNLOADS, finalName);
                    ((DownloadManager) act.getSystemService(Context.DOWNLOAD_SERVICE)).enqueue(r);
                    Downloads.cancel(job);                          // the headset's own downloader has it now
                    item.done = true;
                    onChange.run();
                    java.util.function.BiConsumer<String, Boolean> nDone = onDownloadNotice;
                    if (nDone != null) nDone.accept("Download queued: " + finalName, true);
                } catch (Throwable e2) {
                    item.failed = true;
                    item.error = e.getMessage();
                    Downloads.fail(job, String.valueOf(e.getMessage()));
                    onChange.run();
                    java.util.function.BiConsumer<String, Boolean> nDone = onDownloadNotice;
                    if (nDone != null) nDone.accept("Download failed: " + finalName, true);
                }
            } finally {
                if (conn != null) try { conn.disconnect(); } catch (Throwable ignored) { }
            }
        }, "metulas-br-dl").start();
    }

    volatile String lastDownload;

    /** Finds an image URL at WebView pixel coordinates (px, py), supporting <img>, CSS background-image, and WebView HitTestResult. */
    void hitTestImageAt(final float px, final float py, final java.util.function.Consumer<String> onResult) {
        final Tab t = tab();
        view.runOnUi(() -> {
            if (t == null || t.web == null) { onResult.accept(null); return; }
            String hitUrl = null;
            try {
                WebView.HitTestResult r = t.web.getHitTestResult();
                if (r != null && (r.getType() == WebView.HitTestResult.IMAGE_TYPE
                        || r.getType() == WebView.HitTestResult.SRC_IMAGE_ANCHOR_TYPE)) {
                    hitUrl = r.getExtra();
                }
            } catch (Throwable ignored) { }
            final String fallbackHit = hitUrl;
            float d = Math.max(0.5f, t.web.getResources().getDisplayMetrics().density);
            float cx = px / d, cy = py / d;
            String js = "(function(){"
                    + "var x=" + cx + ",y=" + cy + ";"
                    + "var els=document.elementsFromPoint?document.elementsFromPoint(x,y):[document.elementFromPoint(x,y)];"
                    + "for(var i=0;i<els.length;i++){var el=els[i];if(!el)continue;"
                    + "if(el.tagName==='IMG'&&(el.currentSrc||el.src))return el.currentSrc||el.src;"
                    + "var img=el.querySelector?el.querySelector('img'):null;"
                    + "if(img&&(img.currentSrc||img.src)){var r=img.getBoundingClientRect();if(x>=r.left-8&&x<=r.right+8&&y>=r.top-8&&y<=r.bottom+8)return img.currentSrc||img.src;}"
                    + "try{var bg=getComputedStyle(el).backgroundImage;if(bg&&bg!=='none'){var m=bg.match(/url\\([\"']?([^\"')]+)[\"']?\\)/);if(m&&m[1])return m[1];}}catch(e){}"
                    + "}"
                    + "return '';"
                    + "})()";
            t.web.evaluateJavascript(js, val -> {
                String u = null;
                if (val != null && val.length() >= 2 && val.startsWith("\"") && val.endsWith("\"")) {
                    try {
                        u = new org.json.JSONArray("[" + val + "]").optString(0, "");
                    } catch (Throwable ignored) {
                        u = val.substring(1, val.length() - 1);
                    }
                }
                if (u != null && !u.isEmpty()) onResult.accept(u);
                else if (fallbackHit != null && !fallbackHit.isEmpty()) onResult.accept(fallbackHit);
                else onResult.accept(null);
            });
        });
    }

    /** Downloads an image URL (http/https or data:image base64) directly to /sdcard/Download and notifies MediaScanner. */
    void downloadImage(final String rawUrl, final java.util.function.Consumer<String> onDone) {
        if (rawUrl == null || rawUrl.isEmpty()) { onDone.accept("No image found"); return; }
        final Tab cur = tab();
        final String referer = cur != null ? cur.url : null;
        new Thread(() -> {
            try {
                java.io.File dlDir = Environment.getExternalStoragePublicDirectory(Environment.DIRECTORY_DOWNLOADS);
                if (!dlDir.exists()) dlDir.mkdirs();
                String ext = "jpg";
                byte[] bytes;
                String baseName = "image_" + System.currentTimeMillis();
                if (rawUrl.startsWith("data:")) {
                    int comma = rawUrl.indexOf(',');
                    if (comma < 0) { onDone.accept("Couldn't decode image"); return; }
                    String hdr = rawUrl.substring(5, comma).toLowerCase(Locale.ROOT);
                    if (hdr.contains("png")) ext = "png";
                    else if (hdr.contains("webp")) ext = "webp";
                    else if (hdr.contains("gif")) ext = "gif";
                    bytes = android.util.Base64.decode(rawUrl.substring(comma + 1), android.util.Base64.DEFAULT);
                } else {
                    java.net.HttpURLConnection c = (java.net.HttpURLConnection) new java.net.URL(rawUrl).openConnection();
                    c.setConnectTimeout(10_000);
                    c.setReadTimeout(20_000);
                    c.setInstanceFollowRedirects(true);
                    c.setRequestProperty("User-Agent", "Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/537.36 (KHTML, like Gecko) OculusBrowser/23.0.0.1.33 Chrome/104.0.5112.97 Safari/537.36");
                    String ck = CookieManager.getInstance().getCookie(rawUrl);
                    if (ck != null && !ck.isEmpty()) c.setRequestProperty("Cookie", ck);
                    if (referer != null && referer.startsWith("http")) c.setRequestProperty("Referer", referer);
                    int code = c.getResponseCode();
                    if (code < 200 || code >= 300) { onDone.accept("Couldn't download image (HTTP " + code + ")"); return; }
                    String ct = c.getContentType();
                    if (ct != null) {
                        String lct = ct.toLowerCase(Locale.ROOT);
                        if (lct.contains("png")) ext = "png";
                        else if (lct.contains("webp")) ext = "webp";
                        else if (lct.contains("gif")) ext = "gif";
                    }
                    String guessed = URLUtil.guessFileName(rawUrl, c.getHeaderField("Content-Disposition"), ct);
                    if (guessed != null && !guessed.isEmpty() && !guessed.equals("downloadfile.bin")) {
                        baseName = guessed.replaceAll("[^a-zA-Z0-9._-]", "_");
                        if (!baseName.toLowerCase(Locale.ROOT).matches(".*\\.(jpg|jpeg|png|webp|gif)$")) baseName += "." + ext;
                        ext = null;
                    }
                    java.io.ByteArrayOutputStream baos = new java.io.ByteArrayOutputStream();
                    try (java.io.InputStream in = c.getInputStream()) {
                        byte[] buf = new byte[16384];
                        int n;
                        while ((n = in.read(buf)) != -1) baos.write(buf, 0, n);
                    }
                    bytes = baos.toByteArray();
                }
                String finalName = ext == null ? baseName : (baseName + "." + ext);
                java.io.File out = new java.io.File(dlDir, finalName);
                int dup = 1;
                while (out.exists() && dup < 500) {
                    int dot = finalName.lastIndexOf('.');
                    String n2 = dot > 0 ? (finalName.substring(0, dot) + "_" + dup + finalName.substring(dot)) : (finalName + "_" + dup);
                    out = new java.io.File(dlDir, n2);
                    dup++;
                }
                try (java.io.FileOutputStream fo = new java.io.FileOutputStream(out)) {
                    fo.write(bytes);
                }
                android.media.MediaScannerConnection.scanFile(act, new String[]{out.getAbsolutePath()}, null, null);
                lastDownload = out.getName();
                onChange.run();
                onDone.accept("Saved " + out.getName() + " to Downloads");
            } catch (Throwable e) {
                onDone.accept("Couldn't download image");
            }
        }, "metulas-img-dl").start();
    }

    /** Calls back on the shell side when the last tap landed in a text field. */
    void checkEditable(Runnable ifEditable) {
        final Tab t = tab();
        view.runOnUi(() -> {
            if (t == null || t.web == null) return;
            t.web.postDelayed(() -> {
                WebView.HitTestResult r = t.web.getHitTestResult();
                if (r != null && r.getType() == WebView.HitTestResult.EDIT_TEXT_TYPE) ifEditable.run();
            }, 180);
        });
    }

    /** Types text into the focused page element. */
    void type(String text) {
        KeyEvent[] ev = KeyCharacterMap.load(KeyCharacterMap.VIRTUAL_KEYBOARD).getEvents(text.toCharArray());
        if (ev == null) {   // characters without a key (emoji, symbols): insert through the page
            StringBuilder js = new StringBuilder("document.execCommand('insertText', false, '");
            for (char c : text.toCharArray()) { if (c == '\'' || c == '\\') js.append('\\'); js.append(c); }
            js.append("')");
            final Tab t = tab();
            view.runOnUi(() -> { if (t != null && t.web != null) t.web.evaluateJavascript(js.toString(), null); });
            return;
        }
        for (KeyEvent e : ev) view.key(e);
    }

    void keyCode(int code) {
        view.key(new KeyEvent(KeyEvent.ACTION_DOWN, code));
        view.key(new KeyEvent(KeyEvent.ACTION_UP, code));
    }

    static String host(String url) {
        if (isNewTab(url)) return "";
        try {
            String h = Uri.parse(url).getHost();
            return h == null ? url : h.toLowerCase(Locale.ROOT);
        } catch (Exception e) {
            return url;
        }
    }

    /** Pauses all offscreen WebViews & JS timers when a VR game starts so Chromium stops consuming CPU/RAM. */
    void pauseAll() {
        view.runOnUi(() -> {
            for (Tab t : tabs) {
                if (t.web != null) {
                    try { t.web.onPause(); if (SteamUi.alive == null) t.web.pauseTimers(); } catch (Throwable ignored) { }     // that call stops every page of the app, Valve's menu too
                }
            }
        });
    }

    /** Resumes offscreen WebViews when returning to Metulas (and wakes active WebXR sessions so they never freeze). */
    void resumeAll() {
        view.runOnUi(() -> {
            for (Tab t : tabs) {
                if (t.web != null) {
                    try {
                        t.web.resumeTimers();
                        t.web.onResume();
                        t.web.invalidate();
                    } catch (Throwable ignored) { }
                }
            }
        });
        view.wakeDisplay();
        if (xrActive) wakeXr();
    }

    /** Forces an active WebXR session's VirtualDisplay, Surface, and JS rAF loop awake after leaving/re-entering. */
    void wakeXr() {
        if (!xrActive) return;
        android.view.Surface surf = xrHandler != null ? xrHandler.getWebXrSurface(XR_W, XR_H) : null;
        if (surf != null) view.enterXrMode(surf, XR_W, XR_H);
        else view.wakeDisplay();
        view.runOnUi(() -> {
            Tab cur = tab();
            if (cur != null && cur.web != null) {
                try {
                    cur.web.resumeTimers();
                    cur.web.onResume();
                    cur.web.setLayoutParams(new FrameLayout.LayoutParams(XR_W, XR_H));
                    cur.web.evaluateJavascript("if(window.__metulasXrWake)window.__metulasXrWake();", null);
                    cur.web.invalidate();
                } catch (Throwable ignored) { }
            }
        });
    }

    void release() {
        view.runOnUi(() -> {
            for (Tab t : tabs) if (t.web != null) { t.web.resumeTimers(); t.web.stopLoading(); t.web.destroy(); }        // nobody else would start them again
            tabs.clear();
        });
        view.release();
    }

    static List<String> popular() { return Arrays.asList("oculus.com", "facebook.com", "instagram.com", "youtube.com", "twitch.tv", "google.com", "twitter.com"); }
}
