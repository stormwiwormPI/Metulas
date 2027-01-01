package com.stormwiwormpi.metulas;

import android.app.NativeActivity;
import android.content.Intent;
import android.graphics.Bitmap;
import android.media.projection.MediaProjectionManager;
import android.graphics.BitmapFactory;
import android.os.Bundle;
import android.view.Surface;

import java.io.InputStream;

/**
 * Hosts the native OpenXR renderer (libv40shell.so). Every method below except the lifecycle
 * overrides is called from the native render thread through JNI; the shell itself runs on its own thread,
 * so these only hand data over and never wait for drawing.
 */
public class MainActivity extends NativeActivity {
    volatile Shell shell;

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        if (!AssetVault.verifyIntegrity(this)) {
            super.onCreate(savedInstanceState);
            finishAndRemoveTask();
            android.os.Process.killProcess(android.os.Process.myPid());
            return;
        }
        try {
            if (android.os.Build.VERSION.SDK_INT >= 28 && getWindow() != null) {
                android.view.WindowManager.LayoutParams lp = getWindow().getAttributes();
                lp.layoutInDisplayCutoutMode = android.view.WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES;
                getWindow().setAttributes(lp);
            }
            if (getWindow() != null) getWindow().addFlags(android.view.WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        } catch (Throwable ignored) { }
        shell = new Shell(this);           // must exist before the native thread starts
        super.onCreate(savedInstanceState);
        Shell.startup("activity created");
    }

    static final int REQ_PROJ = 401, REQ_MIC = 402, REQ_PARTY_MIC = 403, REQ_BT_BAT = 404, REQ_CAM_HANDS = 405, REQ_PICK_THUMB = 407, REQ_CAM_PT = 408;
    private volatile String pendingThumbKey;
    volatile boolean pendingProjStart = false;
    volatile boolean phoneMode = false, vrBoxOn = false, camHandsOn = false, handDof6 = true, phonePtOn = false, handPipOn = false;
    volatile boolean gyroOn = true, gazeClickOn = true, hudCollapsed = false, ctrlUiOn = true, aimModeOn = true;
    volatile boolean standingOn = true, leftHandedOn = false, frontCamHands = false, invertDragOn = false;
    volatile boolean btnTrigDown = false, btnTrigLDown = false, btnGripDown = false, btnGripLDown = false, btnADown = false, btnBDown = false, btnTpDown = false;
    int vrBoxPreset = 2; // default: VR Box 2.0
    float vrBoxIpdMm = 63f, vrBoxDistort = 0.14f, vrBoxDistort2 = 0.04f, vrBoxLensScale = 1.00f, vrBoxVertShift = 0.0f, vrBoxLensShape = 0.55f, vrBoxEyeFov = 0.82f;
    float gyroSens = 1.0f;
    boolean phoneReleasing = false;
    static final String[] VR_PRESET_NAMES = {
            "Cardboard v1", "Cardboard v2", "VR Box 2.0", "BoboVR Z4", "Shinecon", "Destek V5", "Gear VR"
    };
    private static final float[][] VR_PRESET_OPTICS = {
            // { ipdMm, k1, k2, lensScale, vertShift, lensShape(0=round..1=wide), eyeFovRad }
            { 60f, 0.24f, 0.10f, 0.78f, 0.00f, 0.00f, 0.68f }, // 0: Google Cardboard v1 (25mm small round)
            { 64f, 0.19f, 0.07f, 0.90f, 0.00f, 0.35f, 0.76f }, // 1: Google Cardboard v2 (34mm medium)
            { 63f, 0.14f, 0.04f, 1.00f, 0.00f, 0.55f, 0.82f }, // 2: VR Box 2.0 (42mm classic)
            { 64f, 0.17f, 0.05f, 1.12f, 0.00f, 0.85f, 0.90f }, // 3: BoboVR Z4 / Z6 (wide 42mm)
            { 63f, 0.15f, 0.04f, 0.96f, 0.00f, 0.60f, 0.80f }, // 4: Shinecon / Generic VR Box (40mm)
            { 65f, 0.20f, 0.06f, 1.16f, 0.00f, 0.95f, 0.95f }, // 5: Destek V5 / Homido (110 deg)
            { 62f, 0.22f, 0.08f, 1.04f, 0.00f, 0.45f, 0.86f }, // 6: Gear VR / Go Shell
    };
    private android.widget.FrameLayout phoneOverlay;
    private boolean phoneOverlayAttached = false;
    private PhoneHud hud;
    private PhoneCamHands phoneCamHands;
    private android.graphics.SurfaceTexture phonePtSt;
    private android.view.Surface phonePtSurf;
    private volatile boolean phonePtFrameAvail = false;
    private final Object phonePtLock = new Object();
    private android.hardware.display.DisplayManager.DisplayListener dispListener;
    private long volDownAt = 0L;
    private boolean volDownLongFired = false;

    static {
        try { System.loadLibrary("v40shell"); } catch (Throwable ignored) { }
    }

    static native void nativeSetStoreHero(int[] rgba, int w, int h);
    static native void nativeSetFrameEnv(float[] f);
    static native void nativeSetFrameSky(int[] argb, int w, int h);
    static native void nativeSetRoomView(float[] f);
    static native void nativeSetDim(float seconds);
    static native void nativeSteamGrab(float[] f);
    static native float[] nativeSteamGrabEnd(int id);
    // Metulas' own boundary (guard.h, Guard.java)
    static native void nativeGuardMode(int mode);
    /** Which rows of a picture changed: first << 32 | last, or -1. The changed rows are copied to `was`. */
    static native long nativeDiff(int[] now, int[] was, int w, int rows);
    static native long nativePack(int[] now, int[] was, int w, int y0, int y1, boolean full, byte[] out);
    static native void nativeGuardDo(int what, float a);
    static native void nativeGuardLook(float[] f);
    static native void nativeGuardSet(float[] xz, boolean circle, float floorY);
    static native float[] nativeGuardPoints();
    static native void nativeGuardState(float[] f);
    private static native void nativeSetVrBox(boolean on);
    private static native void nativeSetVrBoxDistortion(float k1);
    private static native void nativeSetPhoneGyro(boolean on);
    static native void nativeSetPhoneGyroSens(float sens);
    private static native void nativeSetPhoneStanding(boolean standing);
    private static native void nativeSetPhoneLeftHanded(boolean left);
    private static native void nativeSetPhonePassthrough(boolean on);
    private static native void nativeSetPhoneInvertDrag(boolean invert);
    private static native void nativeSetDisplayRotation(int rot);
    private static native void nativeSetVrBoxGazeClick(boolean on);
    private static native void nativeSetVrBoxIpd(float ipdMm);
    private static native void nativeSetVrBoxOptics(float ipdMm, float k1, float k2, float lensScale, float vertShift, float lensShape, float eyeFovRad);
    private static native void nativePhoneHwTrigger(boolean down);
    private static native void nativeSetPhoneCtrlUi(boolean on);
    private static native void nativeSetPhoneAimMode(boolean aimMode);
    private static native void nativePhoneScrollBtn(float dir);
    static native void nativePhoneMoveStick(float x, float y);
    static native void nativeStillGrid(boolean on);
    static native int nativeStillEyes(float[] out);
    static native void nativeStill(java.nio.ByteBuffer rgba, int w, int h, float[] mesh, int nx, int ny);
    static native void nativeAroundFrom(float[] turn);
    static native void nativeAround(byte[] fill, int w, int h, android.hardware.HardwareBuffer[] pics, float[] turns);
    static native int nativeHeadPoses(double[] out);
    static native void nativePhoneLookStick(float x, float y);
    private static native void nativePhoneButtons(boolean trig, boolean grip, boolean btnA, boolean btnB, boolean tpHold);
    private static native void nativePhoneButtonsEx(boolean trigR, boolean trigL, boolean gripR, boolean gripL, boolean btnA, boolean btnB, boolean tpHold);
    private static native void nativeSetPhoneCamHands(boolean on);
    private static native void nativePhoneRecenter();
    private static native void nativePhoneTouch(int action, float nx, float ny);
    private static native void nativePhoneTouchEx(int action, float nx, float ny, int pointers);
    private static native void nativePhoneHandLandmarks(int handIdx, boolean active,
                                                        float wx, float wy, float wz,
                                                        float[] lm63, float pinch, boolean is6Dof);

    /**
     * Called by native android_main BEFORE touching libopenxr_loader.so.
     * Returns true ONLY on real standalone VR HMDs (Quest 1/2/Pro/3/3S, Pico, Vive XR, Android XR HMD).
     * Never returns true for regular Android phones/tablets (even if they have Google Cardboard / Daydream / ARCore),
     * preventing phones from accidentally launching stretched Cardboard OpenXR stereo with no mobile UI!
     */
    public boolean hasOpenXrRuntime() {
        try {
            android.content.pm.PackageManager pm = getPackageManager();
            if (pm != null) {
                String[] hmdPkgs = {
                        "com.oculus.vrruntimeservice", "com.oculus.systemdriver",
                        "com.pico.openxr", "com.bytedance.xr", "com.pvr.vrservice",
                        "com.htc.vr.core", "com.htc.vrs.launcher"
                };
                for (String p : hmdPkgs) {
                    try { if (pm.getPackageInfo(p, 0) != null) return true; } catch (Throwable ignored) { }
                }
                // Standalone Android XR HMD (never a telephony smartphone!)
                boolean isPhone = pm.hasSystemFeature(android.content.pm.PackageManager.FEATURE_TELEPHONY);
                if (!isPhone && pm.hasSystemFeature("android.software.xr.api.openxr")) return true;
            }
            String id = ((android.os.Build.MANUFACTURER != null ? android.os.Build.MANUFACTURER : "") + " "
                    + (android.os.Build.BRAND != null ? android.os.Build.BRAND : "") + " "
                    + (android.os.Build.MODEL != null ? android.os.Build.MODEL : "")).toLowerCase(java.util.Locale.ROOT);
            if (id.contains("oculus") || id.contains("quest") || id.contains("pico")) return true;
        } catch (Throwable ignored) { }
        return false;
    }

    private void syncDisplayRotation() {
        try {
            int rot = android.view.Surface.ROTATION_90;
            android.view.Display d = (android.os.Build.VERSION.SDK_INT >= 30) ? getDisplay() : null;
            if (d == null && getWindowManager() != null) d = getWindowManager().getDefaultDisplay();
            if (d != null) rot = d.getRotation();
            nativeSetDisplayRotation(rot);
            if (phoneCamHands != null) phoneCamHands.setDisplayRotation(rot);
        } catch (Throwable ignored) { }
    }

    void requestBluetoothBatteryPermission() {
        if (android.os.Build.VERSION.SDK_INT < 31) return;
        runOnUiThread(() -> {
            if (checkSelfPermission(android.Manifest.permission.BLUETOOTH_CONNECT) != android.content.pm.PackageManager.PERMISSION_GRANTED) {
                Shell.pauseMetaForSystemDialog(25_000);
                requestPermissions(new String[]{android.Manifest.permission.BLUETOOTH_CONNECT}, REQ_BT_BAT);
            }
        });
    }

    void requestPartyMicPermission() {
        runOnUiThread(() -> {
            if (checkSelfPermission(android.Manifest.permission.RECORD_AUDIO) != android.content.pm.PackageManager.PERMISSION_GRANTED) {
                Shell.pauseMetaForSystemDialog(30_000);
                requestPermissions(new String[]{android.Manifest.permission.RECORD_AUDIO}, REQ_PARTY_MIC);
            }
        });
    }

    void requestPickThumb(final String key) {
        pendingThumbKey = key;
        runOnUiThread(() -> {
            try {
                Shell.pauseMetaForSystemDialog(60_000);
                Intent i = new Intent(Intent.ACTION_OPEN_DOCUMENT);
                i.addCategory(Intent.CATEGORY_OPENABLE);
                i.setType("image/*");
                startActivityForResult(i, REQ_PICK_THUMB);
            } catch (Throwable e) {
                if (shell != null) shell.post(() -> shell.showToast("System image picker isn't available on this headset."));
            }
        });
    }

    void requestProjectionRecording() {
        runOnUiThread(() -> {
            Shell.pauseMetaForSystemDialog(30_000);
            if (checkSelfPermission(android.Manifest.permission.RECORD_AUDIO) != android.content.pm.PackageManager.PERMISSION_GRANTED) {
                requestPermissions(new String[]{android.Manifest.permission.RECORD_AUDIO}, REQ_MIC);
                return;
            }
            MediaProjectionManager mpm = (MediaProjectionManager) getSystemService(MEDIA_PROJECTION_SERVICE);
            startActivityForResult(CaptureService.ask(mpm), REQ_PROJ);
        });
    }

    @Override
    public void onRequestPermissionsResult(int req, String[] perms, int[] res) {
        super.onRequestPermissionsResult(req, perms, res);
        if (req == REQ_MIC) {
            Shell.pauseMetaForSystemDialog(30_000);
            MediaProjectionManager mpm = (MediaProjectionManager) getSystemService(MEDIA_PROJECTION_SERVICE);
            startActivityForResult(CaptureService.ask(mpm), REQ_PROJ);
        } else if (req == REQ_PARTY_MIC) {
            PartyService.updateNotification(this);
        } else if (req == REQ_BT_BAT && shell != null) {
            shell.post(shell::refreshControllerBattery);
        } else if (req == REQ_CAM_HANDS) {
            if (res.length > 0 && res[0] == android.content.pm.PackageManager.PERMISSION_GRANTED) {
                enableCamHands(true, handDof6);
            } else {
                selectInputMode(1); // back to buttons, or there would be nothing left to click with
                if (shell != null) shell.post(() -> shell.showToast("Hand tracking needs camera access. You can allow it in the phone's app settings."));
            }
        } else if (req == REQ_CAM_PT) {
            if (res.length > 0 && res[0] == android.content.pm.PackageManager.PERMISSION_GRANTED) {
                enablePhonePassthrough(true);
            }
        } else if (req == 203 && shell != null) {
            if (res.length > 0 && res[0] == android.content.pm.PackageManager.PERMISSION_GRANTED) {
                shell.post(shell::retryPendingVoiceInput);
            }
        }
    }

    /** Sleek multi-touch virtual analog thumbstick for mobile walking (MOVE) and looking/scrolling (LOOK). */
    void syncPhoneButtons() {
        nativePhoneButtonsEx(btnTrigDown, btnTrigLDown, btnGripDown, btnGripLDown, btnADown, btnBDown, btnTpDown);
    }

    void pushVrBoxOptics() {
        nativeSetVrBoxOptics(vrBoxIpdMm, vrBoxDistort, vrBoxDistort2, vrBoxLensScale, vrBoxVertShift, vrBoxLensShape, vrBoxEyeFov);
        try {
            getSharedPreferences("v40shell", MODE_PRIVATE).edit()
                    .putInt("vrbox_preset", vrBoxPreset)
                    .putFloat("vrbox_ipd", vrBoxIpdMm)
                    .putFloat("vrbox_k1", vrBoxDistort)
                    .putFloat("vrbox_scale", vrBoxLensScale)
                    .putFloat("vrbox_vert", vrBoxVertShift)
                    .apply();
        } catch (Throwable ignored) { }
    }

    void applyVrBoxPreset(int idx, boolean announce) {
        if (idx < 0 || idx >= VR_PRESET_OPTICS.length) idx = 2;
        vrBoxPreset = idx;
        float[] p = VR_PRESET_OPTICS[idx];
        vrBoxIpdMm = p[0];
        vrBoxDistort = p[1];
        vrBoxDistort2 = p[2];
        vrBoxLensScale = p[3];
        vrBoxVertShift = p[4];
        vrBoxLensShape = p[5];
        vrBoxEyeFov = p[6];
        pushVrBoxOptics();
        refreshAllMobileUiStates();
        if (announce && shell != null) {
            final String nm = VR_PRESET_NAMES[idx];
            shell.post(() -> shell.showToast("VR Headset Optics: " + nm + " (" + Math.round(vrBoxLensScale * 100f) + "% lens)"));
        }
    }

    /**
     * Attaches phoneOverlay as a real WindowManager TYPE_APPLICATION_PANEL sub-window.
     * CRITICAL: NativeActivity calls getWindow().takeSurface(this), which causes ViewRootImpl to skip
     * drawing any addContentView() children! A TYPE_APPLICATION_PANEL sub-window gets its own composited
     * hardware Surface ON TOP of the NativeActivity EGL surface with zero permissions required!
     */
    private void attachPhoneOverlayWindow() {
        if (phoneOverlay == null || phoneOverlayAttached || isFinishing() || isDestroyed()) return;
        android.view.View decor = getWindow() != null ? getWindow().getDecorView() : null;
        if (decor == null) return;
        android.os.IBinder tok = decor.getWindowToken();
        if (tok == null) {
            decor.postDelayed(this::attachPhoneOverlayWindow, 40);
            return;
        }
        try {
            android.view.WindowManager.LayoutParams lp = new android.view.WindowManager.LayoutParams(
                    android.view.WindowManager.LayoutParams.MATCH_PARENT,
                    android.view.WindowManager.LayoutParams.MATCH_PARENT,
                    android.view.WindowManager.LayoutParams.TYPE_APPLICATION_PANEL,
                    android.view.WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE
                            | android.view.WindowManager.LayoutParams.FLAG_LAYOUT_IN_SCREEN
                            | android.view.WindowManager.LayoutParams.FLAG_LAYOUT_NO_LIMITS,
                    android.graphics.PixelFormat.TRANSLUCENT);
            lp.token = tok;
            lp.gravity = android.view.Gravity.TOP | android.view.Gravity.START;
            if (android.os.Build.VERSION.SDK_INT >= 28) {
                lp.layoutInDisplayCutoutMode = android.view.WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES;
            }
            getWindowManager().addView(phoneOverlay, lp);
            phoneOverlayAttached = true;
        } catch (Throwable ignored) { }
    }

    private void detachPhoneOverlayWindow() {
        if (phoneOverlay != null && phoneOverlayAttached) {
            try { getWindowManager().removeViewImmediate(phoneOverlay); } catch (Throwable ignored) { }
            phoneOverlayAttached = false;
        }
    }

    private WindowSetup windows;
    WindowSetup windows() { if (windows == null) windows = new WindowSetup(this); return windows; }

    public void setPhoneMode(boolean on) {
        phoneMode = on;
        if (shell != null) shell.setPhoneMode(on);
        new Thread(() -> PhoneVr.note(getApplicationContext(), on), "metulas-vr-offer").start();
        if (on) windows().quiet();
        if (!on) return;
        runOnUiThread(() -> {
            if (isFinishing() || isDestroyed() || phoneOverlay != null) return;
            try {
                applyImmersiveFullscreen();
                syncDisplayRotation();
                // Restore saved Android VR Box / Cardboard headset profile & optics
                try {
                    android.content.SharedPreferences sp = getSharedPreferences("v40shell", MODE_PRIVATE);
                    vrBoxPreset = Math.max(0, Math.min(VR_PRESET_OPTICS.length - 1, sp.getInt("vrbox_preset", 2)));
                    float[] pr = VR_PRESET_OPTICS[vrBoxPreset];
                    vrBoxIpdMm = sp.getFloat("vrbox_ipd", pr[0]);
                    vrBoxDistort = sp.getFloat("vrbox_k1", pr[1]);
                    vrBoxDistort2 = pr[2];
                    vrBoxLensScale = sp.getFloat("vrbox_scale", pr[3]);
                    vrBoxVertShift = sp.getFloat("vrbox_vert", pr[4]);
                    vrBoxLensShape = pr[5];
                    vrBoxEyeFov = pr[6];
                } catch (Throwable ignored) { }
                // Guarantee VR Box mode is OFF by default and Mobile Controller UI is ON by default!
                vrBoxOn = false;
                ctrlUiOn = !getSharedPreferences("phone_hud", MODE_PRIVATE).getBoolean("touch", false);
                nativeSetVrBox(false);
                nativeSetPhoneCtrlUi(ctrlUiOn);
                nativeSetPhoneGyro(gyroOn);
                nativeSetVrBoxGazeClick(gazeClickOn);
                nativeSetVrBoxOptics(vrBoxIpdMm, vrBoxDistort, vrBoxDistort2, vrBoxLensScale, vrBoxVertShift, vrBoxLensShape, vrBoxEyeFov);

                try {
                    android.hardware.display.DisplayManager dm = (android.hardware.display.DisplayManager) getSystemService(DISPLAY_SERVICE);
                    if (dm != null && dispListener == null) {
                        dispListener = new android.hardware.display.DisplayManager.DisplayListener() {
                            @Override public void onDisplayAdded(int id) { }
                            @Override public void onDisplayRemoved(int id) { }
                            @Override public void onDisplayChanged(int id) { syncDisplayRotation(); }
                        };
                        dm.registerDisplayListener(dispListener, new android.os.Handler(android.os.Looper.getMainLooper()));
                    }
                } catch (Throwable ignored) { }

                phoneOverlay = new android.widget.FrameLayout(this);
                phoneOverlay.setBackgroundColor(0x00000000);
                phoneOverlay.setOnTouchListener((v, ev) -> {
                    if (hud != null && hud.overlayTouch(ev)) return false;
                    int w = Math.max(1, v.getWidth()), h = Math.max(1, v.getHeight());
                    int act = ev.getActionMasked();
                    int mapped;
                    if (act == android.view.MotionEvent.ACTION_DOWN) mapped = 0;
                    else if (act == android.view.MotionEvent.ACTION_MOVE) mapped = 2;
                    else if (act == android.view.MotionEvent.ACTION_POINTER_DOWN || act == android.view.MotionEvent.ACTION_POINTER_UP) mapped = 3;
                    else mapped = 1;
                    int cnt = ev.getPointerCount();
                    float x = ev.getX(), y = ev.getY();
                    if (act == android.view.MotionEvent.ACTION_POINTER_UP && cnt == 2) {
                        int keep = (ev.getActionIndex() == 0) ? 1 : 0;
                        x = ev.getX(keep);
                        y = ev.getY(keep);
                        cnt = 1;
                    } else if (cnt >= 2) {
                        x = 0.5f * (ev.getX(0) + ev.getX(1));
                        y = 0.5f * (ev.getY(0) + ev.getY(1));
                    }
                    nativePhoneTouchEx(mapped, x / w, y / h, cnt);
                    return true;
                });

                hud = new PhoneHud(this, phoneOverlay);

                // Respect display cutouts / notches
                phoneOverlay.setOnApplyWindowInsetsListener((v, insets) -> {
                    try {
                        int l = 0, t = 0, r = 0, b = 0;
                        if (android.os.Build.VERSION.SDK_INT >= 28 && insets.getDisplayCutout() != null) {
                            android.view.DisplayCutout dc = insets.getDisplayCutout();
                            l = dc.getSafeInsetLeft(); t = dc.getSafeInsetTop();
                            r = dc.getSafeInsetRight(); b = dc.getSafeInsetBottom();
                        }
                        v.setPadding(l, t, r, b);
                    } catch (Throwable ignored) { }
                    return insets;
                });

                attachPhoneOverlayWindow();
            } catch (Throwable ignored) { }
        });
    }

    private void applyImmersiveFullscreen() {
        try {
            android.view.View decor = getWindow().getDecorView();
            if (decor != null) {
                decor.setSystemUiVisibility(android.view.View.SYSTEM_UI_FLAG_LAYOUT_STABLE
                        | android.view.View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION
                        | android.view.View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN
                        | android.view.View.SYSTEM_UI_FLAG_FULLSCREEN
                        | android.view.View.SYSTEM_UI_FLAG_HIDE_NAVIGATION
                        | android.view.View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY);
            }
        } catch (Throwable ignored) { }
    }

    void selectInputMode(int mode) {
        // 0=Touch, 1=Controller, 2=Hands 6DoF, 3=Hands 3DoF
        if (mode == 0) {
            ctrlUiOn = false;
            nativeSetPhoneCtrlUi(false);
            enableCamHands(false, handDof6);
            if (shell != null) shell.post(() -> shell.showToast("Touch Mode — tap menus directly & drag to look"));
        } else if (mode == 1) {
            ctrlUiOn = true;
            nativeSetPhoneCtrlUi(true);
            enableCamHands(false, handDof6);
            if (shell != null) shell.post(() -> shell.showToast("On-screen controller on"));
        } else if (mode == 2 || mode == 3) {
            handDof6 = (mode == 2);
            ctrlUiOn = false;
            nativeSetPhoneCtrlUi(false);
            if (checkSelfPermission(android.Manifest.permission.CAMERA) != android.content.pm.PackageManager.PERMISSION_GRANTED) {
                requestPermissions(new String[]{android.Manifest.permission.CAMERA}, REQ_CAM_HANDS);
            } else {
                enableCamHands(true, handDof6);
            }
        }
        refreshAllMobileUiStates();
    }

    void cycleVrHandsMode() {
        if (!camHandsOn) {
            handDof6 = true;
            if (checkSelfPermission(android.Manifest.permission.CAMERA) != android.content.pm.PackageManager.PERMISSION_GRANTED) {
                requestPermissions(new String[]{android.Manifest.permission.CAMERA}, REQ_CAM_HANDS);
            } else {
                enableCamHands(true, true);
            }
        } else if (handDof6) {
            enableCamHands(true, false);
        } else {
            enableCamHands(false, true);
        }
        refreshAllMobileUiStates();
    }

    void refreshAllMobileUiStates() {
        if (hud != null) hud.refresh();
    }

    /** Hands the saved phone settings to the renderer. */
    void applyPhoneSettings() {
        nativeSetPhoneGyro(gyroOn);
        nativeSetPhoneGyroSens(gyroSens);
        nativeSetVrBoxGazeClick(gazeClickOn);
        nativeSetPhoneAimMode(aimModeOn);
        nativeSetPhoneStanding(standingOn);
        nativeSetPhoneLeftHanded(leftHandedOn);
        nativeSetPhoneInvertDrag(invertDragOn);
    }

    void recenterPhone() {
        syncDisplayRotation();
        nativePhoneRecenter();
    }

    private void onPhoneHand(int h, boolean active, float x, float y, float z, float[] lm, float pinch, boolean dof6) {
        nativePhoneHandLandmarks(h, active, x, y, z, lm, pinch, dof6);
        PhoneHud q = hud;
        if (q != null) q.hand(h, active);
    }

    private void showHandPreview(android.graphics.Bitmap bmp) {
        runOnUiThread(() -> { if (hud != null && handPipOn && camHandsOn) hud.preview(bmp); });
    }

    void toggleHandsCameraSide() {
        frontCamHands = !frontCamHands;
        if (frontCamHands && phonePtOn) {
            // AR Passthrough requires rear camera; switch AR off when using selfie hand tracking
            phonePtOn = false;
            nativeSetPhonePassthrough(false);
        }
        if (phoneCamHands != null) phoneCamHands.setFrontCamera(frontCamHands);
        refreshAllMobileUiStates();
        if (shell != null) shell.post(() -> shell.showToast(frontCamHands
                ? "Hand Tracking: Front Selfie Camera"
                : "Hand Tracking: Rear Camera (VR Box)"));
    }

    void toggleInvertDrag() {
        invertDragOn = !invertDragOn;
        nativeSetPhoneInvertDrag(invertDragOn);
        refreshAllMobileUiStates();
        if (shell != null) shell.post(() -> shell.showToast(invertDragOn ? "Screen Drag: Inverted (FPS)" : "Screen Drag: Natural 1:1"));
    }

    void toggleStanding() {
        standingOn = !standingOn;
        nativeSetPhoneStanding(standingOn);
        refreshAllMobileUiStates();
        if (shell != null) shell.post(() -> shell.showToast(standingOn ? "Standing Height (1.55m)" : "Seated Height (1.18m)"));
    }

    void toggleLeftHanded() {
        leftHandedOn = !leftHandedOn;
        nativeSetPhoneLeftHanded(leftHandedOn);
        refreshAllMobileUiStates();
        if (shell != null) shell.post(() -> shell.showToast(leftHandedOn ? "Left-Handed Controller" : "Right-Handed Controller"));
    }

    void toggleHandPip() {
        handPipOn = !handPipOn;
        if (phoneCamHands != null) {
            phoneCamHands.setPreview(handPipOn && camHandsOn, this::showHandPreview);
        }
        refreshAllMobileUiStates();
    }

    void togglePhonePassthrough() {
        if (!phonePtOn) {
            if (checkSelfPermission(android.Manifest.permission.CAMERA) != android.content.pm.PackageManager.PERMISSION_GRANTED) {
                requestPermissions(new String[]{android.Manifest.permission.CAMERA}, REQ_CAM_PT);
                return;
            }
            enablePhonePassthrough(true);
        } else {
            enablePhonePassthrough(false);
        }
    }

    private void enablePhonePassthrough(boolean on) {
        phonePtOn = on;
        if (on && frontCamHands) {
            frontCamHands = false;
            if (phoneCamHands != null) phoneCamHands.setFrontCamera(false);
        }
        nativeSetPhonePassthrough(on);
        ensurePhoneCamHands();
        if (phonePtSurf != null) phoneCamHands.setPassthroughSurface(phonePtSurf);
        phoneCamHands.setModes(camHandsOn, phonePtOn);
        refreshAllMobileUiStates();
        if (shell != null) shell.post(() -> shell.showToast(on ? "Phone AR Passthrough ON — real world behind 3D menus!" : "AR Passthrough OFF"));
    }

    public void initPhonePtTex(int texId) {
        synchronized (phonePtLock) {
            try {
                if (phonePtSurf != null) { phonePtSurf.release(); phonePtSurf = null; }
                if (phonePtSt != null) { phonePtSt.release(); phonePtSt = null; }
                phonePtSt = new android.graphics.SurfaceTexture(texId);
                phonePtSt.setDefaultBufferSize(640, 480);
                phonePtSt.setOnFrameAvailableListener(st -> phonePtFrameAvail = true);
                phonePtSurf = new android.view.Surface(phonePtSt);
                if (phoneCamHands != null) phoneCamHands.setPassthroughSurface(phonePtSurf);
            } catch (Throwable ignored) { }
        }
    }

    public boolean onPhonePtTick(float[] mat16) {
        synchronized (phonePtLock) {
            if (phonePtSt == null) return false;
            try {
                if (phonePtFrameAvail) {
                    phonePtFrameAvail = false;
                    phonePtSt.updateTexImage();
                }
                phonePtSt.getTransformMatrix(mat16);
                return true;
            } catch (Throwable ignored) {
                return false;
            }
        }
    }

    private void ensurePhoneCamHands() {
        if (phoneCamHands == null) {
            phoneCamHands = new PhoneCamHands(this, this::onPhoneHand);
            phoneCamHands.set6Dof(handDof6);
            phoneCamHands.setFrontCamera(frontCamHands);
            if (phonePtSurf != null) phoneCamHands.setPassthroughSurface(phonePtSurf);
        }
    }

    void toggleAimMode() {
        aimModeOn = !aimModeOn;
        nativeSetPhoneAimMode(aimModeOn);
        refreshAllMobileUiStates();
        if (shell != null) shell.post(() -> shell.showToast(aimModeOn
                ? "Right Stick: Aim Controller — pull TRIGGER to click!"
                : "Right Stick: Look Around & Scroll"));
    }

    void toggleGyro() {
        gyroOn = !gyroOn;
        syncDisplayRotation();
        nativeSetPhoneGyro(gyroOn);
        refreshAllMobileUiStates();
        if (shell != null) shell.post(() -> shell.showToast(gyroOn ? "Gyroscope ON" : "Gyroscope OFF — use drag or LOOK stick"));
    }

    void toggleVrGaze() {
        gazeClickOn = !gazeClickOn;
        nativeSetVrBoxGazeClick(gazeClickOn);
        refreshAllMobileUiStates();
        if (shell != null) shell.post(() -> shell.showToast(gazeClickOn ? "VR Box Gaze Dwell-Click ON" : "Gaze Click OFF — tap screen or press Vol+"));
    }

    void adjustVrIpd(float delta) {
        vrBoxIpdMm = Math.max(52f, Math.min(76f, vrBoxIpdMm + delta));
        pushVrBoxOptics();
        refreshAllMobileUiStates();
    }

    void toggleVrBox() {
        vrBoxOn = !vrBoxOn;
        if (hud != null) hud.openSheet(false);
        syncDisplayRotation();
        if (vrBoxOn) {
            gyroOn = true;
            if (frontCamHands) {
                frontCamHands = false;
                if (phoneCamHands != null) phoneCamHands.setFrontCamera(false);
            }
        }
        nativeSetVrBox(vrBoxOn);
        refreshAllMobileUiStates();
        if (vrBoxOn && shell != null) {
            shell.post(() -> shell.showToast("Viewer mode. Look to aim, volume up to click. Touch the top edge to bring the buttons back."));
        }
    }

    void enableCamHands(boolean on, boolean is6Dof) {
        camHandsOn = on;
        handDof6 = is6Dof;
        nativeSetPhoneCamHands(on);
        ensurePhoneCamHands();
        phoneCamHands.set6Dof(is6Dof);
        phoneCamHands.setPreview(handPipOn && on, this::showHandPreview);
        syncDisplayRotation();
        phoneCamHands.setModes(camHandsOn, phonePtOn);
        refreshAllMobileUiStates();
        if (on && shell != null) {
            shell.post(() -> shell.showToast("Hand tracking on. Pinch to click, make a fist to grab."));
        }
    }

    @Override
    protected void onActivityResult(int req, int res, Intent data) {
        super.onActivityResult(req, res, data);
        if (req == REQ_PROJ) {
            if (res == RESULT_OK && data != null) {
                CaptureService.cachedCode = res;
                CaptureService.cachedData = data;
                if (pendingProjStart) {
                    pendingProjStart = false;
                    shell.post(() -> shell.startProjectionRecording());
                }
            } else {
                pendingProjStart = false;
                shell.post(() -> shell.onProjectionDenied());
            }
        } else if (req == REQ_PICK_THUMB) {
            final String key = pendingThumbKey;
            pendingThumbKey = null;
            if (res == RESULT_OK && data != null && data.getData() != null && key != null && shell != null) {
                final android.net.Uri uri = data.getData();
                shell.post(() -> shell.onThumbPicked(key, uri));
            }
        }
    }

    @Override
    protected void onNewIntent(Intent intent) {
        super.onNewIntent(intent);
        setIntent(intent);
        overridePendingTransition(0, 0);
        if (shell != null) shell.onNewIntent(intent);
    }

    @Override
    public void onConfigurationChanged(android.content.res.Configuration newConfig) {
        super.onConfigurationChanged(newConfig);
        if (phoneMode) {
            applyImmersiveFullscreen();
            syncDisplayRotation();
        }
    }

    @Override
    public boolean dispatchKeyEvent(android.view.KeyEvent ev) {
        if (phoneMode && shell != null) {
            int code = ev.getKeyCode();
            int act = ev.getAction();
            if (code == android.view.KeyEvent.KEYCODE_BACK) {
                if (act == android.view.KeyEvent.ACTION_UP && (hud == null || !hud.back())) backButton();
                return true;
            }
            // VR Box & Bluetooth Gamepad / VR Remote controls
            if (code == android.view.KeyEvent.KEYCODE_BUTTON_A
                    || code == android.view.KeyEvent.KEYCODE_DPAD_CENTER
                    || code == android.view.KeyEvent.KEYCODE_ENTER
                    || (vrBoxOn && code == android.view.KeyEvent.KEYCODE_VOLUME_UP)) {
                if (act == android.view.KeyEvent.ACTION_DOWN) nativePhoneHwTrigger(true);
                else if (act == android.view.KeyEvent.ACTION_UP) nativePhoneHwTrigger(false);
                return true;
            }
            if (code == android.view.KeyEvent.KEYCODE_BUTTON_B) {
                if (act == android.view.KeyEvent.ACTION_UP) backButton();
                return true;
            }
            if (code == android.view.KeyEvent.KEYCODE_BUTTON_START
                    || code == android.view.KeyEvent.KEYCODE_BUTTON_Y
                    || code == android.view.KeyEvent.KEYCODE_MENU) {
                if (act == android.view.KeyEvent.ACTION_UP) menuButton();
                return true;
            }
            if (vrBoxOn && code == android.view.KeyEvent.KEYCODE_VOLUME_DOWN) {
                if (act == android.view.KeyEvent.ACTION_DOWN) {
                    if (ev.getRepeatCount() == 0) { volDownAt = android.os.SystemClock.uptimeMillis(); volDownLongFired = false; }
                    else if (!volDownLongFired && android.os.SystemClock.uptimeMillis() - volDownAt > 450) {
                        volDownLongFired = true;
                        menuButton();
                    }
                } else if (act == android.view.KeyEvent.ACTION_UP) {
                    if (!volDownLongFired) backButton();
                }
                return true;
            }
        }
        return super.dispatchKeyEvent(ev);
    }

    @Override
    protected void onResume() {
        super.onResume();
        overridePendingTransition(0, 0);
        if (shell != null) shell.onResume();
        if (phoneMode) {
            applyImmersiveFullscreen();
            syncDisplayRotation();
            if (phoneOverlay != null) {
                attachPhoneOverlayWindow();
                phoneOverlay.setVisibility(android.view.View.VISIBLE);
            }
        }
        if ((camHandsOn || phonePtOn) && phoneCamHands != null) phoneCamHands.setModes(camHandsOn, phonePtOn);
    }

    @Override
    protected void onPause() {
        if (hud != null) hud.releaseAll();
        if (phoneOverlay != null) phoneOverlay.setVisibility(android.view.View.GONE);
        if (phoneCamHands != null) phoneCamHands.stop();
        if (shell != null) shell.onPause();
        super.onPause();
    }

    @Override
    public void onTrimMemory(int level) {
        super.onTrimMemory(level);
        if (shell != null) shell.onTrimMemory(level);
    }

    /** Whatever ends Metulas shows up in the log by name (Meta's platform library once did this on every start of some headsets). */
    @Override
    public void finish() {
        android.util.Log.w("Metulas", "closing, asked by", new Throwable());
        super.finish();
    }

    @Override
    protected void onDestroy() {
        if (phoneCamHands != null) { phoneCamHands.release(); phoneCamHands = null; }
        synchronized (phonePtLock) {
            try { if (phonePtSurf != null) phonePtSurf.release(); } catch (Throwable ignored) { }
            try { if (phonePtSt != null) phonePtSt.release(); } catch (Throwable ignored) { }
            phonePtSurf = null; phonePtSt = null;
        }
        detachPhoneOverlayWindow();
        try {
            if (dispListener != null) {
                android.hardware.display.DisplayManager dm = (android.hardware.display.DisplayManager) getSystemService(DISPLAY_SERVICE);
                if (dm != null) dm.unregisterDisplayListener(dispListener);
                dispListener = null;
            }
        } catch (Throwable ignored) { }
        boolean fin = isFinishing();
        if (fin) ReturnService.mainClosing(this);
        if (shell != null) shell.release(fin);
        super.onDestroy();
    }

    // ---- another menu version, without closing the app ----
    private final java.util.concurrent.ConcurrentLinkedQueue<Runnable> glJobs = new java.util.concurrent.ConcurrentLinkedQueue<>();
    private volatile int webXrTex;

    void switchMenu() {
        final Shell old = shell;
        Shell.replace(this, old, now -> {
            shell = now;
            glJobs.add(() -> { old.releaseGl(); now.initWebXrTex(webXrTex); });
            OverlayActivity ov = old.overlayAct;
            if (ov != null) ov.menuSwitched(now);
        });
    }

    // ---- JNI entry points (render thread) ----
    public float[] panelSpecs() { return shell.panelSpecs(); }
    public float[] frame(float dt, float yaw) {
        for (Runnable r; (r = glJobs.poll()) != null; ) try { r.run(); } catch (Throwable e) { android.util.Log.w("Metulas", "gl job", e); }
        return shell.renderFrame(dt, yaw);
    }
    /** Render thread, once per frame: 0 nothing, 1 film, 2 picture sheet (see GpuVideo.OUT). */
    public int onGpuLayer(int extTex, boolean srgb, float[] f) {
        Shell sh = shell;
        try { return sh == null ? 0 : sh.gpuVideo.tick(extTex, srgb, f); } catch (Throwable t) { return 0; }
    }
    /** Render thread, once per frame: the surfaces of Valve's menu pages (see SteamUi.tick). */
    public int onSteamLayers(int extTex, boolean srgb, float[] f) {
        Shell sh = shell;
        SteamUi u = sh == null ? null : sh.steamUi;
        try { return u == null ? 0 : u.tick(extTex, srgb, f); } catch (Throwable t) { return 0; }
    }
    public int pointer(int panel, float x, float y, boolean trigger, float scroll) { return shell.renderPointer(panel, x, y, trigger, scroll); }
    public void menuButton() { shell.post(shell::menuButton); }
    public void backButton() { shell.post(shell::back); }
    /** The sticks (left x y, right x y), A and X (1, 2) and the hand that points, while a menu is open. */
    public void padSticks(float x0, float y0, float x1, float y1, int buttons, int hand) { shell.nav.sticks(x0, y0, x1, y1, buttons, hand); }
    public void padButton(int b) { shell.post(() -> shell.pad(b)); }
    public int takeUploads(int[] rows) { return shell.takeUploads(rows); }
    public int[] frontPixels(int panel) { return shell.front[panel]; }
    public void onEnvThumb(int i, byte[] rgba, int w, int h) { shell.post(() -> shell.onEnvThumb(i, rgba, w, h)); }
    public int initialEnv() { return shell.envIndex(); }
    public String envPath(int i) { return shell.envPath(i); }
    public void setPassthroughAvailable(boolean available) { shell.post(() -> shell.setPassthroughAvailable(available)); }
    public void onPhoto(byte[] rgba, int w, int h) { shell.capture.savePhoto(rgba, w, h); }
    public void onShareFrame(byte[] rgba, int w, int h) { shell.onShareFrame(rgba, w, h); }
    public Surface getRecordSurface() { return shell.capture.startVideo(); }
    public void onRecordSurfaceReleased() { shell.capture.finishVideo(); }
    public void swapWindows(int a, int b) { shell.post(() -> shell.swapWindows(a, b)); }
    public float[] solidRects() { return shell.solidOut; }
    public void debugOpen(String cmd) { shell.post(() -> shell.debugOpen(cmd)); }
    public void resizeWindow(int panel, int w, int h) { shell.post(() -> shell.resizeWindow(panel, w, h)); }
    public void focusChanged(boolean focused) { shell.focusChanged(focused); }
    public void onSpatial(float mx, float my, float mz, float lx, float ly, float lz, float rx, float ry, float rz) {
        shell.onSpatial(mx, my, mz, lx, ly, lz, rx, ry, rz);
    }
    public void initWebXrTex(int texId) { webXrTex = texId; shell.initWebXrTex(texId); }
    public int onWebXrTick(int seq, float[] pose, float[] texMat) { return shell.onWebXrTick(seq, pose, texMat); }
    public void onControllerBattery(int left, int right) { shell.onControllerBattery(left, right); }
    public void onMirrorEvent(int ev) { shell.post(() -> shell.onMirrorEvent(ev)); }
    public void onRefreshRate(float hz) { shell.onRefreshRate(hz); }
    public void setDirectTouch(boolean direct) { shell.directTouchMode = direct; }
    public void onAvatarPortrait(int[] argb, int w, int h) { shell.setAvatarPortrait(argb, w, h); }

    public Bitmap decodeAsset(String path) {
        if ("@skybox".equals(path)) path = new java.io.File(getFilesDir(), "skybox_custom.jpg").getAbsolutePath();
        try (InputStream in = path.startsWith("/") ? new java.io.FileInputStream(path) : AssetVault.openAsset(this, path)) {
            BitmapFactory.Options o = new BitmapFactory.Options();
            o.inPreferredConfig = Bitmap.Config.ARGB_8888;
            o.inPremultiplied = false;
            return BitmapFactory.decodeStream(in, null, o);
        } catch (Exception e) {
            return null;
        }
    }
}
