package com.stormwiwormpi.metulas;

import android.content.Context;
import android.os.SystemClock;
import android.util.Log;

import java.io.DataInputStream;
import java.io.DataOutputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.nio.ByteBuffer;
import java.nio.FloatBuffer;

/**
 * The 3D picture of a game that runs as its own app: it stands around the menu while the game waits behind it. Android stops such a game as soon as Metulas is
 * in front, so what is shown is what the headset's screen showed when the Meta button went down, for both eyes ({@link WindowServer} takes it, and it is the
 * only one that may). {@link StillFit} finds out once for each width between the lenses which place of the screen shows which direction; cpp/still.h draws it.
 * What lies beside that picture was photographed while you played ({@link Around}), as far as you looked there.
 */
final class Still {
    private static final String TAG = "MetulasStill", KEPT = "still_b";
    private static final int NONE = 0, COMING = 1, SHOWN = 2;
    private static volatile int state;
    private static volatile int turn;               // counts the pauses, so that a late picture doesn't come up after its game is gone
    private static int tries;

    private Still() { }

    /** Can one be taken on this device right now? */
    static boolean ready(Context c) { return WindowLink.ready() && !PhoneVr.onPhone(c); }
    /** The picture is there, or on its way: the cameras stay off. */
    static boolean covers() { return state != NONE; }

    /** A game that isn't inside Metulas was opened, or came back to the front. */
    static void watch(Context c, String pkg) {
        if (!ready(c)) return;
        final int mine = turn;
        new Thread(() -> {
            final float[] eyes = new float[22]; final int mm = lenses(eyes); final float[] net = saved(c, mm, 100);
            if (mine == turn) WindowLink.watch(pkg, net == null ? null : sensor(c), net, eyes);
        }, "metulas-still").start();
    }

    /** Metulas was opened over this game. */
    static void show(Shell s, String pkg) {
        final int mine = ++turn;
        if (PhoneVr.onPhone(s.act)) return;
        state = WindowLink.ready() ? COMING : NONE;
        new Thread(() -> { try {
            for (int i = 0; i < 15 && !WindowLink.ready(); i++) { if (i == 0) WindowLink.ring(); SystemClock.sleep(100); }
            if (!WindowLink.ready() || mine != turn) return;
            final long t = SystemClock.uptimeMillis();
            final WindowLink.Picture pic = WindowLink.picture(pkg);
            final WindowLink.Around around = pic == null ? null : WindowLink.around();
            WindowLink.watch(null, null, null, null);
            if (pic == null) { Log.i(TAG, "no picture of " + pkg); return; }
            final long got = SystemClock.uptimeMillis();
            try (pic; around) {
                final float[] net = net(s.act, true);
                if (net == null || mine != turn) return;
                MainActivity.nativeAroundFrom(around == null ? null : around.from);
                MainActivity.nativeStill(pic.rgba, pic.w, pic.h, net, StillFit.N, StillFit.N);
                beside(pic, around, net);
            }
            state = SHOWN;
            s.markDirty(Shell.P_MAIN);
            Log.i(TAG, pic.w + " x " + pic.h + " of " + pkg + ", fetched in " + (got - t) + " ms, ready after " + (SystemClock.uptimeMillis() - t));
        } finally { if (mine == turn && state == COMING) { state = NONE; s.markDirty(Shell.P_MAIN); } } }, "metulas-still").start();
    }
    /** What lies beside the picture: those from before, on soft colours that flow on from what was seen. Without them there are at least the colours. */
    private static void beside(WindowLink.Picture p, WindowLink.Around a, float[] net) {
        final long t = SystemClock.uptimeMillis();
        final float[] eyes = new float[22]; lenses(eyes);
        final Around.Lens lens = new Around.Lens(net, eyes);
        final int by = 8, w = p.w / by, h = p.h / by; final int[] px = new int[w * h]; final java.nio.IntBuffer all = p.rgba.duplicate().order(java.nio.ByteOrder.BIG_ENDIAN).asIntBuffer();
        for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
            int r = 0, g = 0, b = 0;
            for (int k = 0; k < 4; k++) { final int c = all.get((y * by + 2 + (k >> 1) * 4) * p.w + x * by + 2 + (k & 1) * 4); r += c >>> 24; g += c >> 16 & 255; b += c >> 8 & 255; }
            px[y * w + x] = r / 4 << 16 | g / 4 << 8 | b / 4;
        }
        final java.util.List<Around.Look> looks = new java.util.ArrayList<>(); final int n = a == null ? 0 : a.pics.size(); final float[] turns = new float[n * 4];
        for (int i = 0; i < n; i++) { looks.add(new Around.Look(lens, a.colours.get(i), a.small.get(i))); System.arraycopy(a.turns.get(i), 0, turns, i * 4, 4); }
        final Around.Look front = new Around.Look(lens, px, w, h); front.q = a == null ? new float[]{0, 0, 0, 1} : a.from; looks.add(front);
        final byte[] fill = Around.fill(lens, looks);
        if (fill != null) MainActivity.nativeAround(fill, Around.MW, Around.MH, a == null ? null : a.pics.toArray(new android.hardware.HardwareBuffer[0]), turns);
        Log.i(TAG, "around: " + (a == null ? "only colours" : n + " pictures, the oldest from " + a.oldest / 1000 + " s ago; " + a.said) + "; " + (SystemClock.uptimeMillis() - t) + " ms");
    }

    // ---- how the motion sensor sits in the headset: found while you look around at home, kept for the next time
    private static final String SENSOR = "motion_a.cal"; private static volatile int learning;      // 1: at it, 2: done for this start
    private static float[] sensor(Context c) {
        final File f = new File(c.getFilesDir(), SENSOR);
        if (f.length() != 36) return null;
        try (DataInputStream in = new DataInputStream(new FileInputStream(f))) { final float[] v = new float[9]; for (int i = 0; i < 9; i++) v[i] = in.readFloat(); return v; } catch (java.io.IOException e) { return null; }
    }
    private static void learn(Context c) {
        if (learning != 0) return;
        learning = 1;
        final Thread t = new Thread(() -> {
            final double[] all = new double[5 * 512]; boolean found = false;
            try {
                for (int i = 0; i < 180 && !found && state == NONE && ready(c); i++) {
                    final int n = MainActivity.nativeHeadPoses(all);
                    final float[] v = n <= 0 ? null : WindowLink.poses(java.util.Arrays.copyOf(all, n * 5));
                    if (v != null && v.length == 9) {
                        found = true;
                        Log.i(TAG, String.format(java.util.Locale.US, "motion sensor: turn %.3f %.3f %.3f %.3f, at rest %.4f %.4f %.4f, %.1f %% off, %.0f ms later, after %d s", v[0], v[1], v[2], v[3], v[4], v[5], v[6], v[7] * 100, v[8] * 1000, i));
                        try (DataOutputStream o = new DataOutputStream(new FileOutputStream(new File(c.getFilesDir(), SENSOR)))) { for (float x : v) o.writeFloat(x); } catch (java.io.IOException e) { Log.w(TAG, "can't keep it: " + e); }
                    } else SystemClock.sleep(1000);
                }
            } finally { MainActivity.nativeHeadPoses(null); WindowLink.poses(null); learning = found ? 2 : 0; }
        }, "metulas-motion");
        t.setPriority(Thread.MIN_PRIORITY); t.start();
    }

    /** The game goes on, or is closed. */
    static void hide() {
        turn++;
        if (state == NONE) return;
        state = NONE;
        MainActivity.nativeStill(null, 0, 0, null, 0, 0);
    }

    /** Measures the screen while the menu of the home is open, before the first picture is needed: there is no time for it when a game was just paused. */
    static void prepare(Context a) {
        if (!ready(a) || state != NONE) return;
        new Thread(() -> { net(a, false); learn(a); }, "metulas-still").start();
    }

    /** The eyes as they sit now (nativeStillEyes), and how far apart they are, in half millimetres. */
    private static int lenses(float[] eyes) {
        for (int i = 0; i < 20 && MainActivity.nativeStillEyes(eyes) < 0; i++) SystemClock.sleep(50);
        return Math.round((eyes[11 + 8] - eyes[8]) * 2000);
    }
    /** What was measured with the lenses like this, or up to {@code best} half millimetres different. */
    private static float[] saved(Context c, int mm, int best) {
        final int n = 2 * StillFit.N * StillFit.N * StillFit.PER; File f = null;
        if (mm < 80 || mm > 180) return null;
        final File[] all = c.getFilesDir().listFiles((d, s) -> s.startsWith("still_") && s.endsWith(".net"));
        if (all != null) for (File o : all) try {
            if (!o.getName().startsWith(KEPT)) { o.delete(); continue; }             // from before v14: full of holes
            final int off = Math.abs(Integer.parseInt(o.getName().substring(KEPT.length(), o.getName().length() - 4)) - mm);
            if (o.length() == n * 4L && off < best) { best = off; f = o; }
        } catch (NumberFormatException ignored) { }
        if (f != null) try (DataInputStream in = new DataInputStream(new FileInputStream(f))) {
            final byte[] b = new byte[n * 4]; in.readFully(b);
            final float[] net = new float[n]; ByteBuffer.wrap(b).asFloatBuffer().get(net);
            return net;
        } catch (java.io.IOException ignored) { }
        return null;
    }

    /** What is where on the screen, for the lenses as they sit now. Shows the grid for about half a second when that isn't known yet; {@code hurry}: only when
        nothing is known at all. Each screen moves together with its lens, so what was measured with the lenses a bit further apart is all but the same. */
    private static synchronized float[] net(Context c, boolean hurry) {
        final float[] eyes = new float[22]; final int mm = lenses(eyes);
        final float[] kept = saved(c, mm, hurry ? 100 : 3);
        if (kept != null || mm < 80 || mm > 180) return kept;
        final int n = 2 * StillFit.N * StillFit.N * StillFit.PER;
        final File f = new File(c.getFilesDir(), KEPT + mm + ".net");
        if (!WindowLink.ready() || tries >= 3) return null;
        WindowLink.Picture pic = null;
        MainActivity.nativeStillGrid(true);
        try {
            int frames = 0;
            for (int i = 0; i < 60 && (frames = MainActivity.nativeStillEyes(eyes)) < 12; i++) SystemClock.sleep(25);
            if (frames < 12) return null;               // Metulas isn't to be seen now
            tries++;
            pic = WindowLink.picture(null);
        } finally { MainActivity.nativeStillGrid(false); }
        if (pic == null) { Log.w(TAG, "couldn't photograph the grid"); return null; }
        final long t = SystemClock.uptimeMillis();
        final float[] net = StillFit.net(pic.rgba, pic.w, pic.h);
        pic.close();
        Log.i(TAG, "grid " + (net == null ? "not found" : String.format(java.util.Locale.US, "measured, %.2f px off", StillFit.off)) + ", dots " + String.join(" ", StillFit.seen) + " (" + mm / 2f + " mm, " + (SystemClock.uptimeMillis() - t) + " ms)");
        if (net == null) return null;
        final ByteBuffer b = ByteBuffer.allocate(n * 4); final FloatBuffer fb = b.asFloatBuffer(); fb.put(net);
        try (DataOutputStream o = new DataOutputStream(new FileOutputStream(f))) { o.write(b.array()); } catch (java.io.IOException e) { Log.w(TAG, "can't keep the net: " + e); }
        return net;
    }
}
