package com.codepdbh.hotd3evolved;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.ActivityNotFoundException;
import android.content.ClipData;
import android.content.ClipboardManager;
import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;
import android.content.res.ColorStateList;
import android.content.res.Configuration;
import android.graphics.Insets;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.graphics.drawable.RippleDrawable;
import android.net.Uri;
import android.os.Bundle;
import android.provider.DocumentsContract;
import android.util.Log;
import android.view.Gravity;
import android.view.View;
import android.view.WindowInsets;
import android.widget.AdapterView;
import android.widget.ArrayAdapter;
import android.widget.Button;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.SeekBar;
import android.widget.Spinner;
import android.widget.Switch;
import android.widget.TextView;
import android.widget.Toast;

import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.Locale;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;
import java.util.concurrent.atomic.AtomicBoolean;

/**
 * The Android Evolved launcher: import the player's own game files (Storage Access Framework), the settings the
 * original Windows launcher had (language) plus this port's (picture, touch buttons), diagnostics, and Play.
 */
public final class LauncherActivity extends Activity {
    private static final int PICK_GAME_FOLDER = 1;
    private static final String PREFS = "launcher";
    private static final String UI_LANGUAGE = "ui_language";
    private static final String GAME_LANGUAGE = "game_language";
    private static final String ASPECT = "aspect";
    private static final String RESOLUTION = "resolution";
    private static final String ANTIALIAS = "antialias";
    /* the internal height (--height): automatic (the screen's own up to 1080, stepping down when the GPU can't keep up),
     * the screen's own, Full HD, HD, the original 480 */
    private static final String[] RESOLUTIONS = {"0", "-1", "1080", "720", "480"};
    private static final String[] ANTIALIASES = {"4", "2", "-1"};   /* MSAA samples (--msaa), -1 = off */
    private static final String BUTTONS = "show_buttons";
    private static final String BUTTON_SIZE = "button_size";
    private static final String BUTTON_ALPHA = "button_alpha";
    private static final String[] UI_LANGUAGES = {"es", "en"};
    private static final String[] ASPECTS = {"stretch", "4:3"};
    private static final int TEXT = 0xFFF6EEE8;
    private static final int MUTED = 0xFFB9ACA6;
    private static final int RED = 0xFFC62A2E;
    private static final int GREEN = 0xFF8FD08A;
    private static final int EDGE = 0xFF4A2B2B;

    private final ExecutorService worker = Executors.newSingleThreadExecutor();
    private final AtomicBoolean cancel = new AtomicBoolean();
    private SharedPreferences prefs;
    private Path files;
    private Button play;
    private TextView filesStatus;
    private TextView lastError;
    private AlertDialog progress;
    private int uiLanguage;

    @Override
    protected void attachBaseContext(Context base) {
        String saved = base.getSharedPreferences(PREFS, MODE_PRIVATE).getString(UI_LANGUAGE, null);
        if (saved == null) saved = Locale.getDefault().getLanguage().equals("es") ? "es" : "en";
        uiLanguage = "en".equals(saved) ? 1 : 0;
        Configuration localized = new Configuration(base.getResources().getConfiguration());
        localized.setLocale(Locale.forLanguageTag(UI_LANGUAGES[uiLanguage]));
        super.attachBaseContext(base.createConfigurationContext(localized));
    }

    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        prefs = getSharedPreferences(PREFS, MODE_PRIVATE);
        files = getFilesDir().toPath();
        GameDataImport.cleanStaging(files);

        ScrollView scroll = new ScrollView(this);
        scroll.setFillViewport(true);
        scroll.setBackground(new GradientDrawable(GradientDrawable.Orientation.TL_BR,
                new int[]{0xFF2A1212, 0xFF120B0C, 0xFF070707}));
        FrameLayout container = new FrameLayout(this);
        scroll.addView(container, new ScrollView.LayoutParams(-1, -2));
        LinearLayout panel = new LinearLayout(this);
        panel.setOrientation(LinearLayout.VERTICAL);
        panel.setPadding(0, dp(24), 0, dp(24));
        FrameLayout.LayoutParams centered = new FrameLayout.LayoutParams(-1, -2, Gravity.TOP | Gravity.CENTER_HORIZONTAL);
        container.addView(panel, centered);
        container.addOnLayoutChangeListener((v, l, t, r, b, ol, ot, or, ob) -> {
            int width = Math.min(dp(560), r - l - v.getPaddingLeft() - v.getPaddingRight());
            if (width > 0 && centered.width != width) {
                centered.width = width;
                panel.setLayoutParams(centered);
            }
        });
        int gutter = dp(20);
        container.setPadding(gutter, 0, gutter, 0);
        container.setOnApplyWindowInsetsListener((view, insets) -> {
            Insets safe = insets.getInsets(WindowInsets.Type.systemBars() | WindowInsets.Type.displayCutout());
            view.setPadding(gutter + safe.left, safe.top, gutter + safe.right, safe.bottom);
            return insets;
        });

        TextView title = text(getString(R.string.title), 26, TEXT);
        title.setTypeface(Typeface.create("sans-serif-condensed", Typeface.BOLD));
        title.setGravity(Gravity.CENTER);
        addRow(panel, title, 4);
        TextView edition = text("ANDROID EVOLVED", 12, RED);
        edition.setLetterSpacing(0.24f);
        edition.setTypeface(Typeface.DEFAULT_BOLD);
        edition.setGravity(Gravity.CENTER);
        addRow(panel, edition, 2);

        play = action(getString(R.string.play), true);
        play.setOnClickListener(v -> launch());
        addRow(panel, play, 20);

        // game files
        LinearLayout data = card();
        data.addView(heading(R.string.files));
        filesStatus = text("", 14, MUTED);
        addRow(data, filesStatus, 6);
        Button importGame = action(getString(R.string.import_game), false);
        importGame.setOnClickListener(v -> pick());
        addRow(data, importGame, 8);
        addRow(data, text(getString(R.string.files_help), 12, MUTED), 8);
        addRow(panel, data, 16);

        // settings
        LinearLayout options = card();
        options.addView(heading(R.string.settings));
        Spinner ui = selector(options, R.string.ui_language, new String[]{"Español", "English"});
        ui.setSelection(uiLanguage);
        ui.setOnItemSelectedListener(new Selected(position -> {
            if (position == uiLanguage) return;
            prefs.edit().putString(UI_LANGUAGE, UI_LANGUAGES[position]).apply();
            recreate();
        }));
        // the original launcher's order (HKLM\Software\SEGA\hod3\Settings\Language)
        Spinner game = selector(options, R.string.game_language, new String[]{"English", "Français", "Italiano", "Español"});
        game.setSelection(Math.min(prefs.getInt(GAME_LANGUAGE, 0), 3));
        game.setOnItemSelectedListener(new Selected(position -> prefs.edit().putInt(GAME_LANGUAGE, position).apply()));
        Spinner aspect = selector(options, R.string.aspect, getResources().getStringArray(R.array.aspects));
        aspect.setSelection(Math.min(prefs.getInt(ASPECT, 0), ASPECTS.length - 1));
        aspect.setOnItemSelectedListener(new Selected(position -> prefs.edit().putInt(ASPECT, position).apply()));
        Spinner resolution = selector(options, R.string.resolution, getResources().getStringArray(R.array.resolutions));
        resolution.setSelection(Math.min(prefs.getInt(RESOLUTION, 0), RESOLUTIONS.length - 1));
        resolution.setOnItemSelectedListener(new Selected(position -> prefs.edit().putInt(RESOLUTION, position).apply()));
        Spinner antialias = selector(options, R.string.antialias, getResources().getStringArray(R.array.antialiases));
        antialias.setSelection(Math.min(prefs.getInt(ANTIALIAS, 0), ANTIALIASES.length - 1));
        antialias.setOnItemSelectedListener(new Selected(position -> prefs.edit().putInt(ANTIALIAS, position).apply()));

        Switch buttons = new Switch(this);
        buttons.setText(R.string.show_buttons);
        buttons.setTextColor(TEXT);
        buttons.setTextSize(15);
        buttons.setMinHeight(dp(48));
        buttons.setChecked(prefs.getBoolean(BUTTONS, true));
        buttons.setThumbTintList(ColorStateList.valueOf(RED));
        buttons.setOnCheckedChangeListener((v, on) -> prefs.edit().putBoolean(BUTTONS, on).apply());
        addRow(options, buttons, 10);
        slider(options, R.string.button_size, BUTTON_SIZE, 40, 96, 60);
        slider(options, R.string.button_alpha, BUTTON_ALPHA, 20, 100, 70);
        addRow(panel, options, 12);

        // controls
        LinearLayout controls = card();
        controls.addView(heading(R.string.controls));
        addRow(controls, text(getString(R.string.controls_help), 14, MUTED), 6);
        addRow(panel, controls, 12);

        LinearLayout more = new LinearLayout(this);
        Button diagnostics = action(getString(R.string.diagnostics), false);
        diagnostics.setOnClickListener(v -> showDiagnostics());
        Button about = action(getString(R.string.about), false);
        about.setOnClickListener(v -> showAbout());
        Button exit = action(getString(R.string.exit), false);
        exit.setOnClickListener(v -> finishAndRemoveTask());
        more.addView(diagnostics, new LinearLayout.LayoutParams(0, dp(50), 1.3f));
        LinearLayout.LayoutParams aboutParams = new LinearLayout.LayoutParams(0, dp(50), 1);
        aboutParams.setMarginStart(dp(8));
        more.addView(about, aboutParams);
        LinearLayout.LayoutParams exitParams = new LinearLayout.LayoutParams(0, dp(50), 1);
        exitParams.setMarginStart(dp(8));
        more.addView(exit, exitParams);
        addRow(panel, more, 14);
        lastError = text("", 12, 0xFFE59A8F);
        addRow(panel, lastError, 10);

        setContentView(scroll);
        refresh();
    }

    @Override
    protected void onResume() {
        super.onResume();
        if (play != null) refresh();
    }

    private void refresh() {
        worker.execute(() -> {
            boolean ready = GameDataImport.installed(files);
            String error = GameDiagnostics.lastError(this);
            runOnUiThread(() -> {
                if (isFinishing()) return;
                filesStatus.setText(ready ? R.string.files_ready : R.string.files_missing);
                filesStatus.setTextColor(ready ? GREEN : MUTED);
                play.setEnabled(ready);
                play.setText(ready ? R.string.play : R.string.play_needs_files);
                lastError.setText(error == null ? "" : getString(R.string.last_error, error));
                lastError.setVisibility(error == null ? View.GONE : View.VISIBLE);
            });
        });
    }

    // ---- launch ---------------------------------------------------------------------------------

    private void launch() {
        String aspect = ASPECTS[Math.min(prefs.getInt(ASPECT, 0), ASPECTS.length - 1)];
        int language = Math.min(prefs.getInt(GAME_LANGUAGE, 0), 3);
        String height = RESOLUTIONS[Math.min(prefs.getInt(RESOLUTION, 0), RESOLUTIONS.length - 1)];
        String msaa = ANTIALIASES[Math.min(prefs.getInt(ANTIALIAS, 0), ANTIALIASES.length - 1)];
        String[] args = {"--aspect", aspect, "--language", Integer.toString(language), "--height", height, "--msaa", msaa};
        GameDiagnostics.record(this, "Launch: aspect " + aspect + ", language " + language + ", height " + height
                + ", msaa " + msaa
                + ", buttons " + (prefs.getBoolean(BUTTONS, true) ? "on" : "off"));
        startActivity(new Intent(this, GameActivity.class)
                .putExtra(GameActivity.EXTRA_ARGS, args)
                .putExtra(GameActivity.EXTRA_SHOW_BUTTONS, prefs.getBoolean(BUTTONS, true))
                .putExtra(GameActivity.EXTRA_BUTTON_SIZE, prefs.getInt(BUTTON_SIZE, 60))
                .putExtra(GameActivity.EXTRA_BUTTON_ALPHA, prefs.getInt(BUTTON_ALPHA, 70)));
    }

    // ---- import ---------------------------------------------------------------------------------

    private void pick() {
        Intent picker = new Intent(Intent.ACTION_OPEN_DOCUMENT_TREE).addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION);
        try {
            startActivityForResult(picker, PICK_GAME_FOLDER);
        } catch (ActivityNotFoundException e) {
            Toast.makeText(this, R.string.no_picker, Toast.LENGTH_LONG).show();
        }
    }

    @Override
    protected void onActivityResult(int request, int result, Intent data) {
        super.onActivityResult(request, result, data);
        if (request != PICK_GAME_FOLDER || result != RESULT_OK || data == null || data.getData() == null) return;
        Uri uri = data.getData();
        if (!DocumentsContract.isTreeUri(uri)) return;
        runImport(uri);
    }

    private void runImport(Uri uri) {
        cancel.set(false);
        TextView message = text(getString(R.string.importing), 15, TEXT);
        message.setPadding(dp(24), dp(16), dp(24), dp(8));
        progress = new AlertDialog.Builder(this)
                .setTitle(R.string.import_game)
                .setView(message)
                .setCancelable(false)
                .setNegativeButton(android.R.string.cancel, (d, w) -> cancel.set(true))
                .show();
        worker.execute(() -> {
            try {
                java.util.function.IntConsumer step = n -> runOnUiThread(() -> message.setText(getString(R.string.copied, n)));
                int count = GameDataImport.importFolder(getContentResolver(), uri, files, cancel, step);
                GameDiagnostics.record(this, "Imported the game: " + count + " files");
                runOnUiThread(() -> finishImport(getString(R.string.import_done, count)));
            } catch (GameDataImport.Cancelled e) {
                GameDiagnostics.record(this, "Import cancelled");
                runOnUiThread(() -> finishImport(getString(R.string.import_cancelled)));
            } catch (IOException | RuntimeException e) {
                String text;
                if (e instanceof GameDataImport.Failure) {
                    GameDataImport.Failure f = (GameDataImport.Failure) e;
                    text = getString(f.message, f.arguments);
                    GameDiagnostics.record(this, "Import failed: " + getResources().getResourceEntryName(f.message));
                } else {
                    text = getString(R.string.import_error);
                    GameDiagnostics.record(this, "Import failed: " + e.getClass().getSimpleName());
                }
                Log.e("HOTD3", "Import failed", e);
                runOnUiThread(() -> {
                    finishImport(null);
                    if (isFinishing()) return;
                    new AlertDialog.Builder(this).setTitle(R.string.import_failed).setMessage(text)
                            .setNegativeButton(android.R.string.cancel, null)
                            .setPositiveButton(R.string.retry, (d, w) -> pick()).show();
                });
            }
        });
    }

    private void finishImport(String toast) {
        if (progress != null && progress.isShowing()) progress.dismiss();
        progress = null;
        if (toast != null) Toast.makeText(this, toast, Toast.LENGTH_LONG).show();
        refresh();
    }

    // ---- diagnostics / about --------------------------------------------------------------------

    private void showDiagnostics() {
        worker.execute(() -> {
            String report = GameDiagnostics.report(this);
            runOnUiThread(() -> {
                if (isFinishing()) return;
                TextView body = text(report, 11, TEXT);
                body.setTypeface(Typeface.MONOSPACE);
                body.setTextIsSelectable(true);
                body.setPadding(dp(18), dp(10), dp(18), dp(10));
                ScrollView sv = new ScrollView(this);
                sv.addView(body);
                new AlertDialog.Builder(this)
                        .setTitle(R.string.diagnostics)
                        .setView(sv)
                        .setNegativeButton(R.string.copy, (d, w) -> copy(report))
                        .setNeutralButton(R.string.save, (d, w) -> save(report))
                        .setPositiveButton(android.R.string.ok, null)
                        .show();
            });
        });
    }

    private void copy(String report) {
        ClipboardManager clipboard = getSystemService(ClipboardManager.class);
        clipboard.setPrimaryClip(ClipData.newPlainText("diagnostics", report));
        Toast.makeText(this, R.string.copied_report, Toast.LENGTH_SHORT).show();
    }

    private void save(String report) {
        java.io.File dir = getExternalFilesDir(null);
        if (dir == null) return;
        try {
            Files.write(dir.toPath().resolve("diagnostics.txt"), report.getBytes(StandardCharsets.UTF_8));
            Toast.makeText(this, getString(R.string.saved_report, "Android/data/" + getPackageName() + "/files/diagnostics.txt"),
                    Toast.LENGTH_LONG).show();
        } catch (IOException e) {
            Toast.makeText(this, R.string.import_error, Toast.LENGTH_SHORT).show();
        }
    }

    private void showAbout() {
        String version;
        try {
            version = getPackageManager().getPackageInfo(getPackageName(), 0).versionName;
        } catch (Exception e) {
            version = "?";
        }
        new AlertDialog.Builder(this)
                .setTitle(R.string.about)
                .setMessage(getString(R.string.about_text, version))
                .setPositiveButton(android.R.string.ok, null).show();
    }

    // ---- UI helpers -----------------------------------------------------------------------------

    private interface IntAction {
        void run(int position);
    }

    private static final class Selected implements AdapterView.OnItemSelectedListener {
        private final IntAction action;

        Selected(IntAction action) {
            this.action = action;
        }

        @Override
        public void onItemSelected(AdapterView<?> parent, View view, int position, long id) {
            action.run(position);
        }

        @Override
        public void onNothingSelected(AdapterView<?> parent) {}
    }

    private int dp(int v) {
        return Math.round(v * getResources().getDisplayMetrics().density);
    }

    private TextView text(String value, int size, int color) {
        TextView v = new TextView(this);
        v.setText(value);
        v.setTextSize(size);
        v.setTextColor(color);
        return v;
    }

    private TextView heading(int res) {
        TextView h = text(getString(res), 17, TEXT);
        h.setTypeface(Typeface.DEFAULT_BOLD);
        return h;
    }

    private void addRow(LinearLayout parent, View child, int top) {
        LinearLayout.LayoutParams p = new LinearLayout.LayoutParams(-1, -2);
        p.topMargin = dp(top);
        parent.addView(child, p);
    }

    private LinearLayout card() {
        LinearLayout c = new LinearLayout(this);
        c.setOrientation(LinearLayout.VERTICAL);
        c.setPadding(dp(16), dp(14), dp(16), dp(14));
        GradientDrawable bg = new GradientDrawable(GradientDrawable.Orientation.TOP_BOTTOM, new int[]{0xF0201516, 0xF0150F10});
        bg.setCornerRadius(dp(14));
        bg.setStroke(dp(1), EDGE);
        c.setBackground(bg);
        return c;
    }

    private Button action(String label, boolean primary) {
        Button b = new Button(this);
        b.setText(label);
        b.setAllCaps(false);
        b.setTextSize(primary ? 18 : 15);
        b.setTypeface(Typeface.DEFAULT_BOLD);
        b.setTextColor(new ColorStateList(new int[][]{new int[]{-android.R.attr.state_enabled}, new int[0]},
                new int[]{0xFF8E8380, TEXT}));
        GradientDrawable bg = new GradientDrawable(GradientDrawable.Orientation.TOP_BOTTOM,
                primary ? new int[]{0xFFB3262A, 0xFF7A1418} : new int[]{0xFF2E2022, 0xFF1E1517});
        bg.setCornerRadius(dp(12));
        bg.setStroke(dp(1), primary ? 0xFFD9474A : EDGE);
        b.setBackgroundTintList(null);
        b.setBackground(new RippleDrawable(ColorStateList.valueOf(0x40FFFFFF), bg, null));
        b.setMinHeight(dp(primary ? 58 : 48));
        return b;
    }

    private Spinner selector(LinearLayout parent, int label, String[] choices) {
        Spinner s = new Spinner(this);
        s.setId(View.generateViewId());
        s.setBackgroundTintList(ColorStateList.valueOf(RED));
        TextView l = text(getString(label), 13, MUTED);
        l.setLabelFor(s.getId());
        addRow(parent, l, 12);
        ArrayAdapter<String> adapter = new ArrayAdapter<>(this, android.R.layout.simple_spinner_item, choices);
        adapter.setDropDownViewResource(android.R.layout.simple_spinner_dropdown_item);
        s.setAdapter(adapter);
        parent.addView(s, new LinearLayout.LayoutParams(-1, dp(46)));
        return s;
    }

    private void slider(LinearLayout parent, int label, String key, int min, int max, int fallback) {
        TextView l = text(getString(label, prefs.getInt(key, fallback)), 13, MUTED);
        addRow(parent, l, 10);
        SeekBar bar = new SeekBar(this);
        bar.setMax(max - min);
        bar.setProgress(prefs.getInt(key, fallback) - min);
        bar.setProgressTintList(ColorStateList.valueOf(RED));
        bar.setThumbTintList(ColorStateList.valueOf(RED));
        bar.setOnSeekBarChangeListener(new SeekBar.OnSeekBarChangeListener() {
            @Override
            public void onProgressChanged(SeekBar s, int value, boolean user) {
                l.setText(getString(label, value + min));
                if (user) prefs.edit().putInt(key, value + min).apply();
            }

            @Override
            public void onStartTrackingTouch(SeekBar s) {}

            @Override
            public void onStopTrackingTouch(SeekBar s) {}
        });
        parent.addView(bar, new LinearLayout.LayoutParams(-1, dp(40)));
    }

    @Override
    protected void onDestroy() {
        cancel.set(true);
        worker.shutdown();
        super.onDestroy();
    }
}
