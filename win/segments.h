#pragma once
#include <stdint.h>
#include <stddef.h>

#define PCM_SECOND 32000u
#define BLOCK_BYTES (60u * PCM_SECOND)

// Only split if another frame follows. Search the final six seconds of the
// minute for a quiet 200 ms interval. Unused bytes start the next segment.
static inline size_t quiet_cut(const uint8_t *pcm,size_t block) {
    size_t best = block;
    uint64_t lowest = UINT64_MAX;
    for (size_t pos = block - (block>=12*PCM_SECOND?6:2) * PCM_SECOND;
         pos <= block - PCM_SECOND / 5; pos += PCM_SECOND/10) {
        uint64_t energy = 0;
        for (size_t i = pos; i < pos+PCM_SECOND/5; i += 2) {
            int32_t x = (int16_t)(pcm[i] | ((uint16_t)pcm[i+1] << 8));
            energy += (uint64_t)(x*x);
        }
        if (energy <= lowest) { lowest = energy; best = pos + PCM_SECOND/10; }
    }
    return best;
}

static inline size_t split_point(const uint8_t *pcm) { return quiet_cut(pcm,BLOCK_BYTES); }

#include <stdio.h>
static inline int format_prefix(char *out,size_t cap,int format,uint64_t start,uint64_t end,unsigned id) {
    unsigned a=(unsigned)(start/1000), b=(unsigned)(end/1000);
    if (format==1) return snprintf(out,cap,"**%02u:%02u:%02u**  \r\n",a/3600,a/60%60,a%60);
    char separator=format==2?',':'.';
    return snprintf(out,cap,"%u\r\n%02u:%02u:%02u%c%03u --> %02u:%02u:%02u%c%03u\r\n",id,
        a/3600,a/60%60,a%60,separator,(unsigned)(start%1000),
        b/3600,b/60%60,b%60,separator,(unsigned)(end%1000));
}
