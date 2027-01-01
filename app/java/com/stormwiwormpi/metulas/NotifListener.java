package com.stormwiwormpi.metulas;

import android.app.Notification;
import android.app.NotificationManager;
import android.content.ComponentName;
import android.content.Context;
import android.content.res.AssetFileDescriptor;
import android.media.AudioAttributes;
import android.media.AudioManager;
import android.media.MediaPlayer;
import android.provider.Settings;
import android.service.notification.NotificationListenerService;
import android.service.notification.StatusBarNotification;

import java.util.ArrayList;
import java.util.Collections;
import java.util.HashSet;
import java.util.List;
import java.util.Set;

/**
 * Reads the headset's notifications for the shell's notification panel. Needs notification access
 * (the headset's Notification access settings, or
 *  adb shell cmd notification allow_listener com.stormwiwormpi.metulas/com.stormwiwormpi.metulas.NotifListener).
 */
public class NotifListener extends NotificationListenerService {
    static volatile NotifListener instance;
    static volatile List<StatusBarNotification> active = Collections.emptyList();
    static volatile Runnable onChanged, onPosted;
    /** Notifications cleared in the shell. Many Quest system notifications ignore cancel requests, so the
     *  shell keeps its own list (key + post time, so an updated notification shows up again). */
    static final Set<String> hidden = Collections.synchronizedSet(new HashSet<>());

    static String id(StatusBarNotification n) { return n.getKey() + "@" + n.getPostTime(); }

    static List<StatusBarNotification> visible() {
        ArrayList<StatusBarNotification> out = new ArrayList<>();
        for (StatusBarNotification n : active) if (!hidden.contains(id(n))) out.add(n);
        return out;
    }

    static void load(Context c) {
        hidden.addAll(c.getSharedPreferences("v40shell", Context.MODE_PRIVATE).getStringSet("notif_hidden", Collections.emptySet()));
    }

    private static void save(Context c) {
        HashSet<String> copy;
        synchronized (hidden) { copy = new HashSet<>(hidden); }
        c.getSharedPreferences("v40shell", Context.MODE_PRIVATE).edit().putStringSet("notif_hidden", copy).apply();
    }

    private static void changed() {
        Runnable r = onChanged;
        if (r != null) r.run();
    }

    static boolean allowed(Context c) {
        try {
            NotificationManager nm = c.getSystemService(NotificationManager.class);
            if (nm != null && nm.isNotificationListenerAccessGranted(new ComponentName(c, NotifListener.class))) {
                return true;
            }
        } catch (Throwable ignored) { }
        String s = Settings.Secure.getString(c.getContentResolver(), "enabled_notification_listeners");
        return s != null && s.contains(c.getPackageName());
    }

    static void ensureBound(Context c) {
        if (instance == null && allowed(c)) {
            try {
                NotificationListenerService.requestRebind(new ComponentName(c, NotifListener.class));
            } catch (Throwable ignored) { }
        }
    }

    @Override public void onListenerConnected() { instance = this; refresh(); }
    @Override public void onListenerDisconnected() { instance = null; }
    private static MediaPlayer callPlayer;
    private static String callKey;

    private boolean isCall(StatusBarNotification sbn) {
        Notification n = sbn.getNotification();
        if (n == null) return false;
        if (Notification.CATEGORY_CALL.equals(n.category)) return true;
        if ((n.flags & Notification.FLAG_INSISTENT) != 0) return true;
        CharSequence tit = n.extras == null ? null : n.extras.getCharSequence(Notification.EXTRA_TITLE);
        CharSequence txt = n.extras == null ? null : n.extras.getCharSequence(Notification.EXTRA_TEXT);
        String s = (String.valueOf(tit) + " " + String.valueOf(txt)).toLowerCase(java.util.Locale.ROOT);
        return s.contains("incoming call") || s.contains("is calling");
    }

    private synchronized void startCallRing(String key, boolean messenger) {
        if (key.equals(callKey) && callPlayer != null) return;
        stopCallRing();
        callKey = key;
        try {
            AudioManager am = (AudioManager) getSystemService(Context.AUDIO_SERVICE);
            if (am != null) am.requestAudioFocus(null, AudioManager.STREAM_MUSIC, AudioManager.AUDIOFOCUS_GAIN_TRANSIENT_EXCLUSIVE);
            String asset = messenger ? "sounds/mivr_traditional_ringtone.ogg" : "sounds/oculus_parties_ringtone.ogg";
            callPlayer = new MediaPlayer();
            callPlayer.setAudioAttributes(new AudioAttributes.Builder()
                    .setUsage(AudioAttributes.USAGE_MEDIA)
                    .setContentType(AudioAttributes.CONTENT_TYPE_MUSIC)
                    .build());
            callPlayer.setDataSource(AssetVault.createMediaDataSource(this, asset));
            callPlayer.setLooping(true);
            callPlayer.prepare();
            callPlayer.start();
        } catch (Throwable ignored) { stopCallRing(); }
    }

    private synchronized void stopCallRing() {
        callKey = null;
        if (callPlayer != null) {
            try { callPlayer.stop(); } catch (Throwable ignored) { }
            try { callPlayer.release(); } catch (Throwable ignored) { }
            callPlayer = null;
        }
        try {
            AudioManager am = (AudioManager) getSystemService(Context.AUDIO_SERVICE);
            if (am != null) am.abandonAudioFocus(null);
        } catch (Throwable ignored) { }
    }

    private static final java.util.concurrent.ConcurrentHashMap<String, Long> recentAlertKeys = new java.util.concurrent.ConcurrentHashMap<>();

    private static boolean isSilentProgressUpdate(StatusBarNotification sbn) {
        if (sbn == null) return true;
        if (sbn.isOngoing()) return true;
        Notification n = sbn.getNotification();
        if (n == null) return true;
        if (n.extras != null) {
            int pMax = n.extras.getInt(Notification.EXTRA_PROGRESS_MAX, 0);
            boolean pInd = n.extras.getBoolean(Notification.EXTRA_PROGRESS_INDETERMINATE, false);
            if (pMax > 0 || pInd) return true;
        }
        String pkg = sbn.getPackageName();
        if ("com.android.providers.downloads".equals(pkg) && Notification.CATEGORY_PROGRESS.equals(n.category)) return true;
        long now = android.os.SystemClock.uptimeMillis();
        Long prev = recentAlertKeys.put(sbn.getKey(), now);
        if (prev != null && (now - prev < 5000L || (n.flags & Notification.FLAG_ONLY_ALERT_ONCE) != 0)) return true;
        return false;
    }

    @Override public void onNotificationPosted(StatusBarNotification sbn) {
        if (isCall(sbn)) startCallRing(sbn.getKey(), sbn.getPackageName().toLowerCase(java.util.Locale.ROOT).contains("messenger"));
        boolean silent = isSilentProgressUpdate(sbn);
        refresh();
        Runnable r = onPosted;
        if (r != null && !silent) r.run();
    }
    @Override public void onNotificationRemoved(StatusBarNotification sbn) {
        if (sbn.getKey().equals(callKey)) stopCallRing();
        recentAlertKeys.remove(sbn.getKey());
        refresh();
    }

    private void refresh() {
        ArrayList<StatusBarNotification> out = new ArrayList<>();
        try {
            StatusBarNotification[] a = getActiveNotifications();
            if (a != null) for (StatusBarNotification n : a) if (!n.isOngoing() && !n.getPackageName().equals(getPackageName())) out.add(n);
        } catch (Exception ignored) {
        }
        Collections.sort(out, (x, y) -> Long.compare(y.getPostTime(), x.getPostTime()));
        active = out;
        HashSet<String> live = new HashSet<>();
        for (StatusBarNotification n : out) live.add(id(n));
        boolean pruned;
        synchronized (hidden) { pruned = hidden.retainAll(live); }   // forget notifications that are gone
        if (pruned) save(this);
        changed();
    }

    static void dismiss(Context c, StatusBarNotification n) {
        hidden.add(id(n));
        save(c);
        NotifListener l = instance;
        if (l != null) try { l.cancelNotification(n.getKey()); } catch (Exception ignored) { }
        changed();
    }

    static boolean canReply(StatusBarNotification sbn) {
        if (sbn == null || sbn.getNotification() == null || sbn.getNotification().actions == null) return false;
        for (Notification.Action a : sbn.getNotification().actions)
            if (a != null && a.getRemoteInputs() != null && a.getRemoteInputs().length > 0 && a.actionIntent != null) return true;
        return false;
    }

    static boolean sendReply(Context c, StatusBarNotification sbn, String replyText) {
        if (sbn == null || sbn.getNotification() == null || sbn.getNotification().actions == null) return false;
        for (Notification.Action a : sbn.getNotification().actions) {
            android.app.RemoteInput[] ris = a == null ? null : a.getRemoteInputs();
            if (ris == null || ris.length == 0 || a.actionIntent == null) continue;
            try {
                android.content.Intent intent = new android.content.Intent();
                android.os.Bundle bundle = new android.os.Bundle();
                bundle.putCharSequence(ris[0].getResultKey(), replyText);
                android.app.RemoteInput.addResultsToIntent(ris, intent, bundle);
                a.actionIntent.send(c, 0, intent);
                return true;
            } catch (Throwable ignored) { }
        }
        return false;
    }

    static synchronized void playCallSound(Context c, boolean messenger) {
        playLoopingSound(c, messenger ? "sounds/mivr_traditional_ringtone.ogg" : "sounds/oculus_parties_ringtone.ogg");
    }

    /** Official v44 outgoing calling ringback tone (2.80s loop, verified from SocialPlatform.apk). */
    static synchronized void playRingbackSound(Context c) {
        playLoopingSound(c, "sounds/msgr_vr_ringback.ogg");
    }

    private static synchronized void playLoopingSound(Context c, String asset) {
        stopCallSound(c);
        try {
            callPlayer = new MediaPlayer();
            callPlayer.setAudioAttributes(new AudioAttributes.Builder()
                    .setUsage(AudioAttributes.USAGE_MEDIA)
                    .setContentType(AudioAttributes.CONTENT_TYPE_MUSIC)
                    .build());
            callPlayer.setDataSource(AssetVault.createMediaDataSource(c, asset));
            callPlayer.setLooping(true);
            callPlayer.prepare();
            callPlayer.start();
        } catch (Throwable ignored) { stopCallSound(c); }
    }

    static synchronized void stopCallSound(Context c) {
        callKey = null;
        if (callPlayer != null) {
            try { callPlayer.stop(); } catch (Throwable ignored) { }
            try { callPlayer.release(); } catch (Throwable ignored) { }
            callPlayer = null;
        }
        try {
            AudioManager am = (AudioManager) c.getSystemService(Context.AUDIO_SERVICE);
            if (am != null) am.abandonAudioFocus(null);
        } catch (Throwable ignored) { }
    }

    static void dismissAll(Context c) {
        for (StatusBarNotification n : active) hidden.add(id(n));
        save(c);
        NotifListener l = instance;
        if (l != null) try { l.cancelAllNotifications(); } catch (Exception ignored) { }
        changed();
    }
}
