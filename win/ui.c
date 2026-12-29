#include "platform.h"
#include "resource_ids.h"
#include <shellapi.h>
#include <commctrl.h>
#include <psapi.h>
#include <stdio.h>

#define TRAY_EVENT (WM_APP + 20)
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
    AppendMenu(m, MF_STRING, OPEN_HOME, L"Расшифровки");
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

static HFONT subfont;
static WCHAR words_live[500];
static int levels[15];
static BOOL has_preview;
static int ticks;
static BOOL recorded_text;

static void keep_tail(const WCHAR *s) {
    size_t n=wcslen(s);
    if (n>450) s+=n-450;
    if (IS_LOW_SURROGATE(*s)) s++;
    wcscpy(words_live,s);
    for (WCHAR *p=words_live; *p; p++) if (*p<32) *p=L' ';
}

static void paint_overlay(HWND h) {
    PAINTSTRUCT ps;
    HDC dc=BeginPaint(h,&ps);
    RECT r; GetClientRect(h,&r);
    HDC mem=CreateCompatibleDC(dc);
    HBITMAP image=CreateCompatibleBitmap(dc,r.right,r.bottom);
    HGDIOBJ old=SelectObject(mem,image);
    draw_box(mem,r,RGB(34,28,40),0);
    COLORREF accent=tone==1?RGB(255,87,117):tone==3?RGB(255,174,117):tone==2?RGB(214,191,255):RGB(101,221,177);
    WCHAR top[360];
    if (tone==1) {
        DWORD t=audio_ms()/1000;
        swprintf(top,COUNT(top),L"Запись   %02lu:%02lu      ·      %ls",t/60,t%60,caption);
    } else swprintf(top,COUNT(top),L"%.320ls",caption);
    for (int i=0;i<15;i++) {
        int amp=tone==1 ? min(13,2+levels[i]/8) : tone==2 ? 10-abs((ticks%15)-i) : 3;
        amp=max(2,amp);
        int x=20+i*5;
        draw_box(mem,(RECT){x,27-amp,x+3,27+amp},accent,2);
    }
    draw_label(mem,subfont,top,(RECT){108,8,r.right-16,45},accent,DT_SINGLELINE|DT_END_ELLIPSIS|DT_VCENTER);
    RECT body={20,48,r.right-20,r.bottom-12};
    const WCHAR *s=words_live;
    SelectObject(mem,font);
    RECT test;
    do {
        test=body;
        DrawText(mem,s,-1,&test,DT_CALCRECT|DT_WORDBREAK|DT_NOPREFIX);
        if (test.bottom<=body.bottom && test.right<=body.right) break;
        if (!*s) break;
        s++;
        if (IS_LOW_SURROGATE(*s)) s++;
    } while (*s);
    draw_label(mem,font,s,body,RGB(255,252,254),DT_WORDBREAK|DT_END_ELLIPSIS);
    BitBlt(dc,0,0,r.right,r.bottom,mem,0,0,SRCCOPY);
    SelectObject(mem,old);
    DeleteObject(image); DeleteDC(mem);
    EndPaint(h,&ps);
}

void update_tooltip(void) {
    swprintf(icon.szTip,COUNT(icon.szTip),L"BloodASR    ·    %.96ls",shortcut_label);
    Shell_NotifyIcon(NIM_MODIFY,&icon);
}
void send_command(int id) { PostMessage(window,ACTION,id,0); }

static void tick_overlay(void) {
    if (tone==1) {
        memmove(levels,levels+1,sizeof levels-sizeof levels[0]);
        levels[14]=audio_level();
    }
    ticks=(ticks+1)%120;
    InvalidateRect(window,NULL,FALSE);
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
        if (l == WM_LBUTTONUP) send_command(OPEN_HOME);
        return 0;
    case WM_TIMER:
        if (w == HIDE) { KillTimer(h,HIDE); ShowWindow(h,SW_HIDE); update_tooltip(); }
        if (w == 43) tick_overlay();
        return 0;
    case WM_CLOSE: PostQuitMessage(0); return 0;
    case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
    case WM_NCHITTEST: return HTTRANSPARENT;
    case WM_PAINT: paint_overlay(h); return 0;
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

void ow_status(int mode,const char *text,size_t len) {
    if (file_active()) { file_status(text,len); return; }
    int n=0;
    WCHAR *msg=wide(text,len,&n);
    if (!msg) return;
    if (mode==6) { keep_tail(msg); has_preview=TRUE; free(msg); return; }
    if (mode==1) {
        has_preview=FALSE;
        recorded_text=FALSE;
        ZeroMemory(levels,sizeof levels);
        swprintf(caption,COUNT(caption),L"%.95ls  —  завершить",shortcut_label);
        wcscpy(words_live,config.enabled?L"Говорите. Первый текст появится после ответа ASR.":L"Превью выключено. Текст появится после записи.");
    } else if (mode==5) {
        keep_tail(msg);
        has_preview=TRUE;
        swprintf(caption,COUNT(caption),L"Черновик ASR    ·    %.95ls  —  завершить",shortcut_label);
        mode=1;
    } else if (mode==7) {
        swprintf(caption,COUNT(caption),L"%.180ls",msg);
        if (!has_preview) wcscpy(words_live,L"Запись продолжается. Распознаю её целиком после остановки.");
        mode=1;
    } else {
        swprintf(caption,COUNT(caption),L"%.230ls",msg);
        if (mode==2 && !has_preview) wcscpy(words_live,L"Жду ответ сервера. Текст появится автоматически.");
        if (mode>=3 && !recorded_text) {
            keep_tail(msg);
            wcscpy(caption,mode==3?L"BloodASR    ·    Внимание":L"BloodASR");
        }
        if (mode>=3) recorded_text=FALSE;
    }
    free(msg);
    tone=mode;
    KillTimer(window,HIDE); KillTimer(window,43);
    icon.hIcon=mode==1 && live ? live:standby;
    home_activity(mode,caption,words_live);
    swprintf(icon.szTip,COUNT(icon.szTip),L"%.120ls",mode==1?L"Запись · диктовка":mode==2?caption:shortcut_label);
    Shell_NotifyIcon(NIM_MODIFY,&icon);
    if (config.options&QUIET_MODE) { ShowWindow(window,SW_HIDE); return; }
    MONITORINFO mon={0};
    mon.cbSize=sizeof mon;
    GetMonitorInfo(MonitorFromWindow(GetForegroundWindow(),MONITOR_DEFAULTTOPRIMARY),&mon);
    RECT work=mon.rcWork;
    int width=min(660,work.right-work.left-20),height=138;
    SetWindowPos(window,HWND_TOPMOST,(work.left+work.right-width)/2,work.bottom-height-28,width,height,SWP_NOACTIVATE|SWP_SHOWWINDOW);
    HRGN shape=CreateRoundRectRgn(0,0,width+1,height+1,36,36);
    if (shape && !SetWindowRgn(window,shape,TRUE)) DeleteObject(shape);
    tick_overlay();
    if (mode<=2) SetTimer(window,43,95,NULL);
    else SetTimer(window,HIDE,mode==3?5200:3000,NULL);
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
            if (PostMessage(existing, ACTION, OPEN_HOME, 0)) return 0;
        }
        MessageBox(NULL, L"Уже запущена другая версия. Завершите её через меню в трее и повторите запуск.",
                   TITLE, MB_ICONINFORMATION | MB_SETFOREGROUND);
        return 0;
    }
    startup_status("initializing", 0);
    INITCOMMONCONTROLSEX init = {sizeof init, ICC_STANDARD_CLASSES | ICC_PROGRESS_CLASS | ICC_HOTKEY_CLASS};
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
    init_shortcut(window);
    font=make_font(19,FW_NORMAL);
    subfont=make_font(15,FW_SEMIBOLD);
    history_init();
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
    swprintf(icon.szTip, COUNT(icon.szTip), L"BloodASR   ·   %.96ls",shortcut_label);
    startup_status("adding-tray-icon", 0);
    if (!Shell_NotifyIcon(NIM_ADD, &icon)) {
        startup_error(L"Не удалось добавить значок в трей.", "tray-error", GetLastError());
        return 0;
    }
    if (!background || !configured || !is_shortcut(1)) {
        startup_status("opening-home",0);
        if (!show_home()) {
            startup_error(L"Не удалось открыть историю.", "home-error",GetLastError());
            return 0;
        }
        startup_status("home-visible",0);
        if (!is_shortcut(1)) MessageBox(NULL,L"Клавиши диктовки заняты. Нажмите «Выбрать клавиши» вверху окна.",TITLE,MB_ICONINFORMATION);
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
        if (file_message(&msg) || home_message(&msg)) continue;
        if (msg.hwnd == window) {
            if ((msg.message == WM_HOTKEY && is_shortcut(msg.wParam)) ||
                (msg.message == ACTION && msg.wParam == 1)) {
                if (!phase && (settings_dialog || !*config.url)) { ow_settings(); continue; }
                if (!phase && final_busy()) {
                    const char wait[] = "Завершается предыдущий запрос. Повторите через несколько секунд";
                    ow_status(3, wait, sizeof wait - 1);
                    continue;
                }
                if (phase==1) select_target();
                return 1;
            }
            if (msg.message == WM_HOTKEY && msg.wParam == 2) return 3;
            if (msg.message == ACTION) {
                if (msg.wParam == 8) return 0;
                if (msg.wParam == OPEN_HOME) {
                    if (settings_dialog) ow_settings(); else show_home();
                    continue;
                }
                if (msg.wParam == 14) {
                    if (!phase) choose_key(GetForegroundWindow());
                    continue;
                }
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

int copy_text(const WCHAR *text, int len) {
    size_t bytes = (size_t)(len+1)*sizeof(WCHAR);
    HGLOBAL data = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (!data) return 0;
    void *p = GlobalLock(data);
    if (!p) { GlobalFree(data); return 0; }
    memcpy(p, text, bytes);
    GlobalUnlock(data);
    BOOL ok = FALSE;
    BOOL opened=FALSE;
    for (int i=0;i<8;i++) {
        if (OpenClipboard(window)) { opened=TRUE; break; }
        Sleep(12);
    }
    if (opened) {
        ok = EmptyClipboard() && SetClipboardData(CF_UNICODETEXT, data);
        CloseClipboard();
    }
    if (!ok) GlobalFree(data);
    return ok ? 2 : 0;
}

static BOOL modifiers_held(void) {
    return (GetAsyncKeyState(VK_CONTROL)|GetAsyncKeyState(VK_MENU)|GetAsyncKeyState(VK_SHIFT)|
            GetAsyncKeyState(VK_LWIN)|GetAsyncKeyState(VK_RWIN)) & 0x8000;
}
int ow_deliver(const char *text,size_t len,int copy) {
    int n;
    WCHAR *value=wide(text,len,&n);
    if (!value) return 0;
    int result=copy_text(value,n);
    if (!copy) {
        DWORD sequence=GetClipboardSequenceNumber();
        keep_tail(value);
        recorded_text=TRUE;
        if (result && (config.options&INSERT_TEXT) && same_target()) {
            // Wait briefly for the stop shortcut to be released. Never paste over
            // an unrelated clipboard item or into a newly focused window.
            for (int i=0;i<25 && modifiers_held();i++) Sleep(10);
            if (!modifiers_held() && same_target() && sequence==GetClipboardSequenceNumber() &&
                GetClipboardOwner()==window) {
                INPUT keys[4]={0};
                for (int i=0;i<4;i++) {
                    keys[i].type=INPUT_KEYBOARD;
                    keys[i].ki.wVk=(i==0 || i==3)?VK_CONTROL:'V';
                    keys[i].ki.dwFlags=i>=2?KEYEVENTF_KEYUP:0;
                }
                if (SendInput(4,keys,sizeof(INPUT))==4) result=1;
            }
        }
        history_notice(history_add(value,max(1u,(audio_ms()+500)/1000),FALSE));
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
    release_shortcut();
    home_close();
    DeleteObject(subfont);
    DestroyWindow(window);
    DeleteObject(font);
    CloseHandle(singleton);
    SecureZeroMemory(&config, sizeof config);
    SecureZeroMemory(&editor, sizeof editor);
}
