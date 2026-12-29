#define COBJMACROS
#include "decoder.h"
#include "segments.h"
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <process.h>

// The UI acknowledges one bounded buffer at a time. The worker never calls
// Blood or touches UI handles. Cancel doesn't block the event loop on a codec.
struct Decoder {
    volatile LONG refs, canceled;
    HANDLE ready, resume;
    WCHAR path[4096];
    __typeof__(&MFCreateMediaType) make_type;
    uint64_t total_ms;
    int amount;
    size_t used,limit;
    uint64_t skip;
    uint8_t pcm[BLOCK_BYTES];
};

static void drop(Decoder *d) {
    if (InterlockedDecrement(&d->refs)) return;
    if (d->ready) CloseHandle(d->ready);
    if (d->resume) CloseHandle(d->resume);
    SecureZeroMemory(d, sizeof *d);
    free(d);
}

static BOOL closing(Decoder *d) { return InterlockedCompareExchange(&d->canceled, 0, 0) != 0; }

static BOOL produce(Decoder *d, size_t count) {
    d->amount = (int)count;
    SetEvent(d->ready);
    if (WaitForSingleObject(d->resume, INFINITE) != WAIT_OBJECT_0 || closing(d)) return FALSE;
    d->used -= count;
    memmove(d->pcm, d->pcm + count, d->used);
    return TRUE;
}

static BOOL push(Decoder *d, const BYTE *src, size_t n) {
    if (n % 2) return FALSE;
    if (d->skip) {
        size_t k=(size_t)min(d->skip,(uint64_t)n);
        n-=k; src+=k; d->skip-=k;
    }
    while (n && !closing(d)) {
        if (d->used == d->limit && !produce(d,quiet_cut(d->pcm,d->limit))) return FALSE;
        size_t count = min(n,d->limit-d->used);
        memcpy(d->pcm+d->used, src, count);
        d->used += count;
        src += count;
        n -= count;
    }
    return !closing(d);
}

static BOOL format_valid(IMFSourceReader *reader) {
    IMFMediaType *actual = NULL;
    if (FAILED(IMFSourceReader_GetCurrentMediaType(reader, MF_SOURCE_READER_FIRST_AUDIO_STREAM, &actual)))
        return FALSE;
    UINT32 hz = 0, channels = 0, bits = 0;
    GUID format = {0};
    IMFMediaType_GetGUID(actual, &MF_MT_SUBTYPE, &format);
    IMFMediaType_GetUINT32(actual, &MF_MT_AUDIO_SAMPLES_PER_SECOND, &hz);
    IMFMediaType_GetUINT32(actual, &MF_MT_AUDIO_NUM_CHANNELS, &channels);
    IMFMediaType_GetUINT32(actual, &MF_MT_AUDIO_BITS_PER_SAMPLE, &bits);
    IMFMediaType_Release(actual);
    return hz == 16000 && channels == 1 && bits == 16 && IsEqualGUID(&format, &MFAudioFormat_PCM);
}

static BOOL configure(Decoder *d, IMFSourceReader *r) {
    DWORD stream = MF_SOURCE_READER_FIRST_AUDIO_STREAM;
    IMFMediaType *type = NULL;
    if (FAILED(d->make_type(&type))) return FALSE;
    BOOL ok = SUCCEEDED(IMFSourceReader_SetStreamSelection(r, MF_SOURCE_READER_ALL_STREAMS, FALSE)) &&
        SUCCEEDED(IMFSourceReader_SetStreamSelection(r, stream, TRUE)) &&
        SUCCEEDED(IMFMediaType_SetGUID(type, &MF_MT_MAJOR_TYPE, &MFMediaType_Audio)) &&
        SUCCEEDED(IMFMediaType_SetGUID(type, &MF_MT_SUBTYPE, &MFAudioFormat_PCM)) &&
        SUCCEEDED(IMFMediaType_SetUINT32(type, &MF_MT_AUDIO_NUM_CHANNELS, 1)) &&
        SUCCEEDED(IMFMediaType_SetUINT32(type, &MF_MT_AUDIO_SAMPLES_PER_SECOND, 16000)) &&
        SUCCEEDED(IMFMediaType_SetUINT32(type, &MF_MT_AUDIO_BITS_PER_SAMPLE, 16)) &&
        SUCCEEDED(IMFMediaType_SetUINT32(type, &MF_MT_AUDIO_BLOCK_ALIGNMENT, 2)) &&
        SUCCEEDED(IMFMediaType_SetUINT32(type, &MF_MT_AUDIO_AVG_BYTES_PER_SECOND, PCM_SECOND)) &&
        SUCCEEDED(IMFMediaType_SetUINT32(type, &MF_MT_ALL_SAMPLES_INDEPENDENT, TRUE)) &&
        SUCCEEDED(IMFSourceReader_SetCurrentMediaType(r, stream, NULL, type)) && format_valid(r);
    IMFMediaType_Release(type);
    return ok;
}

static BOOL consume(Decoder *d, IMFSample *sample) {
    IMFMediaBuffer *buffer = NULL;
    if (FAILED(IMFSample_ConvertToContiguousBuffer(sample, &buffer))) return FALSE;
    BYTE *data = NULL;
    DWORD size = 0;
    BOOL ok = FALSE;
    if (SUCCEEDED(IMFMediaBuffer_Lock(buffer, &data, NULL, &size))) {
        ok = push(d, data, size);
        IMFMediaBuffer_Unlock(buffer);
    }
    IMFMediaBuffer_Release(buffer);
    return ok;
}

static BOOL decode(Decoder *d, IMFSourceReader *reader) {
    if (!configure(d, reader)) return FALSE;
    PROPVARIANT v = {0};
    if (SUCCEEDED(IMFSourceReader_GetPresentationAttribute(reader, MF_SOURCE_READER_MEDIASOURCE,
                                &MF_PD_DURATION, &v)) && v.vt == VT_UI8)
        d->total_ms = v.uhVal.QuadPart/10000;
    PropVariantClear(&v);
    while (!closing(d)) {
        DWORD flags = 0;
        IMFSample *sample = NULL;
        HRESULT hr = IMFSourceReader_ReadSample(reader, MF_SOURCE_READER_FIRST_AUDIO_STREAM, 0,
                                                NULL, &flags, NULL, &sample);
        BOOL ok = SUCCEEDED(hr) && !(flags & MF_SOURCE_READERF_ERROR);
        if (ok && (flags & MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED)) ok = format_valid(reader);
        if (sample) {
            if (ok) ok = consume(d, sample);
            IMFSample_Release(sample);
        }
        if (!ok) return FALSE;
        if (flags & MF_SOURCE_READERF_ENDOFSTREAM) return !d->used || produce(d, d->used);
    }
    return FALSE;
}

// A tray-only session has no reason to load a media pipeline. In particular,
// microphone dictation can still start on Windows N without the media pack.
static BOOL read_media(Decoder *d) {
    HMODULE platform = LoadLibraryExW(L"mfplat.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    HMODULE readers = LoadLibraryExW(L"mfreadwrite.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    BOOL ok = FALSE;
    if (platform && readers) {
        __typeof__(&MFStartup) start = (__typeof__(&MFStartup))GetProcAddress(platform, "MFStartup");
        __typeof__(&MFShutdown) stop = (__typeof__(&MFShutdown))GetProcAddress(platform, "MFShutdown");
        d->make_type = (__typeof__(&MFCreateMediaType))GetProcAddress(platform, "MFCreateMediaType");
        __typeof__(&MFCreateSourceReaderFromURL) open_reader =
            (__typeof__(&MFCreateSourceReaderFromURL))GetProcAddress(readers, "MFCreateSourceReaderFromURL");
        if (start && stop && d->make_type && open_reader && SUCCEEDED(start(MF_VERSION, MFSTARTUP_FULL))) {
            IMFSourceReader *reader = NULL;
            if (SUCCEEDED(open_reader(d->path, NULL, &reader))) {
                ok = decode(d, reader);
                IMFSourceReader_Release(reader);
            }
            stop();
        }
    }
    if (readers) FreeLibrary(readers);
    if (platform) FreeLibrary(platform);
    return ok;
}

// Exact 16 kHz mono PCM can bypass Media Foundation, including on Windows N.
// Return -1 for other containers and header layouts before emitting any PCM.
static int direct_wave(Decoder *d) {
    HANDLE h=CreateFileW(d->path,GENERIC_READ,FILE_SHARE_READ,NULL,OPEN_EXISTING,
                         FILE_FLAG_SEQUENTIAL_SCAN,NULL);
    if (h==INVALID_HANDLE_VALUE) return -1;
    BYTE header[44],buffer[16384];
    DWORD got,bytes;
    LARGE_INTEGER size;
    const BYTE pcm[]={16,0,0,0,1,0,1,0,128,62,0,0,0,125,0,0,2,0,16,0};
    int result=-1;
    if (GetFileSizeEx(h,&size) && ReadFile(h,header,sizeof header,&got,NULL) && got==sizeof header &&
        !memcmp(header,"RIFF",4) && !memcmp(header+8,"WAVEfmt ",8) &&
        !memcmp(header+16,pcm,sizeof pcm) && !memcmp(header+36,"data",4)) {
        memcpy(&bytes,header+40,4);
        result=0;
        if (!(bytes%2) && bytes && size.QuadPart>=44LL+bytes && d->skip<bytes) {
            d->total_ms=bytes/32;
            while (bytes && !closing(d)) {
                DWORD amount=min((DWORD)sizeof buffer,bytes);
                if (!ReadFile(h,buffer,amount,&got,NULL) || got!=amount || !push(d,buffer,got)) break;
                bytes-=got;
            }
            result=!bytes && (!d->used || produce(d,d->used));
        }
    }
    CloseHandle(h);
    return result;
}

static unsigned __stdcall worker(void *arg) {
    Decoder *d = arg;
    BOOL ok = FALSE;
    int direct=direct_wave(d);
    if (direct>=0) ok=direct;
    else if (SUCCEEDED(CoInitializeEx(NULL, COINIT_MULTITHREADED))) {
        ok = read_media(d);
        CoUninitialize();
    }
    d->amount = ok ? 0 : -1;
    SetEvent(d->ready);
    drop(d);
    return 0;
}

Decoder *decoder_start(const WCHAR *input,uint64_t skip) {
    Decoder *d = calloc(1, sizeof *d);
    if (!d) return NULL;
    d->refs = 2;
    d->skip=skip;
    d->limit=export_format()==5?5*PCM_SECOND:(export_format()==2 || export_format()==3)?8*PCM_SECOND:BLOCK_BYTES;
    d->ready = CreateEvent(NULL, TRUE, FALSE, NULL);
    d->resume = CreateEvent(NULL, FALSE, FALSE, NULL);
    if (d->ready && d->resume && wcslen(input) < COUNT(d->path)) {
        wcscpy(d->path, input);
        HANDLE thread = (HANDLE)_beginthreadex(NULL, 0, worker, d, 0, NULL);
        if (thread) { CloseHandle(thread); return d; }
    }
    d->refs = 1;
    drop(d);
    return NULL;
}

void decoder_close(Decoder *d) {
    if (!d) return;
    InterlockedExchange(&d->canceled, 1);
    SetEvent(d->resume);
    drop(d);
}

BOOL decoder_ready(Decoder *d) {
    return d && WaitForSingleObject(d->ready, 0) == WAIT_OBJECT_0;
}

void decoder_resume(Decoder *d) { SetEvent(d->resume); }

int decoder_read(Decoder *d, uint8_t *dest, size_t cap, uint64_t *total_ms) {
    if (!decoder_ready(d)) return -1;
    ResetEvent(d->ready);
    *total_ms = d->total_ms;
    if (d->amount <= 0) return d->amount;
    if ((size_t)d->amount > cap) return -1;
    memcpy(dest, d->pcm, (size_t)d->amount);
    return d->amount;
}
