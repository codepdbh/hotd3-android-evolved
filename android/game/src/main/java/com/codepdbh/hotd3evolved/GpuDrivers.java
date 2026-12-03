package com.codepdbh.hotd3evolved;

import android.content.ContentResolver;
import android.content.Context;
import android.database.Cursor;
import android.net.Uri;
import android.provider.OpenableColumns;

import java.io.ByteArrayOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.ArrayList;
import java.util.Collections;
import java.util.Comparator;
import java.util.List;
import java.util.regex.Matcher;
import java.util.regex.Pattern;
import java.util.stream.Stream;
import java.util.zip.ZipEntry;
import java.util.zip.ZipInputStream;

/**
 * Custom OpenGL ES drivers: a .zip with an ARM64 libEGL*.so and libGLESv2*.so (and the libraries they need), such as
 * a Mesa build for Android. Each goes to <internal files>/drivers/<name>/; the native side loads that folder
 * (--gl-driver) and falls back to the system's driver if it can't. Turnip / adrenotools packages are Vulkan drivers:
 * this renderer is OpenGL ES, so they are refused with that reason.
 */
final class GpuDrivers {
    private static final long MAX_BYTES = 512L << 20;
    private static final Pattern META_NAME = Pattern.compile("\"name\"\\s*:\\s*\"([^\"]{1,80})\"");

    private GpuDrivers() {}

    static Path root(Context context) {
        return context.getFilesDir().toPath().resolve("drivers");
    }

    /** Installed drivers, by name. */
    static List<String> list(Context context) {
        List<String> names = new ArrayList<>();
        Path root = root(context);
        if (!Files.isDirectory(root)) return names;
        try (Stream<Path> dirs = Files.list(root)) {
            dirs.filter(d -> Files.isDirectory(d) && !d.getFileName().toString().startsWith(".") && usable(d))
                    .forEach(d -> names.add(d.getFileName().toString()));
        } catch (IOException ignored) {
            // none listed
        }
        Collections.sort(names, String.CASE_INSENSITIVE_ORDER);
        return names;
    }

    static Path folder(Context context, String name) {
        if (name == null || name.isEmpty()) return null;
        Path dir = root(context).resolve(name);
        return Files.isDirectory(dir) && usable(dir) ? dir : null;
    }

    private static boolean usable(Path dir) {
        boolean egl = false, gles = false;
        try (Stream<Path> files = Files.list(dir)) {
            for (Path f : (Iterable<Path>) files::iterator) {
                String n = f.getFileName().toString();
                egl |= n.startsWith("libEGL") && n.endsWith(".so");
                gles |= (n.startsWith("libGLESv2") || n.startsWith("libGLESv3")) && n.endsWith(".so");
            }
        } catch (IOException ignored) {
            return false;
        }
        return egl && gles;
    }

    /** Installs the package; its name. */
    static String install(Context context, Uri uri) throws IOException {
        ContentResolver resolver = context.getContentResolver();
        Path root = root(context);
        Files.createDirectories(root);
        Path staging = root.resolve(".staging");
        deleteTree(staging);
        Files.createDirectories(staging);
        String metaName = null;
        boolean vulkan = false;
        int libraries = 0;
        long total = 0;
        byte[] buffer = new byte[64 * 1024];
        try (InputStream in = resolver.openInputStream(uri); ZipInputStream zip = new ZipInputStream(in)) {
            for (ZipEntry e; (e = zip.getNextEntry()) != null;) {
                if (e.isDirectory()) continue;
                String entry = e.getName().replace('\\', '/');
                String base = entry.substring(entry.lastIndexOf('/') + 1);
                if (base.equals("meta.json")) {
                    ByteArrayOutputStream meta = new ByteArrayOutputStream();
                    for (int n; (n = zip.read(buffer)) > 0 && meta.size() < 64 * 1024;) meta.write(buffer, 0, n);
                    Matcher m = META_NAME.matcher(new String(meta.toByteArray(), StandardCharsets.UTF_8));
                    if (m.find()) metaName = m.group(1);
                    continue;
                }
                if (!base.startsWith("lib") || !base.endsWith(".so") || base.contains("..")) continue;
                vulkan |= base.startsWith("libvulkan");
                Path out = staging.resolve(base);
                try (OutputStream o = Files.newOutputStream(out)) {
                    for (int n; (n = zip.read(buffer)) > 0;) {
                        total += n;
                        if (total > MAX_BYTES) throw new GameDataImport.Failure(R.string.driver_too_big);
                        o.write(buffer, 0, n);
                    }
                }
                if (!arm64(out)) {
                    deleteTree(staging);
                    throw new GameDataImport.Failure(R.string.driver_not_arm64, base);
                }
                libraries++;
            }
        } catch (IOException | RuntimeException error) {
            deleteTree(staging);
            if (error instanceof GameDataImport.Failure) throw (GameDataImport.Failure) error;
            throw new GameDataImport.Failure(R.string.driver_bad_zip);
        }
        if (!usable(staging)) {
            deleteTree(staging);
            throw new GameDataImport.Failure(vulkan ? R.string.driver_vulkan : libraries == 0 ? R.string.driver_bad_zip
                    : R.string.driver_no_gles);
        }
        String name = clean(metaName != null ? metaName : displayName(resolver, uri));
        Path target = root.resolve(name);
        deleteTree(target);
        Files.move(staging, target);
        return name;
    }

    static void remove(Context context, String name) throws IOException {
        if (name == null || name.isEmpty()) return;
        deleteTree(root(context).resolve(clean(name)));
    }

    private static boolean arm64(Path file) throws IOException {
        byte[] head = new byte[20];
        try (InputStream in = Files.newInputStream(file)) {
            if (in.read(head) != head.length) return false;
        }
        return head[0] == 0x7F && head[1] == 'E' && head[2] == 'L' && head[3] == 'F' && head[4] == 2
                && (head[18] & 0xFF) == 183 && head[19] == 0;   /* ELFCLASS64, EM_AARCH64 */
    }

    private static String displayName(ContentResolver resolver, Uri uri) {
        try (Cursor c = resolver.query(uri, new String[]{OpenableColumns.DISPLAY_NAME}, null, null, null)) {
            if (c != null && c.moveToFirst()) {
                String n = c.getString(0);
                if (n != null) return n.toLowerCase().endsWith(".zip") ? n.substring(0, n.length() - 4) : n;
            }
        } catch (RuntimeException ignored) {
            // a generic name
        }
        return "driver";
    }

    private static String clean(String name) {
        String n = name.replaceAll("[^A-Za-z0-9._ +-]", "_").trim();
        while (n.startsWith(".")) n = n.substring(1);
        if (n.length() > 48) n = n.substring(0, 48).trim();
        return n.isEmpty() ? "driver" : n;
    }

    private static void deleteTree(Path dir) throws IOException {
        if (!Files.exists(dir)) return;
        try (Stream<Path> all = Files.walk(dir)) {
            List<Path> paths = new ArrayList<>();
            all.forEach(paths::add);
            paths.sort(Comparator.reverseOrder());
            for (Path p : paths) Files.deleteIfExists(p);
        }
    }
}
