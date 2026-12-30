#include "local.h"
#include "version.h"
#include <bcrypt.h>
#include <process.h>
#include <stdio.h>

// Only the user-initiated package worker can access the network. A recognition
// job can open verified local assets, but cannot fetch, update or fall back.
static struct {
    HANDLE thread;
    volatile LONG canceled,percent;
    const LocalModel *model;
    size_t count;
    int operation;
} task;
static SRWLOCK lock=SRWLOCK_INIT;
static const LocalModel *cached;
static size_t cached_count;
static void *instance;
static ULONGLONG touched;

static BOOL path_for(const LocalModel *m,size_t i,WCHAR *path,BOOL create) {
    DWORD n=GetEnvironmentVariable(L"LOCALAPPDATA",path,MAX_PATH);
    if (!n || n>=MAX_PATH) return FALSE;
    const WCHAR *parts[]={L"BloodASR",L"Models",m->id,m->files[i].file};
    for (size_t j=0;j<COUNT(parts);j++) {
        if (wcslen(path)+wcslen(parts[j])+7>=MAX_PATH) return FALSE;
        wcscat(path,L"\\"); wcscat(path,parts[j]);
        if (create && j<3 && !CreateDirectory(path,NULL) && GetLastError()!=ERROR_ALREADY_EXISTS) return FALSE;
    }
    return TRUE;
}

static size_t required(const LocalModel *m,const WCHAR *lang) {
    int index=local_language(m,lang);
    if (index<0 || m->detector_files>=m->file_count) return 0;
    return m->file_count-(m->languages[index].detect?0:m->detector_files);
}

static BOOL present(const LocalModel *m,size_t i) {
    WCHAR path[MAX_PATH];
    WIN32_FILE_ATTRIBUTE_DATA a;
    return path_for(m,i,path,FALSE) && GetFileAttributesEx(path,GetFileExInfoStandard,&a) &&
        !a.nFileSizeHigh && a.nFileSizeLow==m->files[i].size && !(a.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY);
}

static ULONGLONG missing_bytes(const LocalModel *m,size_t count) {
    ULONGLONG bytes=0;
    for (size_t i=0;i<count;i++) if (!present(m,i)) bytes+=m->files[i].size;
    return bytes;
}

ULONGLONG local_download_size(const LocalModel *m,const WCHAR *lang) {
    return missing_bytes(m,required(m,lang));
}

BOOL local_installed(const LocalModel *m) {
    return m && m->detector_files<m->file_count && !missing_bytes(m,m->file_count-m->detector_files);
}

BOOL local_ready(const LocalModel *m,const WCHAR *lang) {
    size_t count=required(m,lang);
    return count && !missing_bytes(m,count);
}

BOOL local_missing(void) {
    return local_selected(&config) && !local_ready(find_local(config.model),config.language);
}

static BOOL verified(const ModelFile *file,BYTE *data) {
    BYTE digest[32];
    BCRYPT_ALG_HANDLE alg=NULL;
    if (BCryptOpenAlgorithmProvider(&alg,BCRYPT_SHA256_ALGORITHM,NULL,0)<0) return FALSE;
    BOOL ok=BCryptHash(alg,NULL,0,data,file->size,digest,sizeof digest)>=0;
    BCryptCloseAlgorithmProvider(alg,0);
    static const char digits[]="0123456789abcdef";
    if (!ok || strlen(file->sha256)!=64) return FALSE;
    for (int i=0;i<32;i++) if (digits[digest[i]>>4]!=file->sha256[2*i] ||
                                 digits[digest[i]&15]!=file->sha256[2*i+1]) return FALSE;
    return TRUE;
}

static int stopped(void *unused) {
    (void)unused;
    return InterlockedCompareExchange(&task.canceled,0,0)!=0;
}

static int download(const ModelFile *file,BYTE *data,ULONGLONG prior,ULONGLONG total) {
    WCHAR hostname[256],route[1024];
    URL_COMPONENTS u={0};
    u.dwStructSize=sizeof u;
    u.lpszHostName=hostname; u.dwHostNameLength=COUNT(hostname);
    u.lpszUrlPath=route; u.dwUrlPathLength=COUNT(route);
    if (!WinHttpCrackUrl(file->url,0,0,&u) || u.nScheme!=INTERNET_SCHEME_HTTPS) return MODEL_NETWORK;
    DWORD status=0,n=sizeof status,policy=WINHTTP_OPTION_REDIRECT_POLICY_DISALLOW_HTTPS_TO_HTTP;
    DWORD disable=WINHTTP_DISABLE_AUTHENTICATION|WINHTTP_DISABLE_COOKIES;
    HINTERNET host=NULL,r=NULL;
    HINTERNET session=WinHttpOpen(APP_USER_AGENT,WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,NULL,NULL,0);
    int result=MODEL_NETWORK;
    if (!session || !WinHttpSetTimeouts(session,6000,6000,15000,30000)) goto done;
    host=WinHttpConnect(session,hostname,u.nPort,0);
    if (!host) goto done;
    r=WinHttpOpenRequest(host,L"GET",route,NULL,NULL,NULL,WINHTTP_FLAG_SECURE);
    if (!r || !WinHttpSetOption(r,WINHTTP_OPTION_REDIRECT_POLICY,&policy,sizeof policy) ||
        !WinHttpSetOption(r,WINHTTP_OPTION_DISABLE_FEATURE,&disable,sizeof disable) ||
        !WinHttpSendRequest(r,NULL,0,NULL,0,0,0) || !WinHttpReceiveResponse(r,NULL) ||
        !WinHttpQueryHeaders(r,WINHTTP_QUERY_STATUS_CODE|WINHTTP_QUERY_FLAG_NUMBER,NULL,&status,&n,NULL) ||
        status!=200) goto done;
    DWORD used=0,got;
    while (used<file->size && !stopped(NULL)) {
        if (!WinHttpReadData(r,data+used,min(65536u,file->size-used),&got) || !got) goto done;
        used+=got;
        InterlockedExchange(&task.percent,(LONG)(95*(prior+used)/total));
    }
    BYTE extra;
    if (stopped(NULL)) result=MODEL_CANCEL;
    else if (WinHttpReadData(r,&extra,1,&got) && !got) result=verified(file,data)?MODEL_OK:MODEL_HASH;
done:
    if (r) WinHttpCloseHandle(r);
    if (host) WinHttpCloseHandle(host);
    if (session) WinHttpCloseHandle(session);
    return result;
}

static BOOL store_file(const WCHAR *path,const ModelBytes *asset) {
    WCHAR temp[MAX_PATH];
    swprintf(temp,COUNT(temp),L"%ls.part",path);
    HANDLE h=CreateFile(temp,GENERIC_WRITE,0,NULL,CREATE_ALWAYS,FILE_ATTRIBUTE_NORMAL,NULL);
    if (h==INVALID_HANDLE_VALUE) return FALSE;
    DWORD written=0;
    BOOL ok=WriteFile(h,asset->bytes,(DWORD)asset->size,&written,NULL) && written==asset->size && FlushFileBuffers(h);
    CloseHandle(h);
    if (ok && MoveFileEx(temp,path,MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)) return TRUE;
    DeleteFile(temp);
    return FALSE;
}

static void unload(void) {
    if (cached) cached->engine->close(instance);
    cached=NULL; instance=NULL;
}

void local_release(BOOL force) {
    if (!TryAcquireSRWLockExclusive(&lock)) return;
    if (force || GetTickCount64()-touched>=120000) unload();
    ReleaseSRWLockExclusive(&lock);
}

static int prepare(const LocalModel *m,size_t count,int operation,AbortCheck cancel,void *context) {
    unload();
    BOOL installing=operation==PACKAGE_INSTALL;
    ULONGLONG total=missing_bytes(m,count),prior=0;
    if (!count || (!installing && total)) return MODEL_MISSING;
    ModelBytes *assets=calloc(count,sizeof *assets);
    if (!assets) return MODEL_IO;
    BOOL *downloaded=calloc(count,sizeof *downloaded);
    if (!downloaded) { free(assets); return MODEL_IO; }
    int result=MODEL_OK;
    for (size_t i=0;i<count;i++) {
        if (cancel(context)) { result=MODEL_CANCEL; break; }
        const ModelFile *f=&m->files[i];
        BYTE *data=malloc(f->size);
        assets[i]=(ModelBytes){data,f->size};
        WCHAR path[MAX_PATH];
        if (!data || !path_for(m,i,path,installing)) { result=MODEL_IO; break; }
        if (!present(m,i)) {
            if (!installing || !total) { result=MODEL_MISSING; break; }
            downloaded[i]=TRUE;
            result=download(f,data,prior,total);
            if (result!=MODEL_OK) break;
            prior+=f->size;
        } else {
            HANDLE h=CreateFile(path,GENERIC_READ,FILE_SHARE_READ,NULL,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,NULL);
            if (h==INVALID_HANDLE_VALUE) { result=MODEL_IO; break; }
            DWORD received=0;
            BOOL ok=ReadFile(h,data,f->size,&received,NULL) && received==f->size;
            CloseHandle(h);
            if (!ok || !verified(f,data)) { result=MODEL_HASH; break; }
        }
    }
    if (cancel(context)) result=MODEL_CANCEL;
    if (result==MODEL_OK) {
        instance=m->engine->open(assets,count);
        if (!instance) result=MODEL_FORMAT;
        else { cached=m; cached_count=count; touched=GetTickCount64(); }
    }
    // Only verified files accepted by the engine can replace a working package.
    if (installing && result==MODEL_OK) {
        for (size_t i=0;i<count;i++) {
            if (!downloaded[i]) continue;
            WCHAR path[MAX_PATH];
            if (cancel(context)) { result=MODEL_CANCEL; break; }
            if (!path_for(m,i,path,TRUE) || !store_file(path,&assets[i])) { result=MODEL_IO; break; }
        }
        if (result!=MODEL_OK) unload();
    }
    for (size_t i=0;i<count;i++) free((void *)assets[i].bytes);
    free(downloaded);
    free(assets);
    return result;
}

int local_run(const LocalModel *m,const WCHAR *language,const char *rules,const BYTE *pcm,
              size_t size,BOOL preview,AbortCheck cancel,void *context,BYTE *out,DWORD *used,DWORD capacity) {
    *used=0;
    char lang[32];
    size_t count=required(m,language);
    if (!count || !size || size%2 ||
        !WideCharToMultiByte(CP_UTF8,0,language,-1,lang,sizeof lang,NULL,NULL)) return -2;
    AcquireSRWLockExclusive(&lock);
    int result=-2;
    if (!cancel(context) && ((cached==m && cached_count==count) || prepare(m,count,PACKAGE_CHECK,cancel,context)==MODEL_OK)) {
        size_t n=m->engine->run(instance,lang,rules,pcm,size,preview,cancel,context,out,capacity);
        touched=GetTickCount64();
        result=-3;
        if (n && n<=capacity && !cancel(context)) { *used=(DWORD)n; result=200; }
    }
    ReleaseSRWLockExclusive(&lock);
    return result;
}

static unsigned __stdcall manage(void *unused) {
    (void)unused;
    const LocalModel *m=task.model;
    int result=MODEL_OK;
    AcquireSRWLockExclusive(&lock);
    if (task.operation==PACKAGE_REMOVE) {
        unload();
        for (size_t i=0;i<m->file_count;i++) {
            WCHAR path[MAX_PATH];
            if (!path_for(m,i,path,FALSE)) { result=MODEL_IO; break; }
            if (!DeleteFile(path) && GetLastError()!=ERROR_FILE_NOT_FOUND && GetLastError()!=ERROR_PATH_NOT_FOUND)
                result=MODEL_IO;
        }
    } else result=prepare(m,task.count,task.operation,stopped,NULL);
    ReleaseSRWLockExclusive(&lock);
    return (unsigned)result;
}

int package_poll(int *percent) {
    if (!task.thread) return MODEL_CANCEL;
    *percent=(int)InterlockedCompareExchange(&task.percent,0,0);
    if (WaitForSingleObject(task.thread,0)!=WAIT_OBJECT_0) return MODEL_BUSY;
    DWORD code=MODEL_IO;
    GetExitCodeThread(task.thread,&code);
    CloseHandle(task.thread);
    task.thread=NULL;
    return (int)code;
}
BOOL package_start(const LocalModel *m,const WCHAR *language,int operation) {
    int percent=0;
    if (!m || package_poll(&percent)==MODEL_BUSY) return FALSE;
    task.count=required(m,language);
    if (!task.count) return FALSE;
    task.model=m; task.operation=operation;
    task.percent=task.canceled=0;
    task.thread=(HANDLE)_beginthreadex(NULL,0,manage,NULL,0,NULL);
    return task.thread!=NULL;
}
void package_cancel(void) {
    if (task.thread) InterlockedExchange(&task.canceled,1);
}
