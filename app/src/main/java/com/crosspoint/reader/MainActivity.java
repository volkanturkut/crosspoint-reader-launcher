package com.crosspoint.reader;

import android.app.Activity;
import android.app.role.RoleManager;
import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.ColorMatrix;
import android.graphics.ColorMatrixColorFilter;
import android.graphics.Paint;
import android.graphics.Rect;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.util.Log;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.View;
import android.view.WindowManager;

/**
 * Single-activity host for the CrossPoint Reader firmware.
 *
 * The firmware itself (upstream ActivityManager, HomeActivity, Library,
 * EpubReaderActivity, settings, ...) renders into an 800x480 1-bit (-ish)
 * framebuffer on a native thread. This activity presents that framebuffer on
 * the phone display (rotated to 480x800 and scaled), forwards touch and key
 * input to the native side and holds the HOME role.
 */
public class MainActivity extends Activity {
    static final String TAG = "CrossPoint";

    static MainActivity instance;

    ReaderView readerView;
    final Handler mainHandler = new Handler(Looper.getMainLooper());
    private BroadcastReceiver batteryReceiver;
    private BroadcastReceiver screenReceiver;
    private BroadcastReceiver pinchReceiver;  // debug builds: PINCH injector
    private static volatile boolean keepAwake = true;

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        instance = this;
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_FULLSCREEN);
        applyKeepAwake();
        readerView = new ReaderView(this);
        setContentView(readerView);
        hideSystemBars();
        readerView.setOnApplyWindowInsetsListener((v, insets) -> {
            hideSystemBars();
            return insets;
        });
        WifiBridge.init(this);
        ImuBridge.init(this);
        BrightnessBridge.init(this);
        HapticBridge.init(this);
        ApkInstallBridge.init(this);
        BleBridge.init(this);
        requestBlePermissionsIfNeeded();
        registerScreenReceiver();
        registerDebugPinchInjector();
        startBatteryUpdates();
        NativeBridge.start(this);
        requestHomeRoleIfNeeded();
        handleIntent(getIntent());
    }

    /** Android 12+: BLE scan/connect need runtime permissions (used by the BLE page turner). */
    private void requestBlePermissionsIfNeeded() {
        if (Build.VERSION.SDK_INT < 31) return;
        try {
            String[] needed = new String[]{
                    android.Manifest.permission.BLUETOOTH_SCAN,
                    android.Manifest.permission.BLUETOOTH_CONNECT};
            boolean missing = false;
            for (String p : needed) {
                if (checkSelfPermission(p) != android.content.pm.PackageManager.PERMISSION_GRANTED) missing = true;
            }
            if (missing) requestPermissions(needed, 2003);
        } catch (Throwable t) {
            Log.w(TAG, "BLE permission request failed", t);
        }
    }

    // ------------------------------------------------------------ sleep / screen
    /**
     * The firmware's auto-sleep (Settings -> System -> Sleep Timeout) asks for
     * the screen to go off via setKeepAwakeStatic(false); Android's own display
     * timeout then turns the panel off. Any later touch/key or the power button
     * wakes the screen and the firmware resumes.
     */
    private void applyKeepAwake() {
        if (getWindow() == null) return;
        if (keepAwake) {
            getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        } else {
            getWindow().clearFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        }
    }

    public static void setKeepAwakeStatic(boolean on) {
        keepAwake = on;
        MainActivity a = instance;
        if (a != null) a.runOnUiThread(a::applyKeepAwake);
    }

    /**
     * Debug builds only: lets a host inject a pinch scale so the reader's
     * font-size step can be tested without a two-finger touch:
     *   adb shell am broadcast -a com.crosspoint.reader.PINCH --ef scale 1.3
     */
    private void registerDebugPinchInjector() {
        try {
            if ((getApplicationInfo().flags & android.content.pm.ApplicationInfo.FLAG_DEBUGGABLE) == 0) return;
            BroadcastReceiver pinch = new BroadcastReceiver() {
                @Override public void onReceive(Context context, Intent intent) {
                    if (intent == null) return;
                    if ("com.crosspoint.reader.PINCH_POINTS".equals(intent.getAction())) {
                        // Two contacts' start/end points (normalised on the frame):
                        // exercises the native classifyPinch() used by real multi-touch.
                        NativeBridge.postPinch(intent.getFloatExtra("s1x", 0), intent.getFloatExtra("s1y", 0),
                                intent.getFloatExtra("s2x", 0), intent.getFloatExtra("s2y", 0),
                                intent.getFloatExtra("e1x", 0), intent.getFloatExtra("e1y", 0),
                                intent.getFloatExtra("e2x", 0), intent.getFloatExtra("e2y", 0));
                        return;
                    }
                    if (!intent.hasExtra("scale")) return;
                    float scale = intent.getFloatExtra("scale", 1f);
                    Log.i(TAG, "debug pinch inject scale=" + scale);
                    NativeBridge.injectPinch(scale);
                }
            };
            IntentFilter pf = new IntentFilter("com.crosspoint.reader.PINCH");
            pf.addAction("com.crosspoint.reader.PINCH_POINTS");
            pinchReceiver = pinch;
            registerReceiver(pinch, pf, Context.RECEIVER_EXPORTED);
        } catch (Throwable t) {
            Log.w(TAG, "pinch injector registration failed", t);
        }
    }

    private void registerScreenReceiver() {
        screenReceiver = new BroadcastReceiver() {
            @Override public void onReceive(Context context, Intent intent) {
                final boolean on = Intent.ACTION_SCREEN_ON.equals(intent.getAction());
                NativeBridge.nativeScreenState(on);
            }
        };
        IntentFilter f = new IntentFilter();
        f.addAction(Intent.ACTION_SCREEN_OFF);
        f.addAction(Intent.ACTION_SCREEN_ON);
        registerReceiver(screenReceiver, f);
    }

    // ------------------------------------------------------------ battery
    private void startBatteryUpdates() {
        final android.os.BatteryManager bm =
                (android.os.BatteryManager) getSystemService(Context.BATTERY_SERVICE);
        if (bm != null) {
            int pct = bm.getIntProperty(android.os.BatteryManager.BATTERY_PROPERTY_CAPACITY);
            if (pct >= 0) NativeBridge.setBattery(pct);
        }
        final Intent sticky = registerReceiver(null, new IntentFilter(Intent.ACTION_BATTERY_CHANGED));
        if (sticky != null) {
            int level = sticky.getIntExtra(android.os.BatteryManager.EXTRA_LEVEL, -1);
            int scale = sticky.getIntExtra(android.os.BatteryManager.EXTRA_SCALE, 100);
            if (level >= 0 && scale > 0) NativeBridge.setBattery(Math.round(level * 100f / scale));
        }
        batteryReceiver = new BroadcastReceiver() {
            @Override public void onReceive(Context context, Intent intent) {
                int level = intent.getIntExtra(android.os.BatteryManager.EXTRA_LEVEL, -1);
                int scale = intent.getIntExtra(android.os.BatteryManager.EXTRA_SCALE, 100);
                if (level >= 0 && scale > 0) NativeBridge.setBattery(Math.round(level * 100f / scale));
            }
        };
        registerReceiver(batteryReceiver, new IntentFilter(Intent.ACTION_BATTERY_CHANGED));
    }

    /** Immersive sticky mode: the 480x800 frame should fill the whole panel. */
    @SuppressWarnings("deprecation")
    private void hideSystemBars() {
        getWindow().getDecorView().setSystemUiVisibility(
                View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY
                        | View.SYSTEM_UI_FLAG_FULLSCREEN
                        | View.SYSTEM_UI_FLAG_HIDE_NAVIGATION
                        | View.SYSTEM_UI_FLAG_LAYOUT_STABLE
                        | View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN
                        | View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION);
    }

    @Override
    public void onWindowFocusChanged(boolean hasFocus) {
        super.onWindowFocusChanged(hasFocus);
        if (hasFocus) hideSystemBars();
    }

    @Override
    protected void onNewIntent(Intent intent) {
        super.onNewIntent(intent);
        handleIntent(intent);
    }

    private void handleIntent(Intent intent) {
        if (intent == null) return;
        if (Intent.ACTION_MAIN.equals(intent.getAction())) {
            // Home pressed or launcher started: ask the firmware to show Home.
            NativeBridge.postKey(NativeBridge.KEY_HOME, true);
            NativeBridge.postKey(NativeBridge.KEY_HOME, false);
        }
    }

    private void requestHomeRoleIfNeeded() {
        if (Build.VERSION.SDK_INT >= 29) {
            RoleManager rm = (RoleManager) getSystemService(Context.ROLE_SERVICE);
            if (rm != null && rm.isRoleAvailable(RoleManager.ROLE_HOME) && !rm.isRoleHeld(RoleManager.ROLE_HOME)) {
                try {
                    startActivity(rm.createRequestRoleIntent(RoleManager.ROLE_HOME));
                } catch (Exception e) {
                    Log.w(TAG, "HOME role request failed", e);
                }
            }
        }
    }

    @Override
    protected void onResume() {
        super.onResume();
        instance = this;
        NativeBridge.setForeground(true);
        BrightnessBridge.reapply();
        StorageBridge.onResume();
        if (readerView != null) readerView.invalidate();
    }

    @Override
    protected void onPause() {
        NativeBridge.setForeground(false);
        super.onPause();
    }

    @Override
    protected void onDestroy() {
        if (batteryReceiver != null) {
            try {
                unregisterReceiver(batteryReceiver);
            } catch (Exception e) {
                Log.w(TAG, "battery receiver unregister failed", e);
            }
            batteryReceiver = null;
        }
        if (screenReceiver != null) {
            try {
                unregisterReceiver(screenReceiver);
            } catch (Exception e) {
                Log.w(TAG, "screen receiver unregister failed", e);
            }
            screenReceiver = null;
        }
        if (pinchReceiver != null) {
            try {
                unregisterReceiver(pinchReceiver);
            } catch (Exception e) {
                Log.w(TAG, "pinch receiver unregister failed", e);
            }
            pinchReceiver = null;
        }
        if (instance == this) instance = null;
        super.onDestroy();
    }

    @Override
    public boolean onKeyDown(int keyCode, KeyEvent event) {
        if (NativeBridge.onKeyEvent(keyCode, true, event)) return true;
        return super.onKeyDown(keyCode, event);
    }

    @Override
    public boolean onKeyUp(int keyCode, KeyEvent event) {
        if (NativeBridge.onKeyEvent(keyCode, false, event)) return true;
        return super.onKeyUp(keyCode, event);
    }

    @Override
    public void onBackPressed() {
        // Back is forwarded to the firmware as its Back button (key events arrive
        // through onKeyDown/onKeyUp as well; this covers gesture navigation).
    }

    @Override
    public void onRequestPermissionsResult(int requestCode, String[] permissions, int[] grantResults) {
        super.onRequestPermissionsResult(requestCode, permissions, grantResults);
        WifiBridge.onPermissionsResult();
    }

    @Override
    protected void onActivityResult(int requestCode, int resultCode, Intent data) {
        super.onActivityResult(requestCode, resultCode, data);
        ApkInstallBridge.onActivityResult(requestCode, resultCode, data);
    }

    /** Called by BrightnessBridge after the window brightness / warmth changed. */
    void onLightChanged() {
        if (readerView != null) readerView.invalidate();
    }

    /** Called from native when a new firmware frame is ready. */
    public void onFrameReady() {
        if (readerView != null) readerView.invalidate();
    }

    public void postFrameReady() {
        mainHandler.post(this::onFrameReady);
    }

    /** Called from any native thread when the firmware refreshed the framebuffer. */
    public static void postFrameReadyStatic() {
        MainActivity a = instance;
        if (a != null) a.postFrameReady();
    }

    /** Software-drawn surface view presenting the firmware framebuffer. */
    static class ReaderView extends View {
        final Paint paint = new Paint();
        final Rect dst = new Rect();       // draw rect in the view (before rotation)
        final android.graphics.Matrix drawMatrix = new android.graphics.Matrix();
        final android.graphics.Matrix touchMatrix = new android.graphics.Matrix();
        Bitmap frame; // logical frame (portrait or landscape) filled by native
        float appliedWarmth = -1f;
        int appliedBg = Color.WHITE;
        int appliedOrientation = -1;
        int appliedFrameW = -1, appliedFrameH = -1;

        ReaderView(Context context) {
            super(context);
            setBackgroundColor(Color.WHITE);
            // The firmware panel is sized to this screen's aspect ratio; bilinear
            // filtering hides the 1.2-2.25x upscaling of the 480px-wide frame.
            paint.setFilterBitmap(true);
            paint.setAntiAlias(false);
            setOnTouchListener((v, ev) -> onReaderTouch(ev));
        }

        // ---- touch & two-finger pinch -------------------------------------------
        // Single-finger gestures are forwarded as one contact. When a second finger
        // lands, the firmware's single-contact state is cancelled and the two
        // contacts are tracked; on release nativePinch() classifies the gesture
        // (SDK classifyPinch) and the reader steps the font size up/down.
        private boolean pinching = false;
        private final float[] pinchStart = new float[4];  // x1,y1,x2,y2 normalised on the frame
        private final float[] pinchLast = new float[4];
        private final float[] tmpNorm = new float[2];

        /** View coordinates of pointer `index` mapped to the logical frame, normalised 0..1. */
        private void toFrame(MotionEvent ev, int index, float[] out) {
            float[] pt = {ev.getX(index), ev.getY(index)};
            touchMatrix.mapPoints(pt);
            float x = (pt[0] - dst.left) / Math.max(1, dst.width());
            float y = (pt[1] - dst.top) / Math.max(1, dst.height());
            out[0] = Math.max(0f, Math.min(1f, x));
            out[1] = Math.max(0f, Math.min(1f, y));
        }

        private void postContact(int nativeAction) {
            NativeBridge.postTouch(nativeAction, tmpNorm[0], tmpNorm[1]);
        }

        private boolean onReaderTouch(MotionEvent ev) {
            final int action = ev.getActionMasked();
            switch (action) {
                case MotionEvent.ACTION_DOWN:
                    pinching = false;
                    toFrame(ev, 0, tmpNorm);
                    postContact(NativeBridge.TOUCH_DOWN);
                    return true;
                case MotionEvent.ACTION_POINTER_DOWN:
                    if (!pinching && ev.getPointerCount() == 2) {
                        pinching = true;
                        // Cancel the single contact so pointer 0's movement is not
                        // taken as a swipe / long press / tap by the firmware.
                        toFrame(ev, 0, tmpNorm);
                        postContact(NativeBridge.TOUCH_CANCEL);
                        toFrame(ev, 0, tmpNorm);
                        pinchStart[0] = tmpNorm[0];
                        pinchStart[1] = tmpNorm[1];
                        toFrame(ev, 1, tmpNorm);
                        pinchStart[2] = tmpNorm[0];
                        pinchStart[3] = tmpNorm[1];
                        System.arraycopy(pinchStart, 0, pinchLast, 0, 4);
                    }
                    return true;
                case MotionEvent.ACTION_MOVE:
                    if (pinching) {
                        if (ev.getPointerCount() >= 2) {
                            toFrame(ev, 0, tmpNorm);
                            pinchLast[0] = tmpNorm[0];
                            pinchLast[1] = tmpNorm[1];
                            toFrame(ev, 1, tmpNorm);
                            pinchLast[2] = tmpNorm[0];
                            pinchLast[3] = tmpNorm[1];
                        }
                        return true;
                    }
                    toFrame(ev, 0, tmpNorm);
                    postContact(NativeBridge.TOUCH_MOVE);
                    return true;
                case MotionEvent.ACTION_POINTER_UP:
                    if (pinching && ev.getPointerCount() == 2) {
                        // Record both contacts at release: the one lifting (actionIndex)
                        // and the one staying down (the other index).
                        final int up = ev.getActionIndex();
                        final int stay = up == 0 ? 1 : 0;
                        toFrame(ev, up, tmpNorm);
                        pinchLast[0] = tmpNorm[0];
                        pinchLast[1] = tmpNorm[1];
                        toFrame(ev, stay, tmpNorm);
                        pinchLast[2] = tmpNorm[0];
                        pinchLast[3] = tmpNorm[1];
                        NativeBridge.postPinch(pinchStart[0], pinchStart[1], pinchStart[2], pinchStart[3],
                                pinchLast[0], pinchLast[1], pinchLast[2], pinchLast[3]);
                    }
                    return true;
                case MotionEvent.ACTION_UP:
                    if (pinching) {
                        pinching = false;  // end of the two-finger gesture: no tap/swipe
                        return true;
                    }
                    toFrame(ev, 0, tmpNorm);
                    postContact(NativeBridge.TOUCH_UP);
                    return true;
                case MotionEvent.ACTION_CANCEL:
                    pinching = false;
                    toFrame(ev, 0, tmpNorm);
                    postContact(NativeBridge.TOUCH_CANCEL);
                    return true;
                default:
                    return true;
            }
        }

        /** Fits the logical frame into the view and sets the rotation for landscape modes. */
        private void updateGeometry(int w, int h) {
            final int fw = Math.max(1, NativeBridge.frameWidth);
            final int fh = Math.max(1, NativeBridge.frameHeight);
            final int orient = NativeBridge.frameOrientation;
            final boolean landscape = (orient == 1 || orient == 3);
            // Area available to the unrotated frame; landscape frames are rotated 90
            // degrees to lie along the phone's long side (turn the phone to read).
            final int availW = landscape ? h : w;
            final int availH = landscape ? w : h;
            final float aspect = fh / (float) fw;
            int dw = availW;
            int dh = Math.round(availW * aspect);
            // The native frame height is rounded to a multiple of 8 (480x984 for a
            // 1080x2220 screen), leaving a 3 px sliver at top and bottom. Absorb
            // that rounding gap so the frame covers the whole panel (a 0.3 %
            // scale difference, invisible) instead of showing background bars
            // that stayed white in night mode.
            if (Math.abs(dh - availH) <= 8) dh = availH;
            if (dh > availH) {
                dh = availH;
                dw = Math.round(availH / aspect);
                if (Math.abs(dw - availW) <= 8) dw = availW;
            }
            int left = (w - dw) / 2;
            int top = (h - dh) / 2;
            dst.set(left, top, left + dw, top + dh);
            drawMatrix.reset();
            touchMatrix.reset();
            if (landscape) {
                final float rot = (orient == 1) ? 90f : -90f;
                drawMatrix.setRotate(rot, w / 2f, h / 2f);
                touchMatrix.setRotate(-rot, w / 2f, h / 2f);
            }
            appliedOrientation = orient;
            appliedFrameW = fw;
            appliedFrameH = fh;
        }

        @Override
        protected void onSizeChanged(int w, int h, int oldw, int oldh) {
            super.onSizeChanged(w, h, oldw, oldh);
            updateGeometry(w, h);
        }

        @Override
        protected void onDraw(Canvas canvas) {
            // Letterbox bars (devices whose aspect differs from the frame) match
            // the page polarity: white paper normally, black in night mode.
            if (NativeBridge.isRunning()) {
                final int bg = NativeBridge.isInverted() ? Color.BLACK : Color.WHITE;
                if (bg != appliedBg) {
                    appliedBg = bg;
                    setBackgroundColor(bg);
                }
            }
            // Warmth: the firmware's frontlight colour temperature drives an
            // amber tint over the page (0 = neutral, 100 = strongest warm).
            final float warm = BrightnessBridge.warmthPercent() / 100f;
            if (warm != appliedWarmth) {
                appliedWarmth = warm;
                if (warm <= 0.001f) {
                    paint.setColorFilter(null);
                } else {
                    final float r = 1f + 0.10f * warm;
                    final float g = 1f - 0.06f * warm;
                    final float b = 1f - 0.50f * warm;
                    ColorMatrix cm = new ColorMatrix(new float[]{
                            r, 0, 0, 0, 0,
                            0, g, 0, 0, 0,
                            0, 0, b, 0, 0,
                            0, 0, 0, 1, 0});
                    paint.setColorFilter(new ColorMatrixColorFilter(cm));
                }
            }
            if (NativeBridge.isRunning()) {
                // The reader's Orientation menu can switch to landscape/upside-down
                // while running: pick up new frame geometry from native.
                NativeBridge.refreshFrameGeometry();
                if (appliedOrientation != NativeBridge.frameOrientation
                        || appliedFrameW != NativeBridge.frameWidth
                        || appliedFrameH != NativeBridge.frameHeight) {
                    updateGeometry(getWidth(), getHeight());
                }
                if (frame == null || frame.getWidth() != NativeBridge.frameWidth
                        || frame.getHeight() != NativeBridge.frameHeight
                        || frame.getConfig() != Bitmap.Config.RGB_565) {
                    frame = Bitmap.createBitmap(NativeBridge.frameWidth, NativeBridge.frameHeight, Bitmap.Config.RGB_565);
                }
                if (NativeBridge.copyFrame(frame)) {
                    if (NativeBridge.frameOrientation == 0 || NativeBridge.frameOrientation == 2) {
                        canvas.drawBitmap(frame, null, dst, paint);
                    } else {
                        canvas.save();
                        canvas.concat(drawMatrix);
                        canvas.drawBitmap(frame, null, dst, paint);
                        canvas.restore();
                    }
                    return;
                }
            }
            // Placeholder while the firmware is not running yet.
            canvas.drawColor(Color.WHITE);
            Paint p = new Paint();
            p.setColor(Color.BLACK);
            p.setTextSize(64);
            p.setTextAlign(Paint.Align.CENTER);
            canvas.drawText("CrossPoint", canvas.getWidth() / 2f, canvas.getHeight() / 2f, p);
        }
    }
}
