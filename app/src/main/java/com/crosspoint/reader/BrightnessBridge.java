package com.crosspoint.reader;

import android.app.Activity;
import android.util.Log;
import android.view.Window;
import android.view.WindowManager;

/**
 * Android back end for the firmware's "frontlight" (HalFrontlight).
 *
 * An AMOLED phone has no e-ink front light, so the firmware's brightness and
 * warmth controls drive the phone instead:
 *   brightness -> per-window screen brightness override (follows the firmware's
 *                 on/off state and level; "off" hands control back to the
 *                 system brightness setting);
 *   warmth     -> colour-matrix tint applied by MainActivity.ReaderView
 *                 (0 = neutral, 100 = strong amber).
 */
public class BrightnessBridge {
    private static final String TAG = "CrossPointLight";

    private static Activity activity;
    private static volatile boolean lightOn = false;
    private static volatile int brightness = 60;  // 0..100
    private static volatile int warmth = 50;      // 0..100

    private BrightnessBridge() {}

    static void init(Activity act) {
        activity = act;
    }

    /** Called from native HalFrontlight when the firmware light state changes. */
    static void setState(boolean on, int bri, int warm) {
        synchronized (BrightnessBridge.class) {
            lightOn = on;
            brightness = Math.max(0, Math.min(100, bri));
            warmth = Math.max(0, Math.min(100, warm));
        }
        Log.i(TAG, "frontlight -> on=" + on + " brightness=" + brightness + " warmth=" + warmth);
        final Activity a = activity;
        if (a != null) a.runOnUiThread(BrightnessBridge::apply);
    }

    static boolean isLightOn() {
        return lightOn;
    }

    static int warmthPercent() {
        return lightOn ? warmth : 0;
    }

    static int brightnessPercent() {
        return brightness;
    }

    /** Re-applies the window brightness (call from onResume). */
    static void reapply() {
        final Activity a = activity;
        if (a != null) a.runOnUiThread(BrightnessBridge::apply);
    }

    private static void apply() {
        final Activity a = activity;
        if (a == null) return;
        try {
            Window w = a.getWindow();
            WindowManager.LayoutParams lp = w.getAttributes();
            if (lightOn) {
                // 1 % -> 0.02 (firmware's minimum level), 100 % -> 1.0.
                final int pct = Math.max(1, brightness);
                lp.screenBrightness = 0.02f + (pct - 1) / 99f * 0.98f;
            } else {
                lp.screenBrightness = WindowManager.LayoutParams.BRIGHTNESS_OVERRIDE_NONE;
            }
            w.setAttributes(lp);
            if (a instanceof MainActivity) ((MainActivity) a).onLightChanged();
        } catch (Throwable t) {
            Log.w(TAG, "apply failed", t);
        }
    }
}
