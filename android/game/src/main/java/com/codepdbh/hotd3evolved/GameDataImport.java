package com.codepdbh.hotd3evolved;

import android.content.ContentResolver;
import android.database.Cursor;
import android.net.Uri;
import android.os.StatFs;
import android.provider.DocumentsContract;

import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.file.DirectoryStream;
import java.nio.file.Files;
import java.nio.file.Path;
import java.nio.file.StandardCopyOption;
import java.security.MessageDigest;
import java.security.NoSuchAlgorithmException;
import java.util.ArrayList;
import java.util.List;
import java.util.Locale;
import java.util.concurrent.atomic.AtomicBoolean;
import java.util.function.IntConsumer;

/**
 * Copies the player's own copy of the PC game into the app's private storage (files/game), through the Storage
 * Access Framework: no storage permission. The import goes to a staging folder and replaces the installed copy only
 * once it is complete, so a failed or cancelled import keeps the previous one.
 *
 * The recompiled code is the code of one hod3pc.exe (the European release with the No-CD executable): the import
 * checks its SHA-256, since another build of the program would not match the code in the APK.
 *
 * files/game/exe/hod3pc.exe   the game (from exe/ or the folder's top)
 * files/game/fs, fs2, media, mvi, language   its data (the folders' names as the original's, the files' as they are)
 */
final class GameDataImport {
    static final String EXE_SHA256 = "31d11e6edf8096677ce85b4527cb17d830839f5aad66f1bb4ad39588314b869b";
    private static final String[] DATA_FOLDERS = {"exe", "fs", "fs2", "language", "media", "mvi"};
    /** Files the game cannot start without (relative, compared ignoring case). */
    private static final String[] REQUIRED = {"exe/hod3pc.exe", "fs/bgm.afs", "fs/mdl.afs", "fs/spr.afs",
            "mvi/title_us_cs.sfd"};
    private static final long MAX_FILE = 512L * 1024 * 1024;

    static final class Failure extends IOException {
        final int message;
        final Object[] arguments;

        Failure(int message, Object... arguments) {
            super("Import failed");
            this.message = message;
            this.arguments = arguments;
        }
    }

    static final class Cancelled extends IOException {
        Cancelled() {
            super("Import cancelled");
        }
    }

    private GameDataImport() {}

    static Path target(Path files) {
        return files.resolve("game");
    }

    /** Whether an installed copy looks complete (the required files are there). */
    static boolean installed(Path files) {
        return missing(target(files)) == null;
    }

    /** The first required file a game folder lacks; null when it has them all. */
    static String missing(Path game) {
        for (String r : REQUIRED) if (find(game, r) == null) return r;
        return null;
    }

    /** A relative path under base, matching each part's name without regard to case; null if absent. */
    static Path find(Path base, String rel) {
        Path at = base;
        for (String part : rel.split("/")) {
            Path exact = at.resolve(part);
            if (Files.exists(exact)) { at = exact; continue; }
            Path match = null;
            try (DirectoryStream<Path> entries = Files.newDirectoryStream(at)) {
                for (Path e : entries)
                    if (e.getFileName().toString().equalsIgnoreCase(part)) { match = e; break; }
            } catch (IOException e) {
                return null;
            }
            if (match == null) return null;
            at = match;
        }
        return at;
    }

    // ---- import ---------------------------------------------------------------------------------

    /** The game's folder: the one with hod3pc.exe (in exe/ or at its top), the chosen folder or one below it. */
    static int importFolder(ContentResolver resolver, Uri tree, Path files, AtomicBoolean cancel,
                            IntConsumer progress) throws IOException {
        String root = DocumentsContract.getTreeDocumentId(tree);
        List<Entry> top = list(resolver, tree, root);
        List<Entry> gameTop = isGameFolder(resolver, tree, top) ? top : null;
        if (gameTop == null)
            for (Entry e : top)
                if (e.directory) {
                    List<Entry> inner = list(resolver, tree, e.id);
                    if (isGameFolder(resolver, tree, inner)) { gameTop = inner; break; }
                }
        if (gameTop == null) throw new Failure(R.string.import_no_exe);

        List<Entry> wanted = new ArrayList<>();
        long total = 0;
        Entry topExe = null;
        for (Entry e : gameTop) {
            if (!e.directory && e.name.equalsIgnoreCase("hod3pc.exe")) topExe = e;
            String folder = e.directory ? dataFolder(e.name) : null;
            if (folder != null) total += walk(resolver, tree, e.id, folder + "/", wanted, 0);
        }
        boolean exeInExe = false;
        for (Entry e : wanted)
            if (e.path.equalsIgnoreCase("exe/hod3pc.exe")) {
                e.path = "exe/hod3pc.exe";   /* the name the runtime maps */
                exeInExe = true;
            }
        if (!exeInExe && topExe != null) {
            topExe.path = "exe/hod3pc.exe";
            wanted.add(topExe);
            total += Math.max(0, topExe.size);
        }

        Path staging = stage(files, total);
        try {
            int count = 0;
            boolean exeChecked = false;
            for (Entry e : wanted) {
                if (cancel.get()) throw new Cancelled();
                Path out = safeResolve(staging, e.path);
                Files.createDirectories(out.getParent());
                boolean isExe = e.path.equalsIgnoreCase("exe/hod3pc.exe");
                MessageDigest digest = isExe ? sha256() : null;
                try (InputStream in = resolver.openInputStream(DocumentsContract.buildDocumentUriUsingTree(tree, e.id))) {
                    if (in == null) throw new Failure(R.string.import_unreadable, e.path);
                    copy(in, out, cancel, MAX_FILE, digest);
                }
                if (isExe) {
                    if (!EXE_SHA256.equals(hex(digest.digest()))) throw new Failure(R.string.import_wrong_exe);
                    exeChecked = true;
                }
                progress.accept(++count);
            }
            if (!exeChecked) throw new Failure(R.string.import_no_exe);
            for (String r : REQUIRED)
                if (find(staging, r) == null) throw new Failure(R.string.import_missing, r);
            commit(staging, target(files));
            return count;
        } finally {
            deleteTree(staging);
        }
    }

    private static boolean isGameFolder(ContentResolver resolver, Uri tree, List<Entry> entries) throws IOException {
        for (Entry e : entries) {
            if (!e.directory && e.name.equalsIgnoreCase("hod3pc.exe")) return true;
            if (e.directory && e.name.equalsIgnoreCase("exe"))
                for (Entry inner : list(resolver, tree, e.id))
                    if (!inner.directory && inner.name.equalsIgnoreCase("hod3pc.exe")) return true;
        }
        return false;
    }

    /** The game's data folder by its original (lower-case) name, or null for anything else. */
    private static String dataFolder(String name) {
        for (String d : DATA_FOLDERS) if (d.equalsIgnoreCase(name)) return d;
        return null;
    }

    /** Collects the files to copy (relative paths with the names as they are). */
    private static long walk(ContentResolver resolver, Uri tree, String id, String prefix, List<Entry> out, int depth)
            throws IOException {
        if (depth > 8) return 0;
        long total = 0;
        for (Entry e : list(resolver, tree, id)) {
            if (!validName(e.name)) throw new Failure(R.string.import_invalid_name);
            String rel = prefix + e.name;
            if (e.directory) {
                total += walk(resolver, tree, e.id, rel + "/", out, depth + 1);
                continue;
            }
            if (skipped(rel)) continue;
            if (e.size > MAX_FILE) throw new Failure(R.string.import_too_large, e.name);
            e.path = rel;
            out.add(e);
            total += Math.max(0, e.size);
        }
        return total;
    }

    /** The copy-protection driver files and the old Windows launcher are no use here. */
    private static boolean skipped(String rel) {
        String r = rel.toLowerCase(Locale.ROOT);
        return r.endsWith(".sys") || r.endsWith("/drvmgt.dll") || r.endsWith(".url") || r.endsWith("desktop.ini")
                || r.endsWith("thumbs.db");
    }

    // ---- shared ---------------------------------------------------------------------------------

    static final class Entry {
        final String id;
        final String name;
        final boolean directory;
        final long size;
        String path;

        Entry(String id, String name, boolean directory, long size) {
            this.id = id;
            this.name = name;
            this.directory = directory;
            this.size = size;
        }
    }

    private static List<Entry> list(ContentResolver resolver, Uri tree, String parent) throws IOException {
        Uri children = DocumentsContract.buildChildDocumentsUriUsingTree(tree, parent);
        List<Entry> entries = new ArrayList<>();
        try (Cursor c = resolver.query(children, new String[]{DocumentsContract.Document.COLUMN_DOCUMENT_ID,
                DocumentsContract.Document.COLUMN_DISPLAY_NAME, DocumentsContract.Document.COLUMN_MIME_TYPE,
                DocumentsContract.Document.COLUMN_SIZE}, null, null, null)) {
            if (c == null) throw new Failure(R.string.import_unreadable_folder);
            while (c.moveToNext()) {
                String name = c.getString(1);
                if (name == null) continue;
                boolean dir = DocumentsContract.Document.MIME_TYPE_DIR.equals(c.getString(2));
                entries.add(new Entry(c.getString(0), name, dir, c.isNull(3) ? -1 : c.getLong(3)));
            }
        } catch (SecurityException | IllegalArgumentException e) {
            throw new Failure(R.string.import_unreadable_folder);
        }
        return entries;
    }

    private static boolean validName(String name) {
        return !name.isEmpty() && !name.equals(".") && !name.equals("..") && name.indexOf('/') < 0 && name.indexOf('\\') < 0
                && name.indexOf('\0') < 0;
    }

    /** Refuses any path that would leave the staging folder. */
    private static Path safeResolve(Path base, String rel) throws IOException {
        Path out = base.resolve(rel).normalize();
        if (!out.startsWith(base)) throw new Failure(R.string.import_invalid_name);
        return out;
    }

    private static Path stage(Path files, long bytes) throws IOException {
        Files.createDirectories(files);
        if (bytes > 0) {
            long free = new StatFs(files.toString()).getAvailableBytes();
            if (free < bytes + 64L * 1024 * 1024)
                throw new Failure(R.string.import_no_space, (bytes + 64L * 1024 * 1024) / (1024 * 1024), free / (1024 * 1024));
        }
        return Files.createTempDirectory(files, ".import-");
    }

    /** Replaces the installed copy only now that the new one is complete. */
    private static void commit(Path staging, Path target) throws IOException {
        Path old = target.resolveSibling("." + target.getFileName() + "-old");
        deleteTree(old);
        if (Files.exists(target)) Files.move(target, old, StandardCopyOption.ATOMIC_MOVE);
        try {
            Files.move(staging, target, StandardCopyOption.ATOMIC_MOVE);
        } catch (IOException e) {
            if (Files.exists(old)) Files.move(old, target, StandardCopyOption.ATOMIC_MOVE);
            throw e;
        }
        deleteTree(old);
    }

    private static void copy(InputStream in, Path out, AtomicBoolean cancel, long limit, MessageDigest digest)
            throws IOException {
        byte[] buffer = new byte[512 * 1024];
        long total = 0;
        try (OutputStream o = Files.newOutputStream(out)) {
            int n;
            while ((n = in.read(buffer)) > 0) {
                if (cancel.get()) throw new Cancelled();
                total += n;
                if (total > limit) throw new Failure(R.string.import_too_large, out.getFileName().toString());
                if (digest != null) digest.update(buffer, 0, n);
                o.write(buffer, 0, n);
            }
        }
    }

    static MessageDigest sha256() {
        try {
            return MessageDigest.getInstance("SHA-256");
        } catch (NoSuchAlgorithmException e) {
            throw new IllegalStateException(e);
        }
    }

    static String hex(byte[] bytes) {
        StringBuilder s = new StringBuilder(bytes.length * 2);
        for (byte b : bytes) s.append(String.format(Locale.ROOT, "%02x", b));
        return s.toString();
    }

    static void deleteTree(Path path) throws IOException {
        if (!Files.exists(path, java.nio.file.LinkOption.NOFOLLOW_LINKS)) return;
        if (Files.isDirectory(path, java.nio.file.LinkOption.NOFOLLOW_LINKS)) {
            try (DirectoryStream<Path> entries = Files.newDirectoryStream(path)) {
                for (Path e : entries) deleteTree(e);
            }
        }
        Files.deleteIfExists(path);
    }

    /** Leftovers of an interrupted import (the app was killed mid-copy). */
    static void cleanStaging(Path files) {
        if (!Files.isDirectory(files)) return;
        try (DirectoryStream<Path> entries = Files.newDirectoryStream(files, ".import-*")) {
            for (Path e : entries) deleteTree(e);
        } catch (IOException ignored) {
            // retried next start
        }
    }
}
