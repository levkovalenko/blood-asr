// Stand-ins for the playback device and file picker in the CI-only client.
// Real loopback packet format, dialog, microphone clock, downmix and WAV writer.
#define COBJMACROS
#include "../win/platform.h"
#include <initguid.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <commdlg.h>

static ULONG STDMETHODCALLTYPE drop_reader(IAudioCaptureClient *c) { (void)c; return 0; }
static HRESULT STDMETHODCALLTYPE packet(IAudioCaptureClient *c,UINT32 *n) {
    (void)c;
    static BOOL full;
    full=!full;
    *n=full?4800:0;
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE samples(IAudioCaptureClient *c,BYTE **p,UINT32 *n,DWORD *flags,
                                         UINT64 *device,UINT64 *wall) {
    (void)c; (void)device; (void)wall;
    static float stereo[9600];
    for (size_t i=0;i<COUNT(stereo);i+=2) { stereo[i]=.125f; stereo[i+1]=.375f; }
    *p=(BYTE *)stereo; *n=4800; *flags=0;
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE consumed(IAudioCaptureClient *c,UINT32 n) { (void)c; return n==4800?S_OK:E_FAIL; }
static IAudioCaptureClientVtbl stream_api={
    .GetNextPacketSize=packet,.GetBuffer=samples,.ReleaseBuffer=consumed,.Release=drop_reader
};
static IAudioCaptureClient stream={&stream_api};

static HRESULT STDMETHODCALLTYPE setup(IAudioClient *c,AUDCLNT_SHAREMODE mode,DWORD flags,REFERENCE_TIME buffer,
                                       REFERENCE_TIME period,const WAVEFORMATEX *fmt,LPCGUID guid) {
    (void)c; (void)buffer; (void)period; (void)guid;
    return mode==AUDCLNT_SHAREMODE_SHARED && (flags&AUDCLNT_STREAMFLAGS_LOOPBACK) && fmt->nSamplesPerSec==48000?S_OK:E_FAIL;
}
static HRESULT STDMETHODCALLTYPE mix_format(IAudioClient *c,WAVEFORMATEX **out) {
    (void)c;
    WAVEFORMATEX fmt={3,2,48000,384000,8,32,0};
    *out=CoTaskMemAlloc(sizeof fmt);
    if (!*out) return E_OUTOFMEMORY;
    **out=fmt; return S_OK;
}
static HRESULT STDMETHODCALLTYPE service(IAudioClient *c,REFIID iid,void **out) {
    (void)c; (void)iid; *out=&stream; return S_OK;
}
static HRESULT STDMETHODCALLTYPE start_stop(IAudioClient *c) { (void)c; return S_OK; }
static ULONG STDMETHODCALLTYPE drop_client(IAudioClient *c) { (void)c; return 0; }
static IAudioClientVtbl client_api={
    .Initialize=setup,.GetMixFormat=mix_format,.GetService=service,.Start=start_stop,.Stop=start_stop,.Release=drop_client
};
static IAudioClient playback={&client_api};

static HRESULT STDMETHODCALLTYPE activate(IMMDevice *d,REFIID iid,DWORD flags,PROPVARIANT *p,void **out) {
    (void)d; (void)iid; (void)flags; (void)p; *out=&playback; return S_OK;
}
static ULONG STDMETHODCALLTYPE drop_device(IMMDevice *d) { (void)d; return 0; }
static IMMDeviceVtbl device_api={.Activate=activate,.Release=drop_device};
static IMMDevice endpoint={&device_api};
static HRESULT STDMETHODCALLTYPE pick_default(IMMDeviceEnumerator *e,EDataFlow flow,ERole role,IMMDevice **out) {
    (void)e; (void)role; *out=&endpoint; return flow==eRender?S_OK:E_FAIL;
}
static ULONG STDMETHODCALLTYPE drop_enumerator(IMMDeviceEnumerator *e) { (void)e; return 0; }
static IMMDeviceEnumeratorVtbl picker_api={.GetDefaultAudioEndpoint=pick_default,.Release=drop_enumerator};
static IMMDeviceEnumerator picker={&picker_api};
static BOOL choose_file(OPENFILENAMEW *ofn) {
    DWORD n=GetFullPathNameW(L"meeting-test.wav",ofn->nMaxFile,ofn->lpstrFile,NULL);
    return n && n<ofn->nMaxFile;
}
#define GetSaveFileNameW choose_file
#define CoCreateInstance(clsid,parent,context,iid,out) ((*(out)=&picker),S_OK)
#include "../win/meeting.c"
