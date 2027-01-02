package com.crosspoint.reader;

import android.app.Activity;
import android.graphics.Bitmap;
import android.util.Log;
import android.view.KeyEvent;

/** JNI bridge to libcrosspoint.so (the CrossPoint firmware compiled for Android). */
final class NativeBridge {
    private static final String TAG = "CrossPointNative";

    static final int FRAME_W = 480;
    static final int FRAME_H = 800;
    // Logical frame the host shows; sized to this screen's aspect ratio, and
    // swapped when the firmware renders in a landscape orientation.
    static volatile int frameWidth = FRAME_W;
    static volatile int frameHeight = FRAME_H;
    // GfxRenderer::Orientation: 0 Portrait, 1 LandscapeCW, 2 PortraitInverted, 3 LandscapeCCW.
    static volatile int frameOrientation = 0;

    // Key ids shared with native/src/app.cpp.
    static final int KEY_HOME = 0;
    static final int KEY_BACK = 1;
    static final int KEY_CONFIRM = 2;
    static final int KEY_LEFT = 3;
    static final int KEY_RIGHT = 4;
    static final int KEY_UP = 5;
    static final int KEY_DOWN = 6;
    static final int KEY_POWER = 7;
    static final int KEY_PAGE_PREV = 8;
    static final int KEY_PAGE_NEXT = 9;

    // Touch actions shared with native/hal/HalGPIO.h.
    static final int TOUCH_DOWN = 0;
    static final int TOUCH_MOVE = 1;
    static final int TOUCH_UP = 2;
    static final int TOUCH_CANCEL = 3;

    private static volatile boolean loaded;
    private static volatile boolean started;

    private NativeBridge() {}

    static synchronized void start(Activity activity) {
        if (!loaded) {
            try {
                System.loadLibrary("crosspoint");
                loaded = true;
            } catch (Throwable t) {
                Log.e(TAG, "native library unavailable: " + t);
                return;
            }
        }
        if (!started) {
            // Size the firmware's logical panel to this screen's aspect ratio: the
            // portrait width stays 480 and the height follows the display so the
            // rendered frame fills the phone/tablet without bars or stretching.
            try {
                int sw, sh;
                if (android.os.Build.VERSION.SDK_INT >= 30) {
                    android.graphics.Rect b = activity.getWindowManager().getCurrentWindowMetrics().getBounds();
                    sw = b.width();
                    sh = b.height();
                } else {
                    android.util.DisplayMetrics dm = new android.util.DisplayMetrics();
                    activity.getWindowManager().getDefaultDisplay().getRealMetrics(dm);
                    sw = dm.widthPixels;
                    sh = dm.heightPixels;
                }
                nativeSetScreenMetrics(sw, sh);
                frameWidth = nativeFrameWidth();
                frameHeight = nativeFrameHeight();
                Log.i(TAG, "screen " + sw + "x" + sh + " -> frame " + frameWidth + "x" + frameHeight);
            } catch (Throwable t) {
                Log.w(TAG, "screen metrics failed", t);
            }
            // The phone's standard UTC offset: the firmware's clock settings default
            // to UTC; on first start the timezone table entry matching the phone is
            // selected so the header clock shows local time.
            try {
                java.util.TimeZone tz = java.util.TimeZone.getDefault();
                nativeSetTimezoneOffsetMinutes(tz.getRawOffset() / 60000);
                Log.i(TAG, "phone timezone " + tz.getID() + " rawOffset=" + (tz.getRawOffset() / 60000) + " min");
            } catch (Throwable t) {
                Log.w(TAG, "timezone offset failed", t);
            }
            // Storage root: the public /sdcard/CrossPoint folder when All-files access is
            // granted (visible over USB/MTP), else the app-specific external files dir.
            java.io.File base = StorageBridge.resolveRoot(activity);
            started = nativeStart(base.getAbsolutePath(), activity.getCacheDir().getAbsolutePath());
            Log.i(TAG, "nativeStart -> " + started + " root=" + base.getAbsolutePath());
        }
    }

    static boolean isRunning() {
        return started;
    }

    static void setForeground(boolean foreground) {
        if (started) nativeSetForeground(foreground);
    }

    static void postKey(int key, boolean down) {
        if (started) nativePostKey(key, down);
    }

    static boolean copyFrame(Bitmap bitmap) {
        return started && nativeCopyFrame(bitmap);
    }

    /** A touch event at normalised portrait-frame coordinates (0..1). */
    static void postTouch(int action, float nx, float ny) {
        if (started) nativeTouch(action, nx, ny);
    }

    /**
     * A two-finger pinch: the two contacts' start and end positions, normalised
     * on the logical frame. Classified natively with the SDK's classifyPinch.
     */
    static void postPinch(float s1x, float s1y, float s2x, float s2y,
                          float e1x, float e1y, float e2x, float e2y) {
        if (started) nativePinch(s1x, s1y, s2x, s2y, e1x, e1y, e2x, e2y);
    }

    /** Debug builds only: inject a pinch scale (<1 in, >1 out) to test the font-size step. */
    static void injectPinch(float scale) {
        if (started) nativePinchInject(scale);
    }

    /** Ask the firmware to rescan the books folder (after an import). */
    static void rescan() {
        if (started) nativeRescan();
    }

    /** Battery percentage (0..100) shown in the firmware's status bar. */
    static void setBattery(int percent) {
        if (started) nativeSetBattery(percent);
    }

    /** Translates an Android key event into a firmware key; true when consumed. */
    static boolean onKeyEvent(int keyCode, boolean down, KeyEvent event) {
        if (!started) return false;
        switch (keyCode) {
            // The X4's Up/Down buttons are both its menu navigation keys and its
            // previous/next page keys, so the volume rocker maps to them.
            case KeyEvent.KEYCODE_VOLUME_UP:
            case KeyEvent.KEYCODE_PAGE_UP:
            // BLE HID remotes on the consumer page often report media keys
            // (Android's HID host turns them into MEDIA_PREVIOUS/NEXT).
            case KeyEvent.KEYCODE_MEDIA_PREVIOUS:
                postKey(KEY_UP, down);
                return true;
            case KeyEvent.KEYCODE_VOLUME_DOWN:
            case KeyEvent.KEYCODE_PAGE_DOWN:
            case KeyEvent.KEYCODE_MEDIA_NEXT:
                postKey(KEY_DOWN, down);
                return true;
            case KeyEvent.KEYCODE_BACK:
                postKey(KEY_BACK, down);
                return true;
            case KeyEvent.KEYCODE_ENTER:
            case KeyEvent.KEYCODE_DPAD_CENTER:
            case KeyEvent.KEYCODE_BUTTON_A:
                postKey(KEY_CONFIRM, down);
                return true;
            case KeyEvent.KEYCODE_DPAD_DOWN:
            case KeyEvent.KEYCODE_BUTTON_B:
                postKey(KEY_DOWN, down);
                return true;
            case KeyEvent.KEYCODE_DPAD_UP:
                postKey(KEY_UP, down);
                return true;
            case KeyEvent.KEYCODE_DPAD_LEFT:
                postKey(KEY_LEFT, down);
                return true;
            case KeyEvent.KEYCODE_DPAD_RIGHT:
                postKey(KEY_RIGHT, down);
                return true;
            // Power key: Android normally intercepts it in the window manager and
            // never delivers it to apps; if a ROM/build does pass it through, the
            // firmware's power-button settings (sleep, double press frontlight,
            // page turn) apply exactly as on the device.
            case KeyEvent.KEYCODE_POWER:
                postKey(KEY_POWER, down);
                return true;
            default:
                return false;
        }
    }

    /** Android display turned off / on (ACTION_SCREEN_OFF / ACTION_SCREEN_ON). */
    static void nativeScreenState(boolean on) {
        if (started) nativeSetScreenOn(on);
    }

    private static native void nativeSetScreenOn(boolean on);
    private static native void nativeSetScreenMetrics(int w, int h);
    private static native void nativeSetTimezoneOffsetMinutes(int minutes);
    private static native int nativeFrameWidth();
    private static native int nativeFrameHeight();
    private static native int nativeFrameOrientation();
    private static native boolean nativeIsInverted();

    /** True while the firmware is in night mode (inverted output polarity). */
    static boolean isInverted() {
        return started && nativeIsInverted();
    }

    /** Refreshes frame geometry from native (changes with the reader's Orientation). */
    static void refreshFrameGeometry() {
        if (!started) return;
        try {
            int o = nativeFrameOrientation();
            int w = nativeFrameWidth();
            int h = nativeFrameHeight();
            if (w > 0 && h > 0) {
                frameOrientation = o;
                frameWidth = w;
                frameHeight = h;
            }
        } catch (Throwable ignored) {
        }
    }
    private static native boolean nativeStart(String filesDir, String cacheDir);
    private static native void nativeSetForeground(boolean foreground);
    private static native void nativePostKey(int key, boolean down);
    private static native boolean nativeCopyFrame(Bitmap bitmap);
    private static native void nativeTouch(int action, float nx, float ny);
    private static native void nativePinch(float s1x, float s1y, float s2x, float s2y,
                                           float e1x, float e1y, float e2x, float e2y);
    private static native void nativePinchInject(float scale);
    private static native void nativeRescan();
    private static native void nativeSetBattery(int percent);
}
