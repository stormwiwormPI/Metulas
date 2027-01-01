package com.stormwiwormpi.metulas;

import android.graphics.Canvas;
import android.graphics.RectF;
import android.os.SystemClock;

import org.json.JSONArray;
import org.json.JSONObject;

import java.util.ArrayList;
import java.util.List;

/**
 * The menus without the laser: a push of the stick moves the choice to the next button in that direction, A presses it, B goes back as always.
 * It works in every menu, because it only takes the place of the pointer: the choice is a point on a window, and everything behind it (highlights, sounds,
 * sliders, keys) happens as if the laser stood there. In the SteamVR menu the page looks for the next button (nav.js), here the windows of Metulas do.
 * All of this runs on the shell thread, except sticks().
 */
final class StickNav {
    private static final int UP = 1, DOWN = 2, LEFT = 3, RIGHT = 4;
    private final Shell sh;
    StickNav(Shell sh) { this.sh = sh; }

    // ---- what the controllers do: x and y of the left and the right stick, A (1) and X (2), the hand that points (0 left, 1 right)
    private volatile float[] in = new float[6];
    void sticks(float x0, float y0, float x1, float y1, int buttons, int hand) { in = new float[]{x0, y0, x1, y1, buttons, hand}; }

    /** The choice: a point on a window (64 = Valve's page). */
    boolean on;
    int panel = -1;
    String id;
    float x, y;
    private RectF rect;
    private int dir;                    // the direction the stick is held in
    private long nextAt, stepAt, lostAt, clickAt, scrollUntil;
    private float scrollBy;
    private int scrollDir;
    private String before = "";         // where all buttons stood before a list was scrolled
    private boolean ownA, kbWas, other;        // ownA: A is held, and it began here
    private int laserPanel;
    private float laserX, laserY;
    private long laserAt, restAt;
    private String mainWas = "";

    void stop() {
        if (!on) return;
        on = false; sh.markDirty(panel); panel = -1; id = null; rect = null; scrollUntil = 0;
        if (sh.steamUi != null) sh.steamUi.js("window.__room&&__room.navEnd&&__room.navEnd()");
    }

    /** The menu is open and may be walked through: then the stick of the other hand belongs to it. */
    boolean ready() { return sh.navOpen(); }

    /** Every pointer of the headset comes through here. */
    int pointer(int p, float px, float py, boolean trig, float scroll) {
        final float[] f = in;
        final long now = SystemClock.uptimeMillis();
        if (!ready()) { stop(); dir = 0; ownA = false; return sh.pointer(p, px, py, trig, scroll); }
        final int hand = f[5] > .5f ? 1 : 0, buttons = (int) f[4];
        final boolean press = (buttons & 1) != 0 || (buttons & 2) != 0 && !sh.navPage();       // X has its own meaning in Steam's windows
        final float ox = f[(1 - hand) * 2], oy = f[(1 - hand) * 2 + 1], ax = f[hand * 2], ay = f[hand * 2 + 1];
        float vx = ox, vy = oy; boolean mine = false;
        if (Math.max(Math.abs(ox), Math.abs(oy)) < .3f) {       // the hand that points: up and down scrolls what it points at, as ever, until the choice is moving
            vx = ax; vy = ay; mine = true;
            if (!on && Math.abs(ay) >= Math.abs(ax) && (p >= 0 || !OverlayBridgeServer.isShimMenuOpen())) vx = vy = 0;
            if (on && other && Math.abs(ay) > Math.abs(ax)) vx = vy = 0;            // one hand walks, the other one scrolls
        }
        if (trig) { stop(); vx = vy = 0; }
        if (!on) { laserPanel = p; laserX = px; laserY = py; laserAt = restAt = now; }        // from here on it rests; Valve's page may take its time to answer
        else if (p >= 0 && !swept(p, px, py, now)) stop();
        final float big = Math.max(Math.abs(vx), Math.abs(vy));
        final int d = big < (dir != 0 ? .35f : .6f) ? 0 : Math.abs(vy) > Math.abs(vx) ? (vy > 0 ? UP : DOWN) : (vx < 0 ? LEFT : RIGHT);
        if (d != 0 && (d != dir || now >= nextAt)) {
            final Shell.Region s = on && panel != 64 ? sh.navRegion(panel, id) : null;
            final boolean slide = s != null && s.slider != null && d >= LEFT;
            other = !mine;
            nextAt = now + (d != dir ? 360 : slide ? 45 : 130);
            if (slide) slide(s, d == RIGHT ? .02f : -.02f);
            else step(d, p, px, py, now);
        }
        dir = d;
        if (!on) return sh.pointer(p, px, py, trig || press, press ? 0 : scroll);
        follow(now);
        if (!on) return sh.pointer(p, px, py, trig, scroll);
        if (press && !ownA) clickAt = now;
        ownA = press;
        final float roll = now < scrollUntil ? scrollBy : other && !press && Math.abs(ay) > .15f && Math.abs(ay) > Math.abs(ax) ? ay : 0;
        return sh.pointer(panel, x, y, press, roll);
    }

    /** Does the laser rest? A hand in a lap trembles and sinks a little; whoever really points sweeps over the windows, and the laser is back. */
    private boolean swept(int p, float px, float py, long now) {
        if (now - Math.max(stepAt, restAt) < 250 || laserPanel < 0) { laserPanel = p; laserX = px; laserY = py; laserAt = now; return true; }
        if (p != laserPanel) return now - Math.max(stepAt, restAt) < 600;
        final float k = Math.min(1f, (now - laserAt) / 900f), far = (float) Math.hypot(px - laserX, py - laserY);
        laserX += (px - laserX) * k; laserY += (py - laserY) * k; laserAt = now;
        return far < 170;
    }

    private void slide(Shell.Region s, float by) {
        float v = s.val >= 0 ? s.val : .5f;
        v = Math.max(0f, Math.min(1f, v + by));
        s.val = v; s.slider.set(v); sh.markDirty(s.panel);
    }

    // ------------------------------------------------------------------ the next button

    /** A button as it stands in front of you: the windows side by side, the bar and the keyboard below. */
    private static final class Spot { Shell.Region r; int p; float l, t, rr, b, x, y; float cx() { return (l + rr) / 2; } float cy() { return (t + b) / 2; } }

    private List<Spot> spots() {
        final List<Spot> out = new ArrayList<>();
        final float mw = sh.navW(Shell.P_MAIN), mh = sh.navH(Shell.P_MAIN);
        for (int p : sh.navPanels()) {
            final float w = sh.navW(p), h = sh.navH(p), k = p == Shell.P_DOCK || p == Shell.P_KEY ? .9f : 1f;
            float ox = -w / 2 * k, oy = -h / 2;
            if (p == Shell.P_LEFT) ox = -mw / 2 - 90 - w;
            else if (p == Shell.P_RIGHT) ox = mw / 2 + 90;
            else if (p == Shell.P_KEY) oy = mh / 2 + 60;
            else if (p == Shell.P_DOCK) oy = mh / 2 + 60 + (sh.keyboardOpen ? sh.navH(Shell.P_KEY) : 0);
            else if (p == Shell.P_CALL) oy = -mh / 2 - 60 - h;
            for (Shell.Region r : sh.regions[p]) {
                if (r.scroll || r.grab || r.resize || r.web || r.plugin || r.pad != null || r.id == null || r.r == null || r.click == null && r.slider == null && r.longClick == null) continue;
                if (r.r.width() * r.r.height() > w * h * .6f || r.r.right <= 0 || r.r.left >= w || r.r.bottom <= 0 || r.r.top >= h) continue;
                final float[] at = free(p, r, w, h);
                if (at == null) continue;
                final Spot s = new Spot(); s.r = r; s.p = p; s.x = at[0]; s.y = at[1];
                s.l = ox + r.r.left * k; s.rr = ox + r.r.right * k; s.t = oy + r.r.top * k; s.b = oy + r.r.bottom * k;
                out.add(s);
            }
        }
        return out;
    }

    /** A point of the button where nothing lies on top of it, so that a press there reaches it. */
    private float[] free(int p, Shell.Region r, float w, float h) {
        final float[] at = {.5f, .5f, .2f, .5f, .8f, .5f, .5f, .2f, .5f, .8f};
        for (int i = 0; i < at.length; i += 2) {
            final float px = r.r.left + r.r.width() * at[i], py = r.r.top + r.r.height() * at[i + 1];
            if (px < 0 || py < 0 || px >= w || py >= h) continue;
            if (sh.find(p, px, py, false) == r) return new float[]{px, py};
        }
        return null;
    }

    private static Spot best(List<Spot> l, Spot from, int d) {
        Spot b = null; float bs = Float.MAX_VALUE;
        for (Spot s : l) {
            if (s.p == from.p && s.r.id.equals(from.r.id)) continue;
            final float side, gap, off, room;             // how far, how much beside it
            if (d == LEFT || d == RIGHT) {
                side = d == RIGHT ? s.l - from.rr : from.l - s.rr;
                if ((d == RIGHT ? s.cx() - from.cx() : from.cx() - s.cx()) < 2 || side < -.5f * Math.min(s.rr - s.l, from.rr - from.l)) continue;
                gap = Math.max(0, Math.max(s.t - from.b, from.t - s.b)); off = Math.abs(s.cy() - from.cy());
            } else {
                side = d == DOWN ? s.t - from.b : from.t - s.b;
                if ((d == DOWN ? s.cy() - from.cy() : from.cy() - s.cy()) < 2 || side < -.5f * Math.min(s.b - s.t, from.b - from.t)) continue;
                gap = Math.max(0, Math.max(s.l - from.rr, from.l - s.rr)); off = Math.abs(s.cx() - from.cx());
                if (s.p != from.p && gap > 700) continue;
            }
            room = s.p == from.p ? 0 : 400;
            final float v = Math.max(0, side) + gap * (d >= LEFT && s.p == from.p ? 7f : 2.5f) + off * .25f + room;       // sideways: stay in the row if there is one
            if (v < bs) { bs = v; b = s; }
        }
        return b;
    }

    private void step(int d, int p, float px, float py, long now) {
        stepAt = now;
        if (sh.navPage()) { page(d, p, px, py); return; }
        final List<Spot> l = spots();
        if (l.isEmpty()) return;
        if (!on) {      // the first push shows where the choice stands: at the laser, or in the middle of the window in front
            Spot s = null;
            final Shell.Region under = p >= 0 && p < sh.regions.length ? sh.find(p, px, py, false) : null;
            if (under != null) for (Spot q : l) if (q.r == under) s = q;
            choose(s != null ? s : first(l), now);
            return;
        }
        Spot from = null;
        for (Spot s : l) if (s.p == panel && s.r.id.equals(id)) from = s;
        if (from == null) { choose(near(l, panel, x, y), now); return; }
        final Spot to = best(l, from, d);
        // a list that goes on: scroll first, leave the window only at its end
        final Shell.Region list = d <= DOWN ? sh.find(from.p, from.x, from.y, true) : null;
        if (list != null && (to == null || to.p != from.p || sh.find(to.p, to.x, to.y, true) != list) && scrollDir != d) {
            before = layout(from.p); scrollDir = d; scrollBy = d == DOWN ? -1f : 1f; scrollUntil = now + 220;
            return;
        }
        if (to != null) { cut(from, to, d, now); scrollDir = 0; }
    }

    /** A row that the end of its list cuts off comes in all the way. */
    private void cut(Spot from, Spot to, int d, long now) {
        choose(to, now);
        if (d <= DOWN && to.p == from.p && scrollUntil == 0 && to.r.r.height() < from.r.r.height() * .75f && sh.find(to.p, to.x, to.y, true) != null) { scrollBy = d == DOWN ? -.6f : .6f; scrollUntil = now + 200; }
    }

    private String layout(int p) { final StringBuilder b = new StringBuilder(); for (Shell.Region r : sh.regions[p]) if (r.r != null) b.append(r.id).append((int) r.r.top).append(' '); return b.toString(); }

    private Spot first(List<Spot> l) {
        Spot b = null; float bs = Float.MAX_VALUE;
        for (Spot s : l) {
            final float v = (s.p == Shell.P_MAIN ? 0 : s.p == Shell.P_KEY ? 1e4f : 1e5f) + (s.p == Shell.P_MAIN ? (s.r.r.top < 96 ? 3000 : 0) + s.r.r.top + s.r.r.left * .4f : Math.abs(s.cx()) + Math.abs(s.cy()));
            if (v < bs) { bs = v; b = s; }
        }
        return b;
    }

    private static Spot near(List<Spot> l, int p, float x, float y) {
        Spot b = null; float bs = Float.MAX_VALUE;
        for (Spot s : l) { final float v = (s.p == p ? 0 : 1e5f) + (float) Math.hypot(s.r.r.centerX() - x, s.r.r.centerY() - y); if (v < bs) { bs = v; b = s; } }
        return b;
    }

    private void choose(Spot s, long now) {
        if (s == null) return;
        if (panel >= 0) sh.markDirty(panel);
        on = true; panel = s.p; id = s.r.id; rect = new RectF(s.r.r); x = s.x; y = s.y; lostAt = 0;
        sh.markDirty(panel);
        // a button that the edge of a list cuts off comes in all the way
        final Shell.Region list = sh.find(s.p, s.x, s.y, true);
        if (list != null && s.r.slider == null) {
            if (s.r.r.bottom > list.r.bottom + 6) { scrollBy = -.6f; scrollUntil = now + 240; } else if (s.r.r.top < list.r.top - 6) { scrollBy = .6f; scrollUntil = now + 240; }
        }
    }

    /** The windows change under the choice: lists move, pages open and close. */
    private void follow(long now) {
        if (panel == 64) { if (!sh.navPage()) { stop(); return; } return; }
        if (sh.navPage()) { if (panel != Shell.P_MAIN) stop(); else track(now); return; }
        final String main = sh.navMain();
        final boolean kb = sh.keyboardOpen, opened = !main.equals(mainWas) && now - clickAt < 1500, keys = kb && !kbWas;
        mainWas = main; kbWas = kb;
        if (keys) { id = null; panel = Shell.P_KEY; x = sh.navW(Shell.P_KEY) / 2; y = sh.navH(Shell.P_KEY) / 2; lostAt = 0; }
        else if (opened && panel != Shell.P_KEY) { id = null; panel = Shell.P_MAIN; x = 0; y = 110; lostAt = 0; }
        if (scrollDir != 0 && scrollUntil != 0 && now > scrollUntil + 60) {        // the list has moved: go on in it, or it was the end and the way out is free
            scrollUntil = 0;
            final int d = scrollDir;
            if (!layout(panel).equals(before)) { scrollDir = 0; step2(d, now); } else step(d, -1, 0, 0, now);
        }
        track(now);
    }

    private void step2(int d, long now) {
        final List<Spot> l = spots(); Spot from = null;
        for (Spot s : l) if (s.p == panel && s.r.id.equals(id)) from = s;
        final Spot to = from == null ? near(l, panel, x, y) : best(l, from, d);
        if (to != null && to.p == panel) { if (from != null) cut(from, to, d, now); else choose(to, now); }
    }

    private void track(long now) {
        final Shell.Region r = id == null ? null : sh.navRegion(panel, id);
        if (r != null && r.r != null) {
            lostAt = 0;
            if (rect == null || !rect.equals(r.r)) {
                rect = new RectF(r.r); final float[] at = free(panel, r, sh.navW(panel), sh.navH(panel));
                if (at != null) { x = at[0]; y = at[1]; }
                sh.markDirty(panel);
            }
            return;
        }
        if (lostAt == 0) { lostAt = now; return; }
        if (now - lostAt < 220 || ownA) return;
        final List<Spot> l = spots();
        final Spot s = l.isEmpty() ? null : id == null && panel == Shell.P_MAIN && y == 110 ? first(l) : near(l, panel, x, y);
        if (s == null) { if (now - lostAt > 1500) stop(); } else choose(s, now);
    }

    // ------------------------------------------------------------------ Valve's page

    private int asked;

    /** The page knows its own buttons and how all windows stand in the room; the buttons of a Metulas window come along. */
    private void page(int d, int p, float px, float py) {
        try {
            final JSONArray own = new JSONArray(); final List<Spot> l = new ArrayList<>();
            if (sh.navOwn()) for (Spot s : spots()) if (s.p == Shell.P_MAIN) {
                l.add(s); final float w = sh.navW(s.p), h = sh.navH(s.p);
                own.put(new JSONArray().put(s.r.r.left / w).put(s.r.r.top / h).put(s.r.r.right / w).put(s.r.r.bottom / h));
            }
            int me = -1;
            if (on && panel == Shell.P_MAIN) for (int i = 0; i < l.size(); i++) if (l.get(i).r.id.equals(id)) me = i;
            // -1 = the page's own choice, -2 = nothing chosen yet: begin at the laser
            final String at = !on ? (p == 64 ? px + "," + py : "null,null") : "0,0";
            final int n = ++asked;
            sh.steamUi.ask("window.__room&&__room.nav?__room.nav(" + d + "," + (!on ? -2 : me) + "," + at + "," + own + "):null", v -> sh.post(() -> {
                if (n != asked || !sh.navPage() || !ready()) return;
                try {
                    if (v == null || v.equals("null")) return;
                    final JSONObject o = new JSONObject(v); final int i = o.optInt("own", -1);
                    if (i >= 0) { if (i < l.size()) choose(l.get(i), SystemClock.uptimeMillis()); }
                    else { if (panel >= 0) sh.markDirty(panel); on = true; panel = 64; id = null; rect = null; x = (float) o.getDouble("x"); y = (float) o.getDouble("y"); }
                } catch (Exception e) { android.util.Log.w("Metulas", "stick: " + e); }
            }));
        } catch (Exception e) { android.util.Log.w("Metulas", "stick: " + e); }
    }

    /** The page's choice has moved (it scrolled, or its button is gone). */
    void at(float px, float py) { if (on && panel == 64) { if (px < 0) stop(); else { x = px; y = py; } } }

    // ------------------------------------------------------------------ the frame around the choice

    void draw(Canvas c, int p) {
        if (!on || p != panel || rect == null || id == null) return;
        final Shell.Region r = sh.navRegion(p, id);
        if (r == null || r.r == null) return;
        final RectF q = new RectF(r.r); q.inset(-3, -3);
        q.left = Math.max(2, q.left); q.top = Math.max(2, q.top); q.right = Math.min(sh.navW(p) - 2, q.right); q.bottom = Math.min(sh.navH(p) - 2, q.bottom);
        if (q.width() > 4 && q.height() > 4) sh.navFrame(c, q);
    }
}
