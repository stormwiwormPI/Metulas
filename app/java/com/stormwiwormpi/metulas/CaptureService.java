package com.stormwiwormpi.metulas;

import android.app.Activity;
import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.Service;
import android.content.ContentResolver;
import android.content.ContentValues;
import android.content.Intent;
import android.content.SharedPreferences;
import android.hardware.display.DisplayManager;
import android.hardware.display.VirtualDisplay;
import android.media.AudioAttributes;
import android.media.AudioFormat;
import android.media.AudioPlaybackCaptureConfiguration;
import android.media.AudioRecord;
import android.media.MediaCodec;
import android.media.MediaCodecInfo;
import android.media.MediaFormat;
import android.media.MediaMuxer;
import android.media.MediaRecorder;
import android.media.MediaScannerConnection;
import android.media.projection.MediaProjection;
import android.media.projection.MediaProjectionManager;
import android.net.Uri;
import android.os.Build;
import android.os.Environment;
import android.os.IBinder;
import android.os.ParcelFileDescriptor;
import android.provider.MediaStore;
import android.view.Surface;

import java.io.File;
import java.nio.ByteBuffer;
import java.text.SimpleDateFormat;
import java.util.Date;
import java.util.Locale;

/**
 * Foreground service that records the headset display via MediaProjection + VirtualDisplay along with
 * microphone and internal game audio (AudioPlaybackCapture), so recording continues even inside other games.
 */
public final class CaptureService extends Service {
    /** The question for screen capture. New Androids offer "one app" first; a recording needs the whole view, so it asks for that only. */
    static android.content.Intent ask(android.media.projection.MediaProjectionManager m) {
        if (android.os.Build.VERSION.SDK_INT >= 34) try {
            Class<?> k = Class.forName("android.media.projection.MediaProjectionConfig");
            Object whole = k.getMethod("createConfigForDefaultDisplay").invoke(null);
            return (android.content.Intent) android.media.projection.MediaProjectionManager.class.getMethod("createScreenCaptureIntent", k).invoke(m, whole);
        } catch (Throwable ignored) { }
        return m.createScreenCaptureIntent();
    }

    static final String ACTION_START = "com.stormwiwormpi.metulas.REC_START";
    static final String ACTION_STOP = "com.stormwiwormpi.metulas.REC_STOP";
    static final String EXTRA_CODE = "code";
    static final String EXTRA_DATA = "data";

    static volatile boolean running = false;
    static volatile boolean micMuted = false;
    static volatile boolean projectionAlive = false;
    static volatile int cachedCode = 0;
    static volatile Intent cachedData = null;
    static volatile Capture.Listener listener = null;

    static boolean hasActiveProjection() { return projectionAlive; }

    private MediaProjection projection;
    private VirtualDisplay vdisplay;
    private MediaCodec videoCodec, audioCodec;
    private MediaMuxer muxer;
    private ParcelFileDescriptor videoFd;
    private Uri videoUri;
    private File videoFile;
    private AudioRecord micRec, gameRec;
    private Thread videoThread, audioThread, audioFeedThread;
    private volatile boolean stopping = false;
    private volatile long stopAt;
    private final Object muxLock = new Object();
    private int videoTrack = -1, audioTrack = -1;
    private long firstVideoPts = -1, firstAudioPts = -1, lastVideoPts = -1, lastAudioPts = -1;
    private boolean muxStarted = false;
    private boolean hasAudioTrack = false;

    @Override public IBinder onBind(Intent intent) { return null; }

    @Override public int onStartCommand(Intent intent, int flags, int startId) {
        if (intent == null) return START_NOT_STICKY;
        if (ACTION_STOP.equals(intent.getAction())) {
            stopCapture();
            return START_NOT_STICKY;
        }
        if (ACTION_START.equals(intent.getAction())) {
            int code = intent.getIntExtra(EXTRA_CODE, 0);
            Intent data = intent.getParcelableExtra(EXTRA_DATA);
            if (code == Activity.RESULT_OK && data != null) {
                cachedCode = code;
                cachedData = data;
            }
            if (!running && (projection != null || (cachedCode == Activity.RESULT_OK && cachedData != null))) {
                startForegroundNotif("Recording screen & audio");
                startCapture(cachedCode, cachedData != null ? (Intent) cachedData.clone() : null);
            }
        }
        return START_NOT_STICKY;
    }

    private void startForegroundNotif(String text) {
        NotificationManager nm = (NotificationManager) getSystemService(NOTIFICATION_SERVICE);
        nm.createNotificationChannel(new NotificationChannel("metulas_rec", "Screen Recording", NotificationManager.IMPORTANCE_LOW));
        Notification n = new Notification.Builder(this, "metulas_rec")
                .setSmallIcon(R.mipmap.ic_launcher)
                .setContentTitle("Metulas")
                .setContentText(text)
                .setOngoing(true)
                .build();
        if (Build.VERSION.SDK_INT >= 34) {
            startForeground(202, n, android.content.pm.ServiceInfo.FOREGROUND_SERVICE_TYPE_MEDIA_PROJECTION
                    | android.content.pm.ServiceInfo.FOREGROUND_SERVICE_TYPE_MICROPHONE);
        } else {
            startForeground(202, n);
        }
    }

    private final MediaProjection.Callback projCallback = new MediaProjection.Callback() {
        @Override public void onStop() {
            projectionAlive = false;
            projection = null;
            cachedCode = 0;
            cachedData = null;
            if (running) stopCapture();
        }
    };

    private void startCapture(int code, Intent data) {
        try {
            if (projection == null) {
                if (data == null) { fail("Screen capture permission needed."); return; }
                MediaProjectionManager mpm = (MediaProjectionManager) getSystemService(MEDIA_PROJECTION_SERVICE);
                projection = mpm.getMediaProjection(code, data);
                if (projection == null) { fail("Screen capture permission expired."); return; }
                projection.registerCallback(projCallback, null);
                projectionAlive = true;
            }

            SharedPreferences prefs = getSharedPreferences("v40shell", MODE_PRIVATE);
            int[][] sizes = {{1280, 720}, {1024, 1024}, {720, 1280}};
            int[] sz = sizes[Math.max(0, Math.min(2, prefs.getInt("cap_aspect", 0)))];
            int w = sz[0], h = sz[1];
            int mbps = new int[]{5, 10, 15, 20}[Math.max(0, Math.min(3, prefs.getInt("cap_fps", 1) >= 0 ? prefs.getInt("cap_bitrate", 1) : 1))];
            int fps = prefs.getInt("cap_fps", 1) == 0 ? 24 : 36;

            String stamp = new SimpleDateFormat("yyyyMMdd-HHmmss", Locale.US).format(new Date());
            String name = getPackageName() + "-" + stamp + ".mp4";
            if (Capture.canWriteSystemFolders()) {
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
                ContentResolver cr = getContentResolver();
                videoUri = cr.insert(MediaStore.Video.Media.EXTERNAL_CONTENT_URI, v);
                videoFd = cr.openFileDescriptor(videoUri, "rw");
                muxer = new MediaMuxer(videoFd.getFileDescriptor(), MediaMuxer.OutputFormat.MUXER_OUTPUT_MPEG_4);
            }

            MediaFormat vf = MediaFormat.createVideoFormat(MediaFormat.MIMETYPE_VIDEO_AVC, w, h);
            vf.setInteger(MediaFormat.KEY_COLOR_FORMAT, MediaCodecInfo.CodecCapabilities.COLOR_FormatSurface);
            vf.setInteger(MediaFormat.KEY_BIT_RATE, mbps * 1_000_000);
            vf.setInteger(MediaFormat.KEY_FRAME_RATE, fps);
            vf.setInteger(MediaFormat.KEY_I_FRAME_INTERVAL, 1);
            videoCodec = MediaCodec.createEncoderByType(MediaFormat.MIMETYPE_VIDEO_AVC);
            videoCodec.configure(vf, null, null, MediaCodec.CONFIGURE_FLAG_ENCODE);
            Surface surface = videoCodec.createInputSurface();
            videoCodec.start();

            setupAudio();

            vdisplay = projection.createVirtualDisplay("MetulasRec", w, h, 320,
                    DisplayManager.VIRTUAL_DISPLAY_FLAG_AUTO_MIRROR, surface, null, null);

            stopping = false;
            running = true;
            videoTrack = audioTrack = -1;
            firstVideoPts = firstAudioPts = lastVideoPts = lastAudioPts = -1;
            muxStarted = false;

            videoThread = new Thread(() -> drainCodec(videoCodec, true), "v44-proj-vid");
            videoThread.start();
            if (hasAudioTrack) {
                audioThread = new Thread(() -> drainCodec(audioCodec, false), "v44-proj-aud");
                audioThread.start();
                audioFeedThread = new Thread(this::feedAudioLoop, "v44-proj-mix");
                audioFeedThread.start();
            }
        } catch (Throwable e) {
            android.util.Log.e("Metulas", "capture service start failed", e);
            fail("Recording couldn't start.");
        }
    }

    private void setupAudio() {
        hasAudioTrack = false;
        int sr = 48000;
        int chMask = AudioFormat.CHANNEL_IN_STEREO;
        int minBuf = Math.max(8192, AudioRecord.getMinBufferSize(sr, chMask, AudioFormat.ENCODING_PCM_16BIT) * 2);

        if (Build.VERSION.SDK_INT >= 29 && checkSelfPermission(android.Manifest.permission.RECORD_AUDIO) == android.content.pm.PackageManager.PERMISSION_GRANTED) {
            try {
                AudioPlaybackCaptureConfiguration cfg = new AudioPlaybackCaptureConfiguration.Builder(projection)
                        .addMatchingUsage(AudioAttributes.USAGE_GAME)
                        .addMatchingUsage(AudioAttributes.USAGE_MEDIA)
                        .addMatchingUsage(AudioAttributes.USAGE_UNKNOWN)
                        .build();
                gameRec = new AudioRecord.Builder()
                        .setAudioFormat(new AudioFormat.Builder().setEncoding(AudioFormat.ENCODING_PCM_16BIT).setSampleRate(sr).setChannelMask(chMask).build())
                        .setBufferSizeInBytes(minBuf)
                        .setAudioPlaybackCaptureConfig(cfg)
                        .build();
                if (gameRec.getState() != AudioRecord.STATE_INITIALIZED) { gameRec.release(); gameRec = null; }
            } catch (Throwable ignored) { gameRec = null; }

            try {
                micRec = new AudioRecord(MediaRecorder.AudioSource.MIC, sr, AudioFormat.CHANNEL_IN_MONO, AudioFormat.ENCODING_PCM_16BIT, minBuf);
                if (micRec.getState() != AudioRecord.STATE_INITIALIZED) { micRec.release(); micRec = null; }
            } catch (Throwable ignored) { micRec = null; }
        }

        if (gameRec == null && micRec == null) return;
        try {
            MediaFormat af = MediaFormat.createAudioFormat(MediaFormat.MIMETYPE_AUDIO_AAC, sr, 2);
            af.setInteger(MediaFormat.KEY_AAC_PROFILE, MediaCodecInfo.CodecProfileLevel.AACObjectLC);
            af.setInteger(MediaFormat.KEY_BIT_RATE, 128000);
            af.setInteger(MediaFormat.KEY_MAX_INPUT_SIZE, 16384);
            audioCodec = MediaCodec.createEncoderByType(MediaFormat.MIMETYPE_AUDIO_AAC);
            audioCodec.configure(af, null, null, MediaCodec.CONFIGURE_FLAG_ENCODE);
            audioCodec.start();
            if (gameRec != null) gameRec.startRecording();
            if (micRec != null) micRec.startRecording();
            hasAudioTrack = true;
        } catch (Throwable e) {
            if (gameRec != null) { gameRec.release(); gameRec = null; }
            if (micRec != null) { micRec.release(); micRec = null; }
            if (audioCodec != null) { audioCodec.release(); audioCodec = null; }
        }
    }

    private void feedAudioLoop() {
        final int frames = 1024;
        short[] gBuf = new short[frames * 2];
        short[] mBuf = new short[frames];
        short[] mix = new short[frames * 2];
        android.media.AudioManager am = (android.media.AudioManager) getSystemService(AUDIO_SERVICE);
        SharedPreferences sp = getSharedPreferences("v40shell", MODE_PRIVATE);
        long startNs = System.nanoTime();
        while (!stopping) {
            int gn = gameRec != null ? gameRec.read(gBuf, 0, gBuf.length) : 0;
            int mn = micRec != null ? micRec.read(mBuf, 0, mBuf.length) : 0;
            if (gn <= 0 && mn <= 0) {
                try { Thread.sleep(5); } catch (InterruptedException ignored) { break; }
                continue;
            }
            boolean muteNow = micMuted || sp.getBoolean("mic_muted", false) || (am != null && am.isMicrophoneMute());
            int samplePairs = Math.max(gn / 2, mn);
            if (samplePairs <= 0) continue;
            for (int i = 0; i < samplePairs; i++) {
                int l = i * 2 < gn ? gBuf[i * 2] : 0;
                int r = i * 2 + 1 < gn ? gBuf[i * 2 + 1] : 0;
                int m = (!muteNow && i < mn) ? mBuf[i] : 0;
                mix[i * 2] = (short) Math.max(-32768, Math.min(32767, l + m));
                mix[i * 2 + 1] = (short) Math.max(-32768, Math.min(32767, r + m));
            }
            try {
                int idx = audioCodec.dequeueInputBuffer(10_000);
                if (idx >= 0) {
                    ByteBuffer in = audioCodec.getInputBuffer(idx);
                    in.clear();
                    for (int i = 0; i < samplePairs * 2; i++) in.putShort(mix[i]);
                    long ptsUs = (System.nanoTime() - startNs) / 1000L;
                    audioCodec.queueInputBuffer(idx, 0, samplePairs * 4, ptsUs, 0);
                }
            } catch (Exception e) { break; }
        }
        try {
            int idx = audioCodec.dequeueInputBuffer(10_000);
            if (idx >= 0) audioCodec.queueInputBuffer(idx, 0, 0, (System.nanoTime() - startNs) / 1000L, MediaCodec.BUFFER_FLAG_END_OF_STREAM);
        } catch (Exception ignored) { }
    }

    private void drainCodec(MediaCodec c, boolean isVideo) {
        MediaCodec.BufferInfo info = new MediaCodec.BufferInfo();
        while (true) {
            int idx;
            try { idx = c.dequeueOutputBuffer(info, 20_000); } catch (Exception e) { break; }
            if (idx == MediaCodec.INFO_OUTPUT_FORMAT_CHANGED) {
                synchronized (muxLock) {
                    if (isVideo) videoTrack = muxer.addTrack(c.getOutputFormat());
                    else audioTrack = muxer.addTrack(c.getOutputFormat());
                    if (videoTrack >= 0 && (!hasAudioTrack || audioTrack >= 0) && !muxStarted) {
                        muxer.start();
                        muxStarted = true;
                        muxLock.notifyAll();
                    }
                }
            } else if (idx >= 0) {
                ByteBuffer b = c.getOutputBuffer(idx);
                if ((info.flags & MediaCodec.BUFFER_FLAG_CODEC_CONFIG) == 0 && info.size > 0) {
                    synchronized (muxLock) {
                        while (!muxStarted && !stopping) {
                            try { muxLock.wait(50); } catch (InterruptedException ignored) { break; }
                        }
                        int tr = isVideo ? videoTrack : audioTrack;
                        if (muxStarted && tr >= 0) {
                            long pts = info.presentationTimeUs;
                            if (isVideo) {
                                if (firstVideoPts < 0) firstVideoPts = pts;
                                pts = Math.max(lastVideoPts + 1, pts - firstVideoPts);
                                lastVideoPts = pts;
                            } else {
                                if (firstAudioPts < 0) firstAudioPts = pts;
                                pts = Math.max(lastAudioPts + 1, pts - firstAudioPts);
                                lastAudioPts = pts;
                            }
                            MediaCodec.BufferInfo adj = new MediaCodec.BufferInfo();
                            adj.set(info.offset, info.size, pts, info.flags);
                            b.position(info.offset);
                            b.limit(info.offset + info.size);
                            muxer.writeSampleData(tr, b, adj);
                        }
                    }
                }
                c.releaseOutputBuffer(idx, false);
                if ((info.flags & MediaCodec.BUFFER_FLAG_END_OF_STREAM) != 0) break;
            } else if (idx == MediaCodec.INFO_TRY_AGAIN_LATER && stopping && (!muxStarted || android.os.SystemClock.uptimeMillis() - stopAt > 1500)) {
                break;      // some encoders never say that they are done; without this the video was never saved
            }
        }
        if (isVideo) finishAndCleanup();
    }

    private void stopCapture() {
        if (!running) { stopSelf(); return; }
        if (stopping) return;
        stopAt = android.os.SystemClock.uptimeMillis();
        stopping = true;
        try { if (videoCodec != null) videoCodec.signalEndOfInputStream(); } catch (Exception ignored) { }
    }

    private synchronized void finishAndCleanup() {
        running = false;
        stopping = true;
        try { if (audioFeedThread != null) audioFeedThread.join(500); } catch (Exception ignored) { }
        try { if (audioThread != null) audioThread.join(500); } catch (Exception ignored) { }
        if (vdisplay != null) { vdisplay.release(); vdisplay = null; }
        if (gameRec != null) { try { gameRec.stop(); } catch (Exception ignored) { } gameRec.release(); gameRec = null; }
        if (micRec != null) { try { micRec.stop(); } catch (Exception ignored) { } micRec.release(); micRec = null; }
        if (videoCodec != null) { try { videoCodec.stop(); videoCodec.release(); } catch (Exception ignored) { } videoCodec = null; }
        if (audioCodec != null) { try { audioCodec.stop(); audioCodec.release(); } catch (Exception ignored) { } audioCodec = null; }
        boolean ok = muxStarted;
        if (muxer != null) { try { if (muxStarted) muxer.stop(); muxer.release(); } catch (Exception ignored) { ok = false; } muxer = null; }
        // Keep the authorized MediaProjection alive (with zero codecs/virtual display running) so the next
        // recording starts instantly in the background without re-prompting "Share screen".
        String where = null;
        if (videoFile != null) {
            MediaScannerConnection.scanFile(this, new String[]{videoFile.getPath()}, new String[]{"video/mp4"}, null);
            where = "Oculus/VideoShots";
        }
        if (videoUri != null) {
            try { if (videoFd != null) videoFd.close(); } catch (Exception ignored) { }
            ContentValues v = new ContentValues();
            v.put(MediaStore.Video.Media.IS_PENDING, 0);
            getContentResolver().update(videoUri, v, null, null);
            where = "Movies/Oculus";
        }
        if (listener != null) listener.onCaptured(ok && where != null ? "Video saved to " + where : "The video couldn't be saved.", ok);
        videoFile = null; videoUri = null; videoFd = null;
        if (projection != null && projectionAlive) {
            startForegroundNotif("Ready to record");
        } else {
            stopForeground(STOP_FOREGROUND_REMOVE);
            stopSelf();
        }
    }

    @Override public void onDestroy() {
        projectionAlive = false;
        if (projection != null) {
            try { projection.unregisterCallback(projCallback); projection.stop(); } catch (Throwable ignored) { }
            projection = null;
        }
        super.onDestroy();
    }

    private void fail(String msg) {
        projectionAlive = false;
        if (projection != null) {
            try { projection.unregisterCallback(projCallback); projection.stop(); } catch (Throwable ignored) { }
            projection = null;
        }
        cachedCode = 0;
        cachedData = null;
        running = false;
        if (listener != null) listener.onCaptured(msg, false);
        stopForeground(STOP_FOREGROUND_REMOVE);
        stopSelf();
    }
}
