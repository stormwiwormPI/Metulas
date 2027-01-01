package com.stormwiwormpi.metulas;

import android.Manifest;
import android.bluetooth.BluetoothAdapter;
import android.bluetooth.BluetoothDevice;
import android.bluetooth.BluetoothGatt;
import android.bluetooth.BluetoothGattCallback;
import android.bluetooth.BluetoothGattCharacteristic;
import android.bluetooth.BluetoothGattService;
import android.bluetooth.BluetoothProfile;
import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.content.pm.PackageManager;
import android.os.Build;
import android.view.InputDevice;

import java.io.BufferedReader;
import java.io.File;
import java.io.FileReader;
import java.io.InputStreamReader;
import java.lang.reflect.Field;
import java.lang.reflect.Method;
import java.util.Locale;
import java.util.Set;
import java.util.UUID;
import java.util.concurrent.ConcurrentHashMap;
import java.util.regex.Matcher;
import java.util.regex.Pattern;

/**
 * Zero-command Touch / Touch Plus / Touch Pro controller battery monitor for Quest 1, Quest 2, Quest Pro, Quest 3, and Quest 3S.
 * Combines every available permissionless and standard OS source without requiring any ADB command:
 *   0. OpenXR XR_EXT_interaction_profile_battery_state_display (native runtime)
 *   1. Linux sysfs /sys/class/power_supply/* peripheral battery nodes
 *   2. Android 12+ InputDevice.getBatteryState() (API 31+, zero permissions)
 *   3. BluetoothDevice.getBatteryLevel(), ACTION_BATTERY_LEVEL_CHANGED, & BLE GATT Battery Service (0x180F / 0x2A19)
 *   4. com.oculus.os.Controllers platform API reflection
 *   5. Opportunistic OVRRemoteService fallback if DUMP already happens to be granted
 */
final class Controllers {
    private static final String ACTION_BT_BATTERY = "android.bluetooth.device.action.BATTERY_LEVEL_CHANGED";
    private static final String EXTRA_BT_BATTERY = "android.bluetooth.device.extra.BATTERY_LEVEL";
    private static final UUID UUID_BATTERY_SERVICE = UUID.fromString("0000180f-0000-1000-8000-00805f9b34fb");
    private static final UUID UUID_BATTERY_LEVEL   = UUID.fromString("00002a19-0000-1000-8000-00805f9b34fb");

    volatile int left = -1, right = -1;
    private volatile int openXrLeft = -1, openXrRight = -1;
    private final Context ctx;
    private final Runnable onChanged;
    private final Object wakeLock = new Object();
    private volatile boolean alive = true;
    private volatile boolean pollRequested;
    private volatile boolean backgrounded = false;
    private final ConcurrentHashMap<String, Integer> btLevels = new ConcurrentHashMap<>();
    private final ConcurrentHashMap<String, Long> lastGattProbeAt = new ConcurrentHashMap<>();

    private static final Pattern P_TYPE = Pattern.compile("Type:\\s*(Left|Right|LeftController|RightController|Primary|Secondary)", Pattern.CASE_INSENSITIVE);
    private static final Pattern P_BAT_PCT = Pattern.compile("(?:Battery|BatteryLevel)\\s*[:=]\\s*(\\d{1,3})\\s*%?", Pattern.CASE_INSENSITIVE);
    private static final Pattern P_BAT_EQ = Pattern.compile("\\bbattery\\s*=\\s*(\\d{1,3})\\b", Pattern.CASE_INSENSITIVE);

    private final BroadcastReceiver btReceiver = new BroadcastReceiver() {
        @Override public void onReceive(Context c, Intent i) {
            if (i == null || !ACTION_BT_BATTERY.equals(i.getAction())) return;
            BluetoothDevice d = i.getParcelableExtra(BluetoothDevice.EXTRA_DEVICE);
            int lvl = i.getIntExtra(EXTRA_BT_BATTERY, -1);
            if (d != null && lvl >= 0 && lvl <= 100 && d.getAddress() != null) {
                btLevels.put(d.getAddress(), lvl);
                pollNow();
            }
        }
    };

    Controllers(Context ctx, Runnable onChanged) {
        this.ctx = ctx.getApplicationContext();
        this.onChanged = onChanged;
    }

    void start() {
        try {
            if (Build.VERSION.SDK_INT >= 33) ctx.registerReceiver(btReceiver, new IntentFilter(ACTION_BT_BATTERY), Context.RECEIVER_EXPORTED);
            else ctx.registerReceiver(btReceiver, new IntentFilter(ACTION_BT_BATTERY));
        } catch (Throwable ignored) { }
        Thread th = new Thread(() -> {
            while (alive) {
                pollRequested = false;
                if (!backgrounded) poll();
                long waitMs = backgrounded ? 60_000L : ((left < 0 || right < 0) ? 4_000L : 15_000L);
                synchronized (wakeLock) {
                    if (alive && !pollRequested) {
                        try { wakeLock.wait(waitMs); } catch (InterruptedException e) { return; }
                    }
                }
            }
        }, "v44-controllers");
        th.setDaemon(true);
        th.start();
    }

    void release() {
        alive = false;
        try { ctx.unregisterReceiver(btReceiver); } catch (Throwable ignored) { }
        synchronized (wakeLock) { wakeLock.notifyAll(); }
    }

    /** Updated natively by OpenXR XR_EXT_interaction_profile_battery_state_display when supported by the runtime. */
    void setOpenXrBattery(int l, int r) {
        if (l == openXrLeft && r == openXrRight) return;
        openXrLeft = l;
        openXrRight = r;
        pollNow();
    }

    /** Pauses heavy sysfs/Bluetooth polling while the user is inside a VR game so CPU/battery stay free. */
    void setBackground(boolean bg) {
        if (backgrounded == bg) return;
        backgrounded = bg;
        if (!bg) pollNow();
    }

    /** Trigger an immediate off-thread refresh (e.g. onResume or opening Quick Settings). */
    void pollNow() {
        synchronized (wakeLock) {
            pollRequested = true;
            wakeLock.notifyAll();
        }
    }

    static boolean hasBluetoothConnect(Context c) {
        if (Build.VERSION.SDK_INT < 31) return true;
        return c.checkSelfPermission(Manifest.permission.BLUETOOTH_CONNECT) == PackageManager.PERMISSION_GRANTED;
    }

    private void poll() {
        int[] lr = {openXrLeft, openXrRight};
        if (lr[0] < 0 || lr[1] < 0) pollSysfsPowerSupply(lr);
        if (lr[0] < 0 || lr[1] < 0) pollInputDevices(lr);
        if (lr[0] < 0 || lr[1] < 0) pollBluetoothControllers(lr);
        if (lr[0] < 0 || lr[1] < 0) pollOculusOsControllers(lr);
        if ((lr[0] < 0 || lr[1] < 0)
                && ctx.checkSelfPermission("android.permission.DUMP") == PackageManager.PERMISSION_GRANTED) {
            pollOvrRemoteService(lr);
        }
        int l = lr[0], r = lr[1];
        if (l != left || r != right) {
            left = l;
            right = r;
            onChanged.run();
        }
    }

    private static int sideOfName(String raw) {
        if (raw == null || raw.isEmpty()) return -1;
        String lo = raw.toLowerCase(Locale.ROOT).trim();
        if (lo.contains("left") || lo.contains("secondary") || lo.endsWith(" l") || lo.endsWith("_l")
                || lo.endsWith("-l") || lo.contains("(l)") || lo.contains("_l_")) return 0;
        if (lo.contains("right") || lo.contains("primary") || lo.endsWith(" r") || lo.endsWith("_r")
                || lo.endsWith("-r") || lo.contains("(r)") || lo.contains("_r_")) return 1;
        return -1;
    }

    private static boolean looksLikeControllerName(String raw) {
        if (raw == null || raw.isEmpty()) return false;
        String lo = raw.toLowerCase(Locale.ROOT);
        return lo.contains("touch") || lo.contains("oculus") || lo.contains("meta") || lo.contains("quest")
                || lo.contains("controller") || lo.contains("starlet") || lo.contains("eureka")
                || lo.contains("hollywood") || lo.contains("monterey");
    }

    private static String readSmallFile(File f) {
        if (!f.isFile() || !f.canRead()) return "";
        try (BufferedReader br = new BufferedReader(new FileReader(f))) {
            StringBuilder sb = new StringBuilder();
            String s;
            int lines = 0;
            while ((s = br.readLine()) != null && lines++ < 16) {
                if (sb.length() > 0) sb.append(' ');
                sb.append(s.trim());
            }
            return sb.toString();
        } catch (Throwable ignored) {
            return "";
        }
    }

    /** Source 1: Linux sysfs /sys/class/power_supply/* peripheral battery nodes (zero permissions). */
    private static void pollSysfsPowerSupply(int[] lr) {
        try {
            File[] nodes = new File("/sys/class/power_supply").listFiles();
            if (nodes == null) return;
            for (File dir : nodes) {
                if (!dir.isDirectory()) continue;
                String dname = dir.getName().toLowerCase(Locale.ROOT);
                // Skip main headset battery / charger nodes
                if (dname.equals("battery") || dname.equals("bms") || dname.equals("usb") || dname.equals("dc") || dname.equals("wireless")) {
                    continue;
                }
                String capStr = readSmallFile(new File(dir, "capacity"));
                if (capStr.isEmpty()) continue;
                int pct;
                try { pct = Integer.parseInt(capStr.trim()); } catch (Exception ignored) { continue; }
                if (pct < 0 || pct > 100) continue;
                String meta = (dname + " " + readSmallFile(new File(dir, "model_name"))
                        + " " + readSmallFile(new File(dir, "scope"))
                        + " " + readSmallFile(new File(dir, "uevent"))).toLowerCase(Locale.ROOT);
                if (!meta.contains("device") && !meta.contains("hid") && !looksLikeControllerName(meta)) continue;
                int side = sideOfName(meta);
                if (side >= 0 && lr[side] < 0) lr[side] = pct;
            }
        } catch (Throwable ignored) { }
    }

    /** Source 2: Android 12+ InputDevice.getBatteryState() (API 31+, zero permissions). */
    private static void pollInputDevices(int[] lr) {
        if (Build.VERSION.SDK_INT < 31) return;
        try {
            for (int id : InputDevice.getDeviceIds()) {
                InputDevice dev = InputDevice.getDevice(id);
                if (dev == null) continue;
                String name = dev.getName() == null ? "" : dev.getName();
                boolean isOculusVid = dev.getVendorId() == 0x2833;
                if (!isOculusVid && !looksLikeControllerName(name)) continue;
                android.hardware.BatteryState bs = dev.getBatteryState();
                if (bs == null || !bs.isPresent()) continue;
                float cap = bs.getCapacity();
                if (cap < 0f || Float.isNaN(cap)) continue;
                int pct = Math.max(0, Math.min(100, Math.round(cap * 100f)));
                int side = sideOfName(name);
                if (side >= 0 && lr[side] < 0) lr[side] = pct;
            }
        } catch (Throwable ignored) { }
    }

    /** Source 3: Paired BLE Touch Plus / Touch Pro controllers via BluetoothDevice.getBatteryLevel() & BLE GATT Battery Service. */
    private void pollBluetoothControllers(int[] lr) {
        if (!hasBluetoothConnect(ctx)) return;
        try {
            BluetoothAdapter ba = BluetoothAdapter.getDefaultAdapter();
            if (ba == null || !ba.isEnabled()) return;
            Set<BluetoothDevice> bonded = ba.getBondedDevices();
            if (bonded == null) return;
            Method getBat = null;
            try { getBat = BluetoothDevice.class.getMethod("getBatteryLevel"); } catch (Throwable ignored) { }
            for (BluetoothDevice d : bonded) {
                String nm = d.getName();
                if (!looksLikeControllerName(nm)) continue;
                int side = sideOfName(nm);
                if (side < 0 || lr[side] >= 0) continue;
                String addr = d.getAddress();
                int pct = -1;
                if (addr != null) {
                    Integer cached = btLevels.get(addr);
                    if (cached != null) pct = cached;
                }
                if (pct < 0 && getBat != null) {
                    try {
                        Object res = getBat.invoke(d);
                        if (res instanceof Integer) pct = (Integer) res;
                    } catch (Throwable ignored) { }
                }
                if (pct >= 0 && pct <= 100) {
                    lr[side] = pct;
                } else if (addr != null) {
                    long now = System.currentTimeMillis();
                    Long last = lastGattProbeAt.get(addr);
                    if (last == null || now - last > 30_000L) {
                        lastGattProbeAt.put(addr, now);
                        probeBleBatteryService(d, addr);
                    }
                }
            }
        } catch (Throwable ignored) { }
    }

    private void probeBleBatteryService(BluetoothDevice dev, final String addr) {
        try {
            dev.connectGatt(ctx, false, new BluetoothGattCallback() {
                @Override public void onConnectionStateChange(BluetoothGatt gatt, int status, int newState) {
                    if (newState == BluetoothProfile.STATE_CONNECTED && status == BluetoothGatt.GATT_SUCCESS) {
                        try { gatt.discoverServices(); } catch (Throwable e) { try { gatt.close(); } catch (Throwable ignored) { } }
                    } else if (newState == BluetoothProfile.STATE_DISCONNECTED || status != BluetoothGatt.GATT_SUCCESS) {
                        try { gatt.close(); } catch (Throwable ignored) { }
                    }
                }

                @Override public void onServicesDiscovered(BluetoothGatt gatt, int status) {
                    boolean reading = false;
                    if (status == BluetoothGatt.GATT_SUCCESS) {
                        BluetoothGattService svc = gatt.getService(UUID_BATTERY_SERVICE);
                        if (svc != null) {
                            BluetoothGattCharacteristic ch = svc.getCharacteristic(UUID_BATTERY_LEVEL);
                            if (ch != null) {
                                try { reading = gatt.readCharacteristic(ch); } catch (Throwable ignored) { }
                            }
                        }
                    }
                    if (!reading) {
                        try { gatt.disconnect(); gatt.close(); } catch (Throwable ignored) { }
                    }
                }

                @Override public void onCharacteristicRead(BluetoothGatt gatt, BluetoothGattCharacteristic ch, int status) {
                    if (status == BluetoothGatt.GATT_SUCCESS && ch != null && UUID_BATTERY_LEVEL.equals(ch.getUuid())) {
                        Integer val = ch.getIntValue(BluetoothGattCharacteristic.FORMAT_UINT8, 0);
                        if (val != null && val >= 0 && val <= 100) {
                            btLevels.put(addr, val);
                            pollNow();
                        }
                    }
                    try { gatt.disconnect(); gatt.close(); } catch (Throwable ignored) { }
                }
            }, BluetoothDevice.TRANSPORT_LE);
        } catch (Throwable ignored) { }
    }

    /** Source 4: Quest OS platform reflection (com.oculus.os.Controllers via com.oculus.os.platform). */
    private static Boolean hasOculusPlatform = null;
    private static void pollOculusOsControllers(int[] lr) {
        if (hasOculusPlatform == Boolean.FALSE) return;
        try {
            Class<?> cls;
            try {
                cls = Class.forName("com.oculus.os.Controllers");
            } catch (Throwable cnf) {
                File f1 = new File("/system_ext/framework/com.oculus.os.platform.jar");
                File f2 = new File("/system/framework/com.oculus.os.platform.jar");
                if (!f1.exists() && !f2.exists()) {
                    hasOculusPlatform = Boolean.FALSE;
                    return;
                }
                ClassLoader cl = new dalvik.system.PathClassLoader(
                        "/system_ext/framework/com.oculus.os.platform.jar:/system/framework/com.oculus.os.platform.jar",
                        ClassLoader.getSystemClassLoader());
                cls = Class.forName("com.oculus.os.Controllers", true, cl);
            }
            hasOculusPlatform = Boolean.TRUE;
            Object inst = cls.getDeclaredConstructor().newInstance();
            Method getBat = null;
            try { getBat = cls.getMethod("getBatteryLevel", int.class); } catch (Throwable ignored) { }
            int[] types = {0, 1};
            try {
                Method getTypes = cls.getMethod("getDeviceTypes");
                Object arr = getTypes.invoke(inst);
                if (arr instanceof int[] && ((int[]) arr).length > 0) types = (int[]) arr;
            } catch (Throwable ignored) { }
            if (getBat != null) {
                for (int dt : types) {
                    int side = (dt == 1) ? 0 : (dt == 0 ? 1 : -1); // 0 = Primary (Right), 1 = Secondary (Left)
                    if (side < 0 || lr[side] >= 0) continue;
                    try {
                        Object rv = getBat.invoke(inst, dt);
                        if (rv instanceof Integer && (Integer) rv >= 0 && (Integer) rv <= 100) lr[side] = (Integer) rv;
                    } catch (Throwable ignored) { }
                }
            }
            if (lr[0] < 0 || lr[1] < 0) {
                try {
                    Method getStatus = cls.getMethod("getPairedDeviceStatus", int.class);
                    for (int dt : types) {
                        int side = (dt == 1) ? 0 : (dt == 0 ? 1 : -1);
                        if (side < 0 || lr[side] >= 0) continue;
                        Object st = getStatus.invoke(inst, dt);
                        if (st != null) {
                            try {
                                Field bf = st.getClass().getField("batteryLevel");
                                Object v = bf.get(st);
                                if (v instanceof Integer && (Integer) v >= 0 && (Integer) v <= 100) lr[side] = (Integer) v;
                            } catch (Throwable ignored) { }
                        }
                    }
                } catch (Throwable ignored) { }
            }
        } catch (Throwable ignored) { }
    }

    /** Source 5: Opportunistic OVRRemoteService reader (only invoked if DUMP already happens to be granted). */
    private static void pollOvrRemoteService(int[] lr) {
        try {
            Process p = new ProcessBuilder("dumpsys", "OVRRemoteService").redirectErrorStream(true).start();
            try (BufferedReader in = new BufferedReader(new InputStreamReader(p.getInputStream()))) {
                String line;
                int curSide = -1; // 0 = left, 1 = right
                while ((line = in.readLine()) != null) {
                    if (line.contains("== no device") || line.contains("Paired device:")) {
                        curSide = -1;
                    }
                    Matcher mt = P_TYPE.matcher(line);
                    if (mt.find()) {
                        String t = mt.group(1).toLowerCase(Locale.ROOT);
                        if (t.startsWith("left") || t.equals("secondary")) curSide = 0;
                        else if (t.startsWith("right") || t.equals("primary")) curSide = 1;
                    }
                    if (curSide >= 0 && lr[curSide] < 0) {
                        int v = extractBat(line);
                        if (v >= 0 && v <= 100) lr[curSide] = v;
                    }
                }
            }
            p.waitFor();
        } catch (Throwable ignored) { }
    }

    private static int extractBat(String line) {
        Matcher m = P_BAT_PCT.matcher(line);
        if (m.find()) {
            try { return Integer.parseInt(m.group(1)); } catch (Exception ignored) { }
        }
        Matcher m2 = P_BAT_EQ.matcher(line);
        if (m2.find()) {
            try { return Integer.parseInt(m2.group(1)); } catch (Exception ignored) { }
        }
        return -1;
    }
}
