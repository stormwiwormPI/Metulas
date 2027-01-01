package com.stormwiwormpi.metulas;

import java.util.ArrayList;
import java.util.List;

/**
 * What lies around you in a game that runs as its own app. When such a game is paused, its last picture only shows where you looked just then. So while you play,
 * a picture is kept of each direction you look at, with the way your head was turned; they stand around the menu later (Still.java). The headset's motion sensor
 * tells how the head turns, but not when the game turns you with the stick: that shows when a new picture doesn't fit the one before, and is found by trying
 * which turn makes it fit. Only maths in here, it runs in {@link WindowServer} and on a PC for tests.
 */
final class Around {
    private Around() { }

    static final int T = 129, C = 33;                               // a small picture is read in T x T directions; its colours in C x C
    static final float REACH = 1.6f, STEP = 2 * REACH / (T - 1);    // tangents, the same as StillFit's net
    static final int MAX = 14;

    // ---------------------------------------------------------------- turns: x y z w; the head looks along -z, y is up

    static float[] mul(float[] a, float[] b) {
        return new float[]{a[3] * b[0] + a[0] * b[3] + a[1] * b[2] - a[2] * b[1], a[3] * b[1] - a[0] * b[2] + a[1] * b[3] + a[2] * b[0],
                a[3] * b[2] + a[0] * b[1] - a[1] * b[0] + a[2] * b[3], a[3] * b[3] - a[0] * b[0] - a[1] * b[1] - a[2] * b[2]};
    }
    static float[] inv(float[] q) { return new float[]{-q[0], -q[1], -q[2], q[3]}; }
    static float[] unit(float[] q) { double l = 0; for (float v : q) l += v * v; l = Math.sqrt(l); for (int i = 0; i < q.length; i++) q[i] /= (float) l; return q; }
    static float[] turn(float[] q, float x, float y, float z) {
        final float tx = 2 * (q[1] * z - q[2] * y), ty = 2 * (q[2] * x - q[0] * z), tz = 2 * (q[0] * y - q[1] * x);
        return new float[]{x + q[3] * tx + q[1] * tz - q[2] * ty, y + q[3] * ty + q[2] * tx - q[0] * tz, z + q[3] * tz + q[0] * ty - q[1] * tx};
    }
    /** A small turn: its axis times its angle. */
    static float[] exp(float x, float y, float z) {
        final double a = Math.sqrt(x * x + y * y + z * z), s = a < 1e-9 ? .5 : Math.sin(a / 2) / a;
        return new float[]{(float) (x * s), (float) (y * s), (float) (z * s), (float) Math.cos(a / 2)};
    }
    static float[] log(float[] q) {
        final double v = Math.sqrt(q[0] * q[0] + q[1] * q[1] + q[2] * q[2]), s = q[3] < 0 ? -1 : 1, k = v < 1e-9 ? 2 * s : 2 * Math.atan2(v, q[3] * s) / v * s;
        return new float[]{(float) (q[0] * k), (float) (q[1] * k), (float) (q[2] * k)};
    }
    static float[] yaw(double a) { return new float[]{0, (float) Math.sin(a / 2), 0, (float) Math.cos(a / 2)}; }
    /** How far apart two directions of looking are, in degrees. */
    static double apart(float[] a, float[] b) {
        final float[] f = turn(a, 0, 0, -1), g = turn(b, 0, 0, -1);
        return Math.toDegrees(Math.acos(Math.max(-1, Math.min(1, f[0] * g[0] + f[1] * g[1] + f[2] * g[2]))));
    }

    // ---------------------------------------------------------------- the head, from the motion sensor

    /** Follows the head: turning from the gyroscope, up from gravity. {@code cal}: the sensor's turn against the head (4), what the gyroscope says when nothing moves (3). */
    static final class Head {
        private final float[] cal; private final float[] still = new float[3];
        private float[] q; private float ax, ay, az;                 // the head in the room; gravity, smoothed
        private final long[] at = new long[256]; private final float[][] was = new float[256][]; private int n;
        private final float[] speeds = new float[256];
        // half a second in which the head lies still tells the gyroscope's error anew
        private final double[] sum = new double[6]; private int count;

        Head(float[] cal) { this.cal = java.util.Arrays.copyOf(cal, 4); System.arraycopy(cal, 4, still, 0, 3); }

        /** One reading: turning (rad/s) and pull (m/s2) as the sensor has them. */
        synchronized void add(float gx, float gy, float gz, float x, float y, float z, float dt) {
            sum[0] += gx; sum[1] += gy; sum[2] += gz; sum[3] += gx * gx + gy * gy + gz * gz; count++;
            if (count == 400) {
                final double mx = sum[0] / count, my = sum[1] / count, mz = sum[2] / count, var = sum[3] / count - mx * mx - my * my - mz * mz;
                final double off = Math.sqrt(Math.pow(mx - still[0], 2) + Math.pow(my - still[1], 2) + Math.pow(mz - still[2], 2));
                if (var < 4e-5 && off < .02) { still[0] += (mx - still[0]) * .2; still[1] += (my - still[1]) * .2; still[2] += (mz - still[2]) * .2; }
                java.util.Arrays.fill(sum, 0); count = 0;
            }
            final float[] w = turn(cal, gx - still[0], gy - still[1], gz - still[2]), a = turn(cal, x, y, z);
            final double l = Math.sqrt(a[0] * a[0] + a[1] * a[1] + a[2] * a[2]);
            if (l < 1) return;
            if (q == null) {                                         // upright, whichever way it looks
                final double ux = a[0] / l, uy = a[1] / l, uz = a[2] / l;
                q = unit(new float[]{(float) -uz, 0, (float) ux, (float) (1 + uy)});            // takes the pull to straight up
                ax = (float) ux; ay = (float) uy; az = (float) uz;
            }
            q = mul(q, exp(w[0] * dt, w[1] * dt, w[2] * dt));
            final float k = Math.min(1, dt * 20);
            ax += (a[0] / 9.81f - ax) * k; ay += (a[1] / 9.81f - ay) * k; az += (a[2] / 9.81f - az) * k;
            final double g = Math.sqrt(ax * ax + ay * ay + az * az);
            if (Math.abs(g - 1) < .08) {
                final float[] up = turn(inv(q), 0, 1, 0); final float c = (float) (dt * .6 / g);
                q = mul(q, exp((ay * up[2] - az * up[1]) * c, (az * up[0] - ax * up[2]) * c, (ax * up[1] - ay * up[0]) * c));
            }
            unit(q);
            speed += ((float) Math.sqrt(w[0] * w[0] + w[1] * w[1] + w[2] * w[2]) - speed) * k;
        }
        private float speed;
        /** The readings up to this moment (ns) are in. */
        synchronized void mark(long t) { if (q == null) return; at[n & 255] = t; was[n & 255] = q; speeds[n & 255] = speed; n++; }
        /** The head at this moment, or null; at most a tenth of a second beside it. */
        synchronized float[] at(long t) {
            for (int i = n - 1; i >= 0 && i > n - 256; i--) {
                final int a = i & 255, b = (i + 1) & 255;
                if (at[a] > t) continue;
                if (i == n - 1) return t - at[a] < 100_000_000L ? was[a] : null;
                final float[] d = log(mul(inv(was[a]), was[b])); final float k = (t - at[a]) / (float) Math.max(1, at[b] - at[a]);
                return mul(was[a], exp(d[0] * k, d[1] * k, d[2] * k));
            }
            return null;
        }
        /** How fast it turns, in degrees each second. */
        synchronized float speed() { return n == 0 ? 0 : (float) Math.toDegrees(speeds[(n - 1) & 255]); }
    }

    // ---------------------------------------------------------------- small pictures

    /** Which place of the picture shows which direction, for both eyes: from StillFit's net, and how the eyes are turned against the head (nativeStillEyes). */
    static final class Lens {
        final float[] u = new float[2 * T * T], v = new float[2 * T * T]; final boolean[] ok = new boolean[2 * T * T];
        final float[][] eye = new float[2][]; final int[] many = new int[(T + 1) * (T + 1)];         // how many of the left eye's directions are seen, up to here
        Lens(float[] net, float[] eyes) {
            final int n = StillFit.N, per = StillFit.PER;
            for (int e = 0; e < 2; e++) {
                eye[e] = java.util.Arrays.copyOfRange(eyes, e * 11 + 4, e * 11 + 8);
                for (int y = 0; y < T; y++) for (int x = 0; x < T; x++) {
                    final int x0 = Math.min(n - 2, x / 2), y0 = Math.min(n - 2, y / 2); final float fx = x / 2f - x0, fy = y / 2f - y0; float a = 0, b = 0; boolean in = true;
                    for (int k = 0; k < 4; k++) {
                        final int i = ((e * n + y0 + (k >> 1)) * n + x0 + (k & 1)) * per; final float g = ((k & 1) == 0 ? 1 - fx : fx) * ((k >> 1) == 0 ? 1 - fy : fy);
                        if (g > 0) { in &= net[i + 9] >= 0; a += g * net[i + 5]; b += g * net[i + 6]; }       // green lies between red and blue
                    }
                    final int i = (e * T + y) * T + x; u[i] = a; v[i] = b; ok[i] = in;
                }
            }
            for (int y = 0; y < T; y++) for (int x = 0; x < T; x++) { final int i = (y + 1) * (T + 1) + x + 1; many[i] = many[i - 1] + many[i - T - 1] - many[i - T - 2] + (ok[y * T + x] ? 1 : 0); }
        }
    }

    /** A small picture, read by direction. */
    static final class Look {
        final byte[] rgb = new byte[2 * C * C * 3];                 // both eyes
        final float[] fine = new float[T * T], wide = new float[T * T];         // the left eye: what is brighter or darker than what is around it
        final boolean[] ok; float light;
        float[] q; long at;                                          // how the head was turned in the game's world, and when (ms)

        /** Only the colours of one that was read before. */
        Look(Lens l, byte[] colours, float[] turn) { ok = l.ok; System.arraycopy(colours, 0, rgb, 0, rgb.length); q = turn; }
        /** {@code px}: 0xAARRGGBB, both eyes beside each other. */
        Look(Lens l, int[] px, int w, int h) {
            ok = l.ok;
            final float[] g = new float[T * T];
            double sum = 0; int n = 0;
            for (int e = 0; e < 2; e++) for (int y = 0; y < T; y++) for (int x = 0; x < T; x++) {
                final int i = (e * T + y) * T + x; final boolean coarse = x % 4 == 0 && y % 4 == 0;
                if (!l.ok[i] || e == 1 && !coarse) continue;
                final float px0 = Math.max(0, Math.min(w - 1.001f, l.u[i] * w - .5f)), py0 = Math.max(0, Math.min(h - 1.001f, l.v[i] * h - .5f)); final int x0 = (int) px0, y0 = (int) py0; final float fx = px0 - x0, fy = py0 - y0;
                float r = 0, gr = 0, b = 0;
                for (int k = 0; k < 4; k++) { final int c = px[(y0 + (k >> 1)) * w + x0 + (k & 1)]; final float f = ((k & 1) == 0 ? 1 - fx : fx) * ((k >> 1) == 0 ? 1 - fy : fy); r += f * (c >> 16 & 255); gr += f * (c >> 8 & 255); b += f * (c & 255); }
                if (coarse) { final int j = ((e * C + y / 4) * C + x / 4) * 3; rgb[j] = (byte) (int) r; rgb[j + 1] = (byte) (int) gr; rgb[j + 2] = (byte) (int) b; }
                if (e == 0) { g[y * T + x] = (float) Math.sqrt(.3f * r + .6f * gr + .1f * b); sum += .3f * r + .6f * gr + .1f * b; n++; }
            }
            light = n == 0 ? 0 : (float) (sum / n);
            final float[] s = new float[(T + 1) * (T + 1)]; final float mid = n == 0 ? 0 : (float) Math.sqrt(light);        // sums up to each place, so that any average takes four reads
            for (int y = 0; y < T; y++) { float row = 0; for (int x = 0; x < T; x++) { if (ok[y * T + x]) row += g[y * T + x] - mid; s[(y + 1) * (T + 1) + x + 1] = s[y * (T + 1) + x + 1] + row; } }
            for (int y = 0; y < T; y++) for (int x = 0; x < T; x++) if (ok[y * T + x]) { fine[y * T + x] = mean(s, l.many, x, y, 1) - mean(s, l.many, x, y, 9); wide[y * T + x] = mean(s, l.many, x, y, 4) - mean(s, l.many, x, y, 18); }
        }
        /** The average around here, only over what the eye sees. */
        private static float mean(float[] s, int[] n, int x, int y, int r) {
            final int x0 = Math.max(0, x - r), x1 = Math.min(T, x + r + 1), y0 = Math.max(0, y - r) * (T + 1), y1 = Math.min(T, y + r + 1) * (T + 1);
            return (s[y1 + x1] - s[y0 + x1] - s[y1 + x0] + s[y0 + x0]) / (n[y1 + x1] - n[y0 + x1] - n[y1 + x0] + n[y0 + x0]);
        }
    }

    /** How well b fits a when b is turned about the vertical by this much (radians): 1 is the same, 0 has nothing to do with it; -1 when they hardly overlap. */
    private static float fits(Lens l, Look a, Look b, float[][] dirs, boolean fine, double turn) {
        final float s = (float) Math.sin(turn), c = (float) Math.cos(turn); final float[] m = fine ? a.fine : a.wide, o = fine ? b.fine : b.wide;
        final float[] back = inv(mul(a.q, l.eye[0]));
        final float[] ex = turn(back, 1, 0, 0), ey = turn(back, 0, 1, 0), ez = turn(back, 0, 0, 1);
        double ab = 0, aa = 0, bb = 0; int n = 0, all = 0;
        for (float[] d : dirs) {
            all++;
            final float x = c * d[0] + s * d[2], y = d[1], z = c * d[2] - s * d[0];
            final float pz = -(ex[2] * x + ey[2] * y + ez[2] * z);
            if (pz < .4f) continue;
            final float px = ((ex[0] * x + ey[0] * y + ez[0] * z) / pz + REACH) / STEP, py = ((ex[1] * x + ey[1] * y + ez[1] * z) / pz + REACH) / STEP;
            if (px < 0 || py < 0 || px >= T - 1 || py >= T - 1) continue;
            final int x0 = (int) px, y0 = (int) py, i = y0 * T + x0;
            if (!a.ok[i] || !a.ok[i + 1] || !a.ok[i + T] || !a.ok[i + T + 1]) continue;
            final float fx = px - x0, fy = py - y0, g = (m[i] * (1 - fx) + m[i + 1] * fx) * (1 - fy) + (m[i + T] * (1 - fx) + m[i + T + 1] * fx) * fy, k = o[(int) d[3]];
            ab += g * k; aa += g * g; bb += k * k; n++;
        }
        return n < all * .22f ? -1 : (float) (ab / Math.sqrt(aa * bb + 1e-3 * n * n));
    }
    private static float[][] dirs(Lens l, Look b, int each) {
        final List<float[]> d = new ArrayList<>(); final float[] q = mul(b.q, l.eye[0]);
        for (int y = 0; y < T; y += each) for (int x = 0; x < T; x += each) {
            if (!l.ok[y * T + x]) continue;
            final float tx = x * STEP - REACH, ty = y * STEP - REACH, k = (float) (1 / Math.sqrt(tx * tx + ty * ty + 1)); final float[] w = turn(q, tx * k, ty * k, -k);
            d.add(new float[]{w[0], w[1], w[2], y * T + x});
        }
        return d.toArray(new float[0][]);
    }
    /** Turn b by how much (radians) to make it fit a, how well it fits then, how well it fits as it is, and the best fit elsewhere. {@code range}: degrees. */
    static double[] match(Lens l, Look a, Look b, double range) {
        final float[][] few = dirs(l, b, 4);
        double best = 0, top = -1, zero = -1, other = -1; final int n = (int) Math.ceil(range / 2.5); final double[] all = new double[2 * n + 1];
        for (int i = -n; i <= n; i++) { final double f = all[i + n] = fits(l, a, b, few, false, Math.toRadians(i * 2.5)); if (Math.abs(i) <= 1) zero = Math.max(zero, f); if (f > top) { top = f; best = i * 2.5; } }
        for (int i = -n; i <= n; i++) if (Math.abs(i * 2.5 - best) > 12) other = Math.max(other, all[i + n]);
        if (top < .1) return new double[]{0, Math.max(0, top), Math.max(0, zero), Math.max(0, other)};
        final float[][] more = dirs(l, b, 2);
        double mid = best, f0 = -1;
        for (double w : new double[]{.8, .25}) { double m = mid; f0 = -1; for (int i = -4; i <= 4; i++) { final double f = fits(l, a, b, more, true, Math.toRadians(m + i * w)); if (f > f0) { f0 = f; mid = m + i * w; } } }
        return new double[]{Math.toRadians(mid), Math.max(top, f0), Math.max(0, zero), Math.max(0, other)};
    }

    // ---------------------------------------------------------------- what is kept

    /** A picture that is kept: big, and small. {@code big} is whatever the one who takes it can hand on. */
    static final class Kept { final Look look; final float[] q; final long at; final Object big; Kept(Look l, float[] q, long at, Object big) { look = l; this.q = q; this.at = at; this.big = big; } }

    static final class Memory {
        final Lens lens; final List<Kept> kept = new ArrayList<>(); final java.util.function.Consumer<Object> drop;
        private Look last; private double turned; private int lost;  // how far the game has turned you with the stick
        int turns, cuts; double[] seen;                              // for the log

        Memory(Lens l, java.util.function.Consumer<Object> drop) { lens = l; this.drop = drop; }

        /** How the head is turned in the game's world. */
        float[] world(float[] head) { return mul(yaw(turned), head); }

        /** A new small picture, with the head as the sensor had it then. True: a big one of this direction should be kept. The sensor is right about every turn of the
            head; only a turn that the pictures are sure about is one of the game's. Walking past a wall changes a picture as well, but then no turn makes it fit. */
        boolean look(Look n, float[] head, long now) {
            n.at = now; n.q = world(head); seen = null;
            if (n.light < 1.5f) return false;                        // dark: a loading screen, or the screen is off
            if (last != null) {
                final float same = fits(lens, last, n, dirs(lens, n, 4), false, 0);
                if (same < .6f) {
                    final double[] m = seen = match(lens, last, n, now - last.at > 2500 ? 180 : 80);
                    if (sure(m)) { turned += m[0]; n.q = world(head); lost = 0; turns++; last = n; }
                    else if (m[1] < .25 && Math.max(n.light, last.light) > Math.min(n.light, last.light) * 1.35f + 4 && apart(n.q, last.q) < 45) {
                        if (++lost >= 3) { forget(); cuts++; last = n; }        // another place: nothing of before is around you now
                    } else if (now - last.at > 900) last = n;
                } else { lost = 0; if (now - last.at > 450 || apart(n.q, last.q) > 20) last = n; }
            } else last = n;
            Kept near = null; double by = 30;                        // against small errors that add up: compare with one from longer ago, too
            for (Kept k : kept) if (now - k.at > 4000 && now - k.at < 60_000 && apart(k.q, n.q) < by) { near = k; by = apart(k.q, n.q); }
            if (near != null && now - checked > 1000) {
                checked = now;
                final double[] m = match(lens, near.look, n, 7.5);
                if (m[1] > .8 && Math.abs(m[0]) < Math.toRadians(6)) { turned += m[0] * .5; n.q = world(head); }
            }
            for (Kept k : kept) { final double a = apart(k.q, n.q); if (a < 10 && now - k.at < 4000 || a < 20 && now - k.at < 2000) return false; }
            return true;
        }
        private long checked;
        /** Tried out in many made-up games: looser rules find more turns, but also turns that never were, and those do more harm. */
        private static boolean sure(double[] m) { return m[1] > .7 && m[1] > m[2] + .35 && m[1] > m[3] + .12; }
        void keep(Kept n) {
            for (int i = kept.size() - 1; i >= 0; i--) if (apart(kept.get(i).q, n.q) < 11 || n.at - kept.get(i).at > 300_000) drop.accept(kept.remove(i).big);
            kept.add(n);
            while (kept.size() > MAX) {                              // the one that newer ones cover best goes
                int out = 0; double most = -1e9;
                for (int i = 0; i < kept.size() - 1; i++) {
                    double gap = 90; for (int j = i + 1; j < kept.size(); j++) gap = Math.min(gap, apart(kept.get(i).q, kept.get(j).q));
                    final double s = (n.at - kept.get(i).at) / 30_000. - gap / 18; if (s > most) { most = s; out = i; }
                }
                drop.accept(kept.remove(out).big);
            }
        }
        void forget() { for (Kept k : kept) drop.accept(k.big); kept.clear(); last = null; lost = 0; }
    }

    // ---------------------------------------------------------------- the colours where nobody looked

    static final int MW = 96, MH = 48;
    /** Colours for all directions around (MW x MH, RGBA): what was seen, the newest on top, and in between it flows from one to the other. {@code looks} from old to new. */
    static byte[] fill(Lens l, List<Look> looks) {
        final float[] c = new float[MW * MH * 3]; final boolean[] seen = new boolean[MW * MH];
        for (Look k : looks) {
            final float[] s = new float[MW * MH * 4];
            for (int e = 0; e < 2; e++) { final float[] q = mul(k.q, l.eye[e]);
                for (int y = 0; y < C; y++) for (int x = 0; x < C; x++) {
                    if (!l.ok[(e * T + y * 4) * T + x * 4]) continue;
                    final float tx = x * 4 * STEP - REACH, ty = y * 4 * STEP - REACH, n = (float) (1 / Math.sqrt(tx * tx + ty * ty + 1)); final float[] d = turn(q, tx * n, ty * n, -n);
                    final int i = at(d), j = ((e * C + y) * C + x) * 3;
                    for (int b = 0; b < 3; b++) s[i * 4 + b] += k.rgb[j + b] & 255;
                    s[i * 4 + 3]++;
                }
            }
            for (int i = 0; i < MW * MH; i++) if (s[i * 4 + 3] > 0) { seen[i] = true; for (int b = 0; b < 3; b++) c[i * 3 + b] = s[i * 4 + b] / s[i * 4 + 3]; }
        }
        // from coarse to fine: each open place takes what the coarser map says there, then neighbours even it out
        double[] mean = new double[4]; for (int i = 0; i < MW * MH; i++) if (seen[i]) { mean[3]++; for (int b = 0; b < 3; b++) mean[b] += c[i * 3 + b]; }
        if (mean[3] == 0) return null;
        float[] low = {(float) (mean[0] / mean[3]), (float) (mean[1] / mean[3]), (float) (mean[2] / mean[3])}; int lw = 1, lh = 1;
        for (int cut = 16; cut >= 1; cut /= 2) {
            final int w = MW / cut, h = MH / cut; final float[] o = new float[w * h * 3]; final boolean[] set = new boolean[w * h];
            for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
                float n = 0; final float[] s = new float[3];
                for (int yy = 0; yy < cut; yy++) for (int xx = 0; xx < cut; xx++) { final int i = (y * cut + yy) * MW + x * cut + xx; if (seen[i]) { n++; for (int b = 0; b < 3; b++) s[b] += c[i * 3 + b]; } }
                set[y * w + x] = n > cut * cut * .2f;
                final int i = Math.min(lh - 1, y * lh / h) * lw + Math.min(lw - 1, x * lw / w);
                for (int b = 0; b < 3; b++) o[(y * w + x) * 3 + b] = set[y * w + x] ? s[b] / n : low[i * 3 + b];
            }
            for (int round = 0; round < 8; round++) for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
                if (set[y * w + x]) continue;
                final int up = y + 1 < h ? (y + 1) * w + x : y * w + (x + w / 2) % w, dn = y > 0 ? (y - 1) * w + x : y * w + (x + w / 2) % w, r = y * w + (x + 1) % w, f = y * w + (x + w - 1) % w;
                for (int b = 0; b < 3; b++) o[(y * w + x) * 3 + b] = (o[up * 3 + b] + o[dn * 3 + b] + o[r * 3 + b] + o[f * 3 + b]) / 4;
            }
            low = o; lw = w; lh = h;
        }
        final byte[] out = new byte[MW * MH * 4];
        for (int i = 0; i < MW * MH; i++) { for (int b = 0; b < 3; b++) out[i * 4 + b] = (byte) (int) Math.max(0, Math.min(255, low[i * 3 + b])); out[i * 4 + 3] = (byte) 255; }
        return out;
    }
    /** The place of a direction in that map: x around (0 is straight ahead, to the right), y from below to above. */
    private static int at(float[] d) {
        final double x = Math.atan2(d[0], -d[2]) / (2 * Math.PI), y = Math.asin(Math.max(-1, Math.min(1, d[1]))) / Math.PI + .5;
        return Math.min(MH - 1, (int) (y * MH)) * MW + Math.floorMod((int) Math.floor(x * MW), MW);
    }

    // ---------------------------------------------------------------- how the motion sensor sits in the headset

    /** Pairs of the same small turn, once as the headset knows it and once as the sensor felt it, tell how the sensor is turned against the head. Each is {x y z of
        the headset, x y z of the sensor, seconds}. Returns the turn (4), what the gyroscope says when nothing moves (3) and how far it is off (0 is perfect); null
        while the head hasn't turned enough in different directions. */
    static float[] calibrate(List<float[]> p) {
        if (p.size() < 40) return null;
        final double[] still = new double[3]; float[] q = null; double off = 1;
        for (int round = 0; round < 12; round++) {
            final double[][] s = new double[3][3], spread = new double[3][3];
            for (float[] a : p) for (int i = 0; i < 3; i++) for (int j = 0; j < 3; j++) { s[i][j] += (a[3 + i] - still[i] * a[6]) * a[j]; spread[i][j] += a[i] * a[j]; }
            // about two axes at least, or it could still be turned about the one
            final double tr = spread[0][0] + spread[1][1] + spread[2][2], minors = spread[0][0] * spread[1][1] - spread[0][1] * spread[1][0] + spread[0][0] * spread[2][2] - spread[0][2] * spread[2][0] + spread[1][1] * spread[2][2] - spread[1][2] * spread[2][1];
            if (minors < .012 * tr * tr) return null;
            q = horn(s);
            double e = 0, all = 0; final double[] m = new double[3]; double time = 0;
            for (float[] a : p) {
                final float[] back = turn(inv(q), a[0], a[1], a[2]);
                for (int i = 0; i < 3; i++) { m[i] += a[3 + i] - back[i]; e += Math.pow(a[3 + i] - still[i] * a[6] - back[i], 2); all += a[i] * a[i]; }
                time += a[6];
            }
            for (int i = 0; i < 3; i++) still[i] = m[i] / time;
            off = Math.sqrt(e / all);
        }
        return new float[]{q[0], q[1], q[2], q[3], (float) still[0], (float) still[1], (float) still[2], (float) off};
    }
    /** The turn that takes the one set of vectors to the other; s: sums of from[i] * to[j]. */
    private static float[] horn(double[][] s) {
        final double[][] n = {{s[0][0] + s[1][1] + s[2][2], s[1][2] - s[2][1], s[2][0] - s[0][2], s[0][1] - s[1][0]}, {0, s[0][0] - s[1][1] - s[2][2], s[0][1] + s[1][0], s[2][0] + s[0][2]},
                {0, 0, -s[0][0] + s[1][1] - s[2][2], s[1][2] + s[2][1]}, {0, 0, 0, -s[0][0] - s[1][1] + s[2][2]}};
        double big = 0; for (int i = 0; i < 4; i++) for (int j = 0; j < 4; j++) { if (j < i) n[i][j] = n[j][i]; big += Math.abs(n[i][j]); }
        double[] v = {1, .3, .2, .1};                               // w x y z; the largest eigenvalue's vector
        for (int k = 0; k < 400; k++) {
            final double[] w = new double[4]; double l = 0;
            for (int i = 0; i < 4; i++) { w[i] = big * v[i]; for (int j = 0; j < 4; j++) w[i] += n[i][j] * v[j]; l += w[i] * w[i]; }
            l = Math.sqrt(l); for (int i = 0; i < 4; i++) v[i] = w[i] / l;
        }
        return new float[]{(float) v[1], (float) v[2], (float) v[3], (float) v[0]};
    }
}
