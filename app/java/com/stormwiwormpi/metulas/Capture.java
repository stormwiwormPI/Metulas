package com.stormwiwormpi.metulas;

import android.app.Activity;
import android.content.ContentResolver;
import android.content.ContentValues;
import android.content.pm.PackageManager;
import android.graphics.Bitmap;
import android.graphics.Matrix;
import android.media.AudioFormat;
import android.media.AudioRecord;
import android.media.MediaCodec;
import android.media.MediaCodecInfo;
import android.media.MediaFormat;
import android.media.MediaMuxer;
import android.media.MediaRecorder;
import android.media.MediaScannerConnection;
import android.net.Uri;
import android.os.Environment;
import android.os.ParcelFileDescriptor;
import android.provider.MediaStore;
import android.view.Surface;

import java.io.File;
import java.io.FileOutputStream;
import java.io.OutputStream;
import java.nio.ByteBuffer;
import java.text.SimpleDateFormat;
import java.util.Date;
import java.util.Locale;

/**
 * Share: photos and videos of the shell's own view (the left eye image), saved where the headset's
 * system captures go (/sdcard/Oculus/Screenshots, /sdcard/Oculus/VideoShots) with the system's
 * naming, so the headset's Files app and phone sync pick them up. Needs "All files access"
 * (MANAGE_EXTERNAL_STORAGE); without it they go to Pictures/ and Movies/ through MediaStore.
 */
final class Capture {
    interface Listener { void onCaptured(String message, boolean ok); }

    private final Activity act;
    private final Listener listener;
    private MediaCodec codec, audioCodec;
    private AudioRecord audioRec;
    private MediaMuxer muxer;
    private final Object muxLock = new Object();
    private volatile boolean muxStarted = false;
    private int videoTrack = -1, audioTrack = -1;
    private boolean wantAudio = false;
    private ParcelFileDescriptor videoFd;
    private Uri videoUri;
    private File videoFile;
    private Thread drain, audioThread;
    private volatile boolean stopping;
    private volatile long stopAt;
    volatile boolean recording;
    volatile boolean shimRecording;
    volatile long recordStart;
    private Surface shimSurface;
    private Bitmap shimBmp;
    private byte[] shimRgbaCopy;
    private final java.util.concurrent.ExecutorService shimExec = java.util.concurrent.Executors.newSingleThreadExecutor();
    private final java.util.concurrent.atomic.AtomicBoolean shimBusy = new java.util.concurrent.atomic.AtomicBoolean();
    private final android.graphics.Paint shimPaint = new android.graphics.Paint(android.graphics.Paint.FILTER_BITMAP_FLAG);

    Capture(Activity act, Listener listener) { this.act = act; this.listener = listener; }

    private android.content.SharedPreferences prefs() { return act.getSharedPreferences("v40shell", android.content.Context.MODE_PRIVATE); }

    /** Width / height of photos and videos (Settings › Camera › Aspect Ratio). */
    private float aspect() {
        switch (prefs().getInt("cap_aspect", 0)) {
            case 1: return 1f;
            case 2: return 1080f / 1920f;
            default: return 1920f / 1080f;
        }
    }

    static boolean canWriteSystemFolders() {
        try { return Environment.isExternalStorageManager(); } catch (Throwable t) { return false; }
    }

    /** The game that the menu is connected to. */
    String game() { final String g = OverlayBridgeServer.activePackage(); return g == null || g.isEmpty() ? act.getPackageName() : g; }
    private String stamp() { return new SimpleDateFormat("yyyyMMdd-HHmmss", Locale.US).format(new Date()); }

    // ---------------------------------------------------------------- photo
    void savePhoto(byte[] rgba, int w, int h) { savePhoto(rgba, w, h, act.getPackageName()); }
    /** Named after the app in the picture, as the headset itself does: the media pages read the game's name from it. */
    void savePhoto(byte[] rgba, int w, int h, String of) {
        new Thread(() -> {
            try {
                Bitmap full = Bitmap.createBitmap(w, h, Bitmap.Config.ARGB_8888);
                full.copyPixelsFromBuffer(ByteBuffer.wrap(rgba));
                float want = aspect();
                int cw = w, ch = h;
                if (w / (float) h > want) cw = Math.round(h * want); else ch = Math.round(w / want);
                Matrix flip = new Matrix();
                flip.preScale(1, -1);
                Bitmap sq = Bitmap.createBitmap(full, (w - cw) / 2, (h - ch) / 2, cw, ch, flip, false);
                String name = of + "-" + stamp() + ".jpg";
                String where;
                if (canWriteSystemFolders()) {
                    File dir = new File(Environment.getExternalStorageDirectory(), "Oculus/Screenshots");
                    dir.mkdirs();
                    File f = new File(dir, name);
                    try (OutputStream o = new FileOutputStream(f)) { sq.compress(Bitmap.CompressFormat.JPEG, 92, o); }
                    MediaScannerConnection.scanFile(act, new String[]{f.getPath()}, new String[]{"image/jpeg"}, null);
                    where = "Oculus/Screenshots";
                } else {
                    ContentValues v = new ContentValues();
                    v.put(MediaStore.Images.Media.DISPLAY_NAME, name);
                    v.put(MediaStore.Images.Media.MIME_TYPE, "image/jpeg");
                    v.put(MediaStore.Images.Media.RELATIVE_PATH, "Pictures/Oculus");
                    Uri uri = act.getContentResolver().insert(MediaStore.Images.Media.EXTERNAL_CONTENT_URI, v);
                    try (OutputStream o = act.getContentResolver().openOutputStream(uri)) { sq.compress(Bitmap.CompressFormat.JPEG, 92, o); }
                    where = "Pictures/Oculus";
                }
                listener.onCaptured("Photo saved to " + where, true);
            } catch (Exception e) {
                listener.onCaptured("The photo couldn't be saved.", false);
            }
        }, "v44-photo").start();
    }

    // ---------------------------------------------------------------- video (H.264 + optional v57 default AAC mic audio)
    /** Called by the renderer: creates the encoder and returns its input surface. */
    synchronized Surface startVideo() { return startVideo(act.getPackageName()); }
    private synchronized Surface startVideo(String of) {
        try {
            String name = of + "-" + stamp() + ".mp4";
            if (canWriteSystemFolders()) {
                File dir = new File(Environment.getExternalStorageDirectory(), "Oculus/VideoShots");
                dir.mkdirs();
                videoFile = new File(dir, name);
                muxer = new MediaMuxer(videoFile.getPath(), MediaMuxer.OutputFormat.MUXER_OUTPUT_MPEG_4);
            } else {
                ContentValues v = new ContentValues();
                v.put(MediaStore.Video.Media.DISPLAY_NAME, name);
                v.put(MediaStore.Video.Media.MIME_TYPE, "video/mp4");
                v.put(MediaStore.Video.Media.RELATIVE_PATH, "Movies/Oculus");
                v.put(MediaStore.Video.Media.IS_PENDING, 1);
                ContentResolver cr = act.getContentResolver();
                videoUri = cr.insert(MediaStore.Video.Media.EXTERNAL_CONTENT_URI, v);
                videoFd = cr.openFileDescriptor(videoUri, "rw");
                muxer = new MediaMuxer(videoFd.getFileDescriptor(), MediaMuxer.OutputFormat.MUXER_OUTPUT_MPEG_4);
            }
            int[][] sizes = {{1920, 1080}, {1024, 1024}, {1080, 1920}};
            int[] sz = sizes[Math.max(0, Math.min(2, prefs().getInt("cap_aspect", 0)))];
            int mbps = new int[]{5, 10, 15, 20}[Math.max(0, Math.min(3, prefs().getInt("cap_bitrate", 1)))];
            MediaFormat f = MediaFormat.createVideoFormat(MediaFormat.MIMETYPE_VIDEO_AVC, sz[0], sz[1]);
            f.setInteger(MediaFormat.KEY_COLOR_FORMAT, MediaCodecInfo.CodecCapabilities.COLOR_FormatSurface);
            f.setInteger(MediaFormat.KEY_BIT_RATE, mbps * 1_000_000);
            f.setInteger(MediaFormat.KEY_FRAME_RATE, prefs().getInt("cap_fps", 1) == 0 ? 24 : 36);
            f.setInteger(MediaFormat.KEY_I_FRAME_INTERVAL, 1);
            codec = MediaCodec.createEncoderByType(MediaFormat.MIMETYPE_VIDEO_AVC);
            codec.configure(f, null, null, MediaCodec.CONFIGURE_FLAG_ENCODE);
            Surface s = codec.createInputSurface();
            codec.start();
            stopping = false;
            muxStarted = false;
            videoTrack = -1;
            audioTrack = -1;
            wantAudio = false;
            if (prefs().getBoolean("cap_mic_audio", true)
                    && act.checkSelfPermission(android.Manifest.permission.RECORD_AUDIO) == PackageManager.PERMISSION_GRANTED) {
                try {
                    int sr = 48000;
                    int minBuf = AudioRecord.getMinBufferSize(sr, AudioFormat.CHANNEL_IN_MONO, AudioFormat.ENCODING_PCM_16BIT);
                    AudioRecord ar = new AudioRecord(MediaRecorder.AudioSource.MIC, sr,
                            AudioFormat.CHANNEL_IN_MONO, AudioFormat.ENCODING_PCM_16BIT, Math.max(minBuf * 2, 8192));
                    if (ar.getState() == AudioRecord.STATE_INITIALIZED) {
                        MediaFormat af = MediaFormat.createAudioFormat(MediaFormat.MIMETYPE_AUDIO_AAC, sr, 1);
                        af.setInteger(MediaFormat.KEY_AAC_PROFILE, MediaCodecInfo.CodecProfileLevel.AACObjectLC);
                        af.setInteger(MediaFormat.KEY_BIT_RATE, 128_000);
                        af.setInteger(MediaFormat.KEY_MAX_INPUT_SIZE, 16384);
                        MediaCodec ac = MediaCodec.createEncoderByType(MediaFormat.MIMETYPE_AUDIO_AAC);
                        ac.configure(af, null, null, MediaCodec.CONFIGURE_FLAG_ENCODE);
                        ac.start();
                        ar.startRecording();
                        audioRec = ar;
                        audioCodec = ac;
                        wantAudio = true;
                    } else {
                        ar.release();
                    }
                } catch (Throwable ignored) {
                    if (audioRec != null) { try { audioRec.release(); } catch (Throwable ignore2) { } audioRec = null; }
                    if (audioCodec != null) { try { audioCodec.release(); } catch (Throwable ignore2) { } audioCodec = null; }
                    wantAudio = false;
                }
            }
            recordStart = System.currentTimeMillis();
            drain = new Thread(this::drainLoop, "v44-video");
            drain.start();
            if (wantAudio) {
                audioThread = new Thread(this::audioLoop, "v57-audio");
                audioThread.start();
            }
            return s;
        } catch (Exception e) {
            cleanup(false);
            recording = false;
            listener.onCaptured("Recording couldn't start.", false);
            return null;
        }
    }

    private void maybeStartMuxerLocked() {
        if (muxStarted || muxer == null) return;
        if (videoTrack >= 0 && (!wantAudio || audioTrack >= 0)) {
            muxer.start();
            muxStarted = true;
        }
    }

    private void audioLoop() {
        final MediaCodec ac = audioCodec;
        final AudioRecord ar = audioRec;
        if (ac == null || ar == null) return;
        byte[] pcm = new byte[4096];
        MediaCodec.BufferInfo aInfo = new MediaCodec.BufferInfo();
        long startUs = System.nanoTime() / 1000L;
        while (!stopping) {
            try {
                int r = ar.read(pcm, 0, pcm.length);
                if (r > 0) {
                    int inIdx = ac.dequeueInputBuffer(10_000);
                    if (inIdx >= 0) {
                        ByteBuffer ib = ac.getInputBuffer(inIdx);
                        if (ib != null) {
                            ib.clear();
                            int n = Math.min(r, ib.remaining());
                            ib.put(pcm, 0, n);
                            long pts = Math.max(0L, System.nanoTime() / 1000L - startUs);
                            ac.queueInputBuffer(inIdx, 0, n, pts, 0);
                        }
                    }
                }
                while (true) {
                    int outIdx = ac.dequeueOutputBuffer(aInfo, 0);
                    if (outIdx == MediaCodec.INFO_OUTPUT_FORMAT_CHANGED) {
                        synchronized (muxLock) {
                            if (muxer != null && audioTrack < 0 && !muxStarted) {
                                audioTrack = muxer.addTrack(ac.getOutputFormat());
                                maybeStartMuxerLocked();
                            }
                        }
                    } else if (outIdx >= 0) {
                        ByteBuffer ob = ac.getOutputBuffer(outIdx);
                        if (ob != null && (aInfo.flags & MediaCodec.BUFFER_FLAG_CODEC_CONFIG) == 0 && aInfo.size > 0) {
                            synchronized (muxLock) {
                                if (muxStarted && audioTrack >= 0 && muxer != null) {
                                    ob.position(aInfo.offset);
                                    ob.limit(aInfo.offset + aInfo.size);
                                    muxer.writeSampleData(audioTrack, ob, aInfo);
                                }
                            }
                        }
                        ac.releaseOutputBuffer(outIdx, false);
                    } else {
                        break;
                    }
                }
            } catch (Throwable e) {
                break;
            }
        }
        try { ar.stop(); } catch (Throwable ignored) { }
    }

    private void drainLoop() {
        MediaCodec.BufferInfo info = new MediaCodec.BufferInfo();
        long fmtSeenAt = 0L;
        while (true) {
            int idx;
            try { idx = codec.dequeueOutputBuffer(info, 20_000); } catch (Exception e) { break; }
            if (idx == MediaCodec.INFO_OUTPUT_FORMAT_CHANGED) {
                synchronized (muxLock) {
                    if (muxer != null && videoTrack < 0) {
                        videoTrack = muxer.addTrack(codec.getOutputFormat());
                        fmtSeenAt = System.currentTimeMillis();
                        maybeStartMuxerLocked();
                    }
                }
            } else if (idx >= 0) {
                synchronized (muxLock) {
                    if (!muxStarted && videoTrack >= 0 && wantAudio && System.currentTimeMillis() - fmtSeenAt > 450L) {
                        wantAudio = false;
                        maybeStartMuxerLocked();
                    }
                    ByteBuffer b = codec.getOutputBuffer(idx);
                    if (b != null && (info.flags & MediaCodec.BUFFER_FLAG_CODEC_CONFIG) == 0 && info.size > 0 && muxStarted && muxer != null) {
                        b.position(info.offset);
                        b.limit(info.offset + info.size);
                        muxer.writeSampleData(videoTrack, b, info);
                    }
                }
                codec.releaseOutputBuffer(idx, false);
                if ((info.flags & MediaCodec.BUFFER_FLAG_END_OF_STREAM) != 0) break;
            } else if (idx == MediaCodec.INFO_TRY_AGAIN_LATER && stopping && (!muxStarted || android.os.SystemClock.uptimeMillis() - stopAt > 1500)) {
                break;
            }
        }
        if (audioThread != null) {
            try { audioThread.join(450); } catch (Throwable ignored) { }
            audioThread = null;
        }
        cleanup(muxStarted);
    }

    /** Starts in-game patched-VR video recording directly onto MediaCodec's Surface (zero MediaProjection dialog needed). */
    synchronized boolean startShimVideo() {
        if (shimRecording) return true;
        Surface s = startVideo(game());
        if (s == null) return false;
        shimSurface = s;
        shimRecording = true;
        return true;
    }

    /** Feeds an RGBA bottom-up eye frame from xr_shim / vrapi_shim into the active H.264 video Surface. */
    void feedShimVideoFrame(byte[] rgba, int w, int h) {
        if (!shimRecording || rgba == null || w <= 0 || h <= 0 || rgba.length < w * h * 4) return;
        if (!shimBusy.compareAndSet(false, true)) return;
        final int nBytes = w * h * 4;
        if (shimRgbaCopy == null || shimRgbaCopy.length != nBytes) shimRgbaCopy = new byte[nBytes];
        System.arraycopy(rgba, 0, shimRgbaCopy, 0, nBytes);
        final byte[] data = shimRgbaCopy;
        shimExec.execute(() -> {
            try {
                Surface s;
                synchronized (Capture.this) { s = shimRecording ? shimSurface : null; }
                if (s == null || !s.isValid()) return;
                if (shimBmp == null || shimBmp.isRecycled() || shimBmp.getWidth() != w || shimBmp.getHeight() != h) {
                    if (shimBmp != null && !shimBmp.isRecycled()) shimBmp.recycle();
                    shimBmp = Bitmap.createBitmap(w, h, Bitmap.Config.ARGB_8888);
                }
                shimBmp.copyPixelsFromBuffer(ByteBuffer.wrap(data));
                android.graphics.Canvas c = s.lockCanvas(null);
                if (c != null) {
                    try {
                        int cw = c.getWidth(), ch = c.getHeight();
                        c.save();
                        c.scale(1f, -1f, cw * 0.5f, ch * 0.5f); // GL bottom-up -> top-down
                        float srcAr = (float) w / (float) h, dstAr = (float) cw / (float) ch;
                        int sx0 = 0, sy0 = 0, sw = w, sh = h;
                        if (srcAr > dstAr) { sw = Math.round(h * dstAr); sx0 = (w - sw) / 2; }
                        else { sh = Math.round(w / dstAr); sy0 = (h - sh) / 2; }
                        c.drawBitmap(shimBmp, new android.graphics.Rect(sx0, sy0, sx0 + sw, sy0 + sh),
                                new android.graphics.Rect(0, 0, cw, ch), shimPaint);
                        c.restore();
                    } finally {
                        s.unlockCanvasAndPost(c);
                    }
                }
            } catch (Throwable ignored) {
            } finally {
                shimBusy.set(false);
            }
        });
    }

    /** Stops in-game patched-VR video recording and finalizes the MP4 file. */
    synchronized void stopShimVideo() {
        if (!shimRecording) return;
        shimRecording = false;
        Surface s = shimSurface;
        shimSurface = null;
        finishVideo();
        if (s != null) {
            try { s.release(); } catch (Throwable ignored) { }
        }
    }

    /** Called by the renderer after it released the encoder surface. */
    synchronized void finishVideo() {
        if (codec == null) return;
        stopAt = android.os.SystemClock.uptimeMillis();
        stopping = true;
        try { codec.signalEndOfInputStream(); } catch (Exception ignored) { }
    }

    private synchronized void cleanup(boolean ok) {
        synchronized (muxLock) {
            try { if (audioRec != null) { audioRec.release(); } } catch (Exception ignored) { }
            try { if (audioCodec != null) { audioCodec.stop(); audioCodec.release(); } } catch (Exception ignored) { }
            try { if (codec != null) { codec.stop(); codec.release(); } } catch (Exception ignored) { }
            try { if (muxer != null && muxStarted) { muxer.stop(); } } catch (Exception ignored) { ok = false; }
            try { if (muxer != null) { muxer.release(); } } catch (Exception ignored) { }
            audioRec = null;
            audioCodec = null;
            codec = null;
            muxer = null;
            muxStarted = false;
            videoTrack = -1;
            audioTrack = -1;
            wantAudio = false;
        }
        String where = null;
        if (videoFile != null) {
            MediaScannerConnection.scanFile(act, new String[]{videoFile.getPath()}, new String[]{"video/mp4"}, null);
            where = "Oculus/VideoShots";
        }
        if (videoUri != null) {
            try { if (videoFd != null) videoFd.close(); } catch (Exception ignored) { }
            ContentValues v = new ContentValues();
            v.put(MediaStore.Video.Media.IS_PENDING, 0);
            act.getContentResolver().update(videoUri, v, null, null);
            where = "Movies/Oculus";
        }
        if (stopping) listener.onCaptured(ok && where != null ? "Video saved to " + where : "The video couldn't be saved.", ok);
        videoFile = null;
        videoUri = null;
        videoFd = null;
        stopping = false;
    }
}
