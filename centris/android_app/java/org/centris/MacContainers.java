package org.centris;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.IOException;
import java.io.InputStream;
import java.nio.ByteBuffer;
import java.nio.channels.FileChannel;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.Enumeration;
import java.util.HashMap;
import java.util.List;
import java.util.Map;
import java.util.TreeMap;
import java.util.zip.ZipEntry;
import java.util.zip.ZipFile;

final class MacContainers {
    interface Finder {
        boolean wants(long size);

        void found(byte[] fork);

        boolean finished();
    }

    private static final int MAX_NESTING = 4, MAX_FORK = 1 << 27, SECTOR = 512, HEAD = 1100;
    private static final int STUFFIT_HEADER = 22, STUFFIT_ENTRY = 112, FOLDER_START = 32, FOLDER_END = 33;
    private static final int STUFFIT5_ENTRY = 0xA5A5A5A5, STUFFIT5_DIRECTORY = 0x40, STUFFIT5_ENCRYPTED = 0x20;
    private static final int STORED = 0, LZ_HUFFMAN = 13, ARSENIC = 15;
    private static final String STUFFIT5_NAME = "StuffIt (c)1997-";
    private static final int INSTALLER_SEGMENT = 0x21CF, NEWER_INSTALLER_SEGMENT = 0x41A7, SEGMENT_HEADER = 100;
    private static final String MISSING_DISK = "a disk of the installer is missing";
    private static final int RAW_SECTOR = 2352, RAW_SECTOR_MODE = 15, SECTOR_DATA = 2048;
    private static final byte[] RAW_SECTOR_SYNC = {0, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, 0};
    private static final int CATALOG_FILE = 4, FILE_RECORD = 2, EXTENTS_PER_RECORD = 3, RESOURCE_FORK = 0xFF;

    private final Finder finder;
    private final Map<String, TreeMap<Integer, byte[]>> segmentedArchives = new TreeMap<>();
    private long segmentBytes;
    private String problem;

    private MacContainers(Finder finder) {
        this.finder = finder;
    }

    static String search(File file, Finder finder) throws IOException {
        MacContainers search = new MacContainers(finder);
        try (ZipFile zip = openZip(file)) {
            if (zip != null) {
                search.readZip(zip);
                search.readSegmentedArchives();
                return search.problem;
            }
        }
        try (FileInputStream in = new FileInputStream(file); FileChannel channel = in.getChannel()) {
            if (channel.size() > Integer.MAX_VALUE) throw new IOException("the file is too large");
            search.visit(channel.map(FileChannel.MapMode.READ_ONLY, 0, channel.size()), 0);
        }
        search.readSegmentedArchives();
        return search.problem;
    }

    private static ZipFile openZip(File file) throws IOException {
        try (InputStream in = new FileInputStream(file)) {
            if (in.read() != 'P' || in.read() != 'K') return null;
        }
        return new ZipFile(file);
    }

    private void readZip(ZipFile zip) throws IOException {
        for (Enumeration<? extends ZipEntry> all = zip.entries(); all.hasMoreElements() && !finder.finished();) {
            ZipEntry entry = all.nextElement();
            long size = entry.getSize();
            if (entry.isDirectory() || size == 0) continue;
            if (size < 0 || size > MAX_FORK) {
                report("a file in the zip file is too large");
                continue;
            }
            try (InputStream in = zip.getInputStream(entry)) {
                byte[] head = readFully(in, (int) Math.min(size, HEAD));
                if (!finder.wants(size) && !isContainer(ByteBuffer.wrap(head), size)) continue;
                byte[] whole = java.util.Arrays.copyOf(head, (int) size);
                byte[] rest = readFully(in, whole.length - head.length);
                System.arraycopy(rest, 0, whole, head.length, rest.length);
                offer(whole, 1);
            }
        }
    }

    private static byte[] readFully(InputStream in, int size) throws IOException {
        byte[] out = new byte[size];
        for (int at = 0, n; at < size; at += n) {
            n = in.read(out, at, size - at);
            if (n < 0) throw new IOException("the zip file is damaged");
        }
        return out;
    }

    private void offer(byte[] fork, int nesting) {
        if (finder.wants(fork.length)) finder.found(fork);
        if (isSegment(ByteBuffer.wrap(fork))) {
            if (segmentBytes + fork.length <= MAX_FORK) keepSegment(fork);
            else report("the installer is too large");
        }
        if (!finder.finished() && nesting < MAX_NESTING) visit(ByteBuffer.wrap(fork), nesting);
    }

    private void visit(ByteBuffer data, int nesting) {
        try {
            if (isRawSector(data, 0)) visit(cookedSectors(data), nesting);
            else if (isStuffIt(data)) readStuffIt(data, nesting);
            else if (isStuffIt5(data)) readStuffIt5(data, nesting);
            else if (isHfs(data, 0)) readHfs(data, nesting);
            else if (isDiskCopy(data)) visit(slice(data, 84, data.getInt(64)), nesting);
            else if (isPartitioned(data)) readPartitions(data, nesting);
            else if (isMacBinary(data, data.limit())) readMacBinary(data, nesting);
        } catch (IOException | RuntimeException e) {
            report(e instanceof IOException ? e.getMessage() : "the file is damaged");
        }
    }

    private void report(String found) {
        if (problem == null) problem = found;
    }

    private static boolean isSegment(ByteBuffer data) {
        if (data.limit() <= SEGMENT_HEADER) return false;
        int signature = u16(data, 0);
        return signature == INSTALLER_SEGMENT || signature == NEWER_INSTALLER_SEGMENT;
    }

    private void keepSegment(byte[] segment) {
        ByteBuffer header = ByteBuffer.wrap(segment);
        int titleEnd = Math.min(5 + u8(header, 4), SEGMENT_HEADER);
        String archive = u16(header, 0) + new String(segment, 5, titleEnd - 5, StandardCharsets.ISO_8859_1);
        TreeMap<Integer, byte[]> segments = segmentedArchives.get(archive);
        if (segments == null) segmentedArchives.put(archive, segments = new TreeMap<>());
        byte[] replaced = segments.put(u16(header, 2), segment);
        segmentBytes += segment.length - (replaced == null ? 0 : replaced.length);
    }

    private void readSegmentedArchives() {
        for (TreeMap<Integer, byte[]> segments : new ArrayList<>(segmentedArchives.values())) {
            if (finder.finished()) return;
            if (segments.firstKey() != 1 || segments.lastKey() != segments.size()) {
                report(MISSING_DISK);
                continue;
            }
            ByteArrayOutputStream whole = new ByteArrayOutputStream();
            for (byte[] segment : segments.values()) whole.write(segment, SEGMENT_HEADER, segment.length - SEGMENT_HEADER);
            ByteBuffer archive = ByteBuffer.wrap(whole.toByteArray());
            if (statedLength(archive) > archive.limit()) report(MISSING_DISK);
            visit(archive, 1);
        }
    }

    private static long statedLength(ByteBuffer archive) {
        if (isStuffIt(archive)) return archive.getInt(6) & 0xFFFFFFFFL;
        if (isStuffIt5(archive)) return archive.getInt(84) & 0xFFFFFFFFL;
        return 0;
    }

    private static boolean isContainer(ByteBuffer head, long size) {
        return isRawSector(head, 0) || isStuffIt(head) || isStuffIt5(head) || isHfs(head, 0) || isDiskCopy(head) || isPartitioned(head) || isMacBinary(head, size)
                || isSegment(head);
    }

    private static int u16(ByteBuffer data, int at) {
        return data.getShort(at) & 0xFFFF;
    }

    private static int u8(ByteBuffer data, int at) {
        return data.get(at) & 0xFF;
    }

    private static boolean says(ByteBuffer data, int at, String text) {
        if (data.limit() < at + text.length()) return false;
        for (int i = 0; i < text.length(); i++) if (data.get(at + i) != text.charAt(i)) return false;
        return true;
    }

    private static ByteBuffer slice(ByteBuffer data, long at, long length) throws IOException {
        if (at < 0 || length < 0 || at + length > data.limit()) throw new IOException("the file is damaged or incomplete");
        ByteBuffer part = data.duplicate();
        part.position((int) at);
        part.limit((int) (at + length));
        return part.slice();
    }

    private static byte[] bytes(ByteBuffer data, long at, long length) throws IOException {
        ByteBuffer part = slice(data, at, length);
        byte[] out = new byte[part.remaining()];
        part.get(out);
        return out;
    }

    private static boolean isStuffIt(ByteBuffer data) {
        return says(data, 0, "SIT!") && says(data, 10, "rLau");
    }

    private void readStuffIt(ByteBuffer data, int nesting) throws IOException {
        for (long at = STUFFIT_HEADER; at + STUFFIT_ENTRY <= data.limit() && !finder.finished();) {
            ByteBuffer entry = slice(data, at, STUFFIT_ENTRY);
            int resourceMethod = u8(entry, 0), dataMethod = u8(entry, 1);
            at += STUFFIT_ENTRY;
            if (isFolderMark(resourceMethod) || isFolderMark(dataMethod)) continue;
            long resourcePacked = entry.getInt(92) & 0xFFFFFFFFL, dataPacked = entry.getInt(96) & 0xFFFFFFFFL;
            unpackFork(data, at, resourcePacked, entry.getInt(84), resourceMethod, u16(entry, 100), nesting, true);
            unpackFork(data, at + resourcePacked, dataPacked, entry.getInt(88), dataMethod, u16(entry, 102), nesting, false);
            at += resourcePacked + dataPacked;
        }
    }

    private static boolean isFolderMark(int method) {
        return method == FOLDER_START || method == FOLDER_END;
    }

    private static boolean isStuffIt5(ByteBuffer data) {
        return says(data, 0, STUFFIT5_NAME) && data.limit() > 100 && data.get(82) == 5;
    }

    private void readStuffIt5(ByteBuffer data, int nesting) throws IOException {
        long at = data.getInt(94) & 0xFFFFFFFFL;
        for (int left = u16(data, 92); left > 0 && !finder.finished(); left--) {
            ByteBuffer entry = slice(data, at, data.limit() - at);
            if (entry.getInt(0) != STUFFIT5_ENTRY) throw new IOException("the StuffIt file is damaged");
            int version = u8(entry, 4), headerSize = u16(entry, 6), flags = u8(entry, 9);
            boolean directory = (flags & STUFFIT5_DIRECTORY) != 0;
            if (directory && entry.getInt(34) == -1) {
                at += 48;
                left++;
                continue;
            }
            if (!directory && (flags & STUFFIT5_ENCRYPTED) != 0) throw new IOException("the StuffIt file needs a password");
            int second = headerSize, bodyAt = second + (version == 1 ? 36 : 32);
            boolean hasResources = (u16(entry, second) & 1) != 0;
            int resourceHeader = bodyAt;
            if (hasResources) bodyAt += 14;
            at += bodyAt;
            if (directory) {
                left += u16(entry, 46);
                continue;
            }
            long resourcePacked = hasResources ? entry.getInt(resourceHeader + 4) & 0xFFFFFFFFL : 0;
            long dataPacked = entry.getInt(38) & 0xFFFFFFFFL;
            if (hasResources) {
                unpackFork(data, at, resourcePacked, entry.getInt(resourceHeader), u8(entry, resourceHeader + 12),
                        u16(entry, resourceHeader + 8), nesting, true);
            }
            unpackFork(data, at + resourcePacked, dataPacked, entry.getInt(34), u8(entry, 46), u16(entry, 42), nesting, false);
            at += resourcePacked + dataPacked;
        }
    }

    private void unpackFork(ByteBuffer data, long at, long packed, int size, int method, int crc, int nesting, boolean resources)
            throws IOException {
        ByteBuffer body = slice(data, at, packed);
        if (size == 0 || resources && !finder.wants(size)) return;
        if (size < 0 || size > MAX_FORK) throw new IOException("the StuffIt file is damaged");
        byte[] fork;
        if (method == STORED) fork = bytes(body, 0, size);
        else if (method == LZ_HUFFMAN) fork = StuffItLzHuffman.unpack(bytes(body, 0, packed), size);
        else if (method == ARSENIC) fork = StuffItArsenic.unpack(bytes(body, 0, packed), size);
        else throw new IOException("the StuffIt file uses compression method " + method + ", which this app cannot read");
        if (method != ARSENIC && crc16(fork) != crc) throw new IOException("the StuffIt file is damaged");
        offer(fork, nesting + 1);
    }

    private static int crc16(byte[] data) {
        int crc = 0;
        for (byte b : data) {
            crc ^= b & 0xFF;
            for (int bit = 0; bit < 8; bit++) crc = crc >> 1 ^ (0xA001 & -(crc & 1));
        }
        return crc;
    }

    private static boolean isMacBinary(ByteBuffer head, long size) {
        if (head.limit() < 128 || head.get(0) != 0 || head.get(74) != 0 || head.get(82) != 0) return false;
        int nameLength = u8(head, 1);
        long dataSize = head.getInt(83), resourceSize = head.getInt(87);
        if (nameLength < 1 || nameLength > 63 || dataSize < 0 || resourceSize < 0 || dataSize + resourceSize == 0) return false;
        long end = 128 + padded(dataSize) + resourceSize;
        return end <= size && size <= padded(end) + 128;
    }

    private static long padded(long size) {
        return (size + 127) / 128 * 128;
    }

    private void readMacBinary(ByteBuffer data, int nesting) throws IOException {
        long dataSize = data.getInt(83), resourceSize = data.getInt(87);
        offer(bytes(data, 128, dataSize), nesting + 1);
        offer(bytes(data, 128 + padded(dataSize), resourceSize), nesting + 1);
    }

    private static boolean isDiskCopy(ByteBuffer data) {
        return data.limit() > 84 && u16(data, 82) == 0x0100 && u8(data, 0) < 64;
    }

    private static boolean isRawSector(ByteBuffer data, int at) {
        if (data.limit() <= at + RAW_SECTOR_MODE || rawDataStart(data, at) < 0) return false;
        for (int i = 0; i < RAW_SECTOR_SYNC.length; i++) if (data.get(at + i) != RAW_SECTOR_SYNC[i]) return false;
        return true;
    }

    private static int rawDataStart(ByteBuffer data, int at) {
        int mode = u8(data, at + RAW_SECTOR_MODE);
        return mode == 1 ? 16 : mode == 2 ? 24 : -1;
    }

    private static ByteBuffer cookedSectors(ByteBuffer data) throws IOException {
        int sectors = 0;
        while ((sectors + 1) * (long) RAW_SECTOR <= data.limit() && isRawSector(data, sectors * RAW_SECTOR)) sectors++;
        byte[] out = new byte[sectors * SECTOR_DATA];
        for (int i = 0; i < sectors; i++) {
            int at = i * RAW_SECTOR;
            slice(data, at + rawDataStart(data, at), SECTOR_DATA).get(out, i * SECTOR_DATA, SECTOR_DATA);
        }
        return ByteBuffer.wrap(out);
    }

    private static boolean isPartitioned(ByteBuffer data) {
        return says(data, 0, "ER") || says(data, SECTOR, "PM");
    }

    private void readPartitions(ByteBuffer data, int nesting) throws IOException {
        for (int unit : new int[] {SECTOR, 4 * SECTOR}) {
            for (int entry = unit; says(data, entry, "PM") && entry + 80 <= data.limit(); entry += unit) {
                long start = (data.getInt(entry + 8) & 0xFFFFFFFFL) * unit, length = (data.getInt(entry + 12) & 0xFFFFFFFFL) * unit;
                if (start + length > data.limit() || !isHfs(data, start)) continue;
                readHfs(slice(data, start, length), nesting);
                return;
            }
        }
    }

    private static boolean isHfs(ByteBuffer data, long at) {
        return at + 1026 <= data.limit() && says(data, (int) at + 1024, "BD");
    }

    private static int[] extents(ByteBuffer record, int at) {
        int[] out = new int[EXTENTS_PER_RECORD * 2];
        for (int i = 0; i < out.length; i++) out[i] = u16(record, at + 2 * i);
        return out;
    }

    private static final class Volume {
        final ByteBuffer data;
        final long blockSize, firstBlock;
        final Map<Long, int[]> moreExtents = new HashMap<>();

        Volume(ByteBuffer data) {
            this.data = data;
            blockSize = data.getInt(1024 + 20) & 0xFFFFFFFFL;
            firstBlock = u16(data, 1024 + 28) * (long) SECTOR;
        }

        static long key(int file, int fork, int startBlock) {
            return (long) file << 24 | (fork == 0 ? 0 : 1L << 16) | startBlock;
        }

        byte[] read(int file, int fork, int size, int[] extents) throws IOException {
            if (size < 0 || size > data.limit()) throw new IOException("the disk image is damaged");
            byte[] out = new byte[size];
            int at = 0, blocks = 0;
            while (at < size) {
                int before = blocks;
                for (int i = 0; i < extents.length && at < size; i += 2) {
                    int length = (int) Math.min(size - at, extents[i + 1] * blockSize);
                    slice(data, firstBlock + extents[i] * blockSize, length).get(out, at, length);
                    at += length;
                    blocks += extents[i + 1];
                }
                if (at >= size) break;
                extents = moreExtents.get(key(file, fork, blocks));
                if (extents == null || blocks == before) throw new IOException("the disk image is damaged");
            }
            return out;
        }
    }

    private static List<ByteBuffer> leafRecords(byte[] tree) throws IOException {
        List<ByteBuffer> records = new ArrayList<>();
        ByteBuffer data = ByteBuffer.wrap(tree);
        if (tree.length < SECTOR) return records;
        int nodeSize = u16(data, 32), visited = 0;
        if (nodeSize < SECTOR) throw new IOException("the disk image is damaged");
        for (long node = data.getInt(24); node > 0; visited++) {
            if (visited > tree.length / nodeSize) throw new IOException("the disk image is damaged");
            ByteBuffer leaf = slice(data, node * nodeSize, nodeSize);
            for (int i = 0; i < u16(leaf, 10); i++) {
                int from = u16(leaf, nodeSize - 2 * (i + 1)), to = u16(leaf, nodeSize - 2 * (i + 2));
                records.add(slice(leaf, from, to - from));
            }
            node = leaf.getInt(0);
        }
        return records;
    }

    private void readHfs(ByteBuffer data, int nesting) throws IOException {
        Volume volume = new Volume(data);
        byte[] overflow = volume.read(3, 0, data.getInt(1024 + 130), extents(data, 1024 + 134));
        for (ByteBuffer record : leafRecords(overflow)) {
            int fork = u8(record, 1), file = record.getInt(2), start = u16(record, 6);
            volume.moreExtents.put(Volume.key(file, fork, start), extents(record, 8));
        }
        byte[] catalog = volume.read(CATALOG_FILE, 0, data.getInt(1024 + 146), extents(data, 1024 + 150));
        for (ByteBuffer record : leafRecords(catalog)) {
            int body = u8(record, 0) + 2 & ~1;
            if (finder.finished()) return;
            if (record.limit() < body + 98 || record.get(body) != FILE_RECORD) continue;
            int file = record.getInt(body + 20), dataSize = record.getInt(body + 26), resourceSize = record.getInt(body + 36);
            if (resourceSize != 0 && finder.wants(resourceSize)) {
                offer(volume.read(file, RESOURCE_FORK, resourceSize, extents(record, body + 86)), nesting + 1);
            }
            if (dataSize != 0) offer(volume.read(file, 0, dataSize, extents(record, body + 74)), nesting + 1);
        }
    }
}
