package com.stormwiwormpi.metulas;

import android.content.Context;
import android.content.res.AssetFileDescriptor;
import android.media.AudioAttributes;
import android.media.AudioFormat;
import android.media.AudioTrack;
import android.media.MediaCodec;
import android.media.MediaExtractor;
import android.media.MediaFormat;
import android.util.Log;

import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.ShortBuffer;

/**
 * Plays a home environment's background loop (the _BACKGROUND_LOOP.ogg from its APK). The v44 loops are
 * first-order ambisonics (AmbiX: W, Y, Z, X); they are turned into stereo with two virtual cardioid
 * microphones that follow the head's yaw, so the room's sound stays put when you turn.
 */
final class Ambient implements Runnable {
    private final Context ctx;
    private final Thread thread;
    private volatile String want;        // asset path, or null for silence
    private volatile boolean alive = true;
    volatile float yaw;                  // head yaw (radians, counter-clockwise from the environment's front)
    volatile float volume = 0.7f;
    volatile boolean mono;
    volatile float balance = 0f;         // -1 left .. 0 center .. +1 right (Accessibility > Hearing > Audio Balance)

    private MediaExtractor ex;
    private MediaCodec codec;
    private AudioTrack track;
    private String cur;
    private int channels = 2, rate = 48000;
    private float gain;
    private short[] out = new short[0];

    Ambient(Context ctx) {
        this.ctx = ctx;
        thread = new Thread(this, "metulas-ambient");
        thread.start();
    }

    /** Cheap; called every frame. */
    void set(String asset) { want = asset; }

    void release() {
        alive = false;
        thread.interrupt();
    }

    @Override public void run() {
        while (alive) {
            try {
                String w = want;
                boolean match = w != null && w.equals(cur);
                if (codec == null) {
                    if (w == null) { Thread.sleep(120); continue; }
                    open(w);
                    if (codec == null) Thread.sleep(500);
                    continue;   // decide again with the track open
                }
                if (!match && gain <= 0.001f) { close(); continue; }   // faded out: switch track
                pump(match ? volume : 0f);
            } catch (InterruptedException e) {
                break;
            } catch (Exception e) {
                Log.w("Metulas", "environment sound", e);
                close();
                try { Thread.sleep(1000); } catch (InterruptedException ie) { break; }
            }
        }
        close();
    }

    private void open(String asset) throws Exception {
        cur = asset;
        gain = 0;
        if (asset.startsWith("/")) {   // an imported environment's ambient.ogg (files/envs/<id>/)
            ex = new MediaExtractor();
            ex.setDataSource(asset);
        } else {
            ex = new MediaExtractor();
            ex.setDataSource(AssetVault.createMediaDataSource(ctx, asset));
        }
        int ti = -1;
        for (int i = 0; i < ex.getTrackCount(); i++) {
            String mime = ex.getTrackFormat(i).getString(MediaFormat.KEY_MIME);
            if (mime != null && mime.startsWith("audio/")) { ti = i; break; }
        }
        if (ti < 0) { close(); return; }
        ex.selectTrack(ti);
        MediaFormat f = ex.getTrackFormat(ti);
        channels = f.getInteger(MediaFormat.KEY_CHANNEL_COUNT);
        rate = f.getInteger(MediaFormat.KEY_SAMPLE_RATE);
        codec = MediaCodec.createDecoderByType(f.getString(MediaFormat.KEY_MIME));
        codec.configure(f, null, null, 0);
        codec.start();
        int min = AudioTrack.getMinBufferSize(rate, AudioFormat.CHANNEL_OUT_STEREO, AudioFormat.ENCODING_PCM_16BIT);
        if (min <= 0) { close(); return; }
        track = new AudioTrack.Builder()
                .setAudioAttributes(new AudioAttributes.Builder().setUsage(AudioAttributes.USAGE_MEDIA)
                        .setContentType(AudioAttributes.CONTENT_TYPE_MUSIC).build())
                .setAudioFormat(new AudioFormat.Builder().setSampleRate(rate).setEncoding(AudioFormat.ENCODING_PCM_16BIT)
                        .setChannelMask(AudioFormat.CHANNEL_OUT_STEREO).build())
                .setBufferSizeInBytes(Math.max(min * 2, 16384))
                .setTransferMode(AudioTrack.MODE_STREAM)
                .build();
        if (track.getState() != AudioTrack.STATE_INITIALIZED) { close(); return; }
        track.play();
    }

    private void close() {
        try { if (track != null) { track.pause(); track.flush(); track.release(); } } catch (Exception ignored) { }
        try { if (codec != null) { codec.stop(); codec.release(); } } catch (Exception ignored) { }
        try { if (ex != null) ex.release(); } catch (Exception ignored) { }
        track = null; codec = null; ex = null; cur = null; gain = 0;
    }

    /** Feeds the decoder (looping at the end) and writes one decoded buffer, ramping the gain to {@code target}. */
    private void pump(float target) {
        int ii = codec.dequeueInputBuffer(4000);
        if (ii >= 0) {
            ByteBuffer in = codec.getInputBuffer(ii);
            int n = ex.readSampleData(in, 0);
            if (n < 0) {   // loop
                ex.seekTo(0, MediaExtractor.SEEK_TO_CLOSEST_SYNC);
                n = ex.readSampleData(in, 0);
            }
            if (n < 0) codec.queueInputBuffer(ii, 0, 0, 0, 0);
            else { codec.queueInputBuffer(ii, 0, n, ex.getSampleTime(), 0); ex.advance(); }
        }
        MediaCodec.BufferInfo bi = new MediaCodec.BufferInfo();
        int oi = codec.dequeueOutputBuffer(bi, 4000);
        if (oi == MediaCodec.INFO_OUTPUT_FORMAT_CHANGED) {
            channels = codec.getOutputFormat().getInteger(MediaFormat.KEY_CHANNEL_COUNT);
            return;
        }
        if (oi < 0) return;
        ShortBuffer pcm = codec.getOutputBuffer(oi).order(ByteOrder.nativeOrder()).asShortBuffer();
        int ch = Math.max(1, channels), frames = (bi.size / 2) / ch;
        if (out.length < frames * 2) out = new short[frames * 2];
        float y = yaw;
        // AmbiX: azimuth counter-clockwise from the front; ears at +-90 degrees from where the head points
        float cl = (float) Math.cos(y + Math.PI / 2), sl = (float) Math.sin(y + Math.PI / 2);
        float cr = (float) Math.cos(y - Math.PI / 2), sr = (float) Math.sin(y - Math.PI / 2);
        float d = 1f / (0.25f * rate);   // linear fade: 0.25 s from silent to full
        for (int f = 0, o = pcm.position(); f < frames; f++, o += ch) {
            gain += Math.max(-d, Math.min(d, target - gain));
            float l, r;
            if (ch >= 4) {
                float w = pcm.get(o), yy = pcm.get(o + 1), xx = pcm.get(o + 3);
                l = 0.5f * (w + xx * cl + yy * sl);
                r = 0.5f * (w + xx * cr + yy * sr);
            } else if (ch >= 2) {
                l = pcm.get(o);
                r = pcm.get(o + 1);
            } else {
                l = r = pcm.get(o);
            }
            if (mono) l = r = (l + r) * 0.5f;
            float bal = balance;
            if (bal < -0.01f) r *= (1f + bal);
            else if (bal > 0.01f) l *= (1f - bal);
            out[f * 2] = clip(l * gain);
            out[f * 2 + 1] = clip(r * gain);
        }
        codec.releaseOutputBuffer(oi, false);
        if (frames > 0 && track != null) {
            int wr = track.write(out, 0, frames * 2);
            if (wr < 0) close();
        }
    }

    private static short clip(float v) { return (short) Math.max(-32768, Math.min(32767, v)); }
}
