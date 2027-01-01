package com.stormwiwormpi.metulas;

import java.nio.ByteBuffer;
import java.util.ArrayDeque;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.HashMap;
import java.util.List;
import java.util.Map;

/**
 * Finds out which place of the headset's screen shows which direction, from a photo of the screen with a grid of dots on it (cpp/still.h). The lenses bend
 * the picture, for each colour a little differently, and the panels sit turned; none of that has to be known here, the dots tell it.
 */
final class StillFit {
    static final int N = 65, PER = 10;                              // the net has N x N knots for each eye, with PER numbers each
    static final float STEP = .1f, NET = .05f;                      // between the dots, between the knots (tangents)
    private static final int DEG = 7;

    /** How far the dots lie beside the curve that was laid through them, in pixels, on average; for the log. */
    static double off;
    /** How many dots were recognised at first and in the end, for each eye and colour; for the log. */
    static final String[] seen = new String[6];

    /** The net for {@link MainActivity#nativeStill}, or null when the photo doesn't show the grid well. {@code eyes}: from nativeStillEyes. */
    static float[] net(ByteBuffer rgba, int w, int h) {
        final int half = w / 2;
        final float[] net = new float[2 * N * N * PER];
        off = 0;
        for (int e = 0; e < 2; e++) {
            final double[][][] fit = new double[3][][];
            final double[][][] rim = new double[3][][];
            for (int c = 0; c < 3; c++) {
                final List<double[]> spots = blobs(rgba, w, h, e * half, half, c);
                Map<Long, double[]> dots = grid(spots);
                if (dots == null || dots.size() < 80) return null;
                final int first = dots.size();
                // Some are taken for the wrong dot, a whole step off. In a plain fit those few would pull the curve away from all the others, so what lies
                // far beside it counts less each time; after that the curve tells where each dot has to be, and only what is there is used.
                double[][] f = null;
                for (double loose = 60; loose > 1.5; loose *= .6) if ((f = fit(dots, f, loose)) == null) return null;
                for (int pass = 0; pass < 2; pass++) {
                    dots = found(f, spots, half, h, dots, pass == 0 ? 6 : 4);
                    if (dots.size() < 80 || (f = fit(dots, null, 0)) == null) return null;
                }
                double sum = 0; for (Map.Entry<Long, double[]> d : dots.entrySet()) sum += Math.pow(error(f, d), 2);
                final double rms = Math.sqrt(sum / dots.size());
                if (rms > 1.6) return null;
                off = Math.max(off, rms); seen[e * 3 + c] = first + ">" + dots.size();
                fit[c] = f; rim[c] = hull(dots);
            }
            final boolean[] ok = new boolean[N * N];
            final double[][] at = new double[N * N][];
            for (int y = 0; y < N; y++) for (int x = 0; x < N; x++) {
                final double tx = (x - N / 2) * NET, ty = (y - N / 2) * NET;
                if (!inside(rim[0], tx, ty, NET) || !inside(rim[1], tx, ty, NET) || !inside(rim[2], tx, ty, NET)) continue;
                final double[] p = new double[6]; boolean in = true;
                for (int c = 0; c < 3; c++) {
                    final double[] q = place(fit[c], tx, ty);
                    in &= q[0] >= 0 && q[0] <= half - 1 && q[1] >= 0 && q[1] <= h - 1;
                    p[c * 2] = (e * half + q[0] + .5) / w; p[c * 2 + 1] = (q[1] + .5) / h;
                }
                ok[y * N + x] = in; at[y * N + x] = p;
            }
            for (int y = 0; y < N; y++) for (int x = 0; x < N; x++) {
                final int i = (e * N * N + y * N + x) * PER;
                if (!ok[y * N + x]) { net[i + 9] = -1; continue; }
                final double tx = (x - N / 2) * NET, ty = (y - N / 2) * NET, l = Math.sqrt(tx * tx + ty * ty + 1);
                net[i] = (float) (tx / l); net[i + 1] = (float) (ty / l); net[i + 2] = (float) (-1 / l);
                for (int k = 0; k < 6; k++) net[i + 3 + k] = (float) at[y * N + x][k];
                int far = 4;                                        // the picture gets dark towards its edge
                for (int dy = -3; dy <= 3; dy++) for (int dx = -3; dx <= 3; dx++) {
                    final int yy = y + dy, xx = x + dx;
                    if (yy < 0 || xx < 0 || yy >= N || xx >= N || !ok[yy * N + xx]) far = Math.min(far, Math.max(Math.abs(dx), Math.abs(dy)));
                }
                net[i + 9] = (far - 1) / 3f;
            }
        }
        return net;
    }

    /** The dots where the curve says they are, up to one step beyond those that are known. */
    private static Map<Long, double[]> found(double[][] f, List<double[]> spots, int half, int h, Map<Long, double[]> known, double far) {
        final Map<Long, double[]> at = new HashMap<>();
        final double[][] rim = hull(known);
        for (int j = -20; j <= 20; j++) for (int i = -20; i <= 20; i++) {
            if (!inside(rim, i * STEP, j * STEP, STEP * 1.5)) continue;
            final double[] p = place(f, i * STEP, j * STEP);
            if (p[0] < 0 || p[1] < 0 || p[0] >= half || p[1] >= h) continue;
            double[] hit = null; double near = far;
            for (double[] q : spots) { final double r = Math.hypot(q[0] - p[0], q[1] - p[1]); if (r < near) { near = r; hit = q; } }
            if (hit != null) at.put(key(i, j), hit);
        }
        return at;
    }
    /** The line around all dots (their directions). Inside it the curve is right everywhere, also where one of them could not be seen. */
    private static double[][] hull(Map<Long, double[]> dots) {
        final List<double[]> p = new ArrayList<>();
        for (long k : dots.keySet()) p.add(new double[]{keyX(k) * STEP, keyY(k) * STEP});
        p.sort((a, b) -> a[0] != b[0] ? Double.compare(a[0], b[0]) : Double.compare(a[1], b[1]));
        final double[][] l = new double[p.size() * 2 + 1][]; int n = 0;
        for (int turn = 0, from = 1; turn < 2; turn++, from = n + 1) {
            for (int i = 0; i < p.size(); i++) {
                final double[] q = p.get(turn == 0 ? i : p.size() - 1 - i);
                while (n > from && cross(l[n - 2], l[n - 1], q) <= 0) n--;
                l[n++] = q;
            }
            n--;
        }
        return Arrays.copyOf(l, n);
    }
    private static double cross(double[] a, double[] b, double[] c) { return (b[0] - a[0]) * (c[1] - a[1]) - (b[1] - a[1]) * (c[0] - a[0]); }
    private static boolean inside(double[][] rim, double x, double y, double beyond) {
        final double[] q = {x, y};
        for (int i = 0; i < rim.length; i++) { final double[] a = rim[i], b = rim[(i + 1) % rim.length]; if (cross(a, b, q) < -(beyond + 1e-6) * dist(a, b)) return false; }
        return rim.length > 2;
    }
    private static long key(int i, int j) { return (long) (i + 1000) << 32 | j + 1000; }
    private static int keyX(long k) { return (int) (k >> 32) - 1000; }
    private static int keyY(long k) { return (int) k - 1000; }

    /** The bright spots of one colour in one eye's half: middle and size of each. */
    private static List<double[]> blobs(ByteBuffer rgba, int w, int h, int x0, int half, int c) {
        final byte[] row = new byte[half * 4], v = new byte[half * h];
        int top = 0;
        for (int y = 0; y < h; y++) {
            final ByteBuffer d = rgba.duplicate(); d.position((y * w + x0) * 4); d.get(row);
            for (int x = 0; x < half; x++) { final byte b = row[x * 4 + c]; v[y * half + x] = b; if ((b & 255) > top) top = b & 255; }
        }
        final List<double[]> l = new ArrayList<>();
        if (top < 60) return l;
        final int from = (int) (top * .4), floor = (int) (top * .08);
        final boolean[] seen = new boolean[v.length];
        int[] stack = new int[4096];
        for (int s = 0; s < v.length; s++) {
            if (seen[s] || (v[s] & 255) < from) continue;
            int n = 0, count = 0, lx = half, hx = 0, ly = h, hy = 0;
            stack[n++] = s; seen[s] = true;
            while (n > 0) {
                final int p = stack[--n], x = p % half, y = p / half;
                count++; lx = Math.min(lx, x); hx = Math.max(hx, x); ly = Math.min(ly, y); hy = Math.max(hy, y);
                if (n + 4 > stack.length) stack = Arrays.copyOf(stack, stack.length * 2);
                if (x > 0 && !seen[p - 1] && (v[p - 1] & 255) >= from) { seen[p - 1] = true; stack[n++] = p - 1; }
                if (x < half - 1 && !seen[p + 1] && (v[p + 1] & 255) >= from) { seen[p + 1] = true; stack[n++] = p + 1; }
                if (y > 0 && !seen[p - half] && (v[p - half] & 255) >= from) { seen[p - half] = true; stack[n++] = p - half; }
                if (y < h - 1 && !seen[p + half] && (v[p + half] & 255) >= from) { seen[p + half] = true; stack[n++] = p + half; }
            }
            if (count < 12 || hx - lx > 120 || hy - ly > 120 || lx <= 1 || ly <= 1 || hx >= half - 2 || hy >= h - 2) continue;       // noise, or cut off by the edge
            double sx = 0, sy = 0, sum = 0;
            for (int y = Math.max(0, ly - 3); y <= Math.min(h - 1, hy + 3); y++) for (int x = Math.max(0, lx - 3); x <= Math.min(half - 1, hx + 3); x++) {
                final double g = Math.max(0, (v[y * half + x] & 255) - floor); sx += g * x; sy += g * y; sum += g;
            }
            l.add(new double[]{sx / sum, sy / sum, count});
        }
        return l;
    }

    /** Which spot is which dot: the three thick ones give the middle and the two directions, from there on each dot leads to its neighbours. */
    private static Map<Long, double[]> grid(List<double[]> b) {
        if (b.size() < 80) return null;
        b.sort((p, q) -> Double.compare(q[2], p[2]));
        if (b.get(2)[2] < b.get(3)[2] * 1.6) return null;
        double best = 0; int o = 0;                                 // the middle one lies opposite the longest side
        for (int i = 0; i < 3; i++) { final double d = dist(b.get((i + 1) % 3), b.get((i + 2) % 3)); if (d > best) { best = d; o = i; } }
        double[] m = b.get(o), x = b.get((o + 1) % 3), y = b.get((o + 2) % 3);
        if (dist(m, x) < dist(m, y)) { final double[] t = x; x = y; y = t; }                            // three steps to the right, two up
        final double ax = dist(m, x) / 3, ay = dist(m, y) / 2;
        if (ax < 8 || ay < 8 || ax / ay > 1.3 || ay / ax > 1.3) return null;
        final Map<Long, double[]> at = new HashMap<>(), dir = new HashMap<>();
        final ArrayDeque<Long> todo = new ArrayDeque<>();
        at.put(key(0, 0), m); dir.put(key(0, 0), new double[]{(x[0] - m[0]) / 3, (x[1] - m[1]) / 3, (y[0] - m[0]) / 2, (y[1] - m[1]) / 2}); todo.add(key(0, 0));
        while (!todo.isEmpty()) {
            final long k = todo.poll(); final double[] p = at.get(k), d = dir.get(k);
            for (int s = 0; s < 4; s++) {
                final int dx = s == 0 ? 1 : s == 1 ? -1 : 0, dy = s == 2 ? 1 : s == 3 ? -1 : 0;
                final long to = key(keyX(k) + dx, keyY(k) + dy);
                if (at.containsKey(to)) continue;
                final double gx = p[0] + d[0] * dx + d[2] * dy, gy = p[1] + d[1] * dx + d[3] * dy, len = dx != 0 ? Math.hypot(d[0], d[1]) : Math.hypot(d[2], d[3]);
                double[] hit = null; double near = len * .33;
                for (double[] q : b) { final double r = Math.hypot(q[0] - gx, q[1] - gy); if (r < near) { near = r; hit = q; } }
                if (hit == null) continue;
                final double[] n = d.clone();
                if (dx != 0) { n[0] = (hit[0] - p[0]) * dx; n[1] = (hit[1] - p[1]) * dx; } else { n[2] = (hit[0] - p[0]) * dy; n[3] = (hit[1] - p[1]) * dy; }
                at.put(to, hit); dir.put(to, n); todo.add(to);
            }
        }
        return at;
    }
    private static double dist(double[] a, double[] b) { return Math.hypot(a[0] - b[0], a[1] - b[1]); }

    // ---- a smooth curve through the dots: x and y on the screen as polynomials of the direction
    private static double[] terms(double x, double y) {
        final double[] t = new double[(DEG + 1) * (DEG + 2) / 2]; int n = 0;
        x *= .8; y *= .8;
        double px = 1;
        for (int a = 0; a <= DEG; a++, px *= x) { double py = 1; for (int c = 0; a + c <= DEG; c++, py *= y) t[n++] = px * py; }
        return t;
    }
    private static double[] place(double[][] f, double x, double y) {
        final double[] t = terms(x, y); double u = 0, v = 0;
        for (int i = 0; i < t.length; i++) { u += f[0][i] * t[i]; v += f[1][i] * t[i]; }
        return new double[]{u, v};
    }
    private static double error(double[][] f, Map.Entry<Long, double[]> d) {
        final double[] p = place(f, keyX(d.getKey()) * STEP, keyY(d.getKey()) * STEP);
        return Math.hypot(p[0] - d.getValue()[0], p[1] - d.getValue()[1]);
    }
    /** {@code before}, {@code loose}: what lies further than this beside the curve from before counts less. */
    private static double[][] fit(Map<Long, double[]> dots, double[][] before, double loose) {
        final int n = terms(0, 0).length;
        final double[][] a = new double[n][n + 2];
        for (Map.Entry<Long, double[]> d : dots.entrySet()) {
            final double[] t = terms(keyX(d.getKey()) * STEP, keyY(d.getKey()) * STEP), p = d.getValue();
            final double r = before == null ? 0 : error(before, d) / loose, g = 1 / ((1 + r * r) * (1 + r * r));
            for (int i = 0; i < n; i++) { for (int j = 0; j < n; j++) a[i][j] += g * t[i] * t[j]; a[i][n] += g * t[i] * p[0]; a[i][n + 1] += g * t[i] * p[1]; }
        }
        for (int i = 0; i < n; i++) a[i][i] += 1e-9;
        for (int i = 0; i < n; i++) {
            int p = i; for (int r = i + 1; r < n; r++) if (Math.abs(a[r][i]) > Math.abs(a[p][i])) p = r;
            if (Math.abs(a[p][i]) < 1e-12) return null;
            final double[] t = a[i]; a[i] = a[p]; a[p] = t;
            for (int r = 0; r < n; r++) if (r != i) { final double k = a[r][i] / a[i][i]; if (k != 0) for (int c = i; c < n + 2; c++) a[r][c] -= k * a[i][c]; }
        }
        final double[][] f = new double[2][n];
        for (int i = 0; i < n; i++) { f[0][i] = a[i][n] / a[i][i]; f[1][i] = a[i][n + 1] / a[i][i]; }
        return f;
    }
}
