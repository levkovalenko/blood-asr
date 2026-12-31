#include "platform.h"
#include <mmsystem.h>
#include "segments.h"

// 16 x 50 ms queued in the device. Only the UI thread prepares and recycles them.
static HWAVEIN mic;
static WAVEHDR blocks[16];
static char frames[16][1600];
static unsigned first;
static ULONGLONG last_frame;
static HWND target_window, target_focus;
static DWORD recorded, draft;
static int level;
static BOOL paused,ready;
static BYTE warm[12800];
static size_t warm_len;
BOOL warming(void) { return ready; }
void standby_close(void) {
    if (ready) stop_capture();
    ready=FALSE; warm_len=0; SecureZeroMemory(warm,sizeof warm);
}
BOOL is_paused(void) { return paused; }
void pause_capture(void) { if (mic) { paused=!paused; level=0; } }
void ow_stop_input(void) {
    stop_capture();
    cancel_preview();
    paused=FALSE;
}
DWORD audio_ms(void) { return recorded / 32; }
int audio_level(void) { return level; }

static HWND focused(HWND window) {
    GUITHREADINFO info = {0};
    info.cbSize = sizeof info;
    DWORD thread = GetWindowThreadProcessId(window, NULL);
    return thread && GetGUIThreadInfo(thread, &info) ? info.hwndFocus : NULL;
}

void stop_capture(void) {
    warm_len=0; SecureZeroMemory(warm,sizeof warm);
    if (!mic) return;
    waveInReset(mic);
    for (size_t n=0; n<COUNT(blocks); ++n)
        if (blocks[n].dwFlags & WHDR_PREPARED) waveInUnprepareHeader(mic, &blocks[n], sizeof(WAVEHDR));
    waveInClose(mic);
    mic = NULL;
    SecureZeroMemory(frames, sizeof frames);
}

void select_target(void) {
    target_window = GetForegroundWindow();
    target_focus = focused(target_window);
    if (!target_window || !target_focus) return;
    DWORD pid=0;
    GetWindowThreadProcessId(target_window,&pid);
    if (pid==GetCurrentProcessId()) target_focus=NULL;
    WCHAR cls[80];
    if (target_focus && GetClassName(target_focus,cls,COUNT(cls)) && !_wcsicmp(cls,L"Edit") &&
        (GetWindowLongPtr(target_focus,GWL_STYLE)&(ES_PASSWORD|ES_READONLY))) target_focus=NULL;
}

static const WCHAR prefs[]=L"Software\\BloodASR";
static WCHAR selected_device[MAXPNAMELEN];
static WAVEFORMATEX capture_format={WAVE_FORMAT_PCM,1,16000,32000,2,16,0};
static UINT cached_device=WAVE_MAPPER;
static void find_microphone(void) {
    cached_device=WAVE_MAPPER;
    if (!*selected_device) return;
    for (UINT i=0;i<waveInGetNumDevs();i++) {
        WAVEINCAPSW caps={0};
        if (!waveInGetDevCapsW(i,&caps,sizeof caps) && !wcscmp(selected_device,caps.szPname)) { cached_device=i; return; }
    }
}
static MMRESULT capture_error;

void load_microphone(void) {
    DWORD bytes=sizeof selected_device;
    if (RegGetValue(HKEY_CURRENT_USER,prefs,L"InputDevice",RRF_RT_REG_SZ,NULL,selected_device,&bytes)!=ERROR_SUCCESS)
        selected_device[0]=0;
    find_microphone();
}

// The device selector can be refreshed while there are unsaved changes.
// Keep a disconnected explicit choice distinct from the Windows default.
static WCHAR missing_device[MAXPNAMELEN];
static void choice(HWND dlg,WCHAR *name) {
    name[0]=0;
    LRESULT pos=SendDlgItemMessage(dlg,420,CB_GETCURSEL,0,0);
    if (pos<=0) return;
    if (SendDlgItemMessage(dlg,420,CB_GETITEMDATA,pos,0)==1) wcscpy(name,missing_device);
    else GetDlgItemText(dlg,420,name,MAXPNAMELEN);
}

void list_microphones(HWND dlg) {
    HWND choices=GetDlgItem(dlg,420);
    WCHAR prefer[MAXPNAMELEN];
    if (SendMessage(choices,CB_GETCURSEL,0,0)==CB_ERR) wcscpy(prefer,selected_device);
    else choice(dlg,prefer);
    BOOL redraw=IsWindowVisible(choices);
    if (redraw) SendMessage(choices,WM_SETREDRAW,FALSE,0);
    SendMessage(choices,CB_RESETCONTENT,0,0);
    SendMessage(choices,CB_ADDSTRING,0,(LPARAM)L"Микрофон Windows по умолчанию");
    int selected=0;
    UINT count=waveInGetNumDevs();
    for (UINT i=0;i<count;i++) {
        WAVEINCAPSW caps={0};
        if (waveInGetDevCapsW(i,&caps,sizeof caps)) continue;
        int pos=(int)SendMessage(choices,CB_ADDSTRING,0,(LPARAM)caps.szPname);
        if (!wcscmp(prefer,caps.szPname)) selected=pos;
    }
    if (*prefer && !selected) {
        WCHAR label[MAXPNAMELEN+32];
        wcscpy(missing_device,prefer);
        swprintf(label,COUNT(label),L"Отключён · %ls",prefer);
        selected=(int)SendMessage(choices,CB_ADDSTRING,0,(LPARAM)label);
        if (selected>0) SendMessage(choices,CB_SETITEMDATA,selected,1);
    }
    SendMessage(choices,CB_SETCURSEL,selected,0);
    if (redraw) SendMessage(choices,WM_SETREDRAW,TRUE,0);
    InvalidateRect(choices,NULL,TRUE);
}

BOOL save_microphone(HWND dlg) {
    WCHAR name[MAXPNAMELEN];
    choice(dlg,name);
    if (!wcscmp(name,selected_device)) return TRUE;
    if (RegSetKeyValue(HKEY_CURRENT_USER,prefs,L"InputDevice",REG_SZ,name,(DWORD)(wcslen(name)+1)*sizeof(WCHAR))!=ERROR_SUCCESS)
        return FALSE;
    wcscpy(selected_device,name);
    find_microphone();
    return TRUE;
}

void microphone_failure(WCHAR *out,size_t cap) {
    const WCHAR *note;
    switch (capture_error) {
    case MMSYSERR_BADDEVICEID:
        note=L"Микрофон недоступен. Подключите его снова или выберите другой вход.";
        break;
    case MMSYSERR_ALLOCATED:
        note=L"Микрофон занят. Закройте другие программы записи и повторите попытку.";
        break;
    case MMSYSERR_NODRIVER:
    case MMSYSERR_NOTENABLED:
        note=L"Нет доступного входа. Проверьте устройство в разделе «Звук Windows».";
        break;
    case WAVERR_BADFORMAT:
        note=L"Микрофон не поддерживает запись 16 кГц. Выберите другой вход.";
        break;
    case MMSYSERR_NOMEM:
        note=L"Недостаточно памяти для записи. Закройте лишние приложения.";
        break;
    default:
        // WinMM can return an unspecified error even for a privacy denial.
        note=L"Не удалось открыть микрофон. Проверьте доступ для классических приложений.";
    }
    swprintf(out,cap,L"%ls  (WinMM %u)",note,capture_error);
}

static int start_device(const WCHAR *name) {
    if (mic) { capture_error=MMSYSERR_ALLOCATED; return 0; }
    recorded=0; draft=0; level=0; paused=FALSE;
    UINT device=WAVE_MAPPER;
    if (*name) {
        WAVEINCAPSW known={0};
        if (cached_device!=WAVE_MAPPER && !waveInGetDevCapsW(cached_device,&known,sizeof known) &&
            !wcscmp(known.szPname,name)) device=cached_device;
        for (UINT i=0;device==WAVE_MAPPER && i<waveInGetNumDevs();i++) {
            WAVEINCAPSW caps={0};
            if (!waveInGetDevCapsW(i,&caps,sizeof caps) && !wcscmp(name,caps.szPname)) { device=i; break; }
        }
        if (device==WAVE_MAPPER) { capture_error=MMSYSERR_BADDEVICEID; return 0; }
    }
    capture_error=waveInOpen(&mic, device, &capture_format, 0, 0, CALLBACK_NULL);
    if (capture_error!=MMSYSERR_NOERROR) { mic=NULL; return 0; }
    first=0;
    memset(blocks,0,sizeof blocks);
    for (size_t n=0;n<COUNT(blocks);n++) {
        WAVEHDR *h=blocks+n;
        h->lpData=frames[n];
        h->dwBufferLength=sizeof frames[n];
        capture_error=waveInPrepareHeader(mic,h,sizeof *h);
        if (capture_error) goto error;
        capture_error=waveInAddBuffer(mic,h,sizeof *h);
        if (capture_error) goto error;
    }
    last_frame=GetTickCount64();
    capture_error=waveInStart(mic);
    if (!capture_error) return 1;
error:
    stop_capture();
    return 0;
}

int ow_start(void) {
    if (!voice_command()) select_target();
    int ok=ready;
    if (ready) {
        ready=FALSE;
        recorded=0; draft=0; level=0; paused=FALSE;
    } else ok=start_device(selected_device);
    trace_stage("mic.winmm",capture_error);
    return ok;
}
int test_microphone(HWND dlg) {
    WCHAR name[MAXPNAMELEN];
    choice(dlg,name);
    return start_device(name);
}

int ow_capture(int stop, uint8_t *out, size_t cap) {
    if (!mic || (stop && waveInReset(mic))) return -1;
    size_t bytes = 0;
    if (!ready && warm_len && cap>=warm_len+sizeof frames) {
        memcpy(out,warm,warm_len);
        bytes=warm_len; warm_len=0;
        SecureZeroMemory(warm,sizeof warm);
    }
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
    if (bytes) {
        last_frame = GetTickCount64();
        if (paused) {
            SecureZeroMemory(out,bytes);
            bytes=0;
        }
        recorded += (DWORD)bytes;
        int peak=0;
        for (size_t i=0; i+1<bytes; i+=2) {
            int sample=abs((int)(int16_t)(out[i] | (out[i+1]<<8)));
            peak=max(peak,sample);
        }
        level=max(level*3/4,min(100,peak/100));
    }
    if (stop) { trace_stage("audio.ms",audio_ms()); stop_capture(); }
    else if (GetTickCount64() - last_frame > 4000) return -1;
    return (int)bytes;
}

void standby_tick(BOOL enabled) {
    static ULONGLONG retry;
    if (!enabled || !extras.preroll || !*config.url) { if (ready) standby_close(); return; }
    if (mic && !ready) return;
    if (!ready && GetTickCount64()>=retry) {
        ready=start_device(selected_device);
        if (!ready) retry=GetTickCount64()+10000;
    }
    if (!ready) return;
    BYTE block[sizeof frames];
    int n=ow_capture(0,block,sizeof block);
    if (n<0) { standby_close(); retry=GetTickCount64()+10000; }
    else if (n) {
        size_t add=min((size_t)n,sizeof warm);
        size_t keep=min(warm_len,sizeof warm-add);
        memmove(warm,warm+warm_len-keep,keep);
        memcpy(warm+keep,block+n-add,add);
        warm_len=keep+add;
    }
    SecureZeroMemory(block,sizeof block);
}

void ow_abort(void) {
    stop_capture();
    cancel_requests();
}

static WCHAR *selection;
static void forget(WCHAR *s) {
    if (s) { SecureZeroMemory(s,wcslen(s)*sizeof(WCHAR)); free(s); }
}
void reset_command(void) { forget(selection); selection=NULL; }
BOOL voice_command(void) { return selection!=NULL; }

// An explicit command may address a classic Edit control directly. Read just
// through the end of the range, recheck the same selection, discard the prefix
// and never touch an existing clipboard to obtain this text.
static WCHAR *edit_range(HWND h) {
    DWORD_PTR range=0,after=0,copied=0,password=0;
    UINT flags=SMTO_ABORTIFHUNG|SMTO_BLOCK;
    if ((GetWindowLongPtr(h,GWL_STYLE)&(ES_PASSWORD|ES_READONLY)) ||
        !SendMessageTimeout(h,EM_GETPASSWORDCHAR,0,0,flags,250,&password) || password ||
        !SendMessageTimeout(h,EM_GETSEL,0,0,flags,250,&range)) return NULL;
    size_t from=LOWORD(range),to=HIWORD(range);
    if (from>=to || to-from>6000) return NULL;
    WCHAR *scratch=calloc(to+1,sizeof(WCHAR)),*value=NULL;
    if (!scratch) return NULL;
    if (SendMessageTimeout(h,WM_GETTEXT,(WPARAM)(to+1),(LPARAM)scratch,flags,250,&copied) &&
        copied==to && SendMessageTimeout(h,EM_GETSEL,0,0,flags,250,&after) && range==after &&
        wcsnlen(scratch,to+1)==to) value=_wcsdup(scratch+from);
    SecureZeroMemory(scratch,(to+1)*sizeof(WCHAR));
    free(scratch);
    return value;
}
// For other compatible editors require a fresh copy from the focused process.
// Never send old clipboard content when the selection is empty or unsupported.
static WCHAR *selected_text(HWND h,HWND focus) {
    if (!focus || h!=GetForegroundWindow() || focus!=focused(h)) return NULL;
    DWORD pid=0;
    GetWindowThreadProcessId(focus,&pid);
    if (!pid || pid==GetCurrentProcessId()) return NULL;
    WCHAR cls[32];
    if (GetClassName(focus,cls,COUNT(cls)) && !_wcsicmp(cls,L"Edit")) return edit_range(focus);
    DWORD seq=GetClipboardSequenceNumber();
    DWORD_PTR ignored=0;
    if (!SendMessageTimeout(focus,WM_COPY,0,0,SMTO_ABORTIFHUNG|SMTO_BLOCK,250,&ignored)) return NULL;
    if (seq==GetClipboardSequenceNumber() || !OpenClipboard(NULL)) return NULL;
    DWORD owner=0;
    GetWindowThreadProcessId(GetClipboardOwner(),&owner);
    HANDLE data=owner==pid?GetClipboardData(CF_UNICODETEXT):NULL;
    size_t max_chars=data?GlobalSize(data)/sizeof(WCHAR):0;
    const WCHAR *value=data?GlobalLock(data):NULL;
    WCHAR *copy=NULL;
    if (value) {
        size_t n=wcsnlen(value,min(max_chars,(size_t)6001));
        if (n>0 && n<=6000 && n<max_chars) copy=_wcsdup(value);
        GlobalUnlock(data);
    }
    CloseClipboard();
    return copy;
}
BOOL prepare_command(void) {
    reset_command();
    select_target();
    selection=selected_text(target_window,target_focus);
    return selection!=NULL;
}

typedef struct Clip {
    struct Clip *next;
    HWND window,focus;
    size_t size;
    DWORD first;
    WCHAR *selection;
    WCHAR backup[MAX_PATH];
    BYTE pcm[];
} Clip;
static Clip *waiting, *tail, *active, *failed;
static int failures;
static size_t queue_bytes;
const WCHAR *command_source(void) { return active && active->selection?active->selection:L""; }
BOOL can_replace_selection(void) {
    if (!active || !active->selection) return TRUE;
    WCHAR *current=selected_text(active->window,active->focus);
    BOOL ok=current && !wcscmp(current,active->selection);
    forget(current);
    return ok;
}
void note_draft(void) { if (!draft) draft=audio_ms(); }
DWORD first_draft(void) { return active?active->first:draft; }
int failed_count(void) { return failures; }
HWND result_window(void) { return active?active->window:target_window; }
HWND result_focus(void) { return active?active->focus:target_focus; }
BOOL has_pending(void) { return waiting && !active; }
DWORD result_duration(void) { return active?(DWORD)(active->size/32):audio_ms(); }

BOOL has_signal(const uint8_t *pcm,size_t bytes) { return speech_window(pcm,bytes)!=0; }
int ow_speech(const uint8_t *pcm,size_t n) { return speech_window(pcm,n); }

BOOL queue_full(void) { return queue_bytes>=32u*1024*1024; }
static void push(Clip *item) {
    item->next=NULL;
    if (tail) tail->next=item;
    else waiting=item;
    tail=item;
}
static BOOL shutting_down;
BOOL restore_pcm(const WCHAR *path,const BYTE *pcm,size_t n) {
    if (!n || n>64*PCM_SECOND || n%2 || queue_bytes+n>32u*1024*1024) return FALSE;
    for (Clip *i=failed;i;i=i->next) if (!wcscmp(i->backup,path)) return FALSE;
    for (Clip *i=waiting;i;i=i->next) if (!wcscmp(i->backup,path)) return FALSE;
    Clip *item=calloc(1,sizeof *item+n);
    if (!item) return FALSE;
    item->size=n;
    memcpy(item->pcm,pcm,n);
    wcscpy(item->backup,path);
    queue_bytes+=n;
    push(item);
    return TRUE;
}
static void erase(Clip *item) {
    if (item && *item->backup && !shutting_down) { DeleteFile(item->backup); recovery_init(); }
    if (item) { queue_bytes-=item->size; forget(item->selection); SecureZeroMemory(item,sizeof *item+item->size); free(item); }
}
int ow_enqueue(const uint8_t *pcm,size_t len) {
    if (!len || len>64u*PCM_SECOND) return -1;
    size_t n=len>=BLOCK_BYTES && mic?split_point(pcm):len;
    if (!has_signal(pcm,n)) { recovery_cancel(); return mic?(int)n:0; }
    Clip *item=malloc(sizeof *item+n);
    if (!item) return -1;
    item->window=target_window;
    item->focus=target_focus;
    item->size=n;
    queue_bytes+=n;
    item->first=draft;
    recovery_commit(pcm,n,item->backup);
    item->selection=selection; selection=NULL;
    memcpy(item->pcm,pcm,n);
    push(item);
    return (int)n;
}
int ow_dequeue(uint8_t *out,size_t cap) {
    if (!has_pending() || waiting->size>cap) return 0;
    active=waiting;
    waiting=waiting->next;
    if (!waiting) tail=NULL;
    active->next=NULL;
    memcpy(out,active->pcm,active->size);
    return (int)active->size;
}
void ow_settle(int action) {
    if (!active) return;
    if (!action) {
        active->next=failed;
        failed=active;
        failures++;
        trace_stage("retry.pending",failures);
    } else erase(active);
    active=NULL;
}
BOOL retry_failed(void) {
    if (!failed) return FALSE;
    Clip *item=failed;
    failed=item->next;
    failures--;
    // A user retry can occur much later, after changing applications.
    item->window=item->focus=NULL;
    push(item);
    return TRUE;
}
void discard_failed(void) {
    while (failed) {
        Clip *item=failed;
        failed=item->next;
        erase(item);
    }
    failures=0;
}
void shutdown_queue(void) {
    shutting_down=TRUE;
    reset_command();
    discard_failed();
    erase(active);
    active=NULL;
    while (waiting) {
        Clip *item=waiting;
        waiting=item->next;
        erase(item);
    }
    tail=NULL;
}
BOOL same_target(void) {
    if (active) return active->window && active->focus && GetForegroundWindow()==active->window &&
        focused(active->window)==active->focus;
    return target_window && target_focus && GetForegroundWindow() == target_window &&
           focused(target_window) == target_focus;
}
