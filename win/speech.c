#include "platform.h"
#include "webrtc/common_audio/vad/include/webrtc_vad.h"

// A fresh classifier for each PCM window avoids carrying over unrelated
// playback, a different device, or a previous dictation's noise state.
int speech_window(const BYTE *pcm,size_t bytes) {
    VadInst *v=NULL;
    if (WebRtcVad_Create(&v) || !v) return 1;
    if (WebRtcVad_Init(v) || WebRtcVad_set_mode(v,1)) { WebRtcVad_Free(v); return 1; }
    size_t tail=0;
    int frames=0;
    for (size_t i=0;i+320<=bytes;i+=320) {
        int16_t block[160];
        memcpy(block,pcm+i,sizeof block);
        int result=WebRtcVad_Process(v,16000,block,160);
        if (result<0) { WebRtcVad_Free(v); return 1; }
        if (result) { frames++; tail=i+320; }
    }
    WebRtcVad_Free(v);
    return frames<3?0:bytes-tail>=4800?2:1;
}
