package com.stormwiwormpi.metulas;

import android.content.Context;
import android.content.pm.PackageInfo;
import android.content.pm.PackageManager;
import android.content.pm.Signature;
import android.content.pm.SigningInfo;
import android.content.res.AssetFileDescriptor;
import android.media.MediaDataSource;
import android.media.SoundPool;

import java.io.ByteArrayInputStream;
import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.RandomAccessFile;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.channels.FileChannel;
import java.nio.charset.StandardCharsets;
import java.security.MessageDigest;

/**
 * Hardened runtime asset vault:
 * - Reads all encrypted app assets (models, environments, avatars, shims, web pages, images, and audio)
 *   from a single opaque binary container (assets/m.pak, format M4P1) via O(log N) hash lookup + O(1) pread()
 *   with zero plain-text filenames stored inside the archive.
 * - Verifies the official Metulas release signing certificate SHA-256 at runtime.
 */
final class AssetVault {
    // XOR-masked expected SHA-256 of official Metulas release signing certificate
    private static final byte[] OBF_CERT = {
            (byte) 0x34, (byte) 0x87, (byte) 0xf0, (byte) 0xb2, (byte) 0xd1, (byte) 0x2e, (byte) 0x16, (byte) 0x5e,
            (byte) 0xad, (byte) 0xa0, (byte) 0x28, (byte) 0xfb, (byte) 0xdf, (byte) 0x96, (byte) 0x03, (byte) 0xa1,
            (byte) 0x71, (byte) 0xa2, (byte) 0xbc, (byte) 0xd6, (byte) 0x5b, (byte) 0x08, (byte) 0x15, (byte) 0xb6,
            (byte) 0xe0, (byte) 0x05, (byte) 0x11, (byte) 0x79, (byte) 0xb0, (byte) 0xb6, (byte) 0x24, (byte) 0x4f
    };

    private static volatile boolean integrityChecked = false;
    private static volatile boolean integrityOk = false;

    private static final Object PAK_LOCK = new Object();
    private static volatile boolean pakChecked = false;
    private static volatile boolean pakReady = false;
    private static RandomAccessFile pakRaf;
    private static long pakBaseOffset;
    private static long[] pakHashes;
    private static long[] pakOffsets;
    private static int[] pakLens;
    private static int[] pakSalts;

    static boolean verifyIntegrity(Context ctx) {
        if (integrityChecked) return integrityOk;
        boolean ok = false;
        try {
            PackageManager pm = ctx.getPackageManager();
            PackageInfo pi = pm.getPackageInfo(ctx.getPackageName(), PackageManager.GET_SIGNING_CERTIFICATES);
            SigningInfo si = pi != null ? pi.signingInfo : null;
            if (si != null) {
                Signature[][] sets = {si.getApkContentsSigners(), si.getSigningCertificateHistory()};
                MessageDigest md = MessageDigest.getInstance("SHA-256");
                outer:
                for (Signature[] sigs : sets) {
                    if (sigs == null) continue;
                    for (Signature sig : sigs) {
                        if (sig == null) continue;
                        byte[] dig = md.digest(sig.toByteArray());
                        if (dig.length == OBF_CERT.length) {
                            int diff = 0;
                            for (int i = 0; i < 32; i++) {
                                int exp = (OBF_CERT[i] ^ (0xA7 ^ (i * 29))) & 0xFF;
                                diff |= (dig[i] & 0xFF) ^ exp;
                            }
                            if (diff == 0) { ok = true; break outer; }
                        }
                    }
                }
            }
        } catch (Throwable ignored) { }
        integrityOk = ok;
        integrityChecked = true;
        return ok;
    }

    static long fnv1a64(String relPath) {
        long h = 0xcbf29ce484222325L;
        byte[] pb = relPath.getBytes(StandardCharsets.UTF_8);
        for (byte b : pb) {
            h ^= (b & 0xFFL);
            h *= 0x100000001b3L;
        }
        return h;
    }

    private static void xorStream(byte[] buf, int off, int len, long seed) {
        long st = seed;
        int i = 0;
        while (i < len) {
            st += 0x9E3779B97F4A7C15L;
            long z = st;
            z = (z ^ (z >>> 30)) * 0xBF58476D1CE4E5B9L;
            z = (z ^ (z >>> 27)) * 0x94D049BB133111EBL;
            z ^= (z >>> 31);
            int take = Math.min(8, len - i);
            for (int k = 0; k < take; k++) {
                buf[off + i + k] ^= (byte) ((z >>> (k * 8)) & 0xFFL);
            }
            i += take;
        }
    }

    private static void readFullyAt(FileChannel ch, byte[] dst, long pos) throws IOException {
        ByteBuffer bb = ByteBuffer.wrap(dst);
        long cur = pos;
        while (bb.hasRemaining()) {
            int r = ch.read(bb, cur);
            if (r <= 0) throw new IOException("Unexpected EOF in m.pak");
            cur += r;
        }
    }

    private static void ensurePak(Context ctx) {
        if (pakChecked) return;
        synchronized (PAK_LOCK) {
            if (pakChecked) return;
            try {
                long base;
                try (AssetFileDescriptor afd = ctx.getAssets().openFd("m.pak")) {
                    base = afd.getStartOffset();
                }
                RandomAccessFile raf = new RandomAccessFile(ctx.getApplicationInfo().sourceDir, "r");
                FileChannel ch = raf.getChannel();
                byte[] hdr = new byte[16];
                readFullyAt(ch, hdr, base);
                if (hdr[0] == 'M' && hdr[1] == '4' && hdr[2] == 'P' && hdr[3] == '1') {
                    ByteBuffer hbb = ByteBuffer.wrap(hdr).order(ByteOrder.LITTLE_ENDIAN);
                    int count = hbb.getInt(4);
                    int tocSalt = hbb.getInt(8);
                    if (count > 0 && count < 65536) {
                        byte[] toc = new byte[count * 24];
                        readFullyAt(ch, toc, base + 16L);
                        long tocSeed = 0x51A7F3C9D2E8B401L ^ ((tocSalt & 0xFFFFFFFFL) * 0x9E3779B97F4A7C15L);
                        xorStream(toc, 0, toc.length, tocSeed);
                        ByteBuffer tbb = ByteBuffer.wrap(toc).order(ByteOrder.LITTLE_ENDIAN);
                        long[] hashes = new long[count];
                        long[] offs = new long[count];
                        int[] lens = new int[count];
                        int[] salts = new int[count];
                        for (int i = 0; i < count; i++) {
                            int p = i * 24;
                            hashes[i] = tbb.getLong(p);
                            offs[i] = tbb.getLong(p + 8);
                            lens[i] = tbb.getInt(p + 16);
                            salts[i] = tbb.getInt(p + 20);
                        }
                        pakRaf = raf;
                        pakBaseOffset = base;
                        pakHashes = hashes;
                        pakOffsets = offs;
                        pakLens = lens;
                        pakSalts = salts;
                        pakReady = true;
                    }
                }
                if (!pakReady) {
                    try { raf.close(); } catch (Throwable ignored) { }
                }
            } catch (Throwable ignored) {
                pakReady = false;
            }
            pakChecked = true;
        }
    }

    private static int findPakIdx(long hash) {
        long[] arr = pakHashes;
        if (arr == null) return -1;
        int lo = 0, hi = arr.length - 1;
        while (lo <= hi) {
            int mid = (lo + hi) >>> 1;
            int cmp = Long.compareUnsigned(arr[mid], hash);
            if (cmp == 0) return mid;
            if (cmp < 0) lo = mid + 1; else hi = mid - 1;
        }
        return -1;
    }

    static boolean hasAsset(Context ctx, String relPath) {
        if (relPath == null || relPath.isEmpty()) return false;
        ensurePak(ctx);
        if (pakReady) return findPakIdx(fnv1a64(relPath)) >= 0;
        try (InputStream in = ctx.getAssets().open(relPath)) {
            return true;
        } catch (Throwable ignored) {
            return false;
        }
    }

    static byte[] readAsset(Context ctx, String relPath) throws IOException {
        ensurePak(ctx);
        if (pakReady) {
            long h = fnv1a64(relPath);
            int idx = findPakIdx(h);
            if (idx < 0) throw new IOException("Asset not found: " + relPath);
            int len = pakLens[idx];
            long off = pakBaseOffset + pakOffsets[idx];
            int salt = pakSalts[idx];
            byte[] out = new byte[len];
            if (len > 0) {
                readFullyAt(pakRaf.getChannel(), out, off);
                long seed = h ^ ((salt & 0xFFFFFFFFL) * 0x9E3779B97F4A7C15L) ^ 0xA54FF53A5F1D36F1L;
                xorStream(out, 0, len, seed);
            }
            return out;
        }
        try (InputStream in = ctx.getAssets().open(relPath)) {
            ByteArrayOutputStream out = new ByteArrayOutputStream(16384);
            byte[] buf = new byte[32768];
            int r;
            while ((r = in.read(buf)) != -1) out.write(buf, 0, r);
            return decryptM4x1(relPath, out.toByteArray());
        }
    }

    static InputStream openAsset(Context ctx, String relPath) throws IOException {
        return new ByteArrayInputStream(readAsset(ctx, relPath));
    }

    /** Zero-disk-write in-memory MediaDataSource for MediaExtractor / MediaPlayer (ambient & call audio). */
    static MediaDataSource createMediaDataSource(Context ctx, String relPath) throws IOException {
        final byte[] data = readAsset(ctx, relPath);
        return new MediaDataSource() {
            @Override public int readAt(long position, byte[] buffer, int offset, int size) {
                if (position >= data.length) return -1;
                int avail = (int) Math.min(size, data.length - position);
                System.arraycopy(data, (int) position, buffer, offset, avail);
                return avail;
            }
            @Override public long getSize() { return data.length; }
            @Override public void close() { }
        };
    }

    /** Decrypts an audio asset into an immediately-unlinked FileDescriptor for SoundPool (zero files left on disk). */
    static int loadSoundPool(Context ctx, SoundPool pool, String relPath) throws IOException {
        byte[] data = readAsset(ctx, relPath);
        File tmp = File.createTempFile("m4s_", ".tmp", ctx.getCacheDir());
        try {
            try (FileOutputStream fo = new FileOutputStream(tmp)) {
                fo.write(data);
            }
            try (FileInputStream fi = new FileInputStream(tmp)) {
                return pool.load(fi.getFD(), 0, data.length, 1);
            }
        } finally {
            tmp.delete();
        }
    }

    /** Loads a TrueType font from the encrypted M4P1 container into a private cached Typeface. */
    static android.graphics.Typeface loadTypeface(Context ctx, String relPath) {
        try {
            byte[] data = readAsset(ctx, relPath);
            File f = new File(ctx.getCacheDir(), "m4f_" + Long.toHexString(fnv1a64(relPath)) + ".ttf");
            if (!f.isFile() || f.length() != data.length) {
                try (FileOutputStream fo = new FileOutputStream(f)) {
                    fo.write(data);
                }
            }
            return android.graphics.Typeface.createFromFile(f);
        } catch (Throwable ignored) {
            return null;
        }
    }

    static byte[] decryptM4x1(String relPath, byte[] raw) {
        if (raw == null || raw.length < 8
                || raw[0] != 'M' || raw[1] != '4' || raw[2] != 'X' || raw[3] != '1') {
            return raw;
        }
        int salt = ByteBuffer.wrap(raw, 4, 4).order(ByteOrder.LITTLE_ENDIAN).getInt();
        long h = fnv1a64(relPath);
        long st = h ^ ((salt & 0xFFFFFFFFL) * 0x9E3779B97F4A7C15L) ^ 0xA54FF53A5F1D36F1L;
        int n = raw.length - 8;
        byte[] out = new byte[n];
        System.arraycopy(raw, 8, out, 0, n);
        xorStream(out, 0, n, st);
        return out;
    }
}
