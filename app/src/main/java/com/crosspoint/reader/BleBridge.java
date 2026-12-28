package com.crosspoint.reader;

import android.bluetooth.BluetoothAdapter;
import android.bluetooth.BluetoothDevice;
import android.bluetooth.BluetoothGatt;
import android.bluetooth.BluetoothGattCallback;
import android.bluetooth.BluetoothGattCharacteristic;
import android.bluetooth.BluetoothGattDescriptor;
import android.bluetooth.BluetoothGattService;
import android.bluetooth.BluetoothManager;
import android.bluetooth.BluetoothProfile;
import android.bluetooth.le.BluetoothLeScanner;
import android.bluetooth.le.ScanCallback;
import android.bluetooth.le.ScanResult;
import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.os.Build;
import android.os.Handler;
import android.os.Looper;
import android.util.Log;

import java.util.ArrayList;
import java.util.HashMap;
import java.util.List;
import java.util.Map;
import java.util.UUID;
import java.util.concurrent.ConcurrentLinkedQueue;

/**
 * Android BLE HID-over-GATT (HOGP) client for the firmware's BLE page turner
 * (native/src/ble_radio_android.cpp implements bleturner::port over this).
 *
 * Central role over BluetoothGatt: LE scan, connect, discover the HID service
 * (0x1812), enable notifications on its Report / Boot-keyboard characteristics
 * and the Report Map (0x2A4B) tells which usage page each report id belongs to
 * (0x07 keyboard, 0x0C consumer). Incoming report frames are queued for the
 * native port, which decodes them into key presses and raw button edges.
 *
 * Debug builds also accept an injected report frame so the page-turn path can
 * be exercised without a physical remote:
 *   adb shell am broadcast -a com.crosspoint.reader.BLE_REPORT --ei id 1 --ei page 1 --es hex "0000120000000000"
 *   adb shell am broadcast -a com.crosspoint.reader.BLE_CONNECTED --ez connected true --es addr AA:BB:CC:DD:EE:FF --es name "Test Remote"
 */
public class BleBridge {
    private static final String TAG = "CrossPointBle";
    private static final UUID HID_SERVICE = uuid16(0x1812);
    private static final UUID CHAR_REPORT = uuid16(0x2A4D);
    private static final UUID CHAR_REPORT_MAP = uuid16(0x2A4B);
    private static final UUID CHAR_BOOT_KB_IN = uuid16(0x2A22);
    private static final UUID CHAR_PROTOCOL_MODE = uuid16(0x2A4E);
    private static final UUID DESC_CCCD = uuid16(0x2902);
    private static final UUID DESC_REPORT_REF = uuid16(0x2908);
    private static final int PAGE_KEYBOARD = 1;
    private static final int PAGE_CONSUMER = 2;

    private static Context appCtx;
    private static BluetoothAdapter adapter;
    private static BluetoothManager btManager;
    private static BluetoothLeScanner scanner;
    private static final Handler main = new Handler(Looper.getMainLooper());
    private static volatile boolean running;
    private static volatile boolean scanning;
    private static volatile boolean connecting;
    private static volatile boolean connected;
    private static volatile String connectedAddr = "";
    private static volatile String connectedName = "";
    private static volatile String targetAddr = "";
    private static volatile String lastFailure = "";
    private static BluetoothGatt gatt;

    private static final Map<String, String> foundAddrs = new HashMap<>();  // addr -> name (insertion ordered via list)
    private static final List<String> foundOrder = new ArrayList<>();
    private static final Map<UUID, Integer> reportIdByChar = new HashMap<>();
    private static final Map<Integer, Integer> pageByReportId = new HashMap<>();

    // Each queue element: [reportId, page, len, b0, b1, ...]
    private static final ConcurrentLinkedQueue<byte[]> reports = new ConcurrentLinkedQueue<>();

    private BleBridge() {}

    private static UUID uuid16(int v) {
        return UUID.fromString(String.format("%08x-0000-1000-8000-00805f9b34fb", v));
    }

    static void init(Context ctx) {
        try {
            appCtx = ctx.getApplicationContext();
            btManager = (BluetoothManager) appCtx.getSystemService(Context.BLUETOOTH_SERVICE);
            adapter = btManager != null ? btManager.getAdapter() : null;
            Log.i(TAG, "bluetooth adapter: " + (adapter != null ? "present" : "none")
                    + (adapter != null ? " enabled=" + adapter.isEnabled() : ""));
            if ((appCtx.getApplicationInfo().flags & android.content.pm.ApplicationInfo.FLAG_DEBUGGABLE) != 0) {
                IntentFilter f = new IntentFilter();
                f.addAction("com.crosspoint.reader.BLE_REPORT");
                f.addAction("com.crosspoint.reader.BLE_CONNECTED");
                f.addAction("com.crosspoint.reader.BLE_HID_HOST");
                appCtx.registerReceiver(new android.content.BroadcastReceiver() {
                    @Override public void onReceive(Context context, Intent intent) {
                        if ("com.crosspoint.reader.BLE_CONNECTED".equals(intent.getAction())) {
                            boolean on = intent.getBooleanExtra("connected", false);
                            if (on) {
                                targetAddr = intent.getStringExtra("addr") != null ? intent.getStringExtra("addr") : "AA:BB:CC:DD:EE:FF";
                                connectedAddr = targetAddr;
                                connectedName = intent.getStringExtra("name") != null ? intent.getStringExtra("name") : "Test Remote";
                                connected = true;
                                connecting = false;
                                running = true;
                                Log.i(TAG, "debug: simulated link to " + connectedAddr + " (" + connectedName + ")");
                            } else {
                                connected = false;
                                connectedAddr = "";
                                connectedName = "";
                                Log.i(TAG, "debug: simulated link down");
                            }
                        } else if ("com.crosspoint.reader.BLE_HID_HOST".equals(intent.getAction())) {
                            // Debug only: pretend Android's HID host has a bonded remote
                            // linked (the real link cannot be exercised without hardware).
                            debugHidHost = intent.getBooleanExtra("linked", false);
                            if (debugHidHost) {
                                targetAddr = intent.getStringExtra("addr") != null ? intent.getStringExtra("addr") : "AA:BB:CC:DD:EE:FF";
                                connectedName = intent.getStringExtra("name") != null ? intent.getStringExtra("name") : "Bonded Remote";
                            } else {
                                connectedName = "";
                            }
                            Log.i(TAG, "debug: HID host link simulated=" + debugHidHost);
                        } else {
                            int id = intent.getIntExtra("id", 1);
                            int page = intent.getIntExtra("page", PAGE_KEYBOARD);
                            String hex = intent.getStringExtra("hex");
                            if (hex == null) return;
                            byte[] vals = hexToBytes(hex.replace(" ", ""));
                            pageByReportId.put(id, page);
                            enqueue(id, page, vals);
                            Log.i(TAG, "debug: injected report id=" + id + " page=" + page + " bytes=" + vals.length);
                        }
                    }
                }, f, Context.RECEIVER_EXPORTED);
            }
        } catch (Throwable t) {
            Log.w(TAG, "init failed", t);
        }
    }

    private static byte[] hexToBytes(String s) {
        if ((s.length() & 1) != 0) s = "0" + s;
        byte[] out = new byte[s.length() / 2];
        for (int i = 0; i < out.length; i++) {
            out[i] = (byte) Integer.parseInt(s.substring(i * 2, i * 2 + 2), 16);
        }
        return out;
    }

    static boolean available() {
        return adapter != null;
    }

    /** Radio on: connect the chosen remote (or listen for the bonded reconnect). */
    static boolean begin() {
        if (adapter == null) {
            lastFailure = "no Bluetooth adapter";
            return false;
        }
        if (!adapter.isEnabled()) {
            lastFailure = "Bluetooth is off";
            Log.w(TAG, "begin: Bluetooth is off");
            return false;
        }
        running = true;
        lastFailure = "";
        if (!targetAddr.isEmpty() && !hidHostLinked()) {
            if (gattNotificationsBlocked) {
                // Android's HID host carries the keys once the remote is bonded.
                ensureBond(targetAddr);
            } else if (!connected && !connecting) {
                main.post(() -> connectNow(targetAddr));
            }
        }
        return true;
    }

    static void end() {
        running = false;
        main.post(BleBridge::closeGatt);
    }

    static boolean isRunning() {
        return running;
    }

    static boolean isScanning() {
        return scanning;
    }

    static boolean isConnected() {
        return connected || hidHostLinked();
    }

    static boolean isConnecting() {
        return connecting;
    }

    static String linkedAddr() {
        return connectedAddr;
    }

    static String linkedName() {
        return connectedName;
    }

    static String takeFailure() {
        String f = lastFailure;
        lastFailure = "";
        return f;
    }

    // ---- scanning ------------------------------------------------------------

    static void startScan(int durationMs) {
        if (adapter == null || !adapter.isEnabled()) {
            lastFailure = "Bluetooth is off";
            return;
        }
        final BluetoothLeScanner le = adapter.getBluetoothLeScanner();
        if (le == null) {
            lastFailure = "scanner unavailable";
            return;
        }
        synchronized (foundAddrs) {
            foundAddrs.clear();
            foundOrder.clear();
        }
        scanning = true;
        main.post(() -> {
            try {
                le.startScan(scanCallback);
                Log.i(TAG, "LE scan started");
            } catch (Throwable t) {
                scanning = false;
                lastFailure = "scan failed: " + t;
                Log.w(TAG, "startScan failed", t);
            }
        });
        main.postDelayed(() -> stopScan(), Math.max(1000, durationMs));
    }

    static void stopScan() {
        if (!scanning || adapter == null) return;
        scanning = false;
        main.post(() -> {
            try {
                BluetoothLeScanner le = adapter.getBluetoothLeScanner();
                if (le != null) le.stopScan(scanCallback);
                Log.i(TAG, "LE scan stopped");
            } catch (Throwable t) {
                Log.w(TAG, "stopScan failed", t);
            }
        });
    }

    private static final ScanCallback scanCallback = new ScanCallback() {
        @Override public void onScanResult(int callbackType, ScanResult result) {
            BluetoothDevice d = result.getDevice();
            if (d == null || d.getAddress() == null) return;
            String name = null;
            try {
                name = result.getScanRecord() != null ? result.getScanRecord().getDeviceName() : null;
                if (name == null) name = d.getName();
            } catch (Throwable ignored) {
            }
            if (name == null || name.isEmpty()) return;
            synchronized (foundAddrs) {
                if (!foundAddrs.containsKey(d.getAddress())) foundOrder.add(d.getAddress());
                foundAddrs.put(d.getAddress(), name);
            }
        }

        @Override public void onScanFailed(int errorCode) {
            scanning = false;
            lastFailure = "scan failed (" + errorCode + ")";
            Log.w(TAG, "scan failed: " + errorCode);
        }
    };

    static int foundCount() {
        synchronized (foundAddrs) {
            return foundOrder.size();
        }
    }

    static String foundAddr(int index) {
        synchronized (foundAddrs) {
            return index >= 0 && index < foundOrder.size() ? foundOrder.get(index) : "";
        }
    }

    static String foundName(int index) {
        synchronized (foundAddrs) {
            String a = foundAddr(index);
            return a.isEmpty() ? "" : foundAddrs.getOrDefault(a, "");
        }
    }

    // ---- bonds ---------------------------------------------------------------

    static int bondCount() {
        if (adapter == null) return 0;
        try {
            return adapter.getBondedDevices() != null ? adapter.getBondedDevices().size() : 0;
        } catch (Throwable t) {
            return 0;
        }
    }

    private static BluetoothDevice bondAt(int index) {
        if (adapter == null) return null;
        try {
            java.util.Set<BluetoothDevice> s = adapter.getBondedDevices();
            if (s == null) return null;
            int i = 0;
            for (BluetoothDevice d : s) {
                if (i++ == index) return d;
            }
            return s.isEmpty() ? null : s.iterator().next();
        } catch (Throwable t) {
            return null;
        }
    }

    static String bondAddr(int index) {
        BluetoothDevice d = bondAt(index);
        return d != null ? d.getAddress() : "";
    }

    static String bondName(int index) {
        BluetoothDevice d = bondAt(index);
        if (d == null) return "";
        try {
            return d.getName() != null ? d.getName() : "";
        } catch (Throwable t) {
            return "";
        }
    }

    /** Start the LE scan / reconnect for a remote; the address is remembered. */
    static boolean armReconnect(String addr) {
        if (addr == null || addr.isEmpty()) return false;
        targetAddr = addr;
        ensureBond(addr);
        return true;
    }

    static boolean connect(String addr) {
        if (adapter == null || addr == null || addr.isEmpty()) return false;
        targetAddr = addr;
        // A bonded remote is driven by Android's HID host (the only way to get its
        // keys on Android 13+); bonding shows the system pairing dialog once.
        if (!hidHostLinked()) ensureBond(addr);
        if (connected && addr.equalsIgnoreCase(connectedAddr)) return true;
        if (gattNotificationsBlocked) {
            Log.i(TAG, "GATT report path blocked on this OS; using the HID host for " + addr);
            return true;
        }
        main.post(() -> connectNow(addr));
        return true;
    }

    static void disconnect() {
        main.post(BleBridge::closeGatt);
    }

    private static void closeGatt() {
        try {
            if (gatt != null) {
                gatt.disconnect();
                gatt.close();
            }
        } catch (Throwable ignored) {
        }
        gatt = null;
        connected = false;
        connecting = false;
        connectedAddr = "";
        connectedName = "";
        reportIdByChar.clear();
        pageByReportId.clear();
    }

    static void forget(String addr) {
        // "forget" only drops our target; system bonding is managed by Android's Bluetooth settings.
        if (addr != null && addr.equalsIgnoreCase(targetAddr)) targetAddr = "";
        if (addr != null && addr.equalsIgnoreCase(connectedAddr)) closeGatt();
    }

    private static int connectAttempts = 0;

    private static void connectNow(String addr) {
        connectNow(addr, false);
    }

    /**
     * Direct connect first (fast, the common case for BLE remotes); if the stack
     * reports GATT 133/34 (common against Windows/soft peripherals and some
     * remotes that only wake on a connect request) retry with autoConnect=true,
     * which lets the controller wait for the advertisement.
     */
    private static void connectNow(String addr, boolean autoConnect) {
        if (adapter == null || !adapter.isEnabled()) {
            lastFailure = "Bluetooth is off";
            return;
        }
        try {
            BluetoothDevice d = adapter.getRemoteDevice(addr);
            if (!autoConnect) {
                closeGatt();
                connectAttempts = 0;
            } else {
                try {
                    if (gatt != null) { gatt.disconnect(); gatt.close(); }
                } catch (Throwable ignored) {
                }
                gatt = null;
            }
            targetAddr = addr;
            connecting = true;
            lastFailure = "";
            Log.i(TAG, "connecting to " + addr + (autoConnect ? " (autoConnect)" : " (direct)"));
            gatt = d.connectGatt(appCtx, autoConnect, gattCallback, BluetoothDevice.TRANSPORT_LE);
            if (gatt == null) {
                connecting = false;
                lastFailure = "connectGatt failed";
            }
        } catch (Throwable t) {
            connecting = false;
            lastFailure = "connect failed: " + t;
            Log.w(TAG, "connectNow failed", t);
        }
    }

    // ---- HOGP client -----------------------------------------------------------

    private static final BluetoothGattCallback gattCallback = new BluetoothGattCallback() {
        @Override public void onConnectionStateChange(BluetoothGatt g, int status, int newState) {
            Log.i(TAG, "GATT connection state " + newState + " (status " + status + ")");
            if (newState == BluetoothProfile.STATE_CONNECTED) {
                connecting = false;
                connectAttempts = 0;
                connected = true;
                connectedAddr = targetAddr;
                try {
                    connectedName = g.getDevice().getName() != null ? g.getDevice().getName() : "";
                } catch (Throwable ignored) {
                }
                boolean started = false;
                try {
                    started = g.discoverServices();
                } catch (Throwable t) {
                    Log.w(TAG, "discoverServices threw", t);
                }
                Log.i(TAG, "discoverServices -> " + started);
            } else if (newState == BluetoothProfile.STATE_DISCONNECTED) {
                boolean wasConnecting = connecting;
                connected = false;
                if (wasConnecting && gattNotificationsBlocked && hidHostLinked()) {
                    // The system HID host owns the bonded remote: this GATT link
                    // coming down is expected, not a failure.
                    connecting = false;
                    lastFailure = "";
                    return;
                }
                connectedAddr = "";
                connectedName = "";
                if (wasConnecting && (status == 133 || status == 34) && connectAttempts == 0 && !targetAddr.isEmpty()) {
                    // Direct connect refused (GATT 133 / LMP timeout): retry in auto-connect mode.
                    connectAttempts++;
                    connecting = false;
                    final String addr = targetAddr;
                    Log.i(TAG, "direct connect failed (" + status + "), retrying with autoConnect");
                    main.postDelayed(() -> connectNow(addr, true), 800);
                    return;
                }
                connecting = false;
                if (status != 0 || wasConnecting) lastFailure = "connection lost (" + status + ")";
            }
        }

        @Override public void onServicesDiscovered(BluetoothGatt g, int status) {
            Log.i(TAG, "onServicesDiscovered status=" + status + " services=" + g.getServices().size());
            if (status != 0) {
                lastFailure = "services discovery failed (" + status + ")";
                return;
            }
            BluetoothGattService hid = g.getService(HID_SERVICE);
            if (hid == null) {
                lastFailure = "no HID service on this device";
                Log.w(TAG, "no HID service");
                return;
            }
            BluetoothGattCharacteristic reportMap = null;
            BluetoothGattCharacteristic protocolMode = null;
            for (BluetoothGattCharacteristic c : hid.getCharacteristics()) {
                UUID u = c.getUuid();
                if (u.equals(CHAR_REPORT_MAP)) {
                    reportMap = c;
                } else if (u.equals(CHAR_PROTOCOL_MODE)) {
                    protocolMode = c;
                } else if (u.equals(CHAR_REPORT)) {
                    int reportId = 0;
                    boolean input = true;
                    for (BluetoothGattDescriptor desc : c.getDescriptors()) {
                        if (desc.getUuid().equals(DESC_REPORT_REF) && desc.getValue() != null && desc.getValue().length >= 2) {
                            reportId = desc.getValue()[0] & 0xFF;
                            input = desc.getValue()[1] == 1;
                        }
                    }
                    if (input) {
                        reportIdByChar.put(u, reportId);
                        enableNotifications(g, c);
                    }
                } else if (u.equals(CHAR_BOOT_KB_IN)) {
                    reportIdByChar.put(u, 0);
                    pageByReportId.put(0, PAGE_KEYBOARD);
                    enableNotifications(g, c);
                }
            }
            if (reportMap != null) g.readCharacteristic(reportMap);
            if (protocolMode != null) {
                // 0 = boot protocol (simple keyboard reports), 1 = report protocol (full HID, consumer keys).
                protocolMode.setValue(new byte[]{0x01});
                g.writeCharacteristic(protocolMode);
            }
            Log.i(TAG, "HID service found: " + hid.getCharacteristics().size() + " characteristics, reports=" + reportIdByChar.size());
        }

        @Override public void onDescriptorWrite(BluetoothGatt g, BluetoothGattDescriptor d, int status) {
            Log.i(TAG, "descriptor write " + d.getUuid() + " status=" + status);
        }

        @Override public void onCharacteristicRead(BluetoothGatt g, BluetoothGattCharacteristic c, int status) {
            if (!c.getUuid().equals(CHAR_REPORT_MAP) || status != 0 || c.getValue() == null) return;
            parseReportMap(c.getValue());
        }

        @Override public void onCharacteristicChanged(BluetoothGatt g, BluetoothGattCharacteristic c) {
            byte[] v = c.getValue();
            if (v == null) return;
            Integer id = reportIdByChar.get(c.getUuid());
            int reportId = id != null ? id : 0;
            int page = pageByReportId.getOrDefault(reportId, PAGE_KEYBOARD);
            enqueue(reportId, page, v);
        }
    };

    /**
     * Android 13+ refuses notification registration on HID-service characteristics
     * for third-party apps ("Need BLUETOOTH PRIVILEGED permission", a documented
     * platform restriction against HID sniffing). When that happens the remote is
     * instead used through Android's own HID host (the remote is bonded and the
     * system delivers its keys as normal key events, see onKeyEvent/hidHostLinked).
     */
    private static volatile boolean gattNotificationsBlocked = false;

    private static void enableNotifications(BluetoothGatt g, BluetoothGattCharacteristic c) {
        try {
            g.setCharacteristicNotification(c, true);
        } catch (SecurityException se) {
            if (!gattNotificationsBlocked) {
                gattNotificationsBlocked = true;
                Log.i(TAG, "HID notifications blocked by the OS (" + se.getMessage()
                        + "); falling back to Android's HID host key events after bonding");
            }
            return;
        } catch (Throwable t) {
            Log.w(TAG, "setCharacteristicNotification failed", t);
            return;
        }
        BluetoothGattDescriptor cccd = c.getDescriptor(DESC_CCCD);
        if (cccd == null) return;
        cccd.setValue(BluetoothGattDescriptor.ENABLE_NOTIFICATION_VALUE);
        g.writeDescriptor(cccd);
    }

    // ---- Android HID host path (bonded remote, keys arrive as KeyEvents) -------

    private static final int PROFILE_HID_HOST = 19;  // BluetoothProfile.HID_HOST
    // Debug builds only: pretend the HID host link is up (set by BleBridge BLE_HID_HOST broadcast).
    private static volatile boolean debugHidHost = false;
    private static long lastHidCheckMs = 0;
    private static boolean lastHidLinked = false;

    /** True when Android's own HID host has the target remote connected (bonded remote). */
    private static boolean hidHostLinked() {
        final String addr = targetAddr;
        if (adapter == null || addr == null || addr.isEmpty()) return false;
        if (debugHidHost) {
            connectedAddr = addr;
            return true;  // debug simulation: bonded remote present in the system HID host
        }
        final long now = System.currentTimeMillis();
        if (now - lastHidCheckMs < 1000 && (lastHidLinked || connected)) return lastHidLinked;
        lastHidCheckMs = now;
        boolean linked = false;
        try {
            java.util.List<BluetoothDevice> devs = btManager != null ? btManager.getConnectedDevices(PROFILE_HID_HOST) : null;
            if (devs != null) {
                for (BluetoothDevice d : devs) {
                    if (d != null && addr.equalsIgnoreCase(d.getAddress())) {
                        linked = true;
                        connectedAddr = d.getAddress();
                        try {
                            connectedName = d.getName() != null ? d.getName() : connectedName;
                        } catch (Throwable ignored) {
                        }
                        break;
                    }
                }
            }
        } catch (Throwable t) {
            // HID host profile not present on some ROMs
        }
        lastHidLinked = linked;
        return linked;
    }

    /** Bond the device so Android's HID host can attach it (shows the system pairing dialog). */
    private static void ensureBond(String addr) {
        if (adapter == null || addr == null || addr.isEmpty()) return;
        try {
            BluetoothDevice d = adapter.getRemoteDevice(addr);
            if (d.getBondState() == BluetoothDevice.BOND_NONE) {
                Log.i(TAG, "requesting bond with " + addr);
                d.createBond();
            }
        } catch (Throwable t) {
            Log.w(TAG, "createBond failed", t);
        }
    }

    /**
     * Minimal HID Report Map parser: tracks the global Usage Page (0x05), Report ID
     * (0x85) and the size (0x75) * count (0x95) of the first Input item (0x81) per
     * report id to learn its usage page (0x07 keyboard, 0x0C consumer) and length.
     */
    private static void parseReportMap(byte[] map) {
        int usagePage = 0;
        int curReportId = 0;
        int reportSize = 8;
        int reportCount = 0;
        int i = 0;
        while (i < map.length) {
            int prefix = map[i] & 0xFF;
            int size = prefix & 0x03;
            if (size == 3) size = 4;
            int tag = prefix & 0xFC;
            if (i + 1 + size > map.length) break;
            long val = 0;
            for (int k = 0; k < size; k++) val |= ((long) (map[i + 1 + k] & 0xFF)) << (8 * k);
            int next = i + 1 + size;
            if (prefix == 0x05) usagePage = (int) val;
            else if (prefix == 0x85) curReportId = (int) val;
            else if (prefix == 0x75) reportSize = (int) val;
            else if (prefix == 0x95) reportCount = (int) val;
            else if (prefix == 0x81) {  // Input
                int page = (usagePage == 0x0C) ? PAGE_CONSUMER : PAGE_KEYBOARD;
                pageByReportId.put(curReportId, page);
                Log.i(TAG, "report map: id=" + curReportId + " page=0x" + Integer.toHexString(usagePage)
                        + " bytes=" + ((reportSize * reportCount + 7) / 8));
            }
            i = next;
        }
    }

    private static void enqueue(int reportId, int page, byte[] values) {
        byte[] e = new byte[3 + values.length];
        e[0] = (byte) reportId;
        e[1] = (byte) page;
        e[2] = (byte) values.length;
        System.arraycopy(values, 0, e, 3, values.length);
        reports.add(e);
    }

    /** Next queued report frame or null. Called from native (firmware thread). */
    static byte[] pollReport() {
        if (!reports.isEmpty()) {
            byte[] e = reports.poll();
            Log.d(TAG, "report id=" + (e[0] & 0xFF) + " page=" + (e[1] & 0xFF) + " len=" + (e[2] & 0xFF));
            return e;
        }
        return null;
    }
}
