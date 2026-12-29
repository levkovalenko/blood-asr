#include "platform.h"
#include "resource_ids.h"
#include <shellapi.h>
#include <commctrl.h>
#include <psapi.h>
#include <stdio.h>

#define TRAY_EVENT (WM_APP + 20)
#define ACTION (WM_APP + 21)
#define HIDE 41
#define POLL 42
#define WINDOW_CLASS L"OWLiteWindow"
static HWND window;
static HANDLE singleton;
static NOTIFYICONDATA icon;
static HFONT font;
static WCHAR caption[512];
static int phase, tone;
static UINT taskbar_restart;
static BOOL modal;
static HICON app_icon, standby, live;

// One diagnostic line, replaced on each startup step. No paths, settings, or user content.
static void startup_status(const char *stage, DWORD code) {
    WCHAR folder[MAX_PATH], path[MAX_PATH];
    DWORD len = GetEnvironmentVariable(L"LOCALAPPDATA", folder, COUNT(folder));
    if (!len || len + COUNT(L"\\BloodASR\\startup.log") > COUNT(path)) return;
    wcscat(folder, L"\\BloodASR");
    if (!CreateDirectory(folder, NULL) && GetLastError() != ERROR_ALREADY_EXISTS) return;
    swprintf(path, COUNT(path), L"%ls\\startup.log", folder);
    HANDLE f = CreateFile(path, GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS,
                          FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) return;
    SYSTEMTIME now;
    GetLocalTime(&now);
    char line[160];
    int n = snprintf(line, sizeof line, "%04u-%02u-%02u %02u:%02u:%02u  %s  win32=%lu\r\n",
        now.wYear, now.wMonth, now.wDay, now.wHour, now.wMinute, now.wSecond, stage, code);
    DWORD written;
    if (n > 0 && n < (int)sizeof line) WriteFile(f, line, (DWORD)n, &written, NULL);
    CloseHandle(f);
}

void startup_error(const WCHAR *message, const char *stage, DWORD code) {
    startup_status(stage, code);
    WCHAR text[500];
    swprintf(text, COUNT(text), L"%ls\n\nКод Windows: %lu", message, code);
    MessageBox(NULL, text, TITLE, MB_ICONERROR | MB_SETFOREGROUND);
}

static BOOL background_start(void) {
    int argc = 0;
    WCHAR **args = CommandLineToArgvW(GetCommandLine(), &argc);
    if (!args) return FALSE;
    BOOL background = argc == 2 && !wcscmp(args[1], L"--background");
    LocalFree(args);
    return background;
}

void set_dialog_icons(HWND dialog) {
    SendMessage(dialog, WM_SETICON, ICON_BIG, (LPARAM)app_icon);
    SendMessage(dialog, WM_SETICON, ICON_SMALL, (LPARAM)standby);
}

// A white microphone replaces the mouth while recording, even in quiet mode.
static HICON recording_icon(void) {
    HDC screen = GetDC(NULL);
    HDC dc = CreateCompatibleDC(screen);
    HBITMAP image = CreateCompatibleBitmap(screen, 32, 32);
    HBITMAP mask = CreateBitmap(32, 32, 1, 1, NULL);
    HGDIOBJ original = SelectObject(dc, image);
    HGDIOBJ brush = SelectObject(dc, GetStockObject(DC_BRUSH));
    HGDIOBJ pen = SelectObject(dc, GetStockObject(NULL_PEN));
    PatBlt(dc, 0, 0, 32, 32, BLACKNESS);
    SetDCBrushColor(dc, RGB(211,43,66));
    RoundRect(dc, 0, 0, 32, 32, 10, 10);
    SetDCBrushColor(dc, RGB(255,255,255));
    RoundRect(dc, 12, 5, 21, 20, 9, 9);
    HPEN stroke = CreatePen(PS_SOLID, 2, RGB(255,255,255));
    SelectObject(dc, stroke);
    const POINT points[] = {{8,15},{9,19},{12,22},{16,23},{20,22},{23,19},{24,15}};
    Polyline(dc, points, (int)COUNT(points));
    MoveToEx(dc,16,23,NULL); LineTo(dc,16,27);
    MoveToEx(dc,12,27,NULL); LineTo(dc,21,27);
    SelectObject(dc, GetStockObject(NULL_PEN));
    SelectObject(dc, mask);
    PatBlt(dc, 0, 0, 32, 32, WHITENESS);
    SelectObject(dc, GetStockObject(BLACK_BRUSH));
    RoundRect(dc, 0, 0, 32, 32, 10, 10);
    SelectObject(dc, original);
    SelectObject(dc, pen);
    SelectObject(dc, brush);
    ICONINFO info = {TRUE, 0, 0, mask, image};
    HICON result = CreateIconIndirect(&info);
    DeleteObject(stroke);
    DeleteObject(image);
    DeleteObject(mask);
    DeleteDC(dc);
    ReleaseDC(NULL, screen);
    return result;
}

static void show_memory(HMENU menu) {
    PROCESS_MEMORY_COUNTERS counters = {0};
    counters.cb = sizeof counters;
    if (!GetProcessMemoryInfo(GetCurrentProcess(), &counters, sizeof counters)) return;
    WCHAR stats[128];
    swprintf(stats, COUNT(stats), L"В памяти  %.1f МиБ     ·     пик  %.1f МиБ",
        (double)counters.WorkingSetSize / 1048576.0,
        (double)counters.PeakWorkingSetSize / 1048576.0);
    AppendMenu(menu, MF_STRING | MF_GRAYED, 0, stats);
    AppendMenu(menu, MF_SEPARATOR, 0, NULL);
}

static void menu(void) {
    HMENU m = CreatePopupMenu();
    if (!m) return;
    show_memory(m);
    if (phase) AppendMenu(m, MF_STRING, 3, file_active() ? L"Прервать расшифровку" : L"Отменить диктовку");
    else {
        AppendMenu(m, MF_STRING, 9, L"Расшифровать файл…");
        AppendMenu(m, MF_STRING, 4, L"Скопировать последний текст");
        AppendMenu(m, MF_STRING, 11, L"Скопировать исходный текст ASR");
        AppendMenu(m, MF_SEPARATOR, 0, NULL);
        AppendMenu(m, MF_STRING, 5, L"Настройки…");
    }
    AppendMenu(m, MF_SEPARATOR, 0, NULL);
    AppendMenu(m, MF_STRING, 8, L"Выход");
    POINT point;
    GetCursorPos(&point);
    SetForegroundWindow(window);
    UINT choice = TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON, point.x, point.y, 0, window, NULL);
    DestroyMenu(m);
    if (choice) PostMessage(window, ACTION, choice, 0);
    PostMessage(window, WM_NULL, 0, 0);
}

static LRESULT CALLBACK wndproc(HWND h, UINT msg, WPARAM w, LPARAM l) {
    if (taskbar_restart && msg == taskbar_restart) {
        Shell_NotifyIcon(NIM_ADD, &icon);
        return 0;
    }
    switch (msg) {
    case TRAY_EVENT:
        if (modal) return 0;
        if (l == WM_RBUTTONUP) menu();
        if (l == WM_LBUTTONUP && !phase) PostMessage(h, ACTION, 5, 0);
        return 0;
    case WM_TIMER:
        if (w == HIDE) { KillTimer(h, HIDE); ShowWindow(h, SW_HIDE); }
        return 0;
    case WM_CLOSE: PostQuitMessage(0); return 0;
    case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
    case WM_NCHITTEST: return HTTRANSPARENT;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(h, &ps);
        RECT r;
        GetClientRect(h, &r);
        SetDCBrushColor(dc, RGB(23,28,40));
        FillRect(dc, &r, (HBRUSH)GetStockObject(DC_BRUSH));
        RECT accent = {0, 0, 6, r.bottom};
        SetDCBrushColor(dc, tone == 3 ? RGB(255,123,107) : tone == 1 ? RGB(80,224,182) : RGB(133,180,255));
        FillRect(dc, &accent, (HBRUSH)GetStockObject(DC_BRUSH));
        SelectObject(dc, font);
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, RGB(246,248,255));
        InflateRect(&r, -18, 0);
        DrawText(dc, caption, -1, &r, DT_NOPREFIX | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);
        EndPaint(h, &ps);
        return 0;
    }
    }
    return DefWindowProc(h, msg, w, l);
}

WCHAR *wide(const char *text, size_t len, int *n) {
    *n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text, (int)len, NULL, 0);
    if (*n <= 0) return NULL;
    WCHAR *out = calloc((size_t)*n + 1, sizeof(WCHAR));
    if (out && !MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text, (int)len, out, *n)) {
        free(out);
        return NULL;
    }
    return out;
}

void ow_status(int mode, const char *text, size_t len) {
    if (file_active()) { file_status(text, len); return; }
    int n = 0;
    WCHAR *msg = wide(text, len, &n);
    if (!msg) return;
    tone = mode;
    KillTimer(window, HIDE);
    icon.hIcon = mode == 1 && live ? live : standby;
    if (config.options & QUIET_MODE) {
        ShowWindow(window, SW_HIDE);
        wcsncpy(icon.szTip, msg, COUNT(icon.szTip)-1);
        icon.szTip[COUNT(icon.szTip)-1] = 0;
        Shell_NotifyIcon(NIM_MODIFY, &icon);
        free(msg);
        return;
    }
    MONITORINFO mon = {0};
    mon.cbSize = sizeof mon;
    GetMonitorInfo(MonitorFromWindow(GetForegroundWindow(), MONITOR_DEFAULTTOPRIMARY), &mon);
    RECT work = mon.rcWork;
    int width = min(680, work.right-work.left-20), height = 60;
    // Keep the most recent text visible as new segments arrive.
    HDC dc = GetDC(window);
    HGDIOBJ prev = SelectObject(dc, font);
    int start = n > 480 ? n-480 : 0;
    SIZE bounds = {0};
    while (start < n) {
        if (IS_LOW_SURROGATE(msg[start])) { ++start; continue; }
        GetTextExtentPoint32(dc, msg+start, n-start, &bounds);
        if (bounds.cx <= width - 58) break;
        ++start;
    }
    SelectObject(dc, prev);
    ReleaseDC(window, dc);
    swprintf(caption, COUNT(caption), L"%ls%ls", start ? L"…" : L"", msg+start);
    free(msg);
    SetWindowPos(window, HWND_TOPMOST, (work.left+work.right-width)/2, work.bottom-height-36,
                 width, height, SWP_NOACTIVATE | SWP_SHOWWINDOW);
    InvalidateRect(window, NULL, FALSE);
    if (mode >= 3) SetTimer(window, HIDE, mode == 3 ? 4500 : 1250, NULL);
    wcscpy(icon.szTip, mode == 1 ? L"Идёт запись   ·   Esc — отменить" :
                       mode == 2 ? L"Распознаю…" : TITLE L"   ·   Ctrl + Alt + Space");
    Shell_NotifyIcon(NIM_MODIFY, &icon);
}

int ow_settings(void) {
    modal = TRUE;
    BOOL saved = edit_settings();
    modal = FALSE;
    return saved;
}
void cancel_from_window(void) { PostMessage(window, ACTION, 3, 0); }

int ow_open(void) {
    BOOL background = background_start();
    // Share the single-instance lock with OpenWhispr Lite during upgrades.
    SetLastError(ERROR_SUCCESS);
    singleton = CreateMutex(NULL, FALSE, L"Local\\OpenWhisprLite-v1");
    if (!singleton) {
        startup_error(L"Не удалось проверить запуск приложения.", "mutex", GetLastError());
        return 0;
    }
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        CloseHandle(singleton);
        if (background) return 0;
        HWND existing = NULL;
        for (int i = 0; i < 20 && !existing; ++i) {
            existing = FindWindow(WINDOW_CLASS, TITLE);
            if (!existing) Sleep(50);
        }
        if (existing) {
            DWORD pid = 0;
            GetWindowThreadProcessId(existing, &pid);
            if (pid) AllowSetForegroundWindow(pid);
            if (PostMessage(existing, ACTION, 5, 0)) return 0;
        }
        MessageBox(NULL, L"Уже запущена другая версия. Завершите её через меню в трее и повторите запуск.",
                   TITLE, MB_ICONINFORMATION | MB_SETFOREGROUND);
        return 0;
    }
    startup_status("initializing", 0);
    INITCOMMONCONTROLSEX init = {sizeof init, ICC_STANDARD_CLASSES | ICC_PROGRESS_CLASS};
    InitCommonControlsEx(&init);
    WNDCLASS wc = {0};
    wc.hInstance = GetModuleHandle(NULL);
    app_icon = LoadIcon(wc.hInstance, MAKEINTRESOURCE(IDI_BLOODASR));
    if (!app_icon) app_icon = LoadIcon(NULL, IDI_APPLICATION);
    wc.hIcon = app_icon;
    wc.lpfnWndProc = wndproc;
    wc.lpszClassName = WINDOW_CLASS;
    taskbar_restart = RegisterWindowMessage(L"TaskbarCreated");
    if (!RegisterClass(&wc)) {
        startup_error(L"Не удалось зарегистрировать класс окна.", "register-window", GetLastError());
        return 0;
    }
    window = CreateWindowEx(WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_TRANSPARENT,
        wc.lpszClassName, TITLE, WS_POPUP, 0, 0, 1, 1, NULL, NULL, wc.hInstance, NULL);
    if (!window) {
        startup_error(L"Не удалось создать окно приложения.", "create-window", GetLastError());
        return 0;
    }
    if (!RegisterHotKey(window, 1, MOD_CONTROL | MOD_ALT | MOD_NOREPEAT, VK_SPACE)) {
        startup_error(L"Не удалось занять Ctrl + Alt + Space. Освободите сочетание и повторите запуск.",
                      "hotkey", GetLastError());
        return 0;
    }
    font = CreateFont(-19,0,0,0,FW_MEDIUM,FALSE,FALSE,FALSE,DEFAULT_CHARSET,0,0,CLEARTYPE_QUALITY,0,L"Segoe UI");
    startup_status("loading-settings", 0);
    BOOL configured = load_settings();
    icon.cbSize = sizeof icon;
    icon.hWnd = window;
    icon.uID = 1;
    icon.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    icon.uCallbackMessage = TRAY_EVENT;
    standby = LoadImage(wc.hInstance, MAKEINTRESOURCE(IDI_BLOODASR), IMAGE_ICON,
                        GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_DEFAULTCOLOR);
    if (!standby) standby = app_icon;
    live = recording_icon();
    icon.hIcon = standby;
    wcscpy(icon.szTip, TITLE L"   ·   Ctrl + Alt + Space");
    startup_status("adding-tray-icon", 0);
    if (!Shell_NotifyIcon(NIM_ADD, &icon)) {
        startup_error(L"Не удалось добавить значок в трей.", "tray-error", GetLastError());
        return 0;
    }
    if (!background || !configured) {
        startup_status("opening-settings", 0);
        if (!ow_settings()) return 0;
        startup_status("settings-visible", 0);
    } else {
        startup_status("background", 0);
    }
    return 1;
}

int ow_next(int next_phase) {
    if (phase != next_phase) {
        if (!phase) {
            if (!file_active()) RegisterHotKey(window, 2, MOD_NOREPEAT, VK_ESCAPE);
            SetTimer(window, POLL, 40, NULL);
        } else if (!next_phase) {
            UnregisterHotKey(window, 2);
            KillTimer(window, POLL);
        }
        phase = next_phase;
    }
    MSG msg;
    while (GetMessage(&msg, NULL, 0, 0) > 0) {
        if (settings_dialog && msg.hwnd == settings_dialog && msg.message == WM_TIMER &&
            msg.wParam == 15 && response_ready(2)) return 12;
        if (settings_dialog && IsDialogMessage(settings_dialog, &msg)) continue;
        if (file_message(&msg)) continue;
        if (msg.hwnd == window) {
            if (msg.message == WM_HOTKEY && msg.wParam == 1) {
                if (!phase && (settings_dialog || !*config.url)) { ow_settings(); continue; }
                if (!phase && final_busy()) {
                    const char wait[] = "Завершается предыдущий запрос. Повторите через несколько секунд";
                    ow_status(3, wait, sizeof wait - 1);
                    continue;
                }
                return 1;
            }
            if (msg.message == WM_HOTKEY && msg.wParam == 2) return 3;
            if (msg.message == ACTION) {
                if (msg.wParam == 8) return 0;
                if (msg.wParam == 9) {
                    if (settings_dialog || !*config.url) { ow_settings(); continue; }
                    if (final_busy()) {
                        MessageBox(NULL, L"Ещё завершается прошлый запрос. Повторите позже.", TITLE, MB_ICONINFORMATION);
                        continue;
                    }
                }
                return (int)msg.wParam;
            }
            if (msg.message == WM_TIMER && msg.wParam == POLL) {
                if (response_ready(1)) return 7;
                if (response_ready(0)) return 6;
                if (phase == 3 && file_ready()) return 10;
                if (phase == 1) return 2;
            }
        }
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }
    return 0;
}

static int copy_text(const WCHAR *text, int len) {
    size_t bytes = (size_t)(len+1)*sizeof(WCHAR);
    HGLOBAL data = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (!data) return 0;
    void *p = GlobalLock(data);
    if (!p) { GlobalFree(data); return 0; }
    memcpy(p, text, bytes);
    GlobalUnlock(data);
    BOOL ok = FALSE;
    if (OpenClipboard(window)) {
        ok = EmptyClipboard() && SetClipboardData(CF_UNICODETEXT, data);
        CloseClipboard();
    }
    if (!ok) GlobalFree(data);
    return ok ? 2 : 0;
}

int ow_deliver(const char *text, size_t len, int copy) {
    int n;
    WCHAR *value = wide(text, len, &n);
    if (!value) return 0;
    int result = 0;
    if (copy || !(config.options & INSERT_TEXT)) result = copy_text(value, n);
    else if (same_target() && !(GetAsyncKeyState(VK_CONTROL) & 0x8000) &&
             !(GetAsyncKeyState(VK_MENU) & 0x8000) && !(GetAsyncKeyState(VK_SHIFT) & 0x8000)) {
        // Do not synthesize Enter or Tab from server-controlled text.
        for (int i=0; i<n; ++i) if (value[i] < 32) value[i] = L' ';
        INPUT *keys = calloc((size_t)n*2, sizeof(INPUT));
        if (keys) {
            for (int i=0; i<n; ++i) {
                INPUT *k = &keys[i*2];
                k->type = INPUT_KEYBOARD;
                k->ki.wScan = value[i];
                k->ki.dwFlags = KEYEVENTF_UNICODE;
                k[1] = k[0];
                k[1].ki.dwFlags |= KEYEVENTF_KEYUP;
            }
            UINT count = (UINT)n*2;
            if (same_target() && SendInput(count, keys, sizeof(INPUT)) == count) result = 1;
            free(keys);
        }
    }
    free(value);
    return result;
}

void ow_close(void) {
    ow_abort();
    if (settings_dialog) DestroyWindow(settings_dialog);
    Shell_NotifyIcon(NIM_DELETE, &icon);
    if (live) DestroyIcon(live);
    if (standby && standby != app_icon) DestroyIcon(standby);
    UnregisterHotKey(window, 2);
    UnregisterHotKey(window, 1);
    DestroyWindow(window);
    DeleteObject(font);
    CloseHandle(singleton);
    SecureZeroMemory(&config, sizeof config);
    SecureZeroMemory(&editor, sizeof editor);
}
