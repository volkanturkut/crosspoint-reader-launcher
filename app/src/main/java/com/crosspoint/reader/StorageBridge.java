package com.crosspoint.reader;

import android.app.Activity;
import android.content.Intent;
import android.net.Uri;
import android.os.Build;
import android.os.Environment;
import android.os.Handler;
import android.os.Looper;
import android.os.Process;
import android.provider.Settings;
import android.util.Log;

import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.io.OutputStream;

/**
 * Storage root for the firmware.
 *
 * Preferred root: the public folder /storage/emulated/0/CrossPoint, which Android's
 * MTP/USB "File transfer" shows to a connected PC (and the Files app shows on the
 * phone). Writing there with plain POSIX calls needs "All files access"
 * (MANAGE_EXTERNAL_STORAGE, granted in Settings -> Apps -> Special app access ->
 * All files access -> CrossPoint; the firmware's Settings -> System -> Storage
 * Folder row opens that page).
 *
 * Until it is granted - or on devices/ROMs that refuse it - the app-specific
 * external files dir (/sdcard/Android/data/com.crosspoint.reader/files) is used,
 * exactly as before. When the grant appears, the existing books/fonts/settings
 * are copied once into /sdcard/CrossPoint and the process restarts (as the HOME
 * app Android brings it straight back) so the firmware starts on the new root.
 */
public class StorageBridge {
    private static final String TAG = "CrossPointStorage";
    private static final String PUBLIC_DIR = "CrossPoint";

    private static volatile boolean usingLegacy = true;
    /** True only when the public root exists but the All-files grant is still missing. */
    private static volatile boolean awaitingGrant = false;
    private static volatile boolean restartScheduled = false;
    private static File legacyDir;
    private static File publicDir;

    private StorageBridge() {}

    static boolean hasAllFilesAccess() {
        try {
            if (Build.VERSION.SDK_INT >= 30) {
                return Environment.isExternalStorageManager();
            }
            return true;  // API 26-29: WRITE_EXTERNAL_STORAGE granted at install time
        } catch (Throwable t) {
            return false;
        }
    }

    private static File publicDir(Activity a) {
        if (publicDir == null) {
            File ext = Environment.getExternalStorageDirectory();
            publicDir = ext != null ? new File(ext, PUBLIC_DIR) : null;
        }
        return publicDir;
    }

    private static File legacyDir(Activity a) {
        if (legacyDir == null) {
            File base = a.getExternalFilesDir(null);
            if (base == null) base = a.getFilesDir();
            legacyDir = base;
        }
        return legacyDir;
    }

    /** The directory the firmware's "/" maps to; called once from NativeBridge.start(). */
    static File resolveRoot(Activity a) {
        final File legacy = legacyDir(a);
        final File pub = publicDir(a);
        final boolean grant = hasAllFilesAccess();
        Log.i(TAG, "all-files access=" + grant + " public=" + (pub != null ? pub.getAbsolutePath() : "null"));
        if (grant && pub != null && (pub.isDirectory() || pub.mkdirs() || pub.isDirectory())) {
            try {
                migrateLegacy(legacy, pub);
                usingLegacy = false;
                return pub;
            } catch (Throwable t) {
                Log.w(TAG, "public storage root failed, falling back to app dir", t);
            }
        }
        usingLegacy = true;
        awaitingGrant = (pub != null && !grant);
        return legacy;
    }

    static String currentRoot() {
        return usingLegacy ? (legacyDir != null ? legacyDir.getAbsolutePath() : "")
                           : (publicDir != null ? publicDir.getAbsolutePath() : "");
    }

    /** True when the firmware is running on the private app dir because access was not granted. */
    static boolean usingLegacy() {
        return usingLegacy;
    }

    /**
     * First run on the public root: if it has no library yet (no .crosspoint dir)
     * and the old app dir has data, copy everything over (books, fonts, dictionaries,
     * .crosspoint settings/caches).
     */
    private static void migrateLegacy(File legacy, File pub) throws Exception {
        if (legacy == null || legacy.equals(pub) || !legacy.isDirectory()) return;
        File marker = new File(pub, ".crosspoint");
        File oldMarker = new File(legacy, ".crosspoint");
        if (marker.exists() || !oldMarker.isDirectory()) return;
        Log.i(TAG, "migrating " + legacy + " -> " + pub);
        final long[] stats = new long[2];
        copyTree(legacy, pub, stats);
        Log.i(TAG, "migration done: " + stats[0] + " files, " + stats[1] + " bytes");
    }

    private static void copyTree(File src, File dst, long[] stats) {
        File[] children = src.listFiles();
        if (children == null) return;
        if (!dst.exists() && !dst.mkdirs() && !dst.isDirectory()) return;
        for (File c : children) {
            File to = new File(dst, c.getName());
            if (c.isDirectory()) {
                copyTree(c, to, stats);
            } else if (c.isFile()) {
                if (to.exists() && to.length() == c.length()) continue;
                try (InputStream in = new FileInputStream(c); OutputStream out = new FileOutputStream(to)) {
                    byte[] buf = new byte[64 * 1024];
                    int n;
                    while ((n = in.read(buf)) > 0) out.write(buf, 0, n);
                    stats[0]++;
                    stats[1] += c.length();
                } catch (Throwable t) {
                    Log.w(TAG, "migration copy failed: " + c, t);
                }
            }
        }
    }

    // ---- called from the firmware's Settings -> System -> Storage Folder row ----

    /** Opens Android's "All files access" page for this app (StorageBridge.openAllFilesSettings). */
    static void openAllFilesSettings() {
        final Activity a = MainActivity.instance;
        if (a == null) return;
        a.runOnUiThread(() -> {
            try {
                if (Build.VERSION.SDK_INT >= 30) {
                    Intent i = new Intent(Settings.ACTION_MANAGE_APP_ALL_FILES_ACCESS_PERMISSION,
                            Uri.parse("package:" + a.getPackageName()));
                    i.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
                    a.startActivity(i);
                } else {
                    Intent i = new Intent(Settings.ACTION_APPLICATION_DETAILS_SETTINGS,
                            Uri.parse("package:" + a.getPackageName()));
                    i.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
                    a.startActivity(i);
                }
                Log.i(TAG, "all-files access settings opened");
            } catch (Throwable t) {
                Log.w(TAG, "cannot open all-files settings", t);
            }
        });
    }

    /**
     * Called from MainActivity.onResume: when the user comes back from the system
     * page having granted All files access while the firmware still runs on the
     * private dir, restart the process shortly (Android relaunches the HOME
     * activity, the next start resolves and migrates the public root).
     */
    static void onResume() {
        if (restartScheduled || !awaitingGrant || !usingLegacy || !hasAllFilesAccess()) return;
        restartScheduled = true;
        Log.i(TAG, "all-files access granted; restarting to switch to /sdcard/" + PUBLIC_DIR);
        new Handler(Looper.getMainLooper()).postDelayed(() -> {
            try {
                Process.killProcess(Process.myPid());
            } catch (Throwable ignored) {
            }
        }, 900);
    }
}
