#pragma once
#include "runtime.h"

typedef struct {
    uint32_t rate;
    int channels, bits;
} WaveFormat;

typedef struct {
    WaveFormat format;
    const uint8_t *samples;
    uint32_t frames;
    bool signed_bytes, little_endian;
} SampledSound;

uint32_t frame_bytes(WaveFormat f);
bool sound_from_header(uint32_t header, uint32_t resource_end, SampledSound *out);
bool sound_from_aiff(const uint8_t *file, uint32_t size, SampledSound *out);
uint8_t *sound_host_samples(const SampledSound *sound);
