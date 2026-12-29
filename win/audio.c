#include "platform.h"
#include <mmsystem.h>

// 16 x 50 ms queued in the device. Only the UI thread prepares and recycles them.
static HWAVEIN mic;
static WAVEHDR blocks[16];
static char frames[16][1600];
static unsigned first;
static ULONGLONG last_frame;
static HWND target_window, target_focus;

static HWND focused(HWND window) {
    GUITHREADINFO info = {0};
    info.cbSize = sizeof info;
    DWORD thread = GetWindowThreadProcessId(window, NULL);
    return thread && GetGUIThreadInfo(thread, &info) ? info.hwndFocus : NULL;
}

void stop_capture(void) {
    if (!mic) return;
    waveInReset(mic);
    for (size_t n=0; n<COUNT(blocks); ++n)
        if (blocks[n].dwFlags & WHDR_PREPARED) waveInUnprepareHeader(mic, &blocks[n], sizeof(WAVEHDR));
    waveInClose(mic);
    mic = NULL;
    SecureZeroMemory(frames, sizeof frames);
}

int ow_start(void) {
    if (mic || final_busy()) return 0;
    target_window = GetForegroundWindow();
    target_focus = focused(target_window);
    WAVEFORMATEX fmt = {WAVE_FORMAT_PCM, 1, 16000, 32000, 2, 16, 0};
    if (waveInOpen(&mic, WAVE_MAPPER, &fmt, 0, 0, CALLBACK_NULL) != MMSYSERR_NOERROR) {
        mic = NULL;
        return 0;
    }
    first = 0;
    memset(blocks, 0, sizeof blocks);
    for (size_t n=0; n<COUNT(blocks); ++n) {
        WAVEHDR *h = blocks + n;
        h->lpData = frames[n];
        h->dwBufferLength = sizeof frames[n];
        if (waveInPrepareHeader(mic, h, sizeof *h) || waveInAddBuffer(mic, h, sizeof *h)) goto error;
    }
    last_frame = GetTickCount64();
    if (!waveInStart(mic)) return 1;
error:
    stop_capture();
    return 0;
}

int ow_capture(int stop, uint8_t *out, size_t cap) {
    if (!mic || (stop && waveInReset(mic))) return -1;
    size_t bytes = 0;
    for (size_t n=0; n<COUNT(blocks); ++n) {
        WAVEHDR *h = &blocks[first];
        if (!(h->dwFlags & WHDR_DONE)) break;
        DWORD count = h->dwBytesRecorded;
        if (count > sizeof frames[0] || count % 2 || count > cap - bytes) return -1;
        memcpy(out + bytes, h->lpData, count);
        bytes += count;
        first = (first+1) % COUNT(blocks);
        if (!stop) {
            h->dwBytesRecorded = 0;
            if (waveInAddBuffer(mic, h, sizeof *h)) return -1;
        }
    }
    if (bytes) last_frame = GetTickCount64();
    if (stop) stop_capture();
    else if (GetTickCount64() - last_frame > 4000) return -1;
    return (int)bytes;
}

void ow_abort(void) {
    stop_capture();
    cancel_requests();
}

BOOL same_target(void) {
    return target_window && target_focus && GetForegroundWindow() == target_window &&
           focused(target_window) == target_focus;
}
