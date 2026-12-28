package com.crosspoint.reader;

import android.content.Context;
import android.os.Build;
import android.os.VibrationEffect;
import android.os.Vibrator;
import android.os.VibratorManager;
import android.util.Log;

/**
 * Phone vibrator back end for the firmware's touch feedback (HalHaptics.h).
 * Called from the native firmware thread with the intensity the firmware's
 * "Vibration" / haptic intensity setting asks for.
 */
public class HapticBridge {
    private static final String TAG = "CrossPointHaptic";
    private static Vibrator vibrator;

    private HapticBridge() {}

    static void init(Context ctx) {
        try {
            Context app = ctx.getApplicationContext();
            if (Build.VERSION.SDK_INT >= 31) {
                VibratorManager vm = (VibratorManager) app.getSystemService(Context.VIBRATOR_MANAGER_SERVICE);
                if (vm != null) vibrator = vm.getDefaultVibrator();
            } else {
                vibrator = (Vibrator) app.getSystemService(Context.VIBRATOR_SERVICE);
            }
            Log.i(TAG, "vibrator: " + (vibrator != null && vibrator.hasVibrator() ? "present" : "none"));
        } catch (Throwable t) {
            Log.w(TAG, "vibrator init failed", t);
        }
    }

    /** One short pulse; amplitude 1..255 (ignored by motors without amplitude control). */
    static void pulse(int ms, int amplitude) {
        final Vibrator v = vibrator;
        if (v == null || !v.hasVibrator()) return;
        try {
            if (Build.VERSION.SDK_INT >= 26) {
                v.vibrate(VibrationEffect.createOneShot(Math.max(1, ms), Math.max(1, Math.min(255, amplitude))));
            } else {
                v.vibrate(Math.max(1, ms));
            }
        } catch (Throwable t) {
            Log.w(TAG, "vibrate failed", t);
        }
    }

    /** Long-press acknowledgement: two short pulses. */
    static void longPress(int amplitude) {
        final Vibrator v = vibrator;
        if (v == null || !v.hasVibrator()) return;
        try {
            if (Build.VERSION.SDK_INT >= 26) {
                v.vibrate(VibrationEffect.createWaveform(new long[]{0, 20, 50, 20}, new int[]{0, Math.max(1, Math.min(255, amplitude)), 0, Math.max(1, Math.min(255, amplitude))}, -1));
            } else {
                v.vibrate(new long[]{0, 20, 50, 20}, -1);
            }
        } catch (Throwable t) {
            Log.w(TAG, "vibrate failed", t);
        }
    }
}
