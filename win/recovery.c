#include "platform.h"
#include <wincrypt.h>
#include <stdio.h>
#include "segments.h"

static WCHAR dir[MAX_PATH],pending[MAX_PATH];
static size_t previous;
static BOOL offer;
static const WCHAR reg[]=L"Software\\BloodASR";
typedef struct {
    DWORD version,profile;
    WCHAR asr[640],llm[640];
} Destination;

static DWORD profile_id(void) {
    DWORD value=0,size=sizeof value;
    RegGetValue(HKEY_CURRENT_USER,reg,L"Profile",RRF_RT_REG_DWORD,NULL,&value,&size);
    return value;
}
static BOOL folder(void) {
    if (*dir) return TRUE;
    WCHAR local[MAX_PATH];
    DWORD n=GetEnvironmentVariable(L"LOCALAPPDATA",local,COUNT(local));
    if (!n || n+76>=COUNT(local)) return FALSE;
    swprintf(dir,COUNT(dir),L"%ls\\BloodASR\\Recovery",local);
    return TRUE;
}
BOOL recovery_available(void) { return offer; }
static HANDLE scan(WIN32_FIND_DATA *data) {
    if (!folder()) return INVALID_HANDLE_VALUE;
    WCHAR mask[MAX_PATH];
    swprintf(mask,COUNT(mask),L"%ls\\*.voice",dir);
    return FindFirstFile(mask,data);
}
void recovery_init(void) {
    WIN32_FIND_DATA data;
    HANDLE h=scan(&data);
    offer=h!=INVALID_HANDLE_VALUE;
    if (offer) FindClose(h);
}

void recovery_cancel(void) {
    if (*pending) DeleteFile(pending);
    pending[0]=0; previous=0;
}

static BOOL snapshot(const BYTE *audio,size_t n) {
    if (!folder() || !n || n>64*PCM_SECOND || n%2) return FALSE;
    if (!CreateDirectory(dir,NULL) && GetLastError()!=ERROR_ALREADY_EXISTS) return FALSE;
    if (!*pending) {
        FILETIME ft; GetSystemTimePreciseAsFileTime(&ft);
        swprintf(pending,COUNT(pending),L"%ls\\%08lx%08lx-%08lx.voice",dir,ft.dwHighDateTime,
                 ft.dwLowDateTime,GetCurrentProcessId());
    }
    WCHAR tmp[MAX_PATH];
    swprintf(tmp,COUNT(tmp),L"%ls.tmp",pending);
    DWORD size=(DWORD)(sizeof(Destination)+n);
    Destination *data=calloc(1,size);
    if (!data) return FALSE;
    data->version=1; data->profile=profile_id();
    wcscpy(data->asr,config.url);
    if (editor.enabled) wcscpy(data->llm,editor.url);
    memcpy(data+1,audio,n);
    DATA_BLOB plain={size,(BYTE *)data},encrypted={0};
    BOOL ok=CryptProtectData(&plain,NULL,NULL,NULL,NULL,CRYPTPROTECT_UI_FORBIDDEN,&encrypted);
    SecureZeroMemory(data,size); free(data);
    if (!ok) return FALSE;
    HANDLE f=CreateFile(tmp,GENERIC_WRITE,0,NULL,CREATE_ALWAYS,FILE_ATTRIBUTE_NORMAL,NULL);
    DWORD written=0;
    ok=f!=INVALID_HANDLE_VALUE && WriteFile(f,encrypted.pbData,encrypted.cbData,&written,NULL) &&
        written==encrypted.cbData && FlushFileBuffers(f);
    if (f!=INVALID_HANDLE_VALUE) CloseHandle(f);
    LocalFree(encrypted.pbData);
    if (ok) ok=MoveFileEx(tmp,pending,MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH);
    if (!ok) DeleteFile(tmp);
    return ok;
}
void ow_snapshot(const uint8_t *pcm,size_t n) {
    if (!n) { recovery_cancel(); return; }
    if (!extras.recovery || voice_command() || n<previous+2*PCM_SECOND) return;
    previous=n;
    if (!snapshot(pcm,n)) trace_stage("recovery.write",0);
}
void recovery_commit(const BYTE *pcm,size_t n,WCHAR *path) {
    path[0]=0;
    if (extras.recovery && !voice_command()) {
        if (!snapshot(pcm,n)) trace_stage("recovery.write",0);
        wcscpy(path,pending);
    }
    pending[0]=0; previous=0;
}

static BOOL load_clip(const WCHAR *path) {
    HANDLE h=CreateFile(path,GENERIC_READ,FILE_SHARE_READ,NULL,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,NULL);
    if (h==INVALID_HANDLE_VALUE) return FALSE;
    DWORD size=GetFileSize(h,NULL),got=0;
    DATA_BLOB blob={size,size && size<65*PCM_SECOND?malloc(size):NULL},plain={0};
    BOOL ok=blob.pbData && ReadFile(h,blob.pbData,size,&got,NULL) && got==size;
    CloseHandle(h);
    if (ok) ok=CryptUnprotectData(&blob,NULL,NULL,NULL,NULL,CRYPTPROTECT_UI_FORBIDDEN,&plain);
    free(blob.pbData);
    if (!ok) return FALSE;
    Destination *d=(Destination *)plain.pbData;
    ok=plain.cbData>sizeof *d && d->version==1 && d->profile==profile_id() &&
        !wcsncmp(d->asr,config.url,COUNT(d->asr)) &&
        !wcsncmp(d->llm,editor.enabled?editor.url:L"",COUNT(d->llm)) &&
        restore_pcm(path,(BYTE *)(d+1),plain.cbData-sizeof *d);
    SecureZeroMemory(plain.pbData,plain.cbData); LocalFree(plain.pbData);
    return ok;
}
int recovery_files(BOOL remove) {
    int count=0;
    WIN32_FIND_DATA data;
    HANDLE h=scan(&data);
    if (h==INVALID_HANDLE_VALUE) return 0;
    do {
        if (data.dwFileAttributes&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT)) continue;
        WCHAR path[MAX_PATH];
        if (wcslen(data.cFileName)+wcslen(dir)+2>=COUNT(path)) continue;
        swprintf(path,COUNT(path),L"%ls\\%ls",dir,data.cFileName);
        if (!remove && queue_full()) break;
        if (remove?DeleteFile(path):load_clip(path)) count++;
    } while (FindNextFile(h,&data));
    FindClose(h);
    recovery_init();
    return count;
}
