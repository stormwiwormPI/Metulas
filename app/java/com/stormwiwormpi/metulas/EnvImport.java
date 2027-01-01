package com.stormwiwormpi.metulas;

import android.content.Context;
import android.content.pm.ApplicationInfo;
import android.content.pm.PackageInfo;
import android.content.pm.PackageManager;

import org.json.JSONArray;
import org.json.JSONObject;

import java.io.BufferedOutputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.util.ArrayList;
import java.util.LinkedHashMap;
import java.util.zip.ZipEntry;
import java.util.zip.ZipFile;

/**
 * Imports a home environment APK (the same kind as the built-in ones: assets/scene.zip holding
 * _WORLD_MODEL.gltf.ovrscene and an optional _BACKGROUND_LOOP.ogg) into files/envs/&lt;id&gt;/ as the V40S v2 scene the
 * renderer draws, plus its KTX textures, ambient.ogg and name.txt. A port of tools/prepare_envs.py + convert_env2.py.
 */
final class EnvImport {
    private EnvImport() { }

    /** True when the APK carries a home environment. */
    static boolean isEnvironmentApk(File apk) {
        try (ZipFile z = new ZipFile(apk)) {
            return z.getEntry("assets/scene.zip") != null;
        } catch (Exception e) {
            return false;
        }
    }

    /** Imports the APK; returns {id, name}. Runs on a background thread. */
    static String[] importApk(Context ctx, File apk) throws Exception {
        String name = label(ctx, apk);
        String id = "custom_" + System.currentTimeMillis();
        File root = new File(ctx.getFilesDir(), "envs");
        File tmp = new File(root, id + ".tmp");
        deleteAll(tmp);
        if (!tmp.mkdirs()) throw new IOException("Couldn't create a folder for the environment.");
        try {
            File src = new File(tmp, "src");
            src.mkdirs();
            try (ZipFile z = new ZipFile(apk)) {
                ZipEntry se = z.getEntry("assets/scene.zip");
                if (se == null) throw new IOException("This APK doesn't contain a home environment.");
                File sceneZip = new File(tmp, "scene.zip");
                copy(z.getInputStream(se), sceneZip);
                try (ZipFile sz = new ZipFile(sceneZip)) {
                    ZipEntry wm = sz.getEntry("_WORLD_MODEL.gltf.ovrscene");
                    if (wm == null) throw new IOException("The environment's 3D scene is missing.");
                    File ovr = new File(tmp, "world.ovrscene");
                    copy(sz.getInputStream(wm), ovr);
                    ZipEntry bg = sz.getEntry("_BACKGROUND_LOOP.ogg");
                    if (bg != null && bg.getSize() > 64 * 1024) copy(sz.getInputStream(bg), new File(tmp, "ambient.ogg"));
                    try (ZipFile oz = new ZipFile(ovr)) {
                        java.util.Enumeration<? extends ZipEntry> en = oz.entries();
                        while (en.hasMoreElements()) {
                            ZipEntry e = en.nextElement();
                            if (e.isDirectory()) continue;
                            String n = new File(e.getName()).getName();   // flat, never outside src
                            if (n.isEmpty() || n.startsWith(".")) continue;
                            copy(oz.getInputStream(e), new File(src, n));
                        }
                    }
                    ovr.delete();
                }
                sceneZip.delete();
            }
            convert(src, tmp);
            deleteAll(src);
            try (OutputStream o = new FileOutputStream(new File(tmp, "name.txt"))) { o.write(name.getBytes("UTF-8")); }
            File dst = new File(root, id);
            if (!tmp.renameTo(dst)) throw new IOException("Couldn't save the environment.");
            return new String[]{id, name};
        } catch (Exception e) {
            deleteAll(tmp);
            throw e;
        }
    }

    private static String label(Context ctx, File apk) {
        String name = apk.getName().replaceAll("(?i)\\.apk$", "");
        try {
            PackageManager pm = ctx.getPackageManager();
            PackageInfo pi = pm.getPackageArchiveInfo(apk.getPath(), 0);
            if (pi != null && pi.applicationInfo != null) {
                ApplicationInfo ai = pi.applicationInfo;
                ai.sourceDir = ai.publicSourceDir = apk.getPath();
                CharSequence l = ai.loadLabel(pm);
                if (l != null && l.length() > 0 && !l.toString().contains(".")) name = l.toString();
            }
        } catch (Exception ignored) { }
        return name;
    }

    // ------------------------------------------------------------------ glTF -> V40S v2 (see convert_env2.py)

    private static JSONObject g;
    private static ByteBuffer buf;

    private static void convert(File src, File out) throws Exception {
        File gltf = null;
        File[] fs = src.listFiles();
        if (fs != null) for (File f : fs) if (f.getName().endsWith(".gltf")) gltf = f;
        if (gltf == null) throw new IOException("The environment's 3D scene is missing.");
        g = new JSONObject(new String(readAll(gltf), "UTF-8"));
        buf = ByteBuffer.wrap(readAll(new File(src, new File(g.getJSONArray("buffers").getJSONObject(0).getString("uri")).getName())))
                .order(ByteOrder.LITTLE_ENDIAN);
        try {
            write(src, out);
        } finally {
            g = null;
            buf = null;
        }
    }

    private static int nc(String type) {
        switch (type) {
            case "SCALAR": return 1;
            case "VEC2": return 2;
            case "VEC3": return 3;
            case "VEC4": return 4;
            case "MAT4": return 16;
        }
        return 1;
    }

    /** Accessor as floats (count * components), normalized integers mapped like numpy in convert_env2.py. */
    private static float[] acc(int i) throws Exception {
        JSONObject a = g.getJSONArray("accessors").getJSONObject(i);
        JSONObject bv = g.getJSONArray("bufferViews").getJSONObject(a.getInt("bufferView"));
        int ct = a.getInt("componentType"), n = nc(a.getString("type")), count = a.getInt("count");
        int isz = ct == 5126 || ct == 5125 ? 4 : ct == 5122 || ct == 5123 ? 2 : 1;
        int stride = bv.optInt("byteStride", 0);
        if (stride == 0) stride = isz * n;
        int base = bv.optInt("byteOffset", 0) + a.optInt("byteOffset", 0);
        boolean norm = a.optBoolean("normalized", false);
        float[] o = new float[count * n];
        for (int k = 0; k < count; k++) {
            int off = base + k * stride;
            for (int c = 0; c < n; c++) {
                int q = off + c * isz;
                float v;
                switch (ct) {
                    case 5126: v = buf.getFloat(q); break;
                    case 5125: v = (float) (buf.getInt(q) & 0xFFFFFFFFL); break;
                    case 5123: v = buf.getShort(q) & 0xFFFF; if (norm) v /= 65535f; break;
                    case 5122: v = buf.getShort(q); if (norm) v = Math.max(v / 32767f, -1f); break;
                    case 5121: v = buf.get(q) & 0xFF; if (norm) v /= 255f; break;
                    default: v = buf.get(q); if (norm) v = Math.max(v / 127f, -1f); break;
                }
                o[k * n + c] = v;
            }
        }
        return o;
    }

    private static double[] localMatrix(JSONObject n) throws Exception {
        double[] m = new double[16];   // row-major
        if (n.has("matrix")) {
            JSONArray a = n.getJSONArray("matrix");   // column-major in glTF
            for (int r = 0; r < 4; r++) for (int c = 0; c < 4; c++) m[r * 4 + c] = a.getDouble(c * 4 + r);
            return m;
        }
        double[] q = vec(n.optJSONArray("rotation"), new double[]{0, 0, 0, 1});
        double[] s = vec(n.optJSONArray("scale"), new double[]{1, 1, 1});
        double[] t = vec(n.optJSONArray("translation"), new double[]{0, 0, 0});
        double x = q[0], y = q[1], z = q[2], w = q[3];
        double[][] R = {
                {1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w)},
                {2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w)},
                {2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y)}};
        for (int r = 0; r < 3; r++) {
            for (int c = 0; c < 3; c++) m[r * 4 + c] = R[r][c] * s[c];
            m[r * 4 + 3] = t[r];
        }
        m[15] = 1;
        return m;
    }

    private static double[] vec(JSONArray a, double[] def) throws Exception {
        if (a == null) return def;
        double[] v = new double[a.length()];
        for (int i = 0; i < v.length; i++) v[i] = a.getDouble(i);
        return v;
    }

    private static double[] mul(double[] a, double[] b) {
        double[] o = new double[16];
        for (int r = 0; r < 4; r++)
            for (int c = 0; c < 4; c++) {
                double s = 0;
                for (int k = 0; k < 4; k++) s += a[r * 4 + k] * b[k * 4 + c];
                o[r * 4 + c] = s;
            }
        return o;
    }

    /** TRS from a matrix node: t[3], r[4] (x, y, z, w), s[3]. */
    private static float[] decompose(double[] m) {
        double[] s = new double[3];
        double[][] r = new double[3][3];
        for (int c = 0; c < 3; c++) {
            s[c] = Math.sqrt(m[c] * m[c] + m[4 + c] * m[4 + c] + m[8 + c] * m[8 + c]);
            for (int k = 0; k < 3; k++) r[k][c] = m[k * 4 + c] / (s[c] == 0 ? 1 : s[c]);
        }
        double det = r[0][0] * (r[1][1] * r[2][2] - r[1][2] * r[2][1]) - r[0][1] * (r[1][0] * r[2][2] - r[1][2] * r[2][0])
                + r[0][2] * (r[1][0] * r[2][1] - r[1][1] * r[2][0]);
        if (det < 0) { s[0] = -s[0]; for (int k = 0; k < 3; k++) r[k][0] = -r[k][0]; }
        double w = Math.sqrt(Math.max(0, 1 + r[0][0] + r[1][1] + r[2][2])) / 2;
        double x = Math.sqrt(Math.max(0, 1 + r[0][0] - r[1][1] - r[2][2])) / 2;
        double y = Math.sqrt(Math.max(0, 1 - r[0][0] + r[1][1] - r[2][2])) / 2;
        double z = Math.sqrt(Math.max(0, 1 - r[0][0] - r[1][1] + r[2][2])) / 2;
        x = Math.copySign(x, r[2][1] - r[1][2]);
        y = Math.copySign(y, r[0][2] - r[2][0]);
        z = Math.copySign(z, r[1][0] - r[0][1]);
        return new float[]{(float) m[3], (float) m[7], (float) m[11], (float) x, (float) y, (float) z, (float) w,
                (float) s[0], (float) s[1], (float) s[2]};
    }

    private static void write(File src, File out) throws Exception {
        JSONArray nodes = g.getJSONArray("nodes");
        int nn = nodes.length();
        int[] parent = new int[nn];
        java.util.Arrays.fill(parent, -1);
        for (int i = 0; i < nn; i++) {
            JSONArray ch = nodes.getJSONObject(i).optJSONArray("children");
            if (ch != null) for (int k = 0; k < ch.length(); k++) parent[ch.getInt(k)] = i;
        }
        double[][] world = new double[nn][];
        for (int i = 0; i < nn; i++) worldOf(i, nodes, parent, world);

        JSONArray meshes = g.getJSONArray("meshes");
        JSONArray accs = g.getJSONArray("accessors");
        double radius = 1;
        for (int i = 0; i < nn; i++) {
            JSONObject n = nodes.getJSONObject(i);
            if (n.optInt("mesh", -1) < 0) continue;
            JSONArray prims = meshes.getJSONObject(n.getInt("mesh")).getJSONArray("primitives");
            for (int k = 0; k < prims.length(); k++) {
                JSONObject a = accs.getJSONObject(prims.getJSONObject(k).getJSONObject("attributes").getInt("POSITION"));
                double[] lo = vec(a.optJSONArray("min"), new double[]{0, 0, 0}), hi = vec(a.optJSONArray("max"), new double[]{0, 0, 0});
                for (int cx = 0; cx < 2; cx++) for (int cy = 0; cy < 2; cy++) for (int cz = 0; cz < 2; cz++) {
                    double px = cx == 0 ? lo[0] : hi[0], py = cy == 0 ? lo[1] : hi[1], pz = cz == 0 ? lo[2] : hi[2];
                    double[] w = world[i];
                    double wx = w[0] * px + w[1] * py + w[2] * pz + w[3];
                    double wy = w[4] * px + w[5] * py + w[6] * pz + w[7];
                    double wz = w[8] * px + w[9] * py + w[10] * pz + w[11];
                    radius = Math.max(radius, Math.sqrt(wx * wx + wy * wy + wz * wz));
                }
            }
        }

        try (Le o = new Le(new File(out, "scene.bin"))) {
            o.bytes("V40S".getBytes("US-ASCII"));
            o.u32(2);
            o.f32((float) radius);
            o.u32(nn);
            for (int i = 0; i < nn; i++) {
                JSONObject n = nodes.getJSONObject(i);
                float[] trs;
                if (n.has("matrix")) trs = decompose(localMatrix(n));
                else {
                    double[] t = vec(n.optJSONArray("translation"), new double[]{0, 0, 0});
                    double[] r = vec(n.optJSONArray("rotation"), new double[]{0, 0, 0, 1});
                    double[] s = vec(n.optJSONArray("scale"), new double[]{1, 1, 1});
                    trs = new float[]{(float) t[0], (float) t[1], (float) t[2], (float) r[0], (float) r[1], (float) r[2], (float) r[3],
                            (float) s[0], (float) s[1], (float) s[2]};
                }
                o.i32(parent[i]);
                for (float f : trs) o.f32(f);
                o.i32(n.optInt("mesh", -1));
                o.i32(n.optInt("skin", -1));
            }

            o.u32(meshes.length());
            for (int mi = 0; mi < meshes.length(); mi++) {
                JSONArray all = meshes.getJSONObject(mi).getJSONArray("primitives");
                ArrayList<JSONObject> prims = new ArrayList<>();
                for (int k = 0; k < all.length(); k++) if (all.getJSONObject(k).optInt("mode", 4) == 4) prims.add(all.getJSONObject(k));
                o.u32(prims.size());
                for (JSONObject p : prims) {
                    JSONObject at = p.getJSONObject("attributes");
                    float[] pos = acc(at.getInt("POSITION"));
                    int nv = pos.length / 3;
                    float[] uv = at.has("TEXCOORD_0") ? acc(at.getInt("TEXCOORD_0")) : new float[nv * 2];
                    boolean sk = at.has("JOINTS_0") && at.has("WEIGHTS_0");
                    float[] jn = sk ? acc(at.getInt("JOINTS_0")) : null, wt = sk ? acc(at.getInt("WEIGHTS_0")) : null;
                    float[] idx;
                    if (p.has("indices")) idx = acc(p.getInt("indices"));
                    else { idx = new float[nv]; for (int k = 0; k < nv; k++) idx[k] = k; }
                    o.u32(p.optInt("material", 0));
                    o.u32(nv);
                    o.u32(idx.length);
                    o.u32(sk ? 1 : 0);
                    for (int v = 0; v < nv; v++) {
                        o.f32(pos[v * 3]); o.f32(pos[v * 3 + 1]); o.f32(pos[v * 3 + 2]);
                        o.f32(uv[v * 2]); o.f32(uv[v * 2 + 1]);
                        if (sk) {
                            for (int c = 0; c < 4; c++) o.f32(jn[v * 4 + c]);
                            float sum = Math.max(wt[v * 4] + wt[v * 4 + 1] + wt[v * 4 + 2] + wt[v * 4 + 3], 1e-6f);
                            for (int c = 0; c < 4; c++) o.f32(wt[v * 4 + c] / sum);
                        }
                    }
                    for (float f : idx) o.u32((long) f);
                }
            }

            JSONArray mats = g.optJSONArray("materials");
            if (mats == null) mats = new JSONArray().put(new JSONObject());
            JSONArray textures = g.optJSONArray("textures");
            o.u32(mats.length());
            for (int k = 0; k < mats.length(); k++) {
                JSONObject m = mats.getJSONObject(k);
                JSONObject pbr = m.optJSONObject("pbrMetallicRoughness");
                if (pbr == null) pbr = new JSONObject();
                JSONObject bt = pbr.optJSONObject("baseColorTexture");
                boolean fromEmissive = false;
                if (bt == null) { bt = m.optJSONObject("emissiveTexture"); fromEmissive = bt != null; }
                int img = -1;
                if (bt != null && textures != null) {
                    JSONObject tx = textures.getJSONObject(bt.getInt("index"));
                    img = tx.optInt("source", -1);
                    if (img < 0) {
                        JSONObject ext = tx.optJSONObject("extensions");
                        if (ext != null && ext.has("KHR_texture_basisu")) img = ext.getJSONObject("KHR_texture_basisu").optInt("source", -1);
                    }
                }
                String mode = m.optString("alphaMode", "OPAQUE");
                double[] col = fromEmissive
                        ? vec(m.optJSONArray("emissiveFactor"), new double[]{1, 1, 1, 1})
                        : vec(pbr.optJSONArray("baseColorFactor"), new double[]{1, 1, 1, 1});
                if (col.length == 3) col = new double[]{col[0], col[1], col[2], 1};
                if (img >= 0 && col[0] == 0 && col[1] == 0 && col[2] == 0) { col[0] = col[1] = col[2] = 1; }
                o.i32(img);
                o.u32(mode.equals("BLEND") ? 1 : mode.equals("MASK") ? 2 : 0);
                for (double c : col) o.f32((float) c);
            }

            JSONArray images = g.optJSONArray("images");
            int ni = images == null ? 0 : images.length();
            o.u32(ni);
            for (int k = 0; k < ni; k++) {
                String uri = new File(images.getJSONObject(k).optString("uri", "")).getName();
                byte[] nm = uri.getBytes("UTF-8");
                o.u32(nm.length);
                o.bytes(nm);
                File f = new File(src, uri);
                if (f.exists() && !uri.isEmpty()) copy(new FileInputStream(f), new File(out, uri));
            }

            JSONArray skins = g.optJSONArray("skins");
            int ns = skins == null ? 0 : skins.length();
            o.u32(ns);
            for (int k = 0; k < ns; k++) {
                JSONObject s = skins.getJSONObject(k);
                JSONArray joints = s.getJSONArray("joints");
                float[] ibm = s.has("inverseBindMatrices") ? acc(s.getInt("inverseBindMatrices")) : null;
                o.u32(joints.length());
                for (int j = 0; j < joints.length(); j++) {
                    o.i32(joints.getInt(j));
                    for (int c = 0; c < 16; c++) o.f32(ibm != null ? ibm[j * 16 + c] : (c % 5 == 0 ? 1 : 0));
                }
            }

            // every clip at once; a later clip that drives the same (node, path) replaces the earlier one
            LinkedHashMap<String, Object[]> chans = new LinkedHashMap<>();
            JSONArray anims = g.optJSONArray("animations");
            if (anims != null) for (int k = 0; k < anims.length(); k++) {
                JSONObject an = anims.getJSONObject(k);
                JSONArray samplers = an.getJSONArray("samplers"), channels = an.getJSONArray("channels");
                float clip = 0;
                for (int q = 0; q < samplers.length(); q++)
                    for (float tm : acc(samplers.getJSONObject(q).getInt("input"))) clip = Math.max(clip, tm);
                for (int q = 0; q < channels.length(); q++) {
                    JSONObject tg = channels.getJSONObject(q).getJSONObject("target");
                    String path = tg.optString("path");
                    int pathId = path.equals("translation") ? 0 : path.equals("rotation") ? 1 : path.equals("scale") ? 2 : -1;
                    if (!tg.has("node") || pathId < 0) continue;
                    JSONObject smp = samplers.getJSONObject(channels.getJSONObject(q).getInt("sampler"));
                    float[] times = acc(smp.getInt("input"));
                    float[] vals = acc(smp.getInt("output"));
                    String interp = smp.optString("interpolation", "LINEAR");
                    int width = pathId == 1 ? 4 : 3;
                    if (interp.equals("CUBICSPLINE")) {   // keep the key values, drop the tangents
                        float[] kv = new float[times.length * width];
                        for (int t = 0; t < times.length; t++)
                            System.arraycopy(vals, (t * 3 + 1) * width, kv, t * width, width);
                        vals = kv;
                    }
                    chans.put(tg.getInt("node") + ":" + pathId,
                            new Object[]{tg.getInt("node"), pathId, interp.equals("STEP") ? 1 : 0, clip, times, vals});
                }
            }
            o.u32(chans.size());
            for (Object[] c : chans.values()) {
                float[] times = (float[]) c[4], vals = (float[]) c[5];
                o.i32((Integer) c[0]);
                o.u32((Integer) c[1]);
                o.u32((Integer) c[2]);
                o.f32((Float) c[3]);
                o.u32(times.length);
                for (float f : times) o.f32(f);
                for (float f : vals) o.f32(f);
            }
        }
    }

    private static double[] worldOf(int i, JSONArray nodes, int[] parent, double[][] world) throws Exception {
        if (world[i] == null) {
            double[] l = localMatrix(nodes.getJSONObject(i));
            world[i] = parent[i] < 0 ? l : mul(worldOf(parent[i], nodes, parent, world), l);
        }
        return world[i];
    }

    // ------------------------------------------------------------------ helpers

    /** Little-endian writer. */
    private static final class Le implements AutoCloseable {
        private final OutputStream o;
        private final ByteBuffer b = ByteBuffer.allocate(8).order(ByteOrder.LITTLE_ENDIAN);

        Le(File f) throws IOException { o = new BufferedOutputStream(new FileOutputStream(f), 1 << 16); }

        void bytes(byte[] d) throws IOException { o.write(d); }
        void u32(long v) throws IOException { b.clear(); b.putInt((int) v); o.write(b.array(), 0, 4); }
        void i32(int v) throws IOException { b.clear(); b.putInt(v); o.write(b.array(), 0, 4); }
        void f32(float v) throws IOException { b.clear(); b.putFloat(v); o.write(b.array(), 0, 4); }

        @Override public void close() throws IOException { o.close(); }
    }

    private static byte[] readAll(File f) throws IOException {
        byte[] d = new byte[(int) f.length()];
        try (InputStream in = new FileInputStream(f)) {
            int off = 0;
            while (off < d.length) {
                int r = in.read(d, off, d.length - off);
                if (r < 0) break;
                off += r;
            }
        }
        return d;
    }

    private static void copy(InputStream in, File dst) throws IOException {
        try (InputStream i = in; OutputStream o = new FileOutputStream(dst)) {
            byte[] b = new byte[1 << 16];
            int r;
            while ((r = i.read(b)) > 0) o.write(b, 0, r);
        }
    }

    static void deleteAll(File f) {
        if (f == null || !f.exists()) return;
        File[] cs = f.listFiles();
        if (cs != null) for (File c : cs) deleteAll(c);
        f.delete();
    }
}
