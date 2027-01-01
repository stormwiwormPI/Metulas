package com.stormwiwormpi.metulas;

import android.content.Context;
import android.content.SharedPreferences;
import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.RectF;
import android.graphics.Typeface;
import android.graphics.drawable.Drawable;
import android.graphics.drawable.GradientDrawable;
import android.text.TextUtils;
import android.view.Gravity;
import android.view.HapticFeedbackConstants;
import android.view.MotionEvent;
import android.view.View;
import android.view.ViewGroup;
import android.widget.FrameLayout;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;

import java.util.ArrayList;
import java.util.List;
import java.util.Locale;
import java.util.function.Consumer;
import java.util.function.IntConsumer;

/**
 * Everything drawn on top of the 3D view in phone mode: the top bar, the on-screen controller, hand tracking status,
 * the VR viewer bar and the settings panel. State lives in MainActivity; refresh() makes the views match it.
 */
final class PhoneHud {
    private static final int GLASS = 0xB814171C, GLASS_EDGE = 0x2EFFFFFF, PANEL = 0xFF181B20, CARD = 0xFF23272E;
    private static final int TEXT = 0xFFF2F4F7, DIM = 0xFF9BA4B0, ACCENT = 0xFF0A78F0, GOOD = 0xFF35C76F;

    private final MainActivity a;
    private final FrameLayout root;
    private final float d;
    private final SharedPreferences sp;

    private LinearLayout leftTop, rightTop, viewerBar, handsBar;
    private View showBtn, scrim;
    private FrameLayout padLeft, padRight, pip;
    private ImageView pipView;
    private Seg modeSeg;
    private Stick moveStick, lookStick;
    private TextView hint, dotL, dotR, viewerName, viewerIpd;
    private ScrollView sheet;
    private final List<Hold> holds = new ArrayList<>();
    private final List<Runnable> binders = new ArrayList<>();
    private final Seen hands = new Seen();
    private boolean sheetOpen = false;
    private float opacity = 0.9f;

    /** Which hands the camera sees; written by the camera thread. */
    private static final class Seen { volatile boolean l, r; }

    PhoneHud(MainActivity act, FrameLayout overlay) {
        a = act;
        root = overlay;
        d = act.getResources().getDisplayMetrics().density;
        sp = act.getSharedPreferences("phone_hud", Context.MODE_PRIVATE);
        load();
        buildTop();
        buildPads();
        buildHands();
        buildViewerBar();
        buildSheet();
        refresh();
    }

    // ------------------------------------------------------------------ saved settings

    private void load() {
        a.gyroOn = sp.getBoolean("gyro", true);
        a.gazeClickOn = sp.getBoolean("gaze", true);
        a.aimModeOn = sp.getBoolean("aim", true);
        a.standingOn = sp.getBoolean("standing", true);
        a.leftHandedOn = sp.getBoolean("left", false);
        a.invertDragOn = sp.getBoolean("invert", false);
        a.frontCamHands = sp.getBoolean("front", false);
        a.handPipOn = sp.getBoolean("pip", false);
        a.handDof6 = sp.getBoolean("dof6", true);
        a.gyroSens = clamp(sp.getFloat("sens", 1f), 0.4f, 2.2f);
        opacity = clamp(sp.getFloat("opacity", 0.9f), 0.35f, 1f);
        a.applyPhoneSettings();
    }

    private void save() {
        sp.edit().putBoolean("gyro", a.gyroOn).putBoolean("gaze", a.gazeClickOn).putBoolean("aim", a.aimModeOn)
                .putBoolean("standing", a.standingOn).putBoolean("left", a.leftHandedOn).putBoolean("invert", a.invertDragOn)
                .putBoolean("front", a.frontCamHands).putBoolean("pip", a.handPipOn).putBoolean("dof6", a.handDof6)
                .putBoolean("touch", !a.ctrlUiOn && !a.camHandsOn && !a.vrBoxOn)
                .putFloat("sens", a.gyroSens).putFloat("opacity", opacity).apply();
    }

    // ------------------------------------------------------------------ building blocks

    private int dp(float v) { return Math.round(v * d); }
    private static float clamp(float v, float lo, float hi) { return Math.max(lo, Math.min(hi, v)); }

    private GradientDrawable box(int fill, float radius, int edge) {
        GradientDrawable g = new GradientDrawable();
        g.setColor(fill);
        g.setCornerRadius(radius * d);
        if (edge != 0) g.setStroke(Math.max(1, dp(1)), edge);
        return g;
    }

    private TextView text(String s, float size, int col, boolean bold) {
        TextView t = new TextView(a);
        t.setText(s);
        t.setTextSize(android.util.TypedValue.COMPLEX_UNIT_DIP, size);
        t.setTextColor(col);
        t.setIncludeFontPadding(false);
        t.setTypeface(Typeface.create(bold ? "sans-serif-medium" : "sans-serif", Typeface.NORMAL));
        return t;
    }

    private LinearLayout line(boolean horizontal) {
        LinearLayout l = new LinearLayout(a);
        l.setOrientation(horizontal ? LinearLayout.HORIZONTAL : LinearLayout.VERTICAL);
        l.setGravity(horizontal ? Gravity.CENTER_VERTICAL : Gravity.NO_GRAVITY);
        return l;
    }

    private static LinearLayout.LayoutParams lp(int w, int h, int l, int t, int r, int b) {
        LinearLayout.LayoutParams p = new LinearLayout.LayoutParams(w, h);
        p.setMargins(l, t, r, b);
        return p;
    }

    private static FrameLayout.LayoutParams at(int w, int h, int gravity, int l, int t, int r, int b) {
        FrameLayout.LayoutParams p = new FrameLayout.LayoutParams(w, h, gravity);
        p.setMargins(l, t, r, b);
        return p;
    }

    private void tap(View v, Runnable r) {
        v.setOnClickListener(x -> { x.performHapticFeedback(HapticFeedbackConstants.KEYBOARD_TAP); r.run(); });
        v.setOnTouchListener((x, ev) -> {
            int m = ev.getActionMasked();
            if (m == MotionEvent.ACTION_DOWN) x.animate().scaleX(0.92f).scaleY(0.92f).setDuration(70).start();
            else if (m == MotionEvent.ACTION_UP || m == MotionEvent.ACTION_CANCEL) x.animate().scaleX(1f).scaleY(1f).setDuration(130).start();
            return false;
        });
    }

    /** Round 46 dp button with one icon; lit = accent fill. */
    private Icon round(String icon, String label, Runnable r) {
        Icon v = new Icon(a, icon, 22);
        v.setContentDescription(label);
        v.setBackground(box(GLASS, 23, GLASS_EDGE));
        v.setLayoutParams(lp(dp(46), dp(46), 0, 0, dp(8), 0));
        tap(v, r);
        return v;
    }

    private void lit(View v, boolean on) { v.setBackground(box(on ? ACCENT : GLASS, 23, on ? 0x55FFFFFF : GLASS_EDGE)); }

    /** An icon from the app's Quest icon set, or one of a few drawn here because the set has none. */
    private final class Icon extends View {
        private String name;
        private Drawable dr;
        private final float size;
        private final Paint p = new Paint(Paint.ANTI_ALIAS_FLAG);
        int color = TEXT;

        Icon(Context c, String name, float sizeDp) { super(c); size = sizeDp * d; set(name); }

        void set(String n) {
            name = n;
            dr = null;
            for (String pre : new String[]{"v57_", "v40_"}) {
                int id = a.getResources().getIdentifier(pre + n, "drawable", a.getPackageName());
                if (id == 0) continue;
                try { dr = a.getResources().getDrawable(id, null).mutate(); break; } catch (Throwable ignored) { }
            }
            invalidate();
        }

        @Override protected void onDraw(Canvas c) {
            float cx = getWidth() * 0.5f, cy = getHeight() * 0.5f, s = size * 0.5f;
            if (dr != null) {
                dr.setTint(color);
                dr.setBounds(Math.round(cx - s), Math.round(cy - s), Math.round(cx + s), Math.round(cy + s));
                dr.draw(c);
                return;
            }
            p.setColor(color);
            p.setStyle(Paint.Style.STROKE);
            p.setStrokeWidth(size * 0.095f);
            p.setStrokeCap(Paint.Cap.ROUND);
            p.setStrokeJoin(Paint.Join.ROUND);
            Path q = new Path();
            switch (name) {
                case "x_recenter":
                    c.drawCircle(cx, cy, s * 0.52f, p);
                    for (int i = 0; i < 4; i++) {
                        float x = i == 0 ? 1 : i == 1 ? -1 : 0, y = i == 2 ? 1 : i == 3 ? -1 : 0;
                        c.drawLine(cx + x * s * 0.52f, cy + y * s * 0.52f, cx + x * s * 0.92f, cy + y * s * 0.92f, p);
                    }
                    p.setStyle(Paint.Style.FILL);
                    c.drawCircle(cx, cy, s * 0.17f, p);
                    break;
                case "x_pad":
                    c.drawRoundRect(new RectF(cx - s * 0.95f, cy - s * 0.55f, cx + s * 0.95f, cy + s * 0.6f), s * 0.5f, s * 0.5f, p);
                    c.drawLine(cx - s * 0.66f, cy, cx - s * 0.22f, cy, p);
                    c.drawLine(cx - s * 0.44f, cy - s * 0.22f, cx - s * 0.44f, cy + s * 0.22f, p);
                    p.setStyle(Paint.Style.FILL);
                    c.drawCircle(cx + s * 0.30f, cy + s * 0.14f, s * 0.13f, p);
                    c.drawCircle(cx + s * 0.60f, cy - s * 0.14f, s * 0.13f, p);
                    break;
                case "x_touch":
                    p.setStyle(Paint.Style.FILL);
                    c.drawCircle(cx, cy, s * 0.30f, p);
                    p.setStyle(Paint.Style.STROKE);
                    c.drawCircle(cx, cy, s * 0.62f, p);
                    p.setAlpha(110);
                    c.drawCircle(cx, cy, s * 0.95f, p);
                    break;
                case "x_back":
                    q.moveTo(cx + s * 0.28f, cy - s * 0.62f);
                    q.lineTo(cx - s * 0.36f, cy);
                    q.lineTo(cx + s * 0.28f, cy + s * 0.62f);
                    c.drawPath(q, p);
                    break;
                case "x_up": case "x_down": {
                    float k = name.equals("x_up") ? 1f : -1f;
                    q.moveTo(cx - s * 0.6f, cy + k * s * 0.28f);
                    q.lineTo(cx, cy - k * s * 0.32f);
                    q.lineTo(cx + s * 0.6f, cy + k * s * 0.28f);
                    c.drawPath(q, p);
                    break;
                }
                case "x_flip":
                    c.drawArc(new RectF(cx - s * 0.75f, cy - s * 0.75f, cx + s * 0.75f, cy + s * 0.75f), 200, 130, false, p);
                    c.drawArc(new RectF(cx - s * 0.75f, cy - s * 0.75f, cx + s * 0.75f, cy + s * 0.75f), 20, 130, false, p);
                    q.moveTo(cx + s * 0.72f, cy - s * 0.82f); q.lineTo(cx + s * 0.68f, cy - s * 0.34f); q.lineTo(cx + s * 0.22f, cy - s * 0.42f);
                    q.moveTo(cx - s * 0.72f, cy + s * 0.82f); q.lineTo(cx - s * 0.68f, cy + s * 0.34f); q.lineTo(cx - s * 0.22f, cy + s * 0.42f);
                    c.drawPath(q, p);
                    break;
                default:
                    c.drawCircle(cx, cy, s * 0.6f, p);
            }
        }
    }

    /** Pick one of a few: tap the one you want. */
    private final class Seg extends LinearLayout {
        private final TextView[] t;
        private final Icon[] ic;
        private final LinearLayout[] cell;
        private int sel = -1;

        Seg(String[] labels, String[] icons, float h, boolean glass, IntConsumer pick) {
            super(a);
            setOrientation(HORIZONTAL);
            setBackground(box(glass ? GLASS : CARD, h * 0.5f, glass ? GLASS_EDGE : 0));
            setPadding(dp(3), dp(3), dp(3), dp(3));
            t = new TextView[labels.length];
            ic = new Icon[labels.length];
            cell = new LinearLayout[labels.length];
            for (int i = 0; i < labels.length; i++) {
                final int k = i;
                cell[i] = line(true);
                cell[i].setGravity(Gravity.CENTER);
                cell[i].setPadding(dp(glass ? 13 : 6), 0, dp(glass ? 14 : 6), 0);
                if (icons != null) {
                    ic[i] = new Icon(a, icons[i], 19);
                    cell[i].addView(ic[i], lp(dp(20), dp(20), 0, 0, dp(7), 0));
                }
                t[i] = text(labels[i], glass ? 13.5f : 13f, TEXT, true);
                t[i].setSingleLine(true);
                cell[i].addView(t[i]);
                cell[i].setContentDescription(labels[i]);
                cell[i].setOnClickListener(v -> { v.performHapticFeedback(HapticFeedbackConstants.KEYBOARD_TAP); if (sel != k) pick.accept(k); });
                addView(cell[i], glass ? new LayoutParams(LayoutParams.WRAP_CONTENT, dp(h - 6)) : new LayoutParams(0, dp(h - 6), 1f));
            }
        }

        void labels(boolean show) { for (int i = 0; i < t.length; i++) { t[i].setVisibility(show ? VISIBLE : GONE); ((LayoutParams) ic[i].getLayoutParams()).rightMargin = show ? dp(7) : 0; } }

        void select(int k) {
            if (sel == k) return;
            sel = k;
            for (int i = 0; i < t.length; i++) {
                cell[i].setBackground(i == k ? box(ACCENT, 20, 0) : null);
                t[i].setTextColor(i == k ? 0xFFFFFFFF : 0xFFC3CAD4);
                if (ic[i] != null) { ic[i].color = i == k ? 0xFFFFFFFF : 0xFFC3CAD4; ic[i].invalidate(); }
            }
        }
    }

    /** A controller button: down while touched. */
    private final class Hold extends FrameLayout {
        private final int fill;
        private final float radius;
        private final Consumer<Boolean> on;
        private boolean down;

        Hold(String label, float w, float h, float size, int fill, Consumer<Boolean> on) {
            super(a);
            this.fill = fill;
            this.radius = Math.min(w, h) * 0.5f;
            this.on = on;
            TextView t = text(label, size, 0xFFFFFFFF, true);
            t.setGravity(Gravity.CENTER);
            addView(t, new LayoutParams(LayoutParams.MATCH_PARENT, LayoutParams.MATCH_PARENT));
            setBackground(box(fill, radius, GLASS_EDGE));
            setContentDescription(label);
            holds.add(this);
        }

        void set(boolean v) {
            if (down == v) return;
            down = v;
            setBackground(box(v ? 0xFF3D9BFF : fill, radius, v ? 0xDDFFFFFF : GLASS_EDGE));
            animate().scaleX(v ? 0.93f : 1f).scaleY(v ? 0.93f : 1f).setDuration(v ? 50 : 120).start();
            on.accept(v);
        }

        @Override public boolean onTouchEvent(MotionEvent ev) {
            int m = ev.getActionMasked();
            if (m == MotionEvent.ACTION_DOWN) { performHapticFeedback(HapticFeedbackConstants.KEYBOARD_TAP); set(true); }
            else if (m == MotionEvent.ACTION_UP || m == MotionEvent.ACTION_CANCEL) set(false);
            return true;
        }
    }

    interface Move { void to(float x, float y); }

    /** Thumbstick. Touch anywhere on it: the stick starts from where the thumb lands, so nothing jumps. */
    private final class Stick extends View {
        private final Move out;
        private final Paint p = new Paint(Paint.ANTI_ALIAS_FLAG);
        private String label;
        private float x, y, ox, oy;
        private boolean on;

        Stick(String label, Move out) { super(a); this.label = label; this.out = out; p.setTextAlign(Paint.Align.CENTER); p.setTypeface(Typeface.create("sans-serif-medium", Typeface.NORMAL)); }

        void label(String s) { if (!s.equals(label)) { label = s; invalidate(); } }

        void release() { if (!on && x == 0f && y == 0f) return; on = false; x = y = 0f; out.to(0f, 0f); invalidate(); }

        @Override protected void onDraw(Canvas c) {
            float cx = getWidth() * 0.5f, cy = getHeight() * 0.5f, r = Math.min(cx, cy) - dp(2), k = r * 0.42f;
            p.setStyle(Paint.Style.FILL);
            p.setColor(0x8C14171C);
            c.drawCircle(cx, cy, r, p);
            p.setStyle(Paint.Style.STROKE);
            p.setStrokeWidth(dp(1.5f));
            p.setColor(on ? 0xFF3D9BFF : 0x40FFFFFF);
            c.drawCircle(cx, cy, r, p);
            float px = cx + x * (r - k), py = cy - y * (r - k);
            p.setStyle(Paint.Style.FILL);
            p.setColor(on ? 0xFFFFFFFF : 0xE6E6EBF2);
            c.drawCircle(px, py, k, p);
            p.setColor(on ? ACCENT : 0xFF3A424E);
            p.setTextSize(dp(12.5f));
            c.drawText(label, px, py + dp(4.5f), p);
        }

        @Override public boolean onTouchEvent(MotionEvent ev) {
            float r = Math.max(1f, Math.min(getWidth(), getHeight()) * 0.34f);
            switch (ev.getActionMasked()) {
                case MotionEvent.ACTION_DOWN: {
                    on = true;
                    // Near the middle the thumb becomes the centre; nearer the rim it pushes that way at once
                    float dx = ev.getX() - getWidth() * 0.5f, dy = ev.getY() - getHeight() * 0.5f;
                    boolean mid = Math.hypot(dx, dy) < r * 0.7f;
                    ox = mid ? ev.getX() : getWidth() * 0.5f;
                    oy = mid ? ev.getY() : getHeight() * 0.5f;
                }
                case MotionEvent.ACTION_MOVE: {
                    float dx = (ev.getX() - ox) / r, dy = (oy - ev.getY()) / r, l = (float) Math.hypot(dx, dy);
                    if (l > 1f) { dx /= l; dy /= l; }
                    x = dx; y = dy;
                    out.to(x, y);
                    invalidate();
                    return true;
                }
                case MotionEvent.ACTION_UP: case MotionEvent.ACTION_CANCEL:
                    release();
            }
            return true;
        }
    }

    /** Settings slider: drag anywhere on the row. */
    private final class Slide extends View {
        private final Paint p = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final Consumer<Float> out;
        private float v;
        private boolean on;

        Slide(Consumer<Float> out) { super(a); this.out = out; }

        void set(float f) { if (on) return; v = clamp(f, 0f, 1f); invalidate(); }

        @Override protected void onDraw(Canvas c) {
            float m = dp(11), w = getWidth() - 2 * m, cy = getHeight() * 0.5f, h = dp(2.5f);
            p.setColor(0xFF3A414B);
            c.drawRoundRect(new RectF(m, cy - h, m + w, cy + h), h, h, p);
            p.setColor(ACCENT);
            c.drawRoundRect(new RectF(m, cy - h, m + w * v, cy + h), h, h, p);
            p.setColor(0xFFFFFFFF);
            c.drawCircle(m + w * v, cy, dp(on ? 10.5f : 9f), p);
        }

        @Override public boolean onTouchEvent(MotionEvent ev) {
            int m = ev.getActionMasked();
            if (m == MotionEvent.ACTION_DOWN) { on = true; getParent().requestDisallowInterceptTouchEvent(true); }
            if (m == MotionEvent.ACTION_DOWN || m == MotionEvent.ACTION_MOVE) { v = clamp((ev.getX() - dp(11)) / Math.max(1f, getWidth() - dp(22)), 0f, 1f); out.accept(v); }
            if (m == MotionEvent.ACTION_UP || m == MotionEvent.ACTION_CANCEL) { on = false; refresh(); }
            invalidate();
            return true;
        }
    }

    private final class Toggle extends View {
        private final Paint p = new Paint(Paint.ANTI_ALIAS_FLAG);
        private boolean on;
        private float k;

        Toggle() { super(a); }

        void set(boolean v) {
            if (on == v && k == (v ? 1f : 0f)) return;
            on = v;
            android.animation.ValueAnimator an = android.animation.ValueAnimator.ofFloat(k, v ? 1f : 0f);
            an.setDuration(140);
            an.addUpdateListener(q -> { k = (float) q.getAnimatedValue(); invalidate(); });
            an.start();
        }

        @Override protected void onDraw(Canvas c) {
            float h = getHeight(), r = h * 0.5f;
            p.setColor(0xFF4A525E);
            c.drawRoundRect(new RectF(0, 0, getWidth(), h), r, r, p);
            p.setColor(ACCENT);
            p.setAlpha(Math.round(255 * k));
            c.drawRoundRect(new RectF(0, 0, getWidth(), h), r, r, p);
            p.setColor(0xFFFFFFFF);
            c.drawCircle(r + (getWidth() - h) * k, r, r - dp(3), p);
        }
    }

    // ------------------------------------------------------------------ top bar

    private void buildTop() {
        leftTop = line(true);
        leftTop.addView(round("meta_filled_24", "Menu", a::menuButton));
        leftTop.addView(round("x_back", "Back", a::backButton));
        root.addView(leftTop, at(-2, -2, Gravity.TOP | Gravity.START, dp(16), dp(12), 0, 0));

        modeSeg = new Seg(new String[]{"Touch", "Controller", "Hands"}, new String[]{"x_touch", "x_pad", "hand_tracking_filled_24"}, 46, true,
                i -> a.selectInputMode(i == 2 ? (a.handDof6 ? 2 : 3) : i));
        root.addView(modeSeg, at(-2, dp(46), Gravity.TOP | Gravity.CENTER_HORIZONTAL, 0, dp(12), 0, 0));

        rightTop = line(true);
        rightTop.addView(round("x_recenter", "Recenter", a::recenterPhone));
        rightTop.addView(round("headset_filled_24", "Phone VR viewer", a::toggleVrBox));
        rightTop.addView(round("settings_filled_24", "Settings", () -> openSheet(true)));
        rightTop.addView(round("x_up", "Hide buttons", () -> setHidden(true)));
        root.addView(rightTop, at(-2, -2, Gravity.TOP | Gravity.END, 0, dp(12), dp(8), 0));

        showBtn = round("x_down", "Show buttons", () -> setHidden(false));
        root.addView(showBtn, at(dp(46), dp(46), Gravity.TOP | Gravity.END, 0, dp(12), dp(16), 0));
    }

    private void setHidden(boolean h) {
        a.hudCollapsed = h;
        if (h) openSheet(false);
        refresh();
    }

    // ------------------------------------------------------------------ on-screen controller

    private void buildPads() {
        padLeft = new FrameLayout(a);
        padLeft.setClipChildren(false);
        moveStick = new Stick("Move", MainActivity::nativePhoneMoveStick);
        padLeft.addView(moveStick, at(dp(126), dp(126), Gravity.BOTTOM | Gravity.START, 0, 0, 0, 0));
        padLeft.addView(new Hold("Trigger", 104, 50, 14, 0xD90A5FC4, v -> { a.btnTrigLDown = v; a.syncPhoneButtons(); }), at(dp(104), dp(50), Gravity.TOP | Gravity.START, 0, 0, 0, 0));
        padLeft.addView(new Hold("Grip", 68, 50, 14, GLASS, v -> { a.btnGripLDown = v; a.syncPhoneButtons(); }), at(dp(68), dp(50), Gravity.TOP | Gravity.START, dp(112), 0, 0, 0));
        padLeft.addView(new Hold("Teleport", 78, 46, 12.5f, GLASS, v -> { a.btnTpDown = v; a.syncPhoneButtons(); }), at(dp(78), dp(46), Gravity.BOTTOM | Gravity.START, dp(136), 0, 0, dp(6)));
        root.addView(padLeft, at(dp(216), dp(188), Gravity.BOTTOM | Gravity.START, dp(18), 0, 0, dp(16)));

        padRight = new FrameLayout(a);
        padRight.setClipChildren(false);
        lookStick = new Stick("Aim", MainActivity::nativePhoneLookStick);
        padRight.addView(lookStick, at(dp(126), dp(126), Gravity.BOTTOM | Gravity.END, 0, 0, 0, 0));
        padRight.addView(new Hold("Trigger", 104, 50, 14, 0xF00A78F0, v -> { a.btnTrigDown = v; a.syncPhoneButtons(); }), at(dp(104), dp(50), Gravity.TOP | Gravity.END, 0, 0, 0, 0));
        padRight.addView(new Hold("Grip", 68, 50, 14, GLASS, v -> { a.btnGripDown = v; a.syncPhoneButtons(); }), at(dp(68), dp(50), Gravity.TOP | Gravity.END, 0, 0, dp(112), 0));
        padRight.addView(new Hold("B", 50, 50, 17, GLASS, v -> { a.btnBDown = v; a.syncPhoneButtons(); if (!v && !a.phoneReleasing) a.backButton(); }), at(dp(50), dp(50), Gravity.BOTTOM | Gravity.END, 0, 0, dp(136), dp(66)));
        padRight.addView(new Hold("A", 50, 50, 17, GLASS, v -> { a.btnADown = v; a.syncPhoneButtons(); }), at(dp(50), dp(50), Gravity.BOTTOM | Gravity.END, 0, 0, dp(136), dp(6)));
        root.addView(padRight, at(dp(216), dp(188), Gravity.BOTTOM | Gravity.END, 0, 0, dp(18), dp(16)));
    }

    /** Lets go of everything, so no button stays pressed when its view disappears under a finger. */
    void releaseAll() {
        a.phoneReleasing = true;
        for (Hold h : holds) h.set(false);
        a.phoneReleasing = false;
        moveStick.release();
        lookStick.release();
    }

    // ------------------------------------------------------------------ hand tracking

    private void buildHands() {
        handsBar = line(true);
        dotL = status("Left");
        dotR = status("Right");
        handsBar.addView(dotL, lp(-2, dp(46), 0, 0, dp(8), 0));
        handsBar.addView(dotR, lp(-2, dp(46), 0, 0, dp(16), 0));
        handsBar.addView(round("x_flip", "Switch camera", a::toggleHandsCameraSide));
        Icon pv = round("camera_filled_24", "Camera preview", a::toggleHandPip), pt = round("passthrough_on_filled_24", "Passthrough", a::togglePhonePassthrough);
        handsBar.addView(pv);
        handsBar.addView(pt);
        binders.add(() -> { lit(pv, a.handPipOn); lit(pt, a.phonePtOn); });
        root.addView(handsBar, at(-2, -2, Gravity.BOTTOM | Gravity.CENTER_HORIZONTAL, 0, 0, 0, dp(16)));

        hint = text("", 14f, TEXT, true);
        hint.setGravity(Gravity.CENTER);
        hint.setPadding(dp(18), dp(11), dp(18), dp(11));
        hint.setBackground(box(GLASS, 21, GLASS_EDGE));
        root.addView(hint, at(-2, -2, Gravity.BOTTOM | Gravity.CENTER_HORIZONTAL, 0, 0, 0, dp(74)));

        pip = new FrameLayout(a);
        pip.setBackground(box(0xFF0D1015, 14, GLASS_EDGE));
        pip.setPadding(dp(3), dp(3), dp(3), dp(3));
        pipView = new ImageView(a);
        pipView.setScaleType(ImageView.ScaleType.FIT_CENTER);
        pip.addView(pipView, at(dp(168), dp(126), Gravity.CENTER, 0, 0, 0, 0));
        tap(pip, a::toggleHandPip);
        root.addView(pip, at(-2, -2, Gravity.TOP | Gravity.START, dp(16), dp(70), 0, 0));
    }

    private TextView status(String s) {
        TextView t = text(s, 13.5f, DIM, true);
        t.setGravity(Gravity.CENTER_VERTICAL);
        t.setPadding(dp(14), 0, dp(16), 0);
        t.setCompoundDrawablePadding(dp(8));
        t.setBackground(box(GLASS, 23, GLASS_EDGE));
        return t;
    }

    private void dot(TextView t, boolean on) {
        GradientDrawable g = box(on ? GOOD : 0xFF5B6470, 5, 0);
        g.setSize(dp(9), dp(9));
        t.setCompoundDrawablesWithIntrinsicBounds(g, null, null, null);
        t.setTextColor(on ? TEXT : DIM);
    }

    /** From the camera thread, for every tracked image. */
    void hand(int h, boolean seen) {
        if (h == 0 ? hands.l == seen : hands.r == seen) return;
        if (h == 0) hands.l = seen; else hands.r = seen;
        root.post(this::showHands);
    }

    void preview(Bitmap b) {
        pipView.setImageBitmap(b);
        pipView.invalidate();
    }

    private final Runnable lostHint = this::showLostHint, hideHint = this::hideHint, hideViewer = this::hideViewerBar;

    private void showLostHint() {
        if (!a.camHandsOn || hands.l || hands.r) return;
        hint.setText(a.frontCamHands ? "Hold your hands up to the selfie camera" : "Hold your hands out behind the phone, where the back camera can see them");
        fade(hint, true);
    }

    private void hideHint() { fade(hint, false); }

    private boolean taught = false;

    private void showHands() {
        dot(dotL, hands.l);
        dot(dotR, hands.r);
        root.removeCallbacks(lostHint);
        root.removeCallbacks(hideHint);
        if (!a.camHandsOn || a.vrBoxOn || a.hudCollapsed) { hint.setVisibility(View.GONE); return; }
        if (hands.l || hands.r) {
            if (!taught) {
                taught = true;
                hint.setText("Pinch to click  ·  make a fist to grab a window");
                fade(hint, true);
                root.postDelayed(hideHint, 5000);
            } else fade(hint, false);
        } else root.postDelayed(lostHint, 1500);
    }

    private static void fade(View v, boolean show) {
        v.animate().cancel();
        if (show) {
            if (v.getVisibility() != View.VISIBLE) { v.setAlpha(0f); v.setVisibility(View.VISIBLE); }
            v.animate().alpha(1f).setDuration(160).start();
        } else if (v.getVisibility() == View.VISIBLE) v.animate().alpha(0f).setDuration(160).withEndAction(() -> v.setVisibility(View.GONE)).start();
    }

    // ------------------------------------------------------------------ phone VR viewer

    private void buildViewerBar() {
        viewerBar = line(true);
        viewerBar.setPadding(dp(6), dp(5), dp(6), dp(5));
        viewerBar.setBackground(box(0xE014171C, 28, GLASS_EDGE));
        viewerBar.addView(pill("Exit", a::toggleVrBox), lp(-2, dp(44), 0, 0, dp(6), 0));
        viewerName = pill("", () -> a.applyVrBoxPreset((a.vrBoxPreset + 1) % MainActivity.VR_PRESET_NAMES.length, true));
        viewerBar.addView(viewerName, lp(-2, dp(44), 0, 0, dp(6), 0));
        viewerBar.addView(pill("−", () -> a.adjustVrIpd(-1f)), lp(dp(40), dp(44), 0, 0, 0, 0));
        viewerIpd = text("", 13f, TEXT, true);
        viewerIpd.setGravity(Gravity.CENTER);
        viewerBar.addView(viewerIpd, lp(dp(50), dp(44), 0, 0, 0, 0));
        viewerBar.addView(pill("+", () -> a.adjustVrIpd(1f)), lp(dp(40), dp(44), 0, 0, dp(8), 0));
        Icon hs = round("hand_tracking_filled_24", "Hand tracking", a::cycleVrHandsMode), pt = round("passthrough_on_filled_24", "Passthrough", a::togglePhonePassthrough),
                gz = round("eye_tracking_on_filled_24", "Gaze click", a::toggleVrGaze);
        viewerBar.addView(hs);
        viewerBar.addView(pt);
        viewerBar.addView(gz);
        binders.add(() -> { lit(hs, a.camHandsOn); lit(pt, a.phonePtOn); lit(gz, a.gazeClickOn); });
        viewerBar.addView(round("x_recenter", "Recenter", a::recenterPhone));
        viewerBar.addView(round("settings_filled_24", "Settings", () -> openSheet(true)));
        Icon menu = round("meta_filled_24", "Menu", a::menuButton);
        ((LinearLayout.LayoutParams) menu.getLayoutParams()).rightMargin = 0;
        viewerBar.addView(menu);
        root.addView(viewerBar, at(-2, -2, Gravity.TOP | Gravity.CENTER_HORIZONTAL, 0, dp(10), 0, 0));
        binders.add(() -> {
            viewerName.setText(MainActivity.VR_PRESET_NAMES[a.vrBoxPreset]);
            viewerIpd.setText(Math.round(a.vrBoxIpdMm) + " mm");
        });
    }

    private TextView pill(String s, Runnable r) {
        TextView t = text(s, 13.5f, TEXT, true);
        t.setGravity(Gravity.CENTER);
        t.setPadding(dp(14), 0, dp(14), 0);
        t.setBackground(box(CARD, 22, 0));
        tap(t, () -> { r.run(); keepViewerBar(); });
        return t;
    }

    private void hideViewerBar() { if (a.vrBoxOn && !sheetOpen) fade(viewerBar, false); }

    /** The bar would sit in the middle of the lenses, so it leaves by itself. */
    private void keepViewerBar() {
        root.removeCallbacks(hideViewer);
        if (!a.vrBoxOn) return;
        fade(viewerBar, true);
        root.postDelayed(hideViewer, 7000);
    }

    /** A touch that no button took. True = it only brought the viewer bar back. */
    boolean overlayTouch(MotionEvent ev) {
        if (!a.vrBoxOn || ev.getActionMasked() != MotionEvent.ACTION_DOWN || ev.getY() > root.getHeight() * 0.18f) return false;
        boolean was = viewerBar.getVisibility() == View.VISIBLE;
        keepViewerBar();
        return !was;
    }

    // ------------------------------------------------------------------ settings panel

    private void buildSheet() {
        scrim = new View(a);
        scrim.setBackgroundColor(0x80060A10);
        scrim.setVisibility(View.GONE);
        scrim.setOnClickListener(v -> openSheet(false));
        root.addView(scrim, new FrameLayout.LayoutParams(-1, -1));

        sheet = new ScrollView(a);
        sheet.setBackground(box(PANEL, 24, GLASS_EDGE));
        sheet.setClipToOutline(true);
        sheet.setVerticalScrollBarEnabled(false);
        sheet.setVisibility(View.GONE);
        LinearLayout col = line(false);
        col.setPadding(dp(18), dp(14), dp(18), dp(18));
        sheet.addView(col);

        LinearLayout head = line(true);
        head.addView(text("Settings", 19, TEXT, true), new LinearLayout.LayoutParams(0, -2, 1f));
        Icon x = new Icon(a, "close_filled_24", 20);
        x.setContentDescription("Close");
        x.setBackground(box(CARD, 20, 0));
        tap(x, () -> openSheet(false));
        head.addView(x, lp(dp(40), dp(40), 0, 0, 0, 0));
        col.addView(head);

        LinearLayout tiles = line(true);
        tile(tiles, "browser_filled_24", "Browser", () -> a.shell.openBrowserQuick());
        tile(tiles, "camera_filled_24", "Photo", () -> a.shell.triggerPhoto());
        tile(tiles, "video_camera_filled_24", "Record", () -> a.shell.triggerRecording());
        tile(tiles, "keyboard_filled_24", "Keyboard", () -> a.shell.toggleKeyboardQuick());
        tile(tiles, "microphone_on_filled_24", "Voice", () -> a.shell.triggerVoice());
        col.addView(tiles, lp(-1, -2, 0, dp(12), 0, 0));

        section(col, "Controls");
        pick(col, "Right stick", new String[]{"Aim", "Look"}, () -> a.aimModeOn ? 0 : 1, i -> a.toggleAimMode());
        pick(col, "Main hand", new String[]{"Left", "Right"}, () -> a.leftHandedOn ? 0 : 1, i -> a.toggleLeftHanded());
        pick(col, "Height", new String[]{"Standing", "Seated"}, () -> a.standingOn ? 0 : 1, i -> a.toggleStanding());
        toggle(col, "Look around by moving the phone", () -> a.gyroOn, a::toggleGyro);
        toggle(col, "Invert dragging", () -> a.invertDragOn, a::toggleInvertDrag);
        slider(col, "Look speed", () -> (a.gyroSens - 0.4f) / 1.8f, () -> String.format(Locale.US, "%.1f×", a.gyroSens),
                v -> { a.gyroSens = 0.4f + Math.round(v * 18f) * 0.1f; MainActivity.nativeSetPhoneGyroSens(a.gyroSens); });
        slider(col, "Button visibility", () -> (opacity - 0.35f) / 0.65f, () -> Math.round(opacity * 100) + "%", v -> opacity = 0.35f + 0.65f * v);

        section(col, "Apps");
        toggle(col, "Open apps in Metulas windows", () -> a.windows().on(), () -> a.windows().flip());

        section(col, "Hand tracking");
        pick(col, "Camera", new String[]{"Back", "Selfie"}, () -> a.frontCamHands ? 1 : 0, i -> a.toggleHandsCameraSide());
        pick(col, "Movement", new String[]{"Free (6DoF)", "Steady (3DoF)"}, () -> a.handDof6 ? 0 : 1, i -> {
            a.handDof6 = i == 0;
            if (a.camHandsOn) a.enableCamHands(true, a.handDof6); else refresh();
        });
        toggle(col, "Camera preview", () -> a.handPipOn, a::toggleHandPip);
        toggle(col, "Passthrough background", () -> a.phonePtOn, a::togglePhonePassthrough);

        section(col, "Phone VR viewer");
        toggle(col, "Split screen for a viewer", () -> a.vrBoxOn, a::toggleVrBox);
        toggle(col, "Click by looking", () -> a.gazeClickOn, a::toggleVrGaze);
        int n = MainActivity.VR_PRESET_NAMES.length;
        for (int r = 0; r < n; r += 4) {
            LinearLayout row = line(true);
            for (int i = r; i < Math.min(n, r + 4); i++) {
                final int k = i;
                TextView t = text(MainActivity.VR_PRESET_NAMES[i], 12, TEXT, true);
                t.setGravity(Gravity.CENTER);
                t.setSingleLine(true);
                t.setEllipsize(TextUtils.TruncateAt.END);
                tap(t, () -> a.applyVrBoxPreset(k, true));
                row.addView(t, weight(dp(40), i == r ? 0 : dp(6)));
                binders.add(() -> t.setBackground(box(a.vrBoxPreset == k ? ACCENT : CARD, 12, 0)));
            }
            col.addView(row, lp(-1, -2, 0, dp(8), 0, 0));
        }
        col.addView(new View(a), lp(-1, dp(8), 0, 0, 0, 0));
        slider(col, "Lens size", () -> (a.vrBoxLensScale - 0.65f) / 0.65f, () -> Math.round(a.vrBoxLensScale * 100f) + "%", v -> { a.vrBoxLensScale = 0.65f + 0.65f * v; a.pushVrBoxOptics(); });
        slider(col, "Eye distance", () -> (a.vrBoxIpdMm - 52f) / 24f, () -> Math.round(a.vrBoxIpdMm) + " mm", v -> { a.vrBoxIpdMm = 52f + Math.round(24f * v); a.pushVrBoxOptics(); });
        slider(col, "Lens distortion", () -> a.vrBoxDistort / 0.35f, () -> Math.round(a.vrBoxDistort * 100f) + "%", v -> { a.vrBoxDistort = 0.35f * v; a.vrBoxDistort2 = a.vrBoxDistort * 0.30f; a.pushVrBoxOptics(); });
        slider(col, "Vertical position", () -> (a.vrBoxVertShift + 0.15f) / 0.30f, () -> String.format(Locale.US, "%+d%%", Math.round(a.vrBoxVertShift * 100f)), v -> { a.vrBoxVertShift = Math.round(30f * v - 15f) * 0.01f; a.pushVrBoxOptics(); });

        root.addView(sheet, at(dp(392), -1, Gravity.END, 0, dp(10), dp(10), dp(10)));
    }

    private static LinearLayout.LayoutParams weight(int h, int left) {
        LinearLayout.LayoutParams p = new LinearLayout.LayoutParams(0, h, 1f);
        p.leftMargin = left;
        return p;
    }

    private void tile(LinearLayout row, String icon, String label, Runnable r) {
        LinearLayout t = line(false);
        t.setGravity(Gravity.CENTER);
        t.setBackground(box(CARD, 14, 0));
        t.addView(new Icon(a, icon, 22), lp(dp(24), dp(24), 0, 0, 0, dp(6)));
        t.addView(text(label, 11.5f, 0xFFC9D0DA, true), new LinearLayout.LayoutParams(-2, -2));
        t.setContentDescription(label);
        tap(t, () -> { openSheet(false); if (a.shell != null) r.run(); });
        row.addView(t, weight(dp(62), row.getChildCount() == 0 ? 0 : dp(6)));
    }

    private void section(LinearLayout col, String s) {
        col.addView(text(s, 13, 0xFF6FB4FF, true), lp(-1, -2, 0, dp(22), 0, dp(4)));
    }

    private LinearLayout row(LinearLayout col, String label) {
        LinearLayout r = line(true);
        r.addView(text(label, 14.5f, TEXT, false), new LinearLayout.LayoutParams(0, -2, 1f));
        col.addView(r, lp(-1, dp(48), 0, 0, 0, 0));
        return r;
    }

    private void toggle(LinearLayout col, String label, java.util.function.BooleanSupplier get, Runnable flip) {
        LinearLayout r = row(col, label);
        Toggle t = new Toggle();
        r.addView(t, lp(dp(46), dp(26), 0, 0, 0, 0));
        r.setContentDescription(label);
        r.setOnClickListener(v -> { v.performHapticFeedback(HapticFeedbackConstants.KEYBOARD_TAP); flip.run(); });
        binders.add(() -> t.set(get.getAsBoolean()));
    }

    private void pick(LinearLayout col, String label, String[] opts, java.util.function.IntSupplier get, IntConsumer set) {
        LinearLayout r = row(col, label);
        Seg s = new Seg(opts, null, 38, false, set);
        r.addView(s, lp(dp(214), dp(38), 0, 0, 0, 0));
        binders.add(() -> s.select(get.getAsInt()));
    }

    private void slider(LinearLayout col, String label, java.util.function.Supplier<Float> get, java.util.function.Supplier<String> val, Consumer<Float> set) {
        LinearLayout r = row(col, label);
        TextView v = text("", 13, DIM, true);
        v.setGravity(Gravity.END);
        Slide s = new Slide(f -> { set.accept(f); v.setText(val.get()); pads(); });
        r.addView(s, lp(dp(164), dp(44), 0, 0, 0, 0));
        r.addView(v, lp(dp(50), -2, 0, 0, 0, 0));
        binders.add(() -> { s.set(get.get()); v.setText(val.get()); });
    }

    void openSheet(boolean open) {
        if (sheetOpen == open) return;
        sheetOpen = open;
        if (open) { releaseAll(); refresh(); }
        fade(scrim, open);
        float w = dp(410);
        sheet.animate().cancel();
        if (open) {
            sheet.setTranslationX(w);
            sheet.setVisibility(View.VISIBLE);
            sheet.animate().translationX(0f).setDuration(220).setInterpolator(new android.view.animation.DecelerateInterpolator(1.8f)).withEndAction(null).start();
        } else {
            sheet.animate().translationX(w).setDuration(170).setInterpolator(new android.view.animation.AccelerateInterpolator()).withEndAction(() -> sheet.setVisibility(View.GONE)).start();
            keepViewerBar();
        }
    }

    /** Back key: closes the panel first. */
    boolean back() {
        if (!sheetOpen) return false;
        openSheet(false);
        return true;
    }

    // ------------------------------------------------------------------ state -> views

    private void pads() {
        padLeft.setAlpha(opacity);
        padRight.setAlpha(opacity);
    }

    private static void show(View v, boolean on) { v.setVisibility(on ? View.VISIBLE : View.GONE); }

    void refresh() {
        boolean vr = a.vrBoxOn, full = !vr && !a.hudCollapsed, pad = !vr && a.ctrlUiOn && !a.camHandsOn;
        if (!pad && padLeft.getVisibility() == View.VISIBLE) releaseAll();
        show(leftTop, full);
        show(modeSeg, full);
        show(rightTop, full);
        show(showBtn, !vr && a.hudCollapsed);
        show(padLeft, pad);
        show(padRight, pad);
        show(handsBar, full && a.camHandsOn);
        show(pip, a.camHandsOn && a.handPipOn && !vr);
        if (vr) { if (viewerBar.getVisibility() != View.VISIBLE) keepViewerBar(); } else { root.removeCallbacks(hideViewer); viewerBar.animate().cancel(); viewerBar.setVisibility(View.GONE); }
        modeSeg.labels(a.getResources().getDisplayMetrics().widthPixels / d >= 720f);
        modeSeg.select(a.camHandsOn ? 2 : a.ctrlUiOn ? 1 : 0);
        lookStick.label(a.aimModeOn ? "Aim" : "Look");
        for (Runnable r : binders) r.run();
        if (!a.camHandsOn) { hands.l = hands.r = false; }
        showHands();
        pads();
        save();
    }
}
