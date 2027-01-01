package com.stormwiwormpi.metulas;

import java.io.ByteArrayOutputStream;
import java.io.DataInputStream;
import java.io.OutputStream;
import java.net.InetSocketAddress;
import java.net.Socket;
import java.nio.charset.StandardCharsets;
import java.util.ArrayDeque;
import java.util.Random;
import java.util.Set;
import java.util.concurrent.CopyOnWriteArrayList;
import java.util.concurrent.CopyOnWriteArraySet;

/**
 * Zero-dependency MQTT 3.1.1 client over TCP for global Metulas user discovery, messaging, friend requests,
 * calls and Party voice relay.
 *
 * MULTI-HOMED: connects to EVERY public broker at the same time, publishes to all of them and listens on all of
 * them (duplicates are filtered). Before, each headset picked one broker, so two people on different brokers
 * (because one was down/slow for one of them) could never see, message or call each other.
 */
final class MqttRelay {
    interface Callback {
        void onConnected();
        void onMessage(String topic, byte[] payload, boolean retained);
    }

    private static final String[][] BROKERS = {
            {"test.mosquitto.org", "1883"},
            {"broker.emqx.io", "1883"},
            {"broker.hivemq.com", "1883"}
    };

    private final String clientId;
    private final Callback callback;
    private final Set<String> subscriptions = new CopyOnWriteArraySet<>();
    private final CopyOnWriteArrayList<Conn> conns = new CopyOnWriteArrayList<>();
    private volatile boolean alive = true;

    // short-window duplicate filter (same packet delivered by several brokers)
    private final long[] dedupHash = new long[768];
    private final long[] dedupAt = new long[768];
    private int dedupPos = 0;

    // outbox for signalling (inbox) messages published while no broker is connected
    private final ArrayDeque<Object[]> outbox = new ArrayDeque<>();

    MqttRelay(String clientId, Callback callback) {
        this.clientId = clientId;
        this.callback = callback;
        for (int i = 0; i < BROKERS.length; i++) {
            Conn c = new Conn(BROKERS[i][0], Integer.parseInt(BROKERS[i][1]), i);
            conns.add(c);
            new Thread(c::runLoop, "metulas-mqtt-" + i).start();
        }
        new Thread(this::pingLoop, "metulas-mqtt-ping").start();
    }

    boolean isConnected() {
        for (Conn c : conns) if (c.connected) return true;
        return false;
    }

    void subscribe(String topic) {
        if (topic == null || topic.isEmpty()) return;
        subscriptions.add(topic);
        for (Conn c : conns) if (c.connected) c.sendSubscribe(topic);
    }

    void unsubscribe(String topic) {
        if (topic == null || topic.isEmpty()) return;
        subscriptions.remove(topic);
        for (Conn c : conns) if (c.connected) c.sendUnsubscribe(topic);
    }

    void publish(String topic, String text, boolean retain) {
        publish(topic, text.getBytes(StandardCharsets.UTF_8), retain);
    }

    void publish(String topic, byte[] payload, boolean retain) {
        if (topic == null || payload == null) return;
        byte[] pkt = buildPublish(topic, payload, retain);
        boolean sent = false;
        // heavy screen frames go to 1 broker, voice to up to 2 brokers, signalling to all of them
        int limit = topic.contains("/screen/") ? 1 : (topic.contains("/voice/") ? 2 : 99);
        int used = 0;
        for (Conn c : conns) {
            if (c.connected && used < limit) {
                try { c.sendRaw(pkt); sent = true; used++; } catch (Throwable e) { c.drop(); }
            }
        }
        // keep signalling messages (chat / friend requests / call invites) for up to 45 s while offline
        if (!sent && topic.contains("/inbox/")) {
            synchronized (outbox) {
                while (outbox.size() >= 60) outbox.pollFirst();
                outbox.addLast(new Object[]{pkt, System.currentTimeMillis()});
            }
        }
    }

    void release() {
        alive = false;
        for (Conn c : conns) c.drop();
    }

    private static byte[] buildPublish(String topic, byte[] payload, boolean retain) {
        byte[] tb = topic.getBytes(StandardCharsets.UTF_8);
        int rem = 2 + tb.length + payload.length;
        ByteArrayOutputStream b = new ByteArrayOutputStream(rem + 5);
        b.write(retain ? 0x31 : 0x30); // QoS 0 PUBLISH (+ retain bit)
        writeVarInt(b, rem);
        b.write((tb.length >> 8) & 0xFF);
        b.write(tb.length & 0xFF);
        b.write(tb, 0, tb.length);
        b.write(payload, 0, payload.length);
        return b.toByteArray();
    }

    private void flushOutbox(Conn c) {
        long now = System.currentTimeMillis();
        java.util.List<Object[]> items = new java.util.ArrayList<>();
        synchronized (outbox) {
            while (!outbox.isEmpty()) items.add(outbox.pollFirst());
        }
        for (Object[] it : items) {
            if (now - (Long) it[1] > 45_000L) continue;
            try { c.sendRaw((byte[]) it[0]); } catch (Throwable ignored) { }
        }
    }

    /** true when this exact packet was already delivered by another broker a moment ago */
    private boolean isDuplicate(String topic, byte[] pl, boolean retained) {
        long h = 1469598103934665603L;
        for (int i = 0; i < topic.length(); i++) h = (h ^ topic.charAt(i)) * 1099511628211L;
        h ^= pl.length * 0x9E3779B97F4A7C15L;
        int step = Math.max(1, pl.length / 96);
        for (int i = 0; i < pl.length; i += step) h = (h ^ (pl[i] & 0xFF)) * 1099511628211L;
        if (pl.length > 0) h = (h ^ (pl[pl.length - 1] & 0xFF)) * 1099511628211L;
        long now = System.currentTimeMillis();
        long win = retained ? 20_000L : 4_000L;
        synchronized (dedupHash) {
            for (int i = 0; i < dedupHash.length; i++) {
                if (dedupHash[i] == h && now - dedupAt[i] < win) return true;
            }
            dedupHash[dedupPos] = h;
            dedupAt[dedupPos] = now;
            dedupPos = (dedupPos + 1) % dedupHash.length;
        }
        return false;
    }

    private void pingLoop() {
        while (alive) {
            try { Thread.sleep(20_000); } catch (InterruptedException e) { break; }
            for (Conn c : conns) {
                if (c.connected) {
                    try { c.sendRaw(new byte[]{(byte) 0xC0, 0x00}); } catch (Throwable e) { c.drop(); }
                }
            }
        }
    }

    private final class Conn {
        final String host;
        final int port;
        final int index;
        volatile boolean connected = false;
        volatile Socket sock;
        volatile OutputStream out;
        private final Object writeLock = new Object();
        private int packetId = 1;

        Conn(String host, int port, int index) {
            this.host = host;
            this.port = port;
            this.index = index;
        }

        void runLoop() {
            android.os.Process.setThreadPriority(4);          // the menu goes first; no lower, calls come in here too
            int fails = 0;
            // stagger so the three connections don't all start in the same instant
            try { Thread.sleep(index * 400L + 250L); } catch (InterruptedException ignored) { }
            while (alive) {
                try {
                    Socket s = new Socket();
                    s.setTcpNoDelay(true);
                    s.setKeepAlive(true);
                    s.connect(new InetSocketAddress(host, port), 7000);
                    s.setSoTimeout(60_000);
                    sock = s;
                    out = s.getOutputStream();
                    DataInputStream in = new DataInputStream(new java.io.BufferedInputStream(s.getInputStream(), 64 << 10));      // thousands of small messages come right after the start

                    // CONNECT (MQTT 3.1.1, cleanSession=1, keepAlive=40s). Unique client id per broker connection.
                    String cidStr = clientId + "_" + index + "_" + Integer.toHexString(new Random().nextInt(0xFFFFF));
                    byte[] cid = cidStr.getBytes(StandardCharsets.UTF_8);
                    int rem = 10 + 2 + cid.length;
                    ByteArrayOutputStream pkt = new ByteArrayOutputStream(rem + 4);
                    pkt.write(0x10);
                    writeVarInt(pkt, rem);
                    pkt.write(new byte[]{0, 4, 'M', 'Q', 'T', 'T', 4, 2, 0, 40}, 0, 10);
                    pkt.write((cid.length >> 8) & 0xFF);
                    pkt.write(cid.length & 0xFF);
                    pkt.write(cid, 0, cid.length);
                    sendRaw(pkt.toByteArray());

                    int h1 = in.readUnsignedByte();
                    int len = readVarInt(in);
                    byte[] connAck = new byte[len];
                    in.readFully(connAck);
                    if ((h1 & 0xF0) != 0x20 || len < 2 || connAck[1] != 0) {
                        throw new java.io.IOException("connack refused");
                    }

                    connected = true;
                    fails = 0;
                    for (String sub : subscriptions) sendSubscribe(sub);
                    if (callback != null) {
                        try { callback.onConnected(); } catch (Throwable ignored) { }
                    }
                    flushOutbox(this);

                    while (alive && connected) {
                        int hdr = in.readUnsignedByte();
                        int rlen = readVarInt(in);
                        byte[] body = rlen > 0 ? new byte[rlen] : new byte[0];
                        if (rlen > 0) in.readFully(body);
                        int type = (hdr >> 4) & 0x0F;
                        if (type == 3 && rlen >= 2) { // PUBLISH
                            int tlen = ((body[0] & 0xFF) << 8) | (body[1] & 0xFF);
                            if (2 + tlen <= rlen) {
                                String topic = new String(body, 2, tlen, StandardCharsets.UTF_8);
                                int qos = (hdr >> 1) & 0x03;
                                int off = 2 + tlen + (qos > 0 ? 2 : 0);
                                if (off <= rlen) {
                                    byte[] pl = new byte[rlen - off];
                                    System.arraycopy(body, off, pl, 0, pl.length);
                                    boolean retained = (hdr & 0x01) != 0;
                                    if (callback != null && !isDuplicate(topic, pl, retained)) {
                                        try { callback.onMessage(topic, pl, retained); } catch (Throwable ignored) { }
                                    }
                                }
                            }
                        }
                    }
                } catch (Throwable ignored) {
                    fails++;
                } finally {
                    connected = false;
                    closeSocket();
                }
                if (alive) {
                    try { Thread.sleep(Math.min(15_000L, 1500L + fails * 1500L)); } catch (InterruptedException ignored) { break; }
                }
            }
        }

        void drop() {
            connected = false;
            closeSocket();
        }

        void sendSubscribe(String topic) {
            try {
                byte[] tb = topic.getBytes(StandardCharsets.UTF_8);
                int pid = nextPid();
                int rem = 2 + 2 + tb.length + 1;
                ByteArrayOutputStream b = new ByteArrayOutputStream(rem + 4);
                b.write(0x82);
                writeVarInt(b, rem);
                b.write((pid >> 8) & 0xFF); b.write(pid & 0xFF);
                b.write((tb.length >> 8) & 0xFF); b.write(tb.length & 0xFF);
                b.write(tb, 0, tb.length);
                b.write(0); // QoS 0
                sendRaw(b.toByteArray());
            } catch (Throwable ignored) { }
        }

        void sendUnsubscribe(String topic) {
            try {
                byte[] tb = topic.getBytes(StandardCharsets.UTF_8);
                int pid = nextPid();
                int rem = 2 + 2 + tb.length;
                ByteArrayOutputStream b = new ByteArrayOutputStream(rem + 4);
                b.write(0xA2);
                writeVarInt(b, rem);
                b.write((pid >> 8) & 0xFF); b.write(pid & 0xFF);
                b.write((tb.length >> 8) & 0xFF); b.write(tb.length & 0xFF);
                b.write(tb, 0, tb.length);
                sendRaw(b.toByteArray());
            } catch (Throwable ignored) { }
        }

        private synchronized int nextPid() {
            packetId = (packetId % 65530) + 1;
            return packetId;
        }

        void sendRaw(byte[] data) throws Exception {
            synchronized (writeLock) {
                OutputStream os = out;
                if (os != null) { os.write(data); os.flush(); }
            }
        }

        void closeSocket() {
            Socket s = sock;
            sock = null;
            out = null;
            if (s != null) try { s.close(); } catch (Throwable ignored) { }
        }
    }

    private static void writeVarInt(ByteArrayOutputStream out, int val) {
        do {
            int enc = val % 128;
            val /= 128;
            if (val > 0) enc |= 0x80;
            out.write(enc);
        } while (val > 0);
    }

    private static int readVarInt(DataInputStream in) throws Exception {
        int mult = 1, val = 0, b;
        do {
            b = in.readUnsignedByte();
            val += (b & 0x7F) * mult;
            mult *= 128;
        } while ((b & 0x80) != 0);
        return val;
    }
}
