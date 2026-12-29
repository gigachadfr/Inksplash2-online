package eu.gigachad.inksplash2;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.IOException;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.security.MessageDigest;
import java.security.NoSuchAlgorithmException;
import java.util.Arrays;
import java.util.Map;
import java.util.TreeMap;
import java.util.zip.DataFormatException;
import java.util.zip.Inflater;

/**
 * The save as the one file the server keeps: the PC launcher's (launcher/cloud.cpp pack, unpack), to the byte. Its fingerprint is how
 * the devices see that nothing changed: the same save has to give the same file everywhere, hence the launcher's own compressor below.
 */
final class Pack {
    static final int SAVE = 560528;   // (save.dat, always)
    private static final byte[] HEAD = "INKSAV1\n".getBytes(StandardCharsets.US_ASCII);

    static final class Bad extends IOException { Bad(String why) { super(why); } }

    static boolean good(byte[] dat) {
        if (dat.length != SAVE) return false;
        for (byte b : dat) if (b != 0) return true;
        return false;
    }

    /** The save of `user`; null: there is none yet. */
    static byte[] pack(File user) throws IOException {
        File dat = new File(user, "save/save.dat");
        if (!dat.exists() || dat.length() == 0) return null;
        TreeMap<String, byte[]> files = new TreeMap<>();
        byte[] b = Files.readAllBytes(dat.toPath());
        if (!good(b)) throw new Bad("save.dat");
        files.put("save/save.dat", b);
        File[] amiibo = new File(user, "amiibo").listFiles();
        if (amiibo != null)
            for (File f : amiibo)
                if (f.getName().length() <= 60 && f.getName().matches("[0-9A-Fa-f.bin]+") && f.length() <= 65536) files.put("amiibo/" + f.getName(), Files.readAllBytes(f.toPath()));
        ByteArrayOutputStream o = new ByteArrayOutputStream(1 << 17);
        o.write(HEAD);
        for (Map.Entry<String, byte[]> f : files.entrySet()) {
            byte[] name = f.getKey().getBytes(StandardCharsets.US_ASCII), data = f.getValue(), z = deflate(data), kept = z.length < data.length ? z : data;
            o.write(ByteBuffer.allocate(2).order(ByteOrder.LITTLE_ENDIAN).putShort((short) name.length).array());
            o.write(name);
            o.write(ByteBuffer.allocate(8).order(ByteOrder.LITTLE_ENDIAN).putInt(data.length).putInt(kept.length).array());
            o.write(kept);
        }
        o.write(0);
        o.write(0);
        return o.toByteArray();
    }

    /** The files of a version of the server, all checked before any is written. */
    static Map<String, byte[]> unpack(byte[] in) throws IOException {
        TreeMap<String, byte[]> out = new TreeMap<>();
        ByteBuffer b = ByteBuffer.wrap(in).order(ByteOrder.LITTLE_ENDIAN);
        try {
            byte[] head = new byte[HEAD.length];
            b.get(head);
            if (!Arrays.equals(head, HEAD)) throw new Bad("head");
            for (;;) {
                int n = b.getShort() & 0xffff;
                if (n == 0) break;
                byte[] name = new byte[n];
                b.get(name);
                int size = b.getInt(), stored = b.getInt();
                if (size < 0 || size > 16 << 20 || stored < 0 || stored > b.remaining()) throw new Bad("size");
                byte[] kept = new byte[stored], data = kept;
                b.get(kept);
                if (stored != size) {
                    data = new byte[size];
                    Inflater z = new Inflater();
                    z.setInput(kept);
                    int got = 0;
                    for (int k; got < size && (k = z.inflate(data, got, size - got)) > 0; ) got += k;
                    z.end();
                    if (got != size) throw new Bad("data");
                }
                String s = new String(name, StandardCharsets.US_ASCII);
                if (s.equals("save/save.dat") ? !good(data) : !s.matches("amiibo/[0-9A-Fa-f.bin]+")) {
                    if (s.equals("save/save.dat")) throw new Bad("save.dat");
                    continue;   // (nothing else is written)
                }
                out.put(s, data);
            }
        } catch (java.nio.BufferUnderflowException | DataFormatException e) { throw new Bad("cut"); }
        if (b.hasRemaining() || !out.containsKey("save/save.dat")) throw new Bad("end");
        return out;
    }

    static String sha(byte[] b) {
        try {
            StringBuilder s = new StringBuilder();
            for (byte x : MessageDigest.getInstance("SHA-256").digest(b)) s.append(Character.forDigit(x >> 4 & 15, 16)).append(Character.forDigit(x & 15, 16));
            return s.toString();
        } catch (NoSuchAlgorithmException e) { throw new IllegalStateException(e); }
    }

    // ---- stb_image_write's stbi_zlib_compress (public domain), quality 8: the launcher's; any other choice of matches gives another file
    private static final int[] LENGTH = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258, 259};
    private static final int[] LENGTH_BITS = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
    private static final int[] DIST = {1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577, 32768};
    private static final int[] DIST_BITS = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};

    private static final class Bits {
        final ByteArrayOutputStream out = new ByteArrayOutputStream(1 << 17);
        int buf, n;
        void add(int code, int bits) {
            buf |= code << n;
            for (n += bits; n >= 8; n -= 8) { out.write(buf); buf >>>= 8; }
        }
        void turned(int code, int bits) { add(Integer.reverse(code) >>> 32 - bits, bits); }
        void huff(int v) {
            if (v <= 143) turned(0x30 + v, 8);
            else if (v <= 255) turned(0x190 + v - 144, 9);
            else if (v <= 279) turned(v - 256, 7);
            else turned(0xc0 + v - 280, 8);
        }
    }
    private static int hash(byte[] d, int i) {
        int h = (d[i] & 255) + ((d[i + 1] & 255) << 8) + ((d[i + 2] & 255) << 16);
        h ^= h << 3; h += h >>> 5; h ^= h << 4; h += h >>> 17; h ^= h << 25; h += h >>> 6;
        return h & 16383;
    }
    private static int same(byte[] d, int a, int b) {
        int n = Math.min(d.length - b, 258), i = 0;
        while (i < n && d[a + i] == d[b + i]) i++;
        return i;
    }
    static byte[] deflate(byte[] d) {
        final int q = 8;
        Bits o = new Bits();
        int[][] table = new int[16384][];
        int[] count = new int[16384];
        o.out.write(0x78);
        o.out.write(0x5e);
        o.add(1, 1);
        o.add(1, 2);
        int i = 0;
        while (i < d.length - 3) {
            int h = hash(d, i), best = 3, at = -1;
            for (int j = 0; j < count[h]; j++)
                if (table[h][j] > i - 32768) {
                    int k = same(d, table[h][j], i);
                    if (k >= best) { best = k; at = table[h][j]; }
                }
            if (table[h] == null) table[h] = new int[2 * q];
            if (count[h] == 2 * q) { System.arraycopy(table[h], q, table[h], 0, q); count[h] = q; }
            table[h][count[h]++] = i;
            if (at >= 0) {   // (a better match one byte further: this byte goes alone)
                h = hash(d, i + 1);
                for (int j = 0; j < count[h]; j++)
                    if (table[h][j] > i - 32767 && same(d, table[h][j], i + 1) > best) { at = -1; break; }
            }
            if (at >= 0) {
                int far = i - at, j = 0;
                while (best > LENGTH[j + 1] - 1) j++;
                o.huff(j + 257);
                if (LENGTH_BITS[j] > 0) o.add(best - LENGTH[j], LENGTH_BITS[j]);
                for (j = 0; far > DIST[j + 1] - 1; ) j++;
                o.turned(j, 5);
                if (DIST_BITS[j] > 0) o.add(far - DIST[j], DIST_BITS[j]);
                i += best;
            } else o.huff(d[i++] & 255);
        }
        for (; i < d.length; i++) o.huff(d[i] & 255);
        o.huff(256);
        while (o.n != 0) o.add(0, 1);
        if (o.out.size() > d.length + 2 + (d.length + 32766) / 32767 * 5) return d;   // (kept as it is: pack does not take a longer one anyway)
        java.util.zip.Adler32 sum = new java.util.zip.Adler32();
        sum.update(d);
        byte[] end = ByteBuffer.allocate(4).putInt((int) sum.getValue()).array();
        o.out.write(end, 0, 4);
        return o.out.toByteArray();
    }
}
