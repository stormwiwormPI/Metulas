package com.stormwiwormpi.metulas;

import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;
import android.graphics.PixelFormat;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.net.Uri;
import android.net.nsd.NsdManager;
import android.net.nsd.NsdServiceInfo;
import android.os.Build;
import android.provider.Settings;
import android.view.Gravity;
import android.view.View;
import android.view.WindowManager;
import android.widget.LinearLayout;
import android.widget.TextView;

import java.io.File;
import java.net.InetAddress;
import java.net.NetworkInterface;

/**
 * Switches on "apps open in Metulas' windows" on the phone itself. Android allows that only to its debugging user, so the owner turns on Wireless debugging
 * and pairs once with the code Android shows; a small card over Android's settings says what to do and takes the code. After a restart of the phone,
 * turning on Wireless debugging is enough.
 */
final class WindowSetup {
    private static final int GLASS = 0xF21A1D23, EDGE = 0x2EFFFFFF, ACCENT = 0xFF0A78F0, TEXT = 0xFFF2F4F7, DIM = 0xFFB0B6C0;
    private final MainActivity act;
    private final SharedPreferences prefs;
    private final WindowManager wm;
    private LinearLayout card;
    private TextView title, help, digits;
    private final StringBuilder code = new StringBuilder();
    private volatile boolean busy;

    WindowSetup(MainActivity a) { act = a; prefs = a.getSharedPreferences("v40shell", Context.MODE_PRIVATE); wm = (WindowManager) a.getSystemService(Context.WINDOW_SERVICE); }

    boolean on() { return prefs.getBoolean("app_windows", true) && WindowLink.ready(); }
    private boolean paired() { return prefs.getBoolean("adb_paired", false); }
    private Adb.Key key() throws Exception { return Adb.Key.load(new File(act.getFilesDir(), "windows.key")); }
    private void toast(String s) { act.shell.post(() -> act.shell.showToast(s)); }

    /** The switch in the phone's menu. */
    void flip() {
        if (on()) { prefs.edit().putBoolean("app_windows", false).apply(); toast("Apps open full screen again"); act.refreshAllMobileUiStates(); return; }
        prefs.edit().putBoolean("app_windows", true).apply();
        if (WindowLink.ready()) { act.refreshAllMobileUiStates(); toast("Apps now open in Metulas windows"); return; }
        if (Build.VERSION.SDK_INT < 30) { toast("App windows need Android 11 or newer"); return; }
        if (busy) return;
        busy = true;
        new Thread(() -> {
            boolean ok = paired() && start(2500);
            busy = false;
            if (ok) done(); else act.runOnUiThread(this::guide);
        }, "metulas-windows").start();
    }

    /** At the start of Metulas: silently, when it was set up before and Wireless debugging is on. */
    void quiet() {
        if (Build.VERSION.SDK_INT < 30 || !paired() || !prefs.getBoolean("app_windows", true)) return;
        new Thread(() -> {
            WindowLink.ring();
            for (int i = 0; i < 6 && !WindowLink.ready(); i++) nap(200);
            if (!WindowLink.ready() && Settings.Global.getInt(act.getContentResolver(), "adb_wifi_enabled", 0) == 1) start(4000);
        }, "metulas-windows").start();
    }

    private static void nap(long ms) { try { Thread.sleep(ms); } catch (InterruptedException ignored) { } }

    /** Finds this phone's debugging service and starts our window server with it. */
    private boolean start(int ms) {
        try {
            int port = find("_adb-tls-connect._tcp", ms, null);
            if (port < 0) return false;
            Adb.shell(port, key(), WindowLink.command(act), 2500);
            for (int i = 0; i < 40 && !WindowLink.ready(); i++) nap(100);
        } catch (Exception e) { android.util.Log.w("Metulas", "app windows", e); }
        return WindowLink.ready();
    }
    private void done() {
        prefs.edit().putBoolean("adb_paired", true).putBoolean("app_windows", true).apply();
        toast("Apps now open in Metulas windows");
        act.runOnUiThread(() -> { hide(); act.refreshAllMobileUiStates(); act.startActivity(new Intent(act, MainActivity.class).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_REORDER_TO_FRONT)); });
    }

    /** The port of one of this phone's own services, -1 when it does not show up in time. */
    private int find(String type, int ms, java.util.function.BooleanSupplier stop) {
        final int[] port = {-1};
        final Object lock = new Object();
        NsdManager nm = (NsdManager) act.getSystemService(Context.NSD_SERVICE);
        NsdManager.DiscoveryListener l = new NsdManager.DiscoveryListener() {
            @Override public void onDiscoveryStarted(String t) { }
            @Override public void onStartDiscoveryFailed(String t, int e) { }
            @Override public void onStopDiscoveryFailed(String t, int e) { }
            @Override public void onDiscoveryStopped(String t) { }
            @Override public void onServiceLost(NsdServiceInfo s) { }
            @Override public void onServiceFound(NsdServiceInfo s) {
                nm.resolveService(s, new NsdManager.ResolveListener() {
                    @Override public void onResolveFailed(NsdServiceInfo i, int e) { }
                    @Override public void onServiceResolved(NsdServiceInfo i) { if (ours(i.getHost())) synchronized (lock) { port[0] = i.getPort(); lock.notifyAll(); } }
                });
            }
        };
        try {
            nm.discoverServices(type, NsdManager.PROTOCOL_DNS_SD, l);
            long end = System.currentTimeMillis() + ms;
            synchronized (lock) { while (port[0] < 0 && System.currentTimeMillis() < end && (stop == null || !stop.getAsBoolean())) lock.wait(200); }
        } catch (Exception ignored) { }
        try { nm.stopServiceDiscovery(l); } catch (Exception ignored) { }
        return port[0];
    }
    private static boolean ours(InetAddress a) { try { return a != null && (a.isLoopbackAddress() || NetworkInterface.getByInetAddress(a) != null); } catch (Exception e) { return false; } }

    // ---------------------------------------------------------------- the card over Android's settings

    private int dp(float v) { return Math.round(v * act.getResources().getDisplayMetrics().density); }
    private TextView text(String s, float size, int color, boolean bold) { TextView t = new TextView(act); t.setText(s); t.setTextSize(size); t.setTextColor(color); if (bold) t.setTypeface(Typeface.create("sans-serif-medium", Typeface.NORMAL)); return t; }
    private static GradientDrawable shape(int color, float r, boolean edge) { GradientDrawable g = new GradientDrawable(); g.setColor(color); g.setCornerRadius(r); if (edge) g.setStroke(2, EDGE); return g; }

    private void guide() {
        if (!Settings.canDrawOverlays(act)) {
            toast("Allow Metulas to show over other apps, then switch it on again");
            try { act.startActivity(new Intent(Settings.ACTION_MANAGE_OVERLAY_PERMISSION, Uri.parse("package:" + act.getPackageName())).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK)); } catch (Exception ignored) { }
            return;
        }
        boolean dev = Settings.Global.getInt(act.getContentResolver(), Settings.Global.DEVELOPMENT_SETTINGS_ENABLED, 0) == 1;
        Intent i = new Intent(dev ? Settings.ACTION_APPLICATION_DEVELOPMENT_SETTINGS : Settings.ACTION_DEVICE_INFO_SETTINGS).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_CLEAR_TASK);
        if (dev) { android.os.Bundle b = new android.os.Bundle(); b.putString(":settings:fragment_args_key", "toggle_adb_wireless"); i.putExtra(":settings:fragment_args_key", "toggle_adb_wireless").putExtra(":settings:show_fragment_args", b); }
        try { act.startActivity(i); } catch (Exception e) { toast("Open Android's Developer options yourself"); }
        if (!dev) { toast("Tap Build number 7 times, then switch it on again"); show(false); return; }
        show(true);
        new Thread(this::listen, "metulas-pairing").start();
    }

    private volatile int pairPort = -1;
    /** Waits for the pairing dialog to open, as long as the card is up. */
    private void listen() {
        pairPort = -1;
        while (card != null && pairPort < 0) pairPort = find("_adb-tls-pairing._tcp", 20_000, () -> card == null);
        if (card != null) act.runOnUiThread(() -> { if (help != null) help.setText("Type the 6 digits Android shows:"); });
    }

    private void show(boolean keys) {
        hide();
        code.setLength(0);
        card = new LinearLayout(act);
        card.setOrientation(LinearLayout.VERTICAL);
        card.setPadding(dp(16), dp(12), dp(16), dp(14));
        card.setBackground(shape(GLASS, dp(20), true));
        LinearLayout top = new LinearLayout(act);
        title = text("Apps in Metulas windows", 15, TEXT, true);
        top.addView(title, new LinearLayout.LayoutParams(0, -2, 1));
        TextView x = text("Close", 14, DIM, true); x.setPadding(dp(12), 0, 0, dp(6)); x.setOnClickListener(v -> hide()); top.addView(x);
        card.addView(top);
        help = text(keys ? "1. Turn on Wireless debugging and tap it.\n2. Tap \"Pair device with pairing code\".\n3. Type that code here." : "Tap \"Build number\" 7 times to unlock Developer options. Then go back to Metulas and switch app windows on again.", 13, DIM, false);
        help.setPadding(0, dp(4), 0, dp(8));
        card.addView(help);
        if (keys) {
            digits = text("––––––", 24, TEXT, true); digits.setLetterSpacing(.3f); digits.setGravity(Gravity.CENTER); digits.setPadding(0, 0, 0, dp(6)); card.addView(digits, new LinearLayout.LayoutParams(-1, -2));
            String[] rows = {"12345", "67890"};
            for (String r : rows) {
                LinearLayout l = new LinearLayout(act);
                for (char c : r.toCharArray()) l.addView(keyFor(String.valueOf(c), () -> type(c)), new LinearLayout.LayoutParams(dp(46), dp(42)));
                if (r.equals("12345")) l.addView(keyFor("⌫", () -> { if (code.length() > 0) code.setLength(code.length() - 1); showCode(); }), new LinearLayout.LayoutParams(dp(46), dp(42)));
                card.addView(l);
            }
        }
        WindowManager.LayoutParams p = new WindowManager.LayoutParams(dp(310), -2, WindowManager.LayoutParams.TYPE_APPLICATION_OVERLAY,
                WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE | WindowManager.LayoutParams.FLAG_NOT_TOUCH_MODAL, PixelFormat.TRANSLUCENT);
        p.gravity = Gravity.TOP | Gravity.END; p.x = dp(12); p.y = dp(12);
        card.setOnTouchListener(new View.OnTouchListener() {       // can be moved out of the way
            float sx, sy; int px, py;
            @Override public boolean onTouch(View v, android.view.MotionEvent e) {
                if (e.getActionMasked() == 0) { sx = e.getRawX(); sy = e.getRawY(); px = p.x; py = p.y; }
                else if (e.getActionMasked() == 2) { p.x = Math.max(0, px - (int) (e.getRawX() - sx)); p.y = Math.max(0, py + (int) (e.getRawY() - sy)); try { wm.updateViewLayout(v, p); } catch (Exception ignored) { } }
                return true;
            }
        });
        try { wm.addView(card, p); } catch (Exception e) { card = null; toast("Metulas could not show the instructions"); }
    }
    private View keyFor(String s, Runnable r) {
        TextView t = text(s, 18, TEXT, true); t.setGravity(Gravity.CENTER);
        android.graphics.drawable.InsetDrawable d = new android.graphics.drawable.InsetDrawable(shape(0x26FFFFFF, dp(12), false), dp(3)); t.setBackground(d);
        t.setOnClickListener(v -> { v.performHapticFeedback(android.view.HapticFeedbackConstants.VIRTUAL_KEY); r.run(); });
        return t;
    }
    private void showCode() { StringBuilder s = new StringBuilder(code); while (s.length() < 6) s.append('–'); digits.setText(s); }
    private void type(char c) {
        if (busy || code.length() >= 6) return;
        code.append(c); showCode();
        if (code.length() < 6) return;
        busy = true;
        final String all = code.toString();
        help.setText("Connecting…");
        new Thread(() -> {
            String bad = null;
            try {
                for (int i = 0; i < 25 && pairPort < 0; i++) nap(200);
                if (pairPort < 0) bad = "Open \"Pair device with pairing code\" first and leave it open.";
                else {
                    Adb.pair(pairPort, all, key(), "Metulas");
                    prefs.edit().putBoolean("adb_paired", true).apply();
                    if (!start(8000)) bad = "Paired, but Android did not start it. Turn Wireless debugging off and on, then try again.";
                }
            } catch (Exception e) { android.util.Log.w("Metulas", "pairing", e); bad = "That code did not work. Tap \"Pair device with pairing code\" again for a new one."; }
            busy = false;
            final String b = bad;
            if (b == null) { done(); return; }
            act.runOnUiThread(() -> { if (card == null) return; code.setLength(0); showCode(); help.setText(b); });
            listen();
        }, "metulas-pairing").start();
    }
    void hide() { LinearLayout c = card; card = null; if (c != null) try { wm.removeView(c); } catch (Exception ignored) { } }
}
