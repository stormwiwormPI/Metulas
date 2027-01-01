package com.stormwiwormpi.metulas;

import android.annotation.SuppressLint;
import android.content.AttributionSource;
import android.content.Context;
import android.content.ContextWrapper;
import android.content.Intent;
import android.graphics.Bitmap;
import android.hardware.HardwareBuffer;
import android.hardware.display.DisplayManager;
import android.hardware.display.VirtualDisplay;
import android.os.Binder;
import android.os.Build;
import android.os.Bundle;
import android.os.IBinder;
import android.os.Looper;
import android.os.Parcel;
import android.view.InputDevice;
import android.view.InputEvent;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.Surface;

import java.lang.reflect.Constructor;
import java.lang.reflect.Field;
import java.lang.reflect.Method;
import java.net.InetAddress;
import java.net.ServerSocket;
import java.net.Socket;
import java.util.concurrent.ConcurrentHashMap;

/**
 * Opens normal apps inside Metulas' windows. Android lets only the system and its debugging user ("shell") put another app on a display of one's own, so
 * this class does not run in Metulas: Android's own `app_process` starts it as that user, after the owner of the device allowed it once through Android's
 * debugging settings (see {@link WindowLink}). It takes orders from Metulas alone and is gone after a restart of the device.
 */
@SuppressLint({"PrivateApi", "DiscouragedPrivateApi", "SoonBlockedPrivateApi"})
public final class WindowServer extends Binder {
    static final int VERSION = 4, PORT = 37653;
    static final int OPEN = 1, TOUCH = 2, SCROLL = 3, KEY = 4, SURFACE = 5, CLOSE = 6, HELLO = 7, QUIT = 8, SHOT = 9, PART = 10, WATCH = 11, LAST = 12, ALL = 13, AROUND = 14, POSES = 15;
    static final String AUTHORITY = "com.stormwiwormpi.metulas.windows", PKG = "com.stormwiwormpi.metulas";

    private static Context context;
    private static Object am;                   // IActivityManager
    private int owner = -1;                     // Metulas' uid: nobody else is listened to
    private IBinder alive;                      // Metulas' process
    private final ConcurrentHashMap<Integer, VirtualDisplay> displays = new ConcurrentHashMap<>();
    private final ConcurrentHashMap<Integer, Long> down = new ConcurrentHashMap<>();

    public static void main(String[] args) {
        try {
            Looper.prepareMainLooper();
            context = shell();
            am = service("activity", "android.app.IActivityManager$Stub");
            final WindowServer s = new WindowServer();
            s.owner = uid();
            final ServerSocket bell = new ServerSocket(PORT, 4, InetAddress.getByName("127.0.0.1"));     // fails when one is running already
            s.introduce();
            // Metulas rings here when it starts; the answer always goes to Metulas itself, whoever rang
            new Thread(() -> {
                long last = 0;
                while (true) try (Socket c = bell.accept()) {
                    long t = android.os.SystemClock.uptimeMillis();
                    if (t - last < 300) continue;
                    last = t;
                    if (s.alive == null || !s.alive.isBinderAlive()) { s.owner = uid(); s.introduce(); }
                } catch (Throwable t) { log("bell", t); try { Thread.sleep(500); } catch (InterruptedException ignored) { } }
            }, "bell").start();
            System.out.println("Metulas windows are ready");
            Looper.loop();
        } catch (Throwable t) { log("start", t); System.out.println("failed: " + t); System.exit(1); }
    }

    private static void log(String what, Throwable t) { android.util.Log.w("MetulasWindows", what, t); }

    // ---------------------------------------------------------------- being the shell user

    /** A context in the name of Android's shell; there is no app around this process to give one. */
    private static Context shell() throws Exception {
        Class<?> at = Class.forName("android.app.ActivityThread");
        Constructor<?> k = at.getDeclaredConstructor(); k.setAccessible(true);
        Object thread = k.newInstance();
        Field cur = at.getDeclaredField("sCurrentActivityThread"); cur.setAccessible(true); cur.set(null, thread);
        Field sys = at.getDeclaredField("mSystemThread"); sys.setAccessible(true); sys.setBoolean(thread, true);
        Context base = (Context) at.getDeclaredMethod("getSystemContext").invoke(thread);
        return new ContextWrapper(base) {
            @Override public String getPackageName() { return "com.android.shell"; }
            @Override public String getOpPackageName() { return "com.android.shell"; }
            @Override public Context getApplicationContext() { return this; }
            @Override public Context createPackageContext(String p, int f) { return this; }
            @Override public AttributionSource getAttributionSource() { return new AttributionSource.Builder(android.os.Process.myUid()).setPackageName("com.android.shell").build(); }
        };
    }
    private static Object service(String name, String stub) throws Exception {
        IBinder b = (IBinder) Class.forName("android.os.ServiceManager").getMethod("getService", String.class).invoke(null, name);
        return Class.forName(stub).getMethod("asInterface", IBinder.class).invoke(null, b);
    }
    private static int uid() throws Exception { return context.getPackageManager().getPackageUid(PKG, 0); }

    /** Hands this object to Metulas, through its content provider. */
    private void introduce() throws Exception {
        IBinder token = new Binder();
        Object holder = am.getClass().getMethod("getContentProviderExternal", String.class, int.class, IBinder.class, String.class).invoke(am, AUTHORITY, 0, token, null);
        if (holder == null) { log("Metulas does not answer", null); return; }
        try {
            Field f = holder.getClass().getDeclaredField("provider"); f.setAccessible(true);
            Object p = f.get(holder);
            Bundle x = new Bundle(); x.putBinder("server", this); x.putInt("version", VERSION);
            Class<?> c = p.getClass(); Bundle r;
            if (Build.VERSION.SDK_INT >= 31) r = (Bundle) c.getMethod("call", AttributionSource.class, String.class, String.class, String.class, Bundle.class).invoke(p, context.getAttributionSource(), AUTHORITY, "hello", null, x);
            else if (Build.VERSION.SDK_INT == 30) r = (Bundle) c.getMethod("call", String.class, String.class, String.class, String.class, String.class, Bundle.class).invoke(p, "com.android.shell", null, AUTHORITY, "hello", null, x);
            else r = (Bundle) c.getMethod("call", String.class, String.class, String.class, String.class, Bundle.class).invoke(p, "com.android.shell", AUTHORITY, "hello", null, x);
            final IBinder a = r == null ? null : r.getBinder("alive");
            if (a != null) { alive = a; a.linkToDeath(() -> { for (Integer d : displays.keySet()) close(d); calls = 0; quiet(); }, 0);      // a game in front goes on: Metulas comes back for its pictures
                }
        } finally { am.getClass().getMethod("removeContentProviderExternal", String.class, IBinder.class).invoke(am, AUTHORITY, token); }
    }

    // ---------------------------------------------------------------- orders

    @Override protected boolean onTransact(int code, Parcel in, Parcel out, int flags) throws android.os.RemoteException {
        if (code < OPEN || code > POSES) return super.onTransact(code, in, out, flags);
        if (Binder.getCallingUid() != owner) throw new SecurityException("only Metulas");
        long id = Binder.clearCallingIdentity();
        try {
            int r = 0;
            switch (code) {
                case HELLO: r = VERSION; break;
                case OPEN: r = open(Surface.CREATOR.createFromParcel(in), in.readInt(), in.readInt(), in.readInt(), in.readString()); break;
                case TOUCH: touch(in.readInt(), in.readInt(), in.readFloat(), in.readFloat()); break;
                case SCROLL: scroll(in.readInt(), in.readFloat(), in.readFloat(), in.readFloat()); break;
                case KEY: { int d = in.readInt(); inject(KeyEvent.CREATOR.createFromParcel(in), d); break; }
                case SURFACE: { VirtualDisplay v = displays.get(in.readInt()); Surface s = in.readInt() != 0 ? Surface.CREATOR.createFromParcel(in) : null; if (v != null) v.setSurface(s); break; }
                case CLOSE: close(in.readInt()); break;
                case SHOT: shot = grab(); shotAt = android.os.SystemClock.uptimeMillis(); r = shot == null ? -1 : shot.length; break;
                case WATCH: { final String pkg = in.readString(); final float[] cal = in.createFloatArray(), net = in.createFloatArray(), eyes = in.createFloatArray(); watch(pkg); play(watched, cal, net, eyes); break; }
                case AROUND: if (out != null) { out.writeNoException(); around(out); } return true;
                case POSES: if (out != null) { final float[] cal = poses(in.createDoubleArray()); out.writeNoException(); out.writeFloatArray(cal); } return true;
                case LAST: r = last(in.readString()); break;
                case ALL: {                         // the whole picture at once, in memory that both can see
                    final byte[] s = shot;
                    if (out == null) break;
                    if (s == null) { out.writeNoException(); out.writeInt(-1); return true; }
                    final android.os.SharedMemory m = android.os.SharedMemory.create("metulas", s.length);
                    try {
                        final java.nio.ByteBuffer b = m.mapReadWrite(); b.put(s); android.os.SharedMemory.unmap(b);
                        m.setProtect(android.system.OsConstants.PROT_READ);
                        out.writeNoException(); out.writeInt(s.length); m.writeToParcel(out, 0);
                    } finally { m.close(); }
                    return true;
                }
                case PART: {
                    final byte[] s = shot; final int from = in.readInt(), n = in.readInt();
                    if (out == null) break;
                    out.writeNoException();
                    if (s == null || from < 0 || n < 0 || from + n > s.length) { out.writeInt(-1); return true; }
                    out.writeInt(n); out.writeByteArray(s, from, n);
                    if (from + n == s.length) shot = null;              // it isn't kept any longer than needed
                    return true;
                }
                case QUIT: for (Integer d : displays.keySet()) close(d); new Thread(() -> { try { Thread.sleep(100); } catch (InterruptedException ignored) { } System.exit(0); }).start(); break;
            }
            if (out != null) { out.writeNoException(); out.writeInt(r); }
        } catch (Throwable t) {
            log("order " + code, t);
            if (out != null) { out.setDataPosition(0); out.writeNoException(); out.writeInt(-1); }
        } finally { Binder.restoreCallingIdentity(id); }
        return true;
    }

    // ---------------------------------------------------------------- the picture of a game that runs as its own app (Still.java)

    private volatile byte[] shot; private volatile long shotAt; private volatile boolean grabbing;
    private volatile String watched; private volatile java.lang.Process log;

    /** What the headset's screen shows now, for both eyes: width, height, format and colours in 16 bytes, then the pixels. It stays in memory, nothing is saved. */
    private static byte[] grab() {
        try (HardwareBuffer f = frame(1)) {
            if (f != null) {
                final Bitmap b = Bitmap.wrapHardwareBuffer(f, null).copy(Bitmap.Config.ARGB_8888, false); final int w = b.getWidth(), h = b.getHeight();
                final byte[] all = new byte[16 + w * h * 4]; final java.nio.ByteBuffer o = java.nio.ByteBuffer.wrap(all).order(java.nio.ByteOrder.LITTLE_ENDIAN);
                o.putInt(w).putInt(h).putInt(1).putInt(0); b.copyPixelsToBuffer(o); b.recycle();
                return all;
            }
        } catch (Throwable t) { log("picture", t); }
        try {
            final java.lang.Process p = new ProcessBuilder("screencap").start();
            byte[] b = null; int n = 0;
            try (java.io.InputStream in = p.getInputStream()) {
                final byte[] head = new byte[16];
                while (n < 16) { int k = in.read(head, n, 16 - n); if (k < 0) return null; n += k; }
                final java.nio.ByteBuffer h = java.nio.ByteBuffer.wrap(head).order(java.nio.ByteOrder.LITTLE_ENDIAN);
                final long size = 16 + (long) h.getInt(0) * h.getInt(4) * 4;
                if (h.getInt(8) != 1 || size < 16 || size > 120_000_000) return null;              // 1: RGBA, 8 bits each
                b = new byte[(int) size]; System.arraycopy(head, 0, b, 0, 16);
                for (int k; n < b.length && (k = in.read(b, n, b.length - n)) > 0; ) n += k;
            }
            p.waitFor();
            return n == b.length ? b : null;
        } catch (Throwable t) { log("picture", t); return null; }
    }

    /** While this game is in front the Meta button takes its picture, the moment it goes down: Metulas is there only after that, and the game stands still by then. */
    private synchronized void watch(String pkg) {
        watched = pkg == null || pkg.isEmpty() ? null : pkg;
        if (watched == null) { final java.lang.Process l = log; log = null; if (l != null) l.destroy(); return; }
        if (log != null && log.isAlive()) return;
        new Thread(() -> {
            java.lang.Process p = null;
            try {
                final long now = System.currentTimeMillis();
                log = p = new ProcessBuilder("logcat", "-v", "brief", "-T", String.format(java.util.Locale.US, "%d.%03d", now / 1000, now % 1000), "-s", "SystemButtonHandler:V", "*:S").redirectErrorStream(true).start();
                final java.io.BufferedReader r = new java.io.BufferedReader(new java.io.InputStreamReader(p.getInputStream()));
                for (String l; watched != null && (l = r.readLine()) != null; ) {
                    if (!l.contains("handleKeyEvent: 125 true") || android.os.SystemClock.uptimeMillis() - shotAt < 700) continue;
                    grabbing = true;
                    try { final long t = System.nanoTime(); shot = grab(); shotAt = android.os.SystemClock.uptimeMillis(); shotTurn = turned(t + 6_000_000); } finally { grabbing = false; }
                }
            } catch (Throwable t) { if (watched != null) log("button", t); } finally { if (p != null) p.destroy(); }
        }, "button").start();
    }

    // ---------------------------------------------------------------- what is around you in that game (Around.java)

    private static Object screens; private static Method shoot, listener; private static Class<?> ask; private static boolean noFrames;
    /** The screen as it is now, smaller if wanted ({@code scale} up to 1); null when this Android can't. */
    private static synchronized HardwareBuffer frame(float scale) {
        if (noFrames) return null;
        try {
            if (shoot == null) {
                screens = service("window", "android.view.IWindowManager$Stub"); Method how = null;
                for (Method m : screens.getClass().getMethods()) if (m.getName().equals("captureDisplay") && m.getParameterCount() == 3) how = m;
                if (how == null) throw new NoSuchMethodException("captureDisplay");
                final String args = how.getParameterTypes()[1].getName();                // android.window.ScreenCapture$CaptureArgs, or a newer Android's name for it
                ask = Class.forName(args + "$Builder"); listener = Class.forName(args.substring(0, args.indexOf('$'))).getMethod("createSyncCaptureListener"); shoot = how;
            }
            final Constructor<?> k = ask.getDeclaredConstructor(); k.setAccessible(true); final Object b = k.newInstance();
            if (scale < 1) { Method s = null; for (Class<?> c = ask; c != null && s == null; c = c.getSuperclass()) for (Method m : c.getDeclaredMethods()) if (m.getName().equals("setFrameScale") && m.getParameterCount() == 1) { s = m; break; } s.setAccessible(true); s.invoke(b, scale); }
            final Object wait = listener.invoke(null);
            shoot.invoke(screens, 0, ask.getMethod("build").invoke(b), wait);
            final Method get = wait.getClass().getMethod("getBuffer"); get.setAccessible(true);
            final Object r = get.invoke(wait);
            return r == null ? null : (HardwareBuffer) r.getClass().getMethod("getHardwareBuffer").invoke(r);
        } catch (Throwable t) { noFrames = true; log("frame", t); return null; }
    }

    private volatile Around.Head head; private Around.Memory mem; private float[] calNow, netNow, eyesNow; private String of;
    private volatile float[] shotTurn; private volatile Thread player; private volatile long idleSince; private volatile String playing;
    private int small, big; private long smallMs, bigMs;

    /** This game is in front, or none: from now on what is to be seen in it is kept, for as long as it is needed. */
    private void play(String pkg, float[] cal, float[] net, float[] eyes) {
        if (pkg == null) { if (playing != null) idleSince = android.os.SystemClock.uptimeMillis(); playing = null; return; }
        synchronized (this) {
            shotTurn = null; playing = pkg;
            if (!pkg.equals(of)) { if (mem != null) synchronized (mem) { mem.forget(); } mem = null; of = null; }       // never what was seen in another game
            if (cal == null || net == null || eyes == null || noFrames) return;
            if (!pkg.equals(of) || mem == null || !java.util.Arrays.equals(net, netNow) || !java.util.Arrays.equals(cal, calNow)) {
                if (mem != null) synchronized (mem) { mem.forget(); }
                of = pkg; netNow = net; calNow = cal; eyesNow = eyes; head = new Around.Head(cal);
                mem = new Around.Memory(new Around.Lens(net, eyes), b -> { if (b instanceof HardwareBuffer) ((HardwareBuffer) b).close(); });
            }
            sensor(true);
            if (player == null) { player = new Thread(this::run, "around"); player.start(); }
        }
    }
    private void run() {
        android.os.Process.setThreadPriority(8);                    // the game goes first
        int dark = 0; long looked = 0, wanted = 0, seen = android.os.SystemClock.uptimeMillis(), came = 0; boolean front = false; String last = null;
        try {
            while (true) {
                final long now = android.os.SystemClock.uptimeMillis(); final String p = playing; final Around.Head h = head; final Around.Memory m = mem;
                if (noFrames) break;
                if (now - (p == null ? idleSince : seen) > 600_000) synchronized (this) { if (p == playing) { end(); return; } }      // nobody was in the game for ten minutes
                if (p == null) seen = now;
                if (p != last) { last = p; front = false; looked = 0; }
                if (p == null || m == null || grabbing || now - shotAt < 3000) { looked = 0; Thread.sleep(150); continue; }    // after the button Metulas comes, that isn't the game
                if (now - looked > 500) { looked = now; final boolean f = front(p); if (f && !front) came = now; front = f; if (f) seen = now; }
                if (!front || now - came < 1500) { Thread.sleep(front ? 100 : 400); continue; }                         // what was there before is still to be seen for a moment
                final long t = System.nanoTime(); int[] px; int w, hh;
                try (HardwareBuffer f = frame(.125f)) {
                    if (f == null) break;
                    final Bitmap b = Bitmap.wrapHardwareBuffer(f, null).copy(Bitmap.Config.ARGB_8888, false); w = b.getWidth(); hh = b.getHeight(); px = new int[w * hh]; b.getPixels(px, 0, w, 0, 0, w, hh); b.recycle();
                }
                final float[] q = h.at(t + 4_000_000 + lag()); final Around.Look l = new Around.Look(m.lens, px, w, hh);
                if (q == null) { Thread.sleep(200); continue; }
                boolean want; synchronized (m) { want = m.look(l, q, now); }
                dark = l.light < 1.5f ? dark + 1 : 0; small++; smallMs += (System.nanoTime() - t) / 1000;
                if (want && wanted == 0) wanted = now;
                if (!want) wanted = 0;
                if (want && (h.speed() < 70 || now - wanted > 900) && !grabbing && p.equals(playing)) {
                    wanted = 0; final long tb = System.nanoTime(); final HardwareBuffer b = frame(.4f); Thread.sleep(16); final float[] qb = h.at(tb + 5_000_000 + lag());
                    if (b != null && (qb == null || grabbing || !front(p))) b.close();
                    else if (b != null) synchronized (m) { m.keep(new Around.Kept(l, m.world(qb), now, b)); }
                    big++; bigMs += (System.nanoTime() - tb) / 1000;
                }
                Thread.sleep(dark > 6 ? 1000 : Math.max(50, 165 - (android.os.SystemClock.uptimeMillis() - now)));
            }
        } catch (Throwable t) { log("around", t); }
        end();
    }
    private synchronized void end() { player = null; if (mem != null) synchronized (mem) { mem.forget(); } mem = null; of = null; quiet(); }
    private static String beside;                                    // for the log
    /** Is this game what you see? Not while a menu of Meta's or another app is in front of it. */
    private static boolean front(String pkg) {
        try {
            final java.util.List<android.app.ActivityManager.RunningTaskInfo> l = ((android.app.ActivityManager) context.getSystemService(Context.ACTIVITY_SERVICE)).getRunningTasks(1);
            final android.content.ComponentName top = l == null || l.isEmpty() ? null : l.get(0).topActivity;
            if (top == null || pkg.equals(top.getPackageName())) return true;
            if (!top.getPackageName().equals(beside)) { beside = top.getPackageName(); log("not looking around: " + beside + " is in front of " + pkg, null); }
            return false;
        } catch (Throwable t) { return true; }
    }
    private long lag() { final float[] c = calNow; return c != null && c.length > 8 ? (long) (c[8] * 1e9) : 0; }
    private float[] turned(long t) {
        final Around.Head h = head; final Around.Memory m = mem; if (h == null || m == null) return null;
        final float[] q = h.at(t + lag());
        if (q == null) return null;
        synchronized (m) { return m.world(q); }
    }
    /** How the head was turned when the last picture was taken, and the pictures from old to new: turn (4), turn of its small one (4), age (ms), colours, the picture. */
    private void around(Parcel out) {
        final Around.Memory m = mem; final float[] q = shotTurn; final long now = android.os.SystemClock.uptimeMillis();
        if (m == null || q == null) { out.writeInt(-1); return; }
        synchronized (m) {
            out.writeInt(m.kept.size()); out.writeFloatArray(q);
            for (Around.Kept k : m.kept) { out.writeFloatArray(k.q); out.writeFloatArray(k.look.q); out.writeInt((int) (now - k.at)); out.writeByteArray(k.look.rgb); ((HardwareBuffer) k.big).writeToParcel(out, 0); }
            out.writeString(small + " small pictures, " + (small == 0 ? 0 : smallMs / small / 1000f) + " ms each, " + big + " big, " + (big == 0 ? 0 : bigMs / big / 1000f) + " ms, " + m.turns + " turns by stick, " + m.cuts + " new places");
        }
    }

    // the motion sensor: temperature, pull (3), turning (3), several readings at once
    private android.os.HandlerThread sense; private android.hardware.SensorEventListener hears; private volatile long calls = -1_000_000; private boolean deaf;
    private final Feel feel = new Feel();
    private synchronized void sensor(boolean on) {
        final android.hardware.SensorManager sm = (android.hardware.SensorManager) context.getSystemService(Context.SENSOR_SERVICE);
        if (!on) { if (hears != null) { sm.unregisterListener(hears); hears = null; sense.quit(); sense = null; } return; }
        if (hears != null) return;
        android.hardware.Sensor imu = null;
        for (android.hardware.Sensor s : sm.getSensorList(android.hardware.Sensor.TYPE_ALL)) if (String.valueOf(s.getStringType()).contains("hmd_imu")) imu = s;
        if (imu == null) { if (!deaf) log("no motion sensor", null); deaf = true; return; }
        sense = new android.os.HandlerThread("feel", -4); sense.start();
        hears = new android.hardware.SensorEventListener() {
            private final float[][] few = new float[64][]; private int n; private long at, before;
            @Override public void onAccuracyChanged(android.hardware.Sensor s, int a) { }
            @Override public void onSensorChanged(android.hardware.SensorEvent e) {
                if (e.values.length < 7) return;
                if (e.timestamp != at && n > 0) {                   // what came together belongs to the time since the ones before
                    final float dt = before == 0 ? 0 : (at - before) / 1e9f / n; final Around.Head h = head;
                    if (dt > 0 && dt < .02f) { for (int i = 0; i < n; i++) { final float[] v = few[i]; if (h != null) h.add(v[4], v[5], v[6], v[1], v[2], v[3], dt); feel.add(v[4], v[5], v[6], dt); } if (h != null) h.mark(at); feel.mark(at); }
                    before = at; n = 0;
                }
                at = e.timestamp; if (n < few.length) few[n++] = java.util.Arrays.copyOf(e.values, 7);
            }
        };
        if (!sm.registerListener(hears, imu, 10_000, new android.os.Handler(sense.getLooper()))) { log("motion sensor refused", null); hears = null; sense.quit(); sense = null; }
    }

    /** The turning alone, as the sensor has it: compared with how the headset knows the head turned, it tells how the sensor sits ({@link Around#calibrate}). */
    private static final class Feel {
        private float[] q = {0, 0, 0, 1}; private final long[] at = new long[4096]; private final float[][] was = new float[4096][]; private int n;
        synchronized void add(float x, float y, float z, float dt) { q = Around.mul(q, Around.exp(x * dt, y * dt, z * dt)); }
        synchronized void mark(long t) { Around.unit(q); at[n & 4095] = t; was[n & 4095] = q; n++; }
        synchronized float[] at(long t) {
            int lo = Math.max(0, n - 4095), hi = n - 1;
            if (n < 2 || t < at[lo & 4095] || t > at[hi & 4095]) return null;
            while (hi - lo > 1) { final int m = (lo + hi) >>> 1; if (at[m & 4095] <= t) lo = m; else hi = m; }
            final float[] a = was[lo & 4095], d = Around.log(Around.mul(Around.inv(a), was[hi & 4095])); final float k = (t - at[lo & 4095]) / (float) Math.max(1, at[hi & 4095] - at[lo & 4095]);
            return Around.mul(a, Around.exp(d[0] * k, d[1] * k, d[2] * k));
        }
    }
    /** The sensor sleeps when nobody needs it. */
    private synchronized void quiet() { if (player == null && android.os.SystemClock.uptimeMillis() - calls > 5000) sensor(false); }
    private final java.util.ArrayList<double[]> knows = new java.util.ArrayList<>();
    /** The head as Metulas knows it: time and turn, 5 numbers each. Null until enough has been seen; then turn (4), stillness (3), how far off, how much later (s). */
    private float[] poses(double[] p) {
        if (p == null) { knows.clear(); calls = 0; quiet(); return null; }
        calls = android.os.SystemClock.uptimeMillis(); sensor(true);
        for (int i = 0; i + 4 < p.length; i += 5) { final double[] last = knows.isEmpty() ? null : knows.get(knows.size() - 1); if (last == null || p[i] - last[0] > 3e7) knows.add(new double[]{p[i], p[i + 1], p[i + 2], p[i + 3], p[i + 4]}); }
        while (!knows.isEmpty() && knows.get(knows.size() - 1)[0] - knows.get(0)[0] > 35e9) knows.remove(0);
        float[] best = null; float late = 0;
        for (int ms = -40; ms <= 80; ms += 10) {
            final java.util.List<float[]> pairs = new java.util.ArrayList<>();
            for (int i = 0, j = 0; i < knows.size(); i = Math.max(i + 1, j - 1)) {
                final double[] a = knows.get(i); for (j = i + 1; j < knows.size() && knows.get(j)[0] - a[0] < 1.4e8; j++) { }
                if (j >= knows.size()) break;
                final double[] b = knows.get(j); if (b[0] - a[0] > 2.5e8) continue;
                final float[] x = Around.log(Around.mul(Around.inv(new float[]{(float) a[1], (float) a[2], (float) a[3], (float) a[4]}), new float[]{(float) b[1], (float) b[2], (float) b[3], (float) b[4]}));
                if (x[0] * x[0] + x[1] * x[1] + x[2] * x[2] < 4e-4) continue;
                final float[] s0 = feel.at((long) a[0] + ms * 1_000_000L), s1 = feel.at((long) b[0] + ms * 1_000_000L); if (s0 == null || s1 == null) continue;
                final float[] s = Around.log(Around.mul(Around.inv(s0), s1)); pairs.add(new float[]{x[0], x[1], x[2], s[0], s[1], s[2], (float) ((b[0] - a[0]) / 1e9)});
            }
            final float[] c = Around.calibrate(pairs); if (c != null && (best == null || c[7] < best[7])) { best = c; late = ms / 1000f; }
        }
        if (best == null || best[7] > .08f) return null;
        final float[] r = java.util.Arrays.copyOf(best, 9); r[8] = late;
        return r;
    }
    /** The size of the picture from when the button was pressed in this game just now; -1 when there is none. */
    private int last(String pkg) throws InterruptedException {
        for (int i = 0; i < 60 && grabbing; i++) Thread.sleep(20);
        final byte[] s = shot;
        return s != null && pkg != null && pkg.equals(watched) && android.os.SystemClock.uptimeMillis() - shotAt < 15_000 ? s.length : -1;
    }

    /** A new display that shows on Metulas' surface, with the app on it. Returns the display's number, -1 when it did not work. */
    private int open(Surface s, int w, int h, int dpi, String component) throws Exception {
        int f = DisplayManager.VIRTUAL_DISPLAY_FLAG_PUBLIC | DisplayManager.VIRTUAL_DISPLAY_FLAG_PRESENTATION | DisplayManager.VIRTUAL_DISPLAY_FLAG_OWN_CONTENT_ONLY
                | 1 << 6 /* touch */ | 1 << 8 /* its apps end with it */;
        if (Build.VERSION.SDK_INT >= 33) f |= 1 << 10 /* trusted */ | 1 << 11 /* a group of its own */ | 1 << 12 /* never locked */ | 1 << 13 /* no touch sounds */;
        if (Build.VERSION.SDK_INT >= 34) f |= 1 << 14 /* keeps its own focus */;
        Constructor<DisplayManager> k = DisplayManager.class.getDeclaredConstructor(Context.class); k.setAccessible(true);
        DisplayManager dm = k.newInstance(context);
        VirtualDisplay v = null;
        try { v = dm.createVirtualDisplay("Metulas window", w, h, dpi, s, f); } catch (SecurityException e) { log("trusted display", e); }
        if (v == null) v = dm.createVirtualDisplay("Metulas window", w, h, dpi, s, f & 0x3FF);
        if (v == null) return -1;
        final int id = v.getDisplay().getDisplayId();
        displays.put(id, v);
        try {       // the on-screen keyboard opens inside the window
            Object wm = service("window", "android.view.IWindowManager$Stub");
            if (Build.VERSION.SDK_INT >= 31) wm.getClass().getMethod("setDisplayImePolicy", int.class, int.class).invoke(wm, id, 0);
            else wm.getClass().getMethod("setShouldShowIme", int.class, boolean.class).invoke(wm, id, true);
        } catch (Throwable t) { log("keyboard", t); }
        if (!start(id, component)) { close(id); return -1; }
        return id;
    }

    private boolean start(int display, String component) {
        try {
            Intent i = new Intent(Intent.ACTION_MAIN).addCategory(Intent.CATEGORY_LAUNCHER).setComponent(android.content.ComponentName.unflattenFromString(component)).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
            Bundle o = android.app.ActivityOptions.makeBasic().setLaunchDisplayId(display).toBundle();
            Method m = am.getClass().getMethod("startActivityAsUser", Class.forName("android.app.IApplicationThread"), String.class, Intent.class, String.class, IBinder.class, String.class, int.class, int.class, Class.forName("android.app.ProfilerInfo"), Bundle.class, int.class);
            int r = (Integer) m.invoke(am, null, "com.android.shell", i, null, null, null, 0, 0, null, o, -2);
            if (r >= 0) return true;
            log("start " + component + " = " + r, null);
        } catch (Throwable t) { log("start", t); }
        try { return new ProcessBuilder("am", "start", "--display", String.valueOf(display), "-n", component).start().waitFor() == 0; } catch (Throwable t) { log("am start", t); return false; }
    }

    private void close(int id) { VirtualDisplay v = displays.remove(id); down.remove(id); if (v != null) v.release(); }

    // ---------------------------------------------------------------- fingers and keys

    private Object input; private Method injectM, displayM;
    private void inject(InputEvent e, int display) throws Exception {
        if (!displays.containsKey(display)) return;         // only into our own windows
        if (injectM == null) {
            Class<?> c;
            try { c = Class.forName("android.hardware.input.InputManagerGlobal"); } catch (ClassNotFoundException x) { c = Class.forName("android.hardware.input.InputManager"); }
            Method g = c.getDeclaredMethod("getInstance"); g.setAccessible(true); input = g.invoke(null);
            injectM = c.getMethod("injectInputEvent", InputEvent.class, int.class);
            displayM = InputEvent.class.getMethod("setDisplayId", int.class);
        }
        displayM.invoke(e, display);
        injectM.invoke(input, e, 0);
    }
    private void touch(int d, int action, float x, float y) throws Exception {
        long t = android.os.SystemClock.uptimeMillis();
        if (action == MotionEvent.ACTION_DOWN) down.put(d, t);
        Long at = down.get(d);
        MotionEvent.PointerProperties p = new MotionEvent.PointerProperties(); p.id = 0; p.toolType = MotionEvent.TOOL_TYPE_FINGER;
        MotionEvent.PointerCoords c = new MotionEvent.PointerCoords(); c.x = x; c.y = y; c.pressure = action == MotionEvent.ACTION_UP ? 0 : 1; c.size = 1;
        MotionEvent e = MotionEvent.obtain(at == null ? t : at, t, action, 1, new MotionEvent.PointerProperties[]{p}, new MotionEvent.PointerCoords[]{c}, 0, 0, 1, 1, 0, 0, InputDevice.SOURCE_TOUCHSCREEN, 0);
        inject(e, d);
        e.recycle();
    }
    private void scroll(int d, float x, float y, float amount) throws Exception {
        long t = android.os.SystemClock.uptimeMillis();
        MotionEvent.PointerProperties p = new MotionEvent.PointerProperties(); p.id = 0; p.toolType = MotionEvent.TOOL_TYPE_MOUSE;
        MotionEvent.PointerCoords c = new MotionEvent.PointerCoords(); c.x = x; c.y = y; c.setAxisValue(MotionEvent.AXIS_VSCROLL, -amount);
        MotionEvent e = MotionEvent.obtain(t, t, MotionEvent.ACTION_SCROLL, 1, new MotionEvent.PointerProperties[]{p}, new MotionEvent.PointerCoords[]{c}, 0, 0, 1, 1, 0, 0, InputDevice.SOURCE_MOUSE, 0);
        inject(e, d);
        e.recycle();
    }
}
