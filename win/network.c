#include "platform.h"
#include "version.h"
#include <process.h>
#include <commdlg.h>
#include <shellapi.h>
#include <bcrypt.h>
#include <stdio.h>
#include <wctype.h>

// The updater has a fixed origin and a separate, fixed installer name. A media
// URL can never supply an executable path, a version or an installer hash.
#define MANIFEST L"https://raw.githubusercontent.com/levkovalenko/blood-asr/master/updates/windows-x64.txt"
#define SETUP L"https://github.com/levkovalenko/blood-asr/releases/download/v%ls/BloodASR-Setup.exe"
typedef struct {
    HANDLE thread;
    volatile LONG cancel,received;
    BOOL automatic,media;
    WCHAR url[4096],dest[4050],version[32];
    BYTE digest[32];
    char manifest[192];
    int result;
} Transfer;
static Transfer task;

BOOL update_manifest(const char *text,WCHAR *version,BYTE *digest,BOOL *newer) {
    unsigned a,b,c,x,y,z;
    int pos=0;
    if (sscanf(text,"%4u.%4u.%4u%n",&a,&b,&c,&pos)!=3 || pos<=0 || text[pos]!='\n') return FALSE;
    char canon[32];
    int len=snprintf(canon,sizeof canon,"%u.%u.%u\n",a,b,c);
    if (len!=pos+1 || strncmp(canon,text,len)) return FALSE;
    const char *hex=text+len;
    if (strspn(hex,"0123456789abcdef")!=64 || (hex[64] && strcmp(hex+64,"\n"))) return FALSE;
    for (int i=0;i<32;i++) {
        unsigned value;
        if (sscanf(hex+2*i,"%2x",&value)!=1) return FALSE;
        digest[i]=(BYTE)value;
    }
    if (sscanf(APP_VERSION,"%u.%u.%u",&x,&y,&z)!=3) return FALSE;
    *newer=a>x || (a==x && (b>y || (b==y && c>z)));
    swprintf(version,32,L"%u.%u.%u",a,b,c);
    return TRUE;
}

static BOOL canceled(void) { return InterlockedCompareExchange(&task.cancel,0,0)!=0; }
static BOOL get_resource(const WCHAR *url,BOOL manifest) {
    URL_COMPONENTS u={0}; u.dwStructSize=sizeof u;
    u.dwHostNameLength=u.dwUrlPathLength=u.dwExtraInfoLength=u.dwUserNameLength=u.dwPasswordLength=(DWORD)-1;
    if (!WinHttpCrackUrl(url,0,0,&u) || u.nScheme!=INTERNET_SCHEME_HTTPS || u.dwUserNameLength ||
        u.dwPasswordLength || !u.dwHostNameLength || u.dwHostNameLength>=256 || !u.dwUrlPathLength ||
        wcspbrk(url,L"\r\n#")) return FALSE;
    WCHAR host[256]={0};
    wcsncpy(host,u.lpszHostName,u.dwHostNameLength);
    HINTERNET session=NULL,connection=NULL,request=NULL;
    HANDLE output=INVALID_HANDLE_VALUE;
    BCRYPT_ALG_HANDLE alg=NULL;
    BCRYPT_HASH_HANDLE hash=NULL;
    BOOL ok=FALSE;
    DWORD size,status=0,l=sizeof status;
    DWORD policy=task.media?WINHTTP_OPTION_REDIRECT_POLICY_NEVER:WINHTTP_OPTION_REDIRECT_POLICY_DISALLOW_HTTPS_TO_HTTP;
    DWORD disable=WINHTTP_DISABLE_AUTHENTICATION|WINHTTP_DISABLE_COOKIES;
    ULONGLONG total=0,limit=manifest?sizeof task.manifest-1:task.media?2147483647u:33554432u;
    session=WinHttpOpen(L"BloodASR/0.6.0",WINHTTP_ACCESS_TYPE_NO_PROXY,NULL,NULL,0);
    if (!session || !WinHttpSetTimeouts(session,6000,6000,15000,15000)) goto done;
    connection=WinHttpConnect(session,host,u.nPort,0);
    if (!connection) goto done;
    request=WinHttpOpenRequest(connection,L"GET",u.lpszUrlPath,NULL,NULL,NULL,WINHTTP_FLAG_SECURE);
    if (!request || !WinHttpSetOption(request,WINHTTP_OPTION_REDIRECT_POLICY,&policy,sizeof policy) ||
        !WinHttpSetOption(request,WINHTTP_OPTION_DISABLE_FEATURE,&disable,sizeof disable) ||
        !WinHttpSendRequest(request,NULL,0,NULL,0,0,0) || !WinHttpReceiveResponse(request,NULL) ||
        !WinHttpQueryHeaders(request,WINHTTP_QUERY_STATUS_CODE|WINHTTP_QUERY_FLAG_NUMBER,NULL,&status,&l,NULL) ||
        status!=200 || canceled()) goto done;
    if (task.media) {
        WCHAR mime[256]; l=sizeof mime;
        if (WinHttpQueryHeaders(request,WINHTTP_QUERY_CONTENT_TYPE,NULL,mime,&l,NULL) &&
            _wcsnicmp(mime,L"audio/",6) && _wcsnicmp(mime,L"video/",6) &&
            _wcsnicmp(mime,L"application/octet-stream",24) && _wcsnicmp(mime,L"application/ogg",15)) goto done;
    }
    if (!manifest) {
        if (!task.media && (BCryptOpenAlgorithmProvider(&alg,BCRYPT_SHA256_ALGORITHM,NULL,0)<0 ||
            BCryptCreateHash(alg,&hash,NULL,0,NULL,0,0)<0)) goto done;
        output=CreateFile(task.dest,GENERIC_WRITE,0,NULL,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,NULL);
        if (output==INVALID_HANDLE_VALUE) goto done;
    }
    BYTE buf[32768];
    while (!canceled()) {
        if (!WinHttpReadData(request,buf,sizeof buf,&size)) goto done;
        if (!size) { ok=total>0; break; }
        if (total+size>limit) goto done;
        if (manifest) {
            if (memchr(buf,0,size)) goto done;
            memcpy(task.manifest+total,buf,size);
        } else {
            DWORD written;
            if ((hash && BCryptHashData(hash,buf,size,0)<0) ||
                !WriteFile(output,buf,size,&written,NULL) || written!=size) goto done;
        }
        total+=size;
        InterlockedExchange(&task.received,(LONG)total);
    }
    if (ok && hash) {
        BYTE actual[32];
        ok=BCryptFinishHash(hash,actual,sizeof actual,0)>=0 && !memcmp(task.digest,actual,sizeof actual);
    }
done:
    if (output!=INVALID_HANDLE_VALUE) {
        CloseHandle(output);
        if (!ok) DeleteFile(task.dest);
    }
    if (hash) BCryptDestroyHash(hash);
    if (alg) BCryptCloseAlgorithmProvider(alg,0);
    if (request) WinHttpCloseHandle(request);
    if (connection) WinHttpCloseHandle(connection);
    if (session) WinHttpCloseHandle(session);
    return ok;
}
static unsigned __stdcall worker(void *arg) {
    (void)arg;
    if (task.media) {
        if (get_resource(task.url,FALSE)) task.result=2;
        return 0;
    }
    BOOL newer=FALSE;
    if (!get_resource(MANIFEST,TRUE) || !update_manifest(task.manifest,task.version,task.digest,&newer)) return 0;
    if (!newer) { task.result=1; return 0; }
    WCHAR local[MAX_PATH],dir[MAX_PATH];
    DWORD n=GetEnvironmentVariable(L"LOCALAPPDATA",local,COUNT(local));
    if (!n || n+98>=COUNT(local)) return 0;
    swprintf(dir,COUNT(dir),L"%ls\\BloodASR\\Updates",local);
    if (!CreateDirectory(dir,NULL) && GetLastError()!=ERROR_ALREADY_EXISTS) return 0;
    swprintf(task.url,COUNT(task.url),SETUP,task.version);
    swprintf(task.dest,COUNT(task.dest),L"%ls\\BloodASR-%ls-%lu-%llu.part",dir,task.version,GetCurrentProcessId(),GetTickCount64());
    if (get_resource(task.url,FALSE)) task.result=3;
    return 0;
}
static INT_PTR CALLBACK procedure(HWND dlg,UINT msg,WPARAM wp,LPARAM lp) {
    if (msg==WM_INITDIALOG) {
        style_dialog(dlg);
        if (GetDlgItem(dlg,980)) SendDlgItemMessage(dlg,980,EM_SETLIMITTEXT,COUNT(task.url)-1,0);
        else SetTimer(dlg,101,150,NULL);
        return TRUE;
    }
    if (msg==WM_TIMER && wp==101) {
        if (WaitForSingleObject(task.thread,0)==WAIT_OBJECT_0) EndDialog(dlg,IDOK);
        else {
            WCHAR line[128];
            swprintf(line,COUNT(line),L"%ls   ·   %.1f МиБ",canceled()?L"Останавливаю…":task.media?L"Скачиваю запись":L"Проверяю обновление",
                     InterlockedCompareExchange(&task.received,0,0)/1048576.0);
            SetDlgItemText(dlg,981,line);
        }
        return TRUE;
    }
    if (msg==WM_COMMAND && LOWORD(wp)==IDOK && GetDlgItem(dlg,980)) {
        GetDlgItemText(dlg,980,task.url,COUNT(task.url));
        if (!_wcsnicmp(task.url,L"https://",8)) EndDialog(dlg,IDOK);
        else MessageBox(dlg,L"Нужна прямая HTTPS-ссылка.",TITLE,MB_OK);
        return TRUE;
    }
    if (msg==WM_CLOSE || (msg==WM_COMMAND && LOWORD(wp)==IDCANCEL)) {
        if (GetDlgItem(dlg,981)) InterlockedExchange(&task.cancel,1);
        else EndDialog(dlg,IDCANCEL);
        return TRUE;
    }
    if (msg==WM_DRAWITEM) { style_button((DRAWITEMSTRUCT *)lp,wp==IDOK); return TRUE; }
    return theme_dialog(msg,wp);
}
static BOOL destination(HWND owner) {
    if (DialogBox(GetModuleHandle(NULL),MAKEINTRESOURCE(109),owner,procedure)!=IDOK) return FALSE;
    static const WCHAR *allowed[]={L".wav",L".mp3",L".mp4",L".m4a",L".ogg",L".flac",L".webm",L".opus",L".aac",L".wma"};
    WCHAR source[4096]; wcscpy(source,task.url);
    WCHAR *query=wcschr(source,L'?'); if (query) *query=0;
    WCHAR *ext=wcsrchr(source,L'.');
    const WCHAR *chosen=L".wav";
    for (size_t i=0;i<COUNT(allowed);i++) if (ext && !_wcsicmp(ext,allowed[i])) chosen=allowed[i];
    swprintf(task.dest,COUNT(task.dest),L"Запись%ls",chosen);
    OPENFILENAMEW dialog={0};
    dialog.lStructSize=sizeof dialog; dialog.hwndOwner=owner;
    dialog.lpstrFilter=L"Запись\0*.wav;*.mp3;*.m4a;*.ogg;*.mp4;*.flac;*.aac;*.opus;*.webm;*.wma\0\0";
    dialog.lpstrTitle=L"Сохранить запись под новым именем";
    dialog.lpstrDefExt=chosen+1;
    dialog.lpstrFile=task.dest; dialog.nMaxFile=COUNT(task.dest);
    dialog.Flags=OFN_EXPLORER|OFN_NOCHANGEDIR|OFN_PATHMUSTEXIST;
    if (!GetSaveFileNameW(&dialog)) return FALSE;
    ext=wcsrchr(task.dest,L'.');
    for (size_t i=0;i<COUNT(allowed);i++) if (ext && !_wcsicmp(ext,allowed[i])) return TRUE;
    MessageBox(owner,L"Укажите расширение аудио или видео.",TITLE,MB_ICONWARNING);
    return FALSE;
}
void update_auto(HWND owner) {
    if (!extras.updates || task.thread) return;
    ZeroMemory(&task,sizeof task);
    task.automatic=TRUE;
    task.thread=(HANDLE)_beginthreadex(NULL,0,worker,NULL,0,NULL);
    if (task.thread) SetTimer(owner,95,1200,NULL);
}
BOOL update_finished(void) { return task.thread && WaitForSingleObject(task.thread,0)==WAIT_OBJECT_0; }
int network_action(HWND owner,int action) {
    if (action!=UPDATE_READY) {
        if (task.thread) { MessageBox(owner,L"Проверка обновлений уже выполняется.",TITLE,MB_OK); return 0; }
        ZeroMemory(&task,sizeof task);
        task.media=action==IMPORT_URL;
        if (task.media && !destination(owner)) { SecureZeroMemory(&task,sizeof task); return 0; }
        task.thread=(HANDLE)_beginthreadex(NULL,0,worker,NULL,0,NULL);
        if (!task.thread) return 0;
        DialogBox(GetModuleHandle(NULL),MAKEINTRESOURCE(110),owner,procedure);
        WaitForSingleObject(task.thread,INFINITE);
    }
    if (!update_finished()) return 0;
    CloseHandle(task.thread); task.thread=NULL;
    SecureZeroMemory(task.url,sizeof task.url);
    if (canceled()) {
        if (task.result>=2) DeleteFile(task.dest);
        return 0;
    }
    if (task.result<2) {
        if (!task.automatic) MessageBox(owner,task.result?L"Установлена актуальная версия.":
            task.media?L"Не удалось скачать запись. Проверьте прямую ссылку, доступ и новое имя файла.":
            L"Не удалось проверить версию или загрузить проверенное обновление.",TITLE,MB_OK);
        return 0;
    }
    if (task.media) {
        if (!*config.url) { MessageBox(owner,L"Файл сохранён. Укажите сервер ASR в настройках.",TITLE,MB_OK); return 0; }
        return MessageBox(owner,L"Файл сохранён. Отправить его на ваш сервер распознавания?",TITLE,
            MB_YESNO|MB_DEFBUTTON2)==IDYES && set_file_input(task.dest)?9:0;
    }
    WCHAR note[450];
    swprintf(note,COUNT(note),L"Доступна версия %ls без цифровой подписи. SHA-256 совпадает с опубликованным на GitHub. Закрыть BloodASR и запустить установщик?",task.version);
    if (failed_count() || has_pending() || MessageBox(owner,note,TITLE,MB_YESNO|MB_DEFBUTTON2|MB_ICONQUESTION)!=IDYES) {
        DeleteFile(task.dest); return 0;
    }
    WCHAR exe[4050];
    wcscpy(exe,task.dest); wcscpy(wcsrchr(exe,L'.'),L".exe");
    if (MoveFile(task.dest,exe)) {
        SHELLEXECUTEINFO info={0};
        info.cbSize=sizeof info; info.lpFile=exe; info.nShow=SW_SHOWNORMAL;
        if (ShellExecuteEx(&info)) return 8;
    }
    DeleteFile(task.dest);
    MessageBox(owner,L"Не удалось запустить установщик. Откройте страницу релизов GitHub.",TITLE,MB_ICONERROR);
    return 0;
}
#ifdef BLOOD_NETWORK_FIXTURE
// Only compiled into the standalone Windows test executable. No installation.
int test_update_download(void) {
    BOOL newer=FALSE;
    if (!get_resource(MANIFEST,TRUE) || !update_manifest(task.manifest,task.version,task.digest,&newer)) return 1;
    const char *prior="0.4.0\n81108a85958d1c330f3151235e23cd3a978216489057a244a3db79bda01b708d\n";
    if (!update_manifest(prior,task.version,task.digest,&newer) || newer) return 2;
    wcscpy(task.dest,L"update-test.part");
    swprintf(task.url,COUNT(task.url),SETUP,task.version);
    if (!get_resource(task.url,FALSE) || task.received<100000 || !DeleteFile(task.dest)) return 3;
    task.digest[0]^=1;
    if (get_resource(task.url,FALSE) || GetFileAttributes(task.dest)!=INVALID_FILE_ATTRIBUTES) return 4;
    puts("PASS: live GitHub manifest and known installer, mismatched digest rejected without installation");
    ZeroMemory(&task,sizeof task);
    task.media=TRUE;
    wcscpy(task.dest,L"download-check.wav");
    wcscpy(task.url,L"http://example.invalid/silence.wav");
    worker(NULL);
    if (task.result || GetFileAttributes(task.dest)!=INVALID_FILE_ATTRIBUTES) return 5;
    wcscpy(task.url,L"https://raw.githubusercontent.com/levkovalenko/blood-asr/master/tests/silence.wav");
    worker(NULL);
    if (task.result!=2 || task.received!=3244) return 6;
    task.result=0;
    worker(NULL);
    if (task.result || !DeleteFile(task.dest)) return 7;
    puts("PASS: HTTPS audio download, plain HTTP rejected, no overwrite");
    return 0;
}
#endif
