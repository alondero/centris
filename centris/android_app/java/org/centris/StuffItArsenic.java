package org.centris;

import java.io.IOException;
import java.util.zip.CRC32;

final class StuffItArsenic {
    private static final int CODE_BITS = 26, FULL_RANGE = 1 << (CODE_BITS - 1), HALF_RANGE = 1 << (CODE_BITS - 2);
    private static final int END_OF_BLOCK = 10, RUN_LENGTH = 4;
    private static final int[] FLIP_DISTANCES = {
        0xee, 0x56, 0xf8, 0xc3, 0x9d, 0x9f, 0xae, 0x2c, 0xad, 0xcd, 0x24, 0x9d, 0xa6, 0x101, 0x18, 0xb9, 0xa1, 0x82, 0x75,
        0xe9, 0x9f, 0x55, 0x66, 0x6a, 0x86, 0x71, 0xdc, 0x84, 0x56, 0x96, 0x56, 0xa1, 0x84, 0x78, 0xb7, 0x32, 0x6a, 0x3,
        0xe3, 0x2, 0x11, 0x101, 0x8, 0x44, 0x83, 0x100, 0x43, 0xe3, 0x1c, 0xf0, 0x86, 0x6a, 0x6b, 0xf, 0x3, 0x2d, 0x86,
        0x17, 0x7b, 0x10, 0xf6, 0x80, 0x78, 0x7a, 0xa1, 0xe1, 0xef, 0x8c, 0xf6, 0x87, 0x4b, 0xa7, 0xe2, 0x77, 0xfa, 0xb8,
        0x81, 0xee, 0x77, 0xc0, 0x9d, 0x29, 0x20, 0x27, 0x71, 0x12, 0xe0, 0x6b, 0xd1, 0x7c, 0xa, 0x89, 0x7d, 0x87, 0xc4,
        0x101, 0xc1, 0x31, 0xaf, 0x38, 0x3, 0x68, 0x1b, 0x76, 0x79, 0x3f, 0xdb, 0xc7, 0x1b, 0x36, 0x7b, 0xe2, 0x63, 0x81,
        0xee, 0xc, 0x63, 0x8b, 0x78, 0x38, 0x97, 0x9b, 0xd7, 0x8f, 0xdd, 0xf2, 0xa3, 0x77, 0x8c, 0xc3, 0x39, 0x20, 0xb3,
        0x12, 0x11, 0xe, 0x17, 0x42, 0x80, 0x2c, 0xc4, 0x92, 0x59, 0xc8, 0xdb, 0x40, 0x76, 0x64, 0xb4, 0x55, 0x1a, 0x9e,
        0xfe, 0x5f, 0x6, 0x3c, 0x41, 0xef, 0xd4, 0xaa, 0x98, 0x29, 0xcd, 0x1f, 0x2, 0xa8, 0x87, 0xd2, 0xa0, 0x93, 0x98,
        0xef, 0xc, 0x43, 0xed, 0x9d, 0xc2, 0xeb, 0x81, 0xe9, 0x64, 0x23, 0x68, 0x1e, 0x25, 0x57, 0xde, 0x9a, 0xcf, 0x7f,
        0xe5, 0xba, 0x41, 0xea, 0xea, 0x36, 0x1a, 0x28, 0x79, 0x20, 0x5e, 0x18, 0x4e, 0x7c, 0x8e, 0x58, 0x7a, 0xef, 0x91,
        0x2, 0x93, 0xbb, 0x56, 0xa1, 0x49, 0x1b, 0x79, 0x92, 0xf3, 0x58, 0x4f, 0x52, 0x9c, 0x2, 0x77, 0xaf, 0x2a, 0x8f,
        0x49, 0xd0, 0x99, 0x4d, 0x98, 0x101, 0x60, 0x93, 0x100, 0x75, 0x31, 0xce, 0x49, 0x20, 0x56, 0x57, 0xe2, 0xf5, 0x26,
        0x2b, 0x8a, 0xbf, 0xde, 0xd0, 0x83, 0x34, 0xf4, 0x17,
    };

    private static final class Model {
        final int first, step, limit;
        final int[] weight;
        int total;

        Model(int first, int last, int step, int limit) {
            this.first = first;
            this.step = step;
            this.limit = limit;
            weight = new int[last - first + 1];
            reset();
        }

        void reset() {
            java.util.Arrays.fill(weight, step);
            total = step * weight.length;
        }

        void seen(int index) {
            weight[index] += step;
            total += step;
            if (total <= limit) return;
            total = 0;
            for (int i = 0; i < weight.length; i++) total += weight[i] = weight[i] + 1 >> 1;
        }
    }

    private final byte[] in;
    private long bit;
    private int range = FULL_RANGE, code;
    private final Model bits = new Model(0, 1, 1, 256), selector = new Model(0, END_OF_BLOCK, 8, 1024);
    private final Model[] ranks = {
        new Model(2, 3, 8, 1024), new Model(4, 7, 4, 1024), new Model(8, 15, 4, 1024), new Model(16, 31, 4, 1024),
        new Model(32, 63, 2, 1024), new Model(64, 127, 2, 1024), new Model(128, 255, 1, 1024),
    };

    private StuffItArsenic(byte[] in) throws IOException {
        this.in = in;
        for (int i = 0; i < CODE_BITS; i++) code = code << 1 | nextBit();
    }

    static byte[] unpack(byte[] packed, int size) throws IOException {
        return new StuffItArsenic(packed).run(size);
    }

    private int nextBit() throws IOException {
        int at = (int) (bit >> 3), value = at < in.length ? in[at] >> (7 - (int) (bit & 7)) & 1 : 0;
        if (at > in.length + CODE_BITS) throw new IOException("StuffIt data ends early");
        bit++;
        return value;
    }

    private int symbol(Model model) throws IOException {
        int unit = range / model.total, wanted = code / unit, below = 0, index = 0;
        while (index < model.weight.length - 1 && below + model.weight[index] <= wanted) below += model.weight[index++];
        code -= unit * below;
        range = below + model.weight[index] == model.total ? range - unit * below : unit * model.weight[index];
        while (range <= HALF_RANGE) {
            range <<= 1;
            code = code << 1 | nextBit();
        }
        model.seen(index);
        return model.first + index;
    }

    private int number(int width) throws IOException {
        int value = 0;
        for (int i = 0; i < width; i++) value |= symbol(bits) << i;
        return value;
    }

    private static byte moveToFront(byte[] order, int rank) {
        byte value = order[rank];
        System.arraycopy(order, 0, order, 1, rank);
        order[0] = value;
        return value;
    }

    private int readBlock(byte[] block) throws IOException {
        byte[] order = new byte[256];
        for (int i = 0; i < order.length; i++) order[i] = (byte) i;
        int length = 0;
        while (true) {
            int selected = symbol(selector);
            long zeros = 0;
            for (long place = 1; selected < 2; place *= 2) {
                zeros += (selected + 1) * place;
                if (length + zeros > block.length) throw new IOException("damaged StuffIt data");
                selected = symbol(selector);
            }
            if (zeros > 0) java.util.Arrays.fill(block, length, length += (int) zeros, order[0]);
            if (selected == END_OF_BLOCK) return length;
            int rank = selected == 2 ? 1 : symbol(ranks[selected - 3]);
            if (length >= block.length) throw new IOException("damaged StuffIt data");
            block[length++] = moveToFront(order, rank);
        }
    }

    private static int[] successors(byte[] block, int length) {
        int[] start = new int[257], next = new int[length];
        for (int i = 0; i < length; i++) start[(block[i] & 0xFF) + 1]++;
        for (int i = 0; i < 256; i++) start[i + 1] += start[i];
        for (int i = 0; i < length; i++) next[start[block[i] & 0xFF]++] = i;
        return next;
    }

    private byte[] run(int size) throws IOException {
        if (number(8) != 'A' || number(8) != 's') throw new IOException("damaged StuffIt data");
        int blockBits = number(4) + 9;
        byte[] block = new byte[1 << blockBits], out = new byte[size];
        int at = 0, expected = 0;
        boolean last = symbol(bits) != 0;
        while (!last) {
            boolean flipped = symbol(bits) != 0;
            int index = number(blockBits), length = readBlock(block);
            if (index >= length) throw new IOException("damaged StuffIt data");
            selector.reset();
            for (Model model : ranks) model.reset();
            if (symbol(bits) != 0) {
                expected = number(32);
                last = true;
            }
            int[] next = successors(block, length);
            int flip = 0, flipAt = FLIP_DISTANCES[0], run = 0, previous = 0;
            for (int i = 0; i < length; i++) {
                index = next[index];
                int value = block[index] & 0xFF;
                if (flipped && flipAt == i) {
                    value ^= 1;
                    flip = flip + 1 & 0xFF;
                    flipAt += FLIP_DISTANCES[flip];
                }
                int copies = 1;
                if (run == RUN_LENGTH) {
                    run = 0;
                    copies = value;
                } else if (value == previous) {
                    run++;
                } else {
                    run = 1;
                    previous = value;
                }
                if (at + copies > size) throw new IOException("damaged StuffIt data");
                java.util.Arrays.fill(out, at, at += copies, (byte) previous);
            }
        }
        CRC32 crc = new CRC32();
        crc.update(out);
        if (at != size || (int) crc.getValue() != expected) throw new IOException("damaged StuffIt data");
        return out;
    }
}
