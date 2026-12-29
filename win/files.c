#include "decoder.h"
#include "segments.h"
#include <commdlg.h>
#include <commctrl.h>
#include <shellapi.h>

static Decoder *source;
static HWND panel;
static HANDLE output[2];
static WCHAR path[2][4096];
static uint64_t processed, duration;
static unsigned batch;
static BOOL with_editor;
static WCHAR *transcript;
static size_t used_chars;
static BOOL history_full;

BOOL file_active(void) { return source != NULL; }
BOOL file_ready(void) { return decoder_ready(source); }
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
    if (msg==WM_CTLCOLORDLG || msg==WM_CTLCOLORSTATIC) {
        SetBkColor((HDC)w,RGB(255,255,255));
        return (INT_PTR)GetStockObject(WHITE_BRUSH);
    }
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
    dialog.lpstrFilter = L"Текст UTF-8\0*.txt\0\0";
    dialog.lpstrDefExt = L"txt";
    dialog.lpstrTitle = L"Сохранить расшифровку под новым именем";
    dialog.lpstrFile = path[0];
    dialog.nMaxFile = COUNT(path[0])-12;
    dialog.Flags = OFN_EXPLORER | OFN_NOCHANGEDIR | OFN_PATHMUSTEXIST | OFN_NOREADONLYRETURN;
    swprintf(path[0], COUNT(path[0]), L"%ls.txt", input);
    while (GetSaveFileNameW(&dialog)) {
        size_t n = wcslen(path[0]);
        if (n < 4 || _wcsicmp(path[0]+n-4, L".txt")) { wcscat(path[0], L".txt"); n += 4; }
        wcscpy(path[1], path[0]);
        wcscpy(path[1]+n-4, L".asr.txt");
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
    with_editor = editor.enabled;
    if (!choose_output(input)) return 0;
    panel = CreateDialogW(GetModuleHandle(NULL), MAKEINTRESOURCE(102), NULL, procedure);
    if (panel) source = decoder_start(input);
    if (!source) {
        close_outputs();
        DeleteFileW(path[0]);
        if (with_editor) DeleteFileW(path[1]);
        if (panel) DestroyWindow(panel);
        MessageBox(NULL, L"Не удалось открыть задачу расшифровки.", TITLE, MB_ICONERROR);
        return 0;
    }
    processed = duration = batch = 0;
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
    int count = decoder_read(source, buf, cap, &duration);
    if (count > 0) {
        WCHAR from[32], to[32], label[140];
        timestamp(from, processed/32);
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
    DWORD bytes = 0;
    if (len && (!WriteFile(h, text, (DWORD)len, &bytes, NULL) || bytes != len)) return 0;
    if (!WriteFile(h, "\r\n\r\n", 4, &bytes, NULL) || bytes != 4 || !FlushFileBuffers(h)) return 0;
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
    if (duration) SendDlgItemMessage(panel, 502, PBM_SETPOS, min(999, (processed/32)*1000/duration), 0);
    SetDlgItemText(panel, 503, L"Читаю следующий фрагмент…");
    decoder_resume(source);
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
    decoder_close(source);
    source = NULL;
    close_outputs();
    if (success) SendDlgItemMessage(panel, 502, PBM_SETPOS, 1000, 0);
    file_status(text, len);
    home_activity(0,L"",L"");
    if (success && (history_full || transcript)) {
        BOOL saved=!history_full && history_add(transcript,(DWORD)(processed/32000),TRUE);
        history_notice(saved);
        if (!saved) append_log(L"TXT сохранён. Не удалось добавить текст в историю.");
    }
    free(transcript); transcript=NULL;
    SetDlgItemText(panel, IDCANCEL, L"Закрыть");
    EnableWindow(GetDlgItem(panel, 507), TRUE);
    FlashWindow(panel, TRUE);
}
