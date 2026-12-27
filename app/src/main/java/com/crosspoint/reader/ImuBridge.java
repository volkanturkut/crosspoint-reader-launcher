package com.crosspoint.reader;

import android.content.Context;
import android.hardware.Sensor;
import android.hardware.SensorEvent;
import android.hardware.SensorEventListener;
import android.hardware.SensorManager;
import android.util.Log;

/**
 * Gyroscope source for the firmware's tilt page-turn feature (HalTiltSensor).
 *
 * The reader only needs angular rate around the three axes at ~20 Hz, so this
 * bridge registers a SensorManager listener for TYPE_GYROSCOPE while the
 * firmware's HalTiltSensor is awake (tilt enabled and a reader is open) and
 * unregisters it again when asleep. Samples are converted to deg/s, which is
 * the unit the upstream state machine expects.
 */
public class ImuBridge {
    private static final String TAG = "CrossPointImu";

    private static SensorManager sensorManager;
    private static Sensor gyroscope;
    private static boolean listening;
    private static boolean wakeRequested;

    // Latest sample, deg/s, guarded by `lock`.
    private static final Object lock = new Object();
    private static final float[] latestDeg = new float[3];
    private static final float[] snap = new float[3];
    private static int sequence = 0;
    private static int consumedSequence = 0;
    // Debug injector only: while an injected sample waits to be consumed, real
    // (near-zero) sensor samples are ignored so they cannot overwrite it.
    private static boolean holdRealSamples = false;
    private static boolean loggedFirstSample = false;

    private static final SensorEventListener listener = new SensorEventListener() {
        @Override public void onSensorChanged(SensorEvent event) {
            synchronized (lock) {
                if (holdRealSamples) return;
            }
            float[] v = event.values;
            store(v[0], v[1], v[2]);  // rad/s
            if (!loggedFirstSample) {
                loggedFirstSample = true;
                Log.i(TAG, String.format(java.util.Locale.US,
                        "first gyro sample: %.2f, %.2f, %.2f deg/s", latestDeg[0], latestDeg[1], latestDeg[2]));
            }
        }

        @Override public void onAccuracyChanged(Sensor sensor, int accuracy) {}
    };

    private ImuBridge() {}

    /** A sample arrived from the sensor (or from the debug injector), rad/s. */
    private static void store(float gxRad, float gyRad, float gzRad) {
        double scale = 180.0 / Math.PI;  // Android reports rad/s, the firmware wants deg/s
        synchronized (lock) {
            latestDeg[0] = (float) (gxRad * scale);
            latestDeg[1] = (float) (gyRad * scale);
            latestDeg[2] = (float) (gzRad * scale);
            sequence++;
        }
    }

    static void init(Context ctx) {
        if (sensorManager != null) return;
        try {
            Context app = ctx.getApplicationContext();
            sensorManager = (SensorManager) app.getSystemService(Context.SENSOR_SERVICE);
            if (sensorManager != null) {
                gyroscope = sensorManager.getDefaultSensor(Sensor.TYPE_GYROSCOPE);
                if (gyroscope == null) gyroscope = sensorManager.getDefaultSensor(Sensor.TYPE_GYROSCOPE_UNCALIBRATED);
            }
            Log.i(TAG, "gyroscope: " + (gyroscope != null ? gyroscope.getName() : "none"));
            // Debug builds only: let a host inject a rotation-rate sample with
            //   adb shell am broadcast -a com.crosspoint.reader.GYRO_SAMPLE --ef gx 400 --ef gy 0 --ef gz 0
            // (values in deg/s) so the tilt page-turn path can be exercised
            // without physically turning the phone.
            if ((app.getApplicationInfo().flags & android.content.pm.ApplicationInfo.FLAG_DEBUGGABLE) != 0) {
                android.content.IntentFilter filter = new android.content.IntentFilter("com.crosspoint.reader.GYRO_SAMPLE");
                android.content.BroadcastReceiver injector = new android.content.BroadcastReceiver() {
                    @Override public void onReceive(Context context, android.content.Intent intent) {
                        if (intent == null || !intent.hasExtra("gx")) return;
                        boolean wasListening;
                        synchronized (lock) { wasListening = listening; }
                        if (!wasListening) return;  // sensor would be off
                        float gx = intent.getFloatExtra("gx", 0f);
                        float gy = intent.getFloatExtra("gy", 0f);
                        float gz = intent.getFloatExtra("gz", 0f);
                        synchronized (lock) { holdRealSamples = true; }
                        store((float) Math.toRadians(gx), (float) Math.toRadians(gy), (float) Math.toRadians(gz));
                        Log.i(TAG, "injected gyro sample gx=" + gx + " gy=" + gy + " gz=" + gz + " dps");
                    }
                };
                try {
                    app.registerReceiver(injector, filter, Context.RECEIVER_EXPORTED);
                } catch (Throwable t) {
                    Log.w(TAG, "debug injector registration failed", t);
                }
            }
        } catch (Throwable t) {
            Log.w(TAG, "sensor init failed", t);
        }
    }

    static boolean hasGyroscope() {
        return gyroscope != null;
    }

    /** Starts sampling. Called on the firmware thread through JNI. */
    static boolean enable() {
        synchronized (lock) {
            wakeRequested = true;
            if (listening || sensorManager == null || gyroscope == null) return gyroscope != null;
            try {
                listening = sensorManager.registerListener(listener, gyroscope, SensorManager.SENSOR_DELAY_GAME);
                if (listening) {
                    latestDeg[0] = latestDeg[1] = latestDeg[2] = 0f;
                    sequence = 0;
                    consumedSequence = 0;
                    loggedFirstSample = false;
                    holdRealSamples = false;
                    Log.i(TAG, "gyroscope sampling on (" + gyroscope.getName() + ")");
                }
            } catch (Throwable t) {
                Log.w(TAG, "registerListener failed", t);
            }
            return listening;
        }
    }

    static void disable() {
        synchronized (lock) {
            wakeRequested = false;
            if (!listening || sensorManager == null) return;
            try {
                sensorManager.unregisterListener(listener);
            } catch (Throwable t) {
                Log.w(TAG, "unregisterListener failed", t);
            }
            listening = false;
            Log.i(TAG, "gyroscope sampling off");
        }
    }

    /** True when a sample newer than the last consumed one exists. */
    static boolean poll() {
        synchronized (lock) {
            return sequence != consumedSequence;
        }
    }

    /**
     * Angular rates of the newest sample in deg/s. Call after poll() returned
     * true: sampleX() takes a snapshot and marks the sample consumed, so
     * sampleY()/sampleZ() always belong to the same reading.
     */
    static float sampleX() {
        synchronized (lock) {
            snap[0] = latestDeg[0];
            snap[1] = latestDeg[1];
            snap[2] = latestDeg[2];
            consumedSequence = sequence;
            holdRealSamples = false;  // the injected sample has been consumed
            return snap[0];
        }
    }

    static float sampleY() {
        synchronized (lock) {
            return snap[1];
        }
    }

    static float sampleZ() {
        synchronized (lock) {
            return snap[2];
        }
    }

    /** Release the sensor when the activity is destroyed. */
    static void shutdown() {
        disable();
    }
}
