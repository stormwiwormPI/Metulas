package com.stormwiwormpi.metulas;

import android.annotation.SuppressLint;
import android.bluetooth.BluetoothDevice;
import android.bluetooth.BluetoothGatt;
import android.bluetooth.BluetoothGattCharacteristic;
import android.bluetooth.BluetoothGattDescriptor;
import android.bluetooth.BluetoothGattServer;
import android.bluetooth.BluetoothGattServerCallback;
import android.bluetooth.BluetoothGattService;
import android.bluetooth.BluetoothManager;
import android.bluetooth.BluetoothProfile;
import android.bluetooth.le.AdvertiseCallback;
import android.bluetooth.le.AdvertiseData;
import android.bluetooth.le.AdvertiseSettings;
import android.bluetooth.le.BluetoothLeAdvertiser;
import android.content.Context;
import android.os.Build;
import android.os.Handler;
import android.os.ParcelUuid;
import android.os.SystemClock;
import android.util.Log;

import java.util.ArrayDeque;
import java.util.Arrays;
import java.util.UUID;

/**
 * A keyboard and mouse over Bluetooth Low Energy ("HID over GATT"). The Quest leaves out Android's own profile for being a keyboard, but an app may offer
 * services of its own over Low Energy, and a PC takes one with these services for a keyboard and mouse. Everything runs on the thread of {@link BtRemote}.
 */
@SuppressLint("MissingPermission")
final class BleHid {
    interface Owner {
        void waiting();                     // a PC can find it now
        void up(BluetoothDevice d);         // a PC listens
        void down();
        void failed(String why);
    }

    private static UUID id(int n) { return UUID.fromString(String.format(java.util.Locale.ROOT, "%08x-0000-1000-8000-00805f9b34fb", n)); }
    private static final UUID HID = id(0x1812), INFO = id(0x180A), BATTERY = id(0x180F), REPORT = id(0x2A4D), ASKS = id(0x2902), WHICH = id(0x2908);
    private static final int READ = BluetoothGattCharacteristic.PERMISSION_READ, SAFE_READ = BluetoothGattCharacteristic.PERMISSION_READ_ENCRYPTED,
            SAFE_WRITE = BluetoothGattCharacteristic.PERMISSION_WRITE_ENCRYPTED;
    private static final int P_READ = BluetoothGattCharacteristic.PROPERTY_READ, P_NOTIFY = BluetoothGattCharacteristic.PROPERTY_NOTIFY,
            P_WRITE = BluetoothGattCharacteristic.PROPERTY_WRITE_NO_RESPONSE;

    private final Context ctx;
    private final Handler io;
    private final Owner owner;
    private final byte[] map;
    private final String known;                     // the PC that was used before
    private final BluetoothGattCharacteristic[] report = new BluetoothGattCharacteristic[4];
    private final byte[][] last = {null, new byte[8], new byte[6], new byte[2]};
    private final ArrayDeque<BluetoothGattService> toAdd = new ArrayDeque<>();
    private BluetoothGattServer server;
    private BluetoothLeAdvertiser air;
    private BluetoothDevice host;
    private boolean over, named = true, onAir;

    BleHid(Context c, Handler io, byte[] map, String known, Owner o) { ctx = c.getApplicationContext(); this.io = io; this.map = map; this.known = known; owner = o; }

    private static BluetoothGattCharacteristic ch(int id, int props, int perms, byte[] v) {
        BluetoothGattCharacteristic c = new BluetoothGattCharacteristic(id(id), props, perms);
        c.setValue(v);
        return c;
    }

    void start(BluetoothManager m) {
        air = m.getAdapter().getBluetoothLeAdvertiser();
        if (air == null) { owner.failed("no advertising"); return; }
        server = m.openGattServer(ctx, calls);
        if (server == null) { owner.failed("no server"); return; }

        BluetoothGattService s = new BluetoothGattService(INFO, BluetoothGattService.SERVICE_TYPE_PRIMARY);
        s.addCharacteristic(ch(0x2A29, P_READ, READ, "Metulas".getBytes()));
        s.addCharacteristic(ch(0x2A50, P_READ, READ, new byte[]{1, -1, -1, 1, 0, 0, 1}));           // 0xFFFF: the number for a maker without one
        toAdd.add(s);
        s = new BluetoothGattService(BATTERY, BluetoothGattService.SERVICE_TYPE_PRIMARY);
        BluetoothGattCharacteristic b = ch(0x2A19, P_READ | P_NOTIFY, READ, new byte[]{100});
        b.addDescriptor(new BluetoothGattDescriptor(ASKS, READ | BluetoothGattDescriptor.PERMISSION_WRITE));
        s.addCharacteristic(b);
        toAdd.add(s);
        s = new BluetoothGattService(HID, BluetoothGattService.SERVICE_TYPE_PRIMARY);
        s.addCharacteristic(ch(0x2A4E, P_READ | P_WRITE, SAFE_READ | SAFE_WRITE, new byte[]{1}));       // protocol: reports
        s.addCharacteristic(ch(0x2A4A, P_READ, SAFE_READ, new byte[]{0x11, 0x01, 0, 2}));               // HID 1.11, no country, connects when it can
        s.addCharacteristic(ch(0x2A4B, P_READ, SAFE_READ, map));
        s.addCharacteristic(ch(0x2A4C, P_WRITE, SAFE_WRITE, new byte[]{0}));
        for (int i = 1; i <= 3; i++) {
            BluetoothGattCharacteristic r = report[i] = ch(0x2A4D, P_READ | P_NOTIFY, SAFE_READ, last[i]);
            r.addDescriptor(new BluetoothGattDescriptor(ASKS, SAFE_READ | SAFE_WRITE));
            BluetoothGattDescriptor w = new BluetoothGattDescriptor(WHICH, SAFE_READ);
            w.setValue(new byte[]{(byte) i, 1});
            r.addDescriptor(w);
            s.addCharacteristic(r);
        }
        toAdd.add(s);
        next();
    }

    /** One service after the other: the next one only when the last is in. */
    private void next() {
        if (over) return;
        BluetoothGattService s = toAdd.poll();
        if (s == null) { advertise(); return; }
        if (!server.addService(s)) owner.failed("service " + s.getUuid());
    }

    private void advertise() {
        if (over || onAir || host != null) return;
        onAir = true;
        AdvertiseSettings set = new AdvertiseSettings.Builder().setAdvertiseMode(AdvertiseSettings.ADVERTISE_MODE_LOW_LATENCY).setConnectable(true).setTimeout(0)
                .setTxPowerLevel(AdvertiseSettings.ADVERTISE_TX_POWER_HIGH).build();
        AdvertiseData data = new AdvertiseData.Builder().addServiceUuid(new ParcelUuid(HID)).build();
        AdvertiseData more = new AdvertiseData.Builder().setIncludeDeviceName(named).build();
        try { air.startAdvertising(set, data, more, onAirCalls); } catch (Throwable e) { onAir = false; owner.failed("advertise " + e); }
    }
    private void quiet() { if (onAir) { onAir = false; try { air.stopAdvertising(onAirCalls); } catch (Throwable ignored) { } } }

    private final AdvertiseCallback onAirCalls = new AdvertiseCallback() {
        @Override public void onStartSuccess(AdvertiseSettings s) { io.post(() -> { if (!over && host == null) owner.waiting(); }); }
        @Override public void onStartFailure(int e) {
            io.post(() -> {
                onAir = false;
                if (over) return;
                if (e == ADVERTISE_FAILED_DATA_TOO_LARGE && named) { named = false; advertise(); }
                else if (e != ADVERTISE_FAILED_ALREADY_STARTED) owner.failed("advertise " + e);
            });
        }
    };

    void stop() {
        over = true;
        quiet();
        queue.clear();
        host = null;
        final BluetoothGattServer s = server;
        server = null;
        if (s != null) { try { s.clearServices(); } catch (Throwable ignored) { } try { s.close(); } catch (Throwable ignored) { } }
    }

    private void use(BluetoothDevice d) {
        if (over || d.equals(host)) return;
        host = d;
        busy = false;
        queue.clear();
        quiet();
        owner.up(d);
    }

    private static byte[] from(byte[] v, int at) { return v == null || at >= v.length ? new byte[0] : at == 0 ? v : Arrays.copyOfRange(v, at, v.length); }
    private void reply(BluetoothDevice d, int req, int status, int at, byte[] v) {
        BluetoothGattServer s = server;
        if (s != null) try { s.sendResponse(d, req, status, at, v); } catch (Throwable e) { Log.w("BtRemote", "reply " + e); }
    }

    private final BluetoothGattServerCallback calls = new BluetoothGattServerCallback() {
        @Override public void onServiceAdded(int status, BluetoothGattService s) {
            io.post(() -> { if (status == BluetoothGatt.GATT_SUCCESS) next(); else if (!over) owner.failed("service " + status); });
        }
        @Override public void onConnectionStateChange(BluetoothDevice d, int status, int now) {
            io.post(() -> {
                if (over) return;
                Log.i("BtRemote", "low energy line " + now + (d.getBondState() == BluetoothDevice.BOND_BONDED ? ", paired" : ""));
                if (now == BluetoothProfile.STATE_CONNECTED) {
                    // a PC that was paired before may take it for granted that we remember what it asked for; any other one asks first
                    if (d.getAddress().equals(known) && d.getBondState() == BluetoothDevice.BOND_BONDED) io.postDelayed(() -> { if (host == null && alive(d)) use(d); }, 1500);
                } else if (d.equals(host)) { host = null; queue.clear(); if (!over) { owner.down(); advertise(); } }
                else if (host == null) { onAir = false; try { air.stopAdvertising(onAirCalls); } catch (Throwable ignored) { } advertise(); }      // it looked and left: be there for the next one
            });
        }
        @Override public void onCharacteristicReadRequest(BluetoothDevice d, int req, int at, BluetoothGattCharacteristic c) {
            byte[] v = c.getValue();
            for (int i = 1; i <= 3; i++) if (c == report[i] || REPORT.equals(c.getUuid()) && report[i] != null && c.getInstanceId() == report[i].getInstanceId()) v = last[i];
            reply(d, req, BluetoothGatt.GATT_SUCCESS, at, from(v, at));
        }
        @Override public void onCharacteristicWriteRequest(BluetoothDevice d, int req, BluetoothGattCharacteristic c, boolean prepared, boolean answer, int at, byte[] v) {
            if (answer) reply(d, req, BluetoothGatt.GATT_SUCCESS, at, v);
        }
        @Override public void onDescriptorReadRequest(BluetoothDevice d, int req, int at, BluetoothGattDescriptor x) {
            byte[] v = ASKS.equals(x.getUuid()) ? new byte[]{(byte) (d.equals(host) ? 1 : 0), 0} : x.getValue();
            reply(d, req, BluetoothGatt.GATT_SUCCESS, at, from(v, at));
        }
        @Override public void onDescriptorWriteRequest(BluetoothDevice d, int req, BluetoothGattDescriptor x, boolean prepared, boolean answer, int at, byte[] v) {
            if (answer) reply(d, req, BluetoothGatt.GATT_SUCCESS, at, v);
            if (ASKS.equals(x.getUuid()) && REPORT.equals(x.getCharacteristic().getUuid()) && v != null && v.length > 0 && v[0] == 1) io.post(() -> use(d));
        }
        @Override public void onNotificationSent(BluetoothDevice d, int status) { io.post(() -> { busy = false; pump(); }); }
    };
    private boolean alive(BluetoothDevice d) {
        try { return ((BluetoothManager) ctx.getSystemService(Context.BLUETOOTH_SERVICE)).getConnectionState(d, BluetoothProfile.GATT) == BluetoothProfile.STATE_CONNECTED; } catch (Throwable e) { return false; }
    }

    // ---- what is sent: one at a time, and of a moving pointer only the newest place

    private final ArrayDeque<byte[]> queue = new ArrayDeque<>();        // first byte: which report
    private boolean busy;
    private long busyAt;

    void send(int id, byte[] b) {
        if (host == null) return;
        final byte[] e = queue.peekLast();
        if (id == 2 && e != null && e[0] == 2 && e[1] == b[0] && e[6] == 0 && b[5] == 0) queue.pollLast();
        final byte[] q = new byte[b.length + 1];
        q[0] = (byte) id;
        System.arraycopy(b, 0, q, 1, b.length);
        if (queue.size() < 400) queue.add(q);
        pump();
    }

    @SuppressWarnings("deprecation")
    private void pump() {
        final BluetoothGattServer s = server;
        if (s == null || host == null || queue.isEmpty()) return;
        final long now = SystemClock.uptimeMillis();
        if (busy && now - busyAt < 250) return;
        final byte[] q = queue.poll(), v = Arrays.copyOfRange(q, 1, q.length);
        final int id = q[0];
        last[id] = v;
        busy = true;
        busyAt = now;
        boolean ok;
        try {
            if (Build.VERSION.SDK_INT >= 33) ok = s.notifyCharacteristicChanged(host, report[id], false, v) == 0;
            else { report[id].setValue(v); ok = s.notifyCharacteristicChanged(host, report[id], false); }
        } catch (Throwable e) { Log.w("BtRemote", "send " + e); ok = false; }
        if (!ok) { busy = false; io.postDelayed(this::pump, 12); }
        else if (!queue.isEmpty()) io.postDelayed(this::pump, 260);        // in case no answer comes
    }
}
