#pragma once
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <math.h>

typedef struct {
    int16_t queue[16000];
    unsigned index,used,phase,accumulated;
    double sum;
} MixBuffer;

// Use the microphone as the clock. A short render queue absorbs packet jitter,
// and an idle output device contributes silence without stretching the file.
static inline void render_sample(MixBuffer *q,double sample,unsigned rate) {
    if (!isfinite(sample)) sample=0;
    q->sum+=sample; q->accumulated++; q->phase+=16000;
    while (q->phase>=rate) {
        q->phase-=rate;
        double v=q->sum/q->accumulated;
        if (q->used==16000) { q->index=(q->index+1)%16000; q->used--; }
        q->queue[(q->index+q->used++)%16000]=(int16_t)(v>32767?32767:v<-32768?-32768:v);
    }
    if (q->phase<16000) { q->sum=0; q->accumulated=0; }
}
static inline void mix_audio(MixBuffer *q,uint8_t *input,size_t n) {
    for (size_t i=0;i+1<n;i+=2) {
        int16_t x;
        memcpy(&x,input+i,2);
        int y=0;
        if (q->used) { y=q->queue[q->index]; q->index=(q->index+1)%16000; q->used--; }
        int sum=3*((int)x+y)/4;
        x=(int16_t)(sum>32767?32767:sum<-32768?-32768:sum);
        memcpy(input+i,&x,2);
    }
}
