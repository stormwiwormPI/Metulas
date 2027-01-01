package com.stormwiwormpi.metulas;

import android.content.SharedPreferences;
import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Paint;
import android.graphics.RectF;
import android.graphics.Typeface;
import android.media.MediaPlayer;
import android.provider.Settings;

/**
 * The first start. It has two halves:
 *  1. a black room with a plain window that belongs to no headset: account, permissions, which menu. Nothing is applied until "Start Setup";
 *  2. after a restart into the chosen menu, that headset's own setup, with the clips, sounds and sentences of its firmware
 *     (Quest: com.oculus.firsttimenuxresources and the FirstTimeNux bundle; Rift: the desktop client's setup).
 * SteamVR's second half is Valve's own page and runs in the real Steam interface (see SteamUi.startAt).
 */
final class Setup {
    static final int NONE = 0, INTRO = 1, VERSION = 2;
    private static final int ACCOUNT = 0, PERMISSIONS = 1, MENU = 2;

    /** One page of a headset's own setup. */
    private static final class Step {
        final int kind;
        final String title, body, clip, next, other;
        int room, from, to;                                         // from..to: the part of the film that goes on while the window is there
        Step in(int room) { this.room = room; return this; }
        Step part(int from, int to) { this.from = from; this.to = to; return this; }
        Step(int kind, String title, String body, String clip, String next, String other) {
            this.kind = kind; this.title = title; this.body = body; this.clip = clip; this.next = next; this.other = other;
        }
    }
    private static final int CLIP = 0, ROOM = 1, UPDATE = 2, SAFETY = 3, BOUNDARY = 4, DONE = 5, AVATAR = 6;
    // the Quest's own pages: a film alone until the trigger is pressed / with an arrow under it / with a small window over it / with words on it / a window with a picture
    private static final int CHARGE = 10, TRIGGER = 11, ARROW = 12, WINDOW = 13, WORDS = 14, SEATED = 15, BUTTON = 16, LANGUAGE = 17, WIFI = 18;
    // only on the first Quest: a film that goes on by itself / list of languages / what comes / a small note / the films during the update / the lens test
    private static final int ONCE = 20, LANGS = 21, OVERVIEW = 22, NOTE = 23, CARDS = 24, LINES = 25;
    // only in 2019: all languages at once / the phone app / progress bar / a square film / the warning / the Guardian's window
    private static final int GRID = 30, PHONE = 31, PROGRESS = 32, SQUARE = 33, HEALTH = 34, GUARD = 35;
    // the rooms: grey, the bubbles before the update, the bubbles after it, the landscape, the home, nothing at all
    private static final int GRAY = 0, PRE = 1, POST = 2, LAND = 3, HOME = 4, VOID = 5;

    private final Shell s;
    private int part;
    private int page;               // of the first half
    private int pick = -1;          // the menu that will be started
    private Step[] steps = new Step[0];
    private int step;
    private double stepAt;
    private String shown = "";      // the clip on the window
    private boolean said;           // the sound at the end of the update
    private MediaPlayer bell;

    Setup(Shell shell) { s = shell; }

    // ------------------------------------------------------------------ where we are, kept over restarts

    /** The black room is next: a first start, or no name yet and not a guest either. */
    static boolean introPending(SharedPreferences p) {
        if (p.getInt("setup_ver", -1) >= 0) return false;
        return !p.getBoolean("welcomed", false) || (p.getString("profile_name", "").trim().isEmpty() && !p.getBoolean("guest_mode", false));
    }
    /** The chosen headset's own setup is next. */
    static boolean versionPending(SharedPreferences p) { return p.getInt("setup_ver", -1) >= 0; }

    /** The setup of this release is new for everyone: who used an older one sees it once more. Name, friends and settings stay. */
    private static final int RELEASE = 13;
    static void onceForRelease(SharedPreferences p) {
        if (p.getInt("setup_for", 0) >= RELEASE) return;
        SharedPreferences.Editor e = p.edit().putInt("setup_for", RELEASE);
        if (p.getBoolean("welcomed", false)) e.putBoolean("welcomed", false).putBoolean("setup_again", false).putInt("setup_was", p.getInt("menu_ver", 0)).putInt("setup_ver", -1).putInt("setup_page", ACCOUNT).putInt("setup_step", 0);
        e.commit();
    }

    /** The menu to run: the black room uses the plain one, whatever was chosen before. */
    static int menuVersion(SharedPreferences p) { return introPending(p) ? 0 : p.getInt("menu_ver", 0); }

    boolean active() { return part != NONE; }
    /** How far away the setup's screen hangs, in metres (the Quest shell's DefaultVRShellSurfaceDistance); 0 = an ordinary window. */
    float distance() { return part == NONE || avatar() ? 0f : 2f; }
    boolean intro() { return part == INTRO; }
    boolean avatar() { return part == VERSION && steps[step].kind == AVATAR; }
    void next() { turn(step + 1); }

    void begin() {
        if (introPending(s.prefs)) {
            part = INTRO;
            page = Math.max(ACCOUNT, Math.min(MENU, s.prefs.getInt("setup_page", ACCOUNT)));
            pick = s.prefs.getInt("setup_was", -1);
        } else {
            part = VERSION;
            // these two came with the dome as their home
            if ((s.menuVer == 2 || s.menuVer == 3) && !s.prefs.contains("home_env")) s.prefs.edit().putString("home_env", "dome").apply();
            steps = s.isRiftFamily() ? rift() : s.menuVer == 3 ? quest2019() : s.menuVer == 2 ? quest2020() : quest(s.menuVer, s.supportsAvatars());
            step = Math.max(0, Math.min(steps.length - 1, s.prefs.getInt("setup_step", 0)));
        }
        stepAt = s.t;
        s.markDirty(Shell.P_MAIN);
    }

    /** Settings, Power, Redo Setup: straight to the choice of the menu. The account, the permissions and all settings stay as they are. */
    static void again(SharedPreferences p) {
        p.edit().putBoolean("welcomed", false).putBoolean("setup_again", true).putInt("setup_was", p.getInt("menu_ver", 0))
                .putInt("setup_ver", -1).putInt("setup_page", MENU).putInt("setup_step", 0).commit();
    }
    private boolean again() { return s.prefs.getBoolean("setup_again", false); }
    /** Leaves Redo Setup without changing anything. */
    private void cancel() {
        s.snd.play(Sounds.BACK);
        int was = s.prefs.getInt("setup_was", s.menuVer);
        done(s.prefs);
        s.restartMetulasForVersion(was);
    }

    private void go(int p) {
        page = p;
        s.prefs.edit().putInt("setup_page", p).apply();
        s.closeKeyboard();
        stepAt = s.t;
        s.markDirty(Shell.P_MAIN);
    }

    /** The account exists, or the user stays a guest. */
    void accountReady() { if (part == INTRO && page == ACCOUNT) go(PERMISSIONS); }

    private void startSetup() {
        if (pick < 0) return;
        s.snd.play(Sounds.SUCCESS);
        s.prefs.edit().putInt("setup_ver", pick).putInt("setup_page", 0).putInt("setup_step", 0).putBoolean("usage_asked", true).commit();
        s.restartMetulasForVersion(pick);
    }

    private void turn(int to) {
        if (to >= steps.length) { finish(); return; }
        step = Math.max(0, to);
        stepAt = s.t;
        said = false;
        card = cardWas = 0;
        cardAt = -9;
        s.prefs.edit().putInt("setup_step", step).apply();
        s.markDirty(Shell.P_MAIN);
    }

    /** Everything done: the menu opens. */
    void finish() {
        part = NONE;
        if (s.menuVer == 3) ring("setup/v1/sfx_nux_ending.ogg");
        shown = "";
        s.gpuVideo.stop();
        done(s.prefs);
        s.setupFinished();
    }
    static void done(SharedPreferences p) {
        p.edit().putBoolean("welcomed", true).putBoolean("usage_asked", true).putBoolean("setup_again", false).putInt("setup_ver", -1).putInt("setup_step", 0).putInt("setup_page", 0).commit();
    }

    boolean back() {
        if (part == INTRO) {
            if (again()) cancel();
            else if (page > ACCOUNT) { s.snd.play(Sounds.BACK); go(page - 1); }
        } else if (part == VERSION && step > 0 && !updating(steps[step])) {
            int to = step - 1;
            while (to > 0 && (steps[to].kind == ROOM || steps[to].kind == CHARGE || steps[to].kind == WIFI || steps[to].kind == ONCE || steps[to].kind == SQUARE)) to--;
            if (updating(steps[to]) || steps[to].kind == ONCE || steps[to].kind == SQUARE) return true;      // what is done stays done
            s.snd.play(Sounds.BACK);
            turn(to);
        }
        return true;
    }

    private static boolean updating(Step q) { return q.kind == UPDATE || q.kind == CARDS || q.kind == PROGRESS; }

    // ------------------------------------------------------------------ what the renderer and the sound need

    /** The room around the setup: -1 black, else a number of Shell.ENV_IDS. */
    int environment() {
        if (part == INTRO) return -1;
        if (s.isRiftFamily()) return 8;             // the white void of its first-time setup
        switch (steps[step].room) {
            case GRAY: return Shell.MAX_ENVS - 1;
            case LAND: return Shell.MAX_ENVS - 2;
            case HOME: return 4;
            case VOID: return -1;
            default: return 2;
        }
    }
    /** The room to keep loaded: in a black moment the last one stays, as it will be back soon. */
    int roomLoaded(int home) {
        int e = environment();
        if (e >= 0) loaded = e;
        return loaded >= 0 ? loaded : home;
    }
    private int loaded = -1;
    /** How much of the room can be seen; it comes and goes slowly. */
    float roomAlpha(float dt) {
        float to = part == NONE ? 1f : environment() < 0 ? 0f : 1f;
        if (part == INTRO) seen = 0f;
        else seen = to > seen ? Math.min(to, seen + dt / .8f) : Math.max(to, seen - dt / .4f);
        return seen;
    }
    private float seen = 1f;

    /** For the renderer: 1 in a black room, where the controllers would go dark together with the room. */
    float voidRoom() { return part != NONE && environment() < 0 ? 1f : 0f; }
    /** The music of the bubbles changes after the update, as on the headset. */
    String music() {
        if (part != VERSION || s.isRiftFamily()) return null;
        int r = steps[step].room;
        if (s.menuVer == 3) return null;
        if (s.menuVer == 2) {       // at home the music has a beginning and a part that goes round
            if (r == HOME) return s.t - stepAt < HOME_INTRO ? "setup/v17/music_first_time_nux_home_intro.ogg" : "setup/v17/music_first_time_nux_home_loop.ogg";
            return r == GRAY ? "setup/v17/music_first_time_nux_dark_loop.ogg" : "setup/v17/music_first_time_nux_light_loop.ogg";
        }
        return r == GRAY ? null : r == PRE ? "setup/quest/pre_ota_env.ogg" : "setup/quest/post_ota_env.ogg";
    }
    /** The bubbles alone, before the window comes. */
    float window() {
        if (part != VERSION || steps.length == 0) return 1f;
        double el = s.t - stepAt;
        return steps[step].kind == ROOM ? (float) Math.max(0, Math.min(1, Math.min((el - 1.2) / .8, (5.4 - el) / .8))) : (float) Math.max(0, Math.min(1, el / .35));
    }

    /** Menu thread, every frame. */
    void tick() {
        if (part == NONE) return;
        if (part == VERSION) {
            Step q = steps[step];
            double el = s.t - stepAt;
            if (q.kind == WIFI && online()) { turn(step + 1); return; }
            if (updating(q) && !asked) { asked = true; s.checkMetulasUpdateAsync(); }
            if (q.kind == ROOM && el > 5.6) { turn(step + 1); return; }
            if (q.kind == CHARGE && (s.battery < 0 || s.battery >= 35 || s.charging || s.phoneMode)) { turn(step + 1); return; }
            if (q.kind == UPDATE && el > 8 && !s.updateBusy()) {
                if (!said) { said = true; ring("setup/quest/update_complete.ogg"); }
                if (el > 9.5) { turn(step + 1); return; }
            }
            if (q.kind == ONCE || q.kind == SQUARE) {
                boolean mine = s.gpuVideo.isCurrent("setup/" + q.clip);
                if (mine && (s.gpuVideo.completed || s.gpuVideo.failed) && el > 1 || el > 60) { turn(step + 1); return; }
            }
            if (q.kind == CARDS) {
                boolean mine = s.gpuVideo.isCurrent("setup/v17/" + CARD_FILMS[card]);
                boolean over = mine && (s.gpuVideo.failed || s.gpuVideo.durationMs > 0 && s.gpuVideo.durationMs - s.gpuVideo.positionMs < 1000);     // as in its program: one second before the end
                if ((over || s.t - cardAt > 45) && s.t - cardAt > 2) cardTurn(1);
            }
            if (q.kind == PHONE && el > 14) { turn(step + 1); return; }
            if (q.kind == PROGRESS && el > 9 && !s.updateBusy()) { turn(step + 1); return; }
        }
        if (s.t - drawn > .1) s.markDirty(Shell.P_MAIN);        // permissions may have been given in the meantime, clips move on
    }
    private double drawn;
    private boolean asked;

    private void ring(String asset) {
        try {
            if (bell != null) bell.release();
            bell = new MediaPlayer();
            bell.setDataSource(AssetVault.createMediaDataSource(s.act, asset));
            bell.setOnPreparedListener(MediaPlayer::start);
            bell.prepareAsync();
        } catch (Throwable ignored) { }
    }

    /** The window has the shape of the clips, so that they reach from edge to edge. */
    int width() { return part == INTRO ? 1400 : s.isRiftFamily() ? 1536 : avatar() ? 1280 : 1760; }
    int height() { return part == INTRO ? 880 : s.isRiftFamily() ? 1152 : avatar() ? 860 : s.menuVer == 3 ? 1240 : 1102; }

    // ------------------------------------------------------------------ drawing

    void draw(Canvas c, float W, float H) {
        drawn = s.t;
        if (part == INTRO) { clip(c, null, null, false); drawIntro(c, W, H); }
        else if (part == VERSION && s.isRiftFamily()) drawStep(c, W, H);
        else if (part == VERSION) drawQuest(c, W, H);
    }

    /** Puts a clip of the firmware on the window; it goes from the decoder straight to the graphics chip. */
    private void clip(Canvas c, String asset, RectF r, boolean loop) {
        if (asset == null) {
            if (!shown.isEmpty()) { shown = ""; s.gpuVideo.stop(); }
            return;
        }
        if (!asset.equals(shown)) { shown = asset; s.gpuVideo.play(s.act, asset, 1f, loop); }
        float[] m = new float[9];
        c.getMatrix().getValues(m);
        RectF px = new RectF(m[0] * r.left + m[2], m[4] * r.top + m[5], m[0] * r.right + m[2], m[4] * r.bottom + m[5]);
        s.gpuVideo.under = part == VERSION;
        s.gpuVideo.place(Shell.P_MAIN, px, c.getWidth(), c.getHeight(), 1f, 0f);
    }

    // ---- the black room

    private static final int INK = 0xFF0B0C0E, CARD = 0xFF17191D, HOVER = 0xFF23262C, LINE = 0xFF2B2F36, TEXT = 0xFFF2F3F5, SUB = 0xFF9AA0A8, GOOD = 0xFF62D394, BAD = 0xFFFF6B6B;
    private final Typeface light = Typeface.create("sans-serif-light", Typeface.NORMAL), plain = Typeface.create("sans-serif", Typeface.NORMAL), strong = Typeface.create("sans-serif-medium", Typeface.NORMAL);

    private void pill(Canvas c, String id, RectF r, String label, boolean main, boolean on, Runnable go) {
        s.button(c, Shell.P_MAIN, id, r, r.height() / 2, !on ? 0xFF1C1E22 : main ? 0xFFF2F3F5 : CARD, !on ? 0xFF1C1E22 : main ? 0xFFFFFFFF : HOVER, on ? go : null);
        if (!main && on) s.outline(c, r, r.height() / 2, LINE, 1.5f);
        s.txt(c, label, r.centerX(), r.centerY() + 7.5f, 21, !on ? 0xFF5B6068 : main ? 0xFF0B0C0E : TEXT, strong, Paint.Align.CENTER, r.width() - 24);
    }

    private void drawIntro(Canvas c, float W, float H) {
        s.rrect(c, 0, 0, W, H, 26, INK);
        s.outline(c, new RectF(1, 1, W - 1, H - 1), 26, LINE, 1.5f);
        float x0 = 72, x1 = W - 72;
        s.txt(c, "metulas", x0, 76, 30, TEXT, light, Paint.Align.LEFT, 0);
        String[] names = {"Account", "Permissions", "Menu"};
        float x = x1;
        for (int i = 2; i >= 0 && !again(); i--) {
            float w = s.measure(names[i], 18, i == page ? strong : plain);
            s.txt(c, names[i], x, 74, 18, i == page ? TEXT : i < page ? GOOD : 0xFF5B6068, i == page ? strong : plain, Paint.Align.RIGHT, 0);
            x -= w + 14;
            s.rrect(c, x - 9, 63, x, 72, 4.5f, i == page ? TEXT : i < page ? GOOD : 0xFF33373E);
            x -= 36;
        }
        if (page == ACCOUNT) drawAccount(c, W, H, x0, x1);
        else if (page == PERMISSIONS) drawPermissions(c, W, H, x0, x1);
        else drawMenus(c, W, H, x0, x1);
        if (s.loginModalOpen) s.drawAuthModals(c, W, H);
    }

    private void head(Canvas c, float x0, float x1, String title, String sub) {
        s.txt(c, title, x0, 168, 42, TEXT, light, Paint.Align.LEFT, x1 - x0);
        s.wrap(c, sub, x0, 208, x1 - x0, 20, SUB, plain, 28);
    }

    private void field(Canvas c, String id, RectF r, String label, String value, String hint, boolean typing, int edge, Runnable go) {
        s.txt(c, label, r.left, r.top - 14, 18, SUB, plain, Paint.Align.LEFT, r.width());
        s.button(c, Shell.P_MAIN, id, r, 14, CARD, HOVER, go);
        s.outline(c, r, 14, typing ? TEXT : edge, typing ? 2f : 1.5f);
        boolean empty = value.isEmpty();
        s.txt(c, empty ? (typing ? "|" : hint) : typing ? value + "|" : value, r.left + 22, r.centerY() + 8, 23, empty && !typing ? 0xFF5B6068 : TEXT, plain, Paint.Align.LEFT, r.width() - 44);
    }

    private void drawAccount(Canvas c, float W, float H, float x0, float x1) {
        String name = s.prefs.getString("profile_name", "").trim();
        boolean had = !name.isEmpty();
        head(c, x0, x1, had && s.prefs.contains("setup_was") ? "Hello again" : "Make your Metulas account", "Friends, chats and parties use this name. It has nothing to do with your Meta account.");
        float fw = Math.min(620, x1 - x0);
        boolean tn = s.keyboardOpen && "setup_name".equals(s.keyTarget), tp = s.keyboardOpen && "setup_pass".equals(s.keyTarget);
        field(c, "su:name", new RectF(x0, 306, x0 + fw, 376), "Username", tn ? "@" + s.query : had ? "@" + name : "", "Choose a name", tn, s.setupNameErr != null ? BAD : had ? GOOD : LINE, () -> s.openKeyboard("setup_name"));
        if (s.setupNameErr != null) s.txt(c, s.setupNameErr, x0, 404, 17, BAD, plain, Paint.Align.LEFT, fw);
        String dots = tp ? repeat(s.query.length()) : repeat(s.setupPassword.length());
        field(c, "su:pass", new RectF(x0, 460, x0 + fw, 530), "Password (optional)", dots, "Brings your account back on another headset", tp, s.setupPassword.length() >= 4 ? GOOD : LINE, () -> s.openKeyboard("setup_pass"));

        float bx = x0 + fw + 56;
        if (x1 - bx > 260) {
            s.rrect(c, bx, 292, x1, 530, 18, CARD);
            s.txt(c, "Already have one?", bx + 28, 338, 23, TEXT, strong, Paint.Align.LEFT, x1 - bx - 56);
            s.wrap(c, "Log in to get your name, friends, chats and avatar back.", bx + 28, 370, x1 - bx - 56, 18, SUB, plain, 25);
            pill(c, "su:login", new RectF(bx + 28, 450, x1 - 28, 506), "Log In", false, true, () -> {
                s.closeKeyboard();
                s.loginModalOpen = true; s.loginModalFromSetup = true;
                s.loginModalUser = ""; s.loginModalPass = ""; s.loginModalMsg = ""; s.loginModalErr = false; s.loginBusy = false;
                s.snd.play(Sounds.SELECT);
                s.markDirty(Shell.P_MAIN);
            });
        }
        float by = H - 104;
        pill(c, "su:guest", new RectF(x0, by, x0 + 290, by + 62), "Continue without", false, true, () -> {
            s.prefs.edit().putBoolean("guest_mode", true).putString("profile_name", "").apply();
            s.setupPassword = "";
            if (s.social != null) s.social.setGuestMode(true);
            s.snd.play(Sounds.SELECT);
            accountReady();
        });
        pill(c, "su:make", new RectF(x1 - 290, by, x1, by + 62), had ? "Continue" : "Create Account", true, true, () -> {
            if (s.prefs.getString("profile_name", "").trim().isEmpty()) {
                s.setupNameErr = "Choose a name first";
                s.snd.play(Sounds.NEGATIVE);
                s.openKeyboard("setup_name");
                return;
            }
            s.closeKeyboard();
            s.prefs.edit().putBoolean("guest_mode", false).apply();
            s.publishNewAccount();
            s.snd.play(Sounds.SELECT);
            accountReady();
        });
    }

    private static String repeat(int n) { StringBuilder b = new StringBuilder(); for (int i = 0; i < n; i++) b.append('\u2022'); return b.toString(); }

    private void drawPermissions(Canvas c, float W, float H, float x0, float x1) {
        head(c, x0, x1, "What Metulas may do", s.phoneMode ? "All of this is optional on a phone." : "A home menu needs a few things from the headset. You can take them back at any time.");
        String[][] rows = {
                {"Usage access", "Shows which app is open and brings you back here when you close it"},
                {"All files", "Screenshots, recordings, videos and apps in Files"},
                {"Show over other apps", "Lets Metulas open by itself when the headset starts"},
                {"Change system settings", "The brightness slider and the sleep timer"},
                {"Notifications (optional)", "Shows the headset's notifications in Metulas"}};
        boolean[] ok = {ReturnService.hasUsageAccess(s.act), Capture.canWriteSystemFolders(), Settings.canDrawOverlays(s.act), Settings.System.canWrite(s.act), NotifListener.allowed(s.act)};
        Runnable[] ask = {s::openUsageAccess, () -> s.openPermission(Settings.ACTION_MANAGE_APP_ALL_FILES_ACCESS_PERMISSION), () -> s.openPermission(Settings.ACTION_MANAGE_OVERLAY_PERMISSION),
                () -> s.openPermission(Settings.ACTION_MANAGE_WRITE_SETTINGS), s::openNotificationAccess};
        float y = 262, rh = Math.min(92, (H - 262 - 132) / rows.length);
        for (int i = 0; i < rows.length; i++) {
            s.rrect(c, x0, y, x1, y + rh - 10, 16, CARD);
            float cy = y + (rh - 10) / 2;
            s.txt(c, rows[i][0], x0 + 28, cy - 4, 22, TEXT, strong, Paint.Align.LEFT, x1 - x0 - 330);
            s.txt(c, rows[i][1], x0 + 28, cy + 23, 17, SUB, plain, Paint.Align.LEFT, x1 - x0 - 330);
            if (ok[i]) s.txt(c, "Allowed", x1 - 34, cy + 7, 19, GOOD, strong, Paint.Align.RIGHT, 0);
            else {
                pill(c, "su:p" + i, new RectF(x1 - 170, cy - 25, x1 - 20, cy + 25), "Allow", i < 4, true, ask[i]);
                if (i == 4) pill(c, "su:unlock", new RectF(x1 - 336, cy - 25, x1 - 184, cy + 25), "Unlock", false, true, s::openAppInfoSelf);
            }
            y += rh;
        }
        float by = H - 104;
        boolean all = s.phoneMode || s.requiredSetupPermissionsGranted();
        pill(c, "su:back", new RectF(x0, by, x0 + 170, by + 62), "Back", false, true, () -> { s.snd.play(Sounds.BACK); go(ACCOUNT); });
        if (!all) s.txt(c, "Allow the first four to go on", x1 - 262, by + 39, 18, SUB, plain, Paint.Align.RIGHT, 0);
        pill(c, "su:permok", new RectF(x1 - 230, by, x1, by + 62), "Continue", true, all, () -> { s.snd.play(Sounds.SELECT); go(MENU); });
    }

    private void drawMenus(Canvas c, float W, float H, float x0, float x1) {
        s.ensureMenuPreviewsLoaded();
        head(c, x0, x1, "Which menu do you want?", "Pick one. Nothing changes until you press Start Setup, and you can switch later.");
        int cols = 4, n = Shell.MENU_ORDER.length, rows = (n + cols - 1) / cols;
        float gap = 20, top = 248, bottom = H - 130, cw = (x1 - x0 - gap * (cols - 1)) / cols, ch = (bottom - top - gap * (rows - 1)) / rows;
        for (int i = 0; i < n; i++) {
            final Shell.MenuVerInfo mv = Shell.MENU_VERSIONS[Shell.MENU_ORDER[i]];
            float x = x0 + (i % cols) * (cw + gap), y = top + (i / cols) * (ch + gap);
            RectF r = new RectF(x, y, x + cw, y + ch);
            boolean on = pick == mv.id;
            s.button(c, Shell.P_MAIN, "su:m" + mv.id, r, 18, CARD, HOVER, () -> { pick = mv.id; s.snd.play(Sounds.SELECT); s.markDirty(Shell.P_MAIN); });
            RectF pv = new RectF(x + 10, y + 10, x + cw - 10, y + ch - 62);
            Bitmap b = s.menuPreview(mv.id);
            if (b != null) s.drawCover(c, pv, b, 12); else if (mv.id == 7) s.drawV50Preview(c, pv, 12); else s.rrect(c, pv.left, pv.top, pv.right, pv.bottom, 12, INK);
            s.txt(c, mv.title, x + 18, y + ch - 24, 19, TEXT, on ? strong : plain, Paint.Align.LEFT, cw - 66);
            if (on) {
                s.outline(c, r, 18, TEXT, 3f);
                s.rrect(c, x + cw - 42, y + ch - 44, x + cw - 16, y + ch - 18, 13, TEXT);
                s.drawIcon(c, "check_alt_filled_24", x + cw - 29, y + ch - 31, 17, INK);
            }
        }
        float by = H - 104;
        pill(c, "su:back2", new RectF(x0, by, x0 + 170, by + 62), again() ? "Cancel" : "Back", false, true, () -> { if (again()) cancel(); else { s.snd.play(Sounds.BACK); go(PERMISSIONS); } });
        if (pick >= 0) s.txt(c, Shell.MENU_VERSIONS[pick].title, x1 - 290, by + 39, 19, SUB, plain, Paint.Align.RIGHT, W * .42f);
        pill(c, "su:start", new RectF(x1 - 258, by, x1, by + 62), "Start Setup", true, pick >= 0, this::startSetup);
    }

    // ---- the Quest's own setup: sizes, colours and times are the numbers in its program (FirstTimeNux v44), in dp

    private static final float U = Shell.DP, FILM_W = 880 * U, FILM_H = 495 * U;
    private final java.util.HashMap<String, Bitmap> pics = new java.util.HashMap<>();
    private double readyAt = -1;                    // when the words came
    private int readyStep = -1;
    private boolean wasDown = true;

    private Bitmap pic(String n) {
        Bitmap b = pics.get(n);
        if (b == null && !pics.containsKey(n)) {
            try { byte[] d = AssetVault.readAsset(s.act, n.indexOf('/') < 0 ? "setup/quest/" + n : "setup/" + n); b = android.graphics.BitmapFactory.decodeByteArray(d, 0, d.length); } catch (Throwable ignored) { }
            pics.put(n, b);
        }
        return b;
    }

    /** 0..1 over half a second (TRAILBLAZER_TRANSITION_PANEL_FADE_MS), from the first moment `now` is true. */
    private float shownFor(boolean now) {
        if (readyStep != step) { readyStep = step; readyAt = -1; }
        if (now && readyAt < 0) readyAt = s.t;
        return readyAt < 0 ? 0f : (float) Math.max(0, Math.min(1, (s.t - readyAt) / .5));
    }

    /** Every frame: is a trigger down? Some pages go on with it wherever it points. */
    void trigger(boolean down) {
        boolean press = down && !wasDown;
        wasDown = down;
        if (!press || part != VERSION || steps.length == 0 || s.t - stepAt < 1.5) return;
        int k = steps[step].kind;
        if (k == TRIGGER || k == LINES || k == PHONE || (k == SQUARE || k == ONCE) && s.prefs.getBoolean("setup_again", false)) { s.snd.play(Sounds.SELECT); turn(step + 1); }
    }

    /** The button with the logo ends the setup, as it opens the menu for the first time. */
    boolean menuButton() {
        if (part == VERSION && steps.length > 0 && steps[step].kind == BUTTON) { s.snd.play(Sounds.SUCCESS); turn(step + 1); }
        return part != NONE;
    }

    private java.util.ArrayList<String> rows(String str, float maxW, float size, Typeface tf) {
        java.util.ArrayList<String> l = new java.util.ArrayList<>();
        String line = "";
        for (String w : str.split(" ")) {
            String n = line.isEmpty() ? w : line + " " + w;
            if (!line.isEmpty() && s.measure(n, size, tf) > maxW) { l.add(line); line = w; } else line = n;
        }
        if (!line.isEmpty()) l.add(line);
        return l;
    }

    /** Writes rows of text from the top edge y; gives the bottom edge. */
    private float text(Canvas c, java.util.ArrayList<String> l, float x, float y, float size, float lineH, int color, Typeface tf, Paint.Align al) {
        for (String t : l) { s.txt(c, t, x, y + lineH * .5f + size * .36f, size, color, tf, al, 0); y += lineH; }
        return y;
    }

    private boolean online() {
        try {
            android.net.ConnectivityManager m = (android.net.ConnectivityManager) s.act.getSystemService(android.content.Context.CONNECTIVITY_SERVICE);
            android.net.NetworkCapabilities n = m.getNetworkCapabilities(m.getActiveNetwork());
            return n != null && n.hasCapability(android.net.NetworkCapabilities.NET_CAPABILITY_INTERNET);
        } catch (Throwable e) { return true; }
    }

    private float questButton(Canvas c, RectF r, String label, boolean on, Runnable go) {
        float rad = s.roundButtons() ? 20 * U : 4 * U;
        s.button(c, Shell.P_MAIN, "su:next", r, rad, s.C_BLUE, s.C_ACCENT, on ? go : null);
        if (label != null) s.txt(c, label, r.centerX(), r.centerY() + 5 * U, 14 * U, 0xFFFFFFFF, s.tfMedium, Paint.Align.CENTER, r.width() - 24 * U);
        else {          // arrow-right
            Paint p = new Paint(Paint.ANTI_ALIAS_FLAG);
            p.setColor(0xFFFFFFFF); p.setStyle(Paint.Style.STROKE); p.setStrokeWidth(2 * U); p.setStrokeCap(Paint.Cap.ROUND); p.setStrokeJoin(Paint.Join.ROUND);
            float x = r.centerX(), y = r.centerY();
            c.drawLine(x - 8 * U, y, x + 8 * U, y, p);
            android.graphics.Path h = new android.graphics.Path();
            h.moveTo(x + 2 * U, y - 6 * U); h.lineTo(x + 8 * U, y); h.lineTo(x + 2 * U, y + 6 * U);
            c.drawPath(h, p);
        }
        return r.bottom;
    }

    private void backArrow(Canvas c, float x, float y, int ink) {
        RectF r = new RectF(x, y, x + 24 * U, y + 24 * U);
        s.button(c, Shell.P_MAIN, "su:back", r, 12 * U, 0, 0x22FFFFFF, this::back);
        s.drawIcon(c, "arrow_left_filled_24", r.centerX(), r.centerY(), 24 * U, ink);
    }

    private void shade(Canvas c, RectF r, float x0, float y0, float x1, float y1, int from, int to) {
        Paint p = new Paint();
        p.setShader(new android.graphics.LinearGradient(x0, y0, x1, y1, from, to, android.graphics.Shader.TileMode.CLAMP));
        c.drawRect(r, p);
    }

    private void drawQuest(Canvas c, float W, float H) {
        Step q = steps[step];
        double el = s.t - stepAt;
        if (q.kind == AVATAR) {
            clip(c, null, null, false);
            s.rrect(c, 0, 0, W, H, s.roundButtons() ? 16 * U : 8 * U, s.C_PANEL);
            s.drawSetupAvatar(c, W, H);
            return;
        }
        String file = q.clip == null ? null : "setup/" + q.clip;
        RectF film = new RectF(0, 0, FILM_W, FILM_H);
        boolean mine = file != null && s.gpuVideo.isCurrent(file), dead = mine && s.gpuVideo.failed;
        boolean ended = mine && (s.gpuVideo.completed || dead);
        Runnable next = () -> { s.snd.play(Sounds.SELECT); turn(step + 1); };
        Typeface b1 = s.tfRegular, h2 = s.tfMedium;
        switch (q.kind) {
            case CHARGE:
                clip(c, file, film, true);
                return;
            case TRIGGER: {
                clip(c, file, film, true);
                float a = shownFor(el > 20);            // help comes after a while
                if (a > 0) {
                    int k = Color.argb(Math.round(a * 255), 0x14, 0x18, 0x1C);
                    float w = q.title == null ? 20 * U : s.measure(q.title, 24 * U, h2), x = W / 2 - w / 2 + 22 * U, y = FILM_H + 12 * U;
                    s.outline(c, new RectF(x - 44 * U, y + 2 * U, x - 20 * U, y + 26 * U), 12 * U, k, 2 * U);
                    s.txt(c, "?", x - 32 * U, y + 20 * U, 17 * U, k, h2, Paint.Align.CENTER, 0);
                    if (q.title != null) s.txt(c, q.title, x, y + 23 * U, 24 * U, k, h2, Paint.Align.LEFT, 0);
                }
                return;
            }
            case ARROW: {
                clip(c, file, film, true);
                float a = shownFor(el > 3.5);
                if (a > 0) {
                    int k = c.saveLayerAlpha(0, 0, W, H, Math.round(a * 255));
                    questButton(c, new RectF(W / 2 - 116 * U, H - 41 * U, W / 2 + 116 * U, H - U), null, a > .9f, next);
                    c.restoreToCount(k);
                }
                return;
            }
            case LANGUAGE:
            case WINDOW: {
                clip(c, file, film, q.to == 0);
                if (q.to > 0 && s.gpuVideo.isCurrent(file)) s.gpuVideo.segment(q.from, q.to);
                float a = shownFor(q.kind == LANGUAGE ? el > .5 : s.gpuVideo.looped || dead || ended);
                if (a <= 0) return;
                int k = c.saveLayerAlpha(0, 0, W, H, Math.round(a * 255));
                float w = 328 * U, x = FILM_W - 20 * U - w, in = 32 * U;
                boolean back = step > 0 && q.kind == WINDOW;
                float top = back ? 48 * U : in, h;
                java.util.ArrayList<String> tl = null, bl = null;
                if (q.kind == WINDOW) {
                    tl = rows(q.title, w - 2 * in, 24 * U, h2); bl = rows(q.body, w - 2 * in, 14 * U, b1);
                    h = top + tl.size() * 28 * U + 12 * U + bl.size() * 20 * U + 24 * U + 40 * U + in;
                } else h = in + 40 * U + 24 * U + 40 * U + in;
                h = Math.max(200 * U, h);
                float y = (H - h) / 2;
                s.rrect(c, x, y, x + w, y + h, s.roundButtons() ? 16 * U : 8 * U, s.C_PANEL);
                if (back) backArrow(c, x + 12 * U, y + 12 * U, s.C_TEXT);
                if (q.kind == WINDOW) {
                    float ty = text(c, tl, x + in, y + top, 24 * U, 28 * U, s.C_TEXT, h2, Paint.Align.LEFT);
                    text(c, bl, x + in, ty + 12 * U, 14 * U, 20 * U, s.C_SUB, b1, Paint.Align.LEFT);
                } else {
                    // Metulas only speaks English for now, so that is the whole list
                    s.txt(c, "English", x + in, y + in + 25 * U, 14 * U, s.C_TEXT, h2, Paint.Align.LEFT, 0);
                    s.outline(c, new RectF(x + w - in - 20 * U, y + in + 10 * U, x + w - in, y + in + 30 * U), 10 * U, s.C_BLUE, 2 * U);
                    s.rrect(c, x + w - in - 15 * U, y + in + 15 * U, x + w - in - 5 * U, y + in + 25 * U, 5 * U, s.C_BLUE);
                }
                questButton(c, new RectF(x + in, y + h - in - 40 * U, x + w - in, y + h - in), q.next, a > .9f, next);
                c.restoreToCount(k);
                return;
            }
            case SEATED: {
                clip(c, null, null, false);
                float w = 512 * U, x = (W - w) / 2, in = 32 * U, ph = w / 2.3443f;
                java.util.ArrayList<String> tl = rows(q.title, w - 2 * in, 24 * U, h2), bl = rows(q.body, w - 2 * in, 14 * U, b1);
                float h = ph + in + tl.size() * 28 * U + 12 * U + bl.size() * 20 * U + 30 * U + 40 * U + in, y = (H - h) / 2, rad = s.roundButtons() ? 16 * U : 8 * U;
                float a = shownFor(true);
                int k = c.saveLayerAlpha(0, 0, W, H, Math.round(a * 255));
                s.rrect(c, x, y, x + w, y + h, rad, s.C_PANEL);
                Bitmap b = pic("stay_seated.png");
                if (b != null) {
                    c.save();
                    android.graphics.Path cut = new android.graphics.Path();
                    cut.addRoundRect(new RectF(x, y, x + w, y + ph), new float[]{rad, rad, rad, rad, 0, 0, 0, 0}, android.graphics.Path.Direction.CW);
                    c.clipPath(cut);
                    c.drawBitmap(b, null, new RectF(x, y, x + w, y + ph), new Paint(Paint.FILTER_BITMAP_FLAG));
                    c.restore();
                }
                float ty = text(c, tl, W / 2, y + ph + in, 24 * U, 28 * U, s.C_TEXT, h2, Paint.Align.CENTER);
                ty = text(c, bl, W / 2, ty + 12 * U, 14 * U, 20 * U, s.C_SUB, b1, Paint.Align.CENTER);
                questButton(c, new RectF(x + in, ty + 30 * U, x + w - in, ty + 70 * U), q.next, a > .9f, next);
                c.restoreToCount(k);
                return;
            }
            case WIFI: {
                clip(c, null, null, false);
                float w = 512 * U, x = (W - w) / 2, in = 32 * U, h = in + 28 * U + 12 * U + 20 * U + 30 * U + 40 * U + in, y = (H - h) / 2, rad = s.roundButtons() ? 16 * U : 8 * U;
                s.rrect(c, x, y, x + w, y + h, rad, s.C_PANEL);
                float ty = text(c, rows(q.title, w - 2 * in, 24 * U, h2), W / 2, y + in, 24 * U, 28 * U, s.C_TEXT, h2, Paint.Align.CENTER);
                ty = text(c, rows(q.body, w - 2 * in, 14 * U, b1), W / 2, ty + 12 * U, 14 * U, 20 * U, s.C_SUB, b1, Paint.Align.CENTER) + 30 * U;
                RectF o = new RectF(x + in, ty, W / 2 - 6 * U, ty + 40 * U);
                s.button(c, Shell.P_MAIN, "su:other", o, s.roundButtons() ? 20 * U : 4 * U, s.C_CARD, s.C_HOVER, next);
                s.txt(c, q.other, o.centerX(), o.centerY() + 5 * U, 14 * U, s.C_TEXT, h2, Paint.Align.CENTER, 0);
                questButton(c, new RectF(W / 2 + 6 * U, ty, x + w - in, ty + 40 * U), q.next, true, () -> { s.snd.play(Sounds.SELECT); s.stOpen("wifi_panel"); });
                return;
            }
            case UPDATE: {
                // 939 x 596 with the film in the upper part, made a little smaller to fit the window
                float z = H / (596 * U), w = 939 * U * z, x = (W - w) / 2, vh = H - (20 + 28 + 26) * U * z, vw = Math.min(w, vh * 16 / 9);
                s.rrect(c, x, 0, x + w, H, s.roundButtons() ? 16 * U : 8 * U, s.C_PANEL);
                RectF v = new RectF((W - vw) / 2, 0, (W + vw) / 2, vh);
                Paint hole = new Paint();
                hole.setXfermode(new android.graphics.PorterDuffXfermode(android.graphics.PorterDuff.Mode.CLEAR));
                if (mine && s.gpuVideo.visible()) c.drawRect(v, hole);
                clip(c, file, v, true);
                text(c, rows(q.title, w - 40 * U, 24 * U * z, h2), W / 2, vh + 20 * U * z, 24 * U * z, 28 * U * z, s.C_TEXT, h2, Paint.Align.CENTER);
                return;
            }
            case SAFETY: {
                boolean ack = ended || readyStep == step && readyAt >= 0;
                float a = shownFor(ack);
                if (!ack) {
                    clip(c, file, film, false);
                    drawCaption(c, s.gpuVideo.positionMs / 1000f);
                    if (s.prefs.getBoolean("setup_again", false)) {       // seen before: may be skipped
                        RectF r = new RectF(FILM_W * .7f, FILM_H - 104 * U, FILM_W - 64 * U, FILM_H - 64 * U);
                        s.button(c, Shell.P_MAIN, "su:skip", r, s.roundButtons() ? 20 * U : 4 * U, 0x33FFFFFF, 0x55FFFFFF, () -> { s.snd.play(Sounds.SELECT); shownFor(true); });
                        s.txt(c, "Skip", r.centerX(), r.centerY() + 5 * U, 14 * U, 0xFFFFFFFF, h2, Paint.Align.CENTER, 0);
                    }
                    return;
                }
                boolean first = s.menuVer == 2;         // the film of the first Quest stays on its last picture
                if (a >= 1 && !first) clip(c, null, null, false); else clip(c, file, film, false);
                int k = c.saveLayerAlpha(0, 0, W, H, Math.round(a * 255));
                if (first) {
                    words(c, "Safety", new String[]{"Your health and safety are important in VR. By tapping Acknowledge, you understand the Oculus health and safety warnings in the video and in online resources, and you agree to show them to other people using your device.",
                            "You can find this video again in your Oculus settings. Read the complete health and safety warnings at oculus.com/warnings."}, q.next, 340, a > .9f, next);
                    c.restoreToCount(k);
                    return;
                }
                Bitmap b = pic("health_and_safety_ack.png");
                if (b != null) c.drawBitmap(b, null, film, new Paint(Paint.FILTER_BITMAP_FLAG)); else s.rrect(c, 0, 0, FILM_W, FILM_H, 0, 0xFF111111);
                words(c, "Quest Safety", new String[]{"Your health and safety are important in VR. By tapping Acknowledge, you understand the Quest health and safety warnings in the video and in online resources, and you agree to show them to other people using your device.",
                        "You can find this video again in your Quest settings. Read the complete health and safety warnings at oculus.com/warnings."}, q.next, 280, a > .9f, next);
                c.restoreToCount(k);
                return;
            }
            case BOUNDARY:
            case WORDS:
            case BUTTON: {
                boolean bound = q.kind == BOUNDARY, once = bound && s.menuVer != 2;
                clip(c, file, film, !once);
                float a = shownFor(once ? ended && s.gpuVideo.completedAtMs > 0 && android.os.SystemClock.uptimeMillis() - s.gpuVideo.completedAtMs > 500 : el > .5 && (mine && s.gpuVideo.visible() || dead));
                if (a <= 0) return;
                int k = c.saveLayerAlpha(0, 0, W, H, Math.round(a * 255));
                words(c, q.title, new String[]{q.body}, q.kind == BUTTON ? null : q.next, s.menuVer == 2 ? 244 : 280, a > .9f, bound ? () -> { s.snd.play(Sounds.SELECT); s.drawBoundary(() -> turn(step + 1)); } : next);
                c.restoreToCount(k);
                return;
            }
            case ONCE:
                clip(c, file, film, false);
                return;
            case LINES:
                drawLines(c, W, H, q.from == 0);
                return;
            case LANGS:
            case OVERVIEW:
            case NOTE:
                clip(c, null, null, false);
                drawPanel2020(c, q, W, H, next);
                return;
            case CARDS:
                drawCards(c, W, H);
                return;
            default:
                draw2019(c, q, W, H, next);
        }
    }

    /** Words at the right side of a film, over a shadow. */
    private void words(Canvas c, String title, String[] paras, String button, float width, boolean on, Runnable go) {
        RectF film = new RectF(0, 0, FILM_W, FILM_H);
        if (s.menuVer == 2) shade(c, film, FILM_W * .15f, 0, FILM_W, 0, 0x00111111, 0xFF111111);
        else shade(c, film, FILM_W * .25f, 0, FILM_W * .87f, 0, 0x00111111, 0xFF111111);
        float w = width * U, x = FILM_W - 32 * U - w;
        Typeface h2 = s.tfMedium, b1 = s.tfRegular;
        java.util.ArrayList<String> tl = rows(title, w, 24 * U, h2), bl = new java.util.ArrayList<>();
        for (String p : paras) { if (!bl.isEmpty()) bl.add(""); bl.addAll(rows(p, w, 14 * U, b1)); }
        float h = tl.size() * 28 * U + 12 * U + bl.size() * 20 * U + (button != null ? 72 * U : 100 * U), y = (FILM_H - h) / 2;
        y = text(c, tl, x, y, 24 * U, 28 * U, 0xFFFFFFFF, h2, Paint.Align.LEFT) + 12 * U;
        y = text(c, bl, x, y, 14 * U, 20 * U, 0x99FFFFFF, b1, Paint.Align.LEFT);
        if (button != null) { questButton(c, new RectF(x, y + 32 * U, x + w, y + 72 * U), button, on, go); return; }
        // "press the button": its sign and words; a click does the same where that button belongs to the system
        RectF r = new RectF(x - 6 * U, y + 8 * U, x + w, y + 44 * U);
        s.button(c, Shell.P_MAIN, "su:next", r, 6 * U, 0, 0x22FFFFFF, on ? go : null);
        Bitmap b = pic("oculus_button.png");
        if (b != null) c.drawBitmap(b, null, new RectF(x, y + 12 * U, x + 28 * U, y + 40 * U), new Paint(Paint.FILTER_BITMAP_FLAG));
        s.txt(c, steps[step].next, x + 36 * U, y + 31 * U, 14 * U, 0xFFFFFFFF, h2, Paint.Align.LEFT, w - 36 * U);
    }

    private static final Object[][] CAPTIONS = {{"Oculus Quest Safety", 1f, 9f}, {"Clear a Safe Play Area", 9f, 22f}, {"Set a Guardian Boundary", 22f, 34f}, {"Designed for Ages 13 and Up", 34f, 39f}, {"Choose Appropriate Content", 39f, 52f}};

    /** The film of the Quest 2 and later has its own list; the one above belongs to the older film of the Quest 1. */
    private static final Object[][] CAPTIONS2 = {{"Review safety guide and online resources", 1f, 5f}, {"Designed for ages 13 and up", 6f, 9f}, {"Choose safe surroundings and clear your play area", 12f, 16f}, {"Use only indoors", 17f, 21f}, {"Set a Guardian boundary", 22f, 26f}, {"Choose appropriate content", 28f, 33f}};

    private void drawCaption(Canvas c, float sec) {
        for (Object[] p : s.menuVer == 2 ? CAPTIONS : CAPTIONS2) {
            float from = (Float) p[1], to = (Float) p[2];
            if (sec < from || sec >= to) continue;
            float a = Math.max(0, Math.min(1, Math.min((sec - from) / .3f, (to - sec) / .3f)));
            shade(c, new RectF(0, FILM_H * .7f, FILM_W, FILM_H), 0, FILM_H * .7f, 0, FILM_H, 0, Color.argb(Math.round(a * 230), 0, 0, 0));
            text(c, rows(s.menuVer == 1 ? ((String) p[0]).replace("Guardian ", "") : (String) p[0], FILM_W * .7f - 128 * U, 24 * U, s.tfMedium), 64 * U, FILM_H - 92 * U, 24 * U, 28 * U, Color.argb(Math.round(a * 255), 255, 255, 255), s.tfMedium, Paint.Align.LEFT);
        }
    }

    // ---- the first Quest's setup in 2020 (v17): the numbers of its ShellHome program, in dp

    private static final float HOME_INTRO = 13.7f;      // that file is 14.0 s long
    private static final String[] CARD_FILMS = {"headset_update.mp4", "twilight_upsell.mp4", "clear_space.mp4", "charge.mp4"};
    private static final String[][] CARD_WORDS = {
            {"Your Headset is Updating", "It will restart and play a sound when the update is complete."},
            {"Download the Oculus App", "Discover games and experiences to try with friends."},
            {"Clear a Play Area", "Some experiences require a 2 x 2 meter space."},
            {"You Can Remove Your Headset", "The update may take a few minutes. Keep the headset plugged in and charging."}};
    private int card, cardWas;
    private double cardAt = -9;

    private void cardTurn(int by) {
        int to = card + by;
        if (to < 0) return;
        if (to >= CARD_FILMS.length) {
            if (s.updateBusy() && s.t - stepAt < 90) return;
            ring("setup/v17/sfx_notif_updateComplete.ogg");
            turn(step + 1);
            return;
        }
        cardWas = card;
        card = to;
        cardAt = s.t;
        s.markDirty(Shell.P_MAIN);
    }

    /** cubic-bezier(.215, .61, .355, 1), the curve of all its movements. */
    private static float ease(float x) {
        if (x <= 0) return 0; if (x >= 1) return 1;
        float lo = 0, hi = 1, t = x;
        for (int i = 0; i < 14; i++) {
            t = (lo + hi) / 2;
            float bx = 3 * (1 - t) * (1 - t) * t * .215f + 3 * (1 - t) * t * t * .355f + t * t * t;
            if (bx < x) lo = t; else hi = t;
        }
        return 3 * (1 - t) * (1 - t) * t * .61f + 3 * (1 - t) * t * t + t * t * t;
    }

    /** While the update runs: one film after the other, the next one comes from the right. */
    private void drawCards(Canvas c, float W, float H) {
        float w = 794 * U, h = 528 * U, x = (W - w) / 2, y = (H - h) / 2, cx = W / 2;
        double go = (s.t - cardAt) / .5;
        boolean moving = go < 1;
        s.rrect(c, x, y, x + w, y + h, 8 * U, s.C_PANEL);

        // the head: a turning ring and how far it is
        float ty = y + 20 * U + 7 * U, tx = x + 32 * U;
        Paint p = new Paint(Paint.ANTI_ALIAS_FLAG);
        p.setStyle(Paint.Style.STROKE); p.setStrokeWidth(3 * U); p.setStrokeCap(Paint.Cap.ROUND); p.setColor(s.C_BLUE);
        c.drawArc(new RectF(tx + 2 * U, ty + 2 * U, tx + 22 * U, ty + 22 * U), (float) (s.t * 300 % 360), 260, false, p);
        float part = s.gpuVideo.durationMs > 0 ? Math.min(1f, s.gpuVideo.positionMs / (float) s.gpuVideo.durationMs) : 0;
        s.txt(c, "Updating headset\u2026 (" + Math.min(99, Math.round((card + part) * 25)) + "%)", tx + 36 * U, ty + 17 * U, 14 * U, s.C_TEXT, s.tfMedium, Paint.Align.LEFT, 0);

        RectF box = new RectF(cx - 365 * U, ty + 44 * U, cx + 365 * U, ty + 460 * U);
        c.save();
        c.clipRect(box);
        String file = "setup/v17/" + CARD_FILMS[card];
        boolean live = !moving && s.gpuVideo.isCurrent(file) && s.gpuVideo.visible();
        float at = moving ? cardWas + (card - cardWas) * ease((float) go) : card;
        for (int i = 0; i < CARD_FILMS.length; i++) {
            float off = (i - at) * 676 * U, big = Math.max(0, 1 - Math.abs(i - at)), iw = (660 + 70 * big) * U, ih = (377 + 39 * big) * U;
            if (Math.abs(off) > 720 * U || i == card && live) continue;
            Bitmap b = pic("v17/ota_" + CARD_FILMS[i].replace(".mp4", "_743x418.png"));
            if (b == null) continue;
            Paint bp = new Paint(Paint.FILTER_BITMAP_FLAG);
            bp.setAlpha(Math.round(255 * (.4f + .6f * big)));
            c.drawBitmap(b, null, new RectF(cx + off - iw / 2, box.centerY() - ih / 2, cx + off + iw / 2, box.centerY() + ih / 2), bp);
        }
        if (!moving) {
            clip(c, file, box, true);
            if (live) {
                Paint hole = new Paint();
                hole.setXfermode(new android.graphics.PorterDuffXfermode(android.graphics.PorterDuff.Mode.CLEAR));
                c.drawRect(box, hole);
            }
            float th = 24 * U + 28 * U + 4 * U + 20 * U + 24 * U, top = box.bottom - 10 * U - th;
            s.rrect(c, box.left, top, box.right, top + th, 0, 0x99111111);
            s.txt(c, CARD_WORDS[card][0], cx, top + 24 * U + 22 * U, 24 * U, 0xFFFFFFFF, s.tfMedium, Paint.Align.CENTER, 0);
            s.txt(c, CARD_WORDS[card][1], cx, top + 24 * U + 46 * U, 14 * U, 0xFFFFFFFF, s.tfRegular, Paint.Align.CENTER, 0);
        } else clip(c, null, null, false);
        c.restore();
        for (int side = -1; side <= 1; side += 2) {
            if (moving || side < 0 && card == 0) continue;
            RectF r = side < 0 ? new RectF(box.left, box.top + 192 * U, box.left + 32 * U, box.top + 224 * U) : new RectF(box.right - 32 * U, box.top + 192 * U, box.right, box.top + 224 * U);
            final int by = side;
            s.button(c, Shell.P_MAIN, side < 0 ? "su:left" : "su:right", r, 0, 0x99111111, 0xCC333333, () -> { s.snd.play(Sounds.SELECT); cardTurn(by); });
            chevron(c, r.centerX(), r.centerY(), 5 * U, side);
        }
        for (int i = 0; i < CARD_FILMS.length; i++) {
            float dx = cx + (i - 1.5f) * 12 * U, dy = box.bottom + 20 * U;
            s.rrect(c, dx - 4 * U, dy - 4 * U, dx + 4 * U, dy + 4 * U, 4 * U, i == card ? s.C_BLUE : s.C_CARD);
        }
    }

    private void chevron(Canvas c, float x, float y, float r, int side) {
        Paint p = new Paint(Paint.ANTI_ALIAS_FLAG);
        p.setColor(0xFFFFFFFF); p.setStyle(Paint.Style.STROKE); p.setStrokeWidth(2 * U); p.setStrokeCap(Paint.Cap.ROUND); p.setStrokeJoin(Paint.Join.ROUND);
        android.graphics.Path h = new android.graphics.Path();
        h.moveTo(x - side * r * .5f, y - r); h.lineTo(x + side * r * .5f, y); h.lineTo(x - side * r * .5f, y + r);
        c.drawPath(h, p);
    }

    private static final String[] LANGUAGES = {"English", "\u010ce\u0161tina", "Dansk", "Deutsch", "\u0395\u03bb\u03bb\u03b7\u03bd\u03b9\u03ba\u03ac", "English (UK)", "Espa\u00f1ol", "Suomi", "Fran\u00e7ais", "Italiano", "\u65e5\u672c\u8a9e", "\ud55c\uad6d\uc5b4",
            "Norsk", "Nederlands", "Polski", "Portugu\u00eas (Brasil)", "Portugu\u00eas (Portugal)", "Rom\u00e2n\u0103", "\u0420\u0443\u0441\u0441\u043a\u0438\u0439", "Svenska", "T\u00fcrk\u00e7e", "Ti\u1ebfng Vi\u1ec7t", "\u4e2d\u6587(\u9999\u6e2f)", "\u4e2d\u6587(\u53f0\u7063)"};

    private void drawPanel2020(Canvas c, Step q, float W, float H, Runnable next) {
        float a = shownFor(true);
        int k = c.saveLayerAlpha(0, 0, W, H, Math.round(a * 255));
        Typeface b1 = s.tfRegular, h2 = s.tfMedium;
        float in = 24 * U;
        if (q.kind == LANGS) {
            float w = 264 * U + 2 * in, h = in + 218 * U + 20 * U + 40 * U + in, x = (W - w) / 2, y = (H - h) / 2;
            s.rrect(c, x, y, x + w, y + h, 8 * U, s.C_PANEL);
            RectF l = new RectF(x + in, y + in, x + w - in, y + in + 218 * U);
            s.rrect(c, l.left, l.top, l.right, l.bottom, 4 * U, s.C_CARD);
            c.save();
            c.clipRect(l);
            // Metulas only speaks English for now; the others are there but can't be chosen
            for (int i = 0; i < 7; i++) {
                float ry = l.top + i * 32 * U;
                if (i == 0) s.rrect(c, l.left, ry, l.right, ry + 32 * U, 4 * U, s.C_BLUE);
                s.txt(c, LANGUAGES[i], l.left + 16 * U, ry + 21 * U, 14 * U, i == 0 ? 0xFFFFFFFF : 0x55FFFFFF, b1, Paint.Align.LEFT, 0);
            }
            c.restore();
            questButton(c, new RectF(l.left, l.bottom + 20 * U, l.right, l.bottom + 60 * U), null, a > .9f, next);
        } else if (q.kind == OVERVIEW) {
            float cw = 280 * U, w = cw + 2 * 32 * U, h = 24 * U + 28 * U + 20 * U + 36 * U + 8 * U + 20 * U + 20 * U + 20 * U + 20 * U + 40 * U + 32 * U, x = (W - w) / 2, y = (H - h) / 2;
            s.rrect(c, x, y, x + w, y + h, 8 * U, s.C_PANEL);
            float ty = y + 24 * U;
            s.txt(c, q.title, W / 2, ty + 22 * U, 24 * U, s.C_TEXT, h2, Paint.Align.CENTER, 0);
            ty += 48 * U;
            String[] n = {"Wi-Fi", "Account"};
            for (int i = 0; i < 2; i++) {
                float ix = W / 2 + (i * 2 - 1) * 50 * U;
                s.rrect(c, ix - 18 * U, ty, ix + 18 * U, ty + 36 * U, 18 * U, s.C_CARD);
                if (i == 0) s.drawIcon(c, "wifi_on_filled_24", ix, ty + 18 * U, 24 * U, s.C_TEXT); else s.drawIcon(c, "profile_filled_48", ix, ty + 18 * U, 24 * U, s.C_TEXT);
                s.txt(c, n[i], ix, ty + 58 * U, 14 * U, s.C_TEXT, b1, Paint.Align.CENTER, 0);
            }
            ty += 64 * U + 20 * U;
            s.txt(c, q.body, W / 2, ty + 15 * U, 14 * U, s.C_SUB, b1, Paint.Align.CENTER, 0);
            questButton(c, new RectF((W - cw) / 2, ty + 40 * U, (W + cw) / 2, ty + 80 * U), q.next, a > .9f, next);
        } else {
            java.util.ArrayList<String> bl = rows(q.body, 336 * U, 14 * U, b1);
            float w = 400 * U, bw = q.room == HOME ? 240 * U : 336 * U, h = 32 * U + 28 * U + 20 * U + bl.size() * 20 * U + 20 * U + 40 * U + 32 * U, x = (W - w) / 2, y = (H - h) / 2;
            s.rrect(c, x, y, x + w, y + h, 8 * U, s.C_PANEL);
            s.txt(c, q.title, W / 2, y + 32 * U + 22 * U, 24 * U, s.C_TEXT, h2, Paint.Align.CENTER, 0);
            float ty = text(c, bl, W / 2, y + 80 * U, 14 * U, 20 * U, s.C_SUB, b1, Paint.Align.CENTER);
            questButton(c, new RectF((W - bw) / 2, ty + 20 * U, (W + bw) / 2, ty + 60 * U), q.next, a > .9f, next);
        }
        c.restoreToCount(k);
    }

    /** The lens test (ipd_adjust_dialog): thin lines that are only sharp when the headset sits right. The headset's volume button went on; here it's the trigger. */
    private void drawLines(Canvas c, float W, float H, boolean level) {
        clip(c, null, null, false);
        int k = c.saveLayerAlpha(0, 0, W, H, Math.round(shownFor(true) * 255));
        float cx = W / 2, cy = H / 2, top = cy - 87 * U;
        Typeface tf = s.tfRegular;
        s.button(c, Shell.P_MAIN, "su:next", new RectF(0, 0, W, H), 0, 0, 0, null);
        java.util.ArrayList<String> l = rows(level ? "Move the headset up and down until the horizontal lines are clear and level." : "Move the slider left or right until the vertical lines are clear.", 500 * U, 20 * U, tf);
        text(c, l, cx, top - 20 * U - l.size() * 24 * U, 20 * U, 24 * U, 0xFFDDDDDD, tf, Paint.Align.CENTER);
        put(c, "v1/img_ipd_headset.png", cx, top + 81 * U, 267 * U, 0);
        put(c, level ? "v1/img_ipd_horizontal.png" : "v1/img_ipd_vertical.png", cx + U, cy + U, level ? 193 * U : 19 * U, 0);
        float below = cy + 87 * U;
        if (level) {
            put(c, "v1/img_ipd_arrow_up.png", cx + 75 * U, below + 44 * U, 29 * U, 0);
            s.txt(c, "Continue", cx + 75 * U, below + 77 * U, 20 * U, 0xFFDDDDDD, tf, Paint.Align.CENTER, 0);
        } else {
            put(c, "v1/img_ipd_arrow_left_right.png", cx - 75 * U, below + 44.5f * U, 77 * U, 0);
            s.txt(c, "Adjust", cx - 75 * U, below + 76 * U, 20 * U, 0xFFDDDDDD, tf, Paint.Align.CENTER, 0);
        }
        c.restoreToCount(k);
    }

    /** A picture around a point, w wide; tint 0 leaves its colours. */
    private void put(Canvas c, String name, float cx, float cy, float w, int tint) {
        Bitmap b = pic(name);
        if (b == null) return;
        float h = w * b.getHeight() / b.getWidth();
        Paint p = new Paint(Paint.FILTER_BITMAP_FLAG);
        if (tint != 0) p.setColorFilter(new android.graphics.PorterDuffColorFilter(tint, android.graphics.PorterDuff.Mode.SRC_IN));
        c.drawBitmap(b, null, new RectF(cx - w / 2, cy - h / 2, cx + w / 2, cy + h / 2), p);
    }

    // ---- the setup of 2019 (v1): windows of VrShell in a black room, sizes from its layout files

    private void button2019(Canvas c, String id, RectF r, String label, float size, float rad, boolean on, Runnable go) {
        s.button(c, Shell.P_MAIN, id, r, rad, 0xFF005BB7, 0xFF0880FA, on ? go : null);
        s.txt(c, label, r.centerX(), r.centerY() + size * .36f, size, 0xFFEEEEEE, s.tfRegular, Paint.Align.CENTER, r.width() - 8 * U);
    }

    private void draw2019(Canvas c, Step q, float W, float H, Runnable next) {
        double el = s.t - stepAt;
        if (q.kind == SQUARE) {
            float side = Math.min(H, 640 * U);
            clip(c, "setup/" + q.clip, new RectF((W - side) / 2, (H - side) / 2, (W + side) / 2, (H + side) / 2), false);
            return;
        }
        clip(c, null, null, false);
        float a = shownFor(true);
        boolean on = a > .9f;
        int k = c.saveLayerAlpha(0, 0, W, H, Math.round(a * 255));
        Typeface reg = s.tfRegular, bold = Typeface.create("sans-serif", Typeface.BOLD);
        final int BG = 0xFF111111;
        switch (q.kind) {
            case GRID: {
                float w = 704 * U, h = 584 * U, x = (W - w) / 2, y = (H - h) / 2;
                s.rrect(c, x, y, x + w, y + h, 0, BG);
                for (int i = 0; i < LANGUAGES.length; i++) {
                    float bx = x + 44 * U + (i % 3) * 208 * U, by = y + 44 * U + (i / 3) * 56 * U;
                    RectF r = new RectF(bx, by, bx + 200 * U, by + 48 * U);
                    if (i == 0) s.button(c, Shell.P_MAIN, "su:en", r, 4 * U, 0xFF222222, 0xFF999999, () -> s.snd.play(Sounds.SELECT));
                    else s.rrect(c, r.left, r.top, r.right, r.bottom, 4 * U, 0xFF333333);
                    if (i == 0) s.outline(c, r, 4 * U, 0xFF0880FA, 1.5f * U);
                    s.txt(c, LANGUAGES[i], r.centerX(), r.centerY() + 6.5f * U, 18 * U, i == 0 ? 0xFFFFFFFF : 0x66FFFFFF, reg, Paint.Align.CENTER, 0);
                }
                button2019(c, "su:next", new RectF(x + 44 * U, y + 492 * U, x + w - 44 * U, y + 540 * U), q.next, 18 * U, 4 * U, on, next);
                break;
            }
            case PHONE: {
                float w = 856 * U, h = 383 * U, x = (W - w) / 2, y = (H - h) / 2, tx = x + 306 * U + 275 * U;
                s.rrect(c, x, y, x + w, y + h, 10 * U, BG);
                put(c, "v1/img_ota_blocking_phone_screenshot.png", x + 153 * U, y + 40 * U + 171.5f * U, 306 * U, 0);
                float by = y + h / 2 - 66 * U;
                s.txt(c, q.title, tx, by + 24 * U, 28 * U, 0xFFFFFFFF, reg, Paint.Align.CENTER, 0);
                put(c, "v1/img_ota_appstore_en.png", tx - 77.5f * U, by + 72 * U, 145 * U, 0);
                put(c, "v1/img_ota_googleplay_en.png", tx + 77.5f * U, by + 72 * U, 145 * U, 0);
                s.txt(c, q.body, tx, by + 124 * U, 14 * U, 0xFFFFFFFF, reg, Paint.Align.CENTER, 0);
                int code = s.prefs.getInt("v1_code", 0);
                if (code == 0) { code = 10000 + new java.util.Random().nextInt(90000); s.prefs.edit().putInt("v1_code", code).apply(); }
                String t = String.valueOf(code);
                float cw = s.measure(t, 28 * U, bold), cx = x + w - 40 * U;
                s.txt(c, t, cx, y + h - 22 * U, 28 * U, 0xFFFFFFFF, bold, Paint.Align.RIGHT, 0);
                put(c, "v1/ic_system_dialog_pair_headset_icon.png", cx - cw - 26 * U, y + h - 32 * U, 28 * U, 0);
                break;
            }
            case PROGRESS: {
                float w = 600 * U, h = (36 + 34 + 20 + 24 + 48 + 10 + 12 + 22 + 28) * U, x = (W - w) / 2, y = (H - h) / 2 + 18 * U;
                s.rrect(c, x, y, x + w, y + h, 10 * U, BG);
                s.rrect(c, W / 2 - 36 * U, y - 36 * U, W / 2 + 36 * U, y + 36 * U, 36 * U, 0xFFDDDDDD);
                s.rrect(c, W / 2 - 34 * U, y - 34 * U, W / 2 + 34 * U, y + 34 * U, 34 * U, BG);
                put(c, "v1/ic_system_dialog_pair_headset_icon.png", W / 2, y, 42 * U, 0);
                float ty = y + 36 * U;
                s.txt(c, q.title, W / 2, ty + 28 * U, 28 * U, 0xFFDDDDDD, bold, Paint.Align.CENTER, 0);
                ty += 34 * U + 20 * U;
                s.txt(c, q.body, W / 2, ty + 18 * U, 20 * U, 0xFFDDDDDD, reg, Paint.Align.CENTER, 0);
                ty += 24 * U + 48 * U;
                float f = (float) Math.max(0, Math.min(1, el / 8.5));
                s.rrect(c, W / 2 - 166 * U, ty, W / 2 + 166 * U, ty + 10 * U, 5 * U, 0xFF444444);
                if (f > .03f) s.rrect(c, W / 2 - 166 * U, ty, W / 2 - 166 * U + 332 * U * f, ty + 10 * U, 5 * U, 0xFF0880FA);
                s.txt(c, "Downloading\u2026", W / 2, ty + 38 * U, 18 * U, 0xFFDDDDDD, reg, Paint.Align.CENTER, 0);
                break;
            }
            case HEALTH: {
                float w = 640 * U, h = 360 * U, x = (W - w) / 2, y = (H - h) / 2, tx = x + 126 * U;
                s.rrect(c, x, y, x + w, y + h, 0, BG);
                put(c, "v1/ic_warning_sign.png", x + 60 * U, y + 81 * U, 72 * U, 0);
                s.txt(c, q.title, tx, y + 36 * U + 23 * U, 24 * U, 0xFFFFFFFF, reg, Paint.Align.LEFT, 0);
                text(c, rows(q.body, w - 166 * U, 14 * U, reg), tx, y + 84 * U, 14 * U, 17 * U, 0xFFFFFFFF, reg, Paint.Align.LEFT);
                float bw = s.measure(q.next, 14 * U, reg) + 32 * U;
                button2019(c, "su:next", new RectF(x + w - 40 * U - bw, y + h - 66 * U, x + w - 40 * U, y + h - 30 * U), q.next, 14 * U, 4 * U, on, next);
                break;
            }
            case GUARD: {
                float w = 355 * U, in = 25 * U;
                java.util.ArrayList<String> tl = rows(q.title, w - 2 * in - 48 * U, 20 * U, bold), bl = rows(q.body, w - 20 * U, 15 * U, reg);
                float h = 15 * U + tl.size() * 24 * U + 12 * U + 5 * U + bl.size() * 18 * U + 15 * U + 28 * U + 20 * U, x = (W - w) / 2, y = (H - h) / 2 + 40 * U;
                put(c, "v1/guardian_setup_logo.png", W / 2, y - 85 * U, 228 * U, 0);
                s.rrect(c, x, y, x + w, y + h, 3 * U, BG);
                if (q.from == 0) backArrow(c, x + in, y + 21 * U, 0xFFDDDDDD);
                float ty = text(c, tl, W / 2, y + 15 * U, 20 * U, 24 * U, 0xFFDDDDDD, bold, Paint.Align.CENTER) + 17 * U;
                ty = text(c, bl, W / 2, ty, 15 * U, 18 * U, 0xFFDDDDDD, reg, Paint.Align.CENTER) + 15 * U;
                button2019(c, "su:next", new RectF(x + 50 * U, ty, x + w - 50 * U, ty + 28 * U), q.next, 15 * U, 4 * U, on, q.from == 0 ? () -> { s.snd.play(Sounds.SELECT); s.drawBoundary(() -> turn(step + 1)); } : next);
                break;
            }
        }
        c.restoreToCount(k);
    }

    // ---- the Rift's own setup

    // Pages, words, sizes and colours are the ones of the Oculus PC app, whose window was 1024 x 768 (rem = 1.25 % of its width).

    private static final float Z = 1.5f, RW = 1024 * Z, RH = 768 * Z, REM = 12.8f * Z;
    private static final int LEFT = 1, BOTTOM = 2, CENTER = 3, TOP = 4, TWO = 5, FILM = 6, DIM = 16;    // where the words stand; DIM: the picture at half strength

    private static Step page(int look, String title, String body, String media, String next, String other) { return new Step(CLIP, title, body, media, next, other).in(look); }

    private static Step[] rift() {
        return new Step[]{
                page(LEFT, "Get to Know Your Rift", "Please remove the protective films.\nDo not expose lenses to direct sunlight.\nUse the provided lens cloth to clean lenses. Lens cleaners that contain alcohol or other strong solvents may damage your lenses. Lenses are fragile.\nPlease handle your headset with care and do not drop it.", "headset.png", "Next", null),
                page(TWO, "Set Up Your Oculus Sensors", "Your sensors work with your headset and Touch controllers to track your movement in VR. To get started, remove the protective film on the sensor lenses.", "sensor.png", "Next", null),
                page(BOTTOM, "Stand Up and Place Your Sensors", "1. Place your sensors 1\u20132 meters apart from each other.\n2. Rotate and tilt your sensors so the glossy side is pointing into your play area.", "place_sensors.png", "Next", null),
                page(TWO, "Welcome to Oculus Touch", "Let\u2019s get your Touch controllers set up now.", "touch_intro.png", "Next", null),
                page(CENTER, "Set Up Your Touch Controllers", "Press and slide down on the Touch handle to remove the battery door. Put one AA battery into each controller.", "touch_setup.png", "Next", null),
                page(TOP, "About Your Touch Controllers", "Your Touch controllers let you use your hands to interact in VR.", "about_touch.webm", "Next", null),
                page(CENTER, "Personalize Your Rift", "We designed Rift for comfort and performance. We\u2019ll show you how to get the most comfortable fit and calibrate your headset for the best VR experience.", "personalize.png", "Next", null),
                page(LEFT | DIM, "Customize Your Fit", "1. Loosen the side tabs half way and top tab all the way. Then angle the headphones out.\n2. Put on the headset from back to front.\nNote the springs in the headset. These should make it easy to put on and take off your headset once it fits.", "fit.webm", "Next", null),
                page(BOTTOM, "Find the Lens Slider", "Look for the lens slider on the bottom of your headset. By pushing in and sliding the lens slider, you can adjust the distance between the lenses in your headset. This improves the clarity in VR.", "lens.webm", "Next", null),
                page(BOTTOM | DIM, "Clear Your Space", "Move your chair and anything else that you might hit, bump into, or trip over. Make sure you have a minimum space of 1 meter by 1 meter to move around in while using your Rift. More is better.", "clear_space.webm", "Next", null),
                page(LEFT, "Rift and Touch Safety", "Let\u2019s walk through some different ways to stay safe and get the best experience with your new Rift and Touch.\nIf you share this device with your friends, you can find this video again by going to: Settings > General > Rift and Touch Safety\nAccess the latest safety information at oculus.com/warnings.", "headset.png", "Play Video", null),
                page(FILM, "Health and Safety", null, "safety_film.webm", "Next", "Skip"),
                new Step(BOUNDARY, "Set Up Guardian", "Guardian lets you create boundaries in VR that appear when you get too close to the edge of your play area.\nFor more information about the use and limitations of Guardian, go to www.oculus.com/warnings", "guardian.webm", "Next", "Skip").in(CENTER | DIM),
                new Step(DONE, "Your View Is Set!", "Put on your headset to see your default forward view and the area your sensor can track.", null, "Continue", null).in(CENTER)};
    }

    private Bitmap riftPic(String n) {
        Bitmap b = pics.get("rift/" + n);
        if (b == null && !pics.containsKey("rift/" + n)) {
            try { byte[] d = AssetVault.readAsset(s.act, "setup/rift/" + n); b = android.graphics.BitmapFactory.decodeByteArray(d, 0, d.length); } catch (Throwable ignored) { }
            pics.put("rift/" + n, b);
        }
        return b;
    }

    private float height(String[] paras, float w, float size, float line, float gap, Typeface tf) {
        float h = 0;
        for (String p : paras) h += rows(p, w, size, tf).size() * line + gap;
        return h;
    }

    private float paras(Canvas c, String[] paras, float x, float y, float w, float size, float line, float gap, int color, Typeface tf, Paint.Align al) {
        for (String p : paras) y = text(c, rows(p, w, size, tf), x, y, size, line, color, tf, al) + gap;
        return y;
    }

    private void drawStep(Canvas c, float W, float H) {
        s.loadRiftFonts();
        Step q = steps[step];
        double el = s.t - stepAt;
        int look = q.room & 15;
        boolean dim = (q.room & DIM) != 0, film = q.clip != null && q.clip.endsWith(".webm");
        Typeface bold = s.tfRiftBold != null ? s.tfRiftBold : s.tfMedium, reg = s.tfRiftReg != null ? s.tfRiftReg : s.tfRegular;
        String file = film ? "setup/rift/" + q.clip : null;
        boolean mine = film && s.gpuVideo.isCurrent(file), over = mine && (s.gpuVideo.completed || s.gpuVideo.failed);
        s.rrect(c, 0, 0, W, H, 8 * Z, 0xFF1C1E20);
        Paint g = new Paint(Paint.ANTI_ALIAS_FLAG);
        g.setShader(new android.graphics.LinearGradient(0, 0, 0, H, 0xFF323436, 0x00323436, android.graphics.Shader.TileMode.CLAMP));
        c.drawRoundRect(new RectF(0, 0, W, H), 8 * Z, 8 * Z, g);

        // the picture or film behind the words
        RectF v = look == FILM ? new RectF(192 * Z, 218 * Z, 832 * Z, 578 * Z) : new RectF(0, 0, W, H);
        if (film) {
            float ar = mine && s.gpuVideo.width > 0 ? s.gpuVideo.width / (float) s.gpuVideo.height : v.width() / v.height();
            RectF f = new RectF(v);
            if (ar > v.width() / v.height()) { float h = v.width() / ar; f.top = v.centerY() - h / 2; f.bottom = f.top + h; } else { float w = v.height() * ar; f.left = v.centerX() - w / 2; f.right = f.left + w; }
            clip(c, file, f, look != FILM && look != TOP && !q.title.startsWith("Customize"));
            if (mine && s.gpuVideo.visible()) {
                Paint hole = new Paint();
                hole.setXfermode(new android.graphics.PorterDuffXfermode(android.graphics.PorterDuff.Mode.CLEAR));
                c.drawRect(f, hole);
                if (dim) s.rrect(c, f.left, f.top, f.right, f.bottom, 0, 0x801C1E20);
            }
        } else {
            clip(c, null, null, false);
            Bitmap b = q.clip == null ? null : riftPic(q.clip);
            Paint bp = new Paint(Paint.FILTER_BITMAP_FLAG);
            if (b != null && (look == LEFT || look == BOTTOM)) c.drawBitmap(b, null, v, bp);
            else if (b != null && look == TWO) { float x = 512 * Z + 23.6f * Z, w = 386 * Z, h = w * b.getHeight() / b.getWidth(); c.drawBitmap(b, null, new RectF(x, (H - h) / 2, x + w, (H + h) / 2), bp); }
        }

        // the lines at the top: one for every page
        float tw = 576 * Z, tx = (W - tw) / 2, lw = tw / steps.length;
        for (int i = 0; i < steps.length; i++) s.rrect(c, tx + i * lw + 6 * Z, 31 * Z, tx + (i + 1) * lw - 6 * Z, 33 * Z, 0, i <= step ? 0xFFFFFFFF : 0x99FFFFFF & 0x66FFFFFF);

        float hs = 2.67f * REM, hl = 3 * REM, ps = 1.25f * REM, pl = 2 * REM, gap = 16 * Z;
        String[] body = q.body == null ? new String[0] : q.body.split("\n");
        int soft = 0x99FFFFFF, ink = dim ? 0xFFFFFFFF : soft;
        float fade = (float) Math.max(0, Math.min(1, el / .5));
        int k = c.saveLayerAlpha(0, 0, W, H, Math.round(fade * 255));
        if (look == LEFT || look == TWO) {
            float w = 386 * Z, x = 102.4f * Z;
            java.util.ArrayList<String> tl = rows(q.title, w, hs, bold);
            float bw = q.title.startsWith("Get to") ? 340 * Z : w, y = (H - tl.size() * hl - gap - height(body, bw, ps, pl, gap, reg)) / 2;
            y = text(c, tl, x, y, hs, hl, 0xFFFFFFFF, bold, Paint.Align.LEFT) + gap;
            paras(c, body, x, y, bw, ps, pl, gap, ink, reg, Paint.Align.LEFT);
            if ("sensor.png".equals(q.clip)) label(c, 516, 156, 104, 0, 1, 0, "Sensor Lens (Glossy Side)", reg);
        } else if (look == FILM) {
            s.txt(c, q.title, W / 2, 162 * Z, hs, 0xFFFFFFFF, bold, Paint.Align.CENTER, 0);
            float o = s.gpuVideo.positionMs / 1000f;
            String[][] cap = {{"Read the Warnings Manual", "Be sure to read the warnings and instructions before use."}, {"Be Aware of and Clear Your Surroundings", "Clear your play area and be aware of your surroundings."},
                    {"Designed for Age 13+", "Rift is not suitable for children under 13."}, {"Choose Comfortable Content", "Choose content that is best for you based on our comfort ratings."}};
            int n = o < 12.1f ? 0 : o < 35 ? 1 : o < 44 ? 2 : 3;
            s.txt(c, cap[n][0], W / 2, 640 * Z, hs * .82f, 0xFFFFFFFF, bold, Paint.Align.CENTER, 0);
            s.txt(c, cap[n][1], W / 2, 674 * Z, ps, soft, reg, Paint.Align.CENTER, 0);
            if (mine && s.gpuVideo.durationMs > 0) {
                s.rrect(c, v.left, v.bottom - 3 * Z, v.right, v.bottom, 0, 0x4DFFFFFF);
                s.rrect(c, v.left, v.bottom - 3 * Z, v.left + v.width() * Math.min(1, s.gpuVideo.positionMs / (float) s.gpuVideo.durationMs), v.bottom, 0, 0xFFFFFFFF);
            }
        } else {
            float w = 530 * Z, y;
            java.util.ArrayList<String> tl = rows(q.title, w + 120 * Z, hs, bold);
            float bw = look == CENTER && dim ? 520 * Z : w, th = tl.size() * hl + gap + height(body, bw, ps, pl, gap, reg);
            Bitmap b = look == CENTER && q.clip != null && !film ? riftPic(q.clip) : null;
            float ph = b == null ? 0 : w * b.getHeight() / b.getWidth();
            y = look == TOP ? 5.3f * REM : look == BOTTOM ? H - 64 * Z - th : (H - th - ph) / 2;
            y = text(c, tl, W / 2, y, hs, hl, 0xFFFFFFFF, bold, Paint.Align.CENTER) + gap;
            if (look != TOP || el > 4) y = paras(c, body, W / 2, y, bw, ps, pl, gap, ink, reg, Paint.Align.CENTER);
            if (b != null) c.drawBitmap(b, null, new RectF((W - w) / 2, y, (W + w) / 2, y + ph), new Paint(Paint.FILTER_BITMAP_FLAG));
            if ("touch_setup.png".equals(q.clip)) s.txt(c, "Slide down and insert AA batteries (included)", W / 2, y + ph + 6 * Z, ps, soft, reg, Paint.Align.CENTER, 0);
            if ("lens.webm".equals(q.clip)) label(c, 720 + 32, 416, 24, 0, -1, 0, "Push in and slide", reg);
            if ("place_sensors.png".equals(q.clip)) {
                s.txt(c, "1\u20132 meters", W / 2, 158 * Z, 1.5f * REM, 0x80FFFFFF, reg, Paint.Align.CENTER, 0);
                dots(c, 253, 152, 426, 152); dots(c, 598, 152, 771, 152);
            }
            if (look == TOP && el > 4) {
                String[] t = {"Thumbstick", "Thumbstick", "Menu Button", "Oculus Button (Universal Menu)", "Thumbrest", "Grip Button", "X Button (Select)", "A Button (Select)", "Y Button (Back)", "B Button (Back)"};
                float[][] p = {{168, 16, 76, 24, 1, 1}, {792, 16, 76, 24, -1, 1}, {184, 72, 64, 0, 1, 0}, {776, 72, 64, 0, -1, 0}, {792, 128, 96, 0, -1, 0}, {136, 208, 64, 0, 1, 0}, {224, 288, 64, 176, 1, -1}, {736, 288, 64, 176, -1, -1}};
                for (int i = 0; i < p.length; i++) label(c, i == 0 ? 244 : 32 + p[i][0], 304 + p[i][1], p[i][2], p[i][3], (int) p[i][4], (int) p[i][5], t[i], reg);
                s.txt(c, "Trigger", W / 2, (304 + 220) * Z, ps, soft, reg, Paint.Align.CENTER, 0);
                dots(c, 442, 516, 474, 516); dots(c, 442, 516, 442, 492); dots(c, 550, 516, 582, 516); dots(c, 582, 516, 582, 492);
                s.txt(c, t[8], 384 * Z, (304 + 344) * Z, ps, soft, reg, Paint.Align.RIGHT, 0); dots(c, 380, 624, 380, 440);
                s.txt(c, t[9], 640 * Z, (304 + 344) * Z, ps, soft, reg, Paint.Align.LEFT, 0); dots(c, 644, 624, 644, 440);
            }
        }
        c.restoreToCount(k);

        // the foot: help at the left, buttons at the right
        float by = H - 50 * Z, bw = 176 * Z;
        if (step > 0) {
            float w = s.measure("Back", ps, bold);
            s.button(c, Shell.P_MAIN, "su:back", new RectF(24 * Z, by, 48 * Z + w, by + 36 * Z), 5.33f * Z, 0, 0x22FFFFFF, this::back);
            s.txt(c, "Back", 36 * Z, by + 24 * Z, ps, soft, bold, Paint.Align.LEFT, 0);
        }
        boolean on = look != FILM || over;
        RectF nb = new RectF(W - 32 * Z - bw, by, W - 32 * Z, by + 36 * Z);
        s.button(c, Shell.P_MAIN, "su:next", nb, 5.33f * Z, on ? 0xFF005BB7 : 0x59005BB7, on ? 0xFF0880FA : 0x59005BB7, !on ? null : () -> {
            s.snd.play(q.kind == DONE ? Sounds.SUCCESS : Sounds.SELECT);
            if (q.kind == BOUNDARY) s.drawBoundary(() -> turn(step + 1)); else turn(step + 1);
        });
        s.txt(c, q.next, nb.centerX(), nb.centerY() + 6 * Z, ps, on ? 0xFFFFFFFF : 0x59FFFFFF, bold, Paint.Align.CENTER, bw - 48 * Z);
        if (q.other != null && (look != FILM || s.prefs.getBoolean("setup_again", false) && !over)) {
            RectF o = new RectF(nb.left - 12 * Z - bw, by, nb.left - 12 * Z, by + 36 * Z);
            s.button(c, Shell.P_MAIN, "su:other", o, 5.33f * Z, 0x33FFFFFF, 0x1AFFFFFF, () -> { s.snd.play(Sounds.SELECT); turn(step + 1); });
            s.txt(c, q.other, o.centerX(), o.centerY() + 6 * Z, ps, 0xFFFFFFFF, bold, Paint.Align.CENTER, bw - 48 * Z);
        }
    }

    private void dots(Canvas c, float x0, float y0, float x1, float y1) {
        Paint p = new Paint(Paint.ANTI_ALIAS_FLAG);
        p.setColor(0x99FFFFFF); p.setStyle(Paint.Style.STROKE); p.setStrokeWidth(1.4f * Z);
        p.setPathEffect(new android.graphics.DashPathEffect(new float[]{1.4f * Z, 2.2f * Z}, 0));
        android.graphics.Path l = new android.graphics.Path();
        l.moveTo(x0 * Z, y0 * Z); l.lineTo(x1 * Z, y1 * Z);
        c.drawPath(l, p);
    }

    /** Words with a dotted line: first sideways (dir), then up or down (turn). x is the end of the words where the line starts. */
    private void label(Canvas c, float x, float y, float w, float h, int dir, int turn, String str, Typeface tf) {
        float size = 1.25f * REM, room = (dir > 0 ? x - 12 : 1012 - x) * Z, need = s.measure(str, size, tf);
        if (need > room) size *= room / need;       // long words get smaller, they never leave the page
        s.txt(c, str, x * Z, (y + 18) * Z, size, 0x99FFFFFF, tf, dir > 0 ? Paint.Align.RIGHT : Paint.Align.LEFT, 0);
        float a = x + dir * 8, b = a + dir * w;
        dots(c, a, y + 12, b, y + 12);
        if (h > 0) dots(c, b, y + 12, b, y + 12 + turn * h);
    }

    // ---- the sentences are the ones of the firmware (Quest v44 FirstTimeNux, Rift client 1.43); "Oculus" or "Meta" goes by the version

    /** The order, rooms and times of the flow V2_PRIMARY_USER. The steps for a Facebook or Meta account have no use here; the account was made before. */
    private static Step[] quest(int ver, boolean avatars) {
        boolean v57 = ver == 1;
        String quest = v57 ? "Meta" : "Meta Quest";
        java.util.ArrayList<Step> l = new java.util.ArrayList<>(java.util.Arrays.asList(
                new Step(CHARGE, null, null, "quest/hmd_charging.mp4", null, null).in(GRAY),
                new Step(TRIGGER, "oculus.com/pairing", null, "quest/controller_batteries.mp4", null, null).in(GRAY),
                new Step(ARROW, null, null, "quest/controller_orientation.mp4", null, null).in(GRAY),
                new Step(LANGUAGE, null, null, "quest/controller_navigation.mp4", null, null).in(GRAY),
                new Step(WINDOW, "Check Clarity", "Adjust the headset on your face until you can see the screen clearly.", "quest/clarity.mp4", "Continue", null).in(GRAY).part(3000, 4500),
                new Step(WINDOW, "Adjust Lens Spacing if Needed", "If the screen is blurry, remove your headset and move the lenses left or right to find the clearest view.", "quest/lens_spacing.mp4", "Continue", null).in(GRAY).part(3000, 6000),
                new Step(SEATED, "Please Stay Seated for Setup", "Find a seat with space to move your arms before continuing.", null, "Continue", null).in(GRAY),
                new Step(WIFI, "No Wi-Fi Connection", "Please connect to a Wi-Fi network to continue setup.", null, "Wi-Fi Settings", "Not Now").in(PRE),
                new Step(SAFETY, null, null, "quest/health_and_safety.mp4", "Acknowledge", null).in(PRE),
                new Step(UPDATE, "Your Headset is Updating to the Latest Software", null, "quest/ota_headset.mp4", null, null).in(PRE),
                new Step(BOUNDARY, v57 ? "Create Boundary" : "Create Guardian Boundary", (v57 ? "A boundary" : "Guardian") + " is a Quest safety feature that helps you stay within your play area. The virtual boundary you create will appear in VR to alert you when you get close to it.", "quest/guardian_setup.mp4", "Continue", null).in(POST),
                new Step(WORDS, "Reset Your View", "To try it, turn your head in a different direction, then press and hold the " + quest + " button to recenter the screen.", "quest/oculus_button_recenter.mp4", "Continue", null).in(POST),
                new Step(BUTTON, "Device Setup Complete", "To view your home environment and universal menu, press the button now. You can press the " + quest + " button to exit apps and return to the universal menu anytime.", "quest/oculus_button.mp4", v57 ? "Press the Meta button to finish" : "Press the " + quest + " Button", null).in(POST)));
        if (avatars) l.add(l.size() - 2, new Step(AVATAR, "Avatar", null, null, null, null).in(POST));
        return l.toArray(new Step[0]);
    }

    /** The first Quest with v17: the flow without a Facebook account. Signing in is left out, the account was made before. */
    private static Step[] quest2020() {
        return new Step[]{
                new Step(CHARGE, null, null, "v17/hmd_charging.mp4", null, null).in(GRAY),
                new Step(TRIGGER, null, null, "v17/controller_batteries.mp4", null, null).in(GRAY),
                new Step(ONCE, null, null, "v17/headset_fit.mp4", null, null).in(GRAY),
                new Step(ARROW, null, null, "v17/controller_orientation.mp4", null, null).in(GRAY),
                new Step(LANGS, null, null, null, null, null).in(GRAY),
                new Step(OVERVIEW, "Oculus Quest Setup", "Please stay seated for setup.", null, "Continue", null).in(GRAY),
                new Step(WIFI, "No Wi-Fi Connection", "Please connect to a Wi-Fi network to continue setup.", null, "Wi-Fi Settings", "Not Now").in(GRAY),
                new Step(CARDS, null, null, null, null, null).in(GRAY),
                new Step(NOTE, "Update Complete", "Next you\u2019ll get to know your device and home environment.", null, "Continue", null).in(LAND),
                new Step(WORDS, "Headset Fit", "Make sure the bottom strap of your headset sits comfortably at the base of your head.", "v17/fit_and_focus_fit.mp4", "Continue", null).in(LAND),
                new Step(WORDS, "Clarity", "Tilt or reposition the headset against your face to improve clarity.", "v17/fit_and_focus_clarity.mp4", "Calibrate", null).in(LAND),
                new Step(LINES, null, null, null, null, null).in(VOID),
                new Step(WORDS, "Lens Spacing", "Use the slider on the bottom left of the headset to align the lenses with your eyes.", "v17/fit_and_focus_focus.mp4", "Calibrate", null).in(LAND),
                new Step(LINES, null, null, null, null, null).in(VOID).part(1, 0),
                new Step(SAFETY, null, null, "v17/health_and_safety.mp4", "Acknowledge", null).in(LAND),
                new Step(BOUNDARY, "Create Guardian Boundary", "Guardian is an Oculus safety feature that helps you stay within your play area. The virtual boundary you create will appear in VR to alert you when you get close to it.", "v17/guardian_setup.mp4", "Continue", null).in(LAND),
                new Step(BUTTON, "Show Universal Menu", "Press the Oculus button once to access the universal menu.", "v17/oculus_button.mp4", "Press Oculus Button", null).in(LAND),
                new Step(NOTE, "Welcome", "This is your VR home environment.", null, "Continue", null).in(HOME)};
    }

    /**
     * The first Quest as it was sold in 2019: windows in a black room. The windows, films and sentences are in its VrShell; the phone app
     * started them one by one, so their order is put together from what they say.
     */
    private static Step[] quest2019() {
        return new Step[]{
                new Step(GRID, null, null, null, "Continue in English", null).in(VOID),
                new Step(PHONE, "Download the Oculus App", "www.oculus.com/app", null, null, null).in(VOID),
                new Step(PROGRESS, "Updating your Headset", "You will be notified on your phone when your headset is ready.", null, null, null).in(VOID),
                new Step(SQUARE, null, null, "v1/quest_nux_fit_fit_and_horizontal.mp4", null, null).in(VOID),
                new Step(LINES, null, null, null, null, null).in(VOID),
                new Step(SQUARE, null, null, "v1/quest_nux_fit_vertical.mp4", null, null).in(VOID),
                new Step(LINES, null, null, null, null, null).in(VOID).part(1, 0),
                new Step(SQUARE, null, null, "v1/quest_nux_fit_transition.mp4", null, null).in(VOID),
                new Step(HEALTH, "HEALTH & SAFETY WARNING!", "Read and follow all warnings and instructions included with the Oculus Quest before use. Oculus Quest should be adjusted for each user. Not for use by children under 13. Remain seated or stationary when using the Oculus Quest. Stop use if you experience any discomfort or health reactions. More at www.oculus.com/warnings", null, "Acknowledge", null).in(VOID),
                new Step(GUARD, "Welcome to the Guardian System Setup", "The Guardian System helps you stay within your cleared play area. To begin setup, pick up your controllers and press Continue.", null, "Continue", null).in(VOID),
                new Step(GUARD, "Guardian System Boundary Set", "This is your Guardian System boundary. Make sure this area is clear each time you enter VR. You can adjust this at any time in your settings.", null, "Done", null).in(VOID).part(1, 0)};
    }
}
