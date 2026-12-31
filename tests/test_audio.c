// Linked into the test executable only. Keep the actual PCM ring, deadlines,
// event loop, Blood core and WinHTTP. Replace the physical WinMM driver.
#include "../win/platform.h"
#include <mmsystem.h>
#include <stdio.h>
static ULONGLONG began;
static FILE *recording;
static DWORD emitted;
static int open_device(HWAVEIN *h) {
    FILE *fault=fopen("winmm-error.test","rb");
    if (fault) {
        int result=fgetc(fault);
        fclose(fault);
        return result;
    }
    recording=fopen("speech.pcm","rb");
    if (!recording) return MMSYSERR_NODRIVER;
    *h=(HWAVEIN)(UINT_PTR)1;
    emitted=0;
    return MMSYSERR_NOERROR;
}
#define waveInOpen(h,...) open_device(h)
#define waveInStart(h) (began=GetTickCount64(),0)
#define waveInPrepareHeader(h,b,s) ((b)->dwFlags=WHDR_PREPARED,0)
#define waveInAddBuffer(h,b,s) ((b)->dwFlags=WHDR_PREPARED|WHDR_INQUEUE,0)
#define waveInUnprepareHeader(h,b,s) ((b)->dwFlags=0)
#define waveInReset(h) 0
#define waveInClose(h) fclose(recording)
#define standby_tick device_standby_tick
#define ow_capture device_capture
#include "../win/audio.c"
#undef ow_capture
#undef standby_tick

static void provide_frames(void) {
    for (unsigned i=0;mic && i<COUNT(blocks) && GetTickCount64()-began>=(emitted+1)*50;i++) {
        WAVEHDR *h=&blocks[(first+i)%COUNT(blocks)];
        size_t got=fread(h->lpData,1,h->dwBufferLength,recording);
        memset(h->lpData+got,0,h->dwBufferLength-got);
        h->dwBytesRecorded=h->dwBufferLength;
        h->dwFlags=WHDR_PREPARED|WHDR_DONE;
        emitted++;
    }
}
void standby_tick(BOOL enabled) {
    if (warming()) provide_frames();
    device_standby_tick(enabled);
}
int ow_capture(int stop,uint8_t *out,size_t cap) {
    provide_frames();
    return device_capture(stop,out,cap);
}
