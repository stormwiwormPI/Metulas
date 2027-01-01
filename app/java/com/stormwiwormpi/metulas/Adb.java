package com.stormwiwormpi.metulas;

import java.io.ByteArrayOutputStream;
import java.io.DataInputStream;
import java.io.EOFException;
import java.io.File;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.math.BigInteger;
import java.net.InetSocketAddress;
import java.net.Socket;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.security.AlgorithmParameters;
import java.security.KeyFactory;
import java.security.KeyPair;
import java.security.KeyPairGenerator;
import java.security.MessageDigest;
import java.security.PrivateKey;
import java.security.SecureRandom;
import java.security.Signature;
import java.security.interfaces.ECPublicKey;
import java.security.interfaces.RSAPrivateCrtKey;
import java.security.spec.ECGenParameterSpec;
import java.security.spec.ECParameterSpec;
import java.security.spec.ECPoint;
import java.security.spec.ECPublicKeySpec;
import java.security.spec.MGF1ParameterSpec;
import java.security.spec.PKCS8EncodedKeySpec;
import java.security.spec.PSSParameterSpec;
import java.util.Arrays;

import javax.crypto.Cipher;
import javax.crypto.KeyAgreement;
import javax.crypto.Mac;
import javax.crypto.spec.GCMParameterSpec;
import javax.crypto.spec.SecretKeySpec;

/**
 * Talks to this device's own "Wireless debugging" (Android 11+), so that app windows can be switched on without a PC: pairs once with the six-digit code
 * Android shows, and later runs the one command that starts {@link WindowServer}. Connects to this device only (127.0.0.1).
 * Android's app API has no way to read the TLS keying material the pairing needs, so this holds the small part of TLS 1.3 that is used here.
 */
final class Adb {
    private static final SecureRandom RND = new SecureRandom();
    private static final byte[] NONE = new byte[0];

    // ---------------------------------------------------------------- this app's own debugging key

    static final class Key {
        final RSAPrivateCrtKey priv; final byte[] cert;
        Key(PrivateKey p) throws Exception { priv = (RSAPrivateCrtKey) p; cert = selfSigned(); }

        static synchronized Key load(File f) throws Exception {
            if (f.isFile()) try { return new Key(KeyFactory.getInstance("RSA").generatePrivate(new PKCS8EncodedKeySpec(Files.readAllBytes(f.toPath())))); } catch (Exception ignored) { }
            KeyPairGenerator g = KeyPairGenerator.getInstance("RSA"); g.initialize(2048);
            KeyPair k = g.generateKeyPair();
            Files.write(f.toPath(), k.getPrivate().getEncoded());
            return new Key(k.getPrivate());
        }

        /** The key the way Android's list of allowed computers stores it. */
        byte[] forAndroid(String name) {
            BigInteger n = priv.getModulus(), r32 = BigInteger.ONE.shiftLeft(32);
            ByteBuffer b = ByteBuffer.allocate(4 + 4 + 256 + 256 + 4).order(ByteOrder.LITTLE_ENDIAN);
            b.putInt(64).putInt(r32.subtract(n.mod(r32).modInverse(r32)).intValue()).put(little(n, 256)).put(little(BigInteger.ONE.shiftLeft(4096).mod(n), 256)).putInt(priv.getPublicExponent().intValue());
            return (java.util.Base64.getEncoder().encodeToString(b.array()) + " " + name + "\0").getBytes(StandardCharsets.US_ASCII);
        }

        private byte[] selfSigned() throws Exception {
            byte[] alg = der(0x30, der(6, hex("2a864886f70d01010b")), der(5));                                                                       // sha256WithRSAEncryption
            byte[] name = der(0x30, der(0x31, der(0x30, der(6, hex("550403")), der(0x0c, "Metulas".getBytes(StandardCharsets.US_ASCII)))));
            byte[] pub = der(0x30, der(0x30, der(6, hex("2a864886f70d010101")), der(5)), der(3, new byte[1], der(0x30, der(2, priv.getModulus().toByteArray()), der(2, priv.getPublicExponent().toByteArray()))));
            byte[] tbs = der(0x30, der(0xa0, der(2, new byte[]{2})), der(2, new byte[]{1}), alg, name, der(0x30, der(0x17, "200101000000Z".getBytes()), der(0x17, "490101000000Z".getBytes())), name, pub);
            Signature s = Signature.getInstance("SHA256withRSA"); s.initSign(priv); s.update(tbs);
            return der(0x30, tbs, alg, der(3, new byte[1], s.sign()));
        }
    }

    // ---------------------------------------------------------------- small tools

    private static byte[] cat(byte[]... p) { int n = 0; for (byte[] x : p) n += x.length; byte[] r = new byte[n]; n = 0; for (byte[] x : p) { System.arraycopy(x, 0, r, n, x.length); n += x.length; } return r; }
    private static byte[] hex(String s) { byte[] r = new byte[s.length() / 2]; for (int i = 0; i < r.length; i++) r[i] = (byte) Integer.parseInt(s.substring(i * 2, i * 2 + 2), 16); return r; }
    private static byte[] der(int tag, byte[]... p) { byte[] b = cat(p); int n = b.length; byte[] h = n < 128 ? new byte[]{(byte) tag, (byte) n} : n < 256 ? new byte[]{(byte) tag, (byte) 0x81, (byte) n} : new byte[]{(byte) tag, (byte) 0x82, (byte) (n >> 8), (byte) n}; return cat(h, b); }
    private static byte[] len(int size, byte[]... p) { byte[] b = cat(p), h = new byte[size]; for (int i = 0; i < size; i++) h[i] = (byte) (b.length >> 8 * (size - 1 - i)); return cat(h, b); }
    private static byte[] little(BigInteger v, int n) { byte[] b = v.toByteArray(), r = new byte[n]; for (int i = 0; i < Math.min(n, b.length); i++) r[i] = b[b.length - 1 - i]; return r; }
    private static BigInteger big(byte[] little) { byte[] r = new byte[little.length]; for (int i = 0; i < r.length; i++) r[i] = little[r.length - 1 - i]; return new BigInteger(1, r); }
    private static byte[] sha256(byte[]... p) throws Exception { MessageDigest d = MessageDigest.getInstance("SHA-256"); for (byte[] x : p) d.update(x); return d.digest(); }
    private static byte[] hmac(byte[] key, byte[]... p) throws Exception { Mac m = Mac.getInstance("HmacSHA256"); m.init(new SecretKeySpec(key.length == 0 ? new byte[32] : key, "HmacSHA256")); for (byte[] x : p) m.update(x); return m.doFinal(); }
    private static byte[] expand(byte[] prk, byte[] info, int n) throws Exception { byte[] out = new byte[0], t = NONE; for (int i = 1; out.length < n; i++) { t = hmac(prk, t, info, new byte[]{(byte) i}); out = cat(out, t); } return Arrays.copyOf(out, n); }
    private static byte[] label(byte[] secret, String l, byte[] ctx, int n) throws Exception { return expand(secret, cat(new byte[]{(byte) (n >> 8), (byte) n}, len(1, ("tls13 " + l).getBytes(StandardCharsets.ISO_8859_1)), len(1, ctx)), n); }
    private static byte[] gcm(boolean seal, byte[] key, byte[] nonce, byte[] aad, byte[] data) throws Exception { Cipher c = Cipher.getInstance("AES/GCM/NoPadding"); c.init(seal ? Cipher.ENCRYPT_MODE : Cipher.DECRYPT_MODE, new SecretKeySpec(key, "AES"), new GCMParameterSpec(128, nonce)); if (aad != null) c.updateAAD(aad); return c.doFinal(data); }

    // ---------------------------------------------------------------- TLS 1.3, the client's side: AES-128-GCM, P-256, a certificate of our own

    static final class Tls {
        private final DataInputStream in; private final OutputStream out;
        private final ByteArrayOutputStream talk = new ByteArrayOutputStream();     // the handshake so far
        private byte[] rk, ri, wk, wi, exporter; private long rs, ws;
        private byte[] hand = NONE, app = NONE;

        Tls(InputStream i, OutputStream o, Key key) throws Exception {
            in = new DataInputStream(i); out = o;
            KeyPairGenerator g = KeyPairGenerator.getInstance("EC"); g.initialize(new ECGenParameterSpec("secp256r1")); KeyPair me = g.generateKeyPair();
            ECPoint w = ((ECPublicKey) me.getPublic()).getW();
            byte[] point = cat(new byte[]{4}, fixed(w.getAffineX()), fixed(w.getAffineY())), rnd = new byte[32], sid = new byte[32]; RND.nextBytes(rnd); RND.nextBytes(sid);
            byte[] ext = len(2, hex("002b0003020304"), hex("000a000400020017"), hex("000d00080006080404030401"), hex("0033"), len(2, len(2, hex("0017"), len(2, point))));
            byte[] hello = msg(1, hex("0303"), rnd, len(1, sid), hex("00021301"), hex("0100"), ext);
            talk.write(hello); plain(22, hello);
            byte[] sh = next(2); int p = 4 + 2;
            if (Arrays.equals(Arrays.copyOfRange(sh, p, p + 32), sha256("HelloRetryRequest".getBytes()))) throw new IOException("TLS: other curve wanted");
            p += 32; p += 1 + sh[p]; p += 3; int end = p + 2 + u16(sh, p); p += 2; byte[] peer = null;
            while (p < end) { int t = u16(sh, p), n = u16(sh, p + 2); if (t == 0x33) peer = Arrays.copyOfRange(sh, p + 8, p + 4 + n); p += 4 + n; }
            if (peer == null || peer.length != 65) throw new IOException("TLS: no key share");
            AlgorithmParameters ap = AlgorithmParameters.getInstance("EC"); ap.init(new ECGenParameterSpec("secp256r1"));
            KeyAgreement ka = KeyAgreement.getInstance("ECDH"); ka.init(me.getPrivate());
            ka.doPhase(KeyFactory.getInstance("EC").generatePublic(new ECPublicKeySpec(new ECPoint(new BigInteger(1, Arrays.copyOfRange(peer, 1, 33)), new BigInteger(1, Arrays.copyOfRange(peer, 33, 65))), ap.getParameterSpec(ECParameterSpec.class))), true);
            byte[] none = sha256(), early = hmac(NONE, new byte[32]), hs = hmac(label(early, "derived", none, 32), ka.generateSecret()), th = sha256(talk.toByteArray());
            byte[] c = label(hs, "c hs traffic", th, 32), s = label(hs, "s hs traffic", th, 32);
            read(s); write(c);
            boolean asks = false; byte[] ctx = NONE;
            while (true) {
                byte[] before = sha256(talk.toByteArray()), m = next(0);
                if (m[0] == 13) { asks = true; ctx = Arrays.copyOfRange(m, 5, 5 + (m[4] & 255)); }
                if (m[0] == 20) { if (!MessageDigest.isEqual(Arrays.copyOfRange(m, 4, 36), hmac(label(s, "finished", NONE, 32), before))) throw new IOException("TLS: finished"); break; }
            }
            byte[] master = hmac(label(hs, "derived", none, 32), new byte[32]), t2 = sha256(talk.toByteArray());
            byte[] ca = label(master, "c ap traffic", t2, 32), sa = label(master, "s ap traffic", t2, 32); exporter = label(master, "exp master", t2, 32);
            plain(20, new byte[]{1});
            if (asks) {
                say(msg(11, len(1, ctx), len(3, len(3, key.cert), new byte[2])));
                Signature sg = Signature.getInstance("SHA256withRSA/PSS"); sg.setParameter(new PSSParameterSpec("SHA-256", "MGF1", MGF1ParameterSpec.SHA256, 32, 1)); sg.initSign(key.priv);
                byte[] pad = new byte[64]; Arrays.fill(pad, (byte) 32); sg.update(pad); sg.update("TLS 1.3, client CertificateVerify\0".getBytes(StandardCharsets.US_ASCII)); sg.update(sha256(talk.toByteArray()));
                say(msg(15, hex("0804"), len(2, sg.sign())));
            }
            say(msg(20, hmac(label(c, "finished", NONE, 32), sha256(talk.toByteArray()))));
            read(sa); write(ca);
        }

        byte[] export(byte[] name, int n) throws Exception {
            // Derive-Secret(exporter, name, ""), then expand with "exporter"; the name goes in byte for byte, adb counts its closing zero
            byte[] none = sha256(), full = cat("tls13 ".getBytes(StandardCharsets.US_ASCII), name);
            return label(expand(exporter, cat(new byte[]{0, 32}, len(1, full), len(1, none)), 32), "exporter", none, n);
        }

        private static byte[] fixed(BigInteger v) { byte[] r = little(v, 32); for (int i = 0; i < 16; i++) { byte t = r[i]; r[i] = r[31 - i]; r[31 - i] = t; } return r; }
        private static int u16(byte[] b, int p) { return (b[p] & 255) << 8 | b[p + 1] & 255; }
        private static byte[] msg(int type, byte[]... p) { return cat(new byte[]{(byte) type}, len(3, p)); }
        private void read(byte[] s) throws Exception { rk = label(s, "key", NONE, 16); ri = label(s, "iv", NONE, 12); rs = 0; }
        private void write(byte[] s) throws Exception { wk = label(s, "key", NONE, 16); wi = label(s, "iv", NONE, 12); ws = 0; }
        private static byte[] nonce(byte[] iv, long n) { byte[] r = iv.clone(); for (int i = 0; i < 8; i++) r[11 - i] ^= (byte) (n >> 8 * i); return r; }
        private void plain(int type, byte[] b) throws IOException { out.write(cat(new byte[]{(byte) type, 3, 3}, len(2, b))); out.flush(); }
        private void sealed(int type, byte[] b) throws Exception { byte[] h = {23, 3, 3, (byte) (b.length + 17 >> 8), (byte) (b.length + 17)}; out.write(cat(h, gcm(true, wk, nonce(wi, ws++), h, cat(b, new byte[]{(byte) type})))); out.flush(); }
        private void say(byte[] m) throws Exception { talk.write(m); sealed(22, m); }

        /** One record: handshake bytes and application bytes go to their piles. */
        private void record() throws Exception {
            byte[] h = new byte[5]; in.readFully(h); byte[] b = new byte[u16(h, 3)]; in.readFully(b); int type = h[0];
            if (type == 20) return;
            if (type == 23) { b = gcm(false, rk, nonce(ri, rs++), h, b); int n = b.length - 1; while (n >= 0 && b[n] == 0) n--; if (n < 0) return; type = b[n]; b = Arrays.copyOf(b, n); }
            if (type == 21) throw new EOFException("TLS alert " + (b.length > 1 ? b[1] : 0));
            if (type == 22) hand = cat(hand, b); else if (type == 23) app = cat(app, b);
        }
        private byte[] next(int want) throws Exception {
            while (hand.length < 4 || hand.length < 4 + ((hand[1] & 255) << 16 | u16(hand, 2))) record();
            int n = 4 + ((hand[1] & 255) << 16 | u16(hand, 2)); byte[] m = Arrays.copyOf(hand, n); hand = Arrays.copyOfRange(hand, n, hand.length);
            if (want != 0 && m[0] != want) throw new IOException("TLS: message " + m[0]);
            talk.write(m);
            return m;
        }
        void send(byte[] b) throws Exception { for (int i = 0; i < b.length; i += 16000) sealed(23, Arrays.copyOfRange(b, i, Math.min(b.length, i + 16000))); }
        byte[] take(int n) throws Exception { while (app.length < n) { record(); hand = NONE; } byte[] r = Arrays.copyOf(app, n); app = Arrays.copyOfRange(app, n, app.length); return r; }
    }

    // ---------------------------------------------------------------- pairing: SPAKE2 on edwards25519, the way Android's adb does it

    private static final BigInteger P = BigInteger.ONE.shiftLeft(255).subtract(BigInteger.valueOf(19)), L = BigInteger.ONE.shiftLeft(252).add(new BigInteger("27742317777372353535851937790883648493")),
            D = BigInteger.valueOf(-121665).multiply(BigInteger.valueOf(121666).modInverse(P)).mod(P), ROOT = BigInteger.valueOf(2).modPow(P.subtract(BigInteger.ONE).shiftRight(2), P);
    /** X, Y, Z, T */
    private static BigInteger[] add(BigInteger[] a, BigInteger[] b) {
        BigInteger A = a[1].subtract(a[0]).multiply(b[1].subtract(b[0])).mod(P), B = a[1].add(a[0]).multiply(b[1].add(b[0])).mod(P), C = a[3].multiply(b[3]).mod(P).multiply(D).shiftLeft(1).mod(P), Z = a[2].multiply(b[2]).shiftLeft(1).mod(P);
        BigInteger E = B.subtract(A), F = Z.subtract(C), G = Z.add(C), H = B.add(A);
        return new BigInteger[]{E.multiply(F).mod(P), G.multiply(H).mod(P), F.multiply(G).mod(P), E.multiply(H).mod(P)};
    }
    private static BigInteger[] mul(BigInteger k, BigInteger[] a) { BigInteger[] r = {BigInteger.ZERO, BigInteger.ONE, BigInteger.ONE, BigInteger.ZERO}; for (int i = k.bitLength() - 1; i >= 0; i--) { r = add(r, r); if (k.testBit(i)) r = add(r, a); } return r; }
    private static BigInteger[] neg(BigInteger[] a) { return new BigInteger[]{P.subtract(a[0]), a[1], a[2], P.subtract(a[3])}; }
    private static byte[] encode(BigInteger[] a) { BigInteger z = a[2].modInverse(P), x = a[0].multiply(z).mod(P), y = a[1].multiply(z).mod(P); byte[] r = little(y, 32); if (x.testBit(0)) r[31] |= (byte) 128; return r; }
    private static BigInteger[] decode(byte[] e) throws IOException {
        byte[] c = e.clone(); boolean odd = c[31] < 0; c[31] &= 127; BigInteger y = big(c), y2 = y.multiply(y).mod(P);
        BigInteger x2 = y2.subtract(BigInteger.ONE).multiply(D.multiply(y2).add(BigInteger.ONE).modInverse(P)).mod(P), x = x2.modPow(P.add(BigInteger.valueOf(3)).shiftRight(3), P);
        if (x.multiply(x).subtract(x2).mod(P).signum() != 0) x = x.multiply(ROOT).mod(P);
        if (x.multiply(x).subtract(x2).mod(P).signum() != 0) throw new IOException("not a point");
        if (x.testBit(0) != odd) x = P.subtract(x);
        return new BigInteger[]{x, y, BigInteger.ONE, x.multiply(y).mod(P)};
    }

    /** Pairs with the code Android shows. Throws when the code is wrong. */
    static void pair(int port, String code, Key key, String name) throws Exception {
        try (Socket so = new Socket()) {
            so.connect(new InetSocketAddress("127.0.0.1", port), 3000); so.setSoTimeout(8000); so.setTcpNoDelay(true);
            Tls t = new Tls(so.getInputStream(), so.getOutputStream(), key);
            byte[] pw = cat(code.trim().getBytes(StandardCharsets.US_ASCII), t.export("adb-label\0".getBytes(StandardCharsets.US_ASCII), 64)), hash = MessageDigest.getInstance("SHA-512").digest(pw), r = new byte[64]; RND.nextBytes(r);
            BigInteger secret = big(r).mod(L).shiftLeft(3), w = big(hash).mod(L);
            for (int i = 0; i < 3; i++) if (w.testBit(i)) w = w.add(L.shiftLeft(i));            // the same detour as in BoringSSL, whose fixed points are not of prime order
            BigInteger[] base = decode(hex("5866666666666666666666666666666666666666666666666666666666666666")), m = decode(hex("5ada7e4bf6ddd9adb6626d32131c6b5c51a1e347a3478f53cfcf441b88eed12e")), n = decode(hex("10e3df0ae37d8e7a99b5fe74b44672103dbddcbd06af680d71329a11693bc778"));
            byte[] mine = encode(add(mul(secret, base), mul(w, m)));
            packet(t, 0, mine);
            byte[] theirs = packet(t, 0);
            byte[] shared = encode(mul(secret, add(decode(theirs), neg(mul(w, n)))));
            MessageDigest d = MessageDigest.getInstance("SHA-512");
            for (byte[] x : new byte[][]{"adb pair client\0".getBytes(), "adb pair server\0".getBytes(), mine, theirs, shared, hash}) { d.update(ByteBuffer.allocate(8).order(ByteOrder.LITTLE_ENDIAN).putLong(x.length).array()); d.update(x); }
            byte[] k = expand(hmac(NONE, d.digest()), "adb pairing_auth aes-128-gcm key".getBytes(StandardCharsets.US_ASCII), 16);
            byte[] info = new byte[8192], pub = key.forAndroid(name); System.arraycopy(pub, 0, info, 1, pub.length);
            packet(t, 1, gcm(true, k, new byte[12], null, info));
            byte[] reply;
            try { reply = packet(t, 1); } catch (EOFException e) { throw new IOException("wrong code"); }
            gcm(false, k, new byte[12], null, reply);
        }
    }
    private static void packet(Tls t, int type, byte[] b) throws Exception { t.send(cat(new byte[]{1, (byte) type}, len(4, b))); }
    private static byte[] packet(Tls t, int type) throws Exception {
        byte[] h = t.take(6); int n = ByteBuffer.wrap(h, 2, 4).getInt();
        if (h[1] != type || n < 0 || n > 20000) throw new IOException("pairing answer " + h[1]);
        return t.take(n);
    }

    // ---------------------------------------------------------------- one command as the shell user

    /** Runs a command through wireless debugging and returns what it printed (at most {@code ms} long). */
    static String shell(int port, Key key, String command, int ms) throws Exception {
        try (Socket so = new Socket()) {
            so.connect(new InetSocketAddress("127.0.0.1", port), 3000); so.setSoTimeout(8000); so.setTcpNoDelay(true);
            OutputStream o = so.getOutputStream(); DataInputStream i = new DataInputStream(so.getInputStream());
            o.write(message("CNXN", 0x01000001, 1 << 18, "host::features=cmd\0".getBytes())); o.flush();
            byte[] h = new byte[24]; i.readFully(h);
            if (!tag(h).equals("STLS")) throw new IOException("expected STLS, got " + tag(h));
            o.write(message("STLS", 0x01000000, 0, NONE)); o.flush();
            Tls t = new Tls(i, o, key);
            h = t.take(24); t.take(size(h));
            if (!tag(h).equals("CNXN")) throw new IOException("not allowed");
            t.send(message("OPEN", 1, 0, ("shell:" + command + "\0").getBytes(StandardCharsets.UTF_8)));
            StringBuilder s = new StringBuilder(); long end = System.currentTimeMillis() + ms; so.setSoTimeout(ms);
            try {
                while (System.currentTimeMillis() < end) {
                    h = t.take(24); byte[] b = t.take(size(h)); int his = ByteBuffer.wrap(h).order(ByteOrder.LITTLE_ENDIAN).getInt(4);
                    if (tag(h).equals("WRTE")) { s.append(new String(b, StandardCharsets.UTF_8)); t.send(message("OKAY", 1, his, NONE)); }
                    else if (tag(h).equals("CLSE")) break;
                }
            } catch (java.net.SocketTimeoutException ignored) { }
            return s.toString();
        }
    }
    private static String tag(byte[] h) { return new String(h, 0, 4, StandardCharsets.US_ASCII); }
    private static int size(byte[] h) throws IOException { int n = ByteBuffer.wrap(h).order(ByteOrder.LITTLE_ENDIAN).getInt(12); if (n < 0 || n > 1 << 20) throw new IOException("size"); return n; }
    private static byte[] message(String tag, int a, int b, byte[] data) {
        int c = ByteBuffer.wrap(tag.getBytes(StandardCharsets.US_ASCII)).order(ByteOrder.LITTLE_ENDIAN).getInt(), sum = 0; for (byte x : data) sum += x & 255;
        return ByteBuffer.allocate(24 + data.length).order(ByteOrder.LITTLE_ENDIAN).putInt(c).putInt(a).putInt(b).putInt(data.length).putInt(sum).putInt(~c).put(data).array();
    }
}
