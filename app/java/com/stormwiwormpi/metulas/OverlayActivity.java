package com.stormwiwormpi.metulas;

import android.app.Activity;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Paint;
import android.graphics.PorterDuff;
import android.graphics.Rect;
import android.graphics.RectF;
import android.graphics.drawable.ColorDrawable;
import android.media.projection.MediaProjectionManager;
import android.os.Bundle;
import android.view.Choreographer;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.View;
import android.view.Window;

/**
 * Transparent 2D spatial panel activity (Horizon OS Seamless Multitasking) that floats
 * Metulas's exact v41 Window, Navigator, Keyboard, and Toast directly on top of a running
 * VR game without kicking the user out to Metulas's 3D Home environment.
 */
public final class OverlayActivity extends Activity implements Choreographer.FrameCallback {
    static final String EXTRA_IN_GAME = "in_game_pkg";
    static final int REQ_PROJ = 411, REQ_MIC = 412, REQ_PARTY_MIC = 413;

    private Shell shell;
    private boolean ownsShell = false;
    private OverlayView view;
    private android.widget.FrameLayout root;
    private SteamFlat flat;                 // Valve's windows, when SteamVR is the menu
    private boolean running = false;
    private long lastFrameNs = 0;
    volatile boolean pendingProjStart = false;

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        requestWindowFeature(Window.FEATURE_NO_TITLE);
        if (getWindow() != null) {
            getWindow().setBackgroundDrawable(new ColorDrawable(Color.TRANSPARENT));
        }
        Shell existing = Shell.instance;
        if (existing != null) {
            shell = existing;
            ownsShell = false;
        } else {
            shell = new Shell(this);
            ownsShell = true;
        }
        view = new OverlayView(this);
        root = new android.widget.FrameLayout(this);
        root.addView(view);
        setContentView(root);
        if (PhoneVr.onPhone(this)) root.setSystemUiVisibility(View.SYSTEM_UI_FLAG_LAYOUT_STABLE | View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION | View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN
                | View.SYSTEM_UI_FLAG_FULLSCREEN | View.SYSTEM_UI_FLAG_HIDE_NAVIGATION | View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY);
        handleIntent(getIntent(), false);
    }

    @Override
    protected void onNewIntent(Intent intent) {
        super.onNewIntent(intent);
        setIntent(intent);
        handleIntent(intent, true);
    }

    private void handleIntent(Intent intent, boolean toggleIfOpen) {
        String pkg = intent == null ? null : intent.getStringExtra(EXTRA_IN_GAME);
        if (pkg == null || pkg.isEmpty()) pkg = ReturnService.takeInGameFlag(this);
        else ReturnService.takeInGameFlag(this);
        if (toggleIfOpen && running) {
            closeOverlay();
            return;
        }
        final String gamePkg = pkg;
        shell.post(() -> shell.attachOverlay(this, gamePkg));
    }

    /** The menu version changed while the menu hangs over a game. */
    void switchMenu() { Shell.replace(this, shell, this::menuSwitched); }
    void menuSwitched(Shell now) {
        String game = shell.gameUnder();
        if (flat != null) { root.removeView(flat); flat = null; }
        shell = now;
        now.post(() -> now.attachOverlay(this, game));
    }

    void closeOverlay() {
        runOnUiThread(() -> {
            if (!isFinishing()) finish();
            overridePendingTransition(0, 0);
        });
    }

    void requestPartyMicPermission() {
        runOnUiThread(() -> {
            if (checkSelfPermission(android.Manifest.permission.RECORD_AUDIO) != PackageManager.PERMISSION_GRANTED) {
                requestPermissions(new String[]{android.Manifest.permission.RECORD_AUDIO}, REQ_PARTY_MIC);
            }
        });
    }

    void requestProjectionRecording() {
        runOnUiThread(() -> {
            if (checkSelfPermission(android.Manifest.permission.RECORD_AUDIO) != PackageManager.PERMISSION_GRANTED) {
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
            MediaProjectionManager mpm = (MediaProjectionManager) getSystemService(MEDIA_PROJECTION_SERVICE);
            startActivityForResult(CaptureService.ask(mpm), REQ_PROJ);
        } else if (req == REQ_PARTY_MIC) {
            PartyService.updateNotification(this);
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
        }
    }

    @Override
    protected void onResume() {
        super.onResume();
        running = true;
        lastFrameNs = 0;
        PartyService.setUiForeground(true);
        Choreographer.getInstance().postFrameCallback(this);
    }

    @Override
    protected void onPause() {
        running = false;
        Choreographer.getInstance().removeFrameCallback(this);
        PartyService.setUiForeground(false);
        super.onPause();
    }

    @Override
    protected void onDestroy() {
        running = false;
        Choreographer.getInstance().removeFrameCallback(this);
        if (flat != null) { flat.close(); flat = null; }
        if (shell != null) {
            shell.post(() -> shell.detachOverlay(this));
            if (ownsShell) shell.release();
        }
        super.onDestroy();
    }

    @Override
    public void onBackPressed() {
        closeOverlay();
    }

    @Override
    public boolean onKeyDown(int keyCode, KeyEvent event) {
        if (keyCode == KeyEvent.KEYCODE_MENU || keyCode == KeyEvent.KEYCODE_BACK
                || keyCode == KeyEvent.KEYCODE_META_LEFT || keyCode == KeyEvent.KEYCODE_META_RIGHT) {
            closeOverlay();
            return true;
        }
        return super.onKeyDown(keyCode, event);
    }

    @Override
    public void doFrame(long frameTimeNanos) {
        if (!running || shell == null) return;
        float dt = lastFrameNs == 0 ? 0.016f : (float) ((frameTimeNanos - lastFrameNs) * 1e-9);
        lastFrameNs = frameTimeNanos;
        if (dt <= 0 || dt > 0.1f) dt = 0.016f;
        shell.renderFrame(dt, 0f);
        final boolean steam = shell.steamReal(), dirty = shell.takeOverlayDirty();
        if (steam && flat == null) { flat = new SteamFlat(this, shell, shell.steamUi); root.addView(flat); }
        if (flat != null) flat.tick(dirty);
        if (view != null && (dirty || view.steam != shell.isSteam())) { view.steam = shell.isSteam(); view.invalidate(); }
        Choreographer.getInstance().postFrameCallback(this);
    }

    private final class OverlayView extends View {
        private final Paint bmpPaint = new Paint(Paint.ANTI_ALIAS_FLAG | Paint.FILTER_BITMAP_FLAG);
        private final RectF mainDst = new RectF(), dockDst = new RectF(), keyDst = new RectF(), toastDst = new RectF();
        private final Rect mainSrc = new Rect(), dockSrc = new Rect(), keySrc = new Rect(), toastSrc = new Rect();
        private float mainAlpha = 0f, keyAlpha = 0f, toastAlpha = 0f;
        private boolean touchDown = false;
        boolean steam;
        private int lastPanel = -1;
        private float lastPx = 0f, lastPy = 0f;

        OverlayView(OverlayActivity ctx) {
            super(ctx);
            setBackgroundColor(Color.TRANSPARENT);
            setFocusable(true);
            setFocusableInTouchMode(true);
        }

        private void computeLayout(int vw, int vh) {
            float[] st = shell.stateOut;
            mainAlpha = st != null && st.length > 4 ? st[4] : 1f;
            keyAlpha = st != null && st.length > 7 ? st[7] : 0f;
            toastAlpha = st != null && st.length > 25 ? st[25] : 0f;

            // Main window crop from active Slot 0 used dimensions
            float mw = shell.overlaySlotW();
            float mh = shell.overlaySlotH();
            mainSrc.set(0, 0, Math.max(1, (int) mw), Math.max(1, (int) mh));

            // Dock crop: trim empty top tooltip space while keeping tooltips & party bar visible
            int dockTop = 44;
            int dockH = Shell.PH[Shell.P_DOCK] - dockTop;
            dockSrc.set(0, dockTop, Shell.PW[Shell.P_DOCK], Shell.PH[Shell.P_DOCK]);

            // Allocate vertical layout: Top 4% toast margin, 72% window, 2% gap, 22% dock
            float padX = vw * 0.025f;
            float availW = vw - 2 * padX;
            float dockAreaH = vh * 0.23f;
            float dockScale = Math.min(availW / dockSrc.width(), dockAreaH / dockSrc.height());
            float dw = dockSrc.width() * dockScale, dh = dockSrc.height() * dockScale;
            dockDst.set((vw - dw) / 2f, vh - dh - vh * 0.015f, (vw + dw) / 2f, vh - vh * 0.015f);

            float winTopMax = vh * 0.02f;
            float winBotMax = dockDst.top - vh * 0.01f;
            float winAvailH = Math.max(120f, winBotMax - winTopMax);
            float winScale = Math.min(availW / mw, winAvailH / mh);
            float ww = mw * winScale, wh = mh * winScale;
            float wy = winBotMax - wh;
            mainDst.set((vw - ww) / 2f, wy, (vw + ww) / 2f, wy + wh);

            // Keyboard floats cleanly over the lower center when open
            keySrc.set(0, 0, Shell.PW[Shell.P_KEY], Shell.PH[Shell.P_KEY]);
            float kw = Math.min(availW * 0.72f, vw * 0.72f);
            float kh = kw * (Shell.PH[Shell.P_KEY] / (float) Shell.PW[Shell.P_KEY]);
            keyDst.set((vw - kw) / 2f, vh - kh - vh * 0.02f, (vw + kw) / 2f, vh - vh * 0.02f);

            // Toast floats at top center
            toastSrc.set(0, 0, Shell.PW[Shell.P_TOAST], Shell.PH[Shell.P_TOAST]);
            float tw = Math.min(availW * 0.44f, 520f);
            float th = tw * (Shell.PH[Shell.P_TOAST] / (float) Shell.PW[Shell.P_TOAST]);
            toastDst.set((vw - tw) / 2f, vh * 0.015f, (vw + tw) / 2f, vh * 0.015f + th);
        }

        @Override
        protected void onDraw(Canvas canvas) {
            canvas.drawColor(Color.TRANSPARENT, PorterDuff.Mode.CLEAR);
            if (shell == null) return;
            if (shell.isSteam() && shell.steamUi != null) {                       // Valve's pages draw themselves; until they are there, say so
                if (shell.steamReal()) return;
                bmpPaint.setColor(0xF2171D25);
                final float w = getWidth(), h = getHeight();
                canvas.drawRoundRect(w * .3f, h * .44f, w * .7f, h * .56f, 12, 12, bmpPaint);
                bmpPaint.setColor(0xFFDCDEDF); bmpPaint.setTextAlign(Paint.Align.CENTER); bmpPaint.setTextSize(h * .035f);
                canvas.drawText("Opening SteamVR", w / 2, h * .512f, bmpPaint);
                return;
            }
            computeLayout(getWidth(), getHeight());

            if (mainAlpha > 0.01f) {
                drawPanel(canvas, Shell.P_MAIN, mainSrc, mainDst, mainAlpha);
            }
            drawPanel(canvas, Shell.P_DOCK, dockSrc, dockDst, 1f);
            if (keyAlpha > 0.01f) {
                drawPanel(canvas, Shell.P_KEY, keySrc, keyDst, keyAlpha);
            }
            if (toastAlpha > 0.01f) {
                drawPanel(canvas, Shell.P_TOAST, toastSrc, toastDst, toastAlpha);
            }
        }

        private void drawPanel(Canvas c, int p, Rect src, RectF dst, float alpha) {
            Bitmap b = shell.panelBitmap(p);
            if (b == null) return;
            // a copy of the finished picture: Android reads it later, when the menu may already be drawing the next one
            Bitmap o = own[p];
            if (o == null || o.getWidth() != b.getWidth() || o.getHeight() != b.getHeight()) own[p] = o = Bitmap.createBitmap(b.getWidth(), b.getHeight(), Bitmap.Config.ARGB_8888);
            synchronized (b) { new Canvas(o).drawBitmap(b, src, src, copyPaint); }
            bmpPaint.setAlpha(Math.max(0, Math.min(255, (int) (alpha * 255))));
            c.drawBitmap(o, src, dst, bmpPaint);
        }
        private final Bitmap[] own = new Bitmap[8];
        private final Paint copyPaint = new Paint();
        { copyPaint.setXfermode(new android.graphics.PorterDuffXfermode(PorterDuff.Mode.SRC)); }

        private void mapPointer(float vx, float vy, boolean down, float scroll) {
            computeLayout(getWidth(), getHeight());
            int panel = -1;
            float px = 0, py = 0;
            if (keyAlpha > 0.5f && keyDst.contains(vx, vy)) {
                panel = Shell.P_KEY;
                px = keySrc.left + (vx - keyDst.left) / keyDst.width() * keySrc.width();
                py = keySrc.top + (vy - keyDst.top) / keyDst.height() * keySrc.height();
            } else if (dockDst.contains(vx, vy)) {
                panel = Shell.P_DOCK;
                px = dockSrc.left + (vx - dockDst.left) / dockDst.width() * dockSrc.width();
                py = dockSrc.top + (vy - dockDst.top) / dockDst.height() * dockSrc.height();
            } else if (mainAlpha > 0.5f && mainDst.contains(vx, vy)) {
                panel = Shell.P_MAIN;
                px = mainSrc.left + (vx - mainDst.left) / mainDst.width() * mainSrc.width();
                py = mainSrc.top + (vy - mainDst.top) / mainDst.height() * mainSrc.height();
            }
            lastPanel = panel;
            lastPx = px;
            lastPy = py;
            shell.renderPointer(panel, px, py, down, scroll);
        }

        @Override
        public boolean onHoverEvent(MotionEvent ev) {
            int act = ev.getActionMasked();
            if (act == MotionEvent.ACTION_HOVER_EXIT) {
                if (!touchDown) shell.renderPointer(-1, 0, 0, false, 0);
                return true;
            }
            if (act == MotionEvent.ACTION_HOVER_MOVE || act == MotionEvent.ACTION_HOVER_ENTER) {
                mapPointer(ev.getX(), ev.getY(), touchDown, 0f);
                return true;
            }
            return super.onHoverEvent(ev);
        }

        @Override
        public boolean onTouchEvent(MotionEvent ev) {
            int act = ev.getActionMasked();
            if (act == MotionEvent.ACTION_DOWN) {
                touchDown = true;
                mapPointer(ev.getX(), ev.getY(), true, 0f);
                return true;
            }
            if (act == MotionEvent.ACTION_MOVE) {
                mapPointer(ev.getX(), ev.getY(), touchDown, 0f);
                return true;
            }
            if (act == MotionEvent.ACTION_UP || act == MotionEvent.ACTION_CANCEL) {
                touchDown = false;
                mapPointer(ev.getX(), ev.getY(), false, 0f);
                return true;
            }
            return super.onTouchEvent(ev);
        }

        @Override
        public boolean onGenericMotionEvent(MotionEvent ev) {
            if (ev.getActionMasked() == MotionEvent.ACTION_SCROLL) {
                float vscroll = ev.getAxisValue(MotionEvent.AXIS_VSCROLL);
                mapPointer(ev.getX(), ev.getY(), touchDown, vscroll);
                return true;
            }
            return super.onGenericMotionEvent(ev);
        }
    }
}
