package com.stormwiwormpi.metulas;

import android.content.Intent;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.Rect;
import android.graphics.RectF;
import android.graphics.Typeface;
import android.os.Environment;
import android.os.SystemClock;
import android.text.Layout;
import android.text.StaticLayout;
import android.text.TextPaint;

import org.json.JSONArray;
import org.json.JSONObject;

import java.io.BufferedReader;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.io.InputStreamReader;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;
import java.util.Locale;

/**
 * The desktop view of the SteamVR and Rift menus. Like the real ones it shows the PC's own screen, which the PC's browser shares (see {@link WebShare}); mouse and
 * keyboard go over Bluetooth. Without a PC there is a desktop that runs on the headset, with movable windows: web browser, files, photos, notes, calculator, terminal
 * and the installed apps.
 */
final class Desk {
    private static final float BAR = 60f, TASK = 56f, TITLE = 40f;
    private final Shell s;
    final BtRemote bt;                  // mouse and keyboard over Bluetooth
    void release() { share.stop(); bt.stop(); }
    final WebShare share;                // the PC's screen
    private int mode;                   // 0 = this headset, 1 = the PC
    private int popup;                  // 0 none, 2 keys, 3 options, 4 start menu, 5 mouse and keyboard
    private volatile long lastDraw;
    private boolean shown;

    // look
    private boolean steam;
    private int cBar, cCard, cBtn, cHover, cAccent, cText, cSub, cWin, cTitle;
    private float rad;
    private Typeface reg, med;

    Desk(Shell s) {
        this.s = s;
        share = new WebShare(s.act, s.prefs, s.gpuVideo, this::dirty);
        bt = new BtRemote(s.act, s.prefs, this::dirty);
        mode = s.prefs.getInt("desk_mode", 1);
        loadNotes();
        loadWins();
    }

    private void dirty() {
        for (Shell.Page p : new Shell.Page[]{Shell.Page.BROWSER, Shell.Page.QUICK, Shell.Page.PC}) { int i = s.findOpen(p); if (i >= 0) s.markDirty(Shell.SLOT_PANEL[i]); }
    }

    private void later(Runnable r) { s.post(() -> { r.run(); dirty(); }); }

    /** Every frame, from Shell: the PC is only looked for and shown while the desktop is really on screen. */
    void tick(boolean open, boolean visible) {
        final boolean game = OverlayBridgeServer.inGame();
        final long now = SystemClock.uptimeMillis();
        if (open && mode == 1) {
            share.start();
            share.setPaused(!visible || !game && (s.guard.active() || s.power.active()));
            if (!visible && s.gpuVideo.isCurrent(WebShare.LIVE)) s.gpuVideo.hide();
            shareAt = now;
            if (share.connected && s.prefs.contains("bt_pc") && bt.state == BtRemote.OFF) bt.start(false);
            if (popup == 5 && bt.state == BtRemote.ASK && now - askedAt > 700) { askedAt = now; bt.start(false); }      // the answer may have come in
        } else {
            // a shared screen only pauses, and the PC may still connect for a while: sharing again would mean taking the headset off
            share.setPaused(true);
            if (s.gpuVideo.isCurrent(WebShare.LIVE)) s.gpuVideo.stop();
            if (shown) OverlayBridgeServer.livePlace(-1, null);
            if (share.linked) shareAt = now;
            if (now - shareAt > 600000L) share.stop();
            if (!share.connected && bt.state > BtRemote.IMPOSSIBLE) bt.stop();
        }
        if (share.linked && now - noted > 60000L) { noted = now; s.prefs.edit().putLong("webshare_live", System.currentTimeMillis()).apply(); }
        shown = open && mode == 1;
        if (calcFlash > 0 && --calcFlash == 0) dirty();
    }
    private long noted;
    /** The PC shared its screen a moment ago and Metulas was started again since: its browser is looking for us. */
    static boolean waited(android.content.SharedPreferences p) { long d = System.currentTimeMillis() - p.getLong("webshare_live", 0); return d > 0 && d < 600000L; }
    /** Listens for the PC without the desktop being open. */
    void listen() { shareAt = SystemClock.uptimeMillis(); share.start(); }

    void setMode(int m) {
        mode = m;
        popup = 0;
        s.prefs.edit().putInt("desk_mode", m).apply();
        if (s.keyboardOpen) s.closeKeyboard();
        dirty();
    }

    int mode() { return mode; }

    // ------------------------------------------------------------------ drawing

    private void look() {
        steam = s.isSteam();
        reg = s.tfRegular; med = s.tfMedium;
        if (steam) {
            cBar = 0xFF0B1016; cCard = 0xFF1B222C; cBtn = 0xFF23262E; cHover = 0xFF3D4450; cAccent = 0xFF1A9FFF;
            cText = 0xFFFFFFFF; cSub = 0xFF9AA3AE; cWin = 0xFF141A22; cTitle = 0xFF1F2630; rad = 6f;
        } else {
            cBar = 0xFF161616; cCard = 0xFF242424; cBtn = 0xFF333333; cHover = 0xFF5A5A5A; cAccent = 0xFF0880FA;
            cText = 0xFFEEEEEE; cSub = 0xFFA3A3A3; cWin = 0xFF1C1C1C; cTitle = 0xFF2B2B2B; rad = 4f;
        }
    }

    void draw(Canvas c, float W, float H) {
        lastDraw = SystemClock.uptimeMillis();
        look();
        s.fill.setShader(null);
        s.fill.setStyle(Paint.Style.FILL);
        RectF body = new RectF(0, BAR, W, H);
        if (s.pcElsewhere()) return;
        if (mode == 1 && share.connected) drawShare(c, body);
        else if (mode == 1) drawConnect(c, body);
        else drawLocal(c, body);
        drawBar(c, W);
        if (popup == 2) drawKeys(c, body);
        else if (popup == 3) drawOptions(c, body);
        else if (popup == 5) drawBluetooth(c, body);
    }

    private float text(Canvas c, String t, float x, float y, float size, int col, boolean bold, Paint.Align al, float maxW) {
        return s.txt(c, t, x, y, size, col, bold ? med : reg, al, maxW);
    }

    /** A labelled button; returns its right edge. */
    private float btn(Canvas c, String id, float x, float y, float h, String label, boolean on, Runnable r) {
        float w = s.measure(label, 17f, med) + 32f;
        btn(c, id, new RectF(x, y, x + w, y + h), label, on, r);
        return x + w;
    }

    private void btn(Canvas c, String id, RectF r, String label, boolean on, Runnable run) {
        s.button(c, s.MP, id, r, rad, on ? cAccent : cBtn, on ? 0x33FFFFFF : cHover, () -> { s.snd.play(Sounds.SELECT); run.run(); dirty(); });
        text(c, label, r.centerX(), r.centerY() + 6f, 17f, cText, true, Paint.Align.CENTER, r.width() - 12f);
    }

    private void iconBtn(Canvas c, String id, RectF r, String icon, boolean on, Runnable run) {
        s.button(c, s.MP, id, r, rad, on ? cAccent : cBtn, on ? 0x33FFFFFF : cHover, () -> { s.snd.play(Sounds.SELECT); run.run(); dirty(); });
        glyph(c, icon, r.centerX(), r.centerY(), 24f, cText);
    }

    private void drawBar(Canvas c, float W) {
        s.rrect(c, 0, 0, W, BAR, 0, cBar);
        float y = 8f, h = BAR - 16f, x = 10f;
        final boolean aside = s.page() == Shell.Page.PC;          // its own window next to the menu
        float rx = W - 10f;
        if (aside) {
            text(c, share.pcName, x + 6f, y + h / 2f + 7f, 20f, cText, true, Paint.Align.LEFT, 420f);
            iconBtn(c, "close", new RectF(rx - 52f, y, rx, y + h), "close", false, () -> s.closeMain(true));
            rx -= 60f;
            btn(c, "dsk:front", new RectF(rx - 150f, y, rx, y + h), "Open in menu", false, s::pcFront);
            rx -= 158f;
        } else {
            x = btn(c, "dsk:local", x, y, h, "This headset", mode == 0, () -> setMode(0)) + 8f;
            btn(c, "dsk:pc", x, y, h, share.connected ? share.pcName : "PC screen", mode == 1, () -> setMode(1));
        }
        if (mode == 1 && share.connected) {
            RectF r = new RectF(rx - 52f, y, rx, y + h);
            iconBtn(c, "dsk:opt", r, "gear", popup == 3, () -> popup = popup == 3 ? 0 : 3);
            r = new RectF(r.left - 98f, y, r.left - 8f, y + h);
            btn(c, "dsk:bye", r, "Stop", false, () -> { popup = 0; share.disconnect(); });
            if (bt.state == BtRemote.ON) {
                r = new RectF(r.left - 60f, y, r.left - 8f, y + h);
                iconBtn(c, "dsk:kb", r, "keyboard", s.keyboardOpen, () -> { if (s.keyboardOpen) s.closeKeyboard(); else s.openKeyboard("desk_pc"); });
                r = new RectF(r.left - 86f, y, r.left - 8f, y + h);
                btn(c, "dsk:keys", r, "Keys", popup == 2, () -> popup = popup == 2 ? 0 : 2);
                btn(c, "dsk:rclick", new RectF(r.left - 126f, y, r.left - 8f, y + h), "Right-click", rightNext, () -> rightNext = !rightNext);
            } else btn(c, "dsk:bt", new RectF(r.left - 218f, y, r.left - 8f, y + h), "Mouse and keyboard", popup == 5, () -> { popup = popup == 5 ? 0 : 5; if (popup == 5) bt.start(true); });
        }
    }

    // ------------------------------------------------------------------ the PC's screen

    private boolean rightNext;
    private RectF pcRect;
    private float downX, downY, lastTapX = -9, lastTapY = -9;
    private long downAt, lastTapAt, lastMove;
    private int press;                  // 0 up, 1 waiting to see what it becomes, 2 dragging, 3 done

    private static final Paint HOLE = new Paint();
    static { HOLE.setXfermode(new android.graphics.PorterDuffXfermode(android.graphics.PorterDuff.Mode.CLEAR)); }

    /** What the PC's browser shares: the graphics chip draws it under a hole in this window. */
    private void drawShare(Canvas c, RectF b) {
        s.fill.setColor(0xFF000000);
        c.drawRect(b, s.fill);
        int w = share.width, h = share.height;
        if (w <= 0 || h <= 0 || !share.showing()) {
            text(c, share.problem != null ? share.problem : OverlayBridgeServer.liveRefused() ? "This game can't show your PC. Open the desktop in Metulas itself." : "Getting the picture from " + share.pcName + "…", b.centerX(), b.centerY(), 24f, cSub, false, Paint.Align.CENTER, b.width() - 60f);
            spinner(c, b.centerX(), b.centerY() + 40f);
            if (w <= 0 || h <= 0) return;
        }
        float k = Math.min(b.width() / w, b.height() / h), hw = w * k / 2, hh = h * k / 2;
        RectF r = new RectF(b.centerX() - hw, b.centerY() - hh, b.centerX() + hw, b.centerY() + hh);
        float[] m = new float[9];
        c.getMatrix().getValues(m);
        RectF at = new RectF(m[0] * r.left + m[2], m[4] * r.top + m[5], m[0] * r.right + m[2], m[4] * r.bottom + m[5]);
        if (OverlayBridgeServer.inGame()) OverlayBridgeServer.livePlace(s.MP, new RectF(at.left / c.getWidth(), at.top / c.getHeight(), at.right / c.getWidth(), at.bottom / c.getHeight()));
        else {
            s.gpuVideo.under = true;
            s.gpuVideo.place(s.MP, at, c.getWidth(), c.getHeight(), 1f, 0f);
        }
        if (share.showing()) c.drawRect(r, HOLE);
        pcRect = r;
        s.region(s.MP, "dsk:screen", r, null).pad = new Shell.Pad() {
            @Override public void on(int phase, float x, float y) {
                if (bt.state == BtRemote.ON) pcPointer(phase, x, y);
                else if (phase == 0) { popup = 0; hintAt = SystemClock.uptimeMillis(); dirty(); }
            }
            @Override public void scroll(float x, float y, float amount) {
                if (bt.state == BtRemote.ON) bt.wheel(Math.round(amount * 26f), x / pcRect.width(), y / pcRect.height());
            }
        };
        if (SystemClock.uptimeMillis() - hintAt < 3500) {
            RectF n = new RectF(b.centerX() - 330f, b.bottom - 58f, b.centerX() + 330f, b.bottom - 14f);
            s.rrect(c, n.left, n.top, n.right, n.bottom, 22f, 0xE8181C22);
            text(c, "This only shows the PC. Choose Mouse and keyboard above to use it.", n.centerX(), n.centerY() + 6f, 18f, cText, false, Paint.Align.CENTER, 640f);
        }
    }
    private long hintAt = -9999, shareAt, askedAt;

    /** Pointer to mouse: a tap clicks, a drag drags, holding still right-clicks. phase: 0 down, 1 move, 2 up, 3 hover. */
    private void pcPointer(int phase, float x, float y) {
        if (pcRect == null) return;
        float w = pcRect.width(), h = pcRect.height();
        long now = SystemClock.uptimeMillis();
        if (phase == 3) {
            if (now - lastMove >= 16) { lastMove = now; bt.move(x / w, y / h); }
        } else if (phase == 0) {
            popup = 0;
            if (now - lastTapAt < 500 && Math.hypot(x - lastTapX, y - lastTapY) < 26f) { x = lastTapX; y = lastTapY; }   // a steady double-click
            downX = x; downY = y; downAt = now;
            press = 1;
            bt.move(x / w, y / h);
        } else if (phase == 1) {
            if (press == 1 && Math.hypot(x - downX, y - downY) > 14f) {
                press = 2;
                bt.button(rightNext ? 1 : 0, true, downX / w, downY / h);
            } else if (press == 1 && now - downAt > 550) {
                press = 3;
                click(1, downX / w, downY / h);
                s.snd.play(Sounds.SELECT);
            }
            if (press == 2 && now - lastMove >= 12) { lastMove = now; bt.move(x / w, y / h); }
        } else {
            if (press == 2) {
                bt.button(rightNext ? 1 : 0, false, x / w, y / h);
                rightNext = false;
            } else if (press == 1) {
                click(rightNext ? 1 : 0, downX / w, downY / h);
                rightNext = false;
                lastTapX = downX; lastTapY = downY; lastTapAt = now;
            }
            press = 0;
            dirty();
        }
    }

    private void click(int b, float x, float y) { bt.button(b, true, x, y); bt.button(b, false, x, y); }

    private void sheet(Canvas c, RectF r) {
        s.region(s.MP, "dsk:sheet", r, null).pad = QUIET;
        s.rrect(c, r.left, r.top, r.right, r.bottom, rad * 2, steam ? 0xFA10161E : 0xFA1E1E1E);
        s.outline(c, r, rad * 2, 0x30FFFFFF, 1.4f);
    }

    private static final Shell.Pad QUIET = new Shell.Pad() {
        @Override public void on(int phase, float x, float y) { }
        @Override public void scroll(float x, float y, float amount) { }
    };

    private static final Object[][] KEYS = {
            {"Esc", 0, 0x1B}, {"Tab", 0, 0x09}, {"Enter", 0, 0x0D}, {"Backspace", 0, 0x08}, {"Delete", 0, 0x2E}, {"Home", 0, 0x24}, {"End", 0, 0x23}, {"←", 0, 0x25}, {"↑", 0, 0x26}, {"↓", 0, 0x28}, {"→", 0, 0x27},
            {"Copy", BtRemote.CTRL, 0x43}, {"Cut", BtRemote.CTRL, 0x58}, {"Paste", BtRemote.CTRL, 0x56}, {"Undo", BtRemote.CTRL, 0x5A}, {"Redo", BtRemote.CTRL, 0x59}, {"Select all", BtRemote.CTRL, 0x41}, {"Find", BtRemote.CTRL, 0x46}, {"Save", BtRemote.CTRL, 0x53}, {"Refresh", 0, 0x74}, {"Full screen", 0, 0x7A},
            {"Start menu", 0, 0x5B}, {"Next window", BtRemote.ALT, 0x09}, {"All windows", BtRemote.WIN, 0x09}, {"Show desktop", BtRemote.WIN, 0x44}, {"File Explorer", BtRemote.WIN, 0x45}, {"Close window", BtRemote.ALT, 0x73}, {"Task Manager", BtRemote.CTRL | BtRemote.SHIFT, 0x1B},
            {"Play / pause", 0, 0xB3}, {"Previous", 0, 0xB1}, {"Next", 0, 0xB0}, {"Volume −", 0, 0xAE}, {"Volume +", 0, 0xAF}, {"Mute", 0, 0xAD}};

    private void drawKeys(Canvas c, RectF b) {
        RectF r = new RectF(b.right - 900f, b.top + 8f, b.right - 10f, b.top + 262f);
        sheet(c, r);
        float x = r.left + 16f, y = r.top + 16f;
        for (int i = 0; i < KEYS.length; i++) {
            final Object[] k = KEYS[i];
            float w = s.measure((String) k[0], 17f, med) + 32f;
            if (x + w > r.right - 16f) { x = r.left + 16f; y += 46f; }
            btn(c, "dsk:key:" + i, x, y, 40f, (String) k[0], false, () -> bt.key((Integer) k[1], (Integer) k[2]));
            x += w + 8f;
        }
    }

    private static final String BT_HINT = "In Windows: Settings, Bluetooth & devices, Add device, Bluetooth.";
    /** How the PC gets its mouse and keyboard from the headset without a program. */
    private void drawBluetooth(Canvas c, RectF b) {
        RectF r = new RectF(b.right - 640f, b.top + 8f, b.right - 10f, b.top + 312f);
        sheet(c, r);
        float x = r.left + 24f, y = r.top + 44f, w = r.width() - 48f;
        int st = bt.state;
        text(c, "Mouse and keyboard over Bluetooth", x, y, 24f, cText, true, Paint.Align.LEFT, w);
        text(c, "Your PC sees the headset as a Bluetooth keyboard with a mouse.", x, y + 32f, 18f, cSub, false, Paint.Align.LEFT, w);
        y += 80f;
        if (st == BtRemote.IMPOSSIBLE) {
            text(c, "This headset doesn’t let an app be a Bluetooth keyboard.", x, y, 20f, 0xFFFF8080, true, Paint.Align.LEFT, w);
            text(c, "Use your PC’s own mouse and keyboard; the picture here follows along.", x, y + 32f, 18f, cSub, false, Paint.Align.LEFT, w);
        } else if (st == BtRemote.ASK || st == BtRemote.OFF) {
            text(c, "Metulas needs your OK to use Bluetooth.", x, y, 20f, cText, true, Paint.Align.LEFT, w);
            btn(c, "dsk:btask", new RectF(x, y + 26f, x + 190f, y + 74f), "Ask again", true, () -> bt.start(true));
        } else if (st == BtRemote.SWITCHED_OFF) {
            text(c, "Bluetooth is off.", x, y, 20f, cText, true, Paint.Align.LEFT, w);
            btn(c, "dsk:bton", new RectF(x, y + 26f, x + 230f, y + 74f), "Bluetooth settings", true, () -> { bt.stop(); s.doAction("bluetooth"); });
        } else {
            if (bt.lowEnergy()) {
                text(c, "1.  On your PC, add “" + bt.ownName() + "”.", x, y, 20f, cText, true, Paint.Align.LEFT, w);
                text(c, BT_HINT, x + 28f, y + 28f, 17f, cSub, false, Paint.Align.LEFT, w - 28f);
                text(c, "2.  If the headset asks whether to pair, choose Pair.", x, y + 70f, 20f, cText, true, Paint.Align.LEFT, w);
            } else {
                text(c, "1.  Make the headset visible.", x, y, 20f, cText, true, Paint.Align.LEFT, w - 200f);
                btn(c, "dsk:btsee", new RectF(r.right - 24f - 170f, y - 28f, r.right - 24f, y + 14f), "Make visible", true, () -> { if (!bt.showItself()) s.doAction("bluetooth"); });
                text(c, "2.  On your PC, add “" + bt.ownName() + "”.", x, y + 46f, 20f, cText, true, Paint.Align.LEFT, w);
                text(c, BT_HINT, x + 28f, y + 74f, 17f, cSub, false, Paint.Align.LEFT, w - 28f);
            }
            text(c, "3.  Share your main screen: the pointer follows that one.", x, y + 114f, 20f, cText, true, Paint.Align.LEFT, w);
            spinner(c, x + 12f, r.bottom - 32f);
            text(c, st == BtRemote.STARTING ? "Getting ready…" : "Waiting for your PC…", x + 36f, r.bottom - 26f, 17f, cSub, false, Paint.Align.LEFT, w);
        }
    }

    private void drawOptions(Canvas c, RectF b) {
        RectF r = new RectF(b.right - 520f, b.top + 8f, b.right - 10f, b.top + 238f);
        sheet(c, r);
        float x = r.left + 22f, y = r.top + 22f;
        text(c, share.pcName + "  ·  " + Math.round(share.rate()) + " pictures per second", x, y + 14f, 18f, cSub, false, Paint.Align.LEFT, 470f);
        y += 36f;
        text(c, "Picture", x, y + 27f, 19f, cText, true, Paint.Align.LEFT, 120f);
        String[] q = {"Fast", "Balanced", "Sharp"};
        float bx = r.left + 200f;
        for (int i = 0; i < 3; i++) {
            final int fi = i;
            bx = btn(c, "dsk:q:" + i, bx, y, 40f, q[i], share.sharpness() == i, () -> { s.prefs.edit().putInt("pclink_sharp", fi).apply(); share.applySettings(); }) + 6f;
        }
        y += 56f;
        y = option(c, r, y, "PC sound in the headset", "pclink_sound", true);
        btn(c, "dsk:other2", new RectF(x, y + 6f, x + 224f, y + 50f), "Disconnect", false, () -> { popup = 0; share.disconnect(); });
        btn(c, "dsk:newcode", new RectF(x + 236f, y + 6f, r.right - 22f, y + 50f), "New code", false, () -> { popup = 0; share.disconnect(); share.newCode(); });
    }

    private float option(Canvas c, RectF r, float y, String label, String pref, boolean def) {
        boolean on = s.prefs.getBoolean(pref, def);
        text(c, label, r.left + 22f, y + 27f, 19f, cText, true, Paint.Align.LEFT, 330f);
        btn(c, "dsk:" + pref, new RectF(r.right - 112f, y, r.right - 22f, y + 40f), on ? "On" : "Off", on, () -> { s.prefs.edit().putBoolean(pref, !on).apply(); share.applySettings(); });
        return y + 54f;
    }

    // ------------------------------------------------------------------ connecting

    /** The way that needs nothing on the PC: its own browser shares the screen on a page from this headset. */
    private void drawConnect(Canvas c, RectF b) {
        s.fillGrad(c, b.left, b.top, b.right, b.bottom, 0f, steam ? 0xFF0F1A28 : 0xFF262626, steam ? 0xFF0A0F16 : 0xFF121212);
        float x = b.left + 56f, y = b.top + 66f, w = b.width() - 112f;
        text(c, "Your PC, in VR", x, y, 38f, cText, true, Paint.Align.LEFT, w);
        text(c, "No program needed. Your PC’s own browser sends its screen and sound over your Wi-Fi.", x, y + 36f, 21f, cSub, false, Paint.Align.LEFT, w);
        String url = share.address();
        RectF card = new RectF(x, y + 66f, b.right - 56f, y + 226f);
        s.rrect(c, card.left, card.top, card.right, card.bottom, rad * 2, cCard);
        float split = card.left + card.width() * .68f;
        text(c, "On your PC, open this in Chrome or Edge", card.left + 30f, card.top + 46f, 19f, cSub, false, Paint.Align.LEFT, split - card.left - 40f);
        text(c, url == null ? "Connect the headset to Wi-Fi first" : url, card.left + 30f, card.top + 104f, url == null ? 30f : 44f, cText, true, Paint.Align.LEFT, split - card.left - 40f);
        s.fill.setColor(0x26FFFFFF);
        c.drawRect(split, card.top + 26f, split + 1.5f, card.bottom - 26f, s.fill);
        text(c, "Code", split + 34f, card.top + 46f, 19f, cSub, false, Paint.Align.LEFT, 200f);
        text(c, share.code(), split + 34f, card.top + 106f, 50f, cText, true, Paint.Align.LEFT, 300f);
        spinner(c, card.left + 40f, card.bottom - 24f);
        text(c, share.problem != null ? share.problem : share.linked ? "Your PC is connected. Choose Share my screen there." : share.seen ? "The page is open on your PC. Type the code there." : "Waiting for your PC…", card.left + 64f, card.bottom - 18f, 17f, share.problem != null ? 0xFFFF8080 : cSub, false, Paint.Align.LEFT, split - card.left - 80f);
        String[][] steps = {
                {"Your browser warns you once", "The page comes from this headset, not from the internet. Choose Advanced, then Continue."},
                {"Type the code, then choose Share my screen", "Allow the local network if it asks. Pick Entire screen, with sound if you want to hear it."},
                {"Put the headset back on", "Your screen pops up by itself, also while a game is paused. Next time the PC remembers the code."}};
        y = card.bottom + 30f;
        for (int i = 0; i < 3; i++) {
            s.fill.setColor(cAccent);
            c.drawCircle(x + 20f, y + 20f, 20f, s.fill);
            text(c, String.valueOf(i + 1), x + 20f, y + 27f, 20f, 0xFFFFFFFF, true, Paint.Align.CENTER, 0);
            text(c, steps[i][0], x + 58f, y + 18f, 21f, cText, true, Paint.Align.LEFT, w - 60f);
            text(c, steps[i][1], x + 58f, y + 45f, 17f, cSub, false, Paint.Align.LEFT, w - 60f);
            y += 72f;
        }
        text(c, "Mouse and keyboard can go over Bluetooth once your screen is here.", x, b.bottom - 28f, 17f, cSub, false, Paint.Align.LEFT, w);
    }

    private void spinner(Canvas c, float x, float y) {
        s.fill.setShader(null);
        for (int i = 0; i < 8; i++) {
            double a = i * Math.PI / 4;
            int al = 60 + (int) (195 * (((i - (int) (s.t * 10)) % 8 + 8) % 8) / 7.0);
            s.fill.setColor((al << 24) | (cAccent & 0xFFFFFF));
            c.drawCircle(x + (float) Math.cos(a) * 9f, y + (float) Math.sin(a) * 9f, 2.6f, s.fill);
        }
        spin = true;
    }
    private boolean spin;

    /** True once per redraw that had something moving in it. */
    boolean takeSpin() { boolean r = spin; spin = false; return r; }

    // ------------------------------------------------------------------ keyboard

    static boolean ownKey(String target) { return target.startsWith("desk_"); }

    /** A key from the virtual keyboard; "\b" and "\n" are backspace and enter. */
    /** 0 up, 1 down, 2 right, 3 left, on the PC. */
    void arrow(int i) { bt.key(0, new int[]{0x26, 0x28, 0x27, 0x25}[i]); }
    void typed(String target, String k) {
        boolean back = k.equals("\b"), enter = k.equals("\n");
        switch (target) {
            case "desk_pc":
                if (back) bt.key(0, 0x08); else if (enter) bt.key(0, 0x0D); else bt.type(k);
                break;
            case "desk_note": noteType(k); break;
            case "desk_term":
                if (enter) runCommand(termLine.toString());
                else if (back) { if (termLine.length() > 0) termLine.setLength(termLine.length() - 1); }
                else termLine.append(k);
                break;
            case "desk_name":
                if (back) { if (nameBox.length() > 0) nameBox.setLength(nameBox.length() - 1); }
                else if (enter) finishName();
                else nameBox.append(k);
                break;
            case "desk_apps":
                if (back) { if (appSearch.length() > 0) appSearch.setLength(appSearch.length() - 1); }
                else if (enter) { List<Apps.App> l = appList(); if (!l.isEmpty()) { closeStart(); s.launch(l.get(0)); } }
                else appSearch.append(k);
                break;
            default: break;
        }
        dirty();
    }

    // ------------------------------------------------------------------ the headset's own desktop

    private static final String[] APPS = {"web", "files", "photos", "notes", "calc", "term"};
    private static final String[] APP_NAMES = {"Browser", "Files", "Photos", "Notes", "Calculator", "Terminal"};

    private static final class Win {
        final String app;
        RectF r;                        // where it sits on the desktop
        boolean max, min;
        float scroll, scrollMax;
        Win(String app, RectF r) { this.app = app; this.r = r; }
    }

    private final List<Win> wins = new ArrayList<>();   // last = in front
    private float deskW = 1480, deskH = 690;
    private Win drag;
    private int dragKind;               // 1 move, 2 size
    private float dragX, dragY;
    private RectF dragFrom, snapTo;

    static String appName(String id) { int i = Arrays.asList(APPS).indexOf(id); return i < 0 ? id : APP_NAMES[i]; }

    private Win find(String app) { for (Win w : wins) if (w.app.equals(app)) return w; return null; }

    private Win front() { for (int i = wins.size() - 1; i >= 0; i--) if (!wins.get(i).min) return wins.get(i); return null; }

    void open(String app) {
        popup = 0;
        Win w = find(app);
        if (w == null) {
            float ww = app.equals("calc") ? 330f : app.equals("notes") || app.equals("term") ? 760f : 980f, hh = app.equals("calc") ? 480f : 540f;
            float o = wins.size() % 5 * 34f, x = Math.min(140f + o, Math.max(0, deskW - ww)), y = Math.min(24f + o, Math.max(0, deskH - hh));
            w = new Win(app, new RectF(x, y, x + ww, y + Math.min(hh, deskH)));
            wins.add(w);
        }
        w.min = false;
        raise(w);
        if (app.equals("files")) listDir(dir);
        if (app.equals("photos") && photo == null) loadPhotos(null);
        saveWins();
        dirty();
    }

    private void raise(Win w) {
        if (front() == w) return;
        wins.remove(w); wins.add(w);
        if (s.keyboardOpen) s.closeKeyboard();
    }

    private void closeWin(Win w) {
        wins.remove(w);
        if (w.app.equals("term")) stopCommand();
        if (s.keyboardOpen) s.closeKeyboard();
        s.snd.play(Sounds.DISAPPEAR2);
        saveWins();
        dirty();
    }

    private void saveWins() {
        try {
            JSONArray a = new JSONArray();
            for (Win w : wins) a.put(new JSONObject().put("a", w.app).put("x", (int) w.r.left).put("y", (int) w.r.top).put("w", (int) w.r.width()).put("h", (int) w.r.height()).put("max", w.max).put("min", w.min));
            s.prefs.edit().putString("desk_wins", a.toString()).apply();
        } catch (Exception ignored) { }
    }

    private void loadWins() {
        try {
            JSONArray a = new JSONArray(s.prefs.getString("desk_wins", "[]"));
            for (int i = 0; i < a.length(); i++) {
                JSONObject o = a.getJSONObject(i);
                if (!Arrays.asList(APPS).contains(o.getString("a"))) continue;
                Win w = new Win(o.getString("a"), new RectF(o.getInt("x"), o.getInt("y"), o.getInt("x") + Math.max(300, o.getInt("w")), o.getInt("y") + Math.max(220, o.getInt("h"))));
                w.max = o.getBoolean("max"); w.min = o.getBoolean("min");
                wins.add(w);
            }
        } catch (Exception ignored) { }
        listDir(dir);
    }

    /** Scrolling (thumbstick or dragging a list) moves the front window's contents. */
    float scroll() { Win w = front(); return mode == 0 && popup == 4 ? startScroll : mode == 0 && w != null ? w.scroll : 0; }

    void setScroll(float v) {
        if (mode != 0) return;
        if (popup == 4) { startScroll = Math.max(0, Math.min(startMax, v)); dirty(); return; }
        Win w = front();
        if (w == null) return;
        float n = Math.max(0, Math.min(w.scrollMax, v));
        if (n != w.scroll) { w.scroll = n; dirty(); }
    }

    private void drawLocal(Canvas c, RectF b) {
        deskW = b.width();
        deskH = b.height() - TASK;
        RectF d = new RectF(b.left, b.top, b.right, b.bottom - TASK);
        if (steam) {
            s.fillVGrad(c, b.left, b.top, b.right, b.bottom, 0f, 0xFF14365E, 0xFF070C16);
            s.fill.setColor(0x122E9BFF);
            for (int i = 0; i < 9; i++) c.drawRect(b.left + i * b.width() / 9 + 20f, b.top, b.left + i * b.width() / 9 + 70f, b.top + b.height() * 0.5f, s.fill);
        } else {
            s.fillGrad(c, b.left, b.top, b.right, b.bottom, 0f, 0xFF0B5B86, 0xFF04172B);
            s.fill.setColor(0x143FC1FF);
            c.drawCircle(b.right - 260f, b.top + 230f, 330f, s.fill);
            c.drawCircle(b.right - 260f, b.top + 230f, 210f, s.fill);
        }
        s.region(s.MP, "dsk:back", d, null).pad = new Shell.Pad() {
            @Override public void on(int phase, float x, float y) { if (phase == 0 && popup != 0) { popup = 0; dirty(); } }
            @Override public void scroll(float x, float y, float amount) { }
        };
        drawIcons(c, d);
        c.save();
        c.clipRect(d);
        for (int i = 0; i < wins.size(); i++) if (!wins.get(i).min) drawWin(c, d, wins.get(i), wins.get(i) == front());
        if (drag != null && snapTo != null) {
            RectF p = new RectF(snapTo); p.offset(d.left, d.top); p.inset(6f, 6f);
            s.rrect(c, p.left, p.top, p.right, p.bottom, rad, 0x401A9FFF);
            s.outline(c, p, rad, 0xAA8FD0FF, 2f);
        }
        c.restore();
        drawTaskbar(c, b);
        if (popup == 4) drawStart(c, b);
    }

    private void drawIcons(Canvas c, RectF d) {
        List<Object> l = new ArrayList<>(Arrays.asList(APPS));
        for (String p : s.pinned()) { Apps.App a = s.findApp(p); if (a != null) l.add(a); }
        for (Apps.App a : s.apps.apps) if (l.size() < 18 && !a.system && !l.contains(a)) l.add(a);
        int rows = Math.max(1, (int) (d.height() / 112f));
        for (int i = 0; i < l.size(); i++) {
            float x = d.left + 16f + (i / rows) * 112f, y = d.top + 10f + (i % rows) * 112f;
            RectF r = new RectF(x, y, x + 104f, y + 106f), ic = new RectF(x + 24f, y + 10f, x + 80f, y + 66f);
            Object o = l.get(i);
            String id = o instanceof String ? "dsk:i:" + o : "dsk:a:" + ((Apps.App) o).pkg;
            s.button(c, s.MP, id, r, rad, 0, 0x30FFFFFF, () -> {
                if (o instanceof String) { s.snd.play(Sounds.SELECT); open((String) o); } else { s.snd.play(Sounds.APP_LAUNCH); s.launch((Apps.App) o); }
            });
            String name;
            if (o instanceof String) { appIcon(c, (String) o, ic); name = appName((String) o); }
            else { s.appArt(c, ic, (Apps.App) o, 10f, false); name = ((Apps.App) o).label; }
            s.text.setShadowLayer(4f, 0, 1f, 0xC0000000);
            text(c, name, r.centerX(), r.bottom - 14f, 16f, 0xFFFFFFFF, true, Paint.Align.CENTER, 100f);
            s.text.clearShadowLayer();
        }
    }

    private void appIcon(Canvas c, String app, RectF r) {
        int i = Arrays.asList(APPS).indexOf(app);
        int[][] col = {{0xFF3F8CFF, 0xFF1557D6}, {0xFFFFC34D, 0xFFE8901B}, {0xFF9B6BFF, 0xFF6236CF}, {0xFFFFE27A, 0xFFF2B72C}, {0xFF4CC38A, 0xFF1F8F5C}, {0xFF46505E, 0xFF232A34}};
        s.fillGrad(c, r.left, r.top, r.right, r.bottom, r.width() * 0.22f, col[i][0], col[i][1]);
        glyph(c, app, r.centerX(), r.centerY(), r.width() * 0.6f, app.equals("notes") ? 0xFF5A4210 : 0xFFFFFFFF);
    }

    private void drawTaskbar(Canvas c, RectF b) {
        float y0 = b.bottom - TASK;
        s.rrect(c, b.left, y0, b.right, b.bottom, 0, steam ? 0xF20B1016 : 0xF2121417);
        s.region(s.MP, "dsk:task", new RectF(b.left, y0, b.right, b.bottom), null).pad = QUIET;
        RectF st = new RectF(b.left + 8f, y0 + 6f, b.left + 60f, b.bottom - 6f);
        s.button(c, s.MP, "dsk:start", st, rad, popup == 4 ? cAccent : 0, 0x30FFFFFF, () -> {
            s.snd.play(Sounds.SELECT);
            if (popup == 4) closeStart(); else { popup = 4; appSearch.setLength(0); startScroll = 0; }
            dirty();
        });
        if (steam) s.drawSteamIcon(c, "vr_steam", st.centerX(), st.centerY(), 26f, 0xFFFFFFFF); else s.drawRiftIcon(c, "oculus", st.centerX(), st.centerY(), 28f, 0xFFFFFFFF);
        float x = st.right + 10f;
        for (String a : APPS) {
            Win w = find(a);
            boolean top = w != null && w == front();
            RectF r = new RectF(x, y0 + 6f, x + 56f, b.bottom - 6f);
            s.button(c, s.MP, "dsk:t:" + a, r, rad, top ? 0x38FFFFFF : 0, 0x30FFFFFF, () -> {
                s.snd.play(Sounds.SELECT);
                if (top) { w.min = true; if (s.keyboardOpen) s.closeKeyboard(); saveWins(); dirty(); } else open(a);
            });
            appIcon(c, a, new RectF(r.centerX() - 16f, r.centerY() - 17f, r.centerX() + 16f, r.centerY() + 15f));
            if (w != null) s.rrect(c, r.centerX() - (top ? 13f : 6f), r.bottom - 4f, r.centerX() + (top ? 13f : 6f), r.bottom - 1f, 1.5f, cAccent);
            x += 62f;
        }
        float rx = b.right - 16f, cy = (y0 + b.bottom) / 2;
        text(c, s.formatEff(s.is24h() ? "H:mm" : "h:mm a", Locale.getDefault()), rx, cy - 2f, 17f, cText, true, Paint.Align.RIGHT, 0);
        text(c, s.formatEff("EEE d MMM", Locale.getDefault()), rx, cy + 18f, 14f, cSub, false, Paint.Align.RIGHT, 0);
        s.drawIcon(c, s.batteryIcon(), rx - 120f, cy, 26f, cText);
        s.drawIcon(c, s.wifiConnected() ? "wifi_on_filled_24" : "wifi_off_filled_24", rx - 156f, cy, 24f, cText);
        RectF k = new RectF(rx - 230f, y0 + 6f, rx - 178f, b.bottom - 6f);
        s.button(c, s.MP, "dsk:tkb", k, rad, s.keyboardOpen ? cAccent : 0, 0x30FFFFFF, () -> {
            s.snd.play(Sounds.SELECT);
            if (s.keyboardOpen) s.closeKeyboard(); else openKeysFor(front());
        });
        glyph(c, "keyboard", k.centerX(), k.centerY(), 26f, cText);
    }

    private void openKeysFor(Win w) {
        if (popup == 4) { s.openKeyboard("desk_apps"); return; }
        if (w == null) { s.showToast("Open a window to type in"); return; }
        switch (w.app) {
            case "web": s.openKeyboard("url"); break;
            case "notes": s.openKeyboard("desk_note"); break;
            case "term": s.openKeyboard("desk_term"); break;
            default: s.showToast("Nothing to type in here"); break;
        }
    }

    // ---- start menu: every installed app, searchable

    private final StringBuilder appSearch = new StringBuilder();
    private float startScroll, startMax;

    private void closeStart() { popup = 0; if (s.keyboardOpen) s.closeKeyboard(); }

    private List<Apps.App> appList() {
        String q = appSearch.toString().trim().toLowerCase(Locale.ROOT);
        List<Apps.App> l = new ArrayList<>();
        for (Apps.App a : s.apps.apps) if (!a.uninstalled && (q.isEmpty() || a.label.toLowerCase(Locale.ROOT).contains(q))) l.add(a);
        l.sort((p, r) -> p.label.compareToIgnoreCase(r.label));
        return l;
    }

    private void drawStart(Canvas c, RectF b) {
        RectF r = new RectF(b.left + 8f, Math.max(b.top + 6f, b.bottom - TASK - 580f), b.left + 688f, b.bottom - TASK - 8f);
        sheet(c, r);
        RectF q = new RectF(r.left + 16f, r.top + 14f, r.right - 16f, r.top + 58f);
        s.rrect(c, q.left, q.top, q.right, q.bottom, rad, cWin);
        s.outline(c, q, rad, s.keyboardOpen ? cAccent : 0x30FFFFFF, 1.6f);
        s.drawIcon(c, "search_filled_24", q.left + 24f, q.centerY(), 22f, cSub);
        text(c, appSearch.length() == 0 ? "Search apps" : appSearch + "|", q.left + 46f, q.centerY() + 6f, 18f, appSearch.length() == 0 ? cSub : cText, false, Paint.Align.LEFT, q.width() - 60f);
        s.region(s.MP, "dsk:asearch", q, () -> { s.snd.play(Sounds.SELECT); s.openKeyboard("desk_apps"); });
        List<Apps.App> l = appList();
        RectF a = new RectF(r.left + 16f, q.bottom + 10f, r.right - 16f, r.bottom - 12f);
        s.region(s.MP, "dsk:startlist", a, null).scroll = true;
        int from = s.regions[s.MP].size(), cols = 5;
        float cw = a.width() / cols, ch = 118f;
        startMax = Math.max(0, (l.size() + cols - 1) / cols * ch - a.height());
        startScroll = Math.min(startScroll, startMax);
        c.save(); c.clipRect(a);
        for (int i = 0; i < l.size(); i++) {
            float x = a.left + (i % cols) * cw, y = a.top + (i / cols) * ch - startScroll;
            if (y > a.bottom || y + ch < a.top) continue;
            Apps.App ap = l.get(i);
            RectF t = new RectF(x + 4f, y + 4f, x + cw - 4f, y + ch - 4f);
            s.button(c, s.MP, "dsk:sa:" + ap.pkg, t, rad, 0, 0x26FFFFFF, () -> { closeStart(); s.snd.play(Sounds.APP_LAUNCH); s.launch(ap); });
            s.appArt(c, new RectF(t.centerX() - 29f, t.top + 10f, t.centerX() + 29f, t.top + 68f), ap, 10f, false);
            text(c, ap.label, t.centerX(), t.bottom - 14f, 15f, cText, false, Paint.Align.CENTER, t.width() - 8f);
        }
        if (l.isEmpty()) text(c, "No app with that name", a.centerX(), a.top + 60f, 18f, cSub, false, Paint.Align.CENTER, 0);
        c.restore();
        s.clipRegions(s.MP, from, a);
    }

    // ---- window frames

    private void drawWin(Canvas c, RectF d, Win w, boolean top) {
        RectF r = w.max ? new RectF(0, 0, d.width(), d.height()) : w.r;
        if (!w.max) {   // keep the title bar reachable when the desktop is smaller than before
            float ww = Math.min(r.width(), d.width()), hh = Math.min(r.height(), d.height());
            float x = Math.max(120f - ww, Math.min(d.width() - 120f, r.left)), y = Math.max(0, Math.min(d.height() - TITLE, r.top));
            r.set(x, y, x + ww, y + hh);
        }
        RectF q = new RectF(r); q.offset(d.left, d.top);
        String id = "dsk:w:" + w.app;
        float rr = w.max ? 0 : rad * 1.4f;
        if (!w.max) { s.rrect(c, q.left - 5f, q.top - 3f, q.right + 5f, q.bottom + 8f, rr + 5f, 0x38000000); }
        s.region(s.MP, id, q, null).pad = QUIET;
        s.rrect(c, q.left, q.top, q.right, q.bottom, rr, cWin);
        s.rrect(c, q.left, q.top, q.right, q.top + TITLE, rr, top ? cTitle : cWin);
        appIcon(c, w.app, new RectF(q.left + 10f, q.top + 9f, q.left + 32f, q.top + 31f));
        text(c, winTitle(w), q.left + 42f, q.top + 27f, 17f, top ? cText : cSub, true, Paint.Align.LEFT, q.width() - 220f);
        s.region(s.MP, id + ":title", new RectF(q.left, q.top, q.right - 150f, q.top + TITLE), null).pad = new Shell.Pad() {
            @Override public void on(int phase, float x, float y) { dragTitle(w, phase, x, y); }
            @Override public void scroll(float x, float y, float amount) { }
        };
        String[] g = {"close", w.max ? "restore" : "max", "min"};
        for (int i = 0; i < 3; i++) {
            RectF br = new RectF(q.right - 48f * (i + 1), q.top, q.right - 48f * i, q.top + TITLE);
            final int fi = i;
            s.button(c, s.MP, id + ":" + g[i], br, i == 0 && !w.max ? rr : 0, 0, i == 0 ? 0xFFD03A30 : 0x30FFFFFF, () -> {
                if (fi == 0) { closeWin(w); return; }
                s.snd.play(Sounds.SELECT);
                if (fi == 1) { w.max = !w.max; raise(w); } else { w.min = true; if (s.keyboardOpen) s.closeKeyboard(); }
                saveWins(); dirty();
            });
            glyph(c, g[i], br.centerX(), br.centerY(), 16f, cText);
        }
        RectF in = new RectF(q.left + 1f, q.top + TITLE, q.right - 1f, q.bottom - (w.max ? 0 : 1f));
        int from = s.regions[s.MP].size();
        c.save(); c.clipRect(in);
        switch (w.app) {
            case "web": drawWeb(c, in, w); break;
            case "files": drawFiles(c, in, w); break;
            case "photos": drawPhotos(c, in); break;
            case "notes": drawNotes(c, in, w); break;
            case "calc": drawCalc(c, in); break;
            default: drawTerm(c, in, w); break;
        }
        c.restore();
        s.clipRegions(s.MP, from, in);
        if (!w.max) {
            s.outline(c, q, rr, top ? 0x55FFFFFF : 0x28FFFFFF, 1.4f);
            RectF h = new RectF(q.right - 34f, q.bottom - 34f, q.right + 10f, q.bottom + 10f);
            s.region(s.MP, id + ":size", h, null).pad = new Shell.Pad() {
                @Override public void on(int phase, float x, float y) { dragSize(w, phase, x, y); }
                @Override public void scroll(float x, float y, float amount) { }
            };
            s.fill.setColor(s.hovered(id + ":size") ? 0xFFFFFFFF : 0x80FFFFFF);
            for (int i = 0; i < 3; i++) for (int j = 0; j <= i; j++) c.drawCircle(q.right - 7f - j * 6f, q.bottom - 7f - (2 - i) * 6f, 1.6f, s.fill);
        }
        if (!top) s.region(s.MP, id + ":raise", q, () -> { s.snd.play(Sounds.SELECT); raise(w); saveWins(); dirty(); });   // first click only brings it forward
    }

    private String winTitle(Win w) {
        if (w.app.equals("web") && s.browser != null && s.browser.tab() != null) return s.browser.tab().title + "  -  Browser";
        if (w.app.equals("files")) return dir.equals(ROOT) ? "Files" : dir.getName();
        if (w.app.equals("photos") && photo != null) return photo.getName();
        if (w.app.equals("notes")) return noteFile != null ? noteFile.getName() : "Notes";
        return appName(w.app);
    }

    private void dragTitle(Win w, int phase, float x, float y) {
        if (phase == 0) {
            raise(w);
            drag = w; dragKind = 1; dragX = x; dragY = y; snapTo = null;
            dragFrom = w.max ? null : new RectF(w.r);
            dirty();
        } else if (phase == 1 && drag == w) {
            float dx = x - dragX, dy = y - dragY;
            if (w.max) {
                if (Math.hypot(dx, dy) < 24f) return;
                w.max = false;          // pulling a full-size window by its title makes it small again, under the pointer
                float ww = w.r.width(), hh = w.r.height();
                w.r.set(x - ww / 2, 0, x + ww / 2, hh);
                dragFrom = new RectF(w.r); dragX = x; dragY = y;
                dirty();
                return;
            }
            if (dragFrom == null) return;
            w.r.set(dragFrom);
            w.r.offset(dx, Math.max(-dragFrom.top, dy));
            // x and y count from where the title bar was when it was grabbed
            float px = dragFrom.left + x, py = dragFrom.top + y;
            snapTo = py < 4f && dy < -10f ? new RectF(0, 0, deskW, deskH)
                    : px < 24f ? new RectF(0, 0, deskW / 2, deskH) : px > deskW - 24f ? new RectF(deskW / 2, 0, deskW, deskH) : null;
            dirty();
        } else if (phase == 2 && drag == w) {
            if (snapTo != null) {
                if (snapTo.width() > deskW - 1f) { w.r.set(dragFrom); w.max = true; } else w.r.set(snapTo);
                s.snd.play(Sounds.SELECT);
            }
            drag = null; snapTo = null;
            saveWins(); dirty();
        }
    }

    private void dragSize(Win w, int phase, float x, float y) {
        if (phase == 0) { raise(w); drag = w; dragKind = 2; dragX = x; dragY = y; dragFrom = new RectF(w.r); }
        else if (phase == 1 && drag == w) {
            float mw = w.app.equals("calc") ? 280f : 420f, mh = w.app.equals("calc") ? 400f : 260f;
            w.r.right = Math.max(w.r.left + mw, Math.min(deskW, dragFrom.right + x - dragX));
            w.r.bottom = Math.max(w.r.top + mh, Math.min(deskH, dragFrom.bottom + y - dragY));
            dirty();
        } else if (phase == 2) { drag = null; saveWins(); dirty(); }
    }

    private void list(RectF a, float contentH, Win w) {
        s.region(s.MP, "dsk:list:" + w.app, a, null).scroll = true;
        w.scrollMax = Math.max(0, contentH - a.height());
        w.scroll = Math.max(0, Math.min(w.scroll, w.scrollMax));
    }

    private void scrollbar(Canvas c, RectF a, Win w) {
        if (w.scrollMax <= 0) return;
        float h = Math.max(40f, a.height() * a.height() / (a.height() + w.scrollMax)), y = a.top + (a.height() - h) * w.scroll / w.scrollMax;
        s.rrect(c, a.right - 7f, y, a.right - 2f, y + h, 2.5f, 0x70FFFFFF);
    }

    // ---- browser window

    private void drawWeb(Canvas c, RectF r, Win w) {
        Browser b = s.browser;
        if (b == null || b.tab() == null) { text(c, "Starting the browser…", r.centerX(), r.centerY(), 20f, cSub, false, Paint.Align.CENTER, 0); return; }
        Browser.Tab cur = b.tab();
        boolean blank = Browser.isNewTab(cur.url), typing = s.keyboardOpen && s.keyTarget.equals("url");
        float x = r.left + 8f, y = r.top + 6f;
        // tabs
        int n = b.tabs.size();
        float tw = Math.min(230f, (r.width() - 70f) / Math.max(1, n));
        for (int i = 0; i < n; i++) {
            final int fi = i;
            Browser.Tab t = b.tabs.get(i);
            RectF q = new RectF(x, y, x + tw - 4f, y + 34f);
            s.button(c, s.MP, "dsk:tab:" + i, q, rad, t == cur ? cBtn : 0, 0x26FFFFFF, () -> { s.snd.play(Sounds.SELECT); b.select(fi); });
            text(c, t.title, q.left + 12f, q.centerY() + 6f, 15f, t == cur ? cText : cSub, false, Paint.Align.LEFT, q.width() - 50f);
            if (n > 1) {
                RectF z = new RectF(q.right - 32f, q.top, q.right, q.bottom);
                s.button(c, s.MP, "dsk:tabx:" + i, z, rad, 0, 0x40FFFFFF, () -> { s.snd.play(Sounds.BACK); b.closeTab(fi); });
                glyph(c, "close", z.centerX(), z.centerY(), 11f, cSub);
            }
            x += tw;
        }
        iconBtn(c, "dsk:tabnew", new RectF(x + 2f, y, x + 38f, y + 34f), "plus", false, () -> b.newTab("https://www.google.com"));
        y += 40f;
        x = r.left + 8f;
        String[] ic = {"left", "right", cur.loading ? "close" : "reload"};
        for (int i = 0; i < 3; i++) {
            final int fi = i;
            RectF q = new RectF(x, y, x + 42f, y + 38f);
            boolean on = i == 0 ? cur.canBack : i == 1 ? cur.canForward : true;
            s.button(c, s.MP, "dsk:nav:" + i, q, rad, 0, on ? 0x30FFFFFF : 0, () -> {
                if (!on) return;
                s.snd.play(Sounds.SELECT);
                if (fi == 0) b.back(); else if (fi == 1) b.forward(); else b.reload();
            });
            glyph(c, ic[i], q.centerX(), q.centerY(), 20f, on ? cText : 0x55FFFFFF);
            x += 46f;
        }
        RectF u = new RectF(x + 4f, y, r.right - 10f, y + 38f);
        s.rrect(c, u.left, u.top, u.right, u.bottom, 19f, cCard);
        s.outline(c, u, 19f, typing ? cAccent : 0x20FFFFFF, 1.6f);
        String shown = typing ? s.query + "|" : blank ? "Search or type an address" : cur.url.replaceFirst("^https?://(www\\.)?", "");
        text(c, shown, u.left + 18f, u.centerY() + 6f, 17f, typing || !blank ? cText : cSub, false, Paint.Align.LEFT, u.width() - 36f);
        s.region(s.MP, "dsk:url", u, () -> { s.snd.play(Sounds.SELECT); s.openKeyboard("url"); });
        if (cur.loading && cur.progress < 100) s.rrect(c, r.left, y + 43f, r.left + r.width() * Math.max(5, cur.progress) / 100f, y + 46f, 0, cAccent);
        RectF p = new RectF(r.left, y + 46f, r.right, r.bottom);
        if (p.height() < 60f) return;
        int vw = Math.min((int) p.width(), b.view.w), vh = Math.min((int) p.height(), b.view.h);
        if (blank) {
            s.fill.setColor(cWin);
            c.drawRect(p, s.fill);
            String[][] go = {{"YouTube", "https://www.youtube.com"}, {"Google", "https://www.google.com"}, {"Wikipedia", "https://www.wikipedia.org"}, {"Reddit", "https://www.reddit.com"}, {"Twitch", "https://www.twitch.tv"}, {"GitHub", "https://github.com"}, {"SideQuest", "https://sidequestvr.com"}, {"Steam", "https://store.steampowered.com"}};
            float bw = Math.min(210f, (p.width() - 80f) / 4f), x0 = p.centerX() - bw * 2;
            text(c, "Where to?", p.centerX(), p.top + 60f, 28f, cText, true, Paint.Align.CENTER, 0);
            for (int i = 0; i < go.length; i++) {
                final String url = go[i][1];
                RectF q = new RectF(x0 + (i % 4) * bw + 6f, p.top + 90f + (i / 4) * 66f, x0 + (i % 4 + 1) * bw - 6f, p.top + 146f + (i / 4) * 66f);
                btn(c, "dsk:go:" + i, q, go[i][0], false, () -> b.go(url));
            }
            return;
        }
        if (drag != w) b.setViewport(vw, vh);
        Bitmap f = b.view.acquire();
        if (f != null) c.drawBitmap(f, new Rect(0, 0, vw, vh), new RectF(p.left, p.top, p.left + vw, p.top + vh), null);
        else { s.fill.setColor(0xFFFFFFFF); c.drawRect(p, s.fill); }
        b.view.release(f);
        s.region(s.MP, "web", new RectF(p.left, p.top, p.left + vw, p.top + vh), null).web = true;
    }

    // ---- files window

    private static final File ROOT = Environment.getExternalStorageDirectory();
    private File dir = ROOT, picked, clip;
    private boolean clipCut, confirmDelete, naming, namingNew;
    private volatile File[] listing = new File[0];
    private volatile boolean unreadable;
    private final StringBuilder nameBox = new StringBuilder();

    private void listDir(File d) {
        dir = d; picked = null; confirmDelete = false; naming = false;
        new Thread(() -> {
            File[] l = d.listFiles((p, n) -> !n.startsWith("."));
            boolean bad = l == null;
            if (l == null) l = new File[0];
            boolean[] isDir = new boolean[l.length];
            Arrays.sort(l, (a, b) -> a.isDirectory() != b.isDirectory() ? (a.isDirectory() ? -1 : 1) : a.getName().compareToIgnoreCase(b.getName()));
            final File[] done = l;
            later(() -> { if (dir.equals(d)) { listing = done; unreadable = bad; } });
        }, "desk-files").start();
    }

    private void goDir(File d) { Win w = find("files"); if (w != null) w.scroll = 0; listDir(d); }

    private void drawFiles(Canvas c, RectF r, Win w) {
        float side = Math.min(190f, r.width() * 0.26f);
        s.rrect(c, r.left, r.top, r.left + side, r.bottom, 0, cBar);
        String[][] pl = {{"Headset", ""}, {"Downloads", "Download"}, {"Pictures", "Pictures"}, {"Camera", "DCIM"}, {"Movies", "Movies"}, {"Music", "Music"}, {"Documents", "Documents"}, {"Oculus", "Oculus"}};
        float y = r.top + 10f;
        for (int i = 0; i < pl.length; i++) {
            File f = pl[i][1].isEmpty() ? ROOT : new File(ROOT, pl[i][1]);
            if (i > 0 && !f.isDirectory()) continue;
            RectF q = new RectF(r.left + 6f, y, r.left + side - 6f, y + 38f);
            s.button(c, s.MP, "dsk:pl:" + i, q, rad, dir.equals(f) ? cAccent : 0, 0x26FFFFFF, () -> { s.snd.play(Sounds.SELECT); goDir(f); dirty(); });
            text(c, pl[i][0], q.left + 14f, q.centerY() + 6f, 17f, cText, dir.equals(f), Paint.Align.LEFT, q.width() - 20f);
            y += 41f;
        }
        float x = r.left + side + 10f, ty = r.top + 8f;
        boolean up = !dir.equals(ROOT) && dir.getParentFile() != null;
        iconBtn(c, "dsk:up", new RectF(x, ty, x + 44f, ty + 38f), "up", false, () -> { if (up) goDir(dir.getParentFile()); });
        x += 52f;
        if (naming) {
            RectF q = new RectF(x, ty, r.right - 190f, ty + 38f);
            s.rrect(c, q.left, q.top, q.right, q.bottom, rad, cCard);
            s.outline(c, q, rad, cAccent, 1.6f);
            text(c, nameBox + "|", q.left + 12f, q.centerY() + 6f, 17f, cText, false, Paint.Align.LEFT, q.width() - 20f);
            btn(c, "dsk:nok", new RectF(r.right - 182f, ty, r.right - 96f, ty + 38f), namingNew ? "Create" : "Rename", true, this::finishName);
            btn(c, "dsk:nno", new RectF(r.right - 90f, ty, r.right - 10f, ty + 38f), "Cancel", false, () -> { naming = false; s.closeKeyboard(); });
        } else if (confirmDelete && picked != null) {
            text(c, "Delete \"" + picked.getName() + "\" for good?", x + 4f, ty + 26f, 17f, 0xFFFF9A90, true, Paint.Align.LEFT, r.right - x - 200f);
            btn(c, "dsk:dyes", new RectF(r.right - 182f, ty, r.right - 96f, ty + 38f), "Delete", true, () -> { File f = picked; confirmDelete = false; work(() -> { if (!delete(f)) throw new java.io.IOException(); }, "Deleted " + f.getName(), "Couldn't delete that"); });
            btn(c, "dsk:dno", new RectF(r.right - 90f, ty, r.right - 10f, ty + 38f), "Keep", false, () -> confirmDelete = false);
        } else {
            x = btn(c, "dsk:fnew", x, ty, 38f, "New folder", false, () -> { naming = namingNew = true; nameBox.setLength(0); s.openKeyboard("desk_name"); }) + 6f;
            if (picked != null) {
                x = btn(c, "dsk:fcopy", x, ty, 38f, "Copy", false, () -> { clip = picked; clipCut = false; s.showToast("Open a folder and choose Paste"); }) + 6f;
                x = btn(c, "dsk:fcut", x, ty, 38f, "Move", false, () -> { clip = picked; clipCut = true; s.showToast("Open a folder and choose Paste"); }) + 6f;
                x = btn(c, "dsk:fren", x, ty, 38f, "Rename", false, () -> { naming = true; namingNew = false; nameBox.setLength(0); nameBox.append(picked.getName()); s.openKeyboard("desk_name"); }) + 6f;
                x = btn(c, "dsk:fdel", x, ty, 38f, "Delete", false, () -> confirmDelete = true) + 6f;
            }
            if (clip != null) btn(c, "dsk:fpaste", x, ty, 38f, "Paste", true, this::paste);
        }
        RectF a = new RectF(r.left + side + 10f, r.top + 54f, r.right - 10f, r.bottom - 6f);
        File[] l = listing;
        list(a, l.length * 48f + 8f, w);
        int from = s.regions[s.MP].size();
        c.save(); c.clipRect(a);
        for (int i = 0; i < l.length; i++) {
            float ry = a.top + i * 48f - w.scroll;
            if (ry > a.bottom || ry + 48f < a.top) continue;
            File f = l[i];
            boolean isDir = f.isDirectory(), sel = f.equals(picked);
            RectF q = new RectF(a.left, ry, a.right - 12f, ry + 45f);
            s.button(c, s.MP, "dsk:f:" + f.getName(), q, rad, sel ? 0x401A9FFF : 0, 0x20FFFFFF, () -> {
                s.snd.play(Sounds.SELECT);
                if (isDir || sel) openFile(f); else { picked = f; confirmDelete = false; naming = false; }
                dirty();
            });
            String n = f.getName(), lo = n.toLowerCase(Locale.ROOT);
            glyph(c, isDir ? "files" : Shell.isImgName(lo) ? "photos" : Shell.isVidName(lo) ? "play" : Shell.isApkName(lo) ? "window" : "file", q.left + 24f, q.centerY(), 24f, isDir ? 0xFFFFC34D : cSub);
            text(c, n, q.left + 50f, q.centerY() + 6f, 18f, cText, isDir, Paint.Align.LEFT, q.width() - 170f);
            if (sel) { RectF o = new RectF(q.right - 92f, q.top + 5f, q.right - 6f, q.bottom - 5f); btn(c, "dsk:fopen", o, "Open", true, () -> openFile(f)); }
            else if (!isDir) text(c, size(f.length()), q.right - 12f, q.centerY() + 6f, 15f, cSub, false, Paint.Align.RIGHT, 0);
        }
        if (l.length == 0) {
            text(c, unreadable ? "Metulas isn't allowed to see these files yet" : "This folder is empty", a.centerX(), a.top + 90f, 20f, cSub, false, Paint.Align.CENTER, a.width() - 40f);
            if (unreadable) btn(c, "dsk:perm", new RectF(a.centerX() - 110f, a.top + 116f, a.centerX() + 110f, a.top + 160f), "Allow file access", true, this::askFiles);
        }
        scrollbar(c, a, w);
        c.restore();
        s.clipRegions(s.MP, from, a);
    }

    private void askFiles() {
        try {
            Shell.pauseMetaForSystemDialog(30_000);
            s.act.startActivity(new Intent(android.provider.Settings.ACTION_MANAGE_APP_ALL_FILES_ACCESS_PERMISSION, android.net.Uri.parse("package:" + s.act.getPackageName())).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK));
        } catch (Exception e) { s.showToast("Allow file access for Metulas in Android settings"); }
    }

    static String size(long b) { return b < 1024 ? b + " B" : b < 1 << 20 ? (b >> 10) + " KB" : b < 1 << 30 ? String.format(Locale.ROOT, "%.1f MB", b / 1048576f) : String.format(Locale.ROOT, "%.2f GB", b / 1073741824f); }

    private void openFile(File f) {
        String n = f.getName().toLowerCase(Locale.ROOT);
        if (f.isDirectory()) goDir(f);
        else if (Shell.isImgName(n)) { loadPhotos(f); open("photos"); }
        else if (Shell.isApkName(n)) s.installApkFile(f);
        else if (Shell.isVidName(n)) { s.openApp(Shell.Page.FILES); s.openFileAction(f, null, 0); }
        else if (f.length() < 400_000 && n.matches(".*\\.(txt|md|log|json|xml|csv|ini|cfg|html|css|js|java|py|sh|yml|yaml)")) openText(f);
        else {
            try {
                Shell.pauseMetaForSystemDialog(20_000);
                String ext = n.substring(n.lastIndexOf('.') + 1), mime = android.webkit.MimeTypeMap.getSingleton().getMimeTypeFromExtension(ext);
                s.act.startActivity(Intent.createChooser(new Intent(Intent.ACTION_VIEW).setDataAndType(ApkProvider.uriFor(f), mime == null ? "*/*" : mime)
                        .addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION), "Open " + f.getName()).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK));
            } catch (Exception e) { s.showToast("No app on this headset opens that"); }
        }
    }

    private interface Job { void run() throws Exception; }

    private void work(Job j, String ok, String bad) {
        new Thread(() -> {
            boolean good;
            try { j.run(); good = true; } catch (Exception e) { good = false; }
            final boolean g = good;
            later(() -> { s.showToast(g ? ok : bad); listDir(dir); });
        }, "desk-work").start();
    }

    private void finishName() {
        String n = nameBox.toString().trim();
        s.closeKeyboard();
        naming = false;
        if (n.isEmpty() || n.contains("/") || n.equals(".") || n.equals("..")) { s.showToast("That name can't be used"); return; }
        File to = new File(dir, n), from = picked;
        if (to.exists()) { s.showToast("There is already a \"" + n + "\" here"); return; }
        if (namingNew) work(() -> { if (!to.mkdir()) throw new java.io.IOException(); }, "Created " + n, "Couldn't create that folder");
        else if (from != null) work(() -> { if (!from.renameTo(to)) throw new java.io.IOException(); }, "Renamed to " + n, "Couldn't rename that");
    }

    private void paste() {
        final File from = clip, into = dir;
        final boolean cut = clipCut;
        clip = null;
        if (from == null || !from.exists()) { s.showToast("That file is gone"); return; }
        if ((into.getAbsolutePath() + "/").startsWith(from.getAbsolutePath() + "/")) { s.showToast("A folder can't go inside itself"); return; }
        if (cut && into.equals(from.getParentFile())) { s.showToast("It's already in this folder"); return; }
        File to = new File(into, from.getName());
        String nm = from.getName();
        int dot = from.isDirectory() ? -1 : nm.lastIndexOf('.');
        for (int i = 2; to.exists(); i++) to = new File(into, (dot > 0 ? nm.substring(0, dot) : nm) + " (" + i + ")" + (dot > 0 ? nm.substring(dot) : ""));
        final File dst = to;
        s.showToast((cut ? "Moving " : "Copying ") + nm + "…");
        work(() -> {
            if (cut && from.renameTo(dst)) return;
            try { copy(from, dst); } catch (Exception e) { delete(dst); throw e; }   // never leave half a file behind
            if (cut && !delete(from)) throw new java.io.IOException();
        }, (cut ? "Moved " : "Copied ") + nm, cut ? "Couldn't move that" : "Couldn't copy that");
    }

    static void copy(File a, File b) throws java.io.IOException {
        if (a.isDirectory()) {
            if (!b.mkdir()) throw new java.io.IOException();
            File[] l = a.listFiles();
            if (l == null) throw new java.io.IOException();
            for (File f : l) copy(f, new File(b, f.getName()));
            return;
        }
        try (InputStream i = new FileInputStream(a); OutputStream o = new FileOutputStream(b)) {
            byte[] buf = new byte[1 << 17];
            for (int n; (n = i.read(buf)) > 0; ) o.write(buf, 0, n);
        }
        if (b.length() != a.length()) throw new java.io.IOException();
    }

    static boolean delete(File f) {
        if (f.isDirectory() && !java.nio.file.Files.isSymbolicLink(f.toPath())) { File[] l = f.listFiles(); if (l != null) for (File x : l) delete(x); }
        return f.delete();
    }

    // ---- photos window

    private volatile File photo;
    private volatile Bitmap photoBmp;
    private volatile File[] photos = new File[0];

    private void loadPhotos(File f) {
        photo = f;
        photoBmp = null;
        new Thread(() -> {
            List<File> l = new ArrayList<>();
            if (f != null) addImages(f.getParentFile(), l, 0);
            else for (String d : new String[]{"Oculus/Screenshots", "Pictures", "DCIM", "Download"}) addImages(new File(ROOT, d), l, 2);
            if (f == null) l.sort((a, b) -> Long.compare(b.lastModified(), a.lastModified())); else l.sort((a, b) -> a.getName().compareToIgnoreCase(b.getName()));
            photos = l.toArray(new File[0]);
            File show = f != null ? f : photos.length > 0 ? photos[0] : null;
            if (photo == f) showPhoto(show);
            dirty();
        }, "desk-photos").start();
    }

    private static void addImages(File d, List<File> out, int deep) {
        File[] l = d == null ? null : d.listFiles();
        if (l == null) return;
        for (File f : l) {
            if (out.size() >= 2000 || f.getName().startsWith(".")) continue;
            if (f.isDirectory()) { if (deep > 0) addImages(f, out, deep - 1); }
            else if (Shell.isImgName(f.getName().toLowerCase(Locale.ROOT))) out.add(f);
        }
    }

    private void showPhoto(File f) {
        photo = f;
        if (f == null) { photoBmp = null; return; }
        new Thread(() -> {
            Bitmap b = null;
            try {
                BitmapFactory.Options o = new BitmapFactory.Options();
                o.inJustDecodeBounds = true;
                BitmapFactory.decodeFile(f.getPath(), o);
                o.inSampleSize = 1;
                while (Math.max(o.outWidth, o.outHeight) / o.inSampleSize > 2600) o.inSampleSize *= 2;
                o.inJustDecodeBounds = false;
                b = BitmapFactory.decodeFile(f.getPath(), o);
            } catch (Throwable ignored) { }
            if (f.equals(photo)) { photoBmp = b; dirty(); }
        }, "desk-photo").start();
    }

    private void step(int d) {
        File[] l = photos;
        if (l.length == 0) return;
        int i = Arrays.asList(l).indexOf(photo);
        showPhoto(l[((i + d) % l.length + l.length) % l.length]);
    }

    private void drawPhotos(Canvas c, RectF r) {
        s.fill.setColor(0xFF000000);
        c.drawRect(r, s.fill);
        Bitmap b = photoBmp;
        if (b == null) {
            text(c, photo != null ? "Opening…" : "No pictures yet. Screenshots you take show up here.", r.centerX(), r.centerY(), 20f, cSub, false, Paint.Align.CENTER, r.width() - 60f);
            if (photo == null) return;
        } else {
            float k = Math.min(r.width() / b.getWidth(), r.height() / b.getHeight()), w = b.getWidth() * k / 2, h = b.getHeight() * k / 2;
            c.drawBitmap(b, null, new RectF(r.centerX() - w, r.centerY() - h, r.centerX() + w, r.centerY() + h), s.bmpPaint);
        }
        File[] l = photos;
        if (l.length < 2) return;
        for (int i = 0; i < 2; i++) {
            final int d = i == 0 ? -1 : 1;
            RectF q = i == 0 ? new RectF(r.left + 14f, r.centerY() - 32f, r.left + 70f, r.centerY() + 32f) : new RectF(r.right - 70f, r.centerY() - 32f, r.right - 14f, r.centerY() + 32f);
            s.button(c, s.MP, "dsk:ph:" + i, q, rad * 2, 0x90000000, 0x60FFFFFF, () -> { s.snd.play(Sounds.SELECT); step(d); dirty(); });
            glyph(c, i == 0 ? "left" : "right", q.centerX(), q.centerY(), 26f, 0xFFFFFFFF);
        }
        int at = Arrays.asList(l).indexOf(photo) + 1;
        if (at > 0) { s.rrect(c, r.centerX() - 60f, r.bottom - 40f, r.centerX() + 60f, r.bottom - 10f, 15f, 0x90000000); text(c, at + " of " + l.length, r.centerX(), r.bottom - 19f, 16f, 0xFFFFFFFF, false, Paint.Align.CENTER, 0); }
    }

    // ---- notes window (also edits text files)

    private final List<StringBuilder> notes = new ArrayList<>();
    private int note, caret;
    private File noteFile;
    private StringBuilder fileText;
    private boolean fileChanged;
    private final TextPaint notePaint = new TextPaint(Paint.ANTI_ALIAS_FLAG);
    private StaticLayout noteLayout;

    private void loadNotes() {
        try { JSONArray a = new JSONArray(s.prefs.getString("desk_notes", "[]")); for (int i = 0; i < a.length(); i++) notes.add(new StringBuilder(a.getString(i))); } catch (Exception ignored) { }
        if (notes.isEmpty()) notes.add(new StringBuilder());
        caret = notes.get(0).length();
    }

    private void saveNotes() { JSONArray a = new JSONArray(); for (StringBuilder b : notes) a.put(b.toString()); s.prefs.edit().putString("desk_notes", a.toString()).apply(); }

    private StringBuilder noteText() { return noteFile != null ? fileText : notes.get(note); }

    private void pickNote(int i) { noteFile = null; fileText = null; note = i; caret = notes.get(i).length(); Win w = find("notes"); if (w != null) w.scroll = 0; }

    private void openText(File f) {
        new Thread(() -> {
            try {
                byte[] b = java.nio.file.Files.readAllBytes(f.toPath());
                String t = new String(b, StandardCharsets.UTF_8);
                if (!Arrays.equals(t.getBytes(StandardCharsets.UTF_8), b)) { later(() -> s.showToast("That file isn't plain text")); return; }   // saving it would damage it
                later(() -> {
                    if (noteFile != null && fileChanged) { s.showToast("Save or close " + noteFile.getName() + " first"); open("notes"); return; }
                    noteFile = f; fileText = new StringBuilder(t); fileChanged = false; caret = 0; open("notes");
                });
            } catch (Exception e) { later(() -> s.showToast("Couldn't open that file")); }
        }, "desk-text").start();
    }

    private void saveFile() {
        final File f = noteFile;
        final byte[] b = fileText.toString().getBytes(StandardCharsets.UTF_8);
        new Thread(() -> {
            boolean ok = true;
            File tmp = new File(f.getPath() + ".saving");
            try (FileOutputStream o = new FileOutputStream(tmp)) { o.write(b); } catch (Exception e) { ok = false; }
            ok = ok && tmp.renameTo(f);
            if (!ok) tmp.delete();
            final boolean g = ok;
            later(() -> { if (g && f.equals(noteFile)) fileChanged = false; s.showToast(g ? "Saved " + f.getName() : "Couldn't save " + f.getName()); });
        }, "desk-save").start();
    }

    private void noteType(String k) {
        StringBuilder b = noteText();
        caret = Math.max(0, Math.min(b.length(), caret));
        if (k.equals("\b")) {
            if (caret > 0) { int p = b.offsetByCodePoints(caret, -1); b.delete(p, caret); caret = p; }
        } else { b.insert(caret, k); caret += k.length(); }
        if (noteFile != null) fileChanged = true; else saveNotes();
        followCaret = true;
    }
    private boolean followCaret;

    private void drawNotes(Canvas c, RectF r, Win w) {
        float side = Math.min(180f, r.width() * 0.28f);
        s.rrect(c, r.left, r.top, r.left + side, r.bottom, 0, cBar);
        float y = r.top + 10f;
        btn(c, "dsk:nnew", new RectF(r.left + 8f, y, r.left + side - 8f, y + 38f), "New note", false, () -> {
            if (notes.get(0).length() > 0) notes.add(0, new StringBuilder());
            pickNote(0); saveNotes(); s.openKeyboard("desk_note");
        });
        y += 46f;
        for (int i = 0; i < notes.size() && y + 40f < r.bottom; i++) {
            final int fi = i;
            String t = notes.get(i).toString().trim();
            int nl = t.indexOf('\n');
            boolean sel = noteFile == null && note == i;
            RectF q = new RectF(r.left + 8f, y, r.left + side - 8f, y + 38f);
            s.button(c, s.MP, "dsk:note:" + i, q, rad, sel ? 0x38FFFFFF : 0, 0x20FFFFFF, () -> {
                if (noteFile != null && fileChanged) { s.showToast("Save or close " + noteFile.getName() + " first"); return; }
                s.snd.play(Sounds.SELECT); pickNote(fi); dirty();
            });
            text(c, t.isEmpty() ? "Empty note" : nl > 0 ? t.substring(0, nl) : t, q.left + 12f, q.centerY() + 6f, 16f, t.isEmpty() ? cSub : cText, sel, Paint.Align.LEFT, q.width() - 20f);
            y += 41f;
        }
        float x = r.left + side + 10f;
        if (noteFile != null) {
            text(c, noteFile.getName() + (fileChanged ? "  (not saved)" : ""), x + 4f, r.top + 34f, 17f, cSub, false, Paint.Align.LEFT, r.right - x - 200f);
            btn(c, "dsk:fsave", new RectF(r.right - 182f, r.top + 8f, r.right - 100f, r.top + 46f), "Save", fileChanged, this::saveFile);
            btn(c, "dsk:fclose", new RectF(r.right - 94f, r.top + 8f, r.right - 10f, r.top + 46f), fileChanged ? "Discard" : "Close", false, () -> { fileChanged = false; pickNote(0); });
        } else btn(c, "dsk:ndel", new RectF(r.right - 134f, r.top + 8f, r.right - 10f, r.top + 46f), "Delete note", false, () -> {
            deletedNote = notes.remove(note);
            if (notes.isEmpty()) notes.add(new StringBuilder());
            pickNote(Math.min(note, notes.size() - 1)); saveNotes();
        });
        if (noteFile == null && deletedNote != null && deletedNote.length() > 0) btn(c, "dsk:nundo", new RectF(r.right - 288f, r.top + 8f, r.right - 142f, r.top + 46f), "Undo delete", false, () -> { notes.add(0, deletedNote); deletedNote = null; pickNote(0); saveNotes(); });
        RectF a = new RectF(x + 4f, r.top + 56f, r.right - 14f, r.bottom - 8f);
        notePaint.setTypeface(reg); notePaint.setTextSize(21f); notePaint.setColor(cText);
        StringBuilder b = noteText();
        caret = Math.max(0, Math.min(b.length(), caret));
        noteLayout = StaticLayout.Builder.obtain(b, 0, b.length(), notePaint, Math.max(60, (int) a.width() - 12)).setLineSpacing(0, 1.25f).setIncludePad(false).build();
        StaticLayout L = noteLayout;
        s.region(s.MP, "dsk:list:notes", a, null).scroll = true;
        w.scrollMax = Math.max(0, L.getHeight() + 30f - a.height());
        int line = L.getLineForOffset(caret);
        if (followCaret) {
            followCaret = false;
            if (L.getLineBottom(line) - w.scroll > a.height() - 6f) w.scroll = L.getLineBottom(line) - a.height() + 6f;
            if (L.getLineTop(line) < w.scroll) w.scroll = L.getLineTop(line);
        }
        w.scroll = Math.max(0, Math.min(w.scroll, w.scrollMax));
        final float top = a.top - w.scroll;
        s.region(s.MP, "dsk:notearea", a, () -> {
            float px = s.pointX - a.left, py = s.pointY - top;
            int ln = L.getLineForVertical((int) Math.max(0, py));
            caret = L.getOffsetForHorizontal(ln, px);
            s.snd.play(Sounds.SELECT);
            s.openKeyboard("desk_note");
            dirty();
        });
        c.save(); c.clipRect(a);
        c.translate(a.left, top);
        L.draw(c);
        boolean typing = s.keyboardOpen && s.keyTarget.equals("desk_note");
        if (b.length() == 0 && !typing) text(c, "Tap here and type", 0, 22f, 21f, cSub, false, Paint.Align.LEFT, 0);
        if (typing) { float cx = L.getPrimaryHorizontal(caret); s.fill.setColor(cAccent); c.drawRect(cx, L.getLineTop(line), cx + 2.5f, L.getLineTop(line) + 26f, s.fill); }
        c.restore();
        scrollbar(c, a, w);
    }
    private StringBuilder deletedNote;

    // ---- calculator window

    private String calc = "", calcOut = "";
    private int calcFlash;

    private void drawCalc(Canvas c, RectF r) {
        RectF d = new RectF(r.left + 10f, r.top + 6f, r.right - 10f, r.top + 100f);
        text(c, calc.isEmpty() ? "0" : calc, d.right, d.top + 34f, 24f, cSub, false, Paint.Align.RIGHT, d.width());
        String live = calcOut.isEmpty() && !calc.isEmpty() ? eval(calc) : calcOut;
        text(c, live == null ? "" : live, d.right, d.top + 84f, 40f, cText, true, Paint.Align.RIGHT, d.width());
        String[] k = {"C", "( )", "%", "÷", "7", "8", "9", "×", "4", "5", "6", "−", "1", "2", "3", "+", "0", ".", "⌫", "="};
        float g = 6f, kw = (d.width() - 3 * g) / 4, kh = (r.bottom - d.bottom - 10f - 4 * g) / 5;
        for (int i = 0; i < k.length; i++) {
            final String key = k[i];
            RectF q = new RectF(d.left + (i % 4) * (kw + g), d.bottom + (i / 4) * (kh + g), 0, 0);
            q.right = q.left + kw; q.bottom = q.top + kh;
            boolean op = i % 4 == 3 || i < 4;
            s.button(c, s.MP, "dsk:c:" + i, q, rad, key.equals("=") ? cAccent : op ? cBtn : cCard, 0x38FFFFFF, () -> { s.snd.play(Sounds.SELECT); calcKey(key); dirty(); });
            text(c, key, q.centerX(), q.centerY() + 9f, 25f, cText, op, Paint.Align.CENTER, 0);
        }
    }

    private void calcKey(String k) {
        if (k.equals("C")) { calc = calcOut = ""; return; }
        if (k.equals("=")) { String v = eval(calc); calcOut = v == null ? "Error" : v; return; }
        if (!calcOut.isEmpty()) { if ("÷×−+%".contains(k) && !calcOut.equals("Error")) calc = calcOut.replace('-', '−'); else if (!k.equals("⌫")) calc = ""; calcOut = ""; }
        if (k.equals("⌫")) { if (!calc.isEmpty()) calc = calc.substring(0, calc.length() - 1); }
        else if (k.equals("( )")) {
            int o = 0;
            for (char ch : calc.toCharArray()) o += ch == '(' ? 1 : ch == ')' ? -1 : 0;
            char last = calc.isEmpty() ? '(' : calc.charAt(calc.length() - 1);
            calc += o > 0 && (Character.isDigit(last) || last == ')' || last == '%') ? ")" : "(";
        } else if (calc.length() < 60) calc += k;
    }

    /** Works out + − × ÷, brackets and percent; null if it isn't finished or can't be worked out. */
    static String eval(String e) {
        final String x = e.replace('−', '-').replace('×', '*').replace('÷', '/');
        try {
            double v = new Object() {
                int p;
                double all() { double r = sum(); while (p < x.length() && x.charAt(p) == ')') throw new IllegalArgumentException(); if (p < x.length()) throw new IllegalArgumentException(); return r; }
                double sum() { double r = product(); while (p < x.length() && (x.charAt(p) == '+' || x.charAt(p) == '-')) { char o = x.charAt(p++); double q = product(); r = o == '+' ? r + q : r - q; } return r; }
                double product() {
                    double r = value();
                    while (p < x.length() && (x.charAt(p) == '*' || x.charAt(p) == '/' || x.charAt(p) == '(' || Character.isDigit(x.charAt(p)))) {
                        char o = x.charAt(p);
                        if (o == '*' || o == '/') p++;
                        double q = value();
                        r = o == '/' ? r / q : r * q;
                    }
                    return r;
                }
                double value() {
                    if (p < x.length() && x.charAt(p) == '-') { p++; return -value(); }
                    double r;
                    if (p < x.length() && x.charAt(p) == '(') {
                        p++; r = sum();
                        if (p < x.length()) { if (x.charAt(p) != ')') throw new IllegalArgumentException(); p++; }   // a missing last bracket is fine
                    } else { int a = p; while (p < x.length() && (Character.isDigit(x.charAt(p)) || x.charAt(p) == '.')) p++; r = Double.parseDouble(x.substring(a, p)); }
                    while (p < x.length() && x.charAt(p) == '%') { p++; r /= 100; }
                    return r;
                }
            }.all();
            if (Double.isNaN(v) || Double.isInfinite(v)) return null;
            return new java.math.BigDecimal(v).round(new java.math.MathContext(12)).stripTrailingZeros().toPlainString().replaceFirst("^-?0$", "0");
        } catch (RuntimeException ex) { return null; }
    }

    // ---- terminal window (Android's own shell, with Metulas' permissions)

    private final List<String> term = new ArrayList<>(Arrays.asList("Android shell. Try: ls, df -h, getprop ro.product.model, ping -c 3 1.1.1.1"));
    private final StringBuilder termLine = new StringBuilder();
    private final List<String> termPast = new ArrayList<>();
    private int termAt;
    private String termDir = ROOT.getPath();
    private volatile Process proc;

    private void addLine(String l) { synchronized (term) { term.add(l); while (term.size() > 500) term.remove(0); } Win w = find("term"); if (w != null) w.scroll = Float.MAX_VALUE; }

    private void stopCommand() { Process p = proc; if (p != null) p.destroyForcibly(); }

    private void runCommand(String cmd) {
        if (proc != null) { s.showToast("Still running. Stop it first"); return; }
        termLine.setLength(0);
        addLine(termDir + " $ " + cmd);
        if (cmd.trim().isEmpty()) return;
        termPast.remove(cmd); termPast.add(cmd); termAt = termPast.size();
        if (cmd.trim().equals("clear")) { synchronized (term) { term.clear(); } return; }
        final String mark = "__metulas_dir__";
        try {
            final Process p = new ProcessBuilder("sh", "-c", cmd + "\necho; echo " + mark + "$PWD").directory(new File(termDir)).redirectErrorStream(true).start();
            proc = p;
            p.getOutputStream().close();
            new Thread(() -> {
                try (BufferedReader r = new BufferedReader(new InputStreamReader(p.getInputStream(), StandardCharsets.UTF_8))) {
                    String held = null;
                    for (String l; (l = r.readLine()) != null; ) {
                        final String line = l;
                        if (line.startsWith(mark)) { held = null; later(() -> { if (new File(line.substring(mark.length())).isDirectory()) termDir = line.substring(mark.length()); }); continue; }
                        if (held != null) { final String h = held; later(() -> addLine(h)); }
                        held = line.isEmpty() ? "" : null;
                        if (!line.isEmpty()) later(() -> addLine(line.replace("\t", "    ")));
                    }
                } catch (Exception ignored) { }
                proc = null;
                dirty();
            }, "desk-term").start();
        } catch (Exception e) { addLine("Couldn't start: " + e.getMessage()); }
    }

    private void drawTerm(Canvas c, RectF r, Win w) {
        s.fill.setColor(0xFF0A0D12);
        c.drawRect(r, s.fill);
        float x = r.left + 10f, y = r.bottom - 46f;
        RectF a = new RectF(r.left + 12f, r.top + 8f, r.right - 6f, y - 8f);
        List<String> l;
        synchronized (term) { l = new ArrayList<>(term); }
        List<String> rows = new ArrayList<>();
        int per = Math.max(20, (int) ((a.width() - 14f) / s.measure("MMMMMMMMMM", 17f, Typeface.MONOSPACE) * 10f));
        for (String t : l) for (int i = 0; i == 0 || i < t.length(); i += per) rows.add(t.substring(i, Math.min(t.length(), i + per)));
        list(a, rows.size() * 23f + 6f, w);
        c.save(); c.clipRect(a);
        for (int i = 0; i < rows.size(); i++) {
            float ry = a.top + (i + 1) * 23f - w.scroll;
            if (ry < a.top || ry > a.bottom + 23f) continue;
            s.txt(c, rows.get(i), a.left, ry - 5f, 17f, rows.get(i).startsWith(termDir + " $") ? 0xFF7FD18A : 0xFFD6DCE4, Typeface.MONOSPACE, Paint.Align.LEFT, 0);
        }
        scrollbar(c, a, w);
        c.restore();
        boolean busy = proc != null, typing = s.keyboardOpen && s.keyTarget.equals("desk_term");
        float right = r.right - 10f;
        RectF go = new RectF(right - 84f, y, right, y + 38f);
        btn(c, "dsk:trun", go, busy ? "Stop" : "Run", true, () -> { if (proc != null) stopCommand(); else runCommand(termLine.toString()); });
        iconBtn(c, "dsk:tup", new RectF(go.left - 50f, y, go.left - 6f, y + 38f), "up", false, () -> {
            if (termPast.isEmpty()) return;
            termAt = termAt <= 0 ? termPast.size() - 1 : termAt - 1;
            termLine.setLength(0); termLine.append(termPast.get(termAt));
        });
        RectF q = new RectF(x, y, go.left - 56f, y + 38f);
        s.rrect(c, q.left, q.top, q.right, q.bottom, rad, 0xFF161C24);
        s.outline(c, q, rad, typing ? cAccent : 0x30FFFFFF, 1.6f);
        s.txt(c, "$ " + termLine + (typing ? "|" : ""), q.left + 12f, q.centerY() + 6f, 17f, 0xFFFFFFFF, Typeface.MONOSPACE, Paint.Align.LEFT, q.width() - 20f);
        s.region(s.MP, "dsk:tline", q, () -> { s.snd.play(Sounds.SELECT); s.openKeyboard("desk_term"); });
    }

    // ------------------------------------------------------------------ small line icons

    private final Paint pen = new Paint(Paint.ANTI_ALIAS_FLAG);

    private void glyph(Canvas c, String n, float x, float y, float size, int col) {
        switch (n) {
            case "keyboard": s.drawSteam217Keyboard(c, x, y, size, col); return;
            case "gear": s.drawIcon(c, "settings_filled_24", x, y, size, col); return;
            case "web": s.drawIcon(c, "internet_filled_24", x, y, size, col); return;
            case "file": s.drawIcon(c, "file_filled_24", x, y, size, col); return;
            case "pc": s.drawIcon(c, "desktop_filled_24", x, y, size, col); return;
            case "photos": s.drawIcon(c, "view_gallery_filled_24", x, y, size, col); return;
            default: break;
        }
        float h = size / 2;
        pen.setColor(col);
        pen.setStyle(Paint.Style.STROKE);
        pen.setStrokeWidth(Math.max(1.6f, size * 0.1f));
        pen.setStrokeCap(Paint.Cap.ROUND);
        pen.setStrokeJoin(Paint.Join.ROUND);
        Path p = new Path();
        switch (n) {
            case "close": p.moveTo(x - h * .7f, y - h * .7f); p.lineTo(x + h * .7f, y + h * .7f); p.moveTo(x + h * .7f, y - h * .7f); p.lineTo(x - h * .7f, y + h * .7f); break;
            case "min": p.moveTo(x - h * .7f, y); p.lineTo(x + h * .7f, y); break;
            case "max": p.addRect(x - h * .7f, y - h * .7f, x + h * .7f, y + h * .7f, Path.Direction.CW); break;
            case "restore": p.addRect(x - h * .8f, y - h * .4f, x + h * .4f, y + h * .8f, Path.Direction.CW); p.moveTo(x - h * .4f, y - h * .8f); p.lineTo(x + h * .8f, y - h * .8f); p.lineTo(x + h * .8f, y + h * .4f); break;
            case "plus": p.moveTo(x - h * .7f, y); p.lineTo(x + h * .7f, y); p.moveTo(x, y - h * .7f); p.lineTo(x, y + h * .7f); break;
            case "left": p.moveTo(x + h * .35f, y - h * .7f); p.lineTo(x - h * .35f, y); p.lineTo(x + h * .35f, y + h * .7f); break;
            case "right": p.moveTo(x - h * .35f, y - h * .7f); p.lineTo(x + h * .35f, y); p.lineTo(x - h * .35f, y + h * .7f); break;
            case "up": p.moveTo(x - h * .55f, y - h * .05f); p.lineTo(x, y - h * .65f); p.lineTo(x + h * .55f, y - h * .05f); p.moveTo(x, y - h * .6f); p.lineTo(x, y + h * .7f); break;
            case "reload": p.addArc(x - h * .7f, y - h * .7f, x + h * .7f, y + h * .7f, -40f, 290f); p.moveTo(x + h * .75f, y - h * .85f); p.lineTo(x + h * .6f, y - h * .35f); p.lineTo(x + h * .1f, y - h * .4f); break;
            case "window": p.addRoundRect(x - h * .85f, y - h * .7f, x + h * .85f, y + h * .7f, h * .15f, h * .15f, Path.Direction.CW); p.moveTo(x - h * .85f, y - h * .3f); p.lineTo(x + h * .85f, y - h * .3f); break;
            case "files": p.moveTo(x - h * .85f, y + h * .65f); p.lineTo(x - h * .85f, y - h * .65f); p.lineTo(x - h * .25f, y - h * .65f); p.lineTo(x, y - h * .35f); p.lineTo(x + h * .85f, y - h * .35f); p.lineTo(x + h * .85f, y + h * .65f); p.close(); break;
            case "play": p.moveTo(x - h * .45f, y - h * .7f); p.lineTo(x + h * .7f, y); p.lineTo(x - h * .45f, y + h * .7f); p.close(); break;
            case "notes": p.addRoundRect(x - h * .65f, y - h * .85f, x + h * .65f, y + h * .85f, h * .12f, h * .12f, Path.Direction.CW); for (int i = -1; i < 2; i++) { p.moveTo(x - h * .3f, y + i * h * .4f); p.lineTo(x + h * (i == 1 ? 0f : .3f), y + i * h * .4f); } break;
            case "calc": p.moveTo(x - h * .8f, y - h * .45f); p.lineTo(x - h * .1f, y - h * .45f); p.moveTo(x - h * .45f, y - h * .8f); p.lineTo(x - h * .45f, y - h * .1f); p.moveTo(x + h * .2f, y - h * .45f); p.lineTo(x + h * .8f, y - h * .45f); p.moveTo(x - h * .7f, y + h * .2f); p.lineTo(x - h * .2f, y + h * .7f); p.moveTo(x - h * .2f, y + h * .2f); p.lineTo(x - h * .7f, y + h * .7f); p.moveTo(x + h * .2f, y + h * .3f); p.lineTo(x + h * .8f, y + h * .3f); p.moveTo(x + h * .2f, y + h * .6f); p.lineTo(x + h * .8f, y + h * .6f); break;
            case "term": p.moveTo(x - h * .75f, y - h * .55f); p.lineTo(x - h * .15f, y); p.lineTo(x - h * .75f, y + h * .55f); p.moveTo(x + h * .05f, y + h * .55f); p.lineTo(x + h * .75f, y + h * .55f); break;
            default: p.addCircle(x, y, h * .5f, Path.Direction.CW); break;
        }
        c.drawPath(p, pen);
    }
}
