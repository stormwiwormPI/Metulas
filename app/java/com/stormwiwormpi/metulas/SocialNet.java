package com.stormwiwormpi.metulas;

import android.Manifest;
import android.content.Context;
import android.content.SharedPreferences;
import android.content.pm.PackageManager;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.media.AudioAttributes;
import android.media.AudioFormat;
import android.media.AudioManager;
import android.media.AudioRecord;
import android.media.AudioTrack;
import android.media.MediaRecorder;
import android.media.audiofx.AcousticEchoCanceler;
import android.media.audiofx.AutomaticGainControl;
import android.media.audiofx.NoiseSuppressor;
import android.net.wifi.WifiManager;
import android.security.keystore.KeyGenParameterSpec;
import android.security.keystore.KeyProperties;
import android.util.Base64;

import org.json.JSONArray;
import org.json.JSONObject;

import java.io.BufferedReader;
import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.InputStreamReader;
import java.io.OutputStreamWriter;
import java.io.PrintWriter;
import java.net.DatagramPacket;
import java.net.DatagramSocket;
import java.net.InetAddress;
import java.net.InetSocketAddress;
import java.net.MulticastSocket;
import java.net.ServerSocket;
import java.net.Socket;
import java.nio.charset.StandardCharsets;
import java.security.KeyStore;
import java.security.MessageDigest;
import java.security.SecureRandom;
import java.util.ArrayList;
import java.util.Collections;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.Set;
import java.util.UUID;
import java.util.concurrent.ConcurrentHashMap;

import javax.crypto.Cipher;
import javax.crypto.KeyGenerator;
import javax.crypto.SecretKey;
import javax.crypto.SecretKeyFactory;
import javax.crypto.spec.GCMParameterSpec;
import javax.crypto.spec.PBEKeySpec;
import javax.crypto.spec.SecretKeySpec;

/**
 * On-device peer-to-peer social, messaging, friend requests, unique username registry,
 * blocking, and persistent background Party voice engine.
 */
final class SocialNet {
    static final int DISC_PORT = 41440;
    static final int TCP_PORT = 41441;
    static final int VOICE_PORT = 41442;
    private static final String MCAST_GROUP = "239.255.41.44";
    private static final String TOPIC_USERS = "metulas/v5/users/";
    private static final String TOPIC_PFP = "metulas/v5/pfp/";
    private static final String TOPIC_INBOX = "metulas/v5/inbox/";
    private static final String TOPIC_VOICE = "metulas/v5/voice/";
    private static final String TOPIC_SCREEN = "metulas/v5/screen/";
    private static final String TOPIC_VAULT = "metulas/v7/vault/";
    private static final String TOPIC_PING = "metulas/v5/ping";
    private static final byte[] PUNCH_REQ = "MTPUNCH1".getBytes(StandardCharsets.US_ASCII);
    private static final byte[] PUNCH_ACK = "MTPUNCH2".getBytes(StandardCharsets.US_ASCII);
    private static final byte[] PUNCH_OK  = "MTPUNCH3".getBytes(StandardCharsets.US_ASCII);
    private static final byte[] PUNCH_KA  = "MTKEEP01".getBytes(StandardCharsets.US_ASCII);
    private static final byte[] HD_PCM_TAG  = "MTHD".getBytes(StandardCharsets.US_ASCII);
    private static final byte[] SCR_TAG  = "MTSC".getBytes(StandardCharsets.US_ASCII);
    private static final byte[] SCR_CAP  = "MTSA".getBytes(StandardCharsets.US_ASCII);
    private static final byte[] HD_ULAW_TAG = "MTHU".getBytes(StandardCharsets.US_ASCII);
    private static final int VOICE_RATE_HD = 24000;
    private static final int VOICE_RATE_WIDE = 16000;
    private static final String[][] STUN_SERVERS = {
            {"stun.l.google.com", "19302"},
            {"stun1.l.google.com", "19302"},
            {"stun.cloudflare.com", "3478"}
    };

    static final class Peer {
        String uid, username, ip, status = "In Home";
        volatile String homeName = "";
        int avatarIdx;
        long lastSeen;
        long lastLanSeen;
        boolean friend;
        boolean incomingReq;
        boolean outgoingReq;
        boolean v5User;

        boolean isOnline() { return lastSeen > 0 && System.currentTimeMillis() - lastSeen < 75_000L; }
        boolean isLanFresh() { return ip != null && !ip.isEmpty() && lastLanSeen > 0 && System.currentTimeMillis() - lastLanSeen < 20_000L; }
        boolean isPendingName() { return uid != null && uid.startsWith("pending:"); }
    }

    static final class ChatMsg {
        final String id;
        final boolean me;
        final String text;
        final long ts;
        volatile String reaction;
        volatile boolean unsent;
        ChatMsg(String id, boolean me, String text, long ts, String reaction, boolean unsent) {
            this.id = (id == null || id.isEmpty()) ? ("m_" + ts) : id;
            this.me = me;
            this.text = text;
            this.ts = ts;
            this.reaction = reaction == null ? "" : reaction;
            this.unsent = unsent;
        }
        ChatMsg(boolean me, String text, long ts) { this(null, me, text, ts, "", false); }
    }

    interface Listener {
        void onSocialChanged();
        void onIncomingMessage(Peer from, String text);
        void onIncomingFriendRequest(Peer from);
        void onIncomingCall(Peer from);
        void onCallAccepted(Peer from);
        void onCallEnded(Peer from);
        void onGameInvite(Peer from, String pkg, String label);
        void onGameInviteReply(Peer from, String status, String label);
    }

    interface ResultCallback {
        void onResult(boolean ok, String message);
    }

    private final Context ctx;
    private final SharedPreferences prefs;
    private final Listener listener;
    volatile String myUid;
    private volatile String acctFileSuffix = "";

    final ConcurrentHashMap<String, Peer> peers = new ConcurrentHashMap<>();
    final ConcurrentHashMap<String, List<ChatMsg>> chats = new ConcurrentHashMap<>();
    final ConcurrentHashMap<String, Integer> unreadCounts = new ConcurrentHashMap<>();
    final Set<String> mutedThreads = Collections.newSetFromMap(new ConcurrentHashMap<>());
    final ConcurrentHashMap<String, Bitmap> avatars = new ConcurrentHashMap<>();
    final Set<String> blockedUids = Collections.newSetFromMap(new ConcurrentHashMap<>());
    final ConcurrentHashMap<String, String> blockedNames = new ConcurrentHashMap<>();
    // Maps lowercase username -> uid of every user seen on the network so taken usernames stay unique
    final ConcurrentHashMap<String, String> claimedNames = new ConcurrentHashMap<>();
    // Maps anonymized vault slotId -> latest AES-256-GCM encrypted account bundle JSON
    final ConcurrentHashMap<String, String> vaultRecords = new ConcurrentHashMap<>();
    private final Object vaultWaitLock = new Object();
    private volatile byte[] activeVaultKey = null;

    // Process-wide live Party & Messenger call state (persists while playing other VR games!)
    volatile String activePartyWith = null;
    volatile String activePartyUid = null;
    volatile Peer incomingCallPeer = null;
    volatile int partyVoiceMode = 0; // 0=Party, 1=Mute, 2=App
    volatile boolean activeCallIsMessenger = false;
    volatile boolean incomingCallIsMessenger = false;
    volatile boolean activeCallConnected = false;
    volatile boolean lastCallWasMessenger = false;

    // Real-time voice activity levels (0..1) for crisp speaking-only green rings in calls
    volatile float localSpeakLevel = 0f;
    volatile float remoteSpeakLevel = 0f;
    volatile long localSpeakAt = 0L;
    volatile long remoteSpeakAt = 0L;

    // Live Party Call Screen Sharing state
    final Object screenLock = new Object();
    volatile boolean localScreenSharing = false;
    volatile Bitmap remoteScreenBitmap = null;
    volatile Bitmap localScreenPreview = null;
    volatile String remoteScreenSharer = null;
    volatile long remoteScreenUpdatedAt = 0L;
    private volatile String screenRoomTopic = null;

    // Pending in-call game invite received from peer
    volatile String pendingInviteFromUid = null;
    volatile String pendingInviteFromName = null;
    volatile String pendingInvitePkg = null;
    volatile String pendingInviteLabel = null;
    volatile long pendingInviteAt = 0L;

    private volatile boolean alive = true;
    private volatile boolean voiceActive = false;
    private volatile boolean micMuted = false;
    private volatile boolean peerSupportsHdVoice = false;
    private volatile String voicePeerIp = null;
    private volatile String voicePeerUid = null;
    private volatile String voiceRoomTopic = null;
    private volatile int voiceGen = 0;
    private volatile long lastDirectAudioRxAt = 0;
    private volatile long lastP2pRxAt = 0;
    private volatile String myPubIp = null;
    private volatile int myPubPort = 0;
    private volatile long lastP2pAddrSentAt = 0;
    private volatile String p2pPeerUid = null;
    private volatile String p2pPeerIp = null;
    private volatile int p2pPeerPort = 0;
    private volatile InetAddress p2pPeerAddr = null;
    private volatile boolean p2pConfirmed = false;
    private volatile String currentActivity = "In Home";
    private volatile String myHomeName = "";
    private volatile long lastPeerAliveAt = 0;
    private volatile boolean peerHb = false;
    private volatile boolean peerScreenUdp = false;
    private volatile long peerConfirmedMyUdpAt = 0;
    private volatile boolean peerSentUdpAck = false;
    private int screenFrameId = 0;
    private volatile long lastScreenMqttAt = 0, lastScreenNotifyAt = 0;
    private int scrFrameId = -1, scrCnt = 0, scrGot = 0, scrTotal = 0;
    private byte[][] scrParts = null;
    private final Object trackLock = new Object();
    private volatile AudioTrack voiceTrack = null;
    private volatile int voiceTrackRate = VOICE_RATE_HD;
    volatile float callVolume = 1.0f;
    private final java.util.concurrent.ArrayBlockingQueue<byte[]> voicePlayQueue = new java.util.concurrent.ArrayBlockingQueue<>(32);
    private volatile byte[] pendingRemoteScreenJpg = null;
    private final java.util.concurrent.atomic.AtomicBoolean screenDecodeBusy = new java.util.concurrent.atomic.AtomicBoolean(false);
    private final java.util.concurrent.ExecutorService screenDecodeExec = java.util.concurrent.Executors.newSingleThreadExecutor(r -> {
        Thread t = new Thread(r, "metulas-scr-dec");
        t.setDaemon(true);
        return t;
    });
    private final Set<String> seenMsgIds = Collections.newSetFromMap(new ConcurrentHashMap<>());

    private WifiManager.MulticastLock mcastLock;
    private ServerSocket tcpServer;
    private DatagramSocket voiceSock;
    private MqttRelay relay;

    SocialNet(Context ctx, SharedPreferences prefs, Listener listener) {
        this.ctx = ctx.getApplicationContext();
        this.prefs = prefs;
        this.listener = listener;
        String id = prefs.getString("social_uid", "");
        if (id.isEmpty()) {
            id = UUID.randomUUID().toString().replace("-", "").substring(0, 16);
            prefs.edit().putString("social_uid", id).apply();
        }
        String activeAcct = prefs.getString("active_account_id", "admin");
        if (activeAcct != null && !"admin".equals(activeAcct) && !activeAcct.isEmpty()) {
            String acctUid = prefs.getString("social_uid_" + activeAcct, "");
            if (acctUid.isEmpty()) {
                acctUid = UUID.randomUUID().toString().replace("-", "").substring(0, 16);
                prefs.edit().putString("social_uid_" + activeAcct, acctUid).apply();
            }
            this.myUid = acctUid;
            this.acctFileSuffix = "_" + activeAcct;
        } else {
            this.myUid = id;
            this.acctFileSuffix = "";
        }
        loadState();
        startNetwork();
    }

    /** Switches all social data (UID, friends, chats, blocked list, muted threads, presence) to the selected headset account. */
    synchronized void switchAccount(String accountId, boolean isAdmin) {
        String nextSuffix = (isAdmin || accountId == null || accountId.isEmpty() || "admin".equals(accountId)) ? "" : ("_" + accountId);
        String nextUidKey = nextSuffix.isEmpty() ? "social_uid" : ("social_uid" + nextSuffix);
        String nextUid = prefs.getString(nextUidKey, "");
        if (nextUid.isEmpty()) {
            nextUid = UUID.randomUUID().toString().replace("-", "").substring(0, 16);
            prefs.edit().putString(nextUidKey, nextUid).apply();
        }
        if (nextUid.equals(myUid) && nextSuffix.equals(acctFileSuffix)) {
            publishGlobalProfile();
            publishGlobalPfp();
            return;
        }
        if (voiceActive || activePartyWith != null || incomingCallPeer != null) endCall();
        saveState();
        saveChats();
        String oldUid = myUid;
        MqttRelay r = relay;
        if (r != null && r.isConnected() && oldUid != null) {
            r.unsubscribe(TOPIC_INBOX + oldUid);
        }
        for (Peer p : peers.values()) {
            p.friend = false;
            p.incomingReq = false;
            p.outgoingReq = false;
        }
        chats.clear();
        unreadCounts.clear();
        mutedThreads.clear();
        blockedUids.clear();
        blockedNames.clear();
        seenMsgIds.clear();
        pendingInvitePkg = null;
        pendingInviteLabel = null;
        activeVaultKey = null;
        myUid = nextUid;
        acctFileSuffix = nextSuffix;
        loadState();
        loadLocalWrappedVaultKey();
        if (r != null && r.isConnected()) {
            r.subscribe(TOPIC_INBOX + myUid);
            publishGlobalProfile();
            publishGlobalPfp();
            r.publish(TOPIC_PING, "WHO|" + myUid, false);
        }
        broadcastOnce();
        listener.onSocialChanged();
    }

    /** Validates username format and checks uniqueness across all discovered, active & password-backed users. */
    String validateUsername(String raw) {
        if (raw == null) return "Enter a username";
        String u = raw.trim().replaceFirst("^@", "");
        if (u.length() < 3) return "Username must be at least 3 characters";
        if (u.length() > 20) return "Username must be 20 characters or fewer";
        if (!u.matches("[A-Za-z0-9._-]+")) return "Only letters, numbers, . _ - allowed";
        String lower = u.toLowerCase(Locale.ROOT);
        String owner = claimedNames.get(lower);
        if (owner != null && !myUid.equals(owner)) return "Username is already taken";
        String vSlot = vaultSlotOf(lower);
        if (vaultRecords.containsKey(vSlot) && !lower.equals(myUsername().toLowerCase(Locale.ROOT))) {
            return "Username @" + u + " is protected — tap Log In";
        }
        for (Peer p : peers.values()) {
            if (!myUid.equals(p.uid) && !p.isPendingName() && p.username != null
                    && p.username.toLowerCase(Locale.ROOT).equals(lower)) {
                return "Username is already taken";
            }
        }
        return null;
    }

    /** Checks if a username is available for a brand-new headset account (blocks any local, global, or password-backed user). */
    void checkUsernameAvailableAsync(String raw, ResultCallback cb) {
        final String u = raw == null ? "" : raw.trim().replaceFirst("^@", "");
        if (u.length() < 3) { if (cb != null) cb.onResult(false, "Username must be at least 3 characters"); return; }
        if (u.length() > 20) { if (cb != null) cb.onResult(false, "Username must be 20 characters or fewer"); return; }
        if (!u.matches("[A-Za-z0-9._-]+")) { if (cb != null) cb.onResult(false, "Only letters, numbers, . _ - allowed"); return; }
        final String lower = u.toLowerCase(Locale.ROOT);
        if (lower.equals(myUsername().toLowerCase(Locale.ROOT)) || claimedNames.containsKey(lower) || vaultRecords.containsKey(vaultSlotOf(lower))) {
            if (cb != null) cb.onResult(false, "Username @" + u + " is already taken");
            return;
        }
        for (Peer p : peers.values()) {
            if (!p.isPendingName() && p.username != null && p.username.toLowerCase(Locale.ROOT).equals(lower)) {
                if (cb != null) cb.onResult(false, "Username @" + u + " is already taken");
                return;
            }
        }
        new Thread(() -> {
            sendWhois(lower);
            MqttRelay r = relay;
            if (r != null && r.isConnected()) r.subscribe(TOPIC_VAULT + vaultSlotOf(lower));
            try { Thread.sleep(380); } catch (InterruptedException ignored) { }
            boolean taken = claimedNames.containsKey(lower) || vaultRecords.containsKey(vaultSlotOf(lower))
                    || lower.equals(myUsername().toLowerCase(Locale.ROOT));
            if (!taken) {
                for (Peer p : peers.values()) {
                    if (!p.isPendingName() && p.username != null && p.username.toLowerCase(Locale.ROOT).equals(lower)) {
                        taken = true; break;
                    }
                }
            }
            if (cb != null) cb.onResult(!taken, taken ? ("Username @" + u + " is already taken") : "OK");
        }, "metulas-check-user").start();
    }

    /** Smoothed 0..1 speaking intensity for clean green voice-activity outline around your PFP. */
    float getLocalSpeakAlpha() {
        if (!voiceActive || micMuted || partyVoiceMode == 2) return 0f;
        long age = System.currentTimeMillis() - localSpeakAt;
        if (age > 260L) return 0f;
        float lvl = localSpeakLevel;
        if (lvl < 0.032f) return 0f;
        float decay = age < 120L ? 1f : Math.max(0f, 1f - (age - 120L) / 140f);
        return Math.min(1f, (lvl - 0.032f) / 0.14f) * decay;
    }

    /** Smoothed 0..1 speaking intensity for clean green voice-activity outline around the remote caller's PFP. */
    float getRemoteSpeakAlpha() {
        if (!voiceActive || !activeCallConnected) return 0f;
        long age = System.currentTimeMillis() - remoteSpeakAt;
        if (age > 280L) return 0f;
        float lvl = remoteSpeakLevel;
        if (lvl < 0.028f) return 0f;
        float decay = age < 140L ? 1f : Math.max(0f, 1f - (age - 140L) / 140f);
        return Math.min(1f, (lvl - 0.028f) / 0.14f) * decay;
    }

    boolean isLocalSpeaking() { return getLocalSpeakAlpha() > 0.12f; }
    boolean isRemoteSpeaking() { return getRemoteSpeakAlpha() > 0.12f; }

    void setLocalScreenSharing(boolean on) {
        if (localScreenSharing == on) return;
        localScreenSharing = on;
        if (!on) {
            synchronized (screenLock) { localScreenPreview = null; }
            String st = screenRoomTopic;
            MqttRelay r = relay;
            if (st != null && r != null && r.isConnected()) {
                r.publish(st + myUid, new byte[0], false);
            }
        }
        listener.onSocialChanged();
    }

    void setLocalScreenPreview(Bitmap b) {
        if (!localScreenSharing) return;
        synchronized (screenLock) { localScreenPreview = b; }
    }

    private boolean directPathOk() {
        long now = System.currentTimeMillis();
        Peer vp = voicePeerUid != null ? peers.get(voicePeerUid) : null;
        if (vp != null && vp.isLanFresh() && now - lastDirectAudioRxAt < 8000L) return true;
        return p2pConfirmed && p2pPeerAddr != null && p2pPeerPort > 0 && now - lastP2pRxAt < 8000L;
    }

    boolean screenDirectReady() { return voiceActive && peerScreenUdp && directPathOk(); }

    private boolean sendDirect(byte[] data, int len) {
        DatagramSocket s = voiceSock;
        if (s == null || s.isClosed()) return false;
        long now = System.currentTimeMillis();
        Peer vp = voicePeerUid != null ? peers.get(voicePeerUid) : null;
        try {
            if (vp != null && vp.isLanFresh() && now - lastDirectAudioRxAt < 8000L) {
                s.send(new DatagramPacket(data, len, InetAddress.getByName(vp.ip), VOICE_PORT));
                return true;
            }
            InetAddress a = p2pPeerAddr;
            int pt = p2pPeerPort;
            if (p2pConfirmed && a != null && pt > 0 && now - lastP2pRxAt < 8000L) {
                s.send(new DatagramPacket(data, len, a, pt));
                return true;
            }
        } catch (Throwable ignored) { }
        return false;
    }

    /** Splits a JPEG into 1280-byte UDP chunks ("MTSC" + frameId + idx + count) for smooth 30-40 fps direct screen sharing. */
    private boolean sendScreenUdp(byte[] jpg) {
        final int CHUNK = 1280;
        int cnt = (jpg.length + CHUNK - 1) / CHUNK;
        if (cnt <= 0 || cnt > 250) return false;
        int id = ++screenFrameId;
        byte[] pk = new byte[12 + CHUNK];
        System.arraycopy(SCR_TAG, 0, pk, 0, 4);
        pk[4] = (byte) (id >> 24); pk[5] = (byte) (id >> 16); pk[6] = (byte) (id >> 8); pk[7] = (byte) id;
        pk[10] = (byte) (cnt >> 8); pk[11] = (byte) cnt;
        for (int i = 0; i < cnt; i++) {
            int off = i * CHUNK, n = Math.min(CHUNK, jpg.length - off);
            pk[8] = (byte) (i >> 8); pk[9] = (byte) i;
            System.arraycopy(jpg, off, pk, 12, n);
            if (!sendDirect(pk, 12 + n)) return i > 0;
            if ((i & 5) == 5 && i + 1 < cnt) java.util.concurrent.locks.LockSupport.parkNanos(120_000L);
        }
        return true;
    }

    private void handleScreenChunk(byte[] b, int len) {
        if (len <= 12) return;
        int id = ((b[4] & 255) << 24) | ((b[5] & 255) << 16) | ((b[6] & 255) << 8) | (b[7] & 255);
        int idx = ((b[8] & 255) << 8) | (b[9] & 255);
        int cnt = ((b[10] & 255) << 8) | (b[11] & 255);
        if (cnt <= 0 || cnt > 250 || idx >= cnt) return;
        if (id != scrFrameId) {
            if (id < scrFrameId && scrFrameId - id < 1000) return;   // late chunk of an older frame
            scrFrameId = id; scrCnt = cnt; scrGot = 0; scrTotal = 0;
            scrParts = new byte[cnt][];
        }
        byte[][] parts = scrParts;
        if (parts == null || idx >= parts.length || parts[idx] != null) return;
        parts[idx] = java.util.Arrays.copyOfRange(b, 12, len);
        scrTotal += len - 12;
        if (++scrGot == scrCnt) {
            byte[] all = new byte[scrTotal];
            int o = 0;
            for (byte[] q : parts) { System.arraycopy(q, 0, all, o, q.length); o += q.length; }
            scrParts = null;
            applyRemoteScreen(all);
        }
    }

    private void applyRemoteScreen(byte[] jpg) {
        pendingRemoteScreenJpg = jpg;
        if (!screenDecodeBusy.compareAndSet(false, true)) return;
        screenDecodeExec.execute(() -> {
            try {
                while (true) {
                    byte[] next = pendingRemoteScreenJpg;
                    pendingRemoteScreenJpg = null;
                    if (next == null) break;
                    try {
                        BitmapFactory.Options opts = new BitmapFactory.Options();
                        opts.inPreferredConfig = Bitmap.Config.ARGB_8888;
                        Bitmap b = BitmapFactory.decodeByteArray(next, 0, next.length, opts);
                        if (b != null && !b.isRecycled() && b.getWidth() > 0 && b.getHeight() > 0) {
                            synchronized (screenLock) { remoteScreenBitmap = b; }
                            remoteScreenSharer = activePartyWith != null ? activePartyWith : "Peer";
                            long now = System.currentTimeMillis();
                            remoteScreenUpdatedAt = now;
                            if (now - lastScreenNotifyAt >= 25) { lastScreenNotifyAt = now; listener.onSocialChanged(); }
                        }
                    } catch (Throwable ignored) { }
                }
            } finally {
                screenDecodeBusy.set(false);
                if (pendingRemoteScreenJpg != null) applyRemoteScreen(pendingRemoteScreenJpg);
            }
        });
    }

    void publishScreenShareJpeg(byte[] jpg) {
        if (!localScreenSharing || !voiceActive || jpg == null || jpg.length == 0) return;
        if (peerScreenUdp && directPathOk() && sendScreenUdp(jpg)) return;
        // No direct path (or an older peer): relay over MQTT at ~18 fps
        long now = System.currentTimeMillis();
        if (jpg.length > 58_000 || now - lastScreenMqttAt < 55) return;
        lastScreenMqttAt = now;
        String st = screenRoomTopic;
        MqttRelay r = relay;
        if (st != null && r != null && r.isConnected()) {
            r.publish(st + myUid, jpg, false);
        }
    }

    void sendGameInvite(Peer p, String pkg, String label) {
        if (p == null || pkg == null || pkg.isEmpty()) return;
        String b64 = Base64.encodeToString((label == null ? pkg : label).getBytes(StandardCharsets.UTF_8), Base64.NO_WRAP);
        sendSignal(p, "GAME_INVITE|" + myUid + "|" + safe(myUsername()) + "|" + safe(pkg) + "|" + b64);
    }

    void sendGameInviteReply(Peer p, String status, String label) {
        if (p == null) return;
        String b64 = Base64.encodeToString((label == null ? "" : label).getBytes(StandardCharsets.UTF_8), Base64.NO_WRAP);
        sendSignal(p, "GAME_INVITE_REPLY|" + myUid + "|" + safe(myUsername()) + "|" + safe(status) + "|" + b64);
    }

    String myUsername() { return prefs.getString("profile_name", "").trim(); }

    void setHomeName(String name) {
        String n = name == null ? "" : name;
        if (!n.equals(myHomeName)) {
            myHomeName = n;
            publishGlobalProfile();
        }
    }

    void setCurrentActivity(String act) {
        String next = act == null || act.isEmpty() ? "In Home" : act;
        if (!next.equals(currentActivity)) {
            currentActivity = next;
            publishGlobalProfile();
        }
    }

    void setMicMuted(boolean muted) {
        micMuted = muted;
        PartyService.updateNotification(ctx);
    }

    boolean isMicMuted() { return micMuted; }

    boolean isVoiceActive() { return voiceActive; }

    boolean isGuestMode() { return prefs.getBoolean("guest_mode", false) || myUsername().isEmpty(); }

    void setGuestMode(boolean guest) {
        if (guest) {
            if (voiceActive || activePartyWith != null || incomingCallPeer != null) endCall();
            activeVaultKey = null;
            prefs.edit().putBoolean("guest_mode", true).putString("profile_name", "").apply();
        } else {
            prefs.edit().putBoolean("guest_mode", false).apply();
        }
        listener.onSocialChanged();
    }

    /** Probes the network briefly via WHOIS, then claims the username if nobody else owns it. */
    void claimUsernameAsync(String raw, ResultCallback cb) {
        final String u = raw == null ? "" : raw.trim().replaceFirst("^@", "");
        String fastErr = validateUsername(u);
        if (fastErr != null) { if (cb != null) cb.onResult(false, fastErr); return; }
        new Thread(() -> {
            sendWhois(u.toLowerCase(Locale.ROOT));
            try { Thread.sleep(320); } catch (InterruptedException ignored) { }
            String err = validateUsername(u);
            if (err != null) {
                if (cb != null) cb.onResult(false, err);
                return;
            }
            String old = myUsername().toLowerCase(Locale.ROOT);
            if (!old.isEmpty() && myUid.equals(claimedNames.get(old))) claimedNames.remove(old);
            claimedNames.put(u.toLowerCase(Locale.ROOT), myUid);
            prefs.edit().putString("profile_name", u).putBoolean("guest_mode", false).apply();
            broadcastOnce();
            publishGlobalProfile();
            syncEncryptedVaultAsync();
            if (cb != null) cb.onResult(true, "Username set to @" + u);
        }, "metulas-claim").start();
    }

    boolean claimUsername(String raw) {
        String u = raw == null ? "" : raw.trim().replaceFirst("^@", "");
        String err = validateUsername(u);
        if (err != null) return false;
        claimedNames.put(u.toLowerCase(Locale.ROOT), myUid);
        prefs.edit().putString("profile_name", u).putBoolean("guest_mode", false).apply();
        broadcastOnce();
        publishGlobalProfile();
        syncEncryptedVaultAsync();
        return true;
    }

    /** Searches for a user by exact username (with live WHOIS probe) and sends a friend request. */
    void addFriendByUsername(String raw, ResultCallback cb) {
        if (isGuestMode()) { if (cb != null) cb.onResult(false, "Sign in with an account to add friends"); return; }
        final String u = raw == null ? "" : raw.trim().replaceFirst("^@", "");
        if (u.length() < 3) { if (cb != null) cb.onResult(false, "Enter a valid username"); return; }
        if (!u.matches("[A-Za-z0-9._-]+")) { if (cb != null) cb.onResult(false, "Invalid username"); return; }
        if (u.equalsIgnoreCase(myUsername())) { if (cb != null) cb.onResult(false, "You can't add yourself"); return; }
        new Thread(() -> {
            Peer existing = findByUidOrName(u);
            if (existing == null || existing.isPendingName()) {
                sendWhois(u.toLowerCase(Locale.ROOT));
                try { Thread.sleep(600); } catch (InterruptedException ignored) { }
                existing = findByUidOrName(u);
            }
            if (existing == null || existing.isPendingName()) {
                if (cb != null) cb.onResult(false, "No account found for @" + u);
                return;
            }
            if (isBlocked(existing.uid)) {
                if (cb != null) cb.onResult(false, "Unblock @" + existing.username + " in Settings first");
                return;
            }
            if (existing.friend) {
                if (cb != null) cb.onResult(true, "Already friends with @" + existing.username);
                return;
            }
            if (existing.incomingReq) {
                acceptFriendRequest(existing);
                if (cb != null) cb.onResult(true, "You and @" + existing.username + " are now friends");
                return;
            }
            sendFriendRequest(existing);
            if (cb != null) cb.onResult(true, "Friend request sent to @" + existing.username);
        }, "metulas-add-user").start();
    }

    List<Peer> getFriends() {
        ArrayList<Peer> out = new ArrayList<>();
        for (Peer p : peers.values()) {
            if (p.friend && !p.isPendingName() && !myUid.equals(p.uid) && !isBlocked(p.uid)) out.add(p);
        }
        final long wall = System.currentTimeMillis();
        Collections.sort(out, (a, b) -> {
            boolean ao = a.lastSeen > 0 && wall - a.lastSeen < 75_000L, bo = b.lastSeen > 0 && wall - b.lastSeen < 75_000L;     // one clock for the whole sort
            if (ao != bo) return ao ? -1 : 1;
            return a.username.compareToIgnoreCase(b.username);
        });
        return out;
    }

    List<Peer> getRequests() {
        ArrayList<Peer> out = new ArrayList<>();
        for (Peer p : peers.values()) {
            if (p.incomingReq && !p.friend && !myUid.equals(p.uid) && !isBlocked(p.uid)) out.add(p);
        }
        return out;
    }

    List<Peer> getOutgoingRequests() {
        ArrayList<Peer> out = new ArrayList<>();
        for (Peer p : peers.values()) {
            if (p.outgoingReq && !p.friend && !myUid.equals(p.uid) && !isBlocked(p.uid)) out.add(p);
        }
        Collections.sort(out, (a, b) -> a.username.compareToIgnoreCase(b.username));
        return out;
    }

    private Peer[] byOnline = new Peer[0];
    private long byOnlineAt = 0;
    /** Everybody, the ones online first, then by name. Sorted once a second at most: windows ask for it with every picture they draw. */
    private synchronized Peer[] sortedPeers() {
        final long now = android.os.SystemClock.uptimeMillis(), wall = System.currentTimeMillis();
        if (byOnlineAt != 0 && now - byOnlineAt < 1000) return byOnline;
        ArrayList<Object[]> l = new ArrayList<>();
        for (Peer p : peers.values()) {
            String n = p.username;
            if (n != null && !n.isEmpty()) l.add(new Object[]{p, p.lastSeen > 0 && wall - p.lastSeen < 75_000L ? "0" + n.toLowerCase(Locale.ROOT) : "1" + n.toLowerCase(Locale.ROOT)});
        }
        Collections.sort(l, (a, b) -> ((String) a[1]).compareTo((String) b[1]));
        Peer[] r = new Peer[l.size()];
        for (int i = 0; i < r.length; i++) r[i] = (Peer) l.get(i)[0];
        byOnline = r;
        byOnlineAt = now;
        return r;
    }

    List<Peer> getNearbySuggestions() {
        ArrayList<Peer> out = new ArrayList<>();
        for (Peer p : sortedPeers()) {
            if (!p.friend && !p.incomingReq && !p.isPendingName() && !myUid.equals(p.uid) && !isBlocked(p.uid)
                    && p.username != null && !p.username.isEmpty()) {
                out.add(p);
            }
        }
        return out;
    }

    List<String[]> getBlockedList() {
        ArrayList<String[]> out = new ArrayList<>();
        for (String uid : blockedUids) {
            String nm = blockedNames.get(uid);
            out.add(new String[]{uid, nm != null && !nm.isEmpty() ? nm : uid});
        }
        Collections.sort(out, (a, b) -> a[1].compareToIgnoreCase(b[1]));
        return out;
    }

    boolean isBlocked(String uid) { return uid != null && blockedUids.contains(uid); }

    void blockPeer(Peer p) {
        if (p == null || p.uid == null) return;
        blockedUids.add(p.uid);
        if (p.username != null) blockedNames.put(p.uid, p.username);
        p.friend = false;
        p.incomingReq = false;
        p.outgoingReq = false;
        if (p.uid.equals(activePartyUid) || (p.username != null && p.username.equals(activePartyWith))) endCall();
        if (incomingCallPeer != null && p.uid.equals(incomingCallPeer.uid)) {
            incomingCallPeer = null;
            NotifListener.stopCallSound(ctx);
        }
        saveState();
        listener.onSocialChanged();
    }

    void unblockPeer(String uid) {
        if (uid == null) return;
        blockedUids.remove(uid);
        blockedNames.remove(uid);
        saveState();
        listener.onSocialChanged();
    }

    Peer findByUidOrName(String key) {
        if (key == null) return null;
        String clean = key.trim().replaceFirst("^@", "");
        Peer p = peers.get(clean);
        if (p != null) return p;
        Peer pending = null;
        for (Peer q : peers.values()) {
            if (q.username != null && clean.equalsIgnoreCase(q.username)) {
                if (!q.isPendingName()) return q;
                pending = q;
            }
        }
        return pending;
    }

    List<ChatMsg> getChat(String uid) {
        List<ChatMsg> l = chats.get(uid);
        return l == null ? Collections.emptyList() : new ArrayList<>(l);
    }

    int getUnreadCount(String uid) {
        if (uid == null) return 0;
        Integer n = unreadCounts.get(uid);
        return n == null ? 0 : Math.max(0, n);
    }

    int getTotalUnread() {
        int sum = 0;
        for (Map.Entry<String, Integer> e : unreadCounts.entrySet()) {
            if (!mutedThreads.contains(e.getKey()) && e.getValue() != null && e.getValue() > 0) sum += e.getValue();
        }
        return sum;
    }

    void markThreadRead(String uid) {
        if (uid == null) return;
        Integer prev = unreadCounts.remove(uid);
        if (prev != null && prev > 0) listener.onSocialChanged();
    }

    boolean isThreadMuted(String uid) { return uid != null && mutedThreads.contains(uid); }

    void toggleThreadMuted(String uid) {
        if (uid == null || uid.isEmpty()) return;
        if (!mutedThreads.remove(uid)) mutedThreads.add(uid);
        prefs.edit().putStringSet("social_muted_threads" + acctFileSuffix, new java.util.HashSet<>(mutedThreads)).apply();
        listener.onSocialChanged();
    }

    void clearChat(String uid) {
        if (uid == null || uid.isEmpty()) return;
        chats.remove(uid);
        unreadCounts.remove(uid);
        saveChats();
        listener.onSocialChanged();
    }

    private void sendSignal(Peer p, String line) {
        sendSignalWithId(p, line, "mid_" + myUid + "_" + System.nanoTime());
    }

    private void sendSignalReliable(final Peer p, final String line) {
        final String mid = "mid_" + myUid + "_" + System.nanoTime();
        sendSignalWithId(p, line, mid);
        new Thread(() -> {
            long[] delays = {4000, 8000, 15000};
            for (long d : delays) {
                try { Thread.sleep(d); } catch (InterruptedException e) { return; }
                if (!alive) return;
                sendSignalWithId(p, line, mid); // same id: receiver silently ignores copies it already has
            }
        }, "metulas-sig-retry").start();
    }

    private void sendSignalWithId(Peer p, String line, String msgId) {
        if (p == null) return;
        String tagged = line + "|" + msgId;
        if (p.isLanFresh()) sendTcp(p.ip, tagged);
        MqttRelay r = relay;
        if (r != null && p.uid != null && !p.uid.isEmpty() && !p.isPendingName()) {
            r.publish(TOPIC_INBOX + p.uid, tagged, false);
        }
    }

    void sendFriendRequest(Peer p) {
        if (p == null || isBlocked(p.uid)) return;
        p.outgoingReq = true;
        saveState();
        sendSignalReliable(p, "FREQ|" + myUid + "|" + safe(myUsername()) + "|" + prefs.getInt("avatar", 0));
        listener.onSocialChanged();
    }

    void cancelOutgoingRequest(Peer p) {
        if (p == null) return;
        p.outgoingReq = false;
        if (p.isPendingName()) peers.remove(p.uid);
        saveState();
        listener.onSocialChanged();
    }

    void acceptFriendRequest(Peer p) {
        if (p == null) return;
        p.incomingReq = false;
        p.outgoingReq = false;
        p.friend = true;
        saveState();
        sendSignalReliable(p, "FACC|" + myUid + "|" + safe(myUsername()) + "|" + prefs.getInt("avatar", 0));
        requestAvatar(p);
        listener.onSocialChanged();
    }

    void declineFriendRequest(Peer p) {
        if (p == null) return;
        p.incomingReq = false;
        saveState();
        listener.onSocialChanged();
    }

    void removeFriend(Peer p) {
        if (p == null) return;
        p.friend = false;
        p.outgoingReq = false;
        saveState();
        listener.onSocialChanged();
    }

    boolean sendMessage(Peer p, String text) {
        if (isGuestMode() || p == null || text == null || text.trim().isEmpty()) return false;
        String clean = text.trim();
        String msgId = myUid + "_" + System.currentTimeMillis() + "_" + (System.nanoTime() & 0xFFFF);
        appendChat(p.uid, msgId, true, clean);
        sendSignalReliable(p, "MSG|" + myUid + "|" + safe(myUsername()) + "|"
                + Base64.encodeToString(clean.getBytes(StandardCharsets.UTF_8), Base64.NO_WRAP) + "|" + msgId);
        listener.onSocialChanged();
        return true;
    }

    void sendReaction(Peer p, String msgId, String emoji) {
        if (p == null || msgId == null || msgId.isEmpty()) return;
        String next = emoji == null ? "" : emoji;
        List<ChatMsg> list = chats.get(p.uid);
        if (list != null) {
            synchronized (list) {
                for (ChatMsg m : list) {
                    if (msgId.equals(m.id)) {
                        next = next.equals(m.reaction) ? "" : next;
                        m.reaction = next;
                        break;
                    }
                }
            }
            saveChats();
        }
        sendSignal(p, "REACT|" + myUid + "|" + safe(myUsername()) + "|" + safe(msgId) + "|"
                + Base64.encodeToString(next.getBytes(StandardCharsets.UTF_8), Base64.NO_WRAP));
        listener.onSocialChanged();
    }

    void unsendMessage(Peer p, String msgId) {
        if (p == null || msgId == null || msgId.isEmpty()) return;
        List<ChatMsg> list = chats.get(p.uid);
        if (list != null) {
            synchronized (list) {
                for (ChatMsg m : list) {
                    if (msgId.equals(m.id) && m.me) {
                        m.unsent = true;
                        m.reaction = "";
                        break;
                    }
                }
            }
            saveChats();
        }
        sendSignal(p, "UNSEND|" + myUid + "|" + safe(myUsername()) + "|" + safe(msgId));
        listener.onSocialChanged();
    }

    final java.util.List<String> partyMemberUids = new java.util.concurrent.CopyOnWriteArrayList<>();
    final java.util.List<String> partyMemberNames = new java.util.concurrent.CopyOnWriteArrayList<>();
    volatile String activePartyRoom = null;
    volatile String incomingCallRoom = null;

    boolean isInPartyWith(String uid) {
        return uid != null && (uid.equals(activePartyUid) || partyMemberUids.contains(uid));
    }

    private void addPartyMember(String uid, String name) {
        if (uid == null || uid.isEmpty() || uid.equals(myUid)) return;
        if (!partyMemberUids.contains(uid)) {
            partyMemberUids.add(uid);
            partyMemberNames.add((name != null && !name.isEmpty()) ? name : uid);
        }
        rebuildPartyLabel();
    }

    private void removePartyMember(String uid) {
        if (uid == null) return;
        int idx = partyMemberUids.indexOf(uid);
        if (idx >= 0) {
            partyMemberUids.remove(idx);
            if (idx < partyMemberNames.size()) partyMemberNames.remove(idx);
        }
        rebuildPartyLabel();
    }

    private void rebuildPartyLabel() {
        if (partyMemberNames.isEmpty()) {
            if (activePartyWith == null || !"Open Party".equals(activePartyWith)) {
                if (activePartyUid != null) {
                    Peer p = peers.get(activePartyUid);
                    if (p != null) activePartyWith = p.username;
                }
            }
            return;
        }
        if (partyMemberNames.size() == 1) {
            activePartyWith = partyMemberNames.get(0);
        } else if (partyMemberNames.size() == 2) {
            activePartyWith = partyMemberNames.get(0) + ", " + partyMemberNames.get(1);
        } else {
            activePartyWith = partyMemberNames.get(0) + ", " + partyMemberNames.get(1) + " +" + (partyMemberNames.size() - 2);
        }
        if (!partyMemberUids.isEmpty()) activePartyUid = partyMemberUids.get(0);
    }

    void startOpenParty() {
        if (isGuestMode()) return;
        partyMemberUids.clear();
        partyMemberNames.clear();
        activePartyRoom = "p_" + myUid + "_" + (System.currentTimeMillis() % 100000L);
        activePartyWith = "Open Party";
        activePartyUid = null;
        activeCallIsMessenger = false;
        lastCallWasMessenger = false;
        activeCallConnected = true;
        partyVoiceMode = 0;
        micMuted = false;
        startVoiceStream(myUid, null, activePartyRoom);
        PartyService.ensureRunning(ctx);
        PartyService.updateNotification(ctx);
        listener.onSocialChanged();
    }

    /** Sends an additional call invite to a friend in the SAME shared Party room without kicking existing members! */
    void inviteExtraPeer(Peer p) {
        if (isGuestMode() || p == null || p.isPendingName() || myUid.equals(p.uid)) return;
        if (activePartyRoom == null || activePartyRoom.isEmpty()) {
            activePartyRoom = activePartyUid != null ? voiceRoomOf(myUid, activePartyUid) : voiceRoomOf(myUid, p.uid);
        }
        if (!voiceActive) {
            startVoiceStream(p.uid, p.ip, activePartyRoom);
        }
        addPartyMember(p.uid, p.username);
        final String room = activePartyRoom;
        final String inviteLine = "CALL_INVITE|" + myUid + "|" + safe(myUsername()) + "|" + (activeCallIsMessenger ? "msgr" : "party") + "|hd24|" + room;
        final String inviteMid = "mid_" + myUid + "_" + System.nanoTime();
        sendSignalWithId(p, inviteLine, inviteMid);
        PartyService.updateNotification(ctx);
        listener.onSocialChanged();
        new Thread(() -> {
            for (int i = 0; i < 6 && alive && voiceActive && room.equals(activePartyRoom); i++) {
                try { Thread.sleep(3000); } catch (InterruptedException e) { return; }
                sendSignalWithId(p, inviteLine, inviteMid);
            }
        }, "metulas-extra-invite").start();
    }

    void sendCallInvite(Peer p) { sendCallInvite(p, false); }

    void sendCallInvite(Peer p, boolean isMessenger) {
        if (isGuestMode() || p == null) return;
        if (voiceActive && activePartyWith != null && !isMessenger && !activeCallIsMessenger) {
            inviteExtraPeer(p);
            return;
        }
        partyMemberUids.clear();
        partyMemberNames.clear();
        activePartyRoom = voiceRoomOf(myUid, p.uid);
        activePartyWith = p.username;
        activePartyUid = p.uid;
        addPartyMember(p.uid, p.username);
        activeCallIsMessenger = isMessenger;
        lastCallWasMessenger = isMessenger;
        activeCallConnected = false;
        voicePeerUid = p.uid;
        voicePeerIp = p.ip;
        partyVoiceMode = 0;
        micMuted = false;
        PartyService.ensureRunning(ctx);
        PartyService.updateNotification(ctx);
        final String room = activePartyRoom;
        final String inviteLine = "CALL_INVITE|" + myUid + "|" + safe(myUsername()) + "|" + (isMessenger ? "msgr" : "party") + "|hd24|" + room;
        final String inviteMid = "mid_" + myUid + "_" + System.nanoTime();
        sendSignalWithId(p, inviteLine, inviteMid);
        final String callPeerUid = p.uid;
        final Peer invitedPeer = p;
        new Thread(() -> {
            for (int i = 0; i < 15 && alive; i++) {
                try { Thread.sleep(3000); } catch (InterruptedException e) { return; }
                if (activeCallConnected || activePartyUid == null || !activePartyUid.equals(callPeerUid)) return;
                sendSignalWithId(invitedPeer, inviteLine, inviteMid);
            }
        }, "metulas-invite-retry").start();
        startVoiceStream(p.uid, p.ip, room);
    }

    void acceptCall(Peer p) {
        if (isGuestMode() || p == null) return;
        boolean isMsgr = incomingCallIsMessenger;
        String room = (incomingCallRoom != null && !incomingCallRoom.isEmpty()) ? incomingCallRoom : voiceRoomOf(myUid, p.uid);
        incomingCallPeer = null;
        incomingCallIsMessenger = false;
        incomingCallRoom = null;
        activeCallIsMessenger = isMsgr;
        lastCallWasMessenger = isMsgr;
        activeCallConnected = true;
        partyMemberUids.clear();
        partyMemberNames.clear();
        activePartyRoom = room;
        activePartyWith = p.username;
        activePartyUid = p.uid;
        addPartyMember(p.uid, p.username);
        voicePeerUid = p.uid;
        voicePeerIp = p.ip;
        partyVoiceMode = 0;
        micMuted = false;
        PartyService.ensureRunning(ctx);
        sendSignal(p, "CALL_ACCEPT|" + myUid + "|" + safe(myUsername()) + "|hd24|" + room);
        startVoiceStream(p.uid, p.ip, room);
        PartyService.updateNotification(ctx);
    }

    void declineIncomingCall() {
        Peer p = incomingCallPeer;
        lastCallWasMessenger = incomingCallIsMessenger;
        incomingCallPeer = null;
        incomingCallIsMessenger = false;
        NotifListener.stopCallSound(ctx);
        if (p != null) sendSignal(p, "CALL_END|" + myUid + "|" + safe(myUsername()));
        PartyService.updateNotification(ctx);
        listener.onSocialChanged();
    }

    void endCall() {
        String uid = voicePeerUid;
        Peer peer = uid != null ? peers.get(uid) : null;
        String prevTopic = voiceRoomTopic;
        String prevScr = screenRoomTopic;
        lastCallWasMessenger = activeCallIsMessenger || incomingCallIsMessenger;
        voiceActive = false;
        voiceGen++;
        voicePeerIp = null;
        voicePeerUid = null;
        voiceRoomTopic = null;
        screenRoomTopic = null;
        localScreenSharing = false;
        synchronized (screenLock) {
            remoteScreenBitmap = null;
            localScreenPreview = null;
        }
        remoteScreenSharer = null;
        remoteScreenUpdatedAt = 0L;
        localSpeakLevel = 0f;
        remoteSpeakLevel = 0f;
        peerSupportsHdVoice = false;
        pendingInvitePkg = null;
        pendingInviteLabel = null;
        resetP2pState(false, null);
        final java.util.ArrayList<Peer> notifyPeers = new java.util.ArrayList<>();
        for (String muid : partyMemberUids) {
            Peer mp = peers.get(muid);
            if (mp != null && !notifyPeers.contains(mp)) notifyPeers.add(mp);
        }
        if (peer != null && !notifyPeers.contains(peer)) notifyPeers.add(peer);
        partyMemberUids.clear();
        partyMemberNames.clear();
        activePartyRoom = null;
        incomingCallRoom = null;
        activePartyWith = null;
        activePartyUid = null;
        incomingCallPeer = null;
        activeCallIsMessenger = false;
        incomingCallIsMessenger = false;
        activeCallConnected = false;
        partyVoiceMode = 0;
        micMuted = false;
        NotifListener.stopCallSound(ctx);
        if (prevTopic != null && relay != null) relay.unsubscribe(prevTopic + "+");
        if (prevScr != null && relay != null) {
            if (relay.isConnected()) relay.publish(prevScr + myUid, new byte[0], false);
            relay.unsubscribe(prevScr + "+");
        }
        if (voiceSock != null) { try { voiceSock.close(); } catch (Throwable ignored) { } voiceSock = null; }
        synchronized (trackLock) {
            AudioTrack tr = voiceTrack;
            voiceTrack = null;
            if (tr != null) {
                try { tr.pause(); tr.flush(); tr.stop(); tr.release(); } catch (Throwable ignored) { }
            }
        }
        voicePlayQueue.clear();
        pendingRemoteScreenJpg = null;
        PartyService.setSystemMicMute(ctx, false);
        prefs.edit().putBoolean("mic_muted", false).apply();
        try {
            AudioManager am = (AudioManager) ctx.getSystemService(Context.AUDIO_SERVICE);
            if (am != null) {
                am.setMicrophoneMute(false);
                am.setMode(AudioManager.MODE_NORMAL);
            }
        } catch (Throwable ignored) { }
        if (!notifyPeers.isEmpty()) {
            final String endLine = "CALL_END|" + myUid + "|" + safe(myUsername());
            final String endMid = "mid_" + myUid + "_" + System.nanoTime();
            for (Peer fp : notifyPeers) sendSignalWithId(fp, endLine, endMid);
            new Thread(() -> {
                for (long d : new long[]{350, 1200, 3000}) {
                    try { Thread.sleep(d); } catch (InterruptedException e) { return; }
                    if (!alive) return;
                    for (Peer fp : notifyPeers) sendSignalWithId(fp, endLine, endMid);
                }
            }, "metulas-end-retry").start();
        }
        PartyService.updateNotification(ctx);
        listener.onSocialChanged();
    }

    private static String voiceRoomOf(String a, String b) {
        if (a == null || b == null) return null;
        return a.compareTo(b) <= 0 ? (a + "_" + b) : (b + "_" + a);
    }

    /** ITU-T G.711 u-law encode (16-bit PCM -> 8-bit) for crisp low-bandwidth internet Party voice. */
    private static byte pcmToUlaw(int sample) {
        int sign = (sample >> 8) & 0x80;
        if (sign != 0) sample = -sample;
        if (sample > 32635) sample = 32635;
        sample += 0x84;
        int exp = 7;
        for (int mask = 0x4000; (sample & mask) == 0 && exp > 0; exp--, mask >>= 1) { }
        int mant = (sample >> (exp + 3)) & 0x0F;
        return (byte) ~(sign | (exp << 4) | mant);
    }

    private static short ulawToPcm(byte u) {
        int b = ~u & 0xFF;
        int sign = b & 0x80;
        int exp = (b >> 4) & 0x07;
        int mant = b & 0x0F;
        int sample = ((mant << 3) + 0x84) << exp;
        sample -= 0x84;
        return (short) (sign != 0 ? -sample : sample);
    }

    private void resetP2pState(boolean keepPendingForUid, String peerUid) {
        myPubIp = null;
        myPubPort = 0;
        lastP2pAddrSentAt = 0;
        p2pConfirmed = false;
        lastDirectAudioRxAt = 0;
        lastP2pRxAt = 0;
        if (!keepPendingForUid || peerUid == null || !peerUid.equals(p2pPeerUid)) {
            p2pPeerUid = null;
            p2pPeerIp = null;
            p2pPeerPort = 0;
            p2pPeerAddr = null;
        }
    }

    private static boolean matchesTag(byte[] buf, int len, byte[] tag) {
        if (len != tag.length) return false;
        for (int i = 0; i < tag.length; i++) if (buf[i] != tag[i]) return false;
        return true;
    }

    /** Parses an RFC 5389 STUN Binding Success Response (XOR-MAPPED-ADDRESS or MAPPED-ADDRESS). */
    private static String[] parseStunResponse(byte[] buf, int len) {
        if (len < 20 || len >= 256) return null;
        if (buf[0] != 0x01 || buf[1] != 0x01) return null;
        if (buf[4] != 0x21 || buf[5] != 0x12 || buf[6] != (byte) 0xA4 || buf[7] != 0x42) return null;
        int msgLen = ((buf[2] & 0xFF) << 8) | (buf[3] & 0xFF);
        int end = Math.min(len, 20 + msgLen);
        String fallbackIp = null;
        int fallbackPort = 0;
        int pos = 20;
        while (pos + 4 <= end) {
            int attrType = ((buf[pos] & 0xFF) << 8) | (buf[pos + 1] & 0xFF);
            int attrLen = ((buf[pos + 2] & 0xFF) << 8) | (buf[pos + 3] & 0xFF);
            pos += 4;
            if (pos + attrLen > end) break;
            if (attrType == 0x0020 && attrLen >= 8 && (buf[pos + 1] & 0xFF) == 0x01) {
                int port = ((((buf[pos + 2] & 0xFF) << 8) | (buf[pos + 3] & 0xFF)) ^ 0x2112);
                int b0 = (buf[pos + 4] & 0xFF) ^ 0x21;
                int b1 = (buf[pos + 5] & 0xFF) ^ 0x12;
                int b2 = (buf[pos + 6] & 0xFF) ^ 0xA4;
                int b3 = (buf[pos + 7] & 0xFF) ^ 0x42;
                if (port > 0 && port <= 65535 && (b0 | b1 | b2 | b3) != 0) {
                    return new String[]{b0 + "." + b1 + "." + b2 + "." + b3, String.valueOf(port)};
                }
            } else if (attrType == 0x0001 && attrLen >= 8 && (buf[pos + 1] & 0xFF) == 0x01) {
                int port = ((buf[pos + 2] & 0xFF) << 8) | (buf[pos + 3] & 0xFF);
                int b0 = buf[pos + 4] & 0xFF, b1 = buf[pos + 5] & 0xFF, b2 = buf[pos + 6] & 0xFF, b3 = buf[pos + 7] & 0xFF;
                if (port > 0 && port <= 65535 && (b0 | b1 | b2 | b3) != 0) {
                    fallbackIp = b0 + "." + b1 + "." + b2 + "." + b3;
                    fallbackPort = port;
                }
            }
            pos += (attrLen + 3) & ~3;
        }
        return fallbackIp != null ? new String[]{fallbackIp, String.valueOf(fallbackPort)} : null;
    }

    /** Sends RFC 5389 STUN Binding Requests from the shared voice socket so the NAT port mapping matches voice RX/TX. */
    private void launchStunProbes(final DatagramSocket s, final int gen) {
        new Thread(() -> {
            byte[] req = new byte[20];
            req[0] = 0x00; req[1] = 0x01; // Binding Request
            req[2] = 0x00; req[3] = 0x00; // Length 0
            req[4] = 0x21; req[5] = 0x12; req[6] = (byte) 0xA4; req[7] = 0x42; // Magic Cookie
            UUID u = UUID.randomUUID();
            long msb = u.getMostSignificantBits(), lsb = u.getLeastSignificantBits();
            for (int i = 0; i < 8; i++) req[8 + i] = (byte) (msb >>> (56 - i * 8));
            for (int i = 0; i < 4; i++) req[16 + i] = (byte) (lsb >>> (56 - i * 8));
            for (int attempt = 0; attempt < 2; attempt++) {
                if (!alive || !voiceActive || voiceGen != gen || myPubIp != null) return;
                for (String[] srv : STUN_SERVERS) {
                    if (!alive || !voiceActive || voiceGen != gen) return;
                    try {
                        InetAddress addr = InetAddress.getByName(srv[0]);
                        int port = Integer.parseInt(srv[1]);
                        s.send(new DatagramPacket(req, req.length, addr, port));
                    } catch (Throwable ignored) { }
                }
                if (attempt == 0) {
                    try { Thread.sleep(1200); } catch (InterruptedException e) { return; }
                }
            }
        }, "metulas-stun").start();
    }

    private void sendMyP2pAddrIfReady(boolean force) {
        String ip = myPubIp;
        int port = myPubPort;
        String uid = voicePeerUid;
        if (!voiceActive || ip == null || ip.isEmpty() || port <= 0 || uid == null) return;
        long now = System.currentTimeMillis();
        if (!force && now - lastP2pAddrSentAt < 1500L) return;
        lastP2pAddrSentAt = now;
        Peer peer = peers.get(uid);
        if (peer != null) {
            sendSignal(peer, "P2P_ADDR|" + myUid + "|" + safe(myUsername()) + "|" + ip + "|" + port);
        }
    }

    /** Punches a NAT pinhole toward the remote headset's STUN address using the shared voice socket. */
    private void launchHolePunch(final String ip, final int port, final int gen) {
        if (ip == null || ip.isEmpty() || port <= 0 || port > 65535) return;
        new Thread(() -> {
            try {
                InetAddress addr = InetAddress.getByName(ip);
                p2pPeerAddr = addr;
                p2pPeerIp = ip;
                p2pPeerPort = port;
                for (int i = 0; i < 24 && alive && voiceActive && voiceGen == gen && !p2pConfirmed; i++) {
                    DatagramSocket s = voiceSock;
                    if (s != null && !s.isClosed()) {
                        try { s.send(new DatagramPacket(PUNCH_REQ, PUNCH_REQ.length, addr, port)); } catch (Throwable ignored) { }
                    }
                    try { Thread.sleep(i < 10 ? 80 : 1000); } catch (InterruptedException e) { return; }
                }
            } catch (Throwable ignored) { }
        }, "metulas-p2p-punch").start();
    }

    private void startVoiceStream(final String peerUid, final String targetIp) {
        startVoiceStream(peerUid, targetIp, activePartyRoom != null ? activePartyRoom : voiceRoomOf(myUid, peerUid));
    }

    private void startVoiceStream(final String peerUid, final String targetIp, final String explicitRoom) {
        if ((peerUid == null || peerUid.isEmpty()) && (targetIp == null || targetIp.isEmpty()) && (explicitRoom == null || explicitRoom.isEmpty())) return;
        final String room = (explicitRoom != null && !explicitRoom.isEmpty()) ? explicitRoom : voiceRoomOf(myUid, peerUid);
        final String wantPrefix = room != null ? (TOPIC_VOICE + room + "/") : null;
        if (voiceActive && wantPrefix != null && wantPrefix.equals(voiceRoomTopic)) {
            if (voiceRoomTopic != null && relay != null) relay.subscribe(voiceRoomTopic + "+");
            if (screenRoomTopic != null && relay != null) relay.subscribe(screenRoomTopic + "+");
            sendMyP2pAddrIfReady(true);
            if (!p2pConfirmed && p2pPeerIp != null && p2pPeerPort > 0) {
                launchHolePunch(p2pPeerIp, p2pPeerPort, voiceGen);
            }
            try {
                AudioManager am = (AudioManager) ctx.getSystemService(Context.AUDIO_SERVICE);
                if (am != null) am.setMicrophoneMute(micMuted);
            } catch (Throwable ignored) { }
            return;
        }
        final int gen = ++voiceGen;
        resetP2pState(true, peerUid);
        voiceActive = true;
        voicePeerUid = peerUid;
        voicePeerIp = targetIp;
        lastPeerAliveAt = System.currentTimeMillis();
        peerHb = false;
        peerScreenUdp = false;
        peerConfirmedMyUdpAt = 0;
        peerSentUdpAck = false;
        scrFrameId = -1; scrParts = null;
        voicePlayQueue.clear();
        pendingRemoteScreenJpg = null;
        localSpeakLevel = 0f;
        remoteSpeakLevel = 0f;
        final String roomPrefix = wantPrefix;
        final String scrPrefix = room != null ? (TOPIC_SCREEN + room + "/") : null;
        voiceRoomTopic = roomPrefix;
        screenRoomTopic = scrPrefix;
        if (roomPrefix != null && relay != null) relay.subscribe(roomPrefix + "+");
        if (scrPrefix != null && relay != null) relay.subscribe(scrPrefix + "+");
        PartyService.ensureRunning(ctx);
        PartyService.updateNotification(ctx);
        try {
            AudioManager am = (AudioManager) ctx.getSystemService(Context.AUDIO_SERVICE);
            if (am != null) {
                // Stay in MODE_NORMAL so audio always routes cleanly to headset speakers, wired headphones,
                // or Bluetooth A2DP without hitting silent STREAM_VOICE_CALL / dead earpiece / broken SCO paths!
                am.setMode(AudioManager.MODE_NORMAL);
                am.setMicrophoneMute(micMuted);
            }
        } catch (Throwable ignored) { }

        // Heartbeat + watchdog: tells the other side we're still here and ends the call locally when they vanish
        // (app closed / crashed / lost network) so nobody is left sitting in a dead call.
        new Thread(() -> {
            long lastSigAt = 0;
            while (alive && voiceActive && voiceGen == gen) {
                try { Thread.sleep(1000); } catch (InterruptedException e) { return; }
                long now = System.currentTimeMillis();
                Peer vp = peers.get(peerUid);
                if (now - lastSigAt >= 2500) {
                    lastSigAt = now;
                    String rxOk = (now - lastDirectAudioRxAt < 5000L) ? "1" : "0";
                    if (vp != null) sendSignal(vp, "CALL_HB|" + myUid + "|" + safe(myUsername()) + "|" + rxOk);
                    if (directPathOk()) sendDirect(SCR_CAP, SCR_CAP.length);
                }
                if (!activeCallConnected) {
                    if (now - lastPeerAliveAt > 60_000L && incomingCallPeer == null && activePartyUid != null) { endCall(); return; }
                    continue;
                }
                long seen = lastPeerAliveAt;
                if (!peerHb && vp != null) seen = Math.max(seen, vp.lastSeen);
                long limit = peerHb ? 18_000L : 70_000L;
                if (now - seen > limit) {
                    android.util.Log.w("Metulas", "call: peer vanished, ending call");
                    endCall();
                    return;
                }
            }
        }, "metulas-call-hb").start();

        // Prepare shared HD AudioTrack on USAGE_MEDIA (STREAM_MUSIC) so hardware volume buttons & BT/Quest speakers always work
        synchronized (trackLock) {
            voiceTrack = createVoiceTrack();
        }

        // Dedicated non-blocking AudioTrack writer thread with auto-recovery on ERROR_DEAD_OBJECT / audio route changes
        new Thread(() -> {
            while (alive && voiceActive && voiceGen == gen) {
                try {
                    byte[] pcm24 = voicePlayQueue.poll(200, java.util.concurrent.TimeUnit.MILLISECONDS);
                    if (pcm24 == null || pcm24.length < 2) continue;
                    byte[] out = pcm24;
                    int trRate = voiceTrackRate;
                    if (trRate == VOICE_RATE_WIDE) {
                        out = downsample24to16(pcm24, pcm24.length);
                    } else if (trRate == 48000) {
                        out = upsample24to48(pcm24, pcm24.length);
                    }
                    float vol = callVolume;
                    if (vol <= 0.005f) continue;
                    if (Math.abs(vol - 1.0f) > 0.02f) {
                        byte[] scaled = new byte[out.length];
                        int ns = out.length / 2;
                        for (int i = 0; i < ns; i++) {
                            short s = (short) ((out[i * 2] & 0xFF) | (out[i * 2 + 1] << 8));
                            int v = Math.max(-32767, Math.min(32767, Math.round(s * vol)));
                            scaled[i * 2] = (byte) (v & 0xFF);
                            scaled[i * 2 + 1] = (byte) ((v >> 8) & 0xFF);
                        }
                        out = scaled;
                    }
                    synchronized (trackLock) {
                        if (!voiceActive || voiceGen != gen) break;
                        AudioTrack tr = voiceTrack;
                        if (tr == null || tr.getState() != AudioTrack.STATE_INITIALIZED) {
                            voiceTrack = tr = createVoiceTrack();
                        }
                        if (tr != null && tr.getState() == AudioTrack.STATE_INITIALIZED) {
                            try {
                                int wr = tr.write(out, 0, out.length);
                                if (wr < 0) {
                                    try { tr.pause(); tr.flush(); tr.stop(); tr.release(); } catch (Throwable ignored) { }
                                    voiceTrack = createVoiceTrack();
                                }
                            } catch (Throwable ignored) {
                                try { tr.release(); } catch (Throwable ignored2) { }
                                voiceTrack = createVoiceTrack();
                            }
                        }
                    }
                } catch (InterruptedException e) {
                    return;
                } catch (Throwable ignored) { }
            }
        }, "metulas-voice-play").start();

        // Shared UDP Receive + STUN + NAT Hole-Punch thread (LAN fast-path + Direct Headset-to-Headset Internet P2P)
        new Thread(() -> {
            DatagramSocket s = null;
            try {
                try {
                    s = new DatagramSocket(null);
                    s.setReuseAddress(true);
                    s.bind(new InetSocketAddress(VOICE_PORT));
                } catch (Throwable busy) {
                    if (s != null) { try { s.close(); } catch (Throwable ignored) { } }
                    s = new DatagramSocket();
                }
                s.setSoTimeout(500);
                voiceSock = s;
                // Discover our public IP:port via STUN on this exact socket so NAT port mapping matches RX & TX
                launchStunProbes(s, gen);
                // If peer's P2P_ADDR already arrived while ringing, begin hole-punching immediately
                if (p2pPeerIp != null && p2pPeerPort > 0 && peerUid != null && peerUid.equals(p2pPeerUid)) {
                    launchHolePunch(p2pPeerIp, p2pPeerPort, gen);
                }
                byte[] buf = new byte[1536];
                DatagramPacket pkt = new DatagramPacket(buf, buf.length);
                while (alive && voiceActive && voiceGen == gen) {
                    try {
                        s.receive(pkt);
                        int len = pkt.getLength();
                        if (len <= 0) continue;

                        // 1) RFC 5389 STUN Binding Success Response -> learn our public IP:port & signal peer
                        String[] mapped = parseStunResponse(buf, len);
                        if (mapped != null) {
                            int mPort = Integer.parseInt(mapped[1]);
                            boolean changed = !mapped[0].equals(myPubIp) || mPort != myPubPort;
                            myPubIp = mapped[0];
                            myPubPort = mPort;
                            if (changed) sendMyP2pAddrIfReady(true);
                            continue;
                        }

                        // 2) 3-way P2P NAT hole-punch handshake (never sent to older v5/v6 clients)
                        if (matchesTag(buf, len, PUNCH_REQ)) {
                            InetAddress src = pkt.getAddress();
                            int srcPort = pkt.getPort();
                            if (src != null && srcPort > 0) {
                                p2pPeerAddr = src;
                                p2pPeerIp = src.getHostAddress();
                                p2pPeerPort = srcPort;
                                lastP2pRxAt = System.currentTimeMillis();
                                try { s.send(new DatagramPacket(PUNCH_ACK, PUNCH_ACK.length, src, srcPort)); } catch (Throwable ignored) { }
                            }
                            continue;
                        }
                        if (matchesTag(buf, len, PUNCH_ACK)) {
                            InetAddress src = pkt.getAddress();
                            int srcPort = pkt.getPort();
                            if (src != null && srcPort > 0) {
                                p2pPeerAddr = src;
                                p2pPeerIp = src.getHostAddress();
                                p2pPeerPort = srcPort;
                                lastP2pRxAt = System.currentTimeMillis();
                                p2pConfirmed = true;
                                try { s.send(new DatagramPacket(PUNCH_OK, PUNCH_OK.length, src, srcPort)); } catch (Throwable ignored) { }
                                try { s.send(new DatagramPacket(SCR_CAP, SCR_CAP.length, src, srcPort)); } catch (Throwable ignored) { }
                            }
                            continue;
                        }
                        if (matchesTag(buf, len, PUNCH_OK)) {
                            InetAddress src = pkt.getAddress();
                            int srcPort = pkt.getPort();
                            if (src != null && srcPort > 0) {
                                p2pPeerAddr = src;
                                p2pPeerIp = src.getHostAddress();
                                p2pPeerPort = srcPort;
                                lastP2pRxAt = System.currentTimeMillis();
                                p2pConfirmed = true;
                                try { s.send(new DatagramPacket(SCR_CAP, SCR_CAP.length, src, srcPort)); } catch (Throwable ignored) { }
                            }
                            continue;
                        }
                        if (matchesTag(buf, len, PUNCH_KA)) {
                            lastP2pRxAt = System.currentTimeMillis();
                            lastPeerAliveAt = lastP2pRxAt;
                            continue;
                        }
                        if (hasPrefix(buf, len, SCR_CAP)) {
                            peerScreenUdp = true;
                            lastDirectAudioRxAt = System.currentTimeMillis();
                            lastPeerAliveAt = lastDirectAudioRxAt;
                            continue;
                        }
                        if (hasPrefix(buf, len, SCR_TAG)) {
                            peerScreenUdp = true;
                            lastDirectAudioRxAt = System.currentTimeMillis();
                            lastPeerAliveAt = lastDirectAudioRxAt;
                            handleScreenChunk(buf, len);
                            continue;
                        }

                        // 3) HD 24kHz ("MTHD" header) OR legacy 16kHz raw PCM voice packet (LAN or Direct P2P)
                        if (voiceActive) {
                            long now = System.currentTimeMillis();
                            lastDirectAudioRxAt = now;
                            lastPeerAliveAt = now;
                            if (p2pPeerIp != null && pkt.getAddress() != null && p2pPeerIp.equals(pkt.getAddress().getHostAddress())) {
                                p2pPeerAddr = pkt.getAddress();
                                p2pPeerPort = pkt.getPort();
                                lastP2pRxAt = now;
                            }
                            if (hasPrefix(buf, len, HD_PCM_TAG) && len > 4) {
                                peerSupportsHdVoice = true;
                                byte[] copy = java.util.Arrays.copyOfRange(buf, 4, len);
                                updateRemoteSpeakLevel(copy, 0, copy.length);
                                while (!voicePlayQueue.offer(copy)) voicePlayQueue.poll();
                            } else {
                                byte[] up = resample16to24(buf, 0, len);
                                updateRemoteSpeakLevel(up, 0, up.length);
                                while (!voicePlayQueue.offer(up)) voicePlayQueue.poll();
                            }
                        }
                    } catch (java.net.SocketTimeoutException ignored) { }
                }
            } catch (Throwable ignored) {
            } finally {
                if (s != null) { try { s.close(); } catch (Throwable ignored) { } }
                if (voiceSock == s) voiceSock = null;
            }
        }, "metulas-voice-rx").start();

        // Capture & transmit mic thread (24kHz HD Voice with hardware AEC/NS/AGC + automatic backwards compatibility!)
        new Thread(() -> {
            AudioRecord rec = null;
            AcousticEchoCanceler aec = null;
            NoiseSuppressor ns = null;
            AutomaticGainControl agc = null;
            try {
                while (alive && voiceActive && voiceGen == gen
                        && ctx.checkSelfPermission(Manifest.permission.RECORD_AUDIO) != PackageManager.PERMISSION_GRANTED) {
                    try { Thread.sleep(350); } catch (InterruptedException e) { return; }
                }
                if (!alive || !voiceActive || voiceGen != gen) return;
                for (int w = 0; w < 20 && voiceSock == null && alive && voiceActive && voiceGen == gen; w++) {
                    try { Thread.sleep(25); } catch (InterruptedException e) { return; }
                }
                int rate = VOICE_RATE_HD;
                int minBuf = AudioRecord.getMinBufferSize(rate, AudioFormat.CHANNEL_IN_MONO, AudioFormat.ENCODING_PCM_16BIT);
                if (minBuf <= 0) {
                    rate = VOICE_RATE_WIDE;
                    minBuf = AudioRecord.getMinBufferSize(rate, AudioFormat.CHANNEL_IN_MONO, AudioFormat.ENCODING_PCM_16BIT);
                }
                if (minBuf <= 0) return;
                minBuf = Math.max(1920, minBuf);
                boolean usingMicSrc = false;
                try {
                    rec = new AudioRecord(MediaRecorder.AudioSource.VOICE_COMMUNICATION, rate,
                            AudioFormat.CHANNEL_IN_MONO, AudioFormat.ENCODING_PCM_16BIT, minBuf * 2);
                } catch (Throwable ignored) { rec = null; }
                if (rec == null || rec.getState() != AudioRecord.STATE_INITIALIZED) {
                    if (rec != null) try { rec.release(); } catch (Throwable ignored) { }
                    usingMicSrc = true;
                    rec = new AudioRecord(MediaRecorder.AudioSource.MIC, rate,
                            AudioFormat.CHANNEL_IN_MONO, AudioFormat.ENCODING_PCM_16BIT, minBuf * 2);
                    if (rec.getState() != AudioRecord.STATE_INITIALIZED) return;
                }
                int sid = rec.getAudioSessionId();
                // Skip hardware audio effects on Quest 1 (API 29) where some builds crash inside libaudiopreprocessing
                if (android.os.Build.VERSION.SDK_INT >= 30) {
                    try { if (AcousticEchoCanceler.isAvailable()) { aec = AcousticEchoCanceler.create(sid); if (aec != null) aec.setEnabled(true); } } catch (Throwable ignored) { }
                    try { if (NoiseSuppressor.isAvailable()) { ns = NoiseSuppressor.create(sid); if (ns != null) ns.setEnabled(true); } } catch (Throwable ignored) { }
                    try { if (AutomaticGainControl.isAvailable()) { agc = AutomaticGainControl.create(sid); if (agc != null) agc.setEnabled(true); } } catch (Throwable ignored) { }
                }
                rec.startRecording();
                byte[] recRaw = new byte[rate == VOICE_RATE_HD ? 960 : 640]; // 20ms @ 24kHz (960B) or 16kHz (640B)
                byte[] frame24 = new byte[960];      // 20ms @ 24kHz 16-bit mono (480 samples)
                byte[] hdUdp = new byte[964];        // "MTHD" + 960B 24kHz PCM
                System.arraycopy(HD_PCM_TAG, 0, hdUdp, 0, 4);
                byte[] ulawHd = new byte[4 + 960];   // "MTHU" + 60ms @ 16kHz wideband u-law (2x clarity over 8kHz!)
                System.arraycopy(HD_ULAW_TAG, 0, ulawHd, 0, 4);
                byte[] ulawLegacy = new byte[480];   // 60ms @ 8kHz u-law for older v5/v6 clients
                int ulawPos = 0;
                int silentFrames = 0;
                int errReads = 0;
                long lastKaSentAt = 0;
                float hpPrevIn = 0f, hpPrevOut = 0f; // crisp 85Hz high-pass filter removes breath/rumble
                while (alive && voiceActive && voiceGen == gen) {
                    int nr = rec.read(recRaw, 0, recRaw.length);
                    DatagramSocket sock = voiceSock;
                    long now = System.currentTimeMillis();
                    if (nr <= 0) {
                        if (++errReads >= 10) {
                            errReads = 0;
                            try {
                                rec.stop(); rec.release();
                                AudioRecord fallback = new AudioRecord(MediaRecorder.AudioSource.MIC, rate,
                                        AudioFormat.CHANNEL_IN_MONO, AudioFormat.ENCODING_PCM_16BIT, minBuf * 2);
                                if (fallback.getState() == AudioRecord.STATE_INITIALIZED) {
                                    fallback.startRecording();
                                    rec = fallback;
                                    usingMicSrc = true;
                                }
                            } catch (Throwable ignored) { }
                        }
                        try { Thread.sleep(15); } catch (InterruptedException e) { return; }
                        continue;
                    }
                    errReads = 0;
                    int n;
                    if (rate == VOICE_RATE_HD) {
                        System.arraycopy(recRaw, 0, frame24, 0, nr);
                        n = nr;
                    } else {
                        byte[] up = resample16to24(recRaw, 0, nr);
                        n = Math.min(frame24.length, up.length);
                        System.arraycopy(up, 0, frame24, 0, n);
                    }
                    if (n > 0 && !micMuted) {
                        // On some Quest firmwares VOICE_COMMUNICATION yields pure zeroes; auto-switch to AudioSource.MIC!
                        if (!usingMicSrc && silentFrames < 45) {
                            boolean anyNonZero = false;
                            for (int i = 0; i + 1 < n; i += 8) {
                                if (frame24[i] != 0 || frame24[i + 1] != 0) { anyNonZero = true; break; }
                            }
                            if (anyNonZero) silentFrames = 999;
                            else if (++silentFrames == 40) {
                                try {
                                    rec.stop(); rec.release();
                                    AudioRecord fallback = new AudioRecord(MediaRecorder.AudioSource.MIC, rate,
                                            AudioFormat.CHANNEL_IN_MONO, AudioFormat.ENCODING_PCM_16BIT, minBuf * 2);
                                    if (fallback.getState() == AudioRecord.STATE_INITIALIZED) {
                                        fallback.startRecording();
                                        rec = fallback;
                                        usingMicSrc = true;
                                    }
                                } catch (Throwable ignored) { }
                            }
                        }
                        // Apply gentle 85Hz high-pass filter + compute live RMS for speaking-only green ring!
                        double sumSq = 0.0;
                        int nSmp = n / 2;
                        for (int i = 0; i < nSmp; i++) {
                            int lo = frame24[i * 2] & 0xFF;
                            int hi = frame24[i * 2 + 1];
                            float x = (short) (lo | (hi << 8));
                            float y = 0.978f * (hpPrevOut + x - hpPrevIn);
                            hpPrevIn = x; hpPrevOut = y;
                            int clamped = Math.max(-32767, Math.min(32767, Math.round(y * 1.15f)));
                            frame24[i * 2] = (byte) (clamped & 0xFF);
                            frame24[i * 2 + 1] = (byte) ((clamped >> 8) & 0xFF);
                            double nf = clamped / 32768.0;
                            sumSq += nf * nf;
                        }
                        float rms = nSmp > 0 ? (float) Math.sqrt(sumSq / nSmp) : 0f;
                        localSpeakLevel = rms > localSpeakLevel ? (localSpeakLevel * 0.45f + rms * 0.55f) : (localSpeakLevel * 0.78f + rms * 0.22f);
                        if (localSpeakLevel > 0.025f) localSpeakAt = now;

                        Peer vp = peerUid != null ? peers.get(peerUid) : null;
                        String dstIp = (vp != null && vp.isLanFresh()) ? vp.ip : null;
                        boolean lanFresh = dstIp != null && !dstIp.isEmpty();
                        InetAddress p2pAddr = p2pPeerAddr;
                        int p2pPort = p2pPeerPort;
                        boolean hd = peerSupportsHdVoice;

                        // Direct headset-to-headset HD 24kHz PCM (or legacy 16kHz PCM for older clients) over LAN / P2P UDP
                        if (sock != null && !sock.isClosed() && (lanFresh || (p2pAddr != null && p2pPort > 0))) {
                            byte[] txBuf;
                            int txLen;
                            if (hd) {
                                System.arraycopy(frame24, 0, hdUdp, 4, n);
                                txBuf = hdUdp; txLen = 4 + n;
                            } else {
                                txBuf = downsample24to16(frame24, n);
                                txLen = txBuf.length;
                            }
                            try {
                                if (lanFresh) sock.send(new DatagramPacket(txBuf, txLen, InetAddress.getByName(dstIp), VOICE_PORT));
                                else sock.send(new DatagramPacket(txBuf, txLen, p2pAddr, p2pPort));
                            } catch (Throwable ignored) { }
                        }

                        // Drop MQTT voice relay ONLY when two-way UDP is confirmed (peer also hears our UDP, or legacy peer)
                        boolean lanTwoWay = lanFresh && (now - lastDirectAudioRxAt < 5000L);
                        boolean p2pTwoWay = p2pConfirmed && p2pAddr != null && p2pPort > 0 && (now - lastP2pRxAt < 8000L);
                        boolean peerConfirmedOk = !peerSentUdpAck || (now - peerConfirmedMyUdpAt < 9000L);
                        boolean directTwoWay = (lanTwoWay || p2pTwoWay) && peerConfirmedOk;
                        if (!directTwoWay && roomPrefix != null && relay != null && relay.isConnected()) {
                            if (hd) {
                                byte[] p16 = downsample24to16(frame24, n);
                                for (int i = 0; i + 1 < p16.length && ulawPos < 960; i += 2) {
                                    short s16 = (short) ((p16[i] & 0xFF) | (p16[i + 1] << 8));
                                    ulawHd[4 + ulawPos++] = pcmToUlaw(s16);
                                }
                                if (ulawPos >= 960) {
                                    byte[] sendCopy = new byte[4 + ulawPos];
                                    System.arraycopy(ulawHd, 0, sendCopy, 0, sendCopy.length);
                                    relay.publish(roomPrefix + myUid, sendCopy, false);
                                    ulawPos = 0;
                                }
                            } else {
                                // 24kHz -> 8kHz (every 3rd sample) for older v5/v6 clients
                                for (int i = 0; i + 5 < n && ulawPos < ulawLegacy.length; i += 6) {
                                    short s16 = (short) ((frame24[i] & 0xFF) | (frame24[i + 1] << 8));
                                    ulawLegacy[ulawPos++] = pcmToUlaw(s16);
                                }
                                if (ulawPos >= ulawLegacy.length) {
                                    byte[] sendCopy = new byte[ulawPos];
                                    System.arraycopy(ulawLegacy, 0, sendCopy, 0, ulawPos);
                                    relay.publish(roomPrefix + myUid, sendCopy, false);
                                    ulawPos = 0;
                                }
                            }
                        } else {
                            ulawPos = 0;
                        }
                    } else {
                        ulawPos = 0;
                        localSpeakLevel = 0f;
                        // Keep the direct P2P NAT pinhole alive while muted
                        InetAddress p2pAddr = p2pPeerAddr;
                        int p2pPort = p2pPeerPort;
                        if (p2pConfirmed && p2pAddr != null && p2pPort > 0 && sock != null && !sock.isClosed()
                                && now - lastKaSentAt > 3500L) {
                            lastKaSentAt = now;
                            try { sock.send(new DatagramPacket(PUNCH_KA, PUNCH_KA.length, p2pAddr, p2pPort)); } catch (Throwable ignored) { }
                        }
                    }
                }
            } catch (Throwable ignored) {
            } finally {
                localSpeakLevel = 0f;
                if (aec != null) { try { aec.release(); } catch (Throwable ignored) { } }
                if (ns != null) { try { ns.release(); } catch (Throwable ignored) { } }
                if (agc != null) { try { agc.release(); } catch (Throwable ignored) { } }
                if (rec != null) { try { rec.stop(); rec.release(); } catch (Throwable ignored) { } }
            }
        }, "metulas-voice-tx").start();
    }

    private AudioTrack createVoiceTrack() {
        int[] rates = {VOICE_RATE_HD, VOICE_RATE_WIDE, 48000};
        for (int r : rates) {
            try {
                int minBuf = AudioTrack.getMinBufferSize(r, AudioFormat.CHANNEL_OUT_MONO, AudioFormat.ENCODING_PCM_16BIT);
                if (minBuf <= 0) continue;
                int bufBytes = Math.max(4800, minBuf * 3);
                AudioTrack track = null;
                try {
                    track = new AudioTrack.Builder()
                            .setAudioAttributes(new AudioAttributes.Builder()
                                    .setUsage(AudioAttributes.USAGE_MEDIA)
                                    .setContentType(AudioAttributes.CONTENT_TYPE_SPEECH)
                                    .build())
                            .setAudioFormat(new AudioFormat.Builder()
                                    .setSampleRate(r)
                                    .setEncoding(AudioFormat.ENCODING_PCM_16BIT)
                                    .setChannelMask(AudioFormat.CHANNEL_OUT_MONO)
                                    .build())
                            .setBufferSizeInBytes(bufBytes)
                            .setTransferMode(AudioTrack.MODE_STREAM)
                            .setPerformanceMode(AudioTrack.PERFORMANCE_MODE_NONE)
                            .build();
                } catch (Throwable ignored) { }
                if (track == null || track.getState() != AudioTrack.STATE_INITIALIZED) {
                    if (track != null) try { track.release(); } catch (Throwable ignored) { }
                    track = new AudioTrack(AudioManager.STREAM_MUSIC, r,
                            AudioFormat.CHANNEL_OUT_MONO, AudioFormat.ENCODING_PCM_16BIT,
                            bufBytes, AudioTrack.MODE_STREAM);
                }
                if (track.getState() == AudioTrack.STATE_INITIALIZED) {
                    voiceTrackRate = r;
                    track.play();
                    return track;
                }
                try { track.release(); } catch (Throwable ignored) { }
            } catch (Throwable ignored) { }
        }
        return null;
    }

    /** Clean 1:2 linear upsample 24kHz -> 48kHz 16-bit mono PCM (for HALs that only accept 48kHz). */
    private static byte[] upsample24to48(byte[] in, int len) {
        int ns = len / 2;
        if (ns <= 0) return new byte[0];
        byte[] out = new byte[ns * 4];
        short prev = (short) ((in[0] & 0xFF) | (in[1] << 8));
        for (int i = 0; i < ns; i++) {
            short cur = (short) ((in[i * 2] & 0xFF) | (in[i * 2 + 1] << 8));
            short mid = (short) ((prev + cur) >> 1);
            int o = i * 4;
            out[o] = (byte) (mid & 0xFF); out[o + 1] = (byte) ((mid >> 8) & 0xFF);
            out[o + 2] = (byte) (cur & 0xFF); out[o + 3] = (byte) ((cur >> 8) & 0xFF);
            prev = cur;
        }
        return out;
    }

    private static boolean hasPrefix(byte[] buf, int len, byte[] prefix) {
        if (len < prefix.length) return false;
        for (int i = 0; i < prefix.length; i++) if (buf[i] != prefix[i]) return false;
        return true;
    }

    private void updateRemoteSpeakLevel(byte[] pcm, int off, int len) {
        int nSmp = len / 2;
        if (nSmp <= 0) return;
        double sumSq = 0.0;
        for (int i = 0; i < nSmp; i++) {
            int idx = off + i * 2;
            short s = (short) ((pcm[idx] & 0xFF) | (pcm[idx + 1] << 8));
            double nf = s / 32768.0;
            sumSq += nf * nf;
        }
        float rms = (float) Math.sqrt(sumSq / nSmp);
        remoteSpeakLevel = rms > remoteSpeakLevel ? (remoteSpeakLevel * 0.45f + rms * 0.55f) : (remoteSpeakLevel * 0.78f + rms * 0.22f);
        if (remoteSpeakLevel > 0.022f) remoteSpeakAt = System.currentTimeMillis();
    }

    /** Clean 3:2 linear downsample 24kHz -> 16kHz 16-bit PCM (for legacy clients & 16kHz wideband u-law). */
    private static byte[] downsample24to16(byte[] in, int len) {
        int inSmp = len / 2;
        int outSmp = (inSmp * 2) / 3;
        byte[] out = new byte[outSmp * 2];
        for (int i = 0; i < outSmp; i++) {
            float pos = i * 1.5f;
            int idx = (int) pos;
            float frac = pos - idx;
            int i0 = Math.min(inSmp - 1, idx) * 2;
            int i1 = Math.min(inSmp - 1, idx + 1) * 2;
            short s0 = (short) ((in[i0] & 0xFF) | (in[i0 + 1] << 8));
            short s1 = (short) ((in[i1] & 0xFF) | (in[i1 + 1] << 8));
            short v = (short) Math.round(s0 + (s1 - s0) * frac);
            out[i * 2] = (byte) (v & 0xFF);
            out[i * 2 + 1] = (byte) ((v >> 8) & 0xFF);
        }
        return out;
    }

    /** Clean 2:3 linear upsample 16kHz -> 24kHz 16-bit PCM (for incoming audio from older clients or 16kHz u-law). */
    private static byte[] resample16to24(byte[] in, int off, int len) {
        int inSmp = len / 2;
        int outSmp = (inSmp * 3) / 2;
        byte[] out = new byte[outSmp * 2];
        for (int i = 0; i < outSmp; i++) {
            float pos = i * (2f / 3f);
            int idx = (int) pos;
            float frac = pos - idx;
            int i0 = off + Math.min(inSmp - 1, idx) * 2;
            int i1 = off + Math.min(inSmp - 1, idx + 1) * 2;
            short s0 = (short) ((in[i0] & 0xFF) | (in[i0 + 1] << 8));
            short s1 = (short) ((in[i1] & 0xFF) | (in[i1 + 1] << 8));
            short v = (short) Math.round(s0 + (s1 - s0) * frac);
            out[i * 2] = (byte) (v & 0xFF);
            out[i * 2 + 1] = (byte) ((v >> 8) & 0xFF);
        }
        return out;
    }

    private void startNetwork() {
        try {
            WifiManager wm = (WifiManager) ctx.getApplicationContext().getSystemService(Context.WIFI_SERVICE);
            if (wm != null) {
                mcastLock = wm.createMulticastLock("metulas_social");
                mcastLock.setReferenceCounted(false);
                mcastLock.acquire();
            }
        } catch (Throwable ignored) { }

        // UDP Discovery Listener (HELLO + WHOIS + IAM)
        new Thread(() -> {
            MulticastSocket ms = null;
            try {
                ms = new MulticastSocket(DISC_PORT);
                ms.setReuseAddress(true);
                try { ms.joinGroup(InetAddress.getByName(MCAST_GROUP)); } catch (Throwable ignored) { }
                byte[] buf = new byte[1024];
                DatagramPacket pkt = new DatagramPacket(buf, buf.length);
                while (alive) {
                    ms.receive(pkt);
                    String msg = new String(pkt.getData(), 0, pkt.getLength(), StandardCharsets.UTF_8);
                    String ip = pkt.getAddress() != null ? pkt.getAddress().getHostAddress() : "";
                    handleBeacon(msg, ip);
                }
            } catch (Throwable ignored) {
            } finally {
                if (ms != null) try { ms.close(); } catch (Throwable ignored) { }
            }
        }, "metulas-disc-rx").start();

        // UDP Discovery Broadcaster
        new Thread(() -> {
            while (alive) {
                broadcastOnce();
                try { Thread.sleep(3000); } catch (InterruptedException e) { break; }
            }
        }, "metulas-disc-tx").start();

        // TCP Signaling & Chat Server
        new Thread(() -> {
            try {
                tcpServer = new ServerSocket();
                tcpServer.setReuseAddress(true);
                tcpServer.bind(new InetSocketAddress(TCP_PORT));
                while (alive) {
                    final Socket s = tcpServer.accept();
                    new Thread(() -> handleTcpClient(s), "metulas-tcp-c").start();
                }
            } catch (Throwable ignored) { }
        }, "metulas-tcp-srv").start();

        // Global Metulas v7 Relay (worldwide user directory, encrypted vaults, DMs, friend requests, and voice calling)
        relay = new MqttRelay("metulas_" + myUid + "_" + (System.currentTimeMillis() % 10000), new MqttRelay.Callback() {
            @Override public void onConnected() {
                relay.subscribe(TOPIC_USERS + "+");
                relay.subscribe(TOPIC_PFP + "+");
                relay.subscribe(TOPIC_VAULT + "+");
                relay.subscribe(TOPIC_INBOX + myUid);
                relay.subscribe(TOPIC_PING);
                String rt = voiceRoomTopic;
                if (rt != null && voiceActive) relay.subscribe(rt + "+");
                String st = screenRoomTopic;
                if (st != null && voiceActive) relay.subscribe(st + "+");
                publishGlobalProfile();
                publishGlobalPfp();
                if (!isGuestMode()) syncEncryptedVaultAsync();
                if (!isGuestMode()) relay.publish(TOPIC_PING, "WHO|" + myUid, false);
            }

            @Override public void onMessage(String topic, byte[] payload, boolean retained) {
                if (topic == null || payload == null) return;
                if (topic.startsWith(TOPIC_VOICE)) {
                    if (!isGuestMode()) handleGlobalVoice(topic, payload);
                } else if (topic.startsWith(TOPIC_SCREEN)) {
                    if (!isGuestMode()) handleGlobalScreen(topic, payload);
                } else if (topic.startsWith(TOPIC_PFP)) {
                    handleGlobalPfp(topic.substring(TOPIC_PFP.length()), payload);
                } else if (topic.startsWith(TOPIC_VAULT)) {
                    String slot = topic.substring(TOPIC_VAULT.length());
                    if (payload.length == 0) {
                        vaultRecords.remove(slot);
                    } else {
                        vaultRecords.put(slot, new String(payload, StandardCharsets.UTF_8));
                    }
                    synchronized (vaultWaitLock) { vaultWaitLock.notifyAll(); }
                } else if (topic.startsWith(TOPIC_USERS)) {
                    handleGlobalUser(new String(payload, StandardCharsets.UTF_8), retained);
                } else if (topic.startsWith(TOPIC_INBOX)) {
                    if (!isGuestMode()) handleProtocolLine(new String(payload, StandardCharsets.UTF_8), "");
                } else if (TOPIC_PING.equals(topic)) {
                    String s = new String(payload, StandardCharsets.UTF_8);
                    if (s.startsWith("WHO|") && !s.equals("WHO|" + myUid)) publishGlobalProfile();
                }
            }
        });

        // Global online presence heartbeat every 25s
        new Thread(() -> {
            while (alive) {
                try { Thread.sleep(25_000); } catch (InterruptedException e) { break; }
                publishGlobalProfile();
            }
        }, "metulas-global-hb").start();
    }

    void publishGlobalProfile() {
        if (prefs.getBoolean("guest_mode", false)) return;
        MqttRelay r = relay;
        String u = myUsername();
        if (r == null || !r.isConnected() || u.isEmpty()) return;
        try {
            JSONObject o = new JSONObject();
            o.put("uid", myUid);
            o.put("u", u);
            o.put("st", currentActivity);
            o.put("home", myHomeName);
            o.put("av", prefs.getInt("avatar", -1));
            o.put("v", 5);
            o.put("ts", System.currentTimeMillis());
            r.publish(TOPIC_USERS + myUid, o.toString(), true);
        } catch (Throwable ignored) { }
    }

    /** Publishes a compact 128x128 JPEG of our custom profile photo (or clears it if using default/gradient) so everyone sees our real PFP. */
    void publishGlobalPfp() {
        if (prefs.getBoolean("guest_mode", false)) return;
        final MqttRelay r = relay;
        if (r == null || !r.isConnected() || myUsername().isEmpty()) return;
        new Thread(() -> {
            try {
                File pf = new File(ctx.getFilesDir(), "profile.png");
                if (pf.isFile() && pf.length() > 0) {
                    Bitmap src = BitmapFactory.decodeFile(pf.getPath());
                    if (src != null) {
                        Bitmap sm = Bitmap.createScaledBitmap(src, 128, 128, true);
                        java.io.ByteArrayOutputStream baos = new java.io.ByteArrayOutputStream();
                        sm.compress(Bitmap.CompressFormat.JPEG, 76, baos);
                        byte[] jpg = baos.toByteArray();
                        if (jpg.length > 0 && jpg.length < 32_000) {
                            r.publish(TOPIC_PFP + myUid, jpg, true);
                        }
                        if (sm != src) sm.recycle();
                        src.recycle();
                        return;
                    }
                }
                r.publish(TOPIC_PFP + myUid, new byte[0], true);
            } catch (Throwable ignored) { }
        }, "metulas-pfp-pub").start();
    }

    private void handleGlobalPfp(String uid, byte[] payload) {
        if (uid == null || uid.isEmpty() || myUid.equals(uid)) return;
        try {
            File d = new File(ctx.getFilesDir(), "friends");
            File af = new File(d, uid + ".png");
            if (payload == null || payload.length == 0) {
                avatars.remove(uid);
                if (af.exists()) af.delete();
                listener.onSocialChanged();
                return;
            }
            Bitmap b = BitmapFactory.decodeByteArray(payload, 0, payload.length);
            if (b != null) {
                d.mkdirs();
                try (FileOutputStream fo = new FileOutputStream(af)) { fo.write(payload); }
                avatars.put(uid, b);
                listener.onSocialChanged();
            }
        } catch (Throwable ignored) { }
    }

    private void handleGlobalUser(String json, boolean retained) {
        if (json == null || !json.startsWith("{")) return;
        try {
            JSONObject o = new JSONObject(json);
            String uid = o.optString("uid", "").trim();
            String user = o.optString("u", "").trim();
            if (uid.isEmpty() || user.isEmpty() || myUid.equals(uid)) return;
            String lower = user.toLowerCase(Locale.ROOT);
            claimedNames.put(lower, uid);
            Peer p = peers.get(uid);
            boolean isNew = (p == null);
            if (p == null) { p = new Peer(); p.uid = uid; peers.put(uid, p); }
            boolean wasOnline = p.isOnline();
            boolean changed = isNew || !user.equals(p.username);
            p.username = user;
            p.homeName = o.optString("home", "");
            p.avatarIdx = o.optInt("av", -1);
            p.v5User = o.optInt("v", 5) >= 5;
            long now = System.currentTimeMillis();
            long ts = retained ? Math.min(now, o.optLong("ts", 0)) : now;
            if (ts > p.lastSeen) p.lastSeen = ts;
            String st = o.optString("st", "In Home");
            p.status = p.isOnline() ? (st.isEmpty() ? "Online" : st) : "Offline";
            if (changed || isNew || wasOnline != p.isOnline()) listener.onSocialChanged();
        } catch (Throwable ignored) { }
    }

    private void handleGlobalScreen(String topic, byte[] jpg) {
        if (!voiceActive || topic == null) return;
        if (topic.endsWith("/" + myUid)) return;
        if (jpg == null || jpg.length == 0) {
            synchronized (screenLock) { remoteScreenBitmap = null; }
            remoteScreenSharer = null;
            remoteScreenUpdatedAt = 0L;
            listener.onSocialChanged();
            return;
        }
        if (jpg.length > 58_000) return;
        applyRemoteScreen(jpg);
    }

    private void handleGlobalVoice(String topic, byte[] ulaw) {
        if (!voiceActive || ulaw == null || ulaw.length == 0) return;
        if (topic.endsWith("/" + myUid)) return; // ignore our own echo
        lastPeerAliveAt = System.currentTimeMillis();
        if (System.currentTimeMillis() - lastDirectAudioRxAt < 1500L) return; // direct UDP audio already playing
        byte[] pcm24;
        if (hasPrefix(ulaw, ulaw.length, HD_ULAW_TAG) && ulaw.length > 4) {
            // Wideband 16kHz u-law -> 16kHz PCM -> smooth 24kHz PCM
            peerSupportsHdVoice = true;
            int n = ulaw.length - 4;
            byte[] p16 = new byte[n * 2];
            for (int i = 0; i < n; i++) {
                short s = ulawToPcm(ulaw[4 + i]);
                p16[i * 2] = (byte) (s & 0xFF);
                p16[i * 2 + 1] = (byte) ((s >> 8) & 0xFF);
            }
            pcm24 = resample16to24(p16, 0, p16.length);
        } else {
            // Legacy 8kHz u-law -> 24kHz 16-bit PCM (3x smooth linear interpolation upsample)
            pcm24 = new byte[ulaw.length * 6];
            short prev = ulawToPcm(ulaw[0]);
            for (int i = 0; i < ulaw.length; i++) {
                short cur = ulawToPcm(ulaw[i]);
                short s0 = (short) ((prev * 2 + cur) / 3);
                short s1 = (short) ((prev + cur * 2) / 3);
                int o = i * 6;
                pcm24[o] = (byte) (s0 & 0xFF); pcm24[o + 1] = (byte) ((s0 >> 8) & 0xFF);
                pcm24[o + 2] = (byte) (s1 & 0xFF); pcm24[o + 3] = (byte) ((s1 >> 8) & 0xFF);
                pcm24[o + 4] = (byte) (cur & 0xFF); pcm24[o + 5] = (byte) ((cur >> 8) & 0xFF);
                prev = cur;
            }
        }
        updateRemoteSpeakLevel(pcm24, 0, pcm24.length);
        while (!voicePlayQueue.offer(pcm24)) voicePlayQueue.poll();
    }

    private void sendUdp(String payload, String directIp) {
        byte[] data = payload.getBytes(StandardCharsets.UTF_8);
        try (DatagramSocket s = new DatagramSocket()) {
            s.setBroadcast(true);
            if (directIp != null && !directIp.isEmpty()) {
                try { s.send(new DatagramPacket(data, data.length, InetAddress.getByName(directIp), DISC_PORT)); } catch (Throwable ignored) { }
            }
            try { s.send(new DatagramPacket(data, data.length, InetAddress.getByName(MCAST_GROUP), DISC_PORT)); } catch (Throwable ignored) { }
            try { s.send(new DatagramPacket(data, data.length, InetAddress.getByName("255.255.255.255"), DISC_PORT)); } catch (Throwable ignored) { }
        } catch (Throwable ignored) { }
    }

    private void broadcastOnce() {
        if (prefs.getBoolean("guest_mode", false)) return;
        String u = myUsername();
        if (u.isEmpty()) return;
        claimedNames.put(u.toLowerCase(Locale.ROOT), myUid);
        String payload = "HELLO|" + myUid + "|" + safe(u) + "|" + prefs.getInt("avatar", 0) + "|" + safe(currentActivity);
        sendUdp(payload, null);
    }

    private void sendWhois(String lowerName) {
        if (lowerName == null || lowerName.isEmpty()) return;
        sendUdp("WHOIS|" + myUid + "|" + safe(lowerName), null);
    }

    private void handleBeacon(String msg, String ip) {
        if (msg == null) return;
        String[] f = msg.split("\\|", -1);
        if (f.length < 3) return;
        String cmd = f[0];
        if ("WHOIS".equals(cmd)) {
            String fromUid = f[1], query = f[2].toLowerCase(Locale.ROOT);
            String me = myUsername();
            if (!myUid.equals(fromUid) && !me.isEmpty() && me.toLowerCase(Locale.ROOT).equals(query)) {
                String reply = "IAM|" + myUid + "|" + safe(me) + "|" + prefs.getInt("avatar", 0) + "|" + safe(currentActivity);
                sendUdp(reply, ip);
            }
            return;
        }
        if ((!"HELLO".equals(cmd) && !"IAM".equals(cmd)) || f.length < 5) return;
        String uid = f[1], user = f[2];
        if (uid.isEmpty() || myUid.equals(uid) || user.isEmpty()) return;
        String lower = user.toLowerCase(Locale.ROOT);
        claimedNames.put(lower, uid);

        Peer p = peers.get(uid);
        boolean isNew = (p == null);
        if (p == null) { p = new Peer(); p.uid = uid; peers.put(uid, p); }
        boolean changed = isNew || !user.equals(p.username) || !ip.equals(p.ip);
        p.username = user;
        p.ip = ip;
        try { p.avatarIdx = Integer.parseInt(f[3]); } catch (Throwable ignored) { }
        p.status = f[4].isEmpty() ? "Online" : f[4];
        p.lastSeen = System.currentTimeMillis();
        if (ip != null && !ip.isEmpty()) p.lastLanSeen = p.lastSeen;
        if (uid.equals(voicePeerUid) && !ip.isEmpty()) voicePeerIp = ip;

        // If we had a pending outgoing request for this username, upgrade it and deliver FREQ automatically!
        Peer pend = peers.remove("pending:" + lower);
        if (pend != null && pend.outgoingReq && !p.friend && !isBlocked(uid)) {
            p.outgoingReq = true;
            saveState();
            sendTcp(ip, "FREQ|" + myUid + "|" + safe(myUsername()) + "|" + prefs.getInt("avatar", 0));
            changed = true;
        }

        if (changed) {
            if (!avatars.containsKey(uid)) requestAvatar(p);
            listener.onSocialChanged();
        }
    }

    private void handleTcpClient(Socket s) {
        try {
            s.setSoTimeout(5000);
            String remoteIp = s.getInetAddress() != null ? s.getInetAddress().getHostAddress() : "";
            BufferedReader br = new BufferedReader(new InputStreamReader(s.getInputStream(), StandardCharsets.UTF_8));
            PrintWriter pw = new PrintWriter(new OutputStreamWriter(s.getOutputStream(), StandardCharsets.UTF_8), true);
            String line = br.readLine();
            if (line == null) return;
            String[] f = line.split("\\|", -1);
            String cmd = f[0];
            if ("AVATAR_REQ".equals(cmd)) {
                File pf = new File(ctx.getFilesDir(), "profile.png");
                if (pf.isFile() && pf.length() < 400_000) {
                    byte[] raw = readAll(pf);
                    pw.println("AVATAR_OK|" + Base64.encodeToString(raw, Base64.NO_WRAP));
                } else pw.println("AVATAR_NONE");
                return;
            }
            handleProtocolLine(line, remoteIp);
        } catch (Throwable ignored) {
        } finally {
            try { s.close(); } catch (Throwable ignored) { }
        }
    }

    private void handleProtocolLine(String line, String remoteIp) {
        if (line == null || line.isEmpty()) return;
        try {
            String[] f = line.split("\\|", -1);
            int n = f.length;
            if (n < 3) return;
            String cmd = f[0];
            // Deduplicate messages delivered over both LAN TCP and global MQTT relay
            String last = f[n - 1];
            if (last.startsWith("mid_")) {
                if (!seenMsgIds.add(last)) return;
                if (seenMsgIds.size() > 300) seenMsgIds.clear();
                n--;
            }
            if (n < 3) return;
            String uid = f[1], user = f[2];
            if (uid.isEmpty() || myUid.equals(uid)) return;
            if (!user.isEmpty()) claimedNames.put(user.toLowerCase(Locale.ROOT), uid);
            if (isBlocked(uid)) return;

            Peer p = peers.get(uid);
            if (p == null) { p = new Peer(); p.uid = uid; peers.put(uid, p); }
            p.username = user;
            p.lastSeen = System.currentTimeMillis();
            if (remoteIp != null && !remoteIp.isEmpty()) {
                p.ip = remoteIp;
                p.lastLanSeen = p.lastSeen;
            }

            // Clean up any pending-by-name placeholder for this user
            peers.remove("pending:" + user.toLowerCase(Locale.ROOT));

            if ("FREQ".equals(cmd)) {
                if (!p.friend) {
                    if (p.outgoingReq) {
                        acceptFriendRequest(p);
                    } else {
                        p.incomingReq = true;
                        saveState();
                        requestAvatar(p);
                        listener.onIncomingFriendRequest(p);
                    }
                }
            } else if ("FACC".equals(cmd)) {
                p.friend = true;
                p.incomingReq = false;
                p.outgoingReq = false;
                saveState();
                requestAvatar(p);
                listener.onSocialChanged();
            } else if ("MSG".equals(cmd) && n >= 4) {
                String text = new String(Base64.decode(f[3], Base64.DEFAULT), StandardCharsets.UTF_8);
                String msgId = (n >= 5 && !f[4].isEmpty()) ? f[4] : ("rx_" + System.currentTimeMillis());
                appendChat(uid, msgId, false, text);
                unreadCounts.merge(uid, 1, Integer::sum);
                listener.onIncomingMessage(p, text);
            } else if ("REACT".equals(cmd) && n >= 5) {
                String msgId = f[3];
                String rx = new String(Base64.decode(f[4], Base64.DEFAULT), StandardCharsets.UTF_8);
                List<ChatMsg> list = chats.get(uid);
                if (list != null) {
                    synchronized (list) {
                        for (ChatMsg m : list) {
                            if (msgId.equals(m.id)) { m.reaction = rx; break; }
                        }
                    }
                    saveChats();
                    listener.onSocialChanged();
                }
            } else if ("UNSEND".equals(cmd) && n >= 4) {
                String msgId = f[3];
                List<ChatMsg> list = chats.get(uid);
                if (list != null) {
                    synchronized (list) {
                        for (ChatMsg m : list) {
                            if (msgId.equals(m.id)) { m.unsent = true; m.reaction = ""; break; }
                        }
                    }
                    saveChats();
                    listener.onSocialChanged();
                }
            } else if ("CALL_INVITE".equals(cmd)) {
                incomingCallPeer = p;
                incomingCallIsMessenger = (n >= 4 && "msgr".equals(f[3]));
                peerSupportsHdVoice = (n >= 5 && "hd24".equals(f[4]));
                incomingCallRoom = (n >= 6 && !f[5].trim().isEmpty()) ? f[5].trim() : null;
                voicePeerUid = p.uid;
                voicePeerIp = p.ip;
                PartyService.ensureRunning(ctx);
                listener.onIncomingCall(p);
            } else if ("CALL_ACCEPT".equals(cmd)) {
                NotifListener.stopCallSound(ctx);
                if (activePartyRoom == null && n >= 5 && !f[4].trim().isEmpty()) activePartyRoom = f[4].trim();
                addPartyMember(p.uid, p.username);
                activeCallConnected = true;
                if (n >= 4 && "hd24".equals(f[3])) peerSupportsHdVoice = true;
                startVoiceStream(p.uid, p.ip, activePartyRoom != null ? activePartyRoom : voiceRoomOf(myUid, p.uid));
                listener.onCallAccepted(p);
            } else if ("GAME_INVITE".equals(cmd) && n >= 5) {
                String pkg = f[3].trim();
                String label = new String(Base64.decode(f[4], Base64.DEFAULT), StandardCharsets.UTF_8);
                if (!pkg.isEmpty()) {
                    pendingInviteFromUid = p.uid;
                    pendingInviteFromName = p.username;
                    pendingInvitePkg = pkg;
                    pendingInviteLabel = label.isEmpty() ? pkg : label;
                    pendingInviteAt = System.currentTimeMillis();
                    listener.onGameInvite(p, pkg, pendingInviteLabel);
                }
            } else if ("GAME_INVITE_REPLY".equals(cmd) && n >= 5) {
                String status = f[3].trim();
                String label = new String(Base64.decode(f[4], Base64.DEFAULT), StandardCharsets.UTF_8);
                listener.onGameInviteReply(p, status, label);
            } else if ("P2P_ADDR".equals(cmd) && n >= 5) {
                // Direct headset-to-headset STUN address exchange via signaling bridge (safely ignored by older clients)
                Peer inc = incomingCallPeer;
                boolean matchesCall = uid.equals(voicePeerUid) || (inc != null && uid.equals(inc.uid));
                if (matchesCall) {
                    String rip = f[3].trim();
                    int rport = 0;
                    try { rport = Integer.parseInt(f[4].trim()); } catch (Throwable ignored) { }
                    if (!rip.isEmpty() && rport > 0 && rport <= 65535) {
                        p2pPeerUid = uid;
                        p2pPeerIp = rip;
                        p2pPeerPort = rport;
                        if (voiceActive && uid.equals(voicePeerUid)) {
                            sendMyP2pAddrIfReady(false);
                            launchHolePunch(rip, rport, voiceGen);
                        }
                    }
                }
            } else if ("CALL_HB".equals(cmd)) {
                if (uid.equals(voicePeerUid)) {
                    lastPeerAliveAt = System.currentTimeMillis();
                    peerHb = true;
                    if (n >= 4) {
                        peerSentUdpAck = true;
                        if ("1".equals(f[3].trim())) peerConfirmedMyUdpAt = lastPeerAliveAt;
                    }
                }
            } else if ("CALL_END".equals(cmd)) {
                removePartyMember(uid);
                if (!partyMemberUids.isEmpty() && voiceActive) {
                    // Another member left our multi-person Party — keep the Party alive for everyone still in it!
                    PartyService.updateNotification(ctx);
                    listener.onSocialChanged();
                    return;
                }
                String prevTopic = voiceRoomTopic;
                String prevScr = screenRoomTopic;
                lastCallWasMessenger = activeCallIsMessenger || incomingCallIsMessenger;
                voiceActive = false;
                voiceGen++;
                voicePeerIp = null;
                voicePeerUid = null;
                voiceRoomTopic = null;
                screenRoomTopic = null;
                activePartyRoom = null;
                incomingCallRoom = null;
                partyMemberUids.clear();
                partyMemberNames.clear();
                localScreenSharing = false;
                remoteScreenBitmap = null;
                remoteScreenSharer = null;
                remoteScreenUpdatedAt = 0L;
                localSpeakLevel = 0f;
                remoteSpeakLevel = 0f;
                peerSupportsHdVoice = false;
                peerHb = false;
                peerScreenUdp = false;
                peerConfirmedMyUdpAt = 0;
                peerSentUdpAck = false;
                voicePlayQueue.clear();
                pendingRemoteScreenJpg = null;
                pendingInvitePkg = null;
                pendingInviteLabel = null;
                resetP2pState(false, null);
                activePartyWith = null;
                activePartyUid = null;
                incomingCallPeer = null;
                activeCallIsMessenger = false;
                incomingCallIsMessenger = false;
                activeCallConnected = false;
                if (prevTopic != null && relay != null) relay.unsubscribe(prevTopic + "+");
                if (prevScr != null && relay != null) relay.unsubscribe(prevScr + "+");
                if (voiceSock != null) { try { voiceSock.close(); } catch (Throwable ignored) { } voiceSock = null; }
                synchronized (trackLock) {
                    AudioTrack tr = voiceTrack;
                    voiceTrack = null;
                    if (tr != null) {
                        try { tr.pause(); tr.flush(); tr.stop(); tr.release(); } catch (Throwable ignored) { }
                    }
                }
                PartyService.setSystemMicMute(ctx, false);
                prefs.edit().putBoolean("mic_muted", false).apply();
                try {
                    AudioManager am = (AudioManager) ctx.getSystemService(Context.AUDIO_SERVICE);
                    if (am != null) { am.setMicrophoneMute(false); am.setMode(AudioManager.MODE_NORMAL); }
                } catch (Throwable ignored) { }
                listener.onCallEnded(p);
            }
        } catch (Throwable ignored) { }
    }

    private void requestAvatar(final Peer p) {
        if (p == null || p.ip == null || p.ip.isEmpty()) return;
        new Thread(() -> {
            try (Socket s = new Socket()) {
                s.connect(new InetSocketAddress(p.ip, TCP_PORT), 2500);
                s.setSoTimeout(3000);
                PrintWriter pw = new PrintWriter(new OutputStreamWriter(s.getOutputStream(), StandardCharsets.UTF_8), true);
                BufferedReader br = new BufferedReader(new InputStreamReader(s.getInputStream(), StandardCharsets.UTF_8));
                pw.println("AVATAR_REQ|" + myUid);
                String resp = br.readLine();
                if (resp != null && resp.startsWith("AVATAR_OK|")) {
                    byte[] raw = Base64.decode(resp.substring(10), Base64.DEFAULT);
                    Bitmap b = BitmapFactory.decodeByteArray(raw, 0, raw.length);
                    if (b != null) {
                        File d = new File(ctx.getFilesDir(), "friends");
                        d.mkdirs();
                        try (FileOutputStream fo = new FileOutputStream(new File(d, p.uid + ".png"))) { fo.write(raw); }
                        avatars.put(p.uid, b);
                        listener.onSocialChanged();
                    }
                }
            } catch (Throwable ignored) { }
        }, "metulas-av").start();
    }

    private boolean sendTcp(final String ip, final String line) {
        if (ip == null || ip.isEmpty()) return false;
        new Thread(() -> {
            try (Socket s = new Socket()) {
                s.connect(new InetSocketAddress(ip, TCP_PORT), 2500);
                PrintWriter pw = new PrintWriter(new OutputStreamWriter(s.getOutputStream(), StandardCharsets.UTF_8), true);
                pw.println(line);
            } catch (Throwable ignored) { }
        }, "metulas-tcp-tx").start();
        return true;
    }

    private void appendChat(String uid, String msgId, boolean me, String text) {
        List<ChatMsg> l = chats.get(uid);
        if (l == null) { l = Collections.synchronizedList(new ArrayList<>()); chats.put(uid, l); }
        l.add(new ChatMsg(msgId, me, text, System.currentTimeMillis(), "", false));
        saveChats();
    }

    private static String safe(String s) { return s == null ? "" : s.replace("|", "").replace("\n", " ").trim(); }

    private static byte[] readAll(File f) throws Exception {
        try (FileInputStream in = new FileInputStream(f); ByteArrayOutputStream out = new ByteArrayOutputStream()) {
            byte[] buf = new byte[8192]; int r;
            while ((r = in.read(buf)) != -1) out.write(buf, 0, r);
            return out.toByteArray();
        }
    }

    private void loadState() {
        String suf = acctFileSuffix;
        try {
            File f = new File(ctx.getFilesDir(), "social_friends" + suf + ".json");
            if (f.isFile()) {
                JSONArray arr = new JSONArray(new String(readAll(f), StandardCharsets.UTF_8));
                for (int i = 0; i < arr.length(); i++) {
                    JSONObject o = arr.optJSONObject(i);
                    if (o == null) continue;
                    Peer p = new Peer();
                    p.uid = o.optString("uid"); p.username = o.optString("username");
                    p.ip = o.optString("ip"); p.avatarIdx = o.optInt("av", 0);
                    p.friend = o.optBoolean("friend", false);
                    p.incomingReq = o.optBoolean("inReq", false);
                    p.outgoingReq = o.optBoolean("outReq", false);
                    if (!p.uid.isEmpty() && !p.isPendingName()) {
                        Peer ex = peers.get(p.uid);
                        if (ex != null) {
                            ex.friend = p.friend; ex.incomingReq = p.incomingReq; ex.outgoingReq = p.outgoingReq;
                        } else {
                            peers.put(p.uid, p);
                        }
                        if (p.username != null && !p.username.isEmpty()) {
                            claimedNames.put(p.username.toLowerCase(Locale.ROOT), p.uid);
                        }
                        File af = new File(new File(ctx.getFilesDir(), "friends"), p.uid + ".png");
                        if (af.isFile()) { Bitmap b = BitmapFactory.decodeFile(af.getPath()); if (b != null) avatars.put(p.uid, b); }
                    }
                }
            }
        } catch (Throwable ignored) { }
        try {
            File f = new File(ctx.getFilesDir(), "social_blocked" + suf + ".json");
            if (f.isFile()) {
                JSONArray arr = new JSONArray(new String(readAll(f), StandardCharsets.UTF_8));
                for (int i = 0; i < arr.length(); i++) {
                    JSONObject o = arr.optJSONObject(i);
                    if (o == null) continue;
                    String uid = o.optString("uid"), nm = o.optString("name");
                    if (!uid.isEmpty()) {
                        blockedUids.add(uid);
                        if (!nm.isEmpty()) blockedNames.put(uid, nm);
                    }
                }
            }
        } catch (Throwable ignored) { }
        try {
            Set<String> mt = prefs.getStringSet("social_muted_threads" + suf, Collections.emptySet());
            if (mt != null) mutedThreads.addAll(mt);
        } catch (Throwable ignored) { }
        try {
            File f = new File(ctx.getFilesDir(), "social_chats" + suf + ".json");
            if (f.isFile()) {
                JSONObject root = new JSONObject(new String(readAll(f), StandardCharsets.UTF_8));
                java.util.Iterator<String> it = root.keys();
                while (it.hasNext()) {
                    String uid = it.next();
                    JSONArray arr = root.optJSONArray(uid);
                    if (arr == null) continue;
                    List<ChatMsg> list = Collections.synchronizedList(new ArrayList<>());
                    for (int i = 0; i < arr.length(); i++) {
                        JSONObject m = arr.optJSONObject(i);
                        if (m != null) {
                            list.add(new ChatMsg(
                                    m.optString("id", ""),
                                    m.optBoolean("me"),
                                    m.optString("t"),
                                    m.optLong("ts"),
                                    m.optString("rx", ""),
                                    m.optBoolean("un", false)));
                        }
                    }
                    chats.put(uid, list);
                }
            }
        } catch (Throwable ignored) { }
    }

    private synchronized void saveState() {
        String suf = acctFileSuffix;
        try {
            JSONArray arr = new JSONArray();
            for (Peer p : peers.values()) {
                if (!p.friend && !p.incomingReq && !p.outgoingReq) continue;
                JSONObject o = new JSONObject();
                o.put("uid", p.uid); o.put("username", p.username); o.put("ip", p.ip == null ? "" : p.ip);
                o.put("av", p.avatarIdx); o.put("friend", p.friend); o.put("inReq", p.incomingReq); o.put("outReq", p.outgoingReq);
                arr.put(o);
            }
            try (FileOutputStream fo = new FileOutputStream(new File(ctx.getFilesDir(), "social_friends" + suf + ".json"))) {
                fo.write(arr.toString().getBytes(StandardCharsets.UTF_8));
            }
        } catch (Throwable ignored) { }
        try {
            JSONArray arr = new JSONArray();
            for (String uid : blockedUids) {
                JSONObject o = new JSONObject();
                o.put("uid", uid);
                o.put("name", blockedNames.getOrDefault(uid, uid));
                arr.put(o);
            }
            try (FileOutputStream fo = new FileOutputStream(new File(ctx.getFilesDir(), "social_blocked" + suf + ".json"))) {
                fo.write(arr.toString().getBytes(StandardCharsets.UTF_8));
            }
        } catch (Throwable ignored) { }
        syncEncryptedVaultAsync();
    }

    private synchronized void saveChats() {
        String suf = acctFileSuffix;
        try {
            JSONObject root = new JSONObject();
            for (Map.Entry<String, List<ChatMsg>> e : chats.entrySet()) {
                JSONArray arr = new JSONArray();
                List<ChatMsg> copy = new ArrayList<>(e.getValue());
                for (int i = Math.max(0, copy.size() - 60); i < copy.size(); i++) {
                    ChatMsg m = copy.get(i);
                    JSONObject o = new JSONObject();
                    o.put("id", m.id); o.put("me", m.me); o.put("t", m.text); o.put("ts", m.ts);
                    if (m.reaction != null && !m.reaction.isEmpty()) o.put("rx", m.reaction);
                    if (m.unsent) o.put("un", true);
                    arr.put(o);
                }
                root.put(e.getKey(), arr);
            }
            try (FileOutputStream fo = new FileOutputStream(new File(ctx.getFilesDir(), "social_chats" + suf + ".json"))) {
                fo.write(root.toString().getBytes(StandardCharsets.UTF_8));
            }
        } catch (Throwable ignored) { }
        syncEncryptedVaultAsync();
    }

    // ------------------------------------------------------------------ Encrypted Cloud Account Vault (PBKDF2 + AES-256-GCM + AndroidKeyStore)

    interface LoginCallback {
        void onLoginResult(boolean ok, String message, JSONObject restoredMeta);
    }

    private static final int VAULT_PBKDF2_ITERS = 120_000;

    static String vaultSlotOf(String username) {
        try {
            String lower = username == null ? "" : username.trim().replaceFirst("^@", "").toLowerCase(Locale.ROOT);
            byte[] dig = MessageDigest.getInstance("SHA-256")
                    .digest(("metulas_vault_id:" + lower).getBytes(StandardCharsets.UTF_8));
            StringBuilder sb = new StringBuilder(24);
            for (int i = 0; i < 12; i++) sb.append(String.format(Locale.US, "%02x", dig[i] & 0xFF));
            return sb.toString();
        } catch (Throwable e) {
            return Integer.toHexString((username == null ? "" : username).hashCode());
        }
    }

    boolean hasAccountPassword() {
        if (activeVaultKey != null) return true;
        String suf = acctFileSuffix;
        return !prefs.getString("vault_wk" + suf, "").isEmpty() && !prefs.getString("vault_salt" + suf, "").isEmpty();
    }

    private static byte[] deriveVaultKey(String lowerUsername, String password, byte[] salt) throws Exception {
        MessageDigest md = MessageDigest.getInstance("SHA-256");
        md.update(("metulas_kdf_v1:" + lowerUsername + ":").getBytes(StandardCharsets.UTF_8));
        md.update(salt);
        byte[] domainSalt = md.digest();
        PBEKeySpec spec = new PBEKeySpec(password.toCharArray(), domainSalt, VAULT_PBKDF2_ITERS, 256);
        try {
            return SecretKeyFactory.getInstance("PBKDF2WithHmacSHA256").generateSecret(spec).getEncoded();
        } finally {
            spec.clearPassword();
        }
    }

    private String keystoreAlias() {
        return "metulas_vk_" + (myUid == null ? "0" : myUid);
    }

    /** Wraps the active 256-bit vault key using AndroidKeyStore hardware AES-GCM so plaintext passwords or keys are never stored. */
    private void storeWrappedVaultKeyLocally(byte[] key32, byte[] kdfSalt) {
        String suf = acctFileSuffix;
        try {
            String alias = keystoreAlias();
            KeyStore ks = KeyStore.getInstance("AndroidKeyStore");
            ks.load(null);
            if (!ks.containsAlias(alias)) {
                KeyGenerator kg = KeyGenerator.getInstance(KeyProperties.KEY_ALGORITHM_AES, "AndroidKeyStore");
                kg.init(new KeyGenParameterSpec.Builder(alias, KeyProperties.PURPOSE_ENCRYPT | KeyProperties.PURPOSE_DECRYPT)
                        .setBlockModes(KeyProperties.BLOCK_MODE_GCM)
                        .setEncryptionPaddings(KeyProperties.ENCRYPTION_PADDING_NONE)
                        .setKeySize(256)
                        .build());
                kg.generateKey();
            }
            SecretKey wrapKey = (SecretKey) ks.getKey(alias, null);
            Cipher c = Cipher.getInstance("AES/GCM/NoPadding");
            c.init(Cipher.ENCRYPT_MODE, wrapKey);
            byte[] iv = c.getIV();
            byte[] ct = c.doFinal(key32);
            prefs.edit()
                    .putString("vault_wk" + suf, Base64.encodeToString(ct, Base64.NO_WRAP))
                    .putString("vault_wiv" + suf, Base64.encodeToString(iv, Base64.NO_WRAP))
                    .putString("vault_salt" + suf, Base64.encodeToString(kdfSalt, Base64.NO_WRAP))
                    .apply();
        } catch (Throwable ignored) { }
    }

    private byte[] loadLocalWrappedVaultKey() {
        if (activeVaultKey != null) return activeVaultKey;
        String suf = acctFileSuffix;
        String wk = prefs.getString("vault_wk" + suf, "");
        String wiv = prefs.getString("vault_wiv" + suf, "");
        if (wk.isEmpty() || wiv.isEmpty()) return null;
        try {
            KeyStore ks = KeyStore.getInstance("AndroidKeyStore");
            ks.load(null);
            SecretKey wrapKey = (SecretKey) ks.getKey(keystoreAlias(), null);
            if (wrapKey == null) return null;
            Cipher c = Cipher.getInstance("AES/GCM/NoPadding");
            c.init(Cipher.DECRYPT_MODE, wrapKey, new GCMParameterSpec(128, Base64.decode(wiv, Base64.DEFAULT)));
            byte[] key = c.doFinal(Base64.decode(wk, Base64.DEFAULT));
            if (key != null && key.length == 32) {
                activeVaultKey = key;
                return key;
            }
        } catch (Throwable ignored) { }
        return null;
    }

    // Full avatar customization (skin/hair/outfit/build/face/brows/eyes/nose/mouth/lashes/marks/lines/stubble) as one string
    static final String[] AV_CFG_KEYS = {"av_skin_tone", "av_hair_color", "av_outfit_color", "av_face_shape", "av_brow_shape",
            "av_eye_shape", "av_eye_color", "av_nose_shape", "av_mouth_shape", "av_lash_style", "av_face_mark", "av_face_lines", "av_stubble"};

    static String avCfgString(SharedPreferences p) {
        StringBuilder sb = new StringBuilder();
        sb.append(Math.round(p.getFloat("av_scale", 1.0f) * 100f));
        for (String k : AV_CFG_KEYS) sb.append(',').append(p.getInt(k, 0));
        return sb.toString();
    }

    static void applyAvCfgString(SharedPreferences.Editor ed, String s) {
        try {
            if (s == null || s.isEmpty()) return;
            String[] parts = s.split(",");
            if (parts.length < 1) return;
            ed.putFloat("av_scale", Math.max(0.84f, Math.min(1.18f, Integer.parseInt(parts[0].trim()) / 100f)));
            for (int i = 0; i < AV_CFG_KEYS.length && i + 1 < parts.length; i++) {
                ed.putInt(AV_CFG_KEYS[i], Math.max(0, Math.min(40, Integer.parseInt(parts[i + 1].trim()))));
            }
        } catch (Throwable ignored) { }
    }

    private JSONObject buildVaultPayloadJson() throws Exception {
        String suf = acctFileSuffix;
        JSONObject root = new JSONObject();
        root.put("uid", myUid);
        root.put("u", myUsername());
        root.put("dn", prefs.getString("display_name", "").trim());
        root.put("bio", prefs.getString("profile_bio", "").trim());
        root.put("avId", prefs.getInt(suf.isEmpty() ? "av_id" : "av_id", 0));
        root.put("avCfg", avCfgString(prefs));
        root.put("col", prefs.getInt("avatar", -1));
        root.put("mir", prefs.getBoolean("show_home_mirror", false));
        root.put("env", prefs.getInt("env", 1));
        root.put("theme", prefs.getInt("theme", 0));
        String hk = suf.isEmpty() ? "history" : ("history" + suf);
        String pk = suf.isEmpty() ? "pinned" : ("pinned" + suf);
        root.put("hist", prefs.getString(hk, ""));
        root.put("pin", prefs.getString(pk, ""));

        JSONArray frArr = new JSONArray();
        for (Peer p : peers.values()) {
            if (!p.friend && !p.incomingReq && !p.outgoingReq) continue;
            JSONObject o = new JSONObject();
            o.put("uid", p.uid); o.put("u", p.username); o.put("ip", p.ip == null ? "" : p.ip);
            o.put("av", p.avatarIdx); o.put("f", p.friend); o.put("in", p.incomingReq); o.put("out", p.outgoingReq);
            frArr.put(o);
        }
        root.put("friends", frArr);

        JSONArray blArr = new JSONArray();
        for (String buid : blockedUids) {
            JSONObject o = new JSONObject();
            o.put("uid", buid);
            o.put("name", blockedNames.getOrDefault(buid, buid));
            blArr.put(o);
        }
        root.put("blocked", blArr);
        root.put("muted", new JSONArray(mutedThreads));

        JSONObject chObj = new JSONObject();
        for (Map.Entry<String, List<ChatMsg>> e : chats.entrySet()) {
            JSONArray arr = new JSONArray();
            List<ChatMsg> copy = new ArrayList<>(e.getValue());
            for (int i = Math.max(0, copy.size() - 40); i < copy.size(); i++) {
                ChatMsg m = copy.get(i);
                JSONObject o = new JSONObject();
                o.put("id", m.id); o.put("me", m.me); o.put("t", m.text); o.put("ts", m.ts);
                if (m.reaction != null && !m.reaction.isEmpty()) o.put("rx", m.reaction);
                if (m.unsent) o.put("un", true);
                arr.put(o);
            }
            chObj.put(e.getKey(), arr);
        }
        root.put("chats", chObj);

        File pf = new File(ctx.getFilesDir(), "profile.png");
        if (pf.isFile() && pf.length() > 0 && !prefs.getBoolean("use_default_pfp", false)) {
            Bitmap src = BitmapFactory.decodeFile(pf.getPath());
            if (src != null) {
                Bitmap sm = Bitmap.createScaledBitmap(src, 128, 128, true);
                ByteArrayOutputStream baos = new ByteArrayOutputStream();
                sm.compress(Bitmap.CompressFormat.JPEG, 74, baos);
                if (sm != src) sm.recycle();
                src.recycle();
                byte[] jpg = baos.toByteArray();
                if (jpg.length > 0 && jpg.length < 28_000) {
                    root.put("pfp", Base64.encodeToString(jpg, Base64.NO_WRAP));
                }
            }
        }
        return root;
    }

    private void publishEncryptedVaultNow(String username, byte[] key32, byte[] kdfSalt) throws Exception {
        String lower = username.trim().replaceFirst("^@", "").toLowerCase(Locale.ROOT);
        byte[] plain = buildVaultPayloadJson().toString().getBytes(StandardCharsets.UTF_8);
        byte[] iv = new byte[12];
        new SecureRandom().nextBytes(iv);
        Cipher c = Cipher.getInstance("AES/GCM/NoPadding");
        c.init(Cipher.ENCRYPT_MODE, new SecretKeySpec(key32, "AES"), new GCMParameterSpec(128, iv));
        c.updateAAD(("metulas-v7:" + lower).getBytes(StandardCharsets.UTF_8));
        byte[] ct = c.doFinal(plain);

        JSONObject env = new JSONObject();
        env.put("v", 1);
        env.put("s", Base64.encodeToString(kdfSalt, Base64.NO_WRAP));
        env.put("iv", Base64.encodeToString(iv, Base64.NO_WRAP));
        env.put("ct", Base64.encodeToString(ct, Base64.NO_WRAP));
        env.put("ts", System.currentTimeMillis());

        String slot = vaultSlotOf(lower);
        String jsonStr = env.toString();
        vaultRecords.put(slot, jsonStr);
        MqttRelay r = relay;
        for (int w = 0; w < 20 && (r == null || !r.isConnected()); w++) {
            try { Thread.sleep(150); } catch (InterruptedException ignored) { break; }
            r = relay;
        }
        if (r != null && r.isConnected()) {
            r.publish(TOPIC_VAULT + slot, jsonStr, true);
        }
    }

    /** Sets/changes the account recovery password and immediately uploads an AES-256-GCM encrypted backup. */
    void setAccountPasswordAsync(String password, ResultCallback cb) {
        final String u = myUsername();
        if (u.isEmpty()) { if (cb != null) cb.onResult(false, "Set a username first"); return; }
        if (password == null || password.length() < 4) {
            if (cb != null) cb.onResult(false, "Password must be at least 4 characters");
            return;
        }
        final String lower = u.toLowerCase(Locale.ROOT);
        new Thread(() -> {
            try {
                byte[] salt = new byte[16];
                new SecureRandom().nextBytes(salt);
                byte[] key = deriveVaultKey(lower, password, salt);
                activeVaultKey = key;
                storeWrappedVaultKeyLocally(key, salt);
                publishEncryptedVaultNow(u, key, salt);
                if (cb != null) cb.onResult(true, "Password saved — encrypted backup active");
            } catch (Throwable t) {
                if (cb != null) cb.onResult(false, "Couldn't encrypt backup");
            }
        }, "metulas-vault-set").start();
    }

    void syncEncryptedVaultAsync() {
        final String u = myUsername();
        if (u.isEmpty()) return;
        final byte[] key = loadLocalWrappedVaultKey();
        if (key == null) return;
        final String saltB64 = prefs.getString("vault_salt" + acctFileSuffix, "");
        if (saltB64.isEmpty()) return;
        new Thread(() -> {
            try {
                byte[] salt = Base64.decode(saltB64, Base64.DEFAULT);
                publishEncryptedVaultNow(u, key, salt);
            } catch (Throwable ignored) { }
        }, "metulas-vault-sync").start();
    }

    /** Logs into an existing backed-up account by username + password, decrypting & restoring friends, chats, avatar, and settings. */
    void loginWithPasswordAsync(String rawUser, String password, LoginCallback cb) {
        final String clean = rawUser == null ? "" : rawUser.trim().replaceFirst("^@", "");
        if (clean.length() < 3) { if (cb != null) cb.onLoginResult(false, "Enter your username", null); return; }
        if (password == null || password.isEmpty()) { if (cb != null) cb.onLoginResult(false, "Enter your password", null); return; }
        final String lower = clean.toLowerCase(Locale.ROOT);
        final String slot = vaultSlotOf(lower);

        new Thread(() -> {
            try {
                // Wait briefly for relay connection & retained vault record delivery
                for (int w = 0; w < 22 && (relay == null || !relay.isConnected()); w++) {
                    try { Thread.sleep(150); } catch (InterruptedException ignored) { break; }
                }
                MqttRelay r = relay;
                if (r != null && r.isConnected() && !vaultRecords.containsKey(slot)) {
                    r.subscribe(TOPIC_VAULT + slot);
                    long dl = System.currentTimeMillis() + 1800L;
                    synchronized (vaultWaitLock) {
                        while (!vaultRecords.containsKey(slot)) {
                            long rem = dl - System.currentTimeMillis();
                            if (rem <= 0) break;
                            try { vaultWaitLock.wait(rem); } catch (InterruptedException ignored) { break; }
                        }
                    }
                }
                String rawEnv = vaultRecords.get(slot);
                if (rawEnv == null || rawEnv.isEmpty()) {
                    if (cb != null) cb.onLoginResult(false, "No backed-up account found for @" + clean, null);
                    return;
                }
                JSONObject env = new JSONObject(rawEnv);
                byte[] salt = Base64.decode(env.getString("s"), Base64.DEFAULT);
                byte[] iv   = Base64.decode(env.getString("iv"), Base64.DEFAULT);
                byte[] ct   = Base64.decode(env.getString("ct"), Base64.DEFAULT);
                byte[] key  = deriveVaultKey(lower, password, salt);

                Cipher c = Cipher.getInstance("AES/GCM/NoPadding");
                c.init(Cipher.DECRYPT_MODE, new SecretKeySpec(key, "AES"), new GCMParameterSpec(128, iv));
                c.updateAAD(("metulas-v7:" + lower).getBytes(StandardCharsets.UTF_8));
                byte[] plain = c.doFinal(ct);

                JSONObject data = new JSONObject(new String(plain, StandardCharsets.UTF_8));
                String rUid = data.optString("uid", "").trim();
                String rUser = data.optString("u", clean).trim();
                if (rUid.isEmpty() || rUser.isEmpty()) {
                    if (cb != null) cb.onLoginResult(false, "Backup data is invalid", null);
                    return;
                }
                // Apply restored account identity, friends, chats, PFP, and settings!
                synchronized (SocialNet.this) {
                    if (voiceActive || activePartyWith != null || incomingCallPeer != null) endCall();
                    String oldUid = myUid;
                    if (r != null && r.isConnected() && oldUid != null && !oldUid.equals(rUid)) {
                        r.unsubscribe(TOPIC_INBOX + oldUid);
                    }
                    String suf = acctFileSuffix;
                    String uidKey = suf.isEmpty() ? "social_uid" : ("social_uid" + suf);
                    myUid = rUid;
                    prefs.edit().putString(uidKey, rUid)
                            .putString("profile_name", rUser)
                            .putBoolean("guest_mode", false)
                            .putString("display_name", data.optString("dn", rUser))
                            .putString("profile_bio", data.optString("bio", ""))
                            .putInt("av_id", Math.max(0, Math.min(31, data.optInt("avId", 0))))
                            .putInt("avatar", data.optInt("col", -1))
                            .putString("av_cfg_blob", data.optString("avCfg", ""))
                            .putBoolean("show_home_mirror", data.optBoolean("mir", false))
                            .putInt("env", data.optInt("env", 1))
                            .putInt("theme", data.optInt("theme", 0))
                            .putString(suf.isEmpty() ? "history" : ("history" + suf), data.optString("hist", ""))
                            .putString(suf.isEmpty() ? "pinned" : ("pinned" + suf), data.optString("pin", ""))
                            .apply();
                    { SharedPreferences.Editor aed = prefs.edit(); applyAvCfgString(aed, data.optString("avCfg", "")); aed.apply(); }

                    String pfpB64 = data.optString("pfp", "");
                    File pf = new File(ctx.getFilesDir(), "profile.png");
                    if (!pfpB64.isEmpty()) {
                        byte[] jpg = Base64.decode(pfpB64, Base64.DEFAULT);
                        try (FileOutputStream fo = new FileOutputStream(pf)) { fo.write(jpg); }
                        prefs.edit().putBoolean("use_default_pfp", false).apply();
                    } else {
                        if (pf.exists()) pf.delete();
                        prefs.edit().putBoolean("use_default_pfp", data.optInt("col", -1) < 0).apply();
                    }

                    for (Peer p : peers.values()) { p.friend = false; p.incomingReq = false; p.outgoingReq = false; }
                    JSONArray frArr = data.optJSONArray("friends");
                    if (frArr != null) {
                        for (int i = 0; i < frArr.length(); i++) {
                            JSONObject o = frArr.optJSONObject(i);
                            if (o == null) continue;
                            String fuid = o.optString("uid");
                            String fu = o.optString("u");
                            if (fuid.isEmpty() || fu.isEmpty() || rUid.equals(fuid)) continue;
                            Peer p = peers.get(fuid);
                            if (p == null) { p = new Peer(); p.uid = fuid; peers.put(fuid, p); }
                            p.username = fu;
                            p.ip = o.optString("ip", "");
                            p.avatarIdx = o.optInt("av", 0);
                            p.friend = o.optBoolean("f", false);
                            p.incomingReq = o.optBoolean("in", false);
                            p.outgoingReq = o.optBoolean("out", false);
                            claimedNames.put(fu.toLowerCase(Locale.ROOT), fuid);
                        }
                    }
                    blockedUids.clear();
                    blockedNames.clear();
                    JSONArray blArr = data.optJSONArray("blocked");
                    if (blArr != null) {
                        for (int i = 0; i < blArr.length(); i++) {
                            JSONObject o = blArr.optJSONObject(i);
                            if (o == null) continue;
                            String buid = o.optString("uid");
                            if (!buid.isEmpty()) {
                                blockedUids.add(buid);
                                blockedNames.put(buid, o.optString("name", buid));
                            }
                        }
                    }
                    mutedThreads.clear();
                    JSONArray mtArr = data.optJSONArray("muted");
                    if (mtArr != null) {
                        for (int i = 0; i < mtArr.length(); i++) {
                            String m = mtArr.optString(i, "");
                            if (!m.isEmpty()) mutedThreads.add(m);
                        }
                    }
                    prefs.edit().putStringSet("social_muted_threads" + suf, new java.util.HashSet<>(mutedThreads)).apply();

                    chats.clear();
                    JSONObject chObj = data.optJSONObject("chats");
                    if (chObj != null) {
                        java.util.Iterator<String> it = chObj.keys();
                        while (it.hasNext()) {
                            String cuid = it.next();
                            JSONArray arr = chObj.optJSONArray(cuid);
                            if (arr == null) continue;
                            List<ChatMsg> list = Collections.synchronizedList(new ArrayList<>());
                            for (int i = 0; i < arr.length(); i++) {
                                JSONObject m = arr.optJSONObject(i);
                                if (m != null) {
                                    list.add(new ChatMsg(m.optString("id", ""), m.optBoolean("me"),
                                            m.optString("t"), m.optLong("ts"), m.optString("rx", ""), m.optBoolean("un", false)));
                                }
                            }
                            chats.put(cuid, list);
                        }
                    }

                    activeVaultKey = key;
                    storeWrappedVaultKeyLocally(key, salt);
                    saveStateWithoutSync();
                    saveChatsWithoutSync();
                    claimedNames.put(rUser.toLowerCase(Locale.ROOT), rUid);
                    if (r != null && r.isConnected()) {
                        r.subscribe(TOPIC_INBOX + myUid);
                        publishGlobalProfile();
                        publishGlobalPfp();
                        r.publish(TOPIC_PING, "WHO|" + myUid, false);
                    }
                    broadcastOnce();
                    listener.onSocialChanged();
                }
                if (cb != null) cb.onLoginResult(true, "Welcome back, @" + rUser + "!", data);
            } catch (javax.crypto.AEADBadTagException bad) {
                if (cb != null) cb.onLoginResult(false, "Incorrect password", null);
            } catch (Throwable t) {
                if (cb != null) cb.onLoginResult(false, "Couldn't log in — check connection", null);
            }
        }, "metulas-vault-login").start();
    }

    private synchronized void saveStateWithoutSync() {
        String suf = acctFileSuffix;
        try {
            JSONArray arr = new JSONArray();
            for (Peer p : peers.values()) {
                if (!p.friend && !p.incomingReq && !p.outgoingReq) continue;
                JSONObject o = new JSONObject();
                o.put("uid", p.uid); o.put("username", p.username); o.put("ip", p.ip == null ? "" : p.ip);
                o.put("av", p.avatarIdx); o.put("friend", p.friend); o.put("inReq", p.incomingReq); o.put("outReq", p.outgoingReq);
                arr.put(o);
            }
            try (FileOutputStream fo = new FileOutputStream(new File(ctx.getFilesDir(), "social_friends" + suf + ".json"))) {
                fo.write(arr.toString().getBytes(StandardCharsets.UTF_8));
            }
        } catch (Throwable ignored) { }
    }

    private synchronized void saveChatsWithoutSync() {
        String suf = acctFileSuffix;
        try {
            JSONObject root = new JSONObject();
            for (Map.Entry<String, List<ChatMsg>> e : chats.entrySet()) {
                JSONArray arr = new JSONArray();
                List<ChatMsg> copy = new ArrayList<>(e.getValue());
                for (int i = Math.max(0, copy.size() - 60); i < copy.size(); i++) {
                    ChatMsg m = copy.get(i);
                    JSONObject o = new JSONObject();
                    o.put("id", m.id); o.put("me", m.me); o.put("t", m.text); o.put("ts", m.ts);
                    if (m.reaction != null && !m.reaction.isEmpty()) o.put("rx", m.reaction);
                    if (m.unsent) o.put("un", true);
                    arr.put(o);
                }
                root.put(e.getKey(), arr);
            }
            try (FileOutputStream fo = new FileOutputStream(new File(ctx.getFilesDir(), "social_chats" + suf + ".json"))) {
                fo.write(root.toString().getBytes(StandardCharsets.UTF_8));
            }
        } catch (Throwable ignored) { }
    }

    void release() {
        alive = false;
        endCall();
        if (relay != null) { relay.release(); relay = null; }
        if (tcpServer != null) try { tcpServer.close(); } catch (Throwable ignored) { }
        if (mcastLock != null && mcastLock.isHeld()) try { mcastLock.release(); } catch (Throwable ignored) { }
    }
}
