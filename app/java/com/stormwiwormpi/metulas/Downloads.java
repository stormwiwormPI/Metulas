package com.stormwiwormpi.metulas;

import android.graphics.Bitmap;
import android.os.SystemClock;

import java.io.File;
import java.io.IOException;
import java.io.InputStream;
import java.io.RandomAccessFile;
import java.net.HttpURLConnection;
import java.util.ArrayList;
import java.util.List;
import java.util.concurrent.CopyOnWriteArrayList;

/**
 * Everything Metulas fetches from the net (Store, Browser, its own update) in one list, with pause, resume, cancel and,
 * in the SteamVR version, Steam's queue: one download at a time, the others wait for their turn.
 */
final class Downloads {
    /** The user took it off the list. */
    static final class Cancelled extends IOException { Cancelled() { super("Cancelled"); } }

    /** Opens the file again from this byte on, after a pause or a lost connection. */
    interface Opener { HttpURLConnection open(long from) throws Exception; }

    static final class Job {
        final int id;
        final String key;
        final long startedAt = System.currentTimeMillis();
        volatile String name, pkg;
        volatile Bitmap art;
        volatile File file;
        volatile long got, total = -1, rate, peak, doneAt;
        volatile boolean paused, cancelled, done;
        volatile String error;
        /** Starts it again after an error. */
        volatile Runnable retry;
        /** What "open" means once it is here: install the app, show the file. */
        volatile Runnable open;
        private volatile HttpURLConnection conn;
        private long sampledGot;

        Job(String key, String name) { this.key = key; this.name = name; this.id = SteamLink.idOf("download." + key); }

        boolean over() { return done || cancelled || error != null; }
        int percent() { return total > 0 ? (int) Math.min(100, got * 100 / total) : done ? 100 : 0; }
    }

    /** In the order of the queue. */
    static final CopyOnWriteArrayList<Job> jobs = new CopyOnWriteArrayList<>();
    static volatile boolean oneByOne, stopped;
    private static volatile Runnable onChange;

    private Downloads() { }

    static void listen(Runnable r) { onChange = r; }
    static void changed() { Runnable r = onChange; if (r != null) r.run(); }

    /** The same file a second time takes the place of the first. */
    static Job add(String key, String name) {
        Job j = new Job(key, name);
        for (Job o : jobs) if (o.key.equals(key)) { if (!o.over()) cancel(o); jobs.remove(o); }
        jobs.add(j);
        changed();
        return j;
    }

    static Job find(int id) { for (Job j : jobs) if (j.id == id) return j; return null; }

    /** The one that is being fetched now, or would be if the queue were not stopped. */
    static Job first() { for (Job j : jobs) if (!j.over() && !j.paused) return j; return null; }

    private static boolean turn(Job j) { return !j.paused && (!oneByOne || !stopped && first() == j); }

    static void pause(Job j, boolean on) { j.paused = on; j.rate = 0; changed(); }

    /** Now, before all others. */
    static void top(Job j) {
        if (j.error != null) { Runnable r = j.retry; if (r != null) { jobs.remove(j); r.run(); } return; }
        stopped = false;
        j.paused = false;
        move(j, 0);
    }

    static synchronized void move(Job j, int to) {
        if (!jobs.remove(j)) return;
        int at = 0, n = 0;                                      // places count only those still in the queue
        for (; at < jobs.size() && n < to; at++) { Job o = jobs.get(at); if (!o.over() && !o.paused) n++; }
        jobs.add(Math.min(at, jobs.size()), j);
        changed();
    }

    static void cancel(Job j) {
        j.cancelled = true;
        jobs.remove(j);
        final HttpURLConnection c = j.conn;
        if (c != null) new Thread(() -> { try { c.disconnect(); } catch (Throwable ignored) { } }, "metulas-dl-stop").start();
        changed();
    }

    static void fail(Job j, String why) { if (j.cancelled) return; j.error = why; j.rate = 0; changed(); }

    static void finish(Job j, File f) {
        j.file = f;
        if (f != null) j.got = j.total = f.length();
        j.done = true;
        j.rate = 0;
        j.doneAt = System.currentTimeMillis();
        changed();
    }

    /** Blocks until this one may go on. */
    private static void await(Job j) throws Cancelled {
        while (true) {
            if (j.cancelled) throw new Cancelled();
            if (turn(j)) return;
            SystemClock.sleep(120);
        }
    }

    /** Fetches a file; c is a connection that is open already, or null. tick runs now and then while it moves. */
    static void load(Job j, HttpURLConnection c, Opener again, File out, Runnable tick) throws Exception {
        long at = 0, told = 0;
        int fails = 0;
        byte[] buf = new byte[65536];
        try (RandomAccessFile f = new RandomAccessFile(out, "rw")) {
            f.setLength(0);
            while (true) {
                if (c != null && !turn(j)) { c.disconnect(); c = null; }        // nobody keeps a connection open while waiting
                await(j);
                IOException lost = null;
                try {
                    if (c == null) c = again.open(at);
                    if (c == null) throw new IOException("Couldn't reach the server");
                    j.conn = c;
                    int code = c.getResponseCode();
                    if (code < 200 || code >= 300) throw new IOException("HTTP " + code);
                    if (at > 0 && code != 206) { at = 0; f.setLength(0); }      // this server only sends whole files
                    long len = c.getContentLengthLong();
                    if (len > 0) j.total = at + len;
                    f.seek(at);
                    InputStream in = c.getInputStream();
                    int r;
                    boolean end = false;
                    while (turn(j) && !j.cancelled) {
                        r = in.read(buf);
                        if (r < 0) { end = true; break; }
                        f.write(buf, 0, r);
                        at += r;
                        j.got = at;
                        fails = 0;
                        long now = SystemClock.uptimeMillis();
                        if (now - told > 150) { told = now; if (tick != null) tick.run(); }
                    }
                    if (end) {
                        if (j.total <= 0 || at >= j.total) { j.total = at; return; }
                        lost = new IOException("The connection was lost");
                    }
                } catch (IOException e) { lost = e; }
                finally { j.conn = null; if (c != null) c.disconnect(); c = null; }
                if (j.cancelled) throw new Cancelled();
                if (lost != null) {
                    if (++fails > 4) throw lost;
                    SystemClock.sleep(700L * fails);
                }
            }
        } finally { if (j.cancelled) out.delete(); }
    }

    // ------------------------------------------------------------------ speed, one value per second

    static final class Sample { final int id; final long at, rate; Sample(int id, long at, long rate) { this.id = id; this.at = at; this.rate = rate; } }
    private static final ArrayList<Sample> samples = new ArrayList<>();
    private static long sampledAt;

    static synchronized List<Sample> history() { return new ArrayList<>(samples); }

    /** Call it often; it takes a value once per second while something is on its way. */
    static synchronized boolean sample() {
        long now = SystemClock.uptimeMillis();
        if (now - sampledAt < 1000) return false;
        long dt = Math.max(1, Math.min(5000, now - sampledAt));
        sampledAt = now;
        boolean busy = false;
        for (Job j : jobs) {
            long d = Math.max(0, j.got - j.sampledGot);
            j.sampledGot = j.got;
            if (j.over()) continue;
            j.rate = d * 1000 / dt;
            j.peak = Math.max(j.peak, j.rate);
            if (d == 0 && !turn(j)) continue;
            busy = true;
            samples.add(new Sample(j.id, System.currentTimeMillis() / 1000, j.rate));
        }
        while (samples.size() > 240) samples.remove(0);
        return busy;
    }
}
