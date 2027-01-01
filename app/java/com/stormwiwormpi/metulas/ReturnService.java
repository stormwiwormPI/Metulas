package com.stormwiwormpi.metulas;

import android.app.ActivityManager;
import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.Service;
import android.app.usage.UsageEvents;
import android.app.usage.UsageStatsManager;
import android.content.Context;
import android.content.Intent;
import android.os.IBinder;
import android.os.SystemClock;

import java.io.BufferedReader;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.InputStreamReader;
import java.util.LinkedHashSet;
import java.util.List;
import java.util.Locale;

/**
 * Watches an app that Metulas started. Runs in its own `:return` foreground service process so:
 *  - Pressing the Quest/Meta button inside a launched or resumed app opens Metulas instantly (zero background-launch block).
 *  - Quitting the app from the headset's menu brings Metulas back cleanly.
 */
public class ReturnService extends Service {
    static final String EXTRA_PKG = "pkg", EXTRA_META = "meta", EXTRA_VR = "vr", EXTRA_RESUME = "resume";
    static final String EXTRA_IN_GAME = "metulas_in_game";
    static final String ACTION_BRING_FRONT = "com.stormwiwormpi.metulas.BRING_FRONT";

    private volatile String watchPkg;
    private volatile boolean metaOn = true;
    private volatile boolean watchVr = true;
    private volatile boolean watchResume = false;
    private volatile long watchStartedAt = 0;
    private volatile int watchGen = 0;
    private volatile long lastTriggerUptime = 0;
    private volatile boolean logWatchAlive = false;
    private Thread thread;
    private Thread logThread;

    static void watch(Context c, String pkg, boolean meta) { watch(c, pkg, meta, true, false); }
    static void watch(Context c, String pkg, boolean meta, boolean vr) { watch(c, pkg, meta, vr, false); }

    static void watch(Context c, String pkg, boolean meta, boolean vr, boolean isResume) {
        try {
            new File(c.getFilesDir(), "stop_watch").delete();
            c.startForegroundService(new Intent(c, ReturnService.class)
                    .putExtra(EXTRA_PKG, pkg)
                    .putExtra(EXTRA_META, meta)
                    .putExtra(EXTRA_VR, vr)
                    .putExtra(EXTRA_RESUME, isResume));
        } catch (Exception ignored) {
        }
    }

    static void stopWatching(Context c) {
        try {
            try (FileOutputStream o = new FileOutputStream(new File(c.getFilesDir(), "stop_watch"))) { o.write('1'); }
            c.stopService(new Intent(c, ReturnService.class));
        } catch (Exception ignored) { }
    }

    /** Flag file left when Metulas is brought back because the app closed (no boot screen, no card). */
    static boolean takeClosedFlag(Context c) {
        File f = new File(c.getFilesDir(), "app_closed");
        return f.exists() && f.delete();
    }

    static boolean hasInGameFlag(Context c) { return new File(c.getFilesDir(), "in_game").exists(); }

    static boolean hasUsageAccess(Context c) {
        try {
            android.app.AppOpsManager ops = (android.app.AppOpsManager) c.getSystemService(Context.APP_OPS_SERVICE);
            int mode = ops.unsafeCheckOpNoThrow(android.app.AppOpsManager.OPSTR_GET_USAGE_STATS, android.os.Process.myUid(), c.getPackageName());
            if (mode == android.app.AppOpsManager.MODE_DEFAULT)
                return c.checkSelfPermission(android.Manifest.permission.PACKAGE_USAGE_STATS) == android.content.pm.PackageManager.PERMISSION_GRANTED;
            return mode == android.app.AppOpsManager.MODE_ALLOWED;
        } catch (Exception e) {
            return false;
        }
    }

    /** Package of the app whose Meta button opened Metulas (show its card; closing the menu goes back), or null. */
    static String takeInGameFlag(Context c) {
        File f = new File(c.getFilesDir(), "in_game");
        if (!f.exists()) return null;
        try (BufferedReader r = new BufferedReader(new InputStreamReader(new FileInputStream(f)))) {
            String pkg = r.readLine();
            return pkg == null || pkg.trim().isEmpty() ? null : pkg.trim();
        } catch (Exception e) {
            return null;
        } finally {
            f.delete();
        }
    }

    /** Marks that Metulas is being opened over a running app (its card shows; closing the menu goes back into it). */
    static void setInGame(Context c, String pkg) {
        try (FileOutputStream o = new FileOutputStream(new File(c.getFilesDir(), "in_game"))) { o.write(pkg.getBytes()); }
        catch (Exception ignored) { }
    }

    /** What opens when Meta or Menu is pressed in this game. */
    static Intent menuFor(Context c, String pkg) {
        Intent i = new Intent(c, MainActivity.class).addFlags(
                Intent.FLAG_ACTIVITY_NEW_TASK
                        | Intent.FLAG_ACTIVITY_REORDER_TO_FRONT
                        | Intent.FLAG_ACTIVITY_SINGLE_TOP
                        | Intent.FLAG_ACTIVITY_NO_ANIMATION);
        if (pkg != null) i.putExtra(EXTRA_IN_GAME, pkg);
        return i;
    }

    /** Called by Metulas' activity when the headset closes it, so the watcher knows to wait for it to be gone. */
    static void mainClosing(Context c) {
        try (FileOutputStream o = new FileOutputStream(new File(c.getFilesDir(), "main_closing"))) {
            o.write(String.valueOf(android.os.Process.myPid()).getBytes());
        } catch (Exception ignored) {
        }
    }

    @Override public IBinder onBind(Intent i) { return null; }

    @Override public int onStartCommand(Intent intent, int flags, int startId) {
        try {
            NotificationManager nm = (NotificationManager) getSystemService(NOTIFICATION_SERVICE);
            if (nm != null) nm.createNotificationChannel(new NotificationChannel("metulas_return", "Return to Metulas", NotificationManager.IMPORTANCE_MIN));
            Notification n = new Notification.Builder(this, "metulas_return")
                    .setSmallIcon(R.mipmap.ic_launcher)
                    .setContentTitle("Metulas")
                    .setContentText("Metulas opens again when your app closes")
                    .setOngoing(true)
                    .build();
            if (android.os.Build.VERSION.SDK_INT >= 30) {
                startForeground(44, n, android.content.pm.ServiceInfo.FOREGROUND_SERVICE_TYPE_DATA_SYNC);
            } else {
                startForeground(44, n);
            }
        } catch (Throwable e) {
            stopSelf();
            return START_NOT_STICKY;
        }
        if (intent != null && ACTION_BRING_FRONT.equals(intent.getAction())) {
            String bp = intent.getStringExtra(EXTRA_PKG);
            if (bp != null && !bp.isEmpty()) setInGame(this, bp);
            launchMetulasNow(bp);
            if (watchPkg == null) { stopForeground(true); stopSelf(); }
            return START_NOT_STICKY;
        }
        String pkg = intent == null ? null : intent.getStringExtra(EXTRA_PKG);
        if (pkg == null) { stopForeground(true); stopSelf(); return START_NOT_STICKY; }
        new File(getFilesDir(), "stop_watch").delete();
        watchPkg = pkg;
        metaOn = intent.getBooleanExtra(EXTRA_META, true);
        watchVr = intent.getBooleanExtra(EXTRA_VR, true);
        watchResume = intent.getBooleanExtra(EXTRA_RESUME, false);
        watchStartedAt = System.currentTimeMillis();
        watchGen++;
        android.util.Log.w("Metulas", "return: watching " + pkg + (watchResume ? " (resumed)" : "")
                + (hasUsageAccess(this) ? "" : " (no usage access)"));
        if (thread == null || !thread.isAlive()) {
            thread = new Thread(this::loop, "metulas-return");
            thread.start();
        }
        if (!logWatchAlive && (logThread == null || !logThread.isAlive())) {
            logWatchAlive = true;
            logThread = new Thread(this::logWatchLoop, "metulas-return-log");
            logThread.setDaemon(true);
            logThread.start();
        }
        return START_NOT_STICKY;
    }

    @Override public void onDestroy() {
        logWatchAlive = false;
        super.onDestroy();
    }

    /** Instant Meta-button detection via READ_LOGS (works without DUMP permission, ~250ms faster than UsageEvents). */
    private void logWatchLoop() {
        long downAt = 0;
        while (logWatchAlive && watchPkg != null) {
            if (checkSelfPermission(android.Manifest.permission.READ_LOGS) != android.content.pm.PackageManager.PERMISSION_GRANTED) {
                return;
            }
            long now = System.currentTimeMillis();
            Process p = null;
            try {
                p = new ProcessBuilder("logcat", "-v", "brief", "-T",
                        String.format(Locale.US, "%d.%03d", now / 1000, now % 1000),
                        "-s", "SystemButtonHandler:V", "NavigatorController:V", "*:S")
                        .redirectErrorStream(true).start();
                BufferedReader r = new BufferedReader(new InputStreamReader(p.getInputStream()));
                String line;
                while (logWatchAlive && watchPkg != null && (line = r.readLine()) != null) {
                    if (!metaOn) continue;
                    if (line.contains("handleKeyEvent: 125 true") || line.contains("handleKeyEvent: 82 true")) {
                        downAt = SystemClock.uptimeMillis();
                    } else if (line.contains("handleKeyEvent: 125 false") || line.contains("handleKeyEvent: 82 false")) {
                        long up = SystemClock.uptimeMillis();
                        if (up - downAt < 450 && up - lastTriggerUptime > 1500 && watchPkg != null) {
                            long minWait = watchResume ? 1100 : 500;
                            if (System.currentTimeMillis() - watchStartedAt > minWait) {
                                lastTriggerUptime = up;
                                triggerInGameMenu(watchPkg, "log");
                            }
                        }
                    }
                }
            } catch (Exception ignored) {
            } finally {
                if (p != null) p.destroy();
            }
            try { Thread.sleep(1000); } catch (InterruptedException e) { return; }
        }
    }

    private boolean isShimActiveForPkg(String pkg) {
        if (pkg == null || pkg.isEmpty()) return false;
        File f = new File(getFilesDir(), "shim_active");
        if (!f.isFile()) return false;
        try (BufferedReader r = new BufferedReader(new InputStreamReader(new FileInputStream(f)))) {
            String line = r.readLine();
            return line != null && pkg.equals(line.trim());
        } catch (Exception ignored) {
            return false;
        }
    }


    private volatile boolean hosted;                 // the watched game runs inside Metulas (GameHost)

    private void triggerInGameMenu(String pkg, String src) {
        if (pkg == null) return;
        if (hosted) return;                          // the menu is in the game
        // ONLY defer to the in-game 3D shim when THIS exact package is actively connected from inside the game,
        // or while a game with an old built-in menu is still starting up (e.g. during Quest's "Restore / Open App" prompt)!
        if (isShimActiveForPkg(pkg) || (Original.changed(this, pkg) && System.currentTimeMillis() - watchStartedAt < 15000)) {
            android.util.Log.w("Metulas", "return: Meta/Menu (" + src + ") in " + pkg + " handled by in-game 3D shim");
            return;
        }
        android.util.Log.w("Metulas", "return: Meta/Menu (" + src + ") in " + pkg + ", opening Metulas (passthrough)");
        setInGame(this, pkg);
        launchMetulasNow(pkg);
    }

    private void launchMetulasNow(String inGamePkg) {
        try { startActivity(menuFor(this, inGamePkg)); } catch (Exception ignored) { }
    }

    private void loop() {
        UsageStatsManager usm = (UsageStatsManager) getSystemService(Context.USAGE_STATS_SERVICE);
        String me = getPackageName();
        new File(getFilesDir(), "main_closing").delete();
        long start = System.currentTimeMillis();
        long from = start - 250;
        LinkedHashSet<String> done = new LinkedHashSet<>();
        java.util.HashSet<String> logged = new java.util.HashSet<>();
        String front = null;
        boolean frontPaused = false;
        boolean asking = false;                      // Android asks something for the app (microphone…): nobody pressed Meta
        long askedAt = 0;                            // when that screen went away again
        long askingSince = 0;
        long frontPausedAt = 0;
        boolean seen = false;
        long seenAt = 0;
        long lastMenuAt = 0;
        long resumeGraceUntil = 0;
        int seenGen = -1;
        android.os.PowerManager pm = (android.os.PowerManager) getSystemService(Context.POWER_SERVICE);
        try {
            while (watchPkg != null && System.currentTimeMillis() - start < 6 * 3600_000L) {
                if (new File(getFilesDir(), "stop_watch").exists()) {
                    new File(getFilesDir(), "stop_watch").delete();
                    break;
                }
                long now = System.currentTimeMillis();
                int gen = watchGen;
                if (gen != seenGen) {
                    seenGen = gen;
                    hosted = asking = false; askedAt = 0;
                    start = now;
                    from = now - 200;
                    lastMenuAt = 0;
                    frontPaused = false;
                    frontPausedAt = 0;
                    if (watchResume) {
                        front = watchPkg;
                        seen = true;
                        seenAt = 0;
                        resumeGraceUntil = now + 2200;
                    } else {
                        front = null;
                        seen = false;
                        seenAt = 0;
                        resumeGraceUntil = now + 1500;
                    }
                }
                // Don't hammer UsageStatsManager while Metulas is front; poll fast (~90ms) while inside a game
                boolean hasLogs = checkSelfPermission(android.Manifest.permission.READ_LOGS) == android.content.pm.PackageManager.PERMISSION_GRANTED;
                long sleepMs = (me.equals(front) && !frontPaused) ? 280L : (hasLogs ? 200L : 90L);
                Thread.sleep(sleepMs);
                now = System.currentTimeMillis();
                UsageEvents ev = usm.queryEvents(from, now + 1000);
                from = now - (sleepMs + 450L);
                UsageEvents.Event e = new UsageEvents.Event();
                String action = null;
                long ws = watchStartedAt;
                while (ev != null && ev.hasNextEvent()) {
                    ev.getNextEvent(e);
                    int type = e.getEventType();
                    final boolean stopped = type == UsageEvents.Event.ACTIVITY_STOPPED;
                    if (type != UsageEvents.Event.ACTIVITY_RESUMED && type != UsageEvents.Event.ACTIVITY_PAUSED && !stopped) continue;
                    String pkg = e.getPackageName(), cls = e.getClassName() == null ? "" : e.getClassName();
                    if (stopped && !asks(pkg)) continue;            // only for Android's questions: one that is answered at once stops without ever having been paused
                    if (!done.add(e.getTimeStamp() + "|" + type + "|" + pkg + "|" + cls)) continue;
                    if (done.size() > 500) done.remove(done.iterator().next());
                    boolean resumed = type == UsageEvents.Event.ACTIVITY_RESUMED;
                    String watched = watchPkg;
                    if (watched == null) break;
                    boolean stale = e.getTimeStamp() < ws - 120;
                    if (pkg.equals(me) && cls.endsWith(".HostActivity")) {
                        if (stale) continue;
                        hosted = true;
                        pkg = watched;
                    }
                    final boolean asks = asks(pkg);
                    if (asks && !resumed) askedAt = now;            // the game under it may never have been paused, so nothing else says that it is over
                    if (resumed) {
                        if (asks) { asking = true; askingSince = now; askedAt = 0; }
                        else if (pkg.equals(watched) || pkg.equals(me)) asking = false;
                    }
                    if (pkg.equals(watched)) {
                        if (resumed) {
                            front = pkg;
                            frontPaused = false;
                            frontPausedAt = 0;
                            if (!seen) seenAt = now;
                            seen = true;
                            lastMenuAt = 0;
                        } else if (pkg.equals(front) && !stale) {
                            frontPaused = true;
                            if (frontPausedAt == 0) frontPausedAt = now;
                        }
                    } else if (pkg.equals(me)) {
                        boolean isOv = cls.endsWith("OverlayActivity");
                        if (isOv) {
                            if (resumed) {
                                lastMenuAt = now;
                            } else if (watched != null) {
                                front = watched;
                                frontPaused = false;
                                frontPausedAt = 0;
                            }
                        } else if (resumed) {
                            // Ignore stale ACTIVITY_RESUMED for Metulas from BEFORE Resume/launch settled
                            if (!stale && now - ws > (watchResume ? 1100 : 400)) {
                                front = pkg;
                                frontPaused = false;
                                frontPausedAt = 0;
                            }
                        } else {
                            // When resuming an ALREADY-RUNNING game (watchResume), Metulas pausing means the game is back in front!
                            // On fresh launches (!watchResume), never set seen=true until the game itself resumes (avoids Restore dialog bounce).
                            if (watchResume && now - ws < 3500) {
                                front = watched;
                                frontPaused = false;
                                frontPausedAt = 0;
                                seen = true;
                            } else if (pkg.equals(front)) {
                                frontPaused = true;
                            }
                        }
                    } else if (resumed && isSystemMenu(pkg, cls)) {
                        if (stale) continue;
                        long minAge = watchResume ? 900 : 2500;
                        boolean ageOk = seen && ((seenAt > 0 && now - seenAt > minAge) || (watchResume && now - ws > minAge));
                        if (metaOn && !asking && watched.equals(front) && !me.equals(front) && ageOk && now - lastMenuAt > 1200) {
                            action = "menu";
                        }
                    } else if (resumed && isHome(pkg, cls)) {
                        if (stale || now < resumeGraceUntil) continue;
                        boolean wasReallyRunning = seen && ((seenAt > 0 && now - seenAt > 2500) || (watchResume && now - ws > 1500));
                        if (watchVr && wasReallyRunning && watched.equals(front)) action = "closed";
                        else if (me.equals(front) && frontPaused && now - ws > 2500) action = "metulas_quit";
                    } else if (resumed && !isSystem(pkg) && !stale) {
                        watchPkg = pkg;
                        front = pkg;
                        frontPaused = false;
                        frontPausedAt = 0;
                        seen = true;
                        seenAt = now;
                    } else if (resumed && logged.add(pkg + "/" + cls)) {
                        android.util.Log.w("Metulas", "return: system screen " + pkg + "/" + cls);
                    }
                }
                if (asking && (askedAt > 0 && now - askedAt > 900 || now - askingSince > 30_000)) { asking = false; askedAt = 0; }        // never deaf to the Meta button for good
                // On Quest Horizon OS v65+, pressing Meta a 2nd/3rd time often pauses the game WITHOUT re-emitting
                // a fresh ACTIVITY_RESUMED for com.oculus.panelapp.* (the panel activity stays alive).
                // Detect that cleanly when the watched game stays paused >= 180ms while screen is on and no other app took over!
                String curWatched = watchPkg;
                if (action == null && metaOn && !asking && curWatched != null && curWatched.equals(front) && frontPaused
                        && frontPausedAt > 0 && now - frontPausedAt >= 180 && now - lastMenuAt > 1500) {
                    long minAge = watchResume ? 900 : 2500;
                    boolean ageOk = seen && ((seenAt > 0 && now - seenAt > minAge) || (watchResume && now - ws > minAge));
                    boolean screenOn = pm == null || pm.isInteractive();
                    if (ageOk && screenOn && !isShimActiveForPkg(curWatched)) {
                        action = "menu";
                    }
                }
                if ("menu".equals(action)) {
                    long up = SystemClock.uptimeMillis();
                    if (up - lastTriggerUptime > 1200) {
                        lastTriggerUptime = up;
                        triggerInGameMenu(watchPkg, "usage");
                    }
                    front = me;
                    frontPaused = false;
                    frontPausedAt = 0;
                    lastMenuAt = now;
                } else if ("closed".equals(action)) {
                    android.util.Log.w("Metulas", "return: " + watchPkg + " closed, bringing Metulas back");
                    bringBack(usm);
                    break;
                } else if ("metulas_quit".equals(action)) {
                    android.util.Log.w("Metulas", "return: Metulas was quit");
                    break;
                }
                if (!seen && now - start > 45_000) break;
            }
        } catch (InterruptedException ignored) {
        }
        logWatchAlive = false;
        stopForeground(true);
        stopSelf();
    }

    private void bringBack(UsageStatsManager usm) throws InterruptedException {
        File closing = new File(getFilesDir(), "main_closing");
        long t0 = System.currentTimeMillis(), opened = 0;
        int waitedPid = -1;
        while (System.currentTimeMillis() - t0 < 6000) {
            long now = System.currentTimeMillis();
            int pid = readPid(closing);
            if (pid > 0 && pid != waitedPid) {
                while (new File("/proc/" + pid).exists() && System.currentTimeMillis() - now < 3000) Thread.sleep(16);
                waitedPid = pid;
                closing.delete();
                android.util.Log.w("Metulas", "return: old Metulas closed after " + (System.currentTimeMillis() - t0) + " ms");
                openMetulas();
                return;
            }
            if (opened == 0 && now - t0 > 350) { openMetulas(); opened = now; }
            if (opened != 0 && now - opened > 2500) return;
            Thread.sleep(20);
        }
    }

    private void openMetulas() {
        try { new File(getFilesDir(), "app_closed").createNewFile(); } catch (Exception ignored) { }
        launchMetulasNow(null);
    }

    private static int readPid(File f) {
        if (!f.exists()) return -1;
        try (BufferedReader r = new BufferedReader(new InputStreamReader(new FileInputStream(f)))) {
            return Integer.parseInt(r.readLine().trim());
        } catch (Exception e) {
            return -1;
        }
    }

    /** Android asks the player something for the app (microphone…). */
    private static boolean asks(String pkg) { return pkg.equals("com.android.permissioncontroller") || pkg.equals("com.google.android.permissioncontroller") || pkg.equals("com.android.packageinstaller"); }

    /** The headset's own Universal Menu / system overlay packages (Meta button press). */
    static boolean isSystemMenu(String pkg, String cls) {
        if (pkg == null) return false;
        String c = cls == null ? "" : cls;
        if (c.contains("Guardian") || c.contains("Dialog") || c.contains("Permission")
                || c.contains("Keyboard") || c.contains("IME") || c.contains("Avatar")
                || c.contains("PackageInstaller") || c.contains("Integrity")
                || c.contains("Restore") || c.contains("Unofficial") || c.contains("Prompt")
                || c.contains("Alert"))
            return false;
        if (pkg.equals("com.oculus.panelapp.library")
                || pkg.equals("com.oculus.panelapp.anytimeui")
                || pkg.equals("com.oculus.panelapp.kiosk")
                || pkg.equals("com.oculus.panelapp.settings")
                || pkg.equals("com.oculus.panelapp.bar")
                || pkg.equals("com.oculus.panelapp.displaybar")
                || pkg.equals("com.oculus.panelapp.bloom")
                || pkg.equals("com.oculus.panelapp.universalmenu")
                || pkg.equals("com.oculus.panelapp.navigator")
                || pkg.equals("com.oculus.panelapp.quicksettings")
                || pkg.equals("com.oculus.panelapp.dock")
                || pkg.startsWith("com.oculus.panelapp.")
                || pkg.startsWith("com.meta.horizon.panelapp.")
                || pkg.startsWith("com.meta.panelapp.")
                || pkg.equals("com.oculus.systemux")
                || pkg.equals("com.meta.systemux")) {
            return true;
        }
        return pkg.equals("com.oculus.vrshell") && !c.endsWith("HomeActivity");
    }

    /** The headset's own home (what comes up after an app is quit). */
    private static boolean isHome(String pkg, String cls) {
        return (pkg.equals("com.oculus.vrshell") && cls.endsWith("HomeActivity")) || pkg.equals("com.oculus.shellenv");
    }

    private static boolean isSystem(String pkg) {
        return pkg.startsWith("com.oculus.") || pkg.startsWith("com.meta.") || pkg.startsWith("com.android.")
                || pkg.equals("android") || pkg.startsWith("com.facebook.");
    }
}
