package com.stormwiwormpi.metulas;

import android.Manifest;
import android.content.Context;
import android.content.pm.PackageManager;
import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.ImageFormat;
import android.graphics.Paint;
import android.hardware.camera2.CameraCaptureSession;
import android.hardware.camera2.CameraCharacteristics;
import android.hardware.camera2.CameraDevice;
import android.hardware.camera2.CameraManager;
import android.hardware.camera2.CaptureRequest;
import android.hardware.camera2.params.StreamConfigurationMap;
import android.media.Image;
import android.media.ImageReader;
import android.os.Handler;
import android.os.HandlerThread;
import android.util.Range;
import android.util.Size;
import android.view.Surface;

import org.tensorflow.lite.Interpreter;

import java.io.ByteArrayOutputStream;
import java.io.InputStream;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.FloatBuffer;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.List;
import java.util.Map;

/**
 * Phone camera hand tracker (MediaPipe palm detector + 21-point landmark model) and AR passthrough camera.
 * - Samples the camera image directly at full resolution for each crop; works in any display rotation, front or rear camera.
 * - Next crop comes from the palm joints the way MediaPipe does it, so an opening or closing hand does not shift the crop.
 * - A hand that is missed for a few frames keeps its identity, pose and pinch and is picked up again in place.
 * - Time-based One Euro filtering: steady when still, quick when moving, the same at any camera frame rate.
 */
final class PhoneCamHands {
    interface Listener {
        void onHandLandmarks(int handIdx, boolean active,
                             float wristX, float wristY, float wristZ,
                             float[] lm63, float pinch, boolean is6Dof);
    }

    interface PreviewListener {
        void onPreviewFrame(Bitmap bmp);
    }

    private static final int DET_SIZE = 192;
    private static final int LM_SIZE = 224;
    private static final int NUM_ANCHORS = 2016;
    private static final int PIP_LONG = 176;

    private static final int[] BONES = {
            0, 1, 1, 2, 2, 3, 3, 4,
            0, 5, 5, 6, 6, 7, 7, 8,
            5, 9, 9, 10, 10, 11, 11, 12,
            9, 13, 13, 14, 14, 15, 15, 16,
            13, 17, 0, 17, 17, 18, 18, 19, 19, 20
    };

    private final Context ctx;
    private final Listener listener;
    private volatile PreviewListener previewListener;

    private HandlerThread camThread;
    private Handler camHandler;
    private CameraDevice camDev;
    private CameraCaptureSession camSess;
    private ImageReader reader;
    private CameraCharacteristics activeCc;
    private volatile Surface passthroughSurface;

    private volatile boolean wantHands = false;
    private volatile boolean wantPassthrough = false;
    private volatile boolean running = false;
    private volatile boolean dof6Mode = true;
    private volatile boolean previewEnabled = false;
    private volatile boolean preferFrontCam = false;
    private volatile int displayRot = Surface.ROTATION_90;
    private boolean frontFacing = false;
    private int sensorOrientation = 90;

    // LiteRT interpreters + zero-GC reusable buffers
    private Interpreter detInterp;
    private Interpreter lmInterp;
    private boolean mlInitTried = false;
    private boolean mlReady = false;
    private final float[] anchorX = new float[NUM_ANCHORS];
    private final float[] anchorY = new float[NUM_ANCHORS];

    private final ByteBuffer detInputBuf = ByteBuffer.allocateDirect(DET_SIZE * DET_SIZE * 3 * 4).order(ByteOrder.nativeOrder());
    private final FloatBuffer detFloatBuf = detInputBuf.asFloatBuffer();
    private final float[] detFloats = new float[DET_SIZE * DET_SIZE * 3];
    private final float[][][] detBoxes = new float[1][NUM_ANCHORS][18];
    private final float[][][] detScores = new float[1][NUM_ANCHORS][1];

    private final ByteBuffer lmInputBuf = ByteBuffer.allocateDirect(LM_SIZE * LM_SIZE * 3 * 4).order(ByteOrder.nativeOrder());
    private final FloatBuffer lmFloatBuf = lmInputBuf.asFloatBuffer();
    private final float[] lmFloats = new float[LM_SIZE * LM_SIZE * 3];
    private final float[][] lmImgOut = new float[1][63];
    private final float[][] lmScoreOut = new float[1][1];
    private final float[][] lmHandOut = new float[1][1];
    private final float[][] lmWorldOut = new float[1][63];
    private final float[] tmpLm = new float[63];

    /** One camera image: raw planes plus the affine map from upright display pixels to sensor pixels. */
    static final class Frame {
        byte[] y = new byte[0], u = new byte[0], v = new byte[0];
        int w, h, yRow, yPix, uvRow, uvPix;
        int outW, outH;                 // upright size
        float ax, bx, cx, ay, by, cy;   // sensor = a * uprightX + b * uprightY + c
        float tanX = 0.67f, tanY = 0.5f; // half field of view of the upright image
        long timeNs;

        void setOrientation(int rotCw, boolean mirror) {
            boolean swap = rotCw == 90 || rotCw == 270;
            outW = swap ? h : w;
            outH = swap ? w : h;
            float mA = mirror ? -1f : 1f, mC = mirror ? outW - 1 : 0f; // mirrored x = mA * x + mC
            switch (rotCw) {
                case 90:  ax = 0f;  bx = 1f;  cx = 0f;          ay = -mA; by = 0f;  cy = h - 1 - mC; break;
                case 180: ax = -mA; bx = 0f;  cx = w - 1 - mC;  ay = 0f;  by = -1f; cy = h - 1;      break;
                case 270: ax = 0f;  bx = -1f; cx = w - 1;       ay = mA;  by = 0f;  cy = mC;         break;
                default:  ax = mA;  bx = 0f;  cx = mC;          ay = 0f;  by = 1f;  cy = 0f;
            }
        }

        /** Fills n x m RGB floats [0..1]; (ox, oy) is the upright position of the first sample, (ux, uy) / (vx, vy) the step per column / row. */
        void sample(float[] dst, int n, int m, float ox, float oy, float ux, float uy, float vx, float vy) {
            final float dsx = ax * ux + bx * uy, dsy = ay * ux + by * uy;
            final float maxX = w - 1.001f, maxY = h - 1.001f, inv = 1f / 255f;
            int fi = 0;
            for (int j = 0; j < m; j++) {
                float px = ox + vx * j, py = oy + vy * j;
                float sx = ax * px + bx * py + cx, sy = ay * px + by * py + cy;
                for (int i = 0; i < n; i++, sx += dsx, sy += dsy) {
                    if (sx < 0f || sy < 0f || sx > maxX || sy > maxY) {
                        dst[fi++] = 0f; dst[fi++] = 0f; dst[fi++] = 0f;
                        continue;
                    }
                    int x0 = (int) sx, y0 = (int) sy;
                    float fx = sx - x0, fy = sy - y0;
                    int p = y0 * yRow + x0 * yPix, q = p + yRow;
                    float top = (y[p] & 0xFF) * (1f - fx) + (y[p + yPix] & 0xFF) * fx;
                    float bot = (y[q] & 0xFF) * (1f - fx) + (y[q + yPix] & 0xFF) * fx;
                    float lum = top + (bot - top) * fy;
                    int c = (y0 >> 1) * uvRow + (x0 >> 1) * uvPix;
                    float cb = (u[c] & 0xFF) - 128f, cr = (v[c] & 0xFF) - 128f;
                    float rr = (lum + 1.402f * cr) * inv, gg = (lum - 0.344f * cb - 0.714f * cr) * inv, bb = (lum + 1.772f * cb) * inv;
                    dst[fi++] = rr < 0f ? 0f : rr > 1f ? 1f : rr;
                    dst[fi++] = gg < 0f ? 0f : gg > 1f ? 1f : gg;
                    dst[fi++] = bb < 0f ? 0f : bb > 1f ? 1f : bb;
                }
            }
        }
    }

    /** One Euro filter over n values sharing one speed measure, so a hand moves as a whole. */
    private static final class Euro {
        final float[] x, dx;
        final float minCut, beta;
        boolean init;
        float gain = 1f;
        Euro(int n, float minCut, float beta) { x = new float[n]; dx = new float[n]; this.minCut = minCut; this.beta = beta; }
        private static float alpha(float cut, float dt) { float t = 6.2831853f * cut * dt; return t / (1f + t); }
        void push(float[] in, int off, int stride, float dt) {
            int n = x.length;
            if (!init) { System.arraycopy(in, off, x, 0, n); java.util.Arrays.fill(dx, 0f); init = true; return; }
            float ad = alpha(1.5f, dt);
            for (int k = 0; k < n; k += stride) {
                float sp = 0f;
                for (int c = k; c < k + stride; c++) {
                    dx[c] += ad * ((in[off + c] - x[c]) / dt - dx[c]);
                    sp += dx[c] * dx[c];
                }
                float a = alpha(gain * (minCut + beta * (float) Math.sqrt(sp)), dt);
                for (int c = k; c < k + stride; c++) x[c] += a * (in[off + c] - x[c]);
            }
        }
    }

    private static final float PALM_M = 0.088f;        // wrist to middle knuckle
    private static final long COAST_NS = 320_000_000L; // how long an unseen hand is held before it is dropped

    private static final class HandTrack {
        boolean active, confirmed, seen, pinched, fist, steady, still;
        float roiCx, roiCy, roiSize, roiRot;   // upright pixels, radians
        float presence, handVote;              // handVote: smoothed -1 left .. +1 right
        long lastSeenNs, lastNs;
        int hits, slot = -1, swapVotes, pinchOn, pinchOff, fistOn, fistOff, tuckRun;
        float pinch, curlAvg;
        final float[] imgUv = new float[42];   // 0..1 upright
        final Euro pos = new Euro(2, 1.6f, 14f), depth = new Euro(1, 0.5f, 3f), shape = new Euro(63, 2.2f, 22f);
        final float[] outLm = new float[63];
        float wx, wy, wz;

        int fistRaw(boolean tucked) { return tuckRun = tucked ? tuckRun + 1 : 0; }

        void reset() {
            active = confirmed = seen = pinched = fist = steady = still = false;
            presence = handVote = pinch = 0f;
            hits = swapVotes = pinchOn = pinchOff = fistOn = fistOff = tuckRun = 0;
            slot = -1;
            pos.init = depth.init = shape.init = false;
        }
    }

    private final HandTrack[] tracks = {new HandTrack(), new HandTrack()};
    private final float[] emptyLm = new float[63];
    private int frameCounter = 0;
    private int swapFrames = 0;
    private final Frame frame = new Frame();
    private final Object emitLock = new Object();
    private float camTanLong = 0.67f, camTanShort = 0.50f;
    private boolean loggedError = false;

    // PiP preview bitmap + paints
    private Bitmap pipBmp;
    private Canvas pipCanvas;
    private int[] pipPixels;
    private float[] pipFloats;
    private Bitmap pipBack;
    private int pipW, pipH;
    private final Paint pBone = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint pJoint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint pPinch = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint pText = new Paint(Paint.ANTI_ALIAS_FLAG);

    PhoneCamHands(Context ctx, Listener listener) {
        this.ctx = ctx.getApplicationContext();
        this.listener = listener;
        initAnchors();
        pBone.setStrokeWidth(2.2f);
        pBone.setStyle(Paint.Style.STROKE);
        pJoint.setStyle(Paint.Style.FILL);
        pPinch.setStyle(Paint.Style.STROKE);
        pPinch.setStrokeWidth(2.8f);
        pText.setColor(0xFFFFFFFF);
        pText.setTextSize(11f);
        pText.setFakeBoldText(true);
    }

    private void initAnchors() {
        int idx = 0;
        for (int y = 0; y < 24; y++) {
            float cy = (y + 0.5f) / 24f;
            for (int x = 0; x < 24; x++) {
                float cx = (x + 0.5f) / 24f;
                for (int k = 0; k < 2; k++) {
                    anchorX[idx] = cx;
                    anchorY[idx] = cy;
                    idx++;
                }
            }
        }
        for (int y = 0; y < 12; y++) {
            float cy = (y + 0.5f) / 12f;
            for (int x = 0; x < 12; x++) {
                float cx = (x + 0.5f) / 12f;
                for (int k = 0; k < 6; k++) {
                    anchorX[idx] = cx;
                    anchorY[idx] = cy;
                    idx++;
                }
            }
        }
    }

    private ByteBuffer loadModelDirect(String assetPath) {
        try (InputStream in = AssetVault.openAsset(ctx, assetPath)) {
            if (in == null) return null;
            ByteArrayOutputStream baos = new ByteArrayOutputStream(1 << 20);
            byte[] tmp = new byte[16384];
            int n;
            while ((n = in.read(tmp)) > 0) baos.write(tmp, 0, n);
            byte[] data = baos.toByteArray();
            ByteBuffer bb = ByteBuffer.allocateDirect(data.length).order(ByteOrder.nativeOrder());
            bb.put(data);
            bb.rewind();
            return bb;
        } catch (Throwable ignored) {
            return null;
        }
    }

    private void ensureMlInitialized() {
        if (mlInitTried) return;
        mlInitTried = true;
        try {
            ByteBuffer detBuf = loadModelDirect("ml/hand_detector.tflite");
            ByteBuffer lmBuf = loadModelDirect("ml/hand_landmarks_detector.tflite");
            if (detBuf == null || lmBuf == null) return;
            Interpreter.Options opt = new Interpreter.Options();
            opt.setNumThreads(4);
            detInterp = new Interpreter(detBuf, opt);
            Interpreter.Options opt2 = new Interpreter.Options();
            opt2.setNumThreads(4);
            lmInterp = new Interpreter(lmBuf, opt2);
            mlReady = true;
        } catch (Throwable ignored) {
            mlReady = false;
        }
    }

    boolean isRunning() { return running; }
    boolean isHandsEnabled() { return wantHands; }
    boolean isPassthroughEnabled() { return wantPassthrough; }
    boolean is6Dof() { return dof6Mode; }
    boolean isFrontCamera() { return preferFrontCam; }

    void set6Dof(boolean is6Dof) {
        this.dof6Mode = is6Dof;
    }

    void setFrontCamera(boolean front) {
        if (this.preferFrontCam == front) return;
        this.preferFrontCam = front;
        clearHands();
        if (running) {
            reopenCamera();
        }
    }

    void setPreview(boolean enabled, PreviewListener pl) {
        this.previewEnabled = enabled;
        this.previewListener = pl;
    }

    void setDisplayRotation(int rot) {
        this.displayRot = rot;
    }

    void setPassthroughSurface(Surface surf) {
        if (this.passthroughSurface == surf) return;
        this.passthroughSurface = surf;
        if (running) restartCameraSession();
    }

    void setModes(boolean handsOn, boolean passthroughOn) {
        boolean changed = (this.wantHands != handsOn) || (this.wantPassthrough != passthroughOn);
        this.wantHands = handsOn;
        this.wantPassthrough = passthroughOn;
        if (!handsOn) clearHands();
        if (!wantHands && !wantPassthrough) {
            stop();
        } else if (!running) {
            start();
        } else if (changed) {
            restartCameraSession();
        }
    }

    private void clearHands() {
        synchronized (emitLock) {
            for (int h = 0; h < 2; h++) {
                tracks[h].reset();
                listener.onHandLandmarks(h, false, 0f, 0f, 0.44f, emptyLm, 0f, dof6Mode);
            }
        }
    }

    void start() {
        if (running) return;
        if (ctx.checkSelfPermission(Manifest.permission.CAMERA) != PackageManager.PERMISSION_GRANTED) return;
        running = true;
        frameCounter = 0;
        camThread = new HandlerThread("metulas-ml-hands");
        camThread.start();
        camHandler = new Handler(camThread.getLooper());
        camHandler.post(this::openCameraInternal);
    }

    private void reopenCamera() {
        if (camHandler == null || !running) return;
        camHandler.post(() -> {
            try { if (camSess != null) camSess.close(); } catch (Throwable ignored) { }
            camSess = null;
            try { if (camDev != null) camDev.close(); } catch (Throwable ignored) { }
            camDev = null;
            try { if (reader != null) reader.close(); } catch (Throwable ignored) { }
            reader = null;
            if (running) openCameraInternal();
        });
    }

    private void restartCameraSession() {
        if (camHandler == null || !running) return;
        camHandler.post(() -> {
            try { if (camSess != null) camSess.close(); } catch (Throwable ignored) { }
            camSess = null;
            if (camDev != null && running) {
                createSessionInternal(camDev);
            }
        });
    }

    private void openCameraInternal() {
        if (!running) return;
        if (wantHands) ensureMlInitialized();
        try {
            CameraManager cm = (CameraManager) ctx.getSystemService(Context.CAMERA_SERVICE);
            if (cm == null) { stop(); return; }
            int wantFacing = (preferFrontCam && !wantPassthrough)
                    ? CameraCharacteristics.LENS_FACING_FRONT
                    : CameraCharacteristics.LENS_FACING_BACK;
            String chosen = null;
            CameraCharacteristics chosenCc = null;
            for (String id : cm.getCameraIdList()) {
                CameraCharacteristics cc = cm.getCameraCharacteristics(id);
                Integer facing = cc.get(CameraCharacteristics.LENS_FACING);
                if (facing != null && facing == wantFacing) {
                    chosen = id;
                    chosenCc = cc;
                    frontFacing = (facing == CameraCharacteristics.LENS_FACING_FRONT);
                    break;
                }
            }
            if (chosen == null) {
                for (String id : cm.getCameraIdList()) {
                    CameraCharacteristics cc = cm.getCameraCharacteristics(id);
                    chosen = id;
                    chosenCc = cc;
                    Integer facing = cc.get(CameraCharacteristics.LENS_FACING);
                    frontFacing = (facing != null && facing == CameraCharacteristics.LENS_FACING_FRONT);
                    break;
                }
            }
            if (chosen == null || chosenCc == null) { stop(); return; }
            activeCc = chosenCc;
            Integer so = chosenCc.get(CameraCharacteristics.SENSOR_ORIENTATION);
            sensorOrientation = so != null ? so : 90;

            Size capSize = new Size(640, 480);
            StreamConfigurationMap map = chosenCc.get(CameraCharacteristics.SCALER_STREAM_CONFIGURATION_MAP);
            if (map != null) {
                Size[] sizes = map.getOutputSizes(ImageFormat.YUV_420_888);
                if (sizes != null && sizes.length > 0) {
                    Size best = null;
                    int bestScore = Integer.MAX_VALUE;
                    for (Size s : sizes) {
                        int w = s.getWidth(), h = s.getHeight();
                        if (w < 320 || h < 240) continue;
                        int score = Math.abs(w * h - 640 * 480) + Math.round(Math.abs(w / (float) h - 4f / 3f) * 200000f);
                        if (score < bestScore) { bestScore = score; best = s; }
                    }
                    if (best == null) best = sizes[sizes.length - 1];
                    capSize = best;
                }
            }

            readLens(chosenCc, capSize);
            reader = ImageReader.newInstance(capSize.getWidth(), capSize.getHeight(), ImageFormat.YUV_420_888, 2);
            reader.setOnImageAvailableListener(this::onImage, camHandler);

            cm.openCamera(chosen, new CameraDevice.StateCallback() {
                @Override public void onOpened(CameraDevice camera) {
                    if (!running) { camera.close(); return; }
                    camDev = camera;
                    createSessionInternal(camera);
                }
                @Override public void onDisconnected(CameraDevice camera) { camera.close(); retryCamera(camera); }
                @Override public void onError(CameraDevice camera, int error) { camera.close(); retryCamera(camera); }
            }, camHandler);
        } catch (Throwable t) {
            stop();
        }
    }

    private int retries = 0;

    /** Another app took the camera or the session failed: drop the hands and try again shortly. */
    private void retryCamera(CameraDevice dead) {
        if (camDev == dead) camDev = null;
        clearHands();
        Handler h = camHandler;
        if (running && h != null && retries++ < 8) h.postDelayed(this::reopenCamera, 900);
    }

    /** Real half-angles of the lens for this stream size (falls back to a typical phone camera). */
    private void readLens(CameraCharacteristics cc, Size sz) {
        camTanLong = 0.67f; camTanShort = 0.50f;
        try {
            float[] f = cc.get(CameraCharacteristics.LENS_INFO_AVAILABLE_FOCAL_LENGTHS);
            android.util.SizeF ph = cc.get(CameraCharacteristics.SENSOR_INFO_PHYSICAL_SIZE);
            if (f == null || f.length == 0 || ph == null || f[0] <= 0f) return;
            float tl = Math.max(ph.getWidth(), ph.getHeight()) * 0.5f / f[0], ts = Math.min(ph.getWidth(), ph.getHeight()) * 0.5f / f[0];
            float want = Math.max(sz.getWidth(), sz.getHeight()) / (float) Math.min(sz.getWidth(), sz.getHeight());
            if (want > tl / ts) ts = tl / want; else tl = ts * want; // the stream is a centred crop of the sensor
            if (tl > 0.3f && tl < 1.6f) { camTanLong = tl; camTanShort = ts; }
        } catch (Throwable ignored) { }
    }

    private void createSessionInternal(CameraDevice camera) {
        try {
            List<Surface> targets = new ArrayList<>(2);
            if (reader != null && (wantHands || !wantPassthrough)) targets.add(reader.getSurface());
            Surface pt = passthroughSurface;
            if (wantPassthrough && pt != null && pt.isValid()) targets.add(pt);
            if (targets.isEmpty() && reader != null) targets.add(reader.getSurface());
            if (targets.isEmpty()) return;

            CaptureRequest.Builder req = camera.createCaptureRequest(CameraDevice.TEMPLATE_PREVIEW);
            for (Surface s : targets) req.addTarget(s);
            try {
                if (activeCc != null) {
                    int[] afModes = activeCc.get(CameraCharacteristics.CONTROL_AF_AVAILABLE_MODES);
                    if (afModes != null) {
                        for (int m : afModes) {
                            if (m == CaptureRequest.CONTROL_AF_MODE_CONTINUOUS_VIDEO) {
                                req.set(CaptureRequest.CONTROL_AF_MODE, m);
                                break;
                            }
                        }
                    }
                    Range<Integer>[] fps = activeCc.get(CameraCharacteristics.CONTROL_AE_AVAILABLE_TARGET_FPS_RANGES);
                    if (fps != null) {
                        Range<Integer> bestFps = null;
                        for (Range<Integer> r : fps) {
                            if (r.getUpper() <= 30 && (bestFps == null || r.getUpper() > bestFps.getUpper()
                                    || (r.getUpper().equals(bestFps.getUpper()) && r.getLower() > bestFps.getLower()))) bestFps = r; // steady 30: short exposures, less blur
                        }
                        if (bestFps != null) req.set(CaptureRequest.CONTROL_AE_TARGET_FPS_RANGE, bestFps);
                    }
                }
                req.set(CaptureRequest.CONTROL_AWB_MODE, CaptureRequest.CONTROL_AWB_MODE_AUTO);
                req.set(CaptureRequest.CONTROL_AE_MODE, CaptureRequest.CONTROL_AE_MODE_ON);
            } catch (Throwable ignored) { }

            camera.createCaptureSession(targets, new CameraCaptureSession.StateCallback() {
                @Override public void onConfigured(CameraCaptureSession session) {
                    if (!running) { session.close(); return; }
                    camSess = session;
                    retries = 0;
                    try { session.setRepeatingRequest(req.build(), null, camHandler); }
                    catch (Throwable ignored) { }
                }
                @Override public void onConfigureFailed(CameraCaptureSession session) { retryCamera(camera); }
            }, camHandler);
        } catch (Throwable ignored) { }
    }

    void stop() {
        synchronized (emitLock) { running = false; } // a frame still being processed can no longer show a hand
        try { if (camSess != null) camSess.close(); } catch (Throwable ignored) { }
        camSess = null;
        try { if (camDev != null) camDev.close(); } catch (Throwable ignored) { }
        camDev = null;
        try { if (reader != null) reader.close(); } catch (Throwable ignored) { }
        reader = null;
        if (camThread != null) {
            camThread.quitSafely();
            camThread = null;
        }
        camHandler = null;
        clearHands();
    }

    void release() {
        HandlerThread t = camThread;
        stop();
        try { if (t != null) t.join(400); } catch (InterruptedException ignored) { }
        if (t != null && t.isAlive()) return; // still inside a model; leave the models to the garbage collector
        try { if (detInterp != null) detInterp.close(); } catch (Throwable ignored) { }
        try { if (lmInterp != null) lmInterp.close(); } catch (Throwable ignored) { }
        detInterp = null;
        lmInterp = null;
        mlReady = false;
        mlInitTried = false;
    }

    private static final class PalmDet {
        float score, cx, cy, size, rot;
    }

    private static byte[] copyPlane(ByteBuffer b, byte[] to) {
        ByteBuffer d = b.duplicate();
        d.rewind();
        int n = d.remaining();
        // The last chroma row may be one byte short of a full stride: keep a little slack so sampling never runs over
        if (to.length < n + 4) to = new byte[n + 4];
        d.get(to, 0, n);
        return to;
    }

    private void onImage(ImageReader ir) {
        Image img = null;
        try {
            img = ir.acquireLatestImage();
            if (img == null || !running || !wantHands) return;
            ensureMlInitialized();
            if (!mlReady || detInterp == null || lmInterp == null) return;
            Image.Plane[] pl = img.getPlanes();
            if (pl.length < 3) return;
            Frame f = frame;
            f.w = img.getWidth(); f.h = img.getHeight();
            f.yRow = pl[0].getRowStride(); f.yPix = pl[0].getPixelStride();
            f.uvRow = pl[1].getRowStride(); f.uvPix = pl[1].getPixelStride();
            f.y = copyPlane(pl[0].getBuffer(), f.y);
            f.u = copyPlane(pl[1].getBuffer(), f.u);
            f.v = copyPlane(pl[2].getBuffer(), f.v);
            f.timeNs = img.getTimestamp();
            img.close();
            img = null; // the camera can fill the next image while the models run

            int dispDeg = (displayRot == Surface.ROTATION_90) ? 90
                    : (displayRot == Surface.ROTATION_180) ? 180
                    : (displayRot == Surface.ROTATION_270) ? 270 : 0;
            int rotCw = frontFacing ? (sensorOrientation + dispDeg) % 360 : (sensorOrientation - dispDeg + 360) % 360;
            f.setOrientation(rotCw, frontFacing); // the selfie camera is mirrored so movement feels natural
            f.tanX = f.outW >= f.outH ? camTanLong : camTanShort;
            f.tanY = f.outW >= f.outH ? camTanShort : camTanLong;
            process(f, frontFacing);
        } catch (Throwable t) {
            if (!loggedError) { loggedError = true; android.util.Log.w("MetulasHands", "frame failed", t); }
        } finally {
            if (img != null) img.close();
        }
    }

    /** Tracks both hands in one image and reports them. */
    private void process(Frame f, boolean mirrored) {
        frameCounter++;
        for (HandTrack t : tracks) {
            t.seen = false;
            if (t.active) t.seen = track(t, f, mirrored, t.roiCx, t.roiCy, t.roiSize, t.roiRot);
        }
        // Two tracks on one hand: keep the surer one
        if (tracks[0].seen && tracks[1].seen && dist(tracks[0].roiCx - tracks[1].roiCx, tracks[0].roiCy - tracks[1].roiCy)
                < 0.20f * Math.max(tracks[0].roiSize, tracks[1].roiSize)) {
            (tracks[0].presence >= tracks[1].presence ? tracks[1] : tracks[0]).reset();
        }

        // Look for palms while a hand is missing; with one steady hand every 5th image is enough
        int seen = (tracks[0].seen ? 1 : 0) + (tracks[1].seen ? 1 : 0);
        boolean lost = (tracks[0].active && !tracks[0].seen) || (tracks[1].active && !tracks[1].seen);
        if (seen < 2 && (seen == 0 || lost || frameCounter % 5 == 0)) {
            for (PalmDet pd : runPalmDetector(f)) {
                boolean dup = false;
                for (HandTrack t : tracks)
                    if (t.seen && dist(t.roiCx - pd.cx, t.roiCy - pd.cy) < 0.35f * Math.max(t.roiSize, pd.size)) dup = true;
                if (dup) continue;
                // A hand that was just lost continues where it reappears, with its identity and pinch intact
                HandTrack to = null;
                float best = 1e9f;
                for (HandTrack t : tracks) {
                    if (!t.active || t.seen) continue;
                    float d = dist(t.roiCx - pd.cx, t.roiCy - pd.cy) / Math.max(1f, Math.max(t.roiSize, pd.size));
                    if (d < 0.9f && d < best) { best = d; to = t; }
                }
                if (to == null) for (HandTrack t : tracks) if (!t.active) { to = t; t.reset(); break; }
                if (to != null) to.seen = track(to, f, mirrored, pd.cx, pd.cy, pd.size, pd.rot);
            }
        }
        for (HandTrack t : tracks)
            if (t.active && !t.seen && (!t.confirmed || f.timeNs - t.lastSeenNs > COAST_NS)) t.reset();

        assignSides();
        synchronized (emitLock) {
            if (!running) return;
            for (int h = 0; h < 2; h++) {
                HandTrack t = tracks[0].confirmed && tracks[0].slot == h ? tracks[0] : tracks[1].confirmed && tracks[1].slot == h ? tracks[1] : null;
                if (t != null) listener.onHandLandmarks(h, true, t.wx, t.wy, t.wz, t.outLm, t.pinch, dof6Mode);
                else listener.onHandLandmarks(h, false, 0f, 0f, 0.44f, emptyLm, 0f, dof6Mode);
            }
        }
        if (previewEnabled && previewListener != null && (frameCounter & 1) == 0) renderPreviewPip(f);
    }

    private static float dist(float x, float y) { return (float) Math.sqrt(x * x + y * y); }
    private static float clamp(float v, float a, float b) { return v < a ? a : v > b ? b : v; }

    /** Left or right: the model's opinion plus where the hand is, and neither may flip on a whim. */
    private void assignSides() {
        HandTrack a = tracks[0], b = tracks[1];
        if (a.confirmed && b.confirmed) {
            float dx = b.imgUv[0] - a.imgUv[0];
            float bRight = (b.handVote - a.handVote) + 0.9f * clamp(dx / 0.18f, -1f, 1f); // > 0: b is the right hand
            boolean fresh = a.slot < 0 || b.slot < 0 || a.slot == b.slot;
            boolean want = bRight >= 0f, now = b.slot == 1;
            if (fresh) {
                now = want;
                swapFrames = 0;
            } else if (want != now && Math.abs(bRight) > 0.6f && !a.pinched && !b.pinched) {
                if (++swapFrames > 10) { now = want; swapFrames = 0; }
            } else swapFrames = 0;
            b.slot = now ? 1 : 0;
            a.slot = 1 - b.slot;
            return;
        }
        for (HandTrack t : tracks) {
            if (!t.confirmed) continue;
            int want = Math.abs(t.handVote) > 0.25f ? (t.handVote > 0f ? 1 : 0) : (t.imgUv[0] >= 0.5f ? 1 : 0);
            if (t.slot < 0) t.slot = want;
            else if (want != t.slot && Math.abs(t.handVote) > 0.6f && !t.pinched) {
                if (++t.swapVotes > 12) { t.slot = want; t.swapVotes = 0; }
            } else t.swapVotes = 0;
        }
    }

    private List<PalmDet> runPalmDetector(Frame f) {
        // Letterboxed to a square; everything below stays in upright pixels
        float px = Math.max(f.outW, f.outH) / (float) DET_SIZE;
        float x0 = (f.outW - px * DET_SIZE) * 0.5f, y0 = (f.outH - px * DET_SIZE) * 0.5f;
        f.sample(detFloats, DET_SIZE, DET_SIZE, x0 + px * 0.5f, y0 + px * 0.5f, px, 0f, 0f, px);
        detFloatBuf.rewind();
        detFloatBuf.put(detFloats);
        detInputBuf.rewind();
        Map<Integer, Object> outputs = new HashMap<>(2);
        outputs.put(0, detBoxes);
        outputs.put(1, detScores);
        detInterp.runForMultipleInputsOutputs(new Object[]{detInputBuf}, outputs);

        List<PalmDet> raw = new ArrayList<>(8);
        for (int i = 0; i < NUM_ANCHORS; i++) {
            float logit = detScores[0][i][0];
            if (logit < 0.2f) continue; // score 0.55
            float[] b = detBoxes[0][i];
            float ancX = anchorX[i] * DET_SIZE, ancY = anchorY[i] * DET_SIZE;
            float cx = x0 + (b[0] + ancX) * px, cy = y0 + (b[1] + ancY) * px, box = Math.max(b[2], b[3]) * px;
            float rot = (float) (Math.atan2(b[9] - b[5], b[8] - b[4]) + Math.PI * 0.5); // wrist -> middle knuckle points up
            PalmDet pd = new PalmDet();
            pd.score = logit;
            pd.rot = rot;
            pd.cx = cx + 0.5f * box * (float) Math.sin(rot);
            pd.cy = cy - 0.5f * box * (float) Math.cos(rot);
            pd.size = 2.6f * box;
            if (pd.size > 24f) raw.add(pd);
        }
        raw.sort((p, q) -> Float.compare(q.score, p.score));
        List<PalmDet> kept = new ArrayList<>(2);
        for (PalmDet d : raw) {
            boolean overlap = false;
            for (PalmDet k : kept) if (dist(d.cx - k.cx, d.cy - k.cy) < 0.28f * Math.max(d.size, k.size)) { overlap = true; break; }
            if (!overlap) {
                kept.add(d);
                if (kept.size() >= 2) break;
            }
        }
        return kept;
    }

    private final float[] lmPx = new float[42], tmpPos = new float[2], tmpZ = new float[1];
    private static final int[] ROI_JOINTS = {0, 1, 2, 3, 5, 6, 9, 10, 13, 14, 17, 18};
    private static final int[] PALM_PAIRS = {0, 5, 0, 9, 0, 17, 5, 17};

    /** Runs the landmark model on one crop. Nothing in the track changes unless the result is a believable hand. */
    private boolean track(HandTrack t, Frame f, boolean mirrored, float cx, float cy, float size, float rot) {
        final float cos = (float) Math.cos(rot), sin = (float) Math.sin(rot), px = size / LM_SIZE, half = (LM_SIZE - 1) * 0.5f;
        f.sample(lmFloats, LM_SIZE, LM_SIZE, cx + (-half * cos + half * sin) * px, cy + (-half * sin - half * cos) * px,
                cos * px, sin * px, -sin * px, cos * px);
        lmFloatBuf.rewind();
        lmFloatBuf.put(lmFloats);
        lmInputBuf.rewind();
        Map<Integer, Object> outputs = new HashMap<>(4);
        outputs.put(0, lmImgOut);
        outputs.put(1, lmScoreOut);
        outputs.put(2, lmHandOut);
        outputs.put(3, lmWorldOut);
        lmInterp.runForMultipleInputsOutputs(new Object[]{lmInputBuf}, outputs);

        float presence = lmScoreOut[0][0];
        if (presence < (t.confirmed ? 0.40f : 0.60f)) return false;

        for (int i = 0; i < 21; i++) {
            float lx = (lmImgOut[0][i * 3] - LM_SIZE * 0.5f) * px, ly = (lmImgOut[0][i * 3 + 1] - LM_SIZE * 0.5f) * px;
            lmPx[i * 2] = cx + lx * cos - ly * sin;
            lmPx[i * 2 + 1] = cy + lx * sin + ly * cos;
        }
        // World landmarks: metres, rotated back upright, +X right +Y up +Z toward the viewer, relative to the wrist
        final float[] w = lmWorldOut[0];
        for (int i = 20; i >= 0; i--) {
            float rx = w[i * 3] - w[0], ry = w[i * 3 + 1] - w[1], rz = w[i * 3 + 2] - w[2];
            tmpLm[i * 3] = rx * cos - ry * sin;
            tmpLm[i * 3 + 1] = -(rx * sin + ry * cos);
            tmpLm[i * 3 + 2] = mirrored ? rz : -rz; // selfie view: turned round so the hand reaches into the scene
        }
        float palm = len3(tmpLm, 9, 0);
        if (palm < 0.03f || palm > 0.16f) return false;

        // Distance: known palm size against its size in the image. Comparing the same tilted bones in both cancels foreshortening.
        float world = 0f, seen = 0f, fx = 2f * f.tanX / f.outW, fy = 2f * f.tanY / f.outH;
        for (int i = 0; i < PALM_PAIRS.length; i += 2) {
            int a = PALM_PAIRS[i], b = PALM_PAIRS[i + 1];
            world += dist(tmpLm[a * 3] - tmpLm[b * 3], tmpLm[a * 3 + 1] - tmpLm[b * 3 + 1]);
            seen += dist((lmPx[a * 2] - lmPx[b * 2]) * fx, (lmPx[a * 2 + 1] - lmPx[b * 2 + 1]) * fy);
        }
        if (seen < 0.02f) return false;
        float z = clamp(world * (PALM_M / palm) / seen, 0.22f, 0.62f);

        // Palm centre in the image
        float kx = 0.25f * (lmPx[10] + lmPx[18] + lmPx[26] + lmPx[34]), ky = 0.25f * (lmPx[11] + lmPx[19] + lmPx[27] + lmPx[35]);
        float pu = 0.5f * (lmPx[0] + kx) / f.outW, pv = 0.5f * (lmPx[1] + ky) / f.outH;

        // ---- believable: commit
        float dt = t.active ? clamp((f.timeNs - t.lastNs) * 1e-9f, 0.008f, 0.15f) : 0.033f;
        t.lastNs = t.lastSeenNs = f.timeNs;
        t.presence = presence;
        for (int i = 0; i < 21; i++) {
            t.imgUv[i * 2] = lmPx[i * 2] / f.outW;
            t.imgUv[i * 2 + 1] = lmPx[i * 2 + 1] / f.outH;
        }
        nextRoi(t, f);
        // High score = a right hand in a plain camera image; the selfie image is mirrored, so there it means left
        float vote = mirrored ? 1f - lmHandOut[0][0] * 2f : lmHandOut[0][0] * 2f - 1f;
        t.handVote = t.active ? t.handVote + (vote - t.handVote) * 0.15f : vote;

        updateGestures(t, palm, mirrored);
        // The renderer rebuilds the palm as wrist + half the palm bone, so filter the palm point and derive the wrist from it
        tmpZ[0] = dof6Mode ? z : 0.44f;
        t.depth.gain = t.steady || t.still ? 0.06f : 1f; // closing fingers change the palm's outline, not the distance
        t.depth.push(tmpZ, 0, 1, dt);
        float zz = t.depth.x[0];
        if (dof6Mode) {
            tmpPos[0] = clamp((pu * 2f - 1f) * f.tanX * zz, -0.46f, 0.46f);
            tmpPos[1] = clamp((1f - pv * 2f) * f.tanY * zz - 0.04f, -0.36f, 0.30f);
        } else {
            tmpPos[0] = clamp((pu * 2f - 1f) * 0.36f, -0.32f, 0.32f);
            tmpPos[1] = clamp((1f - pv * 2f) * 0.26f - 0.05f, -0.28f, 0.22f);
        }
        t.pos.gain = t.steady ? 0.45f : 1f; // hold still while a pinch forms, so the click lands where you aimed
        t.pos.push(tmpPos, 0, 2, dt);
        t.shape.push(tmpLm, 0, 3, dt);
        writeOut(t);

        if (!t.active) { t.active = true; t.hits = 0; }
        if (++t.hits >= (presence > 0.85f ? 2 : 3)) t.confirmed = true;
        return true;
    }

    private static float len3(float[] a, int i, int j) {
        float x = a[i * 3] - a[j * 3], y = a[i * 3 + 1] - a[j * 3 + 1], z = a[i * 3 + 2] - a[j * 3 + 2];
        return (float) Math.sqrt(x * x + y * y + z * z);
    }

    /** MediaPipe's next crop: palm joints only, measured along the hand, doubled and nudged toward the fingers. */
    private void nextRoi(HandTrack t, Frame f) {
        float mx = 0.5f * (0.5f * (lmPx[10] + lmPx[26]) + lmPx[18]), my = 0.5f * (0.5f * (lmPx[11] + lmPx[27]) + lmPx[19]);
        float rot = (float) (Math.atan2(my - lmPx[1], mx - lmPx[0]) + Math.PI * 0.5);
        float cos = (float) Math.cos(rot), sin = (float) Math.sin(rot), x0 = 1e9f, x1 = -1e9f, y0 = 1e9f, y1 = -1e9f;
        for (int j : ROI_JOINTS) {
            float x = lmPx[j * 2] * cos + lmPx[j * 2 + 1] * sin, y = -lmPx[j * 2] * sin + lmPx[j * 2 + 1] * cos;
            x0 = Math.min(x0, x); x1 = Math.max(x1, x); y0 = Math.min(y0, y); y1 = Math.max(y1, y);
        }
        float cx = 0.5f * (x0 + x1), cy = 0.5f * (y0 + y1) - 0.1f * (y1 - y0);
        t.roiCx = cx * cos - cy * sin;
        t.roiCy = cx * sin + cy * cos;
        t.roiSize = clamp(2f * Math.max(x1 - x0, y1 - y0), 32f, 1.6f * Math.max(f.outW, f.outH));
        t.roiRot = rot;
    }

    /** Pinch and fist, both with separate on / off limits held for a couple of images. */
    private void updateGestures(HandTrack t, float palm, boolean mirrored) {
        // Measured over many posed hands: the gap in the image tells a pinch far better than the 3D gap, whose depth is a guess.
        // The 3D gap only vetoes fingers that merely line up in the picture.
        float dx = tmpLm[24] - tmpLm[12], dy = tmpLm[25] - tmpLm[13], dz = 0.6f * (tmpLm[26] - tmpLm[14]);
        float r3 = (float) Math.sqrt(dx * dx + dy * dy + dz * dz) / palm;
        float palmPx = Math.max(dist(lmPx[18] - lmPx[0], lmPx[19] - lmPx[1]), dist(lmPx[34] - lmPx[10], lmPx[35] - lmPx[11]) * 1.15f);
        float r2 = dist(lmPx[16] - lmPx[8], lmPx[17] - lmPx[9]) / Math.max(8f, palmPx);

        // Fist: every finger tucked into the palm
        float curl = 0f, cxp = 0.5f * tmpLm[27], cyp = 0.5f * tmpLm[28], czp = 0.5f * tmpLm[29], index = 0f;
        for (int tip = 8; tip <= 20; tip += 4) {
            float x = tmpLm[tip * 3] - cxp, y = tmpLm[tip * 3 + 1] - cyp, z = tmpLm[tip * 3 + 2] - czp;
            float d = (float) Math.sqrt(x * x + y * y + z * z) / palm;
            if (tip == 8) index = d; else curl += d / 3f;
        }
        // Fingers pointing straight away from the camera look short too, but there the thumb stays well clear of them
        boolean tucked = curl < 0.78f && index < 1.0f && (r2 < 0.60f || index < 0.62f), open = curl > 0.95f || index > 1.15f;
        t.fistOn = tucked && !t.pinched ? t.fistOn + 1 : 0;
        t.fistOff = open ? t.fistOff + 1 : 0;
        if (!t.fist && t.fistOn >= 4) t.fist = true;
        else if (t.fist && t.fistOff >= 3) t.fist = false;

        // A hand closing into a fist brings thumb and index together too, but its other fingers close at the same time
        t.curlAvg = t.active ? t.curlAvg + (curl - t.curlAvg) * 0.10f : curl;
        boolean closing = curl < t.curlAvg - 0.22f && curl < 0.95f;
        boolean closed = r2 < (mirrored ? 0.38f : 0.44f) && r3 < 0.80f;
        boolean apart = r2 > 0.56f || r3 > 1.0f;
        t.pinchOn = closed && !tucked && !closing ? t.pinchOn + (r2 < 0.26f ? 2 : 1) : 0; // fingertips clearly together: no need to wait
        t.pinchOff = apart ? t.pinchOff + 1 : 0;
        if (t.fist) t.pinched = false;
        else if (!t.pinched && t.pinchOn >= 2) t.pinched = true;
        else if (t.pinched && (t.pinchOff >= 2 || t.fistRaw(tucked) >= 5)) t.pinched = false;
        // Below 0.62 the renderer sees no click; above 0.30 it already steadies the pointer for the pinch that is coming
        t.pinch = t.pinched ? 1f : t.fist || tucked ? 0f : clamp((0.90f - r2) / 0.46f, 0f, 1f) * 0.55f;
        t.steady = t.pinched || (r2 < 0.70f && !t.fist);
        t.still = t.fist || tucked || closing;
    }

    /** Hand shape for the renderer, which reads its grab button from the last three fingers: straight unless it is a real fist. */
    private void writeOut(HandTrack t) {
        float[] s = t.shape.x, o = t.outLm;
        System.arraycopy(s, 0, o, 0, 63);
        float n = Math.max(1e-4f, len3(s, 9, 0)), fx = (s[27] - s[0]) / n, fy = (s[28] - s[1]) / n, fz = (s[29] - s[2]) / n;
        // Curl along the palm's own normal: bent finger joints are too noisy to give a direction, and a grab would flicker
        float ax = s[15] - s[51], ay = s[16] - s[52], az = s[17] - s[53], side = t.slot == 0 ? 1f : -1f;
        float px = side * (fy * az - fz * ay), py = side * (fz * ax - fx * az), pz = side * (fx * ay - fy * ax);
        float pn = (float) Math.sqrt(px * px + py * py + pz * pz);
        for (int m = 9; m <= 17; m += 4) {
            float bx = s[m * 3], by = s[m * 3 + 1], bz = s[m * 3 + 2];
            for (int k = 1; k <= 3; k++) {
                float a, b; // along the hand, toward the palm
                if (t.fist && pn > 1e-3f) { a = k == 1 ? 0.012f : k == 2 ? -0.013f : -0.023f; b = k == 1 ? 0.038f : k == 2 ? 0.038f : 0.023f; }
                else { a = k == 1 ? 0.042f : k == 2 ? 0.068f : 0.090f; b = 0f; }
                float q = pn > 1e-3f ? b / pn : 0f;
                int i = (m + k) * 3;
                o[i] = bx + a * fx + q * px; o[i + 1] = by + a * fy + q * py; o[i + 2] = bz + a * fz + q * pz;
            }
        }
        // The renderer smooths the pointer again (about 0.1 s behind): lead a moving hand by that much. None while pinching.
        float speed = dist(t.pos.dx[0], t.pos.dx[1]), lead = t.steady || !t.confirmed ? 0f : 0.09f * clamp((speed - 0.03f) / 0.12f, 0f, 1f);
        t.wz = t.depth.x[0];
        t.wx = t.pos.x[0] + clamp(t.pos.dx[0] * lead, -0.05f, 0.05f) - 0.5f * (s[27] - s[0]);
        t.wy = t.pos.x[1] + clamp(t.pos.dx[1] * lead, -0.05f, 0.05f) - 0.5f * (s[28] - s[1]);
        t.wz += 0.5f * (s[29] - s[2]); // the renderer looks down -Z
    }

    private void renderPreviewPip(Frame f) {
        int pw = f.outW >= f.outH ? PIP_LONG : PIP_LONG * f.outW / f.outH, ph = f.outW >= f.outH ? PIP_LONG * f.outH / f.outW : PIP_LONG;
        if (pipBmp == null || pipW != pw || pipH != ph) {
            pipW = pw; pipH = ph;
            pipBmp = Bitmap.createBitmap(pw, ph, Bitmap.Config.ARGB_8888);
            pipBack = Bitmap.createBitmap(pw, ph, Bitmap.Config.ARGB_8888);
            pipPixels = new int[pw * ph];
            pipFloats = new float[pw * ph * 3];
            pipCanvas = new Canvas();
        }
        // Draw into the picture that is not on screen, then swap
        Bitmap b = pipBack; pipBack = pipBmp; pipBmp = b;
        float st = f.outW / (float) pw;
        f.sample(pipFloats, pw, ph, st * 0.5f, st * 0.5f, st, 0f, 0f, st);
        for (int i = 0, p = 0; i < pipPixels.length; i++, p += 3)
            pipPixels[i] = 0xFF000000 | ((int) (pipFloats[p] * 255f) << 16) | ((int) (pipFloats[p + 1] * 255f) << 8) | (int) (pipFloats[p + 2] * 255f);
        b.setPixels(pipPixels, 0, pw, 0, 0, pw, ph);
        pipCanvas.setBitmap(b);
        for (HandTrack t : tracks) {
            if (!t.confirmed) continue;
            pBone.setColor(t.slot == 0 ? 0xEE4DE2FF : 0xEE4CFF96);
            pBone.setAlpha(t.seen ? 238 : 90);
            pJoint.setColor(t.fist ? 0xFFFF9F43 : t.pinched ? 0xFFFFD54F : 0xFFFFFFFF);
            for (int k = 0; k < BONES.length; k += 2)
                pipCanvas.drawLine(t.imgUv[BONES[k] * 2] * pw, t.imgUv[BONES[k] * 2 + 1] * ph, t.imgUv[BONES[k + 1] * 2] * pw, t.imgUv[BONES[k + 1] * 2 + 1] * ph, pBone);
            for (int i = 0; i < 21; i++) pipCanvas.drawCircle(t.imgUv[i * 2] * pw, t.imgUv[i * 2 + 1] * ph, (i == 4 || i == 8) ? 3.2f : 2f, pJoint);
            pipCanvas.drawText(t.slot == 0 ? "L" : "R", clamp(t.imgUv[0] * pw - 4f, 4f, pw - 14f), clamp(t.imgUv[1] * ph + 12f, 14f, ph - 4f), pText);
            if (t.pinched) {
                pPinch.setColor(0xFF0A84FF);
                pipCanvas.drawCircle((t.imgUv[8] + t.imgUv[16]) * 0.5f * pw, (t.imgUv[9] + t.imgUv[17]) * 0.5f * ph, 8f, pPinch);
            }
        }
        PreviewListener pl = previewListener;
        if (pl != null) pl.onPreviewFrame(b);
    }
}
