#include "platform.h"
#include <mmsystem.h>
#include <math.h>

// Short interface chirps. Static buffers must survive asynchronous playback.
enum { RATE=24000, SAMPLES=2880 };
static struct { BYTE header[44]; int16_t pcm[SAMPLES]; } sounds[3];
static void synthesize(int i) {
    BYTE fmt[44]={'R','I','F','F',0,0,0,0,'W','A','V','E','f','m','t',' ',16,0,0,0,
        1,0,1,0,192,93,0,0,128,187,0,0,2,0,16,0,'d','a','t','a',0,0,0,0};
    DWORD bytes=2*SAMPLES,size=bytes+36;
    memcpy(fmt+4,&size,4); memcpy(fmt+40,&bytes,4);
    memcpy(sounds[i].header,fmt,44);
    const double from[]={560,880,370},to[]={900,480,215};
    double phase=0;
    for (int n=0;n<SAMPLES;n++) {
        double t=(double)n/SAMPLES;
        phase+=6.28318530718*(from[i]+(to[i]-from[i])*t)/RATE;
        double gain=min(1.,t*14.)*(1.-t)*(1.-t);
        sounds[i].pcm[n]=(int16_t)(5300.*gain*(sin(phase)+0.12*sin(2*phase)));
    }
}
void play_cue(int kind) {
    if (kind<1 || kind>3 || (config.options&(MUTE_CUES|QUIET_MODE))) return;
    if (!sounds[kind-1].header[0]) synthesize(kind-1);
    PlaySoundW((LPCWSTR)&sounds[kind-1],NULL,SND_MEMORY|SND_ASYNC|SND_NODEFAULT);
    trace_stage("cue",kind);
}
void stop_cues(void) { PlaySoundW(NULL,NULL,0); }
#ifdef BLOOD_NETWORK_FIXTURE
int test_cues(void) {
    for (int k=0;k<3;k++) {
        synthesize(k);
        int peak=0;
        for (int i=0;i<SAMPLES;i++) peak=max(peak,abs(sounds[k].pcm[i]));
        if (peak<2500 || peak>6500 || sounds[k].pcm[0] || sounds[k].pcm[SAMPLES-1]) return 0;
    }
    return memcmp(sounds[0].pcm,sounds[1].pcm,2*SAMPLES)!=0;
}
#endif
