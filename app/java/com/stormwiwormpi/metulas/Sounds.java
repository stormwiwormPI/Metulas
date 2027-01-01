package com.stormwiwormpi.metulas;

import android.content.Context;
import android.media.AudioAttributes;
import android.media.SoundPool;

import java.util.HashMap;

/**
 * Genuine Quest firmware system sounds via SoundPool:
 * - v44 (Menu Version 0): original v41/v44 Classic VrShell.apk audio table (untouched!).
 * - v57 (Menu Version 1): exact Quest 2 v57 VrShell.apk assets/config/ui_sounds_experimental.json mapping.
 */
final class Sounds {
    static final String STARTUP = "startup.mp3";
    static final String HOVER = "sfx_hover.ogg";
    static final String QAM_HOVER = "qam_hover.ogg";
    static final String QAM_APPEAR = "qam_appear.ogg";
    static final String PRESS = "sfx_press.ogg";
    static final String DIRECT_PRESS = "direct_press";
    static final String BACK = "sfx_back.ogg";
    static final String SCROLL = "sfx_scroll.ogg";
    static final String APPEAR = "ui_appear.ogg";       // appear1: Universal Menu / shell show
    static final String DISAPPEAR = "ui_disappear.ogg"; // disappear1: Universal Menu / shell hide
    static final String APPEAR2 = "ui_appear2";         // appear2: open window/panel
    static final String DISAPPEAR2 = "ui_disappear2";   // disappear2: close/minimize window/panel
    static final String SUCCESS = "ui_success_01.ogg";
    static final String NEGATIVE = "ui_select_neg_m.ogg";
    static final String SELECT = "sv_select.ogg";
    static final String GESTURE = "sfx_system_gesture.ogg";
    static final String GRAB = "sfx_grab.ogg";
    static final String DROP = "sfx_drop.ogg";
    static final String RELEASE = "sfx_release_main.ogg";
    static final String TOAST = "oc_notif_toast.wav";
    static final String DOCK_CLICK = "v57_dock_click";
    static final String DOCK_GRAB = "v57_dock_grab";
    static final String DOCK_DROP = "v57_dock_drop";
    static final String APP_LAUNCH = "v57_app_launch";
    static final String TOGGLE_ON = "steam_toggle_on";
    static final String TOGGLE_OFF = "steam_toggle_off";
    static final String STEAM_VOL = "steam_volume";
    static final String STEAM_DETAIL_IN = "steam_detail_in";
    static final String STEAM_DETAIL_OUT = "steam_detail_out";
    static final String KB_PRESS = "kb_press.ogg", KB_HOVER = "kb_hover.ogg", KB_BACK = "kb_backspace.ogg",
            KB_LAYOUT = "kb_layout.ogg", KB_DONE = "kb_transcribe_ding.ogg";

    private final Context appCtx;
    private final SoundPool pool;
    private final HashMap<String, Integer> fileCache = new HashMap<>();
    private final boolean[] verLoaded = new boolean[7];
    private final HashMap<String, Integer> ids = new HashMap<>();
    private final HashMap<String, Integer> idsV57 = new HashMap<>();
    private final HashMap<String, Integer> idsV17 = new HashMap<>();
    private final HashMap<String, Integer> idsV1 = new HashMap<>();
    private final HashMap<String, Integer> idsHome1 = new HashMap<>();
    private final HashMap<String, Integer> idsRift2 = new HashMap<>();
    private final HashMap<String, Integer> idsSteam = new HashMap<>();
    private final HashMap<Integer, Boolean> loaded = new HashMap<>();
    boolean enabled = true, hoverEnabled = true;
    volatile int menuVer = 0;    // 0 = v44 Classic, 1 = v57, 2 = v17 (2020), 3 = v1 (2019), 4 = Home 1.0 (2016-2017), 5 = Rift Core 2.0 Dash, 6 = SteamOS VR
    volatile float pan = 0f;     // -1 left .. 0 center .. +1 right (3D window position relative to head)
    volatile boolean mono = false;
    volatile float balance = 0f; // -1 left .. 0 center .. +1 right (Accessibility > Audio Balance)
    private volatile long lastV57ReleaseMs = 0L;
    private int waitId = 0;      // sound asked for before it finished decoding (guarded by loaded)
    private long waitAt = 0L;
    private volatile float waitL, waitR;
    private volatile Thread clickThread;   // set while a button's action runs, so one click makes exactly one sound
    private String clickName;
    private float clickVol = 1f;

    Sounds(Context ctx) { this(ctx, 0); }

    Sounds(Context ctx, int initialMenuVer) {
        this.appCtx = ctx.getApplicationContext();
        this.menuVer = Math.max(0, Math.min(7, initialMenuVer))   /* 7 = v50, which uses the classic sounds */;
        pool = new SoundPool.Builder().setMaxStreams(8)
                .setAudioAttributes(new AudioAttributes.Builder().setUsage(AudioAttributes.USAGE_MEDIA)
                        .setContentType(AudioAttributes.CONTENT_TYPE_SONIFICATION).build())
                .build();
        pool.setOnLoadCompleteListener((p, id, status) -> {
            boolean playNow;
            synchronized (loaded) {
                loaded.put(id, status == 0);
                // A click that arrived while this sound was still decoding is played now instead of being lost
                playNow = status == 0 && id == waitId && android.os.SystemClock.uptimeMillis() - waitAt < 350L;
                if (id == waitId) waitId = 0;
            }
            if (playNow) p.play(id, waitL, waitR, 1, 0, 1f);
        });
        // Load ONLY the active menu version's audio immediately so SoundPool decodes it in <100ms
        // instead of queuing 150+ unused files from other OS versions ahead of SteamVR / Rift / v57!
        ensureVersionLoaded(this.menuVer);
    }

    private void loadTable(String[][] map, HashMap<String, Integer> dst) {
        for (String[] pair : map) {
            try {
                Integer sid = poolLoad(appCtx, fileCache, pair[1]);
                if (sid != null) dst.put(pair[0], sid);
            } catch (Exception ignored) { }
        }
    }

    private synchronized void ensureBaseLoaded() {
        if (verLoaded[0]) return;
        verLoaded[0] = true;
        // Original v41/v44 Classic audio table (exact classic sounds!)
        final String[] names = {
                STARTUP, HOVER, PRESS, BACK, SCROLL, APPEAR, DISAPPEAR, SUCCESS, NEGATIVE, SELECT,
                GESTURE, GRAB, DROP, RELEASE, TOAST, KB_PRESS, KB_HOVER, KB_BACK, KB_LAYOUT, KB_DONE,
                "camera_click.ogg", "camera_focus.ogg", "Effect_Tick.ogg", "meta_call.wav",
                "mivr_traditional_ringtone.ogg", "msgr_vr_connected.ogg", "msgr_vr_hangup.ogg",
                "msgr_vr_join.ogg", "msgr_vr_leave.ogg", "msgr_vr_ringback.ogg",
                "oculus_parties_connected.ogg", "oculus_parties_hangup.ogg", "oculus_parties_join.ogg",
                "oculus_parties_leave.ogg", "oculus_parties_ringback_pn.ogg", "oculus_parties_ringtone.ogg",
                "sv_swipe.ogg", "ui_general_keypress_01.ogg", "VideoRecord.ogg", "VideoStop.ogg"
        };
        for (String f : names) {
            try {
                Integer sid = poolLoad(appCtx, fileCache, "sounds/" + f);
                if (sid != null) ids.put(f, sid);
            } catch (Exception ignored) { }
        }
    }

    private synchronized void ensureVersionLoaded(int v) {
        if (v == 7) v = 0;                         // v50 sounds like v40
        if (v < 0 || v >= verLoaded.length) v = 0;
        if (verLoaded[v]) return;
        if (v == 0) {
            ensureBaseLoaded();
            return;
        }
        verLoaded[v] = true;
        if (v == 1) {
            // Exact Quest 2 v57 firmware ui_sounds_experimental.json table
            final String[][] v57Map = {
                    {PRESS,        "sounds_v57/ui_press_indirect.ogg"},
                    {DIRECT_PRESS, "sounds_v57/ui_press_direct.ogg"},
                    {RELEASE,      "sounds_v57/ui_button_release_general.ogg"},
                    {SELECT,       "sounds_v57/ui_button_release_general.ogg"},
                    {BACK,         "sounds_v57/ui_button_release_general.ogg"},
                    {DOCK_CLICK,   "sounds_v57/ui_button_release_systembar.ogg"},
                    {APP_LAUNCH,   "sounds_v57/ui_immersive_app_open.ogg"},
                    {APPEAR,       "sounds/ui_appear.ogg"},
                    {DISAPPEAR,    "sounds/ui_disappear.ogg"},
                    {APPEAR2,      "sounds_v57/ui_show.ogg"},
                    {DISAPPEAR2,   "sounds_v57/ui_hide.ogg"},
                    {QAM_APPEAR,   "sounds_v57/qam_appear.ogg"},
                    {QAM_HOVER,    "sounds_v57/qam_hover.ogg"},
                    {GRAB,         "sounds_v57/ui_object_drag.ogg"},
                    {DROP,         "sounds_v57/ui_object_drop.ogg"},
                    {DOCK_GRAB,    "sounds_v57/ui_grab.ogg"},
                    {DOCK_DROP,    "sounds_v57/ui_drop.ogg"},
                    {TOAST,        "sounds_v57/oc_notif_toast.ogg"},
                    {SCROLL,       "sounds_v57/sfx_scroll.ogg"},
                    {KB_HOVER,     "sounds_v57/kb_hover.ogg"},
                    {KB_PRESS,     "sounds_v57/vr_keyboard_primarykey.ogg"},
                    {KB_BACK,      "sounds_v57/vr_keyboard_delete.ogg"},
                    {KB_LAYOUT,    "sounds_v57/vr_keyboard_secondarykey.ogg"},
                    {KB_DONE,      "sounds_v57/vr_keyboard_accept.ogg"},
            };
            loadTable(v57Map, idsV57);
            ensureBaseLoaded();
        } else if (v == 2) {
            // Exact Quest 1 v17 (2020) libovrapp.so audio cue table
            final String[][] v17Map = {
                    {HOVER,        "sounds_v17/sfx_hover.ogg"},
                    {QAM_HOVER,    "sounds_v17/sfx_hover.ogg"},
                    {PRESS,        "sounds_v17/ui_general_click_01.ogg"},
                    {DIRECT_PRESS, "sounds_v17/ui_general_click_01.ogg"},
                    {RELEASE,      "sounds_v17/sfx_select_main.ogg"},
                    {SELECT,       "sounds_v17/sfx_select_main.ogg"},
                    {DOCK_CLICK,   "sounds_v17/ui_button_general_select_01.ogg"},
                    {APP_LAUNCH,   "sounds_v17/ui_success_01.ogg"},
                    {BACK,         "sounds_v17/sfx_back_main.ogg"},
                    {SCROLL,       "sounds_v17/sfx_scroll.ogg"},
                    {APPEAR,       "sounds_v17/sfx_select_main.ogg"},
                    {APPEAR2,      "sounds_v17/sfx_select_main.ogg"},
                    {QAM_APPEAR,   "sounds_v17/sfx_select_main.ogg"},
                    {DISAPPEAR,    "sounds_v17/sfx_back_main.ogg"},
                    {DISAPPEAR2,   "sounds_v17/sfx_back_main.ogg"},
                    {SUCCESS,      "sounds_v17/ui_success_01.ogg"},
                    {NEGATIVE,     "sounds_v17/ui_select_neg_m.ogg"},
                    {GRAB,         "sounds_v17/ui_general_click_01.ogg"},
                    {DROP,         "sounds_v17/ui_button_general_select_01.ogg"},
                    {DOCK_GRAB,    "sounds_v17/ui_general_click_01.ogg"},
                    {DOCK_DROP,    "sounds_v17/ui_button_general_select_01.ogg"},
                    {TOAST,        "sounds_v17/oc_notif_toast.wav"},
                    {KB_HOVER,     "sounds_v17/kb_hover.ogg"},
                    {KB_PRESS,     "sounds_v17/kb_press.ogg"},
                    {KB_BACK,      "sounds_v17/kb_backspace.ogg"},
                    {KB_LAYOUT,    "sounds_v17/kb_layout.ogg"},
                    {KB_DONE,      "sounds_v17/kb_transcribe_ding.ogg"},
            };
            loadTable(v17Map, idsV17);
            ensureBaseLoaded();
        } else if (v == 3) {
            // Exact 2019 Launch Oculus Quest v1/v3 (q1_2565500068100000.zip) libovrapp.so audio cue table
            final String[][] v1Map = {
                    {HOVER,        "sounds_v1/sfx_hover.ogg"},
                    {QAM_HOVER,    "sounds_v1/sfx_hover.ogg"},
                    {PRESS,        "sounds_v1/ui_general_click_01.ogg"},
                    {DIRECT_PRESS, "sounds_v1/ui_general_click_01.ogg"},
                    {RELEASE,      "sounds_v1/sfx_select_main.ogg"},
                    {SELECT,       "sounds_v1/sfx_select_main.ogg"},
                    {DOCK_CLICK,   "sounds_v1/ui_button_general_select_01.ogg"},
                    {APP_LAUNCH,   "sounds_v1/sfx_select_main.ogg"},
                    {BACK,         "sounds_v1/sfx_select_main_close.ogg"},
                    {SCROLL,       "sounds_v1/sfx_scroll.ogg"},
                    {APPEAR,       "sounds_v1/sfx_select_main.ogg"},
                    {APPEAR2,      "sounds_v1/sfx_select_main.ogg"},
                    {QAM_APPEAR,   "sounds_v1/sfx_select_main.ogg"},
                    {DISAPPEAR,    "sounds_v1/sfx_select_main_close.ogg"},
                    {DISAPPEAR2,   "sounds_v1/sfx_select_main_close.ogg"},
                    {SUCCESS,      "sounds_v1/sfx_select_main.ogg"},
                    {NEGATIVE,     "sounds_v1/sfx_select_main_close.ogg"},
                    {GRAB,         "sounds_v1/ui_general_click_01.ogg"},
                    {DROP,         "sounds_v1/ui_button_general_select_01.ogg"},
                    {DOCK_GRAB,    "sounds_v1/ui_general_click_01.ogg"},
                    {DOCK_DROP,    "sounds_v1/ui_button_general_select_01.ogg"},
                    {TOAST,        "sounds_v1/sfx_cursor_feedback_02.wav"},
                    {KB_HOVER,     "sounds_v1/hover.ogg"},
                    {KB_PRESS,     "sounds_v1/press.ogg"},
                    {KB_BACK,      "sounds_v1/backspace.ogg"},
                    {KB_LAYOUT,    "sounds_v1/layout.ogg"},
                    {KB_DONE,      "sounds_v1/press.ogg"},
            };
            loadTable(v1Map, idsV1);
            ensureBaseLoaded();
        } else if (v == 4) {
            // Genuine 2016-2017 Oculus Home 1.0 / Gear VR SystemActivities.apk & OculusHome.apk audio table
            final String[][] home1Map = {
                    {STARTUP,      "sounds_home1/sfx_anytime_UI_intro.ogg"},
                    {HOVER,        "sounds_home1/sv_focusgained.wav"},
                    {QAM_HOVER,    "sounds_home1/sv_focusgained.wav"},
                    {PRESS,        "sounds_home1/sv_panel_touch_down.wav"},
                    {DIRECT_PRESS, "sounds_home1/sv_panel_touch_down.wav"},
                    {RELEASE,      "sounds_home1/sv_select.wav"},
                    {SELECT,       "sounds_home1/sv_select.wav"},
                    {DOCK_CLICK,   "sounds_home1/sv_select.wav"},
                    {APP_LAUNCH,   "sounds_home1/ui_success_01.ogg"},
                    {BACK,         "sounds_home1/sv_deselect.wav"},
                    {SCROLL,       "sounds_home1/sfx_paging.ogg"},
                    {APPEAR,       "sounds_home1/sfx_button_tone_01.ogg"},
                    {APPEAR2,      "sounds_home1/sv_select.wav"},
                    {QAM_APPEAR,   "sounds_home1/sfx_button_tone_01.ogg"},
                    {DISAPPEAR,    "sounds_home1/sv_deselect.wav"},
                    {DISAPPEAR2,   "sounds_home1/sv_deselect.wav"},
                    {SUCCESS,      "sounds_home1/ui_success_01.ogg"},
                    {NEGATIVE,     "sounds_home1/sfx_negative.ogg"},
                    {GRAB,         "sounds_home1/sv_panel_touch_down.wav"},
                    {DROP,         "sounds_home1/sv_panel_touch_up.wav"},
                    {DOCK_GRAB,    "sounds_home1/sv_panel_touch_down.wav"},
                    {DOCK_DROP,    "sounds_home1/sv_panel_touch_up.wav"},
                    {TOAST,        "sounds_home1/sfx_button_tone_01.ogg"},
                    {KB_HOVER,     "sounds_home1/sv_focusgained.wav"},
                    {KB_PRESS,     "sounds_home1/sv_select.wav"},
                    {KB_BACK,      "sounds_home1/sv_deselect.wav"},
                    {KB_LAYOUT,    "sounds_home1/sfx_button_tone_01.ogg"},
                    {KB_DONE,      "sounds_home1/ui_success_01.ogg"},
                    {GESTURE,      "sounds_home1/sfx_button_tone_01.ogg"},
                    {TOGGLE_ON,    "sounds_home1/sv_select.wav"},
                    {TOGGLE_OFF,   "sounds_home1/sv_deselect.wav"},
                    {"sv_swipe.ogg", "sounds_home1/sfx_paging.ogg"},
            };
            loadTable(home1Map, idsHome1);
            ensureBaseLoaded();
        } else if (v == 5) {
            // Genuine Oculus Rift Core 2.0 / Dash audio (oculus-dash audio_dash + ocui sounds, Oculus PC software 1.43)
            final String[][] rift2Map = {
                    {STARTUP,      "sounds_rift2/startup.wav"},
                    {HOVER,        "sounds_rift2/gaze_at.wav"},
                    {QAM_HOVER,    "sounds_rift2/gaze_at.wav"},
                    {PRESS,        "sounds_rift2/ui_select.wav"},
                    {DIRECT_PRESS, "sounds_rift2/ui_select.wav"},
                    {RELEASE,      "sounds_rift2/select.wav"},
                    {SELECT,       "sounds_rift2/select.wav"},
                    {DOCK_CLICK,   "sounds_rift2/select.wav"},
                    {APP_LAUNCH,   "sounds_rift2/launcher.wav"},
                    {BACK,         "sounds_rift2/x01.wav"},
                    {SCROLL,       "sounds_rift2/sfx_scroll.ogg"},
                    {APPEAR,       "sounds_rift2/belt_in.wav"},
                    {APPEAR2,      "sounds_rift2/window_open.wav"},
                    {QAM_APPEAR,   "sounds_rift2/window_open.wav"},
                    {DISAPPEAR,    "sounds_rift2/belt_out.wav"},
                    {DISAPPEAR2,   "sounds_rift2/close.wav"},
                    {SUCCESS,      "sounds_rift2/ui_success_01.ogg"},
                    {NEGATIVE,     "sounds_rift2/ui_select_neg_m.ogg"},
                    {GRAB,         "sounds_rift2/grab.wav"},
                    {DROP,         "sounds_rift2/place.wav"},
                    {DOCK_GRAB,    "sounds_rift2/pin.wav"},
                    {DOCK_DROP,    "sounds_rift2/place.wav"},
                    {TOAST,        "sounds_rift2/notification.wav"},
                    {KB_HOVER,     "sounds_rift2/gaze_at.wav"},
                    {KB_PRESS,     "sounds_rift2/kb1.wav"},
                    {KB_BACK,      "sounds_rift2/kb3.wav"},
                    {KB_LAYOUT,    "sounds_rift2/kb2.wav"},
                    {KB_DONE,      "sounds_rift2/ui_success_01.ogg"},
                    {GESTURE,      "sounds_rift2/select.wav"},
                    {TOGGLE_ON,    "sounds_rift2/select.wav"},
                    {TOGGLE_OFF,   "sounds_rift2/select.wav"},
                    {"sv_swipe.ogg", "sounds_rift2/sfx_scroll.ogg"},
            };
            loadTable(rift2Map, idsRift2);
            ensureBaseLoaded();
        } else if (v == 6) {
            // Exact Valve SteamVR 2.0 audio table (from Valve chunk~8012d0c89.js l.Sources + steamui/sounds — ZERO Oculus fallbacks!)
            final String[][] steamMap = {
                    {STARTUP,          "sounds_steam/steam_os_startup.wav"},
                    {HOVER,            "sounds_steam/deck_ui_misc_10.wav"},
                    {QAM_HOVER,        "sounds_steam/deck_ui_misc_10.wav"},
                    {RELEASE,          "sounds_steam/deck_ui_default_activation.wav"},
                    {SELECT,           "sounds_steam/deck_ui_default_activation.wav"},
                    {DOCK_CLICK,       "sounds_steam/deck_ui_navigation.wav"},
                    {APP_LAUNCH,       "sounds_steam/deck_ui_launch_game.wav"},
                    {BACK,             "sounds_steam/deck_ui_hide_modal.wav"},
                    {SCROLL,           "sounds_steam/deck_ui_tile_scroll.wav"},
                    {APPEAR,           "sounds_steam/deck_ui_show_modal.wav"},
                    {APPEAR2,          "sounds_steam/deck_ui_navigation.wav"},
                    {QAM_APPEAR,       "sounds_steam/deck_ui_side_menu_fly_in.wav"},
                    {DISAPPEAR,        "sounds_steam/deck_ui_hide_modal.wav"},
                    {DISAPPEAR2,       "sounds_steam/deck_ui_side_menu_fly_out.wav"},
                    {STEAM_DETAIL_IN,  "sounds_steam/deck_ui_into_game_detail.wav"},
                    {STEAM_DETAIL_OUT, "sounds_steam/deck_ui_out_of_game_detail.wav"},
                    {STEAM_VOL,        "sounds_steam/deck_ui_volume.wav"},
                    {SUCCESS,          "sounds_steam/confirmation_positive.wav"},
                    {TOGGLE_ON,        "sounds_steam/deck_ui_switch_toggle_on.wav"},
                    {TOGGLE_OFF,       "sounds_steam/deck_ui_switch_toggle_off.wav"},
                    {NEGATIVE,         "sounds_steam/confirmation_negative.wav"},
                    {GESTURE,          "sounds_steam/deck_ui_default_activation.wav"},
                    {GRAB,             "sounds_steam/deck_ui_bumper_end_02.wav"},
                    {DROP,             "sounds_steam/deck_ui_default_activation.wav"},
                    {DOCK_GRAB,        "sounds_steam/deck_ui_bumper_end_02.wav"},
                    {DOCK_DROP,        "sounds_steam/deck_ui_default_activation.wav"},
                    {TOAST,            "sounds_steam/deck_ui_toast.wav"},
                    {KB_HOVER,         "sounds_steam/deck_ui_misc_10.wav"},
                    {KB_PRESS,         "sounds_steam/deck_ui_typing.wav"},
                    {KB_BACK,          "sounds_steam/deck_ui_typing.wav"},
                    {KB_LAYOUT,        "sounds_steam/deck_ui_tab_transition_01.wav"},
                    {KB_DONE,          "sounds_steam/confirmation_positive.wav"},
                    // Intercept ALL legacy hardcoded sound strings so ZERO Oculus audio can ever leak in SteamVR 2.0!
                    {"camera_click.ogg",              "sounds_steam/camera1.wav"},
                    {"camera_focus.ogg",              "sounds_steam/deck_ui_misc_10.wav"},
                    {"Effect_Tick.ogg",               "sounds_steam/deck_ui_misc_10.wav"},
                    {"VideoRecord.ogg",               "sounds_steam/recording_start.wav"},
                    {"VideoStop.ogg",                 "sounds_steam/recording_stop.wav"},
                    {"sv_swipe.ogg",                  "sounds_steam/deck_ui_tile_scroll.wav"},
                    {"sfx_drop.ogg",                  "sounds_steam/deck_ui_default_activation.wav"},
                    {"ui_general_keypress_01.ogg",    "sounds_steam/deck_ui_typing.wav"},
                    {"oculus_parties_join.ogg",       "sounds_steam/confirmation_positive.wav"},
                    {"oculus_parties_leave.ogg",      "sounds_steam/confirmation_negative.wav"},
                    {"oculus_parties_connected.ogg",  "sounds_steam/confirmation_positive.wav"},
                    {"oculus_parties_hangup.ogg",     "sounds_steam/confirmation_negative.wav"},
                    {"oculus_parties_ringtone.ogg",   "sounds_steam/deck_ui_message_toast.wav"},
                    {"oculus_parties_ringback_pn.ogg","sounds_steam/deck_ui_message_toast.wav"},
                    {"msgr_vr_connected.ogg",         "sounds_steam/confirmation_positive.wav"},
                    {"msgr_vr_hangup.ogg",            "sounds_steam/confirmation_negative.wav"},
                    {"msgr_vr_join.ogg",              "sounds_steam/confirmation_positive.wav"},
                    {"msgr_vr_leave.ogg",             "sounds_steam/confirmation_negative.wav"},
                    {"msgr_vr_ringtone.ogg",          "sounds_steam/deck_ui_message_toast.wav"},
                    {"msgr_vr_ringback.ogg",          "sounds_steam/deck_ui_message_toast.wav"},
                    {"meta_call.wav",                 "sounds_steam/deck_ui_message_toast.wav"},
                    {"mivr_traditional_ringtone.ogg", "sounds_steam/deck_ui_message_toast.wav"},
            };
            loadTable(steamMap, idsSteam);
        }
    }

    private Integer poolLoad(Context ctx, HashMap<String, Integer> cache, String path) throws Exception {
        Integer sid = cache.get(path);
        if (sid == null && AssetVault.hasAsset(ctx, path)) {
            sid = AssetVault.loadSoundPool(ctx, pool, path);
            cache.put(path, sid);
        }
        return sid;
    }

    void setMenuVersion(int v) {
        int clamped = Math.max(0, Math.min(7, v));
        this.menuVer = clamped;
        ensureVersionLoaded(clamped);
    }

    private Integer resolveId(String name) {
        if (menuVer == 1) {
            // Official v57 ui_sounds_experimental.json: "hover1": "" (silent speaker; haptics only)
            if (HOVER.equals(name)) return null;
            Integer v57 = idsV57.get(name);
            if (v57 != null) return v57;
        } else if (menuVer == 2) {
            Integer v17 = idsV17.get(STARTUP.equals(name) ? APPEAR : name);
            if (v17 != null) return v17;
        } else if (menuVer == 3) {
            Integer v1 = idsV1.get(STARTUP.equals(name) ? APPEAR : name);
            if (v1 != null) return v1;
        } else if (menuVer == 4) {
            Integer h1 = idsHome1.get(name);
            if (h1 != null) return h1;
        } else if (menuVer == 5) {
            Integer r2 = idsRift2.get(name);
            if (r2 != null) return r2;
        } else if (menuVer == 6) {
            // Strict Valve-only audio: NEVER fall back to Oculus v44 sound pool!
            return idsSteam.get(name);
        }
        // v44 Classic fallbacks
        if (QAM_HOVER.equals(name)) return ids.get(HOVER);
        if (QAM_APPEAR.equals(name) || APPEAR2.equals(name)) return ids.get(APPEAR);
        if (DISAPPEAR2.equals(name)) return ids.get(DISAPPEAR);
        if (DIRECT_PRESS.equals(name)) return ids.get(PRESS);
        if (DOCK_CLICK.equals(name) || APP_LAUNCH.equals(name)) return ids.get(SELECT);
        if (DOCK_GRAB.equals(name)) return ids.get(GRAB);
        if (DOCK_DROP.equals(name)) return ids.get(DROP);
        return ids.get(name);
    }

    boolean isLoaded(String name) {
        Integer id = resolveId(name);
        synchronized (loaded) { return id != null && Boolean.TRUE.equals(loaded.get(id)); }
    }

    void play(String name) { play(name, 1f, true); }

    /** Collects the sounds a button's action asks for; endClick() then plays only the most specific one. */
    void beginClick() { clickName = null; clickVol = 1f; clickThread = Thread.currentThread(); }

    void endClick(String fallback) {
        clickThread = null;
        String n = clickName != null ? clickName : fallback;
        float v = clickVol;
        clickName = null;
        if (n != null) play(n, v, true);
    }

    private static int clickRank(String n) {
        if (RELEASE.equals(n) || PRESS.equals(n) || DIRECT_PRESS.equals(n)) return 0;
        if (SELECT.equals(n) || DOCK_CLICK.equals(n)) return 1;
        if (APPEAR.equals(n) || APPEAR2.equals(n) || DISAPPEAR.equals(n) || DISAPPEAR2.equals(n)) return 2;
        return 3;
    }

    void play(String name, float volume, boolean respectToggle) {
        if (respectToggle && !enabled) return;
        if (Thread.currentThread() == clickThread) {
            if (clickName == null || clickRank(name) > clickRank(clickName)) { clickName = name; clickVol = volume; }
            return;
        }
        if ((HOVER.equals(name) || KB_HOVER.equals(name) || QAM_HOVER.equals(name)) && !hoverEnabled) return;
        if (menuVer >= 1 && menuVer != 7) {
            // Prevent double/triple click sounds when pointer() RELEASE and button() SELECT/DOCK_CLICK fire on the same click
            long now = android.os.SystemClock.uptimeMillis();
            if ((menuVer == 2 || menuVer == 3 || menuVer == 4 || menuVer == 5 || menuVer == 6) && (PRESS.equals(name) || DIRECT_PRESS.equals(name))) return;
            if ((SELECT.equals(name) || DOCK_CLICK.equals(name)) && now - lastV57ReleaseMs < 75) return;
            if (RELEASE.equals(name) || DOCK_CLICK.equals(name) || APP_LAUNCH.equals(name) || SELECT.equals(name)) lastV57ReleaseMs = now;
        }
        Integer id = resolveId(name);
        if (id == null) return;
        float lv = volume, rv = volume;
        if (!mono) {
            float p = Math.max(-0.85f, Math.min(0.85f, pan));
            double ang = (p + 1.0) * (Math.PI * 0.25);
            lv = volume * (float) Math.cos(ang) * 1.15f;
            rv = volume * (float) Math.sin(ang) * 1.15f;
        }
        float bal = Math.max(-1f, Math.min(1f, balance));
        if (bal < -0.01f) rv *= (1f + bal);
        else if (bal > 0.01f) lv *= (1f - bal);
        lv = Math.min(1f, lv);
        rv = Math.min(1f, rv);
        synchronized (loaded) {
            if (!Boolean.TRUE.equals(loaded.get(id))) {
                if (!HOVER.equals(name) && !KB_HOVER.equals(name) && !QAM_HOVER.equals(name) && !loaded.containsKey(id)) {
                    waitId = id; waitAt = android.os.SystemClock.uptimeMillis(); waitL = lv; waitR = rv;
                }
                return;
            }
        }
        pool.play(id, lv, rv, 1, 0, 1f);
    }

    void release() { pool.release(); }
}
