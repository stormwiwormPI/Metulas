package com.stormwiwormpi.metulas;

import android.annotation.SuppressLint;
import android.app.Activity;
import android.bluetooth.BluetoothAdapter;
import android.bluetooth.BluetoothClass;
import android.bluetooth.BluetoothDevice;
import android.bluetooth.BluetoothHidDevice;
import android.bluetooth.BluetoothHidDeviceAppSdpSettings;
import android.bluetooth.BluetoothManager;
import android.bluetooth.BluetoothProfile;
import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;
import android.content.pm.PackageManager;
import android.os.Build;
import android.os.Handler;
import android.os.HandlerThread;
import android.util.Log;

/**
 * The PC's mouse and keyboard without a program on the PC: the headset shows itself to the PC as a Bluetooth keyboard
 * with a mouse, and the PC treats it like any other. Phones have a profile of Android's for that; the Quest leaves it out, there it goes over
 * Bluetooth Low Energy ({@link BleHid}). The pointer is absolute: it covers the PC's main screen from edge to edge.
 */
@SuppressLint("MissingPermission")
final class BtRemote {
    static final int CTRL = 1, SHIFT = 2, ALT = 4, WIN = 8;
    static byte[] unhex(String s) {
        byte[] b = new byte[s.length() / 2];
        for (int i = 0; i < b.length; i++) b[i] = (byte) Integer.parseInt(s.substring(i * 2, i * 2 + 2), 16);
        return b;
    }

    private static final String TAG = "BtRemote";
    static final int OFF = 0, ASK = 1, IMPOSSIBLE = 2, SWITCHED_OFF = 3, STARTING = 4, READY = 5, ON = 6;
    volatile int state = OFF;
    volatile String pc = "";

    private final Activity act;
    private final SharedPreferences prefs;
    private final Runnable changed;
    private BluetoothAdapter adapter;
    private volatile BluetoothHidDevice hid;
    private volatile BluetoothDevice host;
    private HandlerThread thread;
    private Handler io;
    private int buttons, wheelRest;
    private volatile BleHid le;
    /** Over Low Energy: a PC finds the headset without it being made visible first. */
    boolean lowEnergy() { return le != null; }
    private float px, py;

    BtRemote(Activity act, SharedPreferences prefs, Runnable changed) { this.act = act; this.prefs = prefs; this.changed = changed; }

    private void state(int s) { if (state != s) { state = s; Log.i(TAG, "state " + s + " " + pc); changed.run(); } }

    private static final String[] NEEDS = {"android.permission.BLUETOOTH_CONNECT", "android.permission.BLUETOOTH_ADVERTISE"};
    private boolean allowed() {
        if (Build.VERSION.SDK_INT < 31) return true;
        for (String n : NEEDS) if (act.checkSelfPermission(n) != PackageManager.PERMISSION_GRANTED) return false;
        return true;
    }

    /** Starts looking like a keyboard. With ask, the headset may put up its permission question. */
    synchronized void start(boolean ask) {
        if (state >= STARTING) return;
        if (Build.VERSION.SDK_INT < 28) { state(IMPOSSIBLE); return; }
        BluetoothManager m = (BluetoothManager) act.getSystemService(Context.BLUETOOTH_SERVICE);
        adapter = m == null ? null : m.getAdapter();
        if (adapter == null) { state(IMPOSSIBLE); return; }
        if (!allowed()) {
            state(ASK);
            if (ask) act.runOnUiThread(() -> { Shell.pauseMetaForSystemDialog(25_000); act.requestPermissions(NEEDS, 7741); });
            return;
        }
        if (!adapter.isEnabled()) { state(SWITCHED_OFF); return; }
        if (thread == null) { thread = new HandlerThread("metulas-bt"); thread.start(); io = new Handler(thread.getLooper()); }
        state(STARTING);
        if (prefs.getBoolean("bt_le", false) || act.getPackageManager().hasSystemFeature("android.hardware.vr.headtracking")) { startLe(m); return; }
        boolean ok;
        try { ok = adapter.getProfileProxy(act.getApplicationContext(), service, BluetoothProfile.HID_DEVICE); }
        catch (Throwable e) { Log.w(TAG, "no keyboard profile: " + e); ok = false; }
        if (!ok) { startLe(m); return; }
        io.postDelayed(() -> { if (state == STARTING && le == null) other(m); }, 4000);
    }

    /** Android's own way isn't there: from now on over Low Energy. */
    private void other(BluetoothManager m) {
        stop();
        prefs.edit().putBoolean("bt_le", true).apply();
        state(STARTING);
        startLe(m);
    }

    private void startLe(BluetoothManager m) {
        final BleHid[] me = new BleHid[1];
        final BleHid b = me[0] = new BleHid(act, io, DESCRIPTOR, prefs.getString("bt_pc", ""), new BleHid.Owner() {
            private boolean old() { return le != me[0]; }
            @Override public void waiting() { if (!old()) state(READY); }
            @Override public void up(BluetoothDevice d) {
                if (old()) return;
                String n = null;
                try { n = d.getName(); } catch (Throwable ignored) { }
                pc = n == null ? "your PC" : n;
                prefs.edit().putString("bt_pc", d.getAddress()).apply();
                buttons = 0;
                state(ON);
            }
            @Override public void down() { if (!old()) state(READY); }
            @Override public void failed(String why) { Log.w(TAG, "low energy: " + why); if (old()) return; stop(); state(IMPOSSIBLE); }
        });
        le = b;
        io.post(() -> { if (le == b) try { b.start(m); } catch (Throwable e) { Log.w(TAG, "low energy: " + e); stop(); state(IMPOSSIBLE); } });
    }

    synchronized void stop() {
        BluetoothHidDevice h = hid;
        hid = null;
        host = null;
        final BleHid l = le;
        le = null;
        if (l != null && io != null) io.post(l::stop);
        if (h != null) {
            try { h.unregisterApp(); } catch (Throwable ignored) { }
            try { adapter.closeProfileProxy(BluetoothProfile.HID_DEVICE, h); } catch (Throwable ignored) { }
        }
        if (state != IMPOSSIBLE) state(OFF);
    }

    private final BluetoothProfile.ServiceListener service = new BluetoothProfile.ServiceListener() {
        @Override public void onServiceConnected(int profile, BluetoothProfile p) {
            hid = (BluetoothHidDevice) p;
            boolean ok = false;
            try {
                ok = hid.registerApp(new BluetoothHidDeviceAppSdpSettings("Metulas", "Keyboard and mouse", "Metulas", BluetoothHidDevice.SUBCLASS1_COMBO, DESCRIPTOR),
                        null, null, io::post, callback);
            } catch (Throwable e) { Log.w(TAG, "register: " + e); }
            if (!ok) other((BluetoothManager) act.getSystemService(Context.BLUETOOTH_SERVICE));
        }
        @Override public void onServiceDisconnected(int profile) { hid = null; host = null; if (le == null && state > IMPOSSIBLE) state(OFF); }
    };

    private final BluetoothHidDevice.Callback callback = new BluetoothHidDevice.Callback() {
        @Override public void onAppStatusChanged(BluetoothDevice d, boolean registered) {
            if (le != null) return;                 // it goes the other way now
            if (!registered) { if (state > IMPOSSIBLE) state(OFF); return; }
            state(READY);
            BluetoothHidDevice h = hid;
            if (h == null) return;
            // the PC that was used before; otherwise the PC this headset is already paired with
            String last = prefs.getString("bt_pc", "");
            BluetoothDevice best = d;
            for (BluetoothDevice b : adapter.getBondedDevices()) {
                BluetoothClass k = b.getBluetoothClass();
                if (b.getAddress().equals(last)) { best = b; break; }
                if (best == null && k != null && k.getMajorDeviceClass() == BluetoothClass.Device.Major.COMPUTER) best = b;
            }
            if (best != null) h.connect(best);
        }
        @Override public void onConnectionStateChanged(BluetoothDevice d, int s) {
            if (s == BluetoothProfile.STATE_CONNECTED) {
                host = d;
                String n = d.getName();
                pc = n == null ? "your PC" : n;
                prefs.edit().putString("bt_pc", d.getAddress()).apply();
                buttons = 0;
                state(ON);
            } else if (s == BluetoothProfile.STATE_DISCONNECTED && d.equals(host)) { host = null; state(READY); }
        }
        @Override public void onGetReport(BluetoothDevice d, byte type, byte id, int size) {
            BluetoothHidDevice h = hid;
            if (h != null) h.replyReport(d, type, id, new byte[id == 1 ? 8 : id == 2 ? 6 : 2]);
        }
        @Override public void onSetReport(BluetoothDevice d, byte type, byte id, byte[] data) {
            BluetoothHidDevice h = hid;
            if (h != null) h.reportError(d, BluetoothHidDevice.ERROR_RSP_SUCCESS);
        }
    };

    /** Lets a new PC find the headset for three minutes. False: this device has no question for that. */
    boolean showItself() {
        Intent i = new Intent(BluetoothAdapter.ACTION_REQUEST_DISCOVERABLE).putExtra(BluetoothAdapter.EXTRA_DISCOVERABLE_DURATION, 180);
        try {
            if (act.getPackageManager().resolveActivity(i, 0) == null) return false;
            Shell.pauseMetaForSystemDialog(25_000);
            act.startActivity(i);
            return true;
        } catch (Throwable e) { return false; }
    }
    String ownName() { try { String n = adapter == null ? null : adapter.getName(); return n == null ? "this headset" : n; } catch (Throwable e) { return "this headset"; } }

    // ------------------------------------------------------------------ what is sent

    private void send(int id, byte[] b) {
        final BleHid l = le;
        if (l != null) { io.post(() -> l.send(id, b)); return; }
        final BluetoothHidDevice h = hid;
        final BluetoothDevice d = host;
        if (h == null || d == null) return;
        io.post(() -> { try { h.sendReport(d, id, b); } catch (Throwable e) { Log.w(TAG, "send " + e); } });
    }
    private void mouse(int wheel) { send(2, mouseReport(buttons, px, py, wheel)); }
    static byte[] mouseReport(int buttons, float x, float y, int wheel) {
        int X = Math.round(Math.max(0, Math.min(1, x)) * 32767), Y = Math.round(Math.max(0, Math.min(1, y)) * 32767);
        return new byte[]{(byte) buttons, (byte) X, (byte) (X >> 8), (byte) Y, (byte) (Y >> 8), (byte) wheel};
    }

    void move(float x, float y) { px = x; py = y; mouse(0); }
    void button(int b, boolean down, float x, float y) {
        px = x; py = y;
        if (down) buttons |= 1 << b; else buttons &= ~(1 << b);
        mouse(0);
    }
    void wheel(int delta, float x, float y) {
        px = x; py = y;
        wheelRest += delta;
        int n = wheelRest / 120;
        if (n == 0) return;
        wheelRest -= n * 120;
        mouse(Math.max(-127, Math.min(127, n)));
    }
    /** mods: 1 Ctrl, 2 Shift, 4 Alt, 8 Windows; vk: the number Windows gives the key. */
    void key(int mods, int vk) {
        int media = media(vk);
        if (media != 0) { send(3, new byte[]{(byte) media, (byte) (media >> 8)}); send(3, new byte[2]); return; }
        if (vk == 0x5B) mods |= 8;
        press(mods, usage(vk));
    }
    void type(String s) {
        for (int i = 0; i < s.length(); i++) { int k = letter(s.charAt(i)); if (k != 0) press(k >> 8, k & 255); }
    }
    private void press(int mods, int usage) {
        if (mods == 0 && usage == 0) return;
        if (mods != 0) send(1, new byte[]{(byte) mods, 0, 0, 0, 0, 0, 0, 0});
        send(1, new byte[]{(byte) mods, 0, (byte) usage, 0, 0, 0, 0, 0});
        send(1, new byte[8]);
    }

    static int media(int vk) {
        switch (vk) {
            case 0xB3: return 0xCD; case 0xB1: return 0xB6; case 0xB0: return 0xB5;
            case 0xAE: return 0xEA; case 0xAF: return 0xE9; case 0xAD: return 0xE2;
            default: return 0;
        }
    }
    /** A Windows key number as the number keyboards send. */
    static int usage(int vk) {
        if (vk >= 0x41 && vk <= 0x5A) return vk - 0x41 + 4;
        if (vk >= 0x31 && vk <= 0x39) return vk - 0x31 + 0x1E;
        if (vk >= 0x70 && vk <= 0x7B) return vk - 0x70 + 0x3A;
        switch (vk) {
            case 0x30: return 0x27; case 0x0D: return 0x28; case 0x1B: return 0x29; case 0x08: return 0x2A; case 0x09: return 0x2B; case 0x20: return 0x2C;
            case 0x2C: return 0x46; case 0x2D: return 0x49; case 0x24: return 0x4A; case 0x21: return 0x4B; case 0x2E: return 0x4C; case 0x23: return 0x4D; case 0x22: return 0x4E;
            case 0x27: return 0x4F; case 0x25: return 0x50; case 0x28: return 0x51; case 0x26: return 0x52;
            default: return 0;
        }
    }
    private static final String PLAIN = "1234567890\n\u001b\b\t -=[]\\\u0000;'`,./", SHIFTED = "!@#$%^&*()\u0000\u0000\u0000\u0000\u0000_+{}|\u0000:\"~<>?";
    /** The key for a character on a US keyboard, with 0x200 added for Shift; 0 when it has none. */
    static int letter(char c) {
        if (c >= 'a' && c <= 'z') return c - 'a' + 4;
        if (c >= 'A' && c <= 'Z') return 0x200 | c - 'A' + 4;
        if (c == '’' || c == '‘') c = '\'';
        if (c == 0) return 0;
        int i = PLAIN.indexOf(c);
        if (i >= 0) return 0x1E + i;
        i = SHIFTED.indexOf(c);
        return i < 0 ? 0 : 0x200 | 0x1E + i;
    }

    /** What the PC is told: 1 a keyboard, 2 a mouse with an absolute place, 3 media keys. */
    static final byte[] DESCRIPTOR = unhex(
            "05010906a1018501" + "050719e029e71500250175019508" + "8102" + "950175088101" + "95067508150025650507190029658100" + "c0"
            + "05010902a1018502" + "0901a100" + "050919012903150025019503750181029501750581" + "03" + "0501093009311600" + "0026ff7f751095028102" + "09381581257f750895018106" + "c0c0"
            + "050c0901a1018503" + "150026ff0319002aff03751095018100" + "c0");
}
