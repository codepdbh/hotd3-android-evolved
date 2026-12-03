package com.codepdbh.hotd3evolved;

import android.app.AlertDialog;
import android.content.Intent;
import android.content.pm.ActivityInfo;
import android.content.res.ColorStateList;
import android.graphics.Insets;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.graphics.drawable.RippleDrawable;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.view.Gravity;
import android.view.MotionEvent;
import android.view.View;
import android.view.Window;
import android.view.WindowManager;
import android.view.WindowInsets;
import android.view.WindowInsetsController;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.TextView;

import org.libsdl.app.SDLActivity;

/**
 * The game: SDL3's activity running libmain.so (the recompiled hod3pc.exe on win32hle, Direct3D 8 on OpenGL ES 3).
 * A finger on the picture aims and shoots; a second finger reloads. Buttons on the right, held while touched:
 * pause (II), reload (R) and START (continue, start, the menus' accept). Touches on them never reach the game.
 * Holding II asks whether to leave for the launcher (the game itself has no way out to Android).
 */
public final class GameActivity extends SDLActivity {
    static final String EXTRA_BUTTON_SIZE = "button_size";    // dp, default 60
    static final String EXTRA_BUTTON_ALPHA = "button_alpha";  // percent, default 70
    static final String EXTRA_SHOW_BUTTONS = "show_buttons";
    static final String EXTRA_ARGS = "args";                  // the native main's arguments (LauncherActivity)

    private static native void nativeButton(int which, boolean down);
    private static final int HOLD_TO_EXIT_MS = 800;
    private final Handler handler = new Handler(Looper.getMainLooper());
    private AlertDialog exitDialog;

    @Override
    protected String[] getLibraries() {
        return new String[] {"SDL3", "main"};
    }

    @Override
    protected String[] getArguments() {
        String[] args = getIntent().getStringArrayExtra(EXTRA_ARGS);
        return args != null ? args : new String[0];
    }

    @Override
    public void setOrientationBis(int w, int h, boolean resizable, String hint) {
        setRequestedOrientation(ActivityInfo.SCREEN_ORIENTATION_SENSOR_LANDSCAPE);
    }

    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        if (isFinishing()) return;
        getWindow().getDecorView().post(this::hideSystemBars);
        if (!getIntent().getBooleanExtra(EXTRA_SHOW_BUTTONS, true)) return;
        int size = dp(getIntent().getIntExtra(EXTRA_BUTTON_SIZE, 60));
        LinearLayout column = new LinearLayout(this);
        column.setOrientation(LinearLayout.VERTICAL);
        column.setAlpha(getIntent().getIntExtra(EXTRA_BUTTON_ALPHA, 70) / 100f);
        addButton(column, "II", getString(R.string.pause), 2, size, 18);
        addButton(column, "R", getString(R.string.reload), 0, size, 18);
        addButton(column, "START", "Start", 1, size, 12);
        FrameLayout.LayoutParams params = new FrameLayout.LayoutParams(FrameLayout.LayoutParams.WRAP_CONTENT,
                FrameLayout.LayoutParams.WRAP_CONTENT, Gravity.RIGHT | Gravity.CENTER_VERTICAL);
        int margin = dp(14);
        params.rightMargin = margin;
        addContentView(column, params);
        column.setOnApplyWindowInsetsListener((view, insets) -> {
            Insets safe = insets.getInsets(WindowInsets.Type.systemBars() | WindowInsets.Type.displayCutout());
            if (params.rightMargin != margin + safe.right) {
                params.rightMargin = margin + safe.right;
                view.setLayoutParams(params);
            }
            return insets;
        });
    }

    private void addButton(LinearLayout column, String label, String description, int which, int size, int textSp) {
        TextView b = new TextView(this);
        b.setText(label);
        b.setContentDescription(description);
        b.setTextColor(0xFFF4EDE6);
        b.setTextSize(textSp);
        b.setTypeface(Typeface.DEFAULT_BOLD);
        b.setGravity(Gravity.CENTER);
        GradientDrawable circle = new GradientDrawable();
        circle.setShape(GradientDrawable.OVAL);
        circle.setColor(0xCC1A0E0E);
        circle.setStroke(dp(2), 0xFFB3272A);
        b.setBackground(new RippleDrawable(ColorStateList.valueOf(0x55FFFFFF), circle, null));
        Runnable askExit = this::askExit;
        b.setOnTouchListener((v, e) -> {
            int a = e.getActionMasked();
            if (a == MotionEvent.ACTION_DOWN) {
                v.setPressed(true);
                nativeButton(which, true);
                if (which == 2) handler.postDelayed(askExit, HOLD_TO_EXIT_MS);
            } else if (a == MotionEvent.ACTION_UP || a == MotionEvent.ACTION_CANCEL) {
                handler.removeCallbacks(askExit);
                v.setPressed(false);
                nativeButton(which, false);
                if (a == MotionEvent.ACTION_UP) v.performClick();
            }
            return true;
        });
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(size, size);
        lp.topMargin = dp(12);
        column.addView(b, lp);
    }

    /** Back to the launcher: the game runs in its own process (:game), which simply ends. */
    private void askExit() {
        if (exitDialog != null && exitDialog.isShowing()) return;
        exitDialog = new AlertDialog.Builder(this, android.R.style.Theme_DeviceDefault_Dialog_Alert)
                .setTitle(R.string.exit_title)
                .setMessage(R.string.exit_message)
                .setPositiveButton(R.string.exit_yes, (d, w) -> {
                    startActivity(new Intent(this, LauncherActivity.class).addFlags(Intent.FLAG_ACTIVITY_CLEAR_TOP));
                    finishAndRemoveTask();
                    handler.postDelayed(() -> android.os.Process.killProcess(android.os.Process.myPid()), 300);
                })
                .setNegativeButton(R.string.exit_no, null)
                .setOnDismissListener(d -> hideSystemBars())
                .create();
        exitDialog.show();
    }

    @Override
    public void onWindowFocusChanged(boolean focused) {
        super.onWindowFocusChanged(focused);
        if (focused && !isFinishing()) hideSystemBars();
    }

    private void hideSystemBars() {
        Window w = getWindow();
        WindowManager.LayoutParams attrs = w.getAttributes();
        int cutoutMode = Build.VERSION.SDK_INT >= 30 ? WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_ALWAYS
                : WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES;
        if (attrs.layoutInDisplayCutoutMode != cutoutMode) {
            attrs.layoutInDisplayCutoutMode = cutoutMode;
            w.setAttributes(attrs);
        }
        if (Build.VERSION.SDK_INT >= 30) {
            w.setDecorFitsSystemWindows(false);
            WindowInsetsController c = w.getInsetsController();
            if (c != null) {
                c.setSystemBarsBehavior(WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE);
                c.hide(WindowInsets.Type.systemBars());
            }
        } else {
            w.getDecorView().setSystemUiVisibility(View.SYSTEM_UI_FLAG_FULLSCREEN | View.SYSTEM_UI_FLAG_HIDE_NAVIGATION
                    | View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY | View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN
                    | View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION | View.SYSTEM_UI_FLAG_LAYOUT_STABLE);
        }
    }

    private int dp(int v) {
        return Math.round(v * getResources().getDisplayMetrics().density);
    }
}
