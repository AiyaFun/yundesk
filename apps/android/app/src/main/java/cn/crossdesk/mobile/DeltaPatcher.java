package cn.crossdesk.mobile;

import java.io.BufferedInputStream;
import java.io.BufferedOutputStream;
import java.io.EOFException;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.RandomAccessFile;
import java.net.HttpURLConnection;
import java.net.URL;
import java.security.MessageDigest;
import java.util.function.IntConsumer;
import java.util.zip.InflaterInputStream;

/** YDLT1 binary delta applier and verified HTTP downloader for Android APK OTA updates. */
final class DeltaPatcher {
    private static final byte[] MAGIC = {'Y', 'D', 'L', 'T', '1', 0, 0, 0};
    private static final int OP_COPY = 1;
    private static final int OP_INSERT = 2;
    private static final long MAX_TARGET_SIZE = 512L * 1024L * 1024L;

    private DeltaPatcher() {}

    static String sha256(File file) throws IOException {
        try {
            MessageDigest md = MessageDigest.getInstance("SHA-256");
            byte[] buf = new byte[65536];
            try (InputStream in = new FileInputStream(file)) {
                int n;
                while ((n = in.read(buf)) > 0) md.update(buf, 0, n);
            }
            byte[] digest = md.digest();
            char[] hex = new char[digest.length * 2];
            final char[] digits = "0123456789abcdef".toCharArray();
            for (int i = 0; i < digest.length; i++) {
                int v = digest[i] & 0xff;
                hex[i * 2] = digits[v >>> 4];
                hex[i * 2 + 1] = digits[v & 0x0f];
            }
            return new String(hex);
        } catch (IOException e) {
            throw e;
        } catch (Exception e) {
            throw new IOException("SHA-256 failed", e);
        }
    }

    static void downloadToFile(String urlStr, File dest, long expectedSize,
                               String expectedSha256, IntConsumer onProgress) throws IOException {
        HttpURLConnection conn = (HttpURLConnection) new URL(urlStr).openConnection();
        conn.setConnectTimeout(10000);
        conn.setReadTimeout(30000);
        conn.setInstanceFollowRedirects(true);
        try {
            int code = conn.getResponseCode();
            if (code != HttpURLConnection.HTTP_OK) {
                throw new IOException("HTTP " + code);
            }
            long totalExpected = expectedSize > 0 ? expectedSize : conn.getContentLengthLong();
            byte[] buf = new byte[65536];
            long received = 0;
            int lastPct = -1;
            try (InputStream in = new BufferedInputStream(conn.getInputStream());
                 BufferedOutputStream out = new BufferedOutputStream(new FileOutputStream(dest))) {
                int n;
                while ((n = in.read(buf)) > 0) {
                    received += n;
                    if (expectedSize > 0 && received > expectedSize) {
                        throw new IOException("Download exceeded expected size");
                    }
                    out.write(buf, 0, n);
                    if (onProgress != null && totalExpected > 0) {
                        int pct = (int) Math.min(100L, received * 100L / totalExpected);
                        if (pct != lastPct) {
                            lastPct = pct;
                            onProgress.accept(pct);
                        }
                    }
                }
            }
            if (expectedSize > 0 && received != expectedSize) {
                throw new IOException("Download size mismatch");
            }
            if (expectedSha256 != null && !expectedSha256.isEmpty()) {
                String actual = sha256(dest);
                if (!actual.equalsIgnoreCase(expectedSha256)) {
                    throw new IOException("Download SHA-256 mismatch");
                }
            }
        } finally {
            conn.disconnect();
        }
    }

    static void applyYdlt1(File oldFile, File patchFile, File outFile) throws IOException {
        long oldSize = oldFile.length();
        try (RandomAccessFile oldRaf = new RandomAccessFile(oldFile, "r");
             BufferedInputStream patchRaw = new BufferedInputStream(new FileInputStream(patchFile));
             BufferedOutputStream out = new BufferedOutputStream(new FileOutputStream(outFile))) {
            byte[] header = new byte[16];
            readFully(patchRaw, header, 16);
            for (int i = 0; i < 8; i++) {
                if (header[i] != MAGIC[i]) throw new IOException("Invalid YDLT1 magic");
            }
            long targetSize = readLe64(header, 8);
            if (targetSize <= 0 || targetSize > MAX_TARGET_SIZE) {
                throw new IOException("Invalid YDLT1 target size");
            }

            byte[] buf = new byte[65536];
            byte[] args = new byte[8];
            long written = 0;
            try (InputStream ops = new BufferedInputStream(new InflaterInputStream(patchRaw))) {
                int op;
                while ((op = ops.read()) != -1) {
                    if (op == OP_COPY) {
                        readFully(ops, args, 8);
                        long oldOff = readLe32(args, 0);
                        long len = readLe32(args, 4);
                        if (oldOff > oldSize || len > oldSize - oldOff || len > targetSize - written) {
                            throw new IOException("YDLT1 COPY out of bounds");
                        }
                        oldRaf.seek(oldOff);
                        long rem = len;
                        while (rem > 0) {
                            int chunk = (int) Math.min(rem, buf.length);
                            oldRaf.readFully(buf, 0, chunk);
                            out.write(buf, 0, chunk);
                            written += chunk;
                            rem -= chunk;
                        }
                    } else if (op == OP_INSERT) {
                        readFully(ops, args, 4);
                        long len = readLe32(args, 0);
                        if (len > targetSize - written) {
                            throw new IOException("YDLT1 INSERT out of bounds");
                        }
                        long rem = len;
                        while (rem > 0) {
                            int chunk = (int) Math.min(rem, buf.length);
                            readFully(ops, buf, chunk);
                            out.write(buf, 0, chunk);
                            written += chunk;
                            rem -= chunk;
                        }
                    } else {
                        throw new IOException("Unknown YDLT1 op: " + op);
                    }
                }
            }
            out.flush();
            if (written != targetSize) {
                throw new IOException("YDLT1 size mismatch: expected " + targetSize + ", got " + written);
            }
        }
    }

    private static void readFully(InputStream in, byte[] dst, int len) throws IOException {
        int off = 0;
        while (off < len) {
            int n = in.read(dst, off, len - off);
            if (n < 0) throw new EOFException("Unexpected EOF in YDLT1 stream");
            off += n;
        }
    }

    private static long readLe32(byte[] b, int off) {
        return (b[off] & 0xffL)
                | ((b[off + 1] & 0xffL) << 8)
                | ((b[off + 2] & 0xffL) << 16)
                | ((b[off + 3] & 0xffL) << 24);
    }

    private static long readLe64(byte[] b, int off) {
        return readLe32(b, off) | (readLe32(b, off + 4) << 32);
    }
}
