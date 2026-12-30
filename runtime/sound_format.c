#include "sound_format.h"

enum { SH_SAMPLES = 0, SH_LENGTH = 4, SH_RATE = 8, SH_ENCODE = 20, SH_DATA = 22 };
enum { SH_CHANNELS = 4, SH_FRAMES = 22, SH_SAMPLE_SIZE = 48, SH_LONG_DATA = 64 };
enum { CMP_FORMAT = 40, CMP_COMPRESSION = 56, CMP_SAMPLE_SIZE = 62 };
enum { stdSH = 0x00, cmpSH = 0xFE, extSH = 0xFF };
enum { DEFAULT_RATE = 22254, LOWEST_RATE = 1000 };
enum { COMM_SIZE = 18, SSND_PREFIX = 8, EXTENDED_BIAS = 16383 };

uint32_t frame_bytes(WaveFormat f) { return (uint32_t)(f.channels * f.bits / 8); }

static uint32_t be16(const uint8_t *p) { return (uint32_t)(p[0] << 8 | p[1]); }
static uint32_t be32(const uint8_t *p) { return be16(p) << 16 | be16(p + 2); }

static bool set_encoding(SampledSound *out, uint32_t encoding) {
    switch (encoding) {
    case FOURCC('N', 'O', 'N', 'E'):
    case FOURCC('t', 'w', 'o', 's'):
        out->signed_bytes = true;
        return true;
    case FOURCC('s', 'o', 'w', 't'):
        out->signed_bytes = out->little_endian = true;
        return true;
    case FOURCC('r', 'a', 'w', ' '):
        out->signed_bytes = false;
        return true;
    }
    char key[24];
    snprintf(key, sizeof key, "sndcmp%08X", encoding);
    rt_warn_once(key, "compressed sound '%c%c%c%c' is not supported", (int)(encoding >> 24), (int)(encoding >> 16 & 0xFF),
                 (int)(encoding >> 8 & 0xFF), (int)(encoding & 0xFF));
    return false;
}

static bool set_sample_size(SampledSound *out, uint32_t channels, uint32_t bits) {
    if (channels < 1 || channels > 2 || bits < 1 || bits > 16) {
        rt_warn_once("sndsize", "sound with %u channels of %u bits is not supported", channels, bits);
        return false;
    }
    out->format.channels = (int)channels;
    out->format.bits = bits > 8 ? 16 : 8;
    return true;
}

static void limit_frames(SampledSound *out, uint32_t available) {
    uint32_t most = available / frame_bytes(out->format);
    if (out->frames > most) out->frames = most;
}

bool sound_from_header(uint32_t header, uint32_t resource_end, SampledSound *out) {
    memset(out, 0, sizeof *out);
    uint32_t encode = RD8(header + SH_ENCODE), rate = RD16(header + SH_RATE), data = header + SH_LONG_DATA;
    out->format = (WaveFormat){rate < LOWEST_RATE ? DEFAULT_RATE : rate, 1, 8};
    if (encode == stdSH) {
        data = header + SH_DATA;
        out->frames = RD32(header + SH_LENGTH);
    } else if (encode == extSH || encode == cmpSH) {
        if (resource_end && data > resource_end) return false;
        bool compressed = encode == cmpSH && RD16(header + CMP_COMPRESSION);
        if (compressed) {
            uint32_t format = RD32(header + CMP_FORMAT);
            if (!set_encoding(out, format ? format : FOURCC('M', 'A', 'C', 'E'))) return false;
        }
        uint32_t bits = RD16(header + (encode == extSH ? SH_SAMPLE_SIZE : CMP_SAMPLE_SIZE));
        if (bits != 8 && bits != 16) {
            rt_warn_once("sndbits", "a sound header with samples of %u bits is not supported", bits);
            return false;
        }
        if (!set_sample_size(out, RD32(header + SH_CHANNELS), bits)) return false;
        out->frames = RD32(header + SH_FRAMES);
    } else {
        rt_warn_once("sndenc", "unsupported sound encoding %u", encode);
        return false;
    }
    uint32_t elsewhere = resource_end ? 0 : RD32(header + SH_SAMPLES);
    uint32_t samples = (elsewhere ? elsewhere : data) & ADDR_MASK;
    limit_frames(out, (resource_end ? resource_end : ADDR_MASK + 1) - samples);
    out->samples = mem + samples;
    return true;
}

static uint32_t rate_from_extended(const uint8_t *p) {
    int shift = EXTENDED_BIAS + 31 - (int)(be16(p) & 0x7FFF);
    return shift < 0 || shift > 31 ? 0 : be32(p + 2) >> shift;
}

bool sound_from_aiff(const uint8_t *file, uint32_t size, SampledSound *out) {
    memset(out, 0, sizeof *out);
    if (size < 12 || be32(file) != FOURCC('F', 'O', 'R', 'M')) return false;
    uint32_t kind = be32(file + 8), available = 0;
    if (kind != FOURCC('A', 'I', 'F', 'F') && kind != FOURCC('A', 'I', 'F', 'C')) return false;
    bool described = false;
    for (uint64_t at = 12; at + 8 <= size;) {
        const uint8_t *chunk = file + at + 8;
        uint32_t type = be32(file + at), length = be32(file + at + 4), rest = (uint32_t)(size - at - 8);
        uint32_t held = length < rest ? length : rest;
        if (type == FOURCC('C', 'O', 'M', 'M') && held >= COMM_SIZE) {
            uint32_t encoding = kind == FOURCC('A', 'I', 'F', 'C') && held >= COMM_SIZE + 4 ? be32(chunk + COMM_SIZE)
                                                                                           : FOURCC('N', 'O', 'N', 'E');
            if (!set_encoding(out, encoding) || !set_sample_size(out, be16(chunk), be16(chunk + 6))) return false;
            out->frames = be32(chunk + 2);
            out->format.rate = rate_from_extended(chunk + 8);
            described = out->format.rate >= LOWEST_RATE;
        } else if (type == FOURCC('S', 'S', 'N', 'D') && held >= SSND_PREFIX && be32(chunk) <= held - SSND_PREFIX) {
            out->samples = chunk + SSND_PREFIX + be32(chunk);
            available = held - SSND_PREFIX - be32(chunk);
        }
        at += 8 + (uint64_t)length + (length & 1);
    }
    if (!described || !out->samples) return false;
    limit_frames(out, available);
    return true;
}

uint8_t *sound_host_samples(const SampledSound *sound) {
    uint32_t bytes = sound->frames * frame_bytes(sound->format);
    uint8_t *out = (uint8_t *)malloc(bytes ? bytes : 1);
    if (!out) return NULL;
    if (sound->format.bits == 8) {
        uint8_t flip = sound->signed_bytes ? 0x80 : 0;
        for (uint32_t i = 0; i < bytes; i++) out[i] = sound->samples[i] ^ flip;
        return out;
    }
    for (uint32_t i = 0; i + 1 < bytes; i += 2) {
        const uint8_t *p = sound->samples + i;
        uint16_t sample = (uint16_t)(sound->little_endian ? p[1] << 8 | p[0] : p[0] << 8 | p[1]);
        memcpy(out + i, &sample, sizeof sample);
    }
    return out;
}
