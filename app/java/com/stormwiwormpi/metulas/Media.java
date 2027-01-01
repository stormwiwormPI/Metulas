package com.stormwiwormpi.metulas;

import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.graphics.PixelFormat;
import android.media.Image;
import android.media.ImageReader;
import android.media.MediaMetadataRetriever;
import android.media.MediaPlayer;
import android.media.ThumbnailUtils;
import android.os.Environment;
import android.os.Handler;
import android.os.HandlerThread;
import android.util.Size;

import java.io.File;
import java.nio.ByteBuffer;
import java.util.ArrayList;
import java.util.Collections;
import java.util.List;

/** Photos and videos for the in-port Files / Sharing gallery, from the headset's capture folders. */
final class Media {
    static final class Item {
        File file;
        boolean video;
        long date, durationMs;
        Bitmap thumb;
    }

    private final Runnable onChanged;
    volatile List<Item> items = Collections.emptyList();
    volatile boolean loading;

    Media(Runnable onChanged) { this.onChanged = onChanged; }

    static File[] folders() {
        File sd = Environment.getExternalStorageDirectory();
        return new File[]{new File(sd, "Oculus/Screenshots"), new File(sd, "Oculus/VideoShots"),
                new File(sd, "Pictures/Oculus"), new File(sd, "Movies/Oculus")};
    }

    void refresh() {
        if (loading) return;
        loading = true;
        new Thread(() -> {
            ArrayList<Item> out = new ArrayList<>();
            for (File dir : folders()) {
                File[] fs = dir.listFiles();
                if (fs == null) continue;
                for (File f : fs) {
                    String n = f.getName().toLowerCase();
                    boolean img = n.endsWith(".jpg") || n.endsWith(".jpeg") || n.endsWith(".png");
                    boolean vid = n.endsWith(".mp4");
                    if (!img && !vid) continue;
                    Item it = new Item();
                    it.file = f;
                    it.video = vid;
                    it.date = f.lastModified();
                    out.add(it);
                }
            }
            Collections.sort(out, (a, b) -> Long.compare(b.date, a.date));
            for (Item it : out) reuseThumb(it);
            items = out;
            loading = false;
            onChanged.run();
            for (Item it : out) {
                if (it.thumb != null) continue;
                try {
                    if (it.video) {
                        it.thumb = ThumbnailUtils.createVideoThumbnail(it.file, new Size(360, 360), null);
                        MediaMetadataRetriever r = new MediaMetadataRetriever();
                        r.setDataSource(it.file.getPath());
                        String d = r.extractMetadata(MediaMetadataRetriever.METADATA_KEY_DURATION);
                        it.durationMs = d == null ? 0 : Long.parseLong(d);
                        r.release();
                    } else it.thumb = ThumbnailUtils.createImageThumbnail(it.file, new Size(360, 360), null);
                } catch (Exception ignored) {
                }
                onChanged.run();
            }
        }, "v44-media").start();
    }

    private void reuseThumb(Item it) {
        for (Item o : items) if (o.file.equals(it.file)) { it.thumb = o.thumb; it.durationMs = o.durationMs; return; }
    }

    static Bitmap loadFull(File f, int maxSide) {
        BitmapFactory.Options o = new BitmapFactory.Options();
        o.inJustDecodeBounds = true;
        BitmapFactory.decodeFile(f.getPath(), o);
        int s = 1;
        while (Math.max(o.outWidth, o.outHeight) / s > maxSide) s *= 2;
        o = new BitmapFactory.Options();
        o.inSampleSize = s;
        return BitmapFactory.decodeFile(f.getPath(), o);
    }

    /** Plays a video through a private virtual display (hardware decoding, sound, any format the headset plays). */
    static final class Player {
        static final int W = 1280, H = 720;
        private final Offscreen view;
        private android.media.MediaPlayer mp;   // UI thread
        volatile boolean playing, failed, prepared;
        volatile int durationMs;

        Player(android.app.Activity act, File f, Runnable onFrame) {
            view = new Offscreen(act, W, H, onFrame);
            view.show(ctx -> {
                android.widget.FrameLayout fl = new android.widget.FrameLayout(ctx);
                fl.setBackgroundColor(0xFF000000);
                android.view.SurfaceView sv = new android.view.SurfaceView(ctx);
                fl.addView(sv, new android.widget.FrameLayout.LayoutParams(W, H, android.view.Gravity.CENTER));
                sv.getHolder().addCallback(new android.view.SurfaceHolder.Callback() {
                    @Override public void surfaceCreated(android.view.SurfaceHolder hld) {
                        try {
                            mp = new android.media.MediaPlayer();
                            mp.setDataSource(f.getPath());
                            mp.setDisplay(hld);
                            mp.setOnVideoSizeChangedListener((m, vw, vh) -> {
                                if (vw <= 0 || vh <= 0) return;
                                float sc = Math.min(W / (float) vw, H / (float) vh);
                                sv.setLayoutParams(new android.widget.FrameLayout.LayoutParams(Math.round(vw * sc), Math.round(vh * sc), android.view.Gravity.CENTER));
                            });
                            mp.setOnPreparedListener(m -> { durationMs = m.getDuration(); prepared = true; m.start(); playing = true; onFrame.run(); });
                            mp.setOnCompletionListener(m -> { playing = false; onFrame.run(); });
                            mp.setOnErrorListener((m, x, y) -> { failed = true; onFrame.run(); return true; });
                            mp.prepareAsync();
                        } catch (Exception e) {
                            failed = true;
                            onFrame.run();
                        }
                    }
                    @Override public void surfaceChanged(android.view.SurfaceHolder hld, int fmt, int w, int h) { }
                    @Override public void surfaceDestroyed(android.view.SurfaceHolder hld) { }
                });
                return fl;
            });
        }

        Bitmap acquire() { return view.acquire(); }

        void releaseFrame(Bitmap b) { view.release(b); }

        void toggle() {
            view.runOnUi(() -> {
                if (mp == null || !prepared) return;
                if (mp.isPlaying()) { mp.pause(); playing = false; } else { mp.start(); playing = true; }
            });
        }

        void seek(float frac) {
            view.runOnUi(() -> { if (mp != null && prepared) mp.seekTo((int) (Math.max(0, Math.min(1, frac)) * durationMs)); });
        }

        float progress() {
            try { return mp == null || durationMs <= 0 ? 0 : mp.getCurrentPosition() / (float) durationMs; }
            catch (Exception e) { return 0; }
        }

        void setSpatialPos(float x, float y, float z, boolean mono) {
            float l, r;
            if (mono) {
                l = r = 1f;
            } else {
                float horiz = (float) Math.hypot(x, z);
                float pan = horiz > 0.05f ? Math.max(-1f, Math.min(1f, x / horiz)) : 0f;
                float rear = z > 0 ? Math.max(0.68f, 1f - 0.25f * (z / Math.max(0.1f, horiz))) : 1f;
                double ang = (pan + 1.0) * (Math.PI * 0.25);
                l = (float) Math.cos(ang) * rear;
                r = (float) Math.sin(ang) * rear;
            }
            final float fl = l, fr = r;
            view.runOnUi(() -> {
                try { if (mp != null && prepared) mp.setVolume(fl, fr); } catch (Throwable ignored) { }
            });
        }

        void release() {
            view.runOnUi(() -> { try { if (mp != null) mp.release(); } catch (Exception ignored) { } mp = null; });
            view.release();
        }
    }
}
