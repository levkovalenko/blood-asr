#include "decoder.h"
#include "segments.h"
#include <commdlg.h>
#include <commctrl.h>
#include <shellapi.h>
#include <wincrypt.h>
#include <stdio.h>

static Decoder *source;
static HWND panel;
static HANDLE output[2];
static WCHAR path[2][4096];
static uint64_t processed, duration, resumed_from;
static unsigned batch;
static BOOL with_editor;
static WCHAR *transcript;
static size_t used_chars;
static BOOL history_full;
static uint64_t start_ms;
static unsigned subtitle;
static int format;
static const WCHAR *extensions[]={L"txt",L"md",L"srt",L"vtt",L"txt"};
static const WCHAR registry[]=L"Software\\BloodASR";
static struct {
    WCHAR path[4096];
    WIN32_FILE_ATTRIBUTE_DATA attrs;
    uint64_t bytes;
} check;
static uint64_t resume_at(const WCHAR *input) {
    ZeroMemory(&check,sizeof check);
    wcscpy(check.path,input);
    if (!GetFileAttributesEx(input,GetFileExInfoStandard,&check.attrs)) return 0;
    BYTE bytes[sizeof check+2048];
    DWORD n=sizeof bytes;
    if (RegGetValue(HKEY_CURRENT_USER,registry,L"ResumeFile",RRF_RT_REG_BINARY,NULL,bytes,&n)!=ERROR_SUCCESS) return 0;
    DATA_BLOB enc={n,bytes},clear={0};
    if (!CryptUnprotectData(&enc,NULL,NULL,NULL,NULL,CRYPTPROTECT_UI_FORBIDDEN,&clear)) return 0;
    uint64_t pos=0;
    if (clear.cbData==sizeof check) {
        __typeof__(check) previous;
        memcpy(&previous,clear.pbData,sizeof previous);
        if (!memcmp(previous.path,check.path,sizeof check.path) &&
            previous.attrs.nFileSizeHigh==check.attrs.nFileSizeHigh && previous.attrs.nFileSizeLow==check.attrs.nFileSizeLow &&
            !CompareFileTime(&previous.attrs.ftLastWriteTime,&check.attrs.ftLastWriteTime)) pos=previous.bytes;
    }
    LocalFree(clear.pbData);
    if (!pos) return 0;
    WCHAR note[260];
    swprintf(note,COUNT(note),L"Продолжить с %llu мин %02llu с? Сохраните продолжение в новый файл. Кнопка «Нет» начнёт с начала.",pos/1920000,pos/32000%60);
    return MessageBox(NULL,note,TITLE,MB_YESNO|MB_ICONQUESTION)==IDYES?pos:0;
}
static void checkpoint(void) {
    check.bytes=processed;
    DATA_BLOB raw={sizeof check,(BYTE *)&check},enc={0};
    if (CryptProtectData(&raw,NULL,NULL,NULL,NULL,CRYPTPROTECT_UI_FORBIDDEN,&enc)) {
        RegSetKeyValue(HKEY_CURRENT_USER,registry,L"ResumeFile",REG_BINARY,enc.pbData,enc.cbData);
        LocalFree(enc.pbData);
    }
}

// Read-ahead owns copies until the corresponding ordered Blood request claims
// them. A failed speculative launch can always be repeated in the normal slot.
typedef struct { uint8_t *pcm; int bytes,slot; } Ahead;
static Ahead ahead[2];
static int loaded,claim,terminal;
static BOOL decoder_finished;
BOOL prefetch_ready(void) { return source && !decoder_finished && loaded<parallelism()-1 && decoder_ready(source); }
int claim_prefetch(void) { int id=claim; claim=0; return id; }
int ow_prefetch(uint8_t *buf,size_t cap) {
    if (!prefetch_ready() || cap<BLOCK_BYTES) return 0;
    uint8_t *copy=malloc(BLOCK_BYTES);
    if (!copy) return 0;
    int n=decoder_read(source,buf,cap,&duration);
    if (n<=0) { decoder_finished=TRUE; terminal=n; free(copy); return 0; }
    memcpy(copy,buf,n);
    int slot=loaded && ahead[0].slot==3?4:3;
    ahead[loaded++]=(Ahead){copy,n,slot};
    decoder_resume(source);
    return n;
}
int ow_prefetch_slot(void) { return loaded?ahead[loaded-1].slot:0; }
static void clear_ahead(void) {
    for (int i=0;i<loaded;i++) free(ahead[i].pcm);
    loaded=claim=terminal=0; decoder_finished=FALSE;
    cancel_ahead();
}

BOOL file_active(void) { return source != NULL; }
BOOL file_ready(void) { return loaded || decoder_finished || decoder_ready(source); }
BOOL file_message(MSG *msg) { return panel && IsDialogMessage(panel, msg); }

static void append_log(const WCHAR *line) {
    HWND box = GetDlgItem(panel, 504);
    if (GetWindowTextLength(box) > 40000) SetWindowText(box, L"");
    SendMessage(box, EM_SETSEL, (WPARAM)-1, -1);
    SendMessage(box, EM_REPLACESEL, FALSE, (LPARAM)line);
    SendMessage(box, EM_REPLACESEL, FALSE, (LPARAM)L"\r\n");
    SendMessage(box, EM_SCROLLCARET, 0, 0);
}

static INT_PTR CALLBACK procedure(HWND dlg, UINT msg, WPARAM w, LPARAM l) {
    (void)l;
    if (msg == WM_INITDIALOG) {
        style_dialog(dlg);
        SendDlgItemMessage(dlg, 502, PBM_SETRANGE32, 0, 1000);
        SendDlgItemMessage(dlg, 504, EM_SETLIMITTEXT, 70000, 0);
        return TRUE;
    }
    if (msg==WM_DRAWITEM) { style_button((DRAWITEMSTRUCT *)l,w==507); return TRUE; }
    if (theme_dialog(msg,w)) return theme_dialog(msg,w);
    if (msg == WM_CLOSE || (msg == WM_COMMAND && LOWORD(w) == IDCANCEL)) {
        if (source) cancel_from_window();
        else DestroyWindow(dlg);
        return TRUE;
    }
    if (msg == WM_COMMAND && LOWORD(w) == 507 && !source) {
        ShellExecuteW(dlg, L"open", path[0], NULL, NULL, SW_SHOWNORMAL);
        return TRUE;
    }
    if (msg == WM_DESTROY) panel = NULL;
    return FALSE;
}

static void close_outputs(void) {
    for (int i=0; i<2; ++i) {
        if (output[i] && output[i] != INVALID_HANDLE_VALUE) CloseHandle(output[i]);
        output[i] = NULL;
    }
}

// Never truncate an existing transcript or the selected source. Save UTF-8.
static BOOL choose_output(const WCHAR *input) {
    OPENFILENAMEW dialog = {0};
    dialog.lStructSize = sizeof dialog;
    static const WCHAR *filters[]={L"Текст\0*.txt\0\0",L"Markdown\0*.md\0\0",L"SubRip\0*.srt\0\0",L"WebVTT\0*.vtt\0\0",L"Реплики\0*.txt\0\0"};
    const WCHAR *ext=extensions[format];
    dialog.lpstrFilter=filters[format];
    dialog.lpstrDefExt=ext;
    dialog.lpstrTitle = L"Сохранить расшифровку под новым именем";
    dialog.lpstrFile = path[0];
    dialog.nMaxFile = COUNT(path[0])-12;
    dialog.Flags = OFN_EXPLORER | OFN_NOCHANGEDIR | OFN_PATHMUSTEXIST | OFN_NOREADONLYRETURN;
    swprintf(path[0], COUNT(path[0]), L"%ls.%ls", input, ext);
    while (GetSaveFileNameW(&dialog)) {
        size_t n = wcslen(path[0]);
        size_t suffix=wcslen(ext)+1;
        if (n<suffix || path[0][n-suffix]!=L'.' || _wcsicmp(path[0]+n-suffix+1,ext)) {
            wcscat(path[0],L"."); wcscat(path[0],ext); n+=suffix;
        }
        wcscpy(path[1], path[0]);
        wcscpy(path[1]+n-suffix, L".asr.txt");
        output[0] = CreateFileW(path[0], GENERIC_WRITE, FILE_SHARE_READ, NULL,
                                CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
        if (output[0] != INVALID_HANDLE_VALUE) {
            if (!with_editor) return TRUE;
            output[1] = CreateFileW(path[1], GENERIC_WRITE, FILE_SHARE_READ, NULL,
                                    CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
            if (output[1] != INVALID_HANDLE_VALUE) return TRUE;
            close_outputs();
            DeleteFileW(path[0]);
        }
        close_outputs();
        MessageBoxW(NULL, L"Файл уже существует или папка недоступна. Выберите другое имя.",
                    TITLE, MB_ICONWARNING);
    }
    return FALSE;
}

int ow_select_file(void) {
    WCHAR input[4096] = {0};
    OPENFILENAMEW dialog = {0};
    dialog.lStructSize = sizeof dialog;
    dialog.lpstrFilter = L"Аудио и видео\0*.wav;*.mp3;*.m4a;*.aac;*.flac;*.wma;*.mp4;*.ogg;*.opus;*.webm\0Все файлы\0*.*\0\0";
    dialog.lpstrTitle = L"Выберите запись для отправки на настроенный сервер ASR";
    dialog.lpstrFile = input;
    dialog.nMaxFile = COUNT(input)-24;
    dialog.Flags = OFN_NOCHANGEDIR | OFN_EXPLORER | OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;
    if (source || !GetOpenFileNameW(&dialog)) return 0;
    if (panel) DestroyWindow(panel);
    format=export_format();
    with_editor = editor.enabled;
    uint64_t resume=resume_at(input);
    if (!choose_output(input)) return 0;
    panel = CreateDialogW(GetModuleHandle(NULL), MAKEINTRESOURCE(102), NULL, procedure);
    if (panel) source = decoder_start(input,resume);
    if (!source) {
        close_outputs();
        DeleteFileW(path[0]);
        if (with_editor) DeleteFileW(path[1]);
        if (panel) DestroyWindow(panel);
        MessageBox(NULL, L"Не удалось открыть задачу расшифровки.", TITLE, MB_ICONERROR);
        return 0;
    }
    processed=resumed_from=resume;
    duration=batch=subtitle=0;
    used_chars=0;
    history_full=FALSE;
    SetDlgItemText(panel, 501, input);
    SetDlgItemText(panel, 505, path[0]);
    SetDlgItemText(panel, 506, with_editor ? path[1] : L"Корректировка LLM выключена");
    home_activity(2,L"Расшифровка файла",L"Открываю аудиозапись…");
    ShowWindow(panel, SW_SHOWNORMAL);
    return 1;
}

static void timestamp(WCHAR *s, uint64_t milliseconds) {
    unsigned sec = (unsigned)(milliseconds / 1000);
    swprintf(s, 32, L"%02u:%02u:%02u", sec/3600, sec/60%60, sec%60);
}

int ow_read_file(uint8_t *buf, size_t cap) {
    int count;
    if (loaded) {
        Ahead a=ahead[0];
        if ((size_t)a.bytes>cap) return -1;
        count=a.bytes;
        memcpy(buf,a.pcm,count);
        free(a.pcm);
        claim=a.slot;
        ahead[0]=ahead[1]; loaded--;
    } else if (decoder_finished) return terminal;
    else {
        count=decoder_read(source,buf,cap,&duration);
        if (count>0 && parallelism()>1) decoder_resume(source);
    }
    if (count > 0) {
        WCHAR from[32], to[32], label[140];
        start_ms=processed/32;
        timestamp(from,start_ms);
        processed += (unsigned)count;
        timestamp(to, processed/32);
        swprintf(label, COUNT(label), L"\r\n№ %u    %ls – %ls", ++batch, from, to);
        append_log(label);
    }
    return count;
}

void file_status(const char *text, size_t len) {
    int n = 0;
    WCHAR *value = wide(text, len, &n);
    if (!value) return;
    WCHAR label[350], end[32], total[32];
    timestamp(end, processed/32);
    timestamp(total, duration);
    swprintf(label, COUNT(label), L"%.200ls     %ls / %ls", value, end, duration ? total : L"—");
    SetDlgItemText(panel, 503, label);
    if (source) home_activity(2,L"Расшифровка файла",label);
    append_log(value);
    free(value);
}

int ow_save_part(int raw, const char *text, size_t len) {
    if (!source || (raw != 0 && raw != 1)) return 0;
    if (raw && !with_editor) return 1;
    HANDLE h = output[raw];
    DWORD bytes=0;
    if (!raw && format==3 && batch==1 &&
        (!WriteFile(h,"WEBVTT\r\n\r\n",10,&bytes,NULL) || bytes!=10)) return 0;
    if (len && !raw && format>=1 && format<=3) {
        char prefix[144];
        DWORD n=(DWORD)format_prefix(prefix,sizeof prefix,format,start_ms,processed/32,++subtitle);
        if (!n || n>=sizeof prefix || !WriteFile(h,prefix,n,&bytes,NULL) || bytes!=n) return 0;
    }
    if (len && (!WriteFile(h, text, (DWORD)len, &bytes, NULL) || bytes != len)) return 0;
    if ((len || raw || format==0) && (!WriteFile(h,"\r\n\r\n",4,&bytes,NULL) || bytes!=4)) return 0;
    if (!FlushFileBuffers(h)) return 0;
    int n = 0;
    WCHAR *value = wide(text, len, &n);
    if (!raw && len && !history_full && !(config.options & NO_HISTORY)) {
        size_t next=used_chars+(used_chars?4:0)+n;
        WCHAR *buf=value && next<=TEXT_LIMIT ? realloc(transcript,(next+1)*sizeof(WCHAR)) : NULL;
        if (buf) {
            transcript=buf;
            if (used_chars) memcpy(buf+used_chars,L"\r\n\r\n",4*sizeof(WCHAR));
            memcpy(buf+next-n,value,(n+1)*sizeof(WCHAR));
            used_chars=next;
        } else history_full=TRUE;
    }
    if (value && n > 6000) value[6000] = 0;
    append_log(value ? value : L"[пауза]");
    free(value);
    return 1;
}

void ow_advance(void) {
    checkpoint();
    if (duration) SendDlgItemMessage(panel, 502, PBM_SETPOS, min(999, (processed/32)*1000/duration), 0);
    SetDlgItemText(panel, 503, L"Читаю следующий фрагмент…");
    if (parallelism()==1) decoder_resume(source);
}

int ow_retry(const char *text, size_t len) {
    int n = 0;
    WCHAR *value = wide(text, len, &n);
    WCHAR prompt[512];
    swprintf(prompt, COUNT(prompt), L"%ls. Повторить отправку фрагмента № %u?\nГотовый текст уже сохранён.",
             value ? value : L"Ошибка распознавания", batch);
    free(value);
    return MessageBoxW(panel, prompt, TITLE, MB_ICONWARNING | MB_RETRYCANCEL) == IDRETRY;
}

void ow_end_file(int success, const char *text, size_t len) {
    if (!source) return;
    clear_ahead();
    if (success) RegDeleteKeyValue(HKEY_CURRENT_USER,registry,L"ResumeFile");
    decoder_close(source);
    source = NULL;
    close_outputs();
    if (success) SendDlgItemMessage(panel, 502, PBM_SETPOS, 1000, 0);
    file_status(text, len);
    home_activity(0,L"",L"");
    if (success && (history_full || transcript)) {
        BOOL saved=!history_full && history_add(transcript,(DWORD)((processed-resumed_from)/32000),TRUE);
        history_notice(saved);
        if (!saved) append_log(L"Файл сохранён. Не удалось добавить текст в историю.");
    }
    free(transcript); transcript=NULL;
    SetDlgItemText(panel, IDCANCEL, L"Закрыть");
    EnableWindow(GetDlgItem(panel, 507), TRUE);
    FlashWindow(panel, TRUE);
}
