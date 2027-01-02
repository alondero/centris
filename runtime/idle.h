#ifndef CENTRIS_IDLE_H
#define CENTRIS_IDLE_H

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    uint32_t drawings;
    uint64_t left_us;
    int calls;
} IdleWatch;

static inline bool idle_for(IdleWatch *w, uint32_t drawings, uint64_t now_us, int longest_gap_us, int enough_calls) {
    bool went_on = drawings == w->drawings && now_us - w->left_us <= (uint64_t)longest_gap_us;
    w->drawings = drawings;
    w->calls = !went_on ? 1 : w->calls < enough_calls ? w->calls + 1 : enough_calls;
    return w->calls == enough_calls;
}

#endif
