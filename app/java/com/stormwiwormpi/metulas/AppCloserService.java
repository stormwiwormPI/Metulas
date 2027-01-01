package com.stormwiwormpi.metulas;

import android.accessibilityservice.AccessibilityService;
import android.content.Context;
import android.content.Intent;
import android.os.Handler;
import android.os.Looper;
import android.os.SystemClock;
import android.provider.Settings;
import android.view.KeyEvent;
import android.view.accessibility.AccessibilityEvent;
import android.view.accessibility.AccessibilityNodeInfo;
import android.view.accessibility.AccessibilityWindowInfo;

import java.util.ArrayList;
import java.util.List;
import java.util.Locale;

/**
 * Standard Android AccessibilityService (user-enabled in Settings > Accessibility)
 * that completes the App Info -> Force stop -> OK flow when the user clicks Quit
 * on a running app in Metulas, then returns immediately to Metulas.
 */
public final class AppCloserService extends AccessibilityService {
    private static volatile AppCloserService active;
    private static volatile String targetPkg;
    private static volatile long targetUntil;
    private static volatile boolean clickedForceStop;
    private static volatile long clickedForceStopAt;
    private static volatile boolean clickedConfirm;
    private static volatile String watchedGamePkg;
    private static volatile boolean watchedMetaOn = true;
    private static volatile long watchedAt;
    private static volatile long lastOverlayToggleAt;

    static void setWatchedGame(String pkg, boolean metaOn) {
        watchedGamePkg = pkg;
        watchedMetaOn = metaOn;
        watchedAt = pkg != null ? SystemClock.uptimeMillis() : 0L;
    }

    private final Handler handler = new Handler(Looper.getMainLooper());

    /** Asks the headset itself for something only the system may do, such as its power menu. False when the service is off. */
    static boolean global(int action) {
        AppCloserService s = active;
        try { return s != null && s.performGlobalAction(action); } catch (Throwable t) { return false; }
    }

    static boolean isEnabled(Context ctx) {
        if (active != null) return true;
        try {
            String enabled = Settings.Secure.getString(ctx.getContentResolver(), Settings.Secure.ENABLED_ACCESSIBILITY_SERVICES);
            if (enabled == null) return false;
            return enabled.contains(ctx.getPackageName() + "/.AppCloserService")
                    || enabled.contains(ctx.getPackageName() + "/com.stormwiwormpi.metulas.AppCloserService");
        } catch (Throwable ignored) {
            return false;
        }
    }

    static void arm(String pkg) {
        targetPkg = pkg;
        targetUntil = SystemClock.uptimeMillis() + 7000L;
        clickedForceStop = false;
        clickedForceStopAt = 0;
        clickedConfirm = false;
    }

    static void disarm() {
        targetPkg = null;
        targetUntil = 0;
        clickedForceStop = false;
        clickedConfirm = false;
    }

    @Override protected void onServiceConnected() {
        super.onServiceConnected();
        active = this;
    }

    @Override public void onDestroy() {
        if (active == this) active = null;
        super.onDestroy();
    }

    @Override public void onInterrupt() { }

    @Override protected boolean onKeyEvent(KeyEvent event) {
        if (event == null) return false;
        int code = event.getKeyCode();
        boolean isMenuOrMeta = code == KeyEvent.KEYCODE_MENU
                || code == KeyEvent.KEYCODE_META_LEFT
                || code == KeyEvent.KEYCODE_META_RIGHT
                || code == KeyEvent.KEYCODE_BUTTON_START
                || code == KeyEvent.KEYCODE_BUTTON_SELECT;
        if (isMenuOrMeta && event.getAction() == KeyEvent.ACTION_UP && watchedMetaOn) {
            if (OverlayBridgeServer.isShimActive()) return false; // Patched OpenXR game renders 3D Metulas Menu natively in-game!
            String gamePkg = watchedGamePkg;
            long now = SystemClock.uptimeMillis();
            if (gamePkg != null && !gamePkg.isEmpty() && now - watchedAt > 1200 && now - lastOverlayToggleAt > 700) {
                Shell sh = Shell.instance;
                if (sh == null || !sh.isMainActive()) {
                    lastOverlayToggleAt = now;
                    triggerInGameOverlay(gamePkg, "key_" + code);
                    return false;
                }
            }
        }
        return false;
    }

    private void triggerInGameOverlay(String gamePkg, String src) {
        android.util.Log.w("Metulas", "a11y: opening Metulas (" + src + ") from " + gamePkg);
        ReturnService.setInGame(this, gamePkg);
        try {
            startActivity(ReturnService.menuFor(this, gamePkg));
        } catch (Throwable ignored) { }
    }

    @Override public void onAccessibilityEvent(AccessibilityEvent event) {
        if (event != null && event.getEventType() == AccessibilityEvent.TYPE_WINDOW_STATE_CHANGED) {
            CharSequence ep = event.getPackageName(), ec = event.getClassName();
            String ePkg = ep == null ? "" : ep.toString();
            String eCls = ec == null ? "" : ec.toString();
            String gamePkg = watchedGamePkg;
            if (gamePkg != null && watchedMetaOn && ReturnService.isSystemMenu(ePkg, eCls)) {
                long now = SystemClock.uptimeMillis();
                Shell sh = Shell.instance;
                if (now - watchedAt > 1400 && now - lastOverlayToggleAt > 1100 && (sh == null || !sh.isMainActive())) {
                    lastOverlayToggleAt = now;
                    triggerInGameOverlay(gamePkg, "a11y_menu");
                }
            }
        }
        String pkg = targetPkg;
        if (pkg == null) return;
        long now = SystemClock.uptimeMillis();
        if (now > targetUntil) {
            disarm();
            return;
        }

        List<AccessibilityNodeInfo> roots = collectRoots();
        if (roots.isEmpty()) return;

        try {
            // Step 2: Confirm Force Stop dialog (OK / Force stop button on AlertDialog)
            if (clickedForceStop && !clickedConfirm) {
                for (AccessibilityNodeInfo root : roots) {
                    AccessibilityNodeInfo ok = findConfirmButton(root);
                    if (ok != null) {
                        clickedConfirm = true;
                        performClickOrParent(ok);
                        finishAndReturn();
                        return;
                    }
                }
                // If Force stop button already became disabled without dialog (or dialog dismissed), return!
                if (now - clickedForceStopAt > 900) {
                    for (AccessibilityNodeInfo root : roots) {
                        AccessibilityNodeInfo fs = findForceStopNode(root);
                        if (fs != null && !isNodeEnabled(fs)) {
                            finishAndReturn();
                            return;
                        }
                    }
                }
                return;
            }

            // Step 1: On App Info screen, find and tap "Force stop"
            if (!clickedForceStop) {
                for (AccessibilityNodeInfo root : roots) {
                    AccessibilityNodeInfo fs = findForceStopNode(root);
                    if (fs != null) {
                        if (!isNodeEnabled(fs)) {
                            // App is already completely stopped — return to Metulas right away!
                            finishAndReturn();
                            return;
                        }
                        clickedForceStop = true;
                        clickedForceStopAt = now;
                        performClickOrParent(fs);
                        return;
                    }
                }
            }
        } finally {
            for (AccessibilityNodeInfo r : roots) {
                try { r.recycle(); } catch (Throwable ignored) { }
            }
        }
    }

    private List<AccessibilityNodeInfo> collectRoots() {
        ArrayList<AccessibilityNodeInfo> out = new ArrayList<>();
        try {
            AccessibilityNodeInfo r = getRootInActiveWindow();
            if (r != null) out.add(r);
        } catch (Throwable ignored) { }
        try {
            List<AccessibilityWindowInfo> wins = getWindows();
            if (wins != null) {
                for (AccessibilityWindowInfo w : wins) {
                    AccessibilityNodeInfo wr = w.getRoot();
                    if (wr != null) out.add(wr);
                }
            }
        } catch (Throwable ignored) { }
        return out;
    }

    private static AccessibilityNodeInfo findForceStopNode(AccessibilityNodeInfo root) {
        // Common AOSP Settings App Info Force Stop view IDs (Android 10-14)
        String[] ids = {
                "com.android.settings:id/button3",
                "com.android.settings:id/right_button",
                "com.android.settings:id/force_stop_button"
        };
        for (String id : ids) {
            try {
                List<AccessibilityNodeInfo> list = root.findAccessibilityNodeInfosByViewId(id);
                if (list != null) {
                    for (AccessibilityNodeInfo n : list) {
                        String t = textOf(n);
                        if (t.contains("force") || t.contains("stop") || t.contains("sluit") || t.contains("stoppen") || t.contains("beenden") || t.contains("arrêter")) {
                            return n;
                        }
                    }
                }
            } catch (Throwable ignored) { }
        }
        String[] labels = {"Force stop", "FORCE STOP", "Gedwongen stoppen", "Beenden erzwingen", "Forcer l'arrêt", "Forzar detención"};
        for (String lbl : labels) {
            try {
                List<AccessibilityNodeInfo> list = root.findAccessibilityNodeInfosByText(lbl);
                if (list != null && !list.isEmpty()) {
                    for (AccessibilityNodeInfo n : list) {
                        if (isClickableOrHasClickableParent(n)) return n;
                    }
                }
            } catch (Throwable ignored) { }
        }
        return null;
    }

    private static AccessibilityNodeInfo findConfirmButton(AccessibilityNodeInfo root) {
        try {
            List<AccessibilityNodeInfo> btns = root.findAccessibilityNodeInfosByViewId("android:id/button1");
            if (btns != null && !btns.isEmpty()) {
                for (AccessibilityNodeInfo b : btns) {
                    if (b.isEnabled() && b.isVisibleToUser()) return b;
                }
            }
        } catch (Throwable ignored) { }
        String[] labels = {"OK", "Force stop", "FORCE STOP", "Gedwongen stoppen", "Beenden erzwingen", "Forcer l'arrêt"};
        for (String lbl : labels) {
            try {
                List<AccessibilityNodeInfo> list = root.findAccessibilityNodeInfosByText(lbl);
                if (list != null) {
                    for (AccessibilityNodeInfo n : list) {
                        String cls = n.getClassName() == null ? "" : n.getClassName().toString();
                        if (cls.contains("Button") && n.isEnabled() && n.isVisibleToUser()) return n;
                    }
                }
            } catch (Throwable ignored) { }
        }
        return null;
    }

    private static String textOf(AccessibilityNodeInfo n) {
        StringBuilder sb = new StringBuilder();
        if (n.getText() != null) sb.append(n.getText()).append(' ');
        if (n.getContentDescription() != null) sb.append(n.getContentDescription()).append(' ');
        for (int i = 0; i < n.getChildCount(); i++) {
            AccessibilityNodeInfo ch = n.getChild(i);
            if (ch != null) {
                if (ch.getText() != null) sb.append(ch.getText()).append(' ');
                if (ch.getContentDescription() != null) sb.append(ch.getContentDescription()).append(' ');
            }
        }
        return sb.toString().toLowerCase(Locale.ROOT);
    }

    private static boolean isNodeEnabled(AccessibilityNodeInfo n) {
        AccessibilityNodeInfo cur = n;
        for (int d = 0; d < 4 && cur != null; d++) {
            if (!cur.isEnabled()) return false;
            if (cur.isClickable()) return cur.isEnabled();
            cur = cur.getParent();
        }
        return n.isEnabled();
    }

    private static boolean isClickableOrHasClickableParent(AccessibilityNodeInfo n) {
        AccessibilityNodeInfo cur = n;
        for (int d = 0; d < 4 && cur != null; d++) {
            if (cur.isClickable()) return true;
            cur = cur.getParent();
        }
        return false;
    }

    private static boolean performClickOrParent(AccessibilityNodeInfo n) {
        AccessibilityNodeInfo cur = n;
        for (int d = 0; d < 4 && cur != null; d++) {
            if (cur.isClickable() && cur.isEnabled()) {
                return cur.performAction(AccessibilityNodeInfo.ACTION_CLICK);
            }
            cur = cur.getParent();
        }
        return n.performAction(AccessibilityNodeInfo.ACTION_CLICK);
    }

    private void finishAndReturn() {
        disarm();
        handler.postDelayed(() -> {
            try { performGlobalAction(GLOBAL_ACTION_BACK); } catch (Throwable ignored) { }
        }, 120);
        handler.postDelayed(() -> {
            try {
                Intent back = new Intent(this, MainActivity.class)
                        .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_REORDER_TO_FRONT | Intent.FLAG_ACTIVITY_SINGLE_TOP);
                startActivity(back);
            } catch (Throwable ignored) { }
        }, 240);
    }
}
