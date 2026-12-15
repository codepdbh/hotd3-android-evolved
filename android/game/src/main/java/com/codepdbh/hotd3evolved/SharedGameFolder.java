package com.codepdbh.hotd3evolved;

import android.Manifest;
import android.content.Context;
import android.content.SharedPreferences;
import android.content.pm.PackageManager;
import android.os.Build;
import android.os.Environment;

import java.io.IOException;
import java.io.InputStream;
import java.nio.file.DirectoryStream;
import java.nio.file.Files;
import java.nio.file.Path;
import java.security.MessageDigest;

/**
 * The player's game files in the phone's internal storage, read in place (no copy): hotd3androidevolved/, holding the
 * PC game's folders (exe, fs, fs2, language, media, mvi) directly or inside one folder. Reading arbitrary files there
 * takes "All files access" on Android 11 and later, the storage permission on Android 10. The private copy an import
 * makes (GameDataImport) is used when this folder is not complete. Nothing is written into the game's files.
 */
final class SharedGameFolder {
    static final String NAME = "hotd3androidevolved";
    private static final String CHECKED_EXE = "shared_exe_checked";   /* path, size and time of the verified hod3pc.exe */

    enum State { NO_ACCESS, EMPTY, INCOMPLETE, WRONG_EXE, READY }

    static final class Result {
        final State state;
        final Path game;       /* READY: the folder that has exe/, fs/... */
        final String missing;  /* INCOMPLETE: the first file that is not there */

        Result(State state, Path game, String missing) {
            this.state = state;
            this.game = game;
            this.missing = missing;
        }
    }

    private SharedGameFolder() {}

    static Path root() {
        return Environment.getExternalStorageDirectory().toPath().resolve(NAME);
    }

    static boolean access(Context context) {
        return Build.VERSION.SDK_INT >= 30 ? Environment.isExternalStorageManager()
                : context.checkSelfPermission(Manifest.permission.WRITE_EXTERNAL_STORAGE) == PackageManager.PERMISSION_GRANTED;
    }

    /** Looks at the folder, creating it (empty) when it is not there. Off the UI thread: it may hash the executable. */
    static Result check(Context context) {
        if (!access(context)) return new Result(State.NO_ACCESS, null, null);
        Path root = root();
        try {
            Files.createDirectories(root);
            Path game = null;
            boolean empty = true;
            if (GameDataImport.find(root, "exe/hod3pc.exe") != null) game = root;
            try (DirectoryStream<Path> entries = Files.newDirectoryStream(root)) {
                for (Path e : entries) {
                    empty = false;
                    if (game == null && Files.isDirectory(e) && GameDataImport.find(e, "exe/hod3pc.exe") != null) game = e;
                }
            }
            if (empty) return new Result(State.EMPTY, null, null);
            String missing = GameDataImport.missing(game == null ? root : game);
            if (missing != null) return new Result(State.INCOMPLETE, null, missing);
            return rightExe(context, GameDataImport.find(game, "exe/hod3pc.exe"))
                    ? new Result(State.READY, game, null) : new Result(State.WRONG_EXE, null, null);
        } catch (IOException | RuntimeException e) {
            return new Result(State.INCOMPLETE, null, "exe/hod3pc.exe");
        }
    }

    /** The recompiled code is one hod3pc.exe's: its SHA-256, hashed again only when the file changes. */
    private static boolean rightExe(Context context, Path exe) throws IOException {
        SharedPreferences prefs = context.getSharedPreferences("launcher", Context.MODE_PRIVATE);
        String id = exe + "|" + Files.size(exe) + "|" + Files.getLastModifiedTime(exe).toMillis();
        if (id.equals(prefs.getString(CHECKED_EXE, null))) return true;
        MessageDigest digest = GameDataImport.sha256();
        byte[] buffer = new byte[256 * 1024];
        try (InputStream in = Files.newInputStream(exe)) {
            for (int n; (n = in.read(buffer)) > 0;) digest.update(buffer, 0, n);
        }
        if (!GameDataImport.EXE_SHA256.equals(GameDataImport.hex(digest.digest()))) return false;
        prefs.edit().putString(CHECKED_EXE, id).apply();
        return true;
    }
}
