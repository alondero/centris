package org.centris;

import java.io.IOException;

final class StuffItLzHuffman {
    private static final int LITERALS = 256, SYMBOLS = 321, LONG_MATCH = 0x13E, LONGER_MATCH = 0x13F, META_SYMBOLS = 37;
    private static final int SHORTEST_MATCH = 3, SHORTEST_LONG_MATCH = 65, MAX_LENGTH = 32;
    private static final String[] LITERAL_LENGTHS = {
        "45788999979998999999999a99aa9a9959999a999999997998999999999999999899889999999789799779999a9aaa9995987598879" +
            "988557a585899999a99a99aaaaaaa9aaaaaaa9aaaaaaaaaaaaaaa9aaaaaaa99aaaaaaaaaaaaaaaa9aaaaa9aaaaaaaaaaaaaaaaaaaaa" +
            "aaaaaaaaaa9aaaaaaaaaaa99aa9aaaaaaa9aaa9a956558999999aaa9aaaaaaaaaaaaaaaaaaaaa9a999a9a9a9a9aaa9a9aa999699a95",
        "4778788887878798889999aa9aaaaa9959899ba9899989788899999a999a99a988777889889988787a8779999aabbba986877577769" +
            "8676679666788889a9a9989aa9aa99aaaaaaa9aabaaaaaaababaa9baaaaaa99abababacabacbcacababbb9abbbccaaabbabaa9babab" +
            "bbabbcbbaaabaabbcaabbcbbab9cabbbababab9a97356677888999baaacdbccbdccbccdcededfdeffedffefeffefddeffeeggfffcfa",
        "6666698849898999899a8aaa9aaa9aa9998a9a9a9a9a99898999aaaa999a9a9978898999899a99898988899999aaaaa98898978898a" +
            "a89888a88889999aaaaa9799aaaaa9aaaaaa99aaaaaaaa9aaaaaa9aaaaaaa999aaaaaaaaaaaaaaa9aaaa989aaaaaaaaaa9aaa9aaaaa" +
            "aaaaaaaaa99aaaaaa9aaaaaa999aaaaaa99a998989466678899aaa9aaaaaaaaaaaaaaaaa7aaa7aa7777767a77a77767667766969a6a",
        "266778787889899988999aa98a9a9a9969899a999a9999888889999999999aa977888899789a88788a8889899a9bab998798868887a" +
            "978778a77789999ab9ba979aaabbaabaaabba9aabababaaababaa9aabaaaa9aaaababababbbacabababba8aababbbabababbb9abbab" +
            "bbabbbaaaaabaabbaa9baabbaaabaaaaaa9baa8a86566778889abaabbccabccccdddddcddfecefgccdfegfhifhgffffddaecdhhiah4",
        "79999999989997999999999a9a9a9a99597999997779778788779999777999999797777997997777797879999999999997877788679" +
            "77875695756779899999999a9aaa99aaaaaaa9aaaaaaaaaaa9aaa9aaa99a9999aaaaaaaaaaa9aaaaaaaaa9aaa9aaa999aaaaa9a9aa9" +
            "aa9aaaaaaa9aaaaaaaaaaaaaaa9aaaaaaa9a9a9aa9568877799999999999999999999999999aaaaaaaaaaaaaaaaaaaaaaa9aa5a8989",
    };
    private static final String[] AFTER_MATCH_LENGTHS = {
        "456677677768788889698989998a5979698a9a8899798989886998899a899a8a8888897a699b78898a7869a99a8b9b9a9898888a99a" +
            "a89888b98899a8baa8a9a899b9b9aabac9cabab9aababababaaa9998768bb9cac9bbbacbbacabaaababbb9cacbcabacbcbcbcacbcbb" +
            "acabacacacabbbabbbacbcaabb9cbcabacabacaba754667778877686779899abbbcbabcbcbccccbccbcbcbdbcadaeedefegffiii9i8",
        "566667777778787778888989899979886989898989898988888989899a8a899888788989798a8989898889999a9b9a9a88898889989" +
            "a89888b8789999a9a9a98899a9a9a8a9a9bab9baaab9b9a9b9baa9a998a9b999bab9b9b9bababab9aabaa8a9aab9b9aab9aa99a9a9a" +
            "9a9b9baa9a9b9b9b9a9b9b9b9a8b9a9a9a8a898987445666777788878899aaaaaabbaacbbccbccbccccccbcbdcdcdeeefdedeiih7g9",
        "56666777687879887789999a899a8a986a8a8a99999a998989899a9a998a9ba88889799a898b9a9a89999899aaacabaa89998988a9a" +
            "b8a998c8999989a9caaa87ba9ab9b7bacacab9b9cacaca9bcacab9a9a9bbc9a8cbc9cacadacacaca9aca98bacacacabac8cabaaac9b" +
            "acacbca9ac9aacababac8c9c8c8babab9a8a99898743556566778887779899b9b9899bcbccddcdedededddcddcddeeddeeeefihi8ga",
        "4566667767796887788869887989898969898a998a8a8989887999998a9a9a98789989997a9a99898988899a998b9baa88a88999a9a" +
            "b999989888aa998ababb989ab9abb9caaacbb9bbc9b9aaaac9bab9bbbabbc9aacbbab9babab9bb98babba7cbbbbbcacbdbacbababab" +
            "bbacbbabaaabacbcab9bababac9bbb9baa9baa9a974555667687899788a9aacabbbbabcbbbbbdcbcdcccdb9cd7dbdbabdffcefff6f5",
        "8abbbcbbc6bca5cccccccddeddcdcdcf4a79bba967896767877888888987a9aab786788987aa87887a767998bbbabbb8b676666876a" +
            "967667a656777a8b9d7egceeffggeffffffffefdeegfhehfhcedgchdheddeecdffefhehfefgcgfefgfghhffhhdeffdcgghefgffddfd" +
            "ghfhhhghehegfhffehfhfgffggehhffgfhfegggggc4455666777888899999aaababbbbbcccddcdceecddddecddeeedeeffdfdhhh9h7",
    };
    private static final String[] OFFSET_LENGTHS = {
        "56333333346",
        "5644333334446",
        "67443333344457",
        "36542333446",
        "67764322336",
    };
    private static final int[] META_CODES = {
        0x5d8, 0x58, 0x40, 0xc0, 0x0, 0x78, 0x2b, 0x14, 0xc, 0x1c, 0x1b, 0xb, 0x10, 0x20, 0x38, 0x18, 0xd8, 0xbd8, 0x180,
        0x680, 0x380, 0xf80, 0x780, 0x480, 0x80, 0x280, 0x3d8, 0xfd8, 0x7d8, 0x9d8, 0x1d8, 0x4, 0x1, 0x2, 0x7, 0x3, 0x8,
    };
    private static final String META_LENGTHS = "b8888765555656779cabbccbbbccccc522345";

    private static final class PrefixCode {
        private static final int NOTHING = Integer.MIN_VALUE;
        private int[] next = {NOTHING, NOTHING};

        static PrefixCode ofLengths(int[] lengths) throws IOException {
            PrefixCode made = new PrefixCode();
            int code = 0, left = lengths.length;
            for (int length = 1; length <= MAX_LENGTH && left > 0; length++) {
                for (int symbol = 0; symbol < lengths.length; symbol++) {
                    if (lengths[symbol] != length) continue;
                    made.add(symbol, Integer.reverse(code++) >>> (32 - length), length);
                    left--;
                }
                code <<= 1;
            }
            return made;
        }

        void add(int symbol, int lowBitFirst, int length) throws IOException {
            int node = 0;
            for (int bit = 0; bit < length; bit++) {
                int slot = node * 2 + (lowBitFirst >>> bit & 1);
                if (next[slot] < 0 && next[slot] != NOTHING) throw new IOException("damaged StuffIt code table");
                if (bit == length - 1) {
                    next[slot] = ~symbol;
                } else if (next[slot] == NOTHING) {
                    node = next.length / 2;
                    next = java.util.Arrays.copyOf(next, next.length + 2);
                    next[node * 2] = next[node * 2 + 1] = NOTHING;
                    next[slot] = node;
                } else {
                    node = next[slot];
                }
            }
        }
    }

    private final byte[] in;
    private int bit;

    private StuffItLzHuffman(byte[] in) {
        this.in = in;
    }

    static byte[] unpack(byte[] packed, int size) throws IOException {
        return new StuffItLzHuffman(packed).run(size);
    }

    private int bits(int count) throws IOException {
        if ((bit + (long) count + 7) / 8 > in.length) throw new IOException("StuffIt data ends early");
        int value = 0;
        for (int i = 0; i < count; i++, bit++) value |= (in[bit >> 3] >> (bit & 7) & 1) << i;
        return value;
    }

    private int symbol(PrefixCode code) throws IOException {
        int node = 0;
        while (true) {
            node = code.next[node * 2 + bits(1)];
            if (node == PrefixCode.NOTHING) throw new IOException("damaged StuffIt data");
            if (node < 0) return ~node;
        }
    }

    private static int[] lengths(String digits) {
        int[] out = new int[digits.length()];
        for (int i = 0; i < out.length; i++) out[i] = Character.digit(digits.charAt(i), 36);
        return out;
    }

    private PrefixCode readCode(PrefixCode meta, int symbols) throws IOException {
        int[] lengths = new int[symbols];
        int length = 0;
        for (int i = 0; i < symbols; i++) {
            int command = symbol(meta), repeats = 0;
            if (command == 31) length = -1;
            else if (command == 32) length++;
            else if (command == 33) length--;
            else if (command == 34) repeats = bits(1);
            else if (command == 35) repeats = bits(3) + 2;
            else if (command == 36) repeats = bits(6) + 10;
            else length = command + 1;
            if (i + repeats >= symbols) throw new IOException("damaged StuffIt code table");
            for (int last = i + repeats; i < last; i++) lengths[i] = length;
            lengths[i] = length;
        }
        return PrefixCode.ofLengths(lengths);
    }

    private byte[] run(int size) throws IOException {
        PrefixCode afterLiteral, afterMatch, offsets;
        int header = bits(8), preset = header >> 4;
        if (preset == 0) {
            PrefixCode meta = new PrefixCode();
            int[] metaLengths = lengths(META_LENGTHS);
            for (int i = 0; i < META_SYMBOLS; i++) meta.add(i, META_CODES[i], metaLengths[i]);
            afterLiteral = readCode(meta, SYMBOLS);
            afterMatch = (header & 8) != 0 ? afterLiteral : readCode(meta, SYMBOLS);
            offsets = readCode(meta, (header & 7) + 10);
        } else if (preset <= LITERAL_LENGTHS.length) {
            afterLiteral = PrefixCode.ofLengths(lengths(LITERAL_LENGTHS[preset - 1]));
            afterMatch = PrefixCode.ofLengths(lengths(AFTER_MATCH_LENGTHS[preset - 1]));
            offsets = PrefixCode.ofLengths(lengths(OFFSET_LENGTHS[preset - 1]));
        } else {
            throw new IOException("damaged StuffIt data");
        }
        byte[] out = new byte[size];
        PrefixCode code = afterLiteral;
        for (int at = 0; at < size;) {
            int symbol = symbol(code);
            if (symbol < LITERALS) {
                out[at++] = (byte) symbol;
                code = afterLiteral;
                continue;
            }
            code = afterMatch;
            int length;
            if (symbol < LONG_MATCH) length = symbol - LITERALS + SHORTEST_MATCH;
            else if (symbol == LONG_MATCH) length = bits(10) + SHORTEST_LONG_MATCH;
            else if (symbol == LONGER_MATCH) length = bits(15) + SHORTEST_LONG_MATCH;
            else throw new IOException("StuffIt data ends early");
            int width = symbol(offsets);
            int distance = width == 0 ? 1 : (1 << (width - 1)) + bits(width - 1) + 1;
            for (int end = Math.min(size, at + length); at < end; at++) out[at] = at < distance ? 0 : out[at - distance];
        }
        return out;
    }
}
