#pragma once
#include <stdint.h>
#include <stddef.h>

#define PCM_SECOND 32000u
#define BLOCK_BYTES (60u * PCM_SECOND)

// Only split if another frame follows. Search the final six seconds of the
// minute for a quiet 200 ms interval. Unused bytes start the next segment.
static inline size_t split_point(const uint8_t *pcm) {
    size_t best = BLOCK_BYTES;
    uint64_t lowest = UINT64_MAX;
    for (size_t pos = BLOCK_BYTES - 6 * PCM_SECOND;
         pos <= BLOCK_BYTES - PCM_SECOND / 5; pos += PCM_SECOND/10) {
        uint64_t energy = 0;
        for (size_t i = pos; i < pos+PCM_SECOND/5; i += 2) {
            int32_t x = (int16_t)(pcm[i] | ((uint16_t)pcm[i+1] << 8));
            energy += (uint64_t)(x*x);
        }
        if (energy <= lowest) { lowest = energy; best = pos + PCM_SECOND/10; }
    }
    return best;
}
