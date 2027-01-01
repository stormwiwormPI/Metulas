package com.stormwiwormpi.metulas;

import android.content.ContentProvider;
import android.content.ContentValues;
import android.content.Context;
import android.database.Cursor;
import android.net.Uri;
import android.os.Binder;
import android.os.Bundle;
import android.os.IBinder;
import android.os.Parcel;
import android.view.KeyEvent;
import android.view.Surface;

import java.net.InetSocketAddress;
import java.net.Socket;

/**
 * Metulas' end of {@link WindowServer}: takes the server when it introduces itself, and passes orders to it. As a content provider it is the one door
 * through which Android lets the server in; only the shell user (and root) may use it.
 */
public final class WindowLink extends ContentProvider {
    private static volatile IBinder server;
    private static volatile int version;
    private static final IBinder ALIVE = new Binder();
    static volatile Runnable onChange;

    @Override public boolean onCreate() { return true; }

    @Override public Bundle call(String method, String arg, Bundle x) {
        if ("steam".equals(method) && x != null) {              // a game's surface for Valve's page
            x.setClassLoader(Surface.class.getClassLoader());
            return OverlayBridgeServer.steamSurface(x.getLong("ticket"), x.getParcelable("surface")) ? new Bundle() : null;
        }
        int who = Binder.getCallingUid();
        if (who != 2000 && who != 0 || !"hello".equals(method) || x == null) throw new SecurityException();
        IBinder b = x.getBinder("server");
        if (b == null) return null;
        version = x.getInt("version");
        server = b;
        try { b.linkToDeath(() -> { if (server == b) server = null; changed(); }, 0); } catch (android.os.RemoteException e) { server = null; }
        changed();
        Bundle r = new Bundle(); r.putBinder("alive", ALIVE);
        return r;
    }
    private static void changed() { Runnable r = onChange; if (r != null) r.run(); }

    /** True when other apps can open in Metulas' windows right now. */
    static boolean ready() { IBinder b = server; return b != null && b.isBinderAlive() && version == WindowServer.VERSION; }

    /** Tells a server from before this start of Metulas that we are here. Not on the UI thread. */
    static void ring() {
        if (ready()) return;
        try (Socket s = new Socket()) { s.connect(new InetSocketAddress("127.0.0.1", WindowServer.PORT), 400); } catch (java.io.IOException ignored) { }
    }

    /** What the shell user has to run, once after each start of the device. */
    static String command(Context c) {
        return "CLASSPATH=" + c.getApplicationInfo().sourceDir + " setsid app_process /system/bin " + WindowServer.class.getName() + " >/dev/null 2>&1 </dev/null &";
    }

    private interface Fill { void in(Parcel p); }
    private static int order(int code, Fill f, boolean wait) {
        IBinder b = server;
        if (b == null) return -1;
        Parcel in = Parcel.obtain(), out = wait ? Parcel.obtain() : null;
        try {
            if (f != null) f.in(in);
            b.transact(code, in, out, wait ? 0 : IBinder.FLAG_ONEWAY);
            if (!wait) return 0;
            out.readException();
            return out.readInt();
        } catch (Throwable t) { return -1; } finally { in.recycle(); if (out != null) out.recycle(); }
    }
    static int open(Surface s, int w, int h, int dpi, String component) { return order(WindowServer.OPEN, p -> { s.writeToParcel(p, 0); p.writeInt(w); p.writeInt(h); p.writeInt(dpi); p.writeString(component); }, true); }
    static void touch(int d, int action, float x, float y) { order(WindowServer.TOUCH, p -> { p.writeInt(d); p.writeInt(action); p.writeFloat(x); p.writeFloat(y); }, false); }
    static void scroll(int d, float x, float y, float amount) { order(WindowServer.SCROLL, p -> { p.writeInt(d); p.writeFloat(x); p.writeFloat(y); p.writeFloat(amount); }, false); }
    static void key(int d, KeyEvent e) { order(WindowServer.KEY, p -> { p.writeInt(d); e.writeToParcel(p, 0); }, false); }
    static void close(int d) { order(WindowServer.CLOSE, p -> p.writeInt(d), false); }
    /** From now on the Meta button takes a picture of this game; null: no longer. With the three others (Still.java) it is also kept what is to be seen around. */
    static void watch(String pkg, float[] cal, float[] net, float[] eyes) { order(WindowServer.WATCH, p -> { p.writeString(pkg); p.writeFloatArray(cal); p.writeFloatArray(net); p.writeFloatArray(eyes); }, false); }
    /** What was to be seen around, while the game ran: pictures from old to new, each with the way the head was turned. */
    static final class Around implements AutoCloseable {
        float[] from; final java.util.List<float[]> turns = new java.util.ArrayList<>(), small = new java.util.ArrayList<>(); final java.util.List<byte[]> colours = new java.util.ArrayList<>();
        final java.util.List<android.hardware.HardwareBuffer> pics = new java.util.ArrayList<>(); int oldest; String said;
        @Override public void close() { for (android.hardware.HardwareBuffer b : pics) b.close(); }
    }
    static Around around() {
        final IBinder b = server; if (b == null) return null;
        final Parcel in = Parcel.obtain(), out = Parcel.obtain(); final Around a = new Around();
        try {
            b.transact(WindowServer.AROUND, in, out, 0); out.readException();
            final int n = out.readInt(); if (n < 0) return null;
            a.from = out.createFloatArray();
            for (int i = 0; i < n; i++) { a.turns.add(out.createFloatArray()); a.small.add(out.createFloatArray()); a.oldest = Math.max(a.oldest, out.readInt()); a.colours.add(out.createByteArray()); a.pics.add(android.hardware.HardwareBuffer.CREATOR.createFromParcel(out)); }
            a.said = out.readString();
            return a;
        } catch (Throwable t) { a.close(); android.util.Log.w("MetulasStill", "nothing around: " + t); return null; } finally { in.recycle(); out.recycle(); }
    }
    /** How the head was turned lately (time, turn; 5 numbers each); the answer comes once it is enough to tell how the motion sensor sits. Null: no more. */
    static float[] poses(double[] p) {
        final IBinder b = server; if (b == null) return null;
        final Parcel in = Parcel.obtain(), out = Parcel.obtain();
        try { in.writeDoubleArray(p); b.transact(WindowServer.POSES, in, out, 0); out.readException(); return out.createFloatArray(); } catch (Throwable t) { return null; } finally { in.recycle(); out.recycle(); }
    }
    /** A picture of the headset's screen, both eyes beside each other. */
    static final class Picture implements AutoCloseable {
        final int w, h; final java.nio.ByteBuffer rgba;
        private final java.nio.ByteBuffer shared;
        private Picture(java.nio.ByteBuffer all, boolean shared) {
            all.order(java.nio.ByteOrder.LITTLE_ENDIAN); w = all.getInt(0); h = all.getInt(4);
            final java.nio.ByteBuffer d = all.duplicate(); d.position(16); rgba = d.slice();
            this.shared = shared ? all : null;
        }
        @Override public void close() { if (shared != null) android.os.SharedMemory.unmap(shared); }
    }
    /** The picture from when the button was pressed in this game, or null; {@code pkg} null: one of right now. Not on the UI thread. */
    static Picture picture(String pkg) {
        final int n = pkg == null ? order(WindowServer.SHOT, null, true) : order(WindowServer.LAST, p -> p.writeString(pkg), true);
        final IBinder b = server;
        if (n <= 16 || b == null) return null;
        {
            final Parcel in = Parcel.obtain(), out = Parcel.obtain();
            try {
                b.transact(WindowServer.ALL, in, out, 0);
                out.readException();
                if (out.readInt() == n) try (android.os.SharedMemory m = android.os.SharedMemory.CREATOR.createFromParcel(out)) { return new Picture(m.mapReadOnly(), true); }
            } catch (Throwable t) { android.util.Log.w("MetulasWindows", "in parts instead: " + t); } finally { in.recycle(); out.recycle(); }
        }
        final java.nio.ByteBuffer to = java.nio.ByteBuffer.allocateDirect(n);
        final int step = 512 << 10;
        for (int at = 0; at < n; at += step) {
            final Parcel in = Parcel.obtain(), out = Parcel.obtain();
            try {
                in.writeInt(at); in.writeInt(Math.min(step, n - at));
                b.transact(WindowServer.PART, in, out, 0);
                out.readException();
                if (out.readInt() < 0) return null;
                to.put(out.createByteArray());
            } catch (Throwable t) { return null; } finally { in.recycle(); out.recycle(); }
        }
        return new Picture(to, false);
    }
    static void quit() { order(WindowServer.QUIT, null, false); }

    @Override public Cursor query(Uri u, String[] a, String b, String[] c, String d) { return null; }
    @Override public String getType(Uri u) { return null; }
    @Override public Uri insert(Uri u, ContentValues v) { return null; }
    @Override public int delete(Uri u, String a, String[] b) { return 0; }
    @Override public int update(Uri u, ContentValues v, String a, String[] b) { return 0; }
}
