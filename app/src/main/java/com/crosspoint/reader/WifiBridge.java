package com.crosspoint.reader;

import android.Manifest;
import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.content.pm.PackageManager;
import android.net.ConnectivityManager;
import android.net.LinkAddress;
import android.net.LinkProperties;
import android.net.Network;
import android.net.NetworkCapabilities;
import android.net.NetworkRequest;
import android.net.TransportInfo;
import android.net.wifi.ScanResult;
import android.net.wifi.WifiInfo;
import android.net.wifi.WifiManager;
import android.net.wifi.WifiNetworkSpecifier;
import android.os.Build;
import android.os.PatternMatcher;
import android.util.Log;

import java.net.Inet4Address;
import java.net.InetAddress;
import java.util.ArrayList;
import java.util.Collections;
import java.util.List;

/**
 * Android side of the firmware's Wi-Fi HAL.
 *
 * The phone's real Wi-Fi state is tracked through ConnectivityManager (the
 * system default network callback, independent of any per-process binding) and
 * WifiManager. The firmware can either use the connection the phone already
 * has (the common case: its saved SSID is the current network) or ask to join
 * another one, which goes through the system's WifiNetworkSpecifier prompt.
 * Scan results come from WifiManager.
 */
final class WifiBridge {
    private static final String TAG = "CrossPointWifi";

    // wl_status_t values from the firmware's WiFi.h
    static final int WL_IDLE_STATUS = 0;
    static final int WL_CONNECTED = 3;
    static final int WL_NO_SSID_AVAIL = 1;
    static final int WL_CONNECT_FAILED = 4;
    static final int WL_DISCONNECTED = 6;

    // Scan states (see WiFi.h: WIFI_SCAN_RUNNING = -1, WIFI_SCAN_FAILED = -2).
    static final int SCAN_RUNNING = -1;
    static final int SCAN_FAILED = -2;

    private static Context appCtx;
    private static WifiManager wifiManager;
    private static ConnectivityManager connManager;

    // ---- the phone's own (system default) Wi-Fi connection
    private static volatile String sysSsid = "";
    private static volatile String sysBssid = "";
    private static volatile String sysIp = "";
    private static volatile int sysRssi = 0;
    private static volatile int sysFreq = 0;
    private static volatile boolean sysWifi = false;
    private static volatile String sysMac = "02:00:00:00:00:00";
    private static volatile String stableMac;

    // ---- a join the firmware requested (WifiNetworkSpecifier)
    private static volatile int state = WL_DISCONNECTED;
    private static volatile boolean requested = false;
    private static volatile String requestedSsid = "";
    private static ConnectivityManager.NetworkCallback requestCallback;
    private static Network requestedNetwork;
    private static volatile String requestedIp = "";
    private static volatile int requestedRssi = 0;
    private static volatile int requestedFreq = 0;

    private static volatile int scanState = SCAN_FAILED;
    private static volatile List<ScanResult> scanResults = new ArrayList<>();
    private static volatile boolean scanPendingAfterPermission = false;

    private static final int REQ_PERMISSIONS = 2002;

    // ---- mDNS: multicast lock (receiving queries needs it on Android)
    private static WifiManager.MulticastLock multicastLock;

    // ---- Local-only hotspot (used for the firmware's "Create Hotspot" AP mode)
    private static WifiManager.LocalOnlyHotspotReservation hotspot;
    private static volatile boolean hotspotDone = false;
    private static volatile boolean hotspotOk = false;
    private static volatile String hotspotSsid = "";
    private static volatile String hotspotPass = "";
    private static volatile String hotspotIp = "";
    private static volatile String hotspotError = "";

    private WifiBridge() {}

    /** Called from the native mDNS responder. */
    static void setMulticast(boolean on) {
        if (appCtx == null || wifiManager == null) return;
        try {
            if (on) {
                if (multicastLock == null) {
                    multicastLock = wifiManager.createMulticastLock("CrossPoint mDNS");
                    multicastLock.setReferenceCounted(false);
                }
                if (!multicastLock.isHeld()) multicastLock.acquire();
                Log.i(TAG, "multicast lock acquired");
            } else if (multicastLock != null && multicastLock.isHeld()) {
                multicastLock.release();
                Log.i(TAG, "multicast lock released");
            }
        } catch (Exception e) {
            Log.w(TAG, "multicast lock failed", e);
        }
    }

    // ------------------------------------------------------------ hotspot (AP mode)

    /**
     * Starts an Android local-only hotspot on the firmware's behalf
     * (WiFi.softAP). Android generates its own SSID/passphrase for this kind of
     * hotspot; the firmware's AP screen shows what was actually created.
     * Blocks (on the caller's native thread) until the hotspot is up or fails.
     */
    static boolean startHotspot() {
        if (appCtx == null || wifiManager == null) return false;
        stopHotspot();
        if (!hasLocationPermission() || !hasWifiPermission()) {
            requestPermissions();
            hotspotError = "permissions";
            return false;
        }
        hotspotDone = false;
        hotspotOk = false;
        hotspotSsid = "";
        hotspotPass = "";
        hotspotIp = "";
        hotspotError = "";
        final android.os.Handler handler = new android.os.Handler(android.os.Looper.getMainLooper());
        try {
            wifiManager.startLocalOnlyHotspot(new WifiManager.LocalOnlyHotspotCallback() {
                @Override public void onStarted(WifiManager.LocalOnlyHotspotReservation reservation) {
                    hotspot = reservation;
                    try {
                        android.net.wifi.SoftApConfiguration cfg = reservation.getSoftApConfiguration();
                        hotspotSsid = cfg.getSsid();
                        String pass = cfg.getPassphrase();
                        hotspotPass = pass == null ? "" : pass;
                        if (cfg.getSecurityType() == android.net.wifi.SoftApConfiguration.SECURITY_TYPE_OPEN) {
                            hotspotPass = "";
                        }
                    } catch (Throwable t) {
                        Log.w(TAG, "hotspot config unreadable", t);
                    }
                    hotspotIp = detectHotspotIp();
                    hotspotOk = true;
                    hotspotDone = true;
                    Log.i(TAG, "hotspot started ssid='" + hotspotSsid + "' ip=" + hotspotIp + " secured="
                            + !hotspotPass.isEmpty());
                }
                @Override public void onFailed(int reason) {
                    hotspotError = "failed:" + reason;
                    hotspotOk = false;
                    hotspotDone = true;
                    Log.w(TAG, "hotspot failed: " + reason);
                }
                @Override public void onStopped() {
                    Log.i(TAG, "hotspot stopped");
                    hotspot = null;
                    hotspotDone = true;
                }
            }, handler);
        } catch (Throwable e) {
            hotspotError = e.toString();
            Log.w(TAG, "startLocalOnlyHotspot failed: " + e);
            return false;
        }
        // The firmware's softAP() call is synchronous; wait up to 20 s for the callback.
        for (int i = 0; i < 200 && !hotspotDone; i++) {
            try {
                Thread.sleep(100);
            } catch (InterruptedException e) {
                break;
            }
        }
        if (!hotspotOk) Log.w(TAG, "hotspot not started: " + hotspotError);
        return hotspotOk;
    }

    static void stopHotspot() {
        if (hotspot != null) {
            try {
                hotspot.close();
            } catch (Exception e) {
                Log.w(TAG, "hotspot close failed", e);
            }
            hotspot = null;
        }
        hotspotOk = false;
        hotspotSsid = "";
        hotspotPass = "";
        hotspotIp = "";
    }

    static boolean hotspotActive() { return hotspot != null; }
    static String hotspotSsid() { return hotspotSsid; }
    static String hotspotPassphrase() { return hotspotPass; }
    static String hotspotAddress() { return hotspotIp; }

    /** Finds the hotspot interface's IPv4 (anything that is not the station Wi-Fi link). */
    private static String detectHotspotIp() {
        String fallback = "192.168.43.1";
        try {
            java.util.Enumeration<java.net.NetworkInterface> ifs = java.net.NetworkInterface.getNetworkInterfaces();
            while (ifs != null && ifs.hasMoreElements()) {
                java.net.NetworkInterface ni = ifs.nextElement();
                if (!ni.isUp() || ni.isLoopback()) continue;
                String n = ni.getName();
                if (n.equals("wlan0") || n.startsWith("rmnet") || n.startsWith("dummy") || n.startsWith("p2p")
                        || n.startsWith("tun") || n.startsWith("ccmni") || n.startsWith("sit") || n.startsWith("ip6")
                        || n.startsWith("v4-")) continue;
                for (java.net.InterfaceAddress ia : ni.getInterfaceAddresses()) {
                    if (ia.getAddress() instanceof Inet4Address) {
                        Log.i(TAG, "hotspot interface " + n + " ip " + ia.getAddress().getHostAddress());
                        return ia.getAddress().getHostAddress();
                    }
                }
            }
        } catch (Exception e) {
            Log.w(TAG, "hotspot ip detection failed", e);
        }
        return fallback;
    }

    static void init(Context context) {
        appCtx = context.getApplicationContext();
        wifiManager = (WifiManager) appCtx.getSystemService(Context.WIFI_SERVICE);
        connManager = (ConnectivityManager) appCtx.getSystemService(Context.CONNECTIVITY_SERVICE);
        // The Wi-Fi interface's hardware address is not readable by apps on
        // Android 10+; getMac() derives a stable device MAC from ANDROID_ID.
        // Track the system default network for the lifetime of the process.
        try {
            connManager.registerDefaultNetworkCallback(new ConnectivityManager.NetworkCallback() {
                @Override public void onCapabilitiesChanged(Network n, NetworkCapabilities caps) {
                    updateSystemFrom(n, caps, null);
                }
                @Override public void onLinkPropertiesChanged(Network n, LinkProperties lp) {
                    if (!sysWifi || lp == null) return;
                    for (LinkAddress la : lp.getLinkAddresses()) {
                        InetAddress a = la.getAddress();
                        if (a instanceof Inet4Address) {
                            sysIp = a.getHostAddress();
                            break;
                        }
                    }
                }
                @Override public void onLost(Network n) {
                    sysWifi = false;
                    sysSsid = "";
                    sysIp = "";
                    sysRssi = 0;
                    sysFreq = 0;
                }
            });
        } catch (Exception e) {
            Log.w(TAG, "default network callback failed", e);
        }
        // Initial snapshot for the active network.
        try {
            Network a = connManager.getActiveNetwork();
            if (a != null) updateSystemFrom(a, connManager.getNetworkCapabilities(a), connManager.getLinkProperties(a));
        } catch (Exception e) {
            Log.w(TAG, "initial network snapshot failed", e);
        }
        appCtx.registerReceiver(new BroadcastReceiver() {
            @Override public void onReceive(Context c, Intent intent) {
                if (!WifiManager.SCAN_RESULTS_AVAILABLE_ACTION.equals(intent.getAction())) return;
                try {
                    List<ScanResult> res = wifiManager.getScanResults();
                    if (res != null) {
                        scanResults = new ArrayList<>(res);
                        scanState = res.size();
                        Log.i(TAG, "scan finished: " + res.size() + " networks");
                    }
                } catch (SecurityException e) {
                    Log.w(TAG, "scan results not readable", e);
                    scanState = SCAN_FAILED;
                }
            }
        }, new IntentFilter(WifiManager.SCAN_RESULTS_AVAILABLE_ACTION));
    }

    private static String cleanSsid(String raw) {
        if (raw == null) return "";
        if (raw.length() >= 2 && raw.startsWith("\"") && raw.endsWith("\"")) raw = raw.substring(1, raw.length() - 1);
        return raw.equals("<unknown ssid>") ? "" : raw;
    }

    private static void updateSystemFrom(Network n, NetworkCapabilities caps, LinkProperties lp) {
        if (caps == null || !caps.hasTransport(NetworkCapabilities.TRANSPORT_WIFI)) {
            if (!requested && n != null) {
                // Default network is mobile data or ethernet: not Wi-Fi.
                sysWifi = false;
                sysSsid = "";
                sysIp = "";
            }
            return;
        }
        sysWifi = true;
        TransportInfo ti = caps.getTransportInfo();
        if (ti instanceof WifiInfo) {
            WifiInfo wi = (WifiInfo) ti;
            final String s = cleanSsid(wi.getSSID());
            if (!s.isEmpty()) sysSsid = s;
            if (wi.getBSSID() != null) sysBssid = wi.getBSSID();
            sysRssi = wi.getRssi();
            sysFreq = wi.getFrequency();
        }
        // WifiManager's connection info is the other source for SSID/RSSI on
        // Android 10+; the system redacts it only when location is off.
        try {
            WifiInfo wi = wifiManager.getConnectionInfo();
            if (wi != null) {
                final String s = cleanSsid(wi.getSSID());
                if (!s.isEmpty() && sysSsid.isEmpty()) sysSsid = s;
                if (sysRssi == 0) sysRssi = wi.getRssi();
                if (sysFreq == 0) sysFreq = wi.getFrequency();
                if (sysBssid.isEmpty() && wi.getBSSID() != null) sysBssid = wi.getBSSID();
            }
        } catch (Exception e) {
            Log.w(TAG, "getConnectionInfo failed", e);
        }
        if (lp == null && n != null) lp = connManager.getLinkProperties(n);
        if (lp != null) {
            for (LinkAddress la : lp.getLinkAddresses()) {
                InetAddress a = la.getAddress();
                if (a instanceof Inet4Address) {
                    sysIp = a.getHostAddress();
                    break;
                }
            }
        }
    }

    private static boolean hasLocationPermission() {
        return appCtx != null && appCtx.checkSelfPermission(Manifest.permission.ACCESS_FINE_LOCATION)
                == PackageManager.PERMISSION_GRANTED;
    }

    private static boolean hasWifiPermission() {
        if (appCtx == null) return false;
        if (Build.VERSION.SDK_INT >= 33 && appCtx.checkSelfPermission("android.permission.NEARBY_WIFI_DEVICES")
                != PackageManager.PERMISSION_GRANTED) return false;
        return true;
    }

    // ------------------------------------------------------------ status

    static int getStatus() {
        if (appCtx == null) return WL_DISCONNECTED;
        // A firmware-requested network is in use.
        if (requested) return state;
        // Otherwise the firmware sees the phone's own Wi-Fi connection.
        return sysWifi ? WL_CONNECTED : WL_DISCONNECTED;
    }

    static String getSsid() {
        if (requested) return requestedSsid;
        return sysSsid;
    }

    static String getBssid() {
        if (requested) {
            return sysSsid.equals(requestedSsid) ? sysBssid : "";
        }
        return sysBssid;
    }

    static int getRssi() {
        if (requested) return sysSsid.equals(requestedSsid) ? sysRssi : requestedRssi;
        return sysRssi;
    }

    static int getFrequency() {
        if (requested) return sysSsid.equals(requestedSsid) ? sysFreq : requestedFreq;
        return sysFreq;
    }

    static String getIp() {
        // A specifier join reports its own address; when the firmware is using
        // the phone's existing connection the address is the system Wi-Fi one.
        if (requested) return requestedIp.isEmpty() ? sysIp : requestedIp;
        return sysIp;
    }

    static String getMac() {
        // NetworkInterface.getByName("wlan0").getHardwareAddress() is blocked
        // by SELinux on Android 10+ (the sysfs node is root-only) and
        // WifiInfo.getMacAddress() is a constant placeholder, so the old code
        // showed 02:00:00:00:00:00 on the Wi-Fi screen and About. The REAL
        // Wi-Fi MAC is also randomized per network on Android 10+, so it can't
        // be used as a device identity anyway. Derive a stable, unique,
        // locally-administered MAC from ANDROID_ID instead (the same seed
        // feeds the firmware's esp_read_mac(), which WifiCredentialStore uses
        // to obfuscate stored passwords - it must never change between runs).
        if (stableMac == null) {
            String seed = "crosspoint-android";
            try {
                String id = android.provider.Settings.Secure.getString(
                        appCtx.getContentResolver(), android.provider.Settings.Secure.ANDROID_ID);
                if (id != null && !id.isEmpty()) seed = id;
            } catch (Throwable ignored) {
            }
            int h = seed.hashCode() * 0x9E3779B1 + 0x5043414E;
            int[] b = new int[6];
            b[0] = 0x02;  // locally administered, unicast
            for (int i = 1; i < 6; i++) {
                b[i] = (h >>> (8 * (i - 1))) & 0xFF;
            }
            StringBuilder sb = new StringBuilder();
            for (int i = 0; i < 6; i++) {
                if (sb.length() > 0) sb.append(':');
                sb.append(String.format("%02x", b[i]));
            }
            stableMac = sb.toString();
        }
        return stableMac;
    }

    // ------------------------------------------------------------ join / leave

    static boolean begin(String ssid, String password) {
        if (appCtx == null || ssid == null || ssid.isEmpty()) return false;
        releaseRequest();
        // The phone is already on that network: nothing to ask the system for.
        // (A specifier request for the currently connected SSID makes Android
        // show its "something came up, request cancelled" dialog.)
        Log.i(TAG, "begin(" + ssid + "): system Wi-Fi is '" + sysSsid + "' connected=" + sysWifi);
        if (sysWifi && ssid.equals(sysSsid)) {
            state = WL_CONNECTED;
            requestedSsid = ssid;
            requested = true;
            acquireWifiLock();
            return true;
        }
        if (Build.VERSION.SDK_INT < 29) {
            state = WL_CONNECT_FAILED;
            return false;
        }
        if (!hasLocationPermission() || !hasWifiPermission()) {
            requestPermissions();
            state = WL_DISCONNECTED;
            return false;
        }
        WifiNetworkSpecifier.Builder builder = new WifiNetworkSpecifier.Builder()
                .setSsidPattern(new PatternMatcher(ssid, PatternMatcher.PATTERN_LITERAL));
        if (password != null && !password.isEmpty()) {
            builder.setWpa2Passphrase(password);
        }
        NetworkRequest request = new NetworkRequest.Builder()
                .addTransportType(NetworkCapabilities.TRANSPORT_WIFI)
                .removeCapability(NetworkCapabilities.NET_CAPABILITY_INTERNET)
                .setNetworkSpecifier(builder.build())
                .build();

        final ConnectivityManager cm = connManager;
        state = WL_IDLE_STATUS;  // connecting
        requested = true;
        requestedSsid = ssid;
        requestedNetwork = null;
        requestedIp = "";
        requestCallback = new ConnectivityManager.NetworkCallback() {
            @Override public void onAvailable(Network network) {
                requestedNetwork = network;
                try {
                    cm.bindProcessToNetwork(network);
                } catch (Exception e) {
                    Log.w(TAG, "bindProcessToNetwork failed", e);
                }
                updateRequestedFrom(network);
                state = WL_CONNECTED;
                acquireWifiLock();
                Log.i(TAG, "joined " + requestedSsid + " ip=" + requestedIp);
            }
            @Override public void onCapabilitiesChanged(Network network, NetworkCapabilities caps) {
                updateRequestedFrom(network);
            }
            @Override public void onUnavailable() {
                state = WL_NO_SSID_AVAIL;
                Log.i(TAG, "network unavailable: " + requestedSsid);
            }
            @Override public void onLost(Network network) {
                if (requested) {
                    state = WL_CONNECT_FAILED;
                    Log.i(TAG, "lost " + requestedSsid);
                }
            }
        };
        try {
            cm.requestNetwork(request, requestCallback, 45000);
        } catch (SecurityException e) {
            Log.w(TAG, "requestNetwork denied", e);
            requested = false;
            requestedSsid = "";
            requestCallback = null;
            state = WL_CONNECT_FAILED;
            return false;
        }
        return true;
    }

    private static void updateRequestedFrom(Network n) {
        LinkProperties lp = connManager.getLinkProperties(n);
        if (lp != null) {
            for (LinkAddress la : lp.getLinkAddresses()) {
                InetAddress a = la.getAddress();
                if (a instanceof Inet4Address) {
                    requestedIp = a.getHostAddress();
                    break;
                }
            }
        }
        NetworkCapabilities caps = connManager.getNetworkCapabilities(n);
        if (caps != null) {
            TransportInfo ti = caps.getTransportInfo();
            if (ti instanceof WifiInfo) {
                WifiInfo wi = (WifiInfo) ti;
                requestedRssi = wi.getRssi();
                requestedFreq = wi.getFrequency();
            }
        }
    }

    static void disconnect() {
        releaseRequest();
        state = WL_DISCONNECTED;
    }

    // WifiLock: keeps the radio in full-power mode while the firmware thinks
    // Wi-Fi is "on" (the ESP32 runs WIFI_PS_NONE during transfers; Android would
    // otherwise let the radio sleep when the screen dims, stalling uploads).
    private static WifiManager.WifiLock wifiLock;

    private static void acquireWifiLock() {
        if (wifiManager == null) return;
        try {
            if (wifiLock == null) {
                wifiLock = wifiManager.createWifiLock(WifiManager.WIFI_MODE_FULL_HIGH_PERF, "CrossPoint WiFi");
                wifiLock.setReferenceCounted(false);
            }
            if (!wifiLock.isHeld()) {
                wifiLock.acquire();
                Log.i(TAG, "WifiLock held");
            }
        } catch (Exception e) {
            Log.w(TAG, "WifiLock acquire failed", e);
        }
    }

    private static void releaseWifiLock() {
        if (wifiLock != null && wifiLock.isHeld()) {
            wifiLock.release();
            Log.i(TAG, "WifiLock released");
        }
    }

    private static void releaseRequest() {
        ConnectivityManager cm = connManager;
        releaseWifiLock();
        if (requestCallback != null) {
            try {
                cm.unregisterNetworkCallback(requestCallback);
            } catch (Exception e) {
                // already unregistered
            }
            requestCallback = null;
        }
        if (requestedNetwork != null) {
            try {
                cm.bindProcessToNetwork(null);
            } catch (Exception e) {
                // ignore
            }
            requestedNetwork = null;
        }
        requested = false;
        requestedSsid = "";
        requestedIp = "";
        requestedRssi = 0;
        requestedFreq = 0;
    }

    // ------------------------------------------------------------ scan

    static void requestScan() {
        if (wifiManager == null) {
            scanState = SCAN_FAILED;
            return;
        }
        if (!hasLocationPermission() || !hasWifiPermission()) {
            scanPendingAfterPermission = true;
            requestPermissions();
            scanState = SCAN_FAILED;
            return;
        }
        scanPendingAfterPermission = false;
        if (scanState == SCAN_RUNNING) return;
        scanState = SCAN_RUNNING;
        new Thread(() -> {
            try {
                boolean started = wifiManager.startScan();
                Log.i(TAG, "startScan -> " + started);
                if (!started) {
                    // Throttled or busy: fall back to the cached results.
                    List<ScanResult> cached = wifiManager.getScanResults();
                    if (cached != null && !cached.isEmpty()) {
                        scanResults = new ArrayList<>(cached);
                        scanState = cached.size();
                        return;
                    }
                }
                // The results broadcast updates scanState; if it never arrives,
                // poll briefly and then read the results directly.
                for (int i = 0; i < 20 && scanState == SCAN_RUNNING; i++) {
                    try {
                        Thread.sleep(300);
                    } catch (InterruptedException e) {
                        break;
                    }
                }
                if (scanState == SCAN_RUNNING) {
                    List<ScanResult> res = wifiManager.getScanResults();
                    scanResults = res != null ? new ArrayList<>(res) : new ArrayList<>();
                    scanState = scanResults.size();
                    Log.i(TAG, "scan (polled): " + scanResults.size() + " networks");
                }
            } catch (SecurityException e) {
                Log.w(TAG, "scan denied", e);
                scanState = SCAN_FAILED;
            } catch (Exception e) {
                Log.w(TAG, "scan failed", e);
                scanState = SCAN_FAILED;
            }
        }, "wifi-scan").start();
    }

    static int getScanState() {
        return scanState;
    }

    /** One line per network: ssid, bssid, rssi, channel, auth (wifi_auth_mode_t). */
    static String[] getScanList() {
        List<ScanResult> list = scanResults;
        if (list == null) return new String[0];
        List<ScanResult> sorted = new ArrayList<>(list);
        Collections.sort(sorted, (a, b) -> Integer.compare(b.level, a.level));
        String[] out = new String[sorted.size()];
        for (int i = 0; i < sorted.size(); i++) {
            ScanResult r = sorted.get(i);
            String caps = r.capabilities != null ? r.capabilities : "";
            int auth;
            if (caps.contains("WPA3") || caps.contains("SAE")) auth = 6;       // WPA3_PSK
            else if (caps.contains("WPA2")) auth = 3;                           // WPA2_PSK
            else if (caps.contains("WPA")) auth = 2;                            // WPA_PSK
            else if (caps.contains("WEP")) auth = 1;                            // WEP
            else auth = 0;                                                      // OPEN
            int freq = r.frequency;
            int channel = freq == 2484 ? 14 : (freq >= 2412 && freq < 2484 ? (freq - 2407) / 5 : freq / 5 - 1000);
            out[i] = r.SSID + "\t" + r.BSSID + "\t" + r.level + "\t" + channel + "\t" + auth;
        }
        return out;
    }

    static void clearScan() {
        scanResults = new ArrayList<>();
        scanState = SCAN_FAILED;
    }

    // ------------------------------------------------------------ permissions

    private static void requestPermissions() {
        MainActivity a = MainActivity.instance;
        if (a == null) return;
        a.runOnUiThread(() -> {
            List<String> ask = new ArrayList<>();
            if (!hasLocationPermission()) ask.add(Manifest.permission.ACCESS_FINE_LOCATION);
            if (Build.VERSION.SDK_INT >= 33 && !hasWifiPermission()) ask.add("android.permission.NEARBY_WIFI_DEVICES");
            if (!ask.isEmpty()) {
                a.requestPermissions(ask.toArray(new String[0]), REQ_PERMISSIONS);
            }
        });
    }

    static void onPermissionsResult() {
        if (scanPendingAfterPermission) {
            scanPendingAfterPermission = false;
            requestScan();
        }
    }
}
