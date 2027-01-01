package com.stormwiwormpi.metulas;

import android.Manifest;
import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.app.Service;
import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;
import android.content.pm.PackageManager;
import android.content.pm.ServiceInfo;
import android.net.wifi.WifiManager;
import android.os.Build;
import android.os.IBinder;
import android.os.PowerManager;

/**
 * Persistent foreground service that keeps People messaging, friend requests,
 * incoming Party calls, and live Party voice audio active in the background
 * even while playing another VR game or app.
 */
public final class PartyService extends Service {
    static final String ACTION_ENSURE = "com.stormwiwormpi.metulas.PARTY_ENSURE";
    static final String ACTION_UPDATE = "com.stormwiwormpi.metulas.PARTY_UPDATE";
    private static final String CH_SERVICE = "metulas_party_bg";
    private static final String CH_ALERTS = "metulas_party_alerts";
    private static final int NOTIF_ID = 46;

    private static final Object LOCK = new Object();
    private static volatile SocialNet sharedSocial;
    private static volatile SocialNet.Listener uiListener;
    private static volatile boolean uiForeground = false;
    private static volatile PartyService runningService;
    private static volatile boolean micMuteEnforced = false;
    private static final Object MUTE_LOCK = new Object();
    private Thread muteGuardThread;

    static void setSystemMicMute(Context ctx, boolean muted) {
        micMuteEnforced = muted;
        CaptureService.micMuted = muted;
        try {
            android.media.AudioManager am = (android.media.AudioManager) ctx.getApplicationContext().getSystemService(Context.AUDIO_SERVICE);
            if (am != null) am.setMicrophoneMute(muted);
        } catch (Throwable ignored) { }
        synchronized (MUTE_LOCK) { MUTE_LOCK.notifyAll(); }
        if (muted) ensureRunning(ctx);
    }

    private PowerManager.WakeLock wakeLock;
    private WifiManager.WifiLock wifiLock;
    private volatile String lastNotifKey;
    private volatile boolean channelCreated;

    static SocialNet getSocial(Context ctx, SharedPreferences prefs) {
        synchronized (LOCK) {
            if (sharedSocial == null) {
                Context appCtx = ctx.getApplicationContext();
                sharedSocial = new SocialNet(appCtx, prefs, new SocialNet.Listener() {
                    @Override public void onSocialChanged() {
                        SocialNet.Listener l = uiListener;
                        if (l != null) l.onSocialChanged();
                        updateNotification(appCtx);
                    }
                    @Override public void onIncomingMessage(SocialNet.Peer from, String text) {
                        SocialNet.Listener l = uiListener;
                        if (l != null) l.onIncomingMessage(from, text);
                        boolean muted = sharedSocial != null && sharedSocial.isThreadMuted(from.uid);
                        if (!uiForeground && !muted) postAlert(appCtx, 51, "@" + from.username, text, false);
                    }
                    @Override public void onIncomingFriendRequest(SocialNet.Peer from) {
                        SocialNet.Listener l = uiListener;
                        if (l != null) l.onIncomingFriendRequest(from);
                        if (!uiForeground) postAlert(appCtx, 52, "Friend Request", "@" + from.username + " sent you a friend request", false);
                    }
                    @Override public void onIncomingCall(SocialNet.Peer from) {
                        boolean isMsgr = sharedSocial != null && sharedSocial.incomingCallIsMessenger;
                        NotifListener.playCallSound(appCtx, isMsgr);
                        SocialNet.Listener l = uiListener;
                        if (l != null) l.onIncomingCall(from);
                        updateNotification(appCtx);
                        if (!uiForeground) {
                            postAlert(appCtx, 53,
                                    isMsgr ? "Messenger Call" : "Party Invite",
                                    isMsgr ? ("@" + from.username + " is calling you on Messenger") : ("@" + from.username + " invited you to a Party"),
                                    true);
                        }
                    }
                    @Override public void onCallAccepted(SocialNet.Peer from) {
                        NotifListener.stopCallSound(appCtx);
                        SocialNet.Listener l = uiListener;
                        if (l != null) l.onCallAccepted(from);
                        updateNotification(appCtx);
                    }
                    @Override public void onCallEnded(SocialNet.Peer from) {
                        NotifListener.stopCallSound(appCtx);
                        SocialNet.Listener l = uiListener;
                        if (l != null) l.onCallEnded(from);
                        updateNotification(appCtx);
                    }
                    @Override public void onGameInvite(SocialNet.Peer from, String pkg, String label) {
                        SocialNet.Listener l = uiListener;
                        if (l != null) l.onGameInvite(from, pkg, label);
                        if (!uiForeground) postAlert(appCtx, 54, "Game Invite", "@" + from.username + " invited you to " + label, true);
                    }
                    @Override public void onGameInviteReply(SocialNet.Peer from, String status, String label) {
                        SocialNet.Listener l = uiListener;
                        if (l != null) l.onGameInviteReply(from, status, label);
                    }
                });
            }
            return sharedSocial;
        }
    }

    static void setUiListener(SocialNet.Listener l) { uiListener = l; }

    static void setUiForeground(boolean fg) { uiForeground = fg; }

    static void ensureRunning(Context ctx) {
        try {
            PartyService svc = runningService;
            if (svc != null) { svc.refreshForegroundState(); return; }
            Intent i = new Intent(ctx.getApplicationContext(), PartyService.class).setAction(ACTION_ENSURE);
            ctx.getApplicationContext().startForegroundService(i);
        } catch (Throwable ignored) { }
    }

    static void updateNotification(Context ctx) {
        PartyService svc = runningService;
        if (svc != null) {
            svc.refreshForegroundState();
        } else if (sharedSocial != null && (sharedSocial.activePartyWith != null || sharedSocial.incomingCallPeer != null)) {
            ensureRunning(ctx);
        }
    }

    private static void postAlert(Context ctx, int id, String title, String body, boolean high) {
        try {
            NotificationManager nm = (NotificationManager) ctx.getSystemService(NOTIFICATION_SERVICE);
            if (nm == null) return;
            nm.createNotificationChannel(new NotificationChannel(CH_ALERTS, "People & Parties", NotificationManager.IMPORTANCE_HIGH));
            Intent open = new Intent(ctx, MainActivity.class)
                    .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_REORDER_TO_FRONT | Intent.FLAG_ACTIVITY_SINGLE_TOP);
            PendingIntent pi = PendingIntent.getActivity(ctx, id, open, PendingIntent.FLAG_UPDATE_CURRENT | PendingIntent.FLAG_IMMUTABLE);
            Notification n = new Notification.Builder(ctx, CH_ALERTS)
                    .setSmallIcon(R.mipmap.ic_launcher)
                    .setContentTitle(title)
                    .setContentText(body)
                    .setContentIntent(pi)
                    .setAutoCancel(true)
                    .setCategory(high ? Notification.CATEGORY_CALL : Notification.CATEGORY_MESSAGE)
                    .build();
            nm.notify(id, n);
        } catch (Throwable ignored) { }
    }

    @Override public IBinder onBind(Intent intent) { return null; }

    @Override public void onCreate() {
        super.onCreate();
        runningService = this;
        SharedPreferences prefs = getSharedPreferences("v40shell", MODE_PRIVATE);
        // Never leave a user permanently muted across cold process restarts
        micMuteEnforced = false;
        CaptureService.micMuted = false;
        prefs.edit().putBoolean("mic_muted", false).apply();
        try {
            android.media.AudioManager am = (android.media.AudioManager) getSystemService(Context.AUDIO_SERVICE);
            if (am != null) am.setMicrophoneMute(false);
        } catch (Throwable ignored) { }
        getSocial(this, prefs);
        OverlayBridgeServer.ensureStarted();
        refreshForegroundState();
        startMuteGuard();
    }

    private void startMuteGuard() {
        if (muteGuardThread != null && muteGuardThread.isAlive()) return;
        muteGuardThread = new Thread(() -> {
            android.media.AudioManager am = (android.media.AudioManager) getSystemService(Context.AUDIO_SERVICE);
            while (runningService == this) {
                try {
                    if (micMuteEnforced) {
                        if (am != null && !am.isMicrophoneMute()) am.setMicrophoneMute(true);
                        synchronized (MUTE_LOCK) { MUTE_LOCK.wait(1200); }
                    } else {
                        synchronized (MUTE_LOCK) { MUTE_LOCK.wait(60_000); }
                    }
                } catch (InterruptedException e) {
                    return;
                } catch (Throwable ignored) { }
            }
        }, "metulas-mic-guard");
        muteGuardThread.setDaemon(true);
        muteGuardThread.start();
    }

    @Override public int onStartCommand(Intent intent, int flags, int startId) {
        runningService = this;
        SharedPreferences prefs = getSharedPreferences("v40shell", MODE_PRIVATE);
        getSocial(this, prefs);
        refreshForegroundState(true);
        return START_STICKY;
    }

    private void refreshForegroundState() { refreshForegroundState(false); }

    private void refreshForegroundState(boolean force) {
        try {
            SocialNet sn = sharedSocial;
            boolean inCall = sn != null && (sn.activePartyWith != null || sn.isVoiceActive());
            boolean ringing = sn != null && sn.incomingCallPeer != null && !inCall;
            boolean isMsgr = sn != null && (inCall ? sn.activeCallIsMessenger : sn.incomingCallIsMessenger);
            String title = inCall ? (isMsgr ? "Messenger Call" : "Party Active")
                    : ringing ? (isMsgr ? "Incoming Messenger Call" : "Incoming Party Invite")
                    : "People";
            String text = inCall ? ((isMsgr ? "In Messenger call with " : "In Party with ") + sn.activePartyWith + (sn.isMicMuted() ? " · Muted" : ""))
                    : ringing ? ("@" + sn.incomingCallPeer.username + (isMsgr ? " is calling you" : " invited you to a Party"))
                    : "Connected for calls and messages";
            boolean hasMic = checkSelfPermission(Manifest.permission.RECORD_AUDIO) == PackageManager.PERMISSION_GRANTED;
            String key = title + "|" + text + "|" + inCall + "|" + ringing + "|" + hasMic;
            updateLocks(inCall || ringing);
            if (!force && key.equals(lastNotifKey)) return;
            lastNotifKey = key;
            if (!channelCreated) {
                NotificationManager nm = (NotificationManager) getSystemService(NOTIFICATION_SERVICE);
                if (nm != null) {
                    nm.createNotificationChannel(new NotificationChannel(CH_SERVICE, "Party & Voice", NotificationManager.IMPORTANCE_LOW));
                    channelCreated = true;
                }
            }
            Intent open = new Intent(this, MainActivity.class)
                    .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_REORDER_TO_FRONT | Intent.FLAG_ACTIVITY_SINGLE_TOP);
            PendingIntent pi = PendingIntent.getActivity(this, NOTIF_ID, open, PendingIntent.FLAG_UPDATE_CURRENT | PendingIntent.FLAG_IMMUTABLE);
            Notification n = new Notification.Builder(this, CH_SERVICE)
                    .setSmallIcon(R.mipmap.ic_launcher)
                    .setContentTitle(title)
                    .setContentText(text)
                    .setContentIntent(pi)
                    .setOngoing(true)
                    .build();
            if (Build.VERSION.SDK_INT >= 30) {
                int fgsType = (hasMic && inCall)
                        ? (ServiceInfo.FOREGROUND_SERVICE_TYPE_DATA_SYNC | ServiceInfo.FOREGROUND_SERVICE_TYPE_MICROPHONE)
                        : ServiceInfo.FOREGROUND_SERVICE_TYPE_DATA_SYNC;
                try {
                    startForeground(NOTIF_ID, n, fgsType);
                } catch (Throwable e) {
                    try {
                        startForeground(NOTIF_ID, n, ServiceInfo.FOREGROUND_SERVICE_TYPE_DATA_SYNC);
                    } catch (Throwable e2) {
                        if (Build.VERSION.SDK_INT < 34) {
                            try { startForeground(NOTIF_ID, n); } catch (Throwable e3) { stopSelf(); }
                        } else {
                            stopSelf();
                        }
                    }
                }
            } else {
                startForeground(NOTIF_ID, n);
            }
        } catch (Throwable ignored) { }
    }

    private void updateLocks(boolean active) {
        try {
            if (active) {
                if (wakeLock == null) {
                    PowerManager pm = (PowerManager) getSystemService(POWER_SERVICE);
                    if (pm != null) {
                        wakeLock = pm.newWakeLock(PowerManager.PARTIAL_WAKE_LOCK, "metulas:party_voice");
                        wakeLock.setReferenceCounted(false);
                    }
                }
                if (wakeLock != null && !wakeLock.isHeld()) wakeLock.acquire(4 * 3600_000L);
                if (wifiLock == null) {
                    WifiManager wm = (WifiManager) getApplicationContext().getSystemService(WIFI_SERVICE);
                    if (wm != null) {
                        wifiLock = wm.createWifiLock(WifiManager.WIFI_MODE_FULL_HIGH_PERF, "metulas:party_wifi");
                        wifiLock.setReferenceCounted(false);
                    }
                }
                if (wifiLock != null && !wifiLock.isHeld()) wifiLock.acquire();
            } else {
                if (wakeLock != null && wakeLock.isHeld()) wakeLock.release();
                if (wifiLock != null && wifiLock.isHeld()) wifiLock.release();
            }
        } catch (Throwable ignored) { }
    }

    @Override public void onDestroy() {
        runningService = null;
        updateLocks(false);
        super.onDestroy();
    }
}
