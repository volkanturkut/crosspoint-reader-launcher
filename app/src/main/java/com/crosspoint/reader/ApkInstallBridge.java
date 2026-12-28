package com.crosspoint.reader;

import android.app.Activity;
import android.content.Intent;
import android.content.pm.PackageInfo;
import android.content.pm.PackageManager;
import android.database.Cursor;
import android.net.Uri;
import android.provider.OpenableColumns;
import android.util.Log;
import android.widget.Toast;

import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.io.OutputStream;

/**
 * Android side of the firmware's APK self-update (OtaUpdater.cpp Android branch)
 * and the "Install APK from storage" settings action.
 *
 * The firmware downloads the new APK over its own TLS client and streams the
 * bytes here through beginSink()/writeChunk()/finishAndInstall(), which:
 *   1. stores it as <cache>/update.apk,
 *   2. verifies it is a valid APK of this package (PackageManager parser),
 *   3. opens it in Android's package installer through ApkContentProvider
 *      (content://com.crosspoint.reader.apks/update.apk, read grant only).
 * pickFromStorage() opens the system document picker (ACTION_OPEN_DOCUMENT),
 * copies the chosen .apk the same way and starts the same installer; the user
 * confirms the installation in Android's dialog in both paths.
 */
public class ApkInstallBridge {
    private static final String TAG = "CrossPointApk";
    private static final int REQUEST_PICK_APK = 4101;
    private static final String APK_MIME = "application/vnd.android.package-archive";

    private static Activity activity;
    private static FileOutputStream sink;
    private static File apkFile;
    private static volatile boolean sinkFailed;

    private ApkInstallBridge() {}

    static void init(Activity act) {
        activity = act;
        apkFile = new File(act.getCacheDir(), "update.apk");
    }

    static File currentApkFile() {
        return apkFile;
    }

    // ---- streaming sink used by the firmware's OTA download -----------------

    /** Called from native (firmware thread). Truncates <cache>/update.apk. */
    static synchronized boolean beginSink() {
        final Activity a = activity;
        if (a == null) return false;
        try {
            if (apkFile == null) apkFile = new File(a.getCacheDir(), "update.apk");
            closeQuietly();
            sink = new FileOutputStream(apkFile, false);
            sinkFailed = false;
            Log.i(TAG, "download sink open: " + apkFile.getAbsolutePath());
            return true;
        } catch (Throwable t) {
            Log.w(TAG, "beginSink failed", t);
            sinkFailed = true;
            return false;
        }
    }

    /** Called from native per downloaded chunk. */
    static synchronized boolean writeChunk(byte[] data) {
        if (sink == null || sinkFailed) return false;
        try {
            sink.write(data);
            return true;
        } catch (Throwable t) {
            Log.w(TAG, "writeChunk failed", t);
            sinkFailed = true;
            return false;
        }
    }

    /** Closes the file and opens Android's installer. False if the file is not a valid APK. */
    static synchronized boolean finishAndInstall() {
        if (sink == null || sinkFailed) {
            abort();
            return false;
        }
        boolean closed = false;
        try {
            sink.flush();
            sink.close();
            closed = true;
        } catch (Throwable t) {
            Log.w(TAG, "close failed", t);
        }
        sink = null;
        if (!closed) return false;
        Log.i(TAG, "download finished: " + apkFile.length() + " bytes");
        return validateAndInstall(apkFile);
    }

    static synchronized void abort() {
        closeQuietly();
        if (apkFile != null && apkFile.exists()) {
            //noinspection ResultOfMethodCallIgnored
            apkFile.delete();
        }
    }

    private static void closeQuietly() {
        if (sink != null) {
            try {
                sink.close();
            } catch (Throwable ignored) {
            }
            sink = null;
        }
    }

    // ---- pick an APK from storage -------------------------------------------

    /** Called from the firmware settings action (native thread is fine). */
    static void pickFromStorage() {
        final Activity a = activity;
        if (a == null) return;
        a.runOnUiThread(() -> {
            try {
                Intent i = new Intent(Intent.ACTION_OPEN_DOCUMENT);
                i.addCategory(Intent.CATEGORY_OPENABLE);
                i.setType("*/*");
                i.putExtra(Intent.EXTRA_MIME_TYPES, new String[]{APK_MIME, "application/octet-stream", "application/zip"});
                i.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION);
                a.startActivityForResult(i, REQUEST_PICK_APK);
                Log.i(TAG, "document picker opened");
            } catch (Throwable t) {
                Log.w(TAG, "picker failed", t);
                toast("Cannot open the file picker");
            }
        });
    }

    static void onActivityResult(int requestCode, int resultCode, Intent data) {
        if (requestCode != REQUEST_PICK_APK) return;
        final Activity a = activity;
        if (a == null) return;
        if (resultCode != Activity.RESULT_OK || data == null || data.getData() == null) {
            Log.i(TAG, "picker cancelled");
            return;
        }
        final Uri uri = data.getData();
        String name = uri.getLastPathSegment();
        try (Cursor c = a.getContentResolver().query(uri, new String[]{OpenableColumns.DISPLAY_NAME}, null, null, null)) {
            if (c != null && c.moveToFirst() && c.getString(0) != null) name = c.getString(0);
        } catch (Throwable ignored) {
        }
        Log.i(TAG, "picked " + name + " (" + uri + ")");
        try (InputStream in = a.getContentResolver().openInputStream(uri);
             OutputStream out = new FileOutputStream(apkFile, false)) {
            if (in == null) throw new IllegalStateException("no stream for " + uri);
            byte[] buf = new byte[64 * 1024];
            long total = 0;
            int n;
            while ((n = in.read(buf)) > 0) {
                out.write(buf, 0, n);
                total += n;
                if (total > 256L * 1024 * 1024) throw new IllegalStateException("file too large");
            }
            out.flush();
            Log.i(TAG, "copied " + total + " bytes from " + name);
        } catch (Throwable t) {
            Log.w(TAG, "copy failed", t);
            toast("Could not read the selected file");
            return;
        }
        if (!validateAndInstall(apkFile)) {
            toast("Not a CrossPoint Reader APK");
        }
    }

    // ---- validation + installer ---------------------------------------------

    private static boolean validateAndInstall(File file) {
        final Activity a = activity;
        if (a == null || file == null || !file.isFile() || file.length() < 1024) return false;
        try {
            PackageManager pm = a.getPackageManager();
            PackageInfo info = pm.getPackageArchiveInfo(file.getAbsolutePath(), 0);
            if (info == null) {
                Log.w(TAG, "not an APK");
                return false;
            }
            if (!a.getPackageName().equals(info.packageName)) {
                Log.w(TAG, "wrong package: " + info.packageName);
                return false;
            }
            Log.i(TAG, "APK ok: " + info.packageName + " versionCode=" + info.getLongVersionCode()
                    + " versionName=" + info.versionName + " size=" + file.length());
        } catch (Throwable t) {
            Log.w(TAG, "APK validation failed", t);
            return false;
        }
        try {
            Uri apkUri = Uri.parse("content://" + ApkContentProvider.AUTHORITY + "/" + file.getName());
            Intent i = new Intent(Intent.ACTION_VIEW);
            i.setDataAndType(apkUri, APK_MIME);
            i.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION | Intent.FLAG_ACTIVITY_NEW_TASK);
            a.startActivity(i);
            Log.i(TAG, "installer opened for " + apkUri);
            return true;
        } catch (Throwable t) {
            Log.w(TAG, "cannot open installer", t);
            toast("No package installer available");
            return false;
        }
    }

    private static void toast(final String msg) {
        final Activity a = activity;
        if (a == null) return;
        a.runOnUiThread(() -> {
            try {
                Toast.makeText(a, msg, Toast.LENGTH_LONG).show();
            } catch (Throwable ignored) {
            }
        });
    }
}
