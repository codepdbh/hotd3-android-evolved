package com.codepdbh.hotd3evolved;

import android.app.ActivityManager;
import android.app.ApplicationExitInfo;
import android.content.Context;
import android.content.pm.PackageManager;
import android.net.Uri;
import android.opengl.EGL14;
import android.opengl.EGLConfig;
import android.opengl.EGLContext;
import android.opengl.EGLDisplay;
import android.opengl.EGLSurface;
import android.opengl.GLES30;
import android.os.Build;
import android.util.Log;

import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;
import java.nio.file.StandardOpenOption;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Collections;
import java.util.List;
import java.util.regex.Pattern;

/**
 * A shareable report: device, GPU, OpenGL ES, app version, game files and the recent lines of the runtime's log
 * (hotd3.log, the native side's stderr). Nothing is sent automatically: a report goes to GitHub only as a new issue
 * the player sees, can edit and submits from their own browser and account. Paths and addresses are removed.
 */
final class GameDiagnostics {
    private static final String LAUNCHER_LOG = "launcher.log";
    private static final int LOG_LIMIT = 24 * 1024;
    private static final Pattern PATH = Pattern.compile("(/(data|storage|sdcard|mnt)/[^\\s:;,)\"']*)");
    private static final Pattern IPV4 = Pattern.compile("\\b\\d{1,3}(\\.\\d{1,3}){3}(:\\d+)?\\b");
    private static String glInfo;
    static final String ISSUES = "https://github.com/codepdbh/hotd3-android-evolved/issues/new";
    private static final int URL_LIMIT = 7000;   /* GitHub refuses longer new-issue links */

    private GameDiagnostics() {}

    static synchronized void record(Context context, String event) {
        Path file = context.getFilesDir().toPath().resolve(LAUNCHER_LOG);
        try {
            if (Files.exists(file) && Files.size(file) >= LOG_LIMIT) Files.delete(file);
            Files.write(file, (sanitize(event) + "\n").getBytes(StandardCharsets.UTF_8),
                    StandardOpenOption.CREATE, StandardOpenOption.APPEND);
        } catch (IOException error) {
            Log.w("HOTD3", "Could not store launcher diagnostics", error);
        }
    }

    static String sanitize(String line) {
        line = PATH.matcher(line).replaceAll("<path>");
        return IPV4.matcher(line).replaceAll("<address>");
    }

    /** GPU and OpenGL ES version from a small off-screen context (call off the UI thread). */
    static synchronized String gl() {
        if (glInfo != null) return glInfo;
        EGLDisplay display = EGL14.eglGetDisplay(EGL14.EGL_DEFAULT_DISPLAY);
        String result = "unavailable";
        if (display != EGL14.EGL_NO_DISPLAY && EGL14.eglInitialize(display, new int[2], 0, new int[2], 1)) {
            int[] attributes = {EGL14.EGL_RENDERABLE_TYPE, 0x40 /* EGL_OPENGL_ES3_BIT */, EGL14.EGL_SURFACE_TYPE,
                    EGL14.EGL_PBUFFER_BIT, EGL14.EGL_NONE};
            EGLConfig[] configs = new EGLConfig[1];
            int[] count = new int[1];
            if (EGL14.eglChooseConfig(display, attributes, 0, configs, 0, 1, count, 0) && count[0] > 0) {
                EGLContext context = EGL14.eglCreateContext(display, configs[0], EGL14.EGL_NO_CONTEXT,
                        new int[]{EGL14.EGL_CONTEXT_CLIENT_VERSION, 3, EGL14.EGL_NONE}, 0);
                EGLSurface surface = EGL14.eglCreatePbufferSurface(display, configs[0],
                        new int[]{EGL14.EGL_WIDTH, 1, EGL14.EGL_HEIGHT, 1, EGL14.EGL_NONE}, 0);
                if (context != EGL14.EGL_NO_CONTEXT && surface != EGL14.EGL_NO_SURFACE
                        && EGL14.eglMakeCurrent(display, surface, surface, context)) {
                    result = GLES30.glGetString(GLES30.GL_RENDERER) + " | " + GLES30.glGetString(GLES30.GL_VERSION);
                    EGL14.eglMakeCurrent(display, EGL14.EGL_NO_SURFACE, EGL14.EGL_NO_SURFACE, EGL14.EGL_NO_CONTEXT);
                }
                if (surface != EGL14.EGL_NO_SURFACE) EGL14.eglDestroySurface(display, surface);
                if (context != EGL14.EGL_NO_CONTEXT) EGL14.eglDestroyContext(display, context);
            }
            EGL14.eglTerminate(display);
        }
        glInfo = result;
        return result;
    }

    static Path runtimeLog(Context context) {
        java.io.File ext = context.getExternalFilesDir(null);
        return ext == null ? null : ext.toPath().resolve("hotd3.log");
    }

    static String report(Context context) {
        String version;
        try {
            version = context.getPackageManager().getPackageInfo(context.getPackageName(), 0).versionName;
        } catch (PackageManager.NameNotFoundException error) {
            version = "unknown";
        }
        Path files = context.getFilesDir().toPath();
        StringBuilder report = new StringBuilder("### Android diagnostics\n\n```");
        report.append("\nApp: ").append(version).append(" (static recompilation of hod3pc.exe, ARM64)")
                .append("\nDevice: ").append(Build.MANUFACTURER).append(' ').append(Build.MODEL)
                .append("\nAndroid: ").append(Build.VERSION.RELEASE).append(" (API ").append(Build.VERSION.SDK_INT).append(')')
                .append("\nCPU ABI: ").append(Build.SUPPORTED_ABIS.length > 0 ? Build.SUPPORTED_ABIS[0] : "?")
                .append("\nSoC: ").append(Build.VERSION.SDK_INT >= 31 ? Build.SOC_MANUFACTURER + " " + Build.SOC_MODEL : Build.HARDWARE)
                .append("\nGPU / OpenGL ES: ").append(gl())
                .append("\nRenderer: Direct3D 8 HLE on OpenGL ES 3")
                .append("\nGL driver: ").append(driver(context))
                .append("\nGame files: ").append("shared folder ")
                .append(SharedGameFolder.check(context).state).append(", private copy ")
                .append(GameDataImport.installed(files) ? "installed" : "missing");
        String exit = recentAbnormalExit(context);
        if (exit != null) report.append("\nRecent abnormal exit: ").append(exit);
        appendRecent(report, "Launcher", readLines(files.resolve(LAUNCHER_LOG)), 8);
        List<String> runtime = new ArrayList<>();
        Path log = runtimeLog(context);
        if (log != null) for (String raw : readLines(log)) runtime.add(sanitize(raw.trim()));
        appendRecent(report, "Runtime (hotd3.log)", runtime, 30);
        return report.append("\n```").toString();
    }

    private static String driver(Context context) {
        String name = context.getSharedPreferences("launcher", Context.MODE_PRIVATE).getString("gl_driver", "");
        return name.isEmpty() ? "system" : "custom (" + sanitize(name) + ")";
    }

    /**
     * What went wrong in the game run that started at {@code since} (ms): the game process's crash, native crash,
     * ANR or failed start, or the runtime's own crash / error line; null when it ended normally.
     */
    static String problemSince(Context context, long since) {
        String crash = crashLine(context, since);
        String exit = exitSince(context, since);
        if (exit != null && crash != null) return exit + ": " + crash;
        return exit != null ? exit : crash != null ? crash : logChangedSince(context, since) ? lastError(context) : null;
    }

    private static boolean logChangedSince(Context context, long since) {
        Path log = runtimeLog(context);
        try {
            return log != null && Files.isRegularFile(log) && Files.getLastModifiedTime(log).toMillis() >= since;
        } catch (IOException e) {
            return false;
        }
    }

    /** The runtime's own crash line from that run, without its prefix. */
    private static String crashLine(Context context, long since) {
        if (!logChangedSince(context, since)) return null;
        List<String> lines = readLines(runtimeLog(context));
        for (int i = lines.size() - 1; i >= 0; --i) {
            int at = lines.get(i).indexOf("[hotd3] crash: ");
            if (at >= 0) return sanitize(lines.get(i).substring(at + 15).trim());
        }
        return null;
    }

    private static String exitSince(Context context, long since) {
        if (Build.VERSION.SDK_INT >= 30) {
            ActivityManager activity = context.getSystemService(ActivityManager.class);
            try {
                if (activity != null) {
                    for (ApplicationExitInfo exit : activity.getHistoricalProcessExitReasons(context.getPackageName(), 0, 8)) {
                        if (exit.getTimestamp() < since || exit.getProcessName() == null
                                || !exit.getProcessName().endsWith(":game")) continue;
                        String why = null;
                        switch (exit.getReason()) {
                            case ApplicationExitInfo.REASON_CRASH: why = "Java crash"; break;
                            case ApplicationExitInfo.REASON_CRASH_NATIVE: why = "Native crash"; break;
                            case ApplicationExitInfo.REASON_ANR: why = "Application not responding"; break;
                            case ApplicationExitInfo.REASON_INITIALIZATION_FAILURE: why = "Initialization failure"; break;
                            default: break;
                        }
                        if (why != null) {
                            String d = exit.getDescription();   /* often just "crash" */
                            return d == null || d.isEmpty() || d.equalsIgnoreCase("crash") ? why : why + " (" + sanitize(d) + ")";
                        }
                    }
                }
            } catch (SecurityException ignored) {
                // the log still tells
            }
        }
        return null;
    }

    /** A new GitHub issue with the report filled in, cut to what a link can carry (the whole is on the clipboard). */
    static Uri issue(String title, String intro, String report, String cut) {
        List<String> lines = new ArrayList<>(Arrays.asList(report.split("\n", -1)));
        int runtime = lines.indexOf("Runtime (hotd3.log):");
        Uri uri = build(title, intro + "\n\n" + report);
        /* too long: the runtime log's oldest lines go first */
        while (uri.toString().length() > URL_LIMIT && runtime >= 0 && runtime + 2 < lines.size() - 1) {
            lines.remove(runtime + 1);
            uri = build(title, intro + "\n\n" + cut + "\n\n" + String.join("\n", lines));
        }
        return uri;
    }

    private static Uri build(String title, String body) {
        return Uri.parse(ISSUES).buildUpon().appendQueryParameter("title", title).appendQueryParameter("body", body).build();
    }

    /** The last error-looking runtime line, for the launcher's summary. */
    static String lastError(Context context) {
        Path log = runtimeLog(context);
        if (log == null) return null;
        List<String> lines = readLines(log);
        for (int i = lines.size() - 1; i >= 0; --i) {
            String l = lines.get(i).toLowerCase();
            if (l.contains("cannot") || l.contains("fault") || l.contains("exitprocess") || l.contains("no guest memory")
                    || l.contains("[hotd3] crash:") || l.contains("window / gl context") || l.contains("sdl_init:")
                    || l.contains("entry points missing"))
                return sanitize(lines.get(i).trim());
        }
        return null;
    }

    private static List<String> readLines(Path file) {
        try {
            if (file != null && Files.isRegularFile(file)) {
                byte[] all = Files.readAllBytes(file);
                int from = Math.max(0, all.length - 64 * 1024);
                String text = new String(all, from, all.length - from, StandardCharsets.UTF_8);
                return Arrays.asList(text.split("\n"));
            }
        } catch (IOException ignored) {
            // a report can still be made
        }
        return Collections.emptyList();
    }

    private static void appendRecent(StringBuilder report, String section, List<String> lines, int count) {
        if (lines.isEmpty()) return;
        report.append("\n\n").append(section).append(':');
        for (int i = Math.max(0, lines.size() - count); i < lines.size(); ++i) report.append('\n').append(lines.get(i));
    }

    private static String recentAbnormalExit(Context context) {
        if (Build.VERSION.SDK_INT < 30) return null;
        ActivityManager activity = context.getSystemService(ActivityManager.class);
        if (activity == null) return null;
        List<ApplicationExitInfo> exits;
        try {
            exits = activity.getHistoricalProcessExitReasons(context.getPackageName(), 0, 4);
        } catch (SecurityException ignored) {
            return null;
        }
        for (ApplicationExitInfo exit : exits) {
            switch (exit.getReason()) {
                case ApplicationExitInfo.REASON_CRASH: return "Java crash";
                case ApplicationExitInfo.REASON_CRASH_NATIVE: return "Native crash";
                case ApplicationExitInfo.REASON_ANR: return "Application not responding";
                case ApplicationExitInfo.REASON_LOW_MEMORY: return "Low memory";
                case ApplicationExitInfo.REASON_INITIALIZATION_FAILURE: return "Initialization failure";
                default: break;
            }
        }
        return null;
    }
}
