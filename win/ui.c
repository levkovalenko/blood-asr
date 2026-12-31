#include "platform.h"
#include "local.h"
#include "resource_ids.h"
#include <shellapi.h>
#include <commctrl.h>
#include <psapi.h>
#include <shellscalingapi.h>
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
static WPARAM recording_id;
static int phase, tone;
static BOOL behind;
BOOL is_background_result(void) { return behind; }
WCHAR *raw_text;
void release_raw(void) {
    if (raw_text) { SecureZeroMemory(raw_text,wcslen(raw_text)*sizeof(WCHAR)); free(raw_text); raw_text=NULL; }
}
void ow_original(const char *text,size_t len) {
    int count;
    release_raw();
    raw_text=wide(text,len,&count);
}
static DWORD last_asr,last_llm;
void record_latency(int slot,BOOL llm,DWORD elapsed) {
    if (!slot) return;
    if (llm) last_llm=elapsed;
    else { last_asr=elapsed; last_llm=0; }
}

static UINT taskbar_restart;
static BOOL modal;
static HICON app_icon, standby, live, processing;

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

// UI thread only. Fixed event names and numbers, never request or response data.
void trace_stage(const char *event,DWORD value) {
    WCHAR path[MAX_PATH];
    DWORD n=GetEnvironmentVariable(L"LOCALAPPDATA",path,COUNT(path));
    if (!n || n+COUNT(L"\\BloodASR\\dictation.log")>COUNT(path)) return;
    wcscat(path,L"\\BloodASR\\dictation.log");
    HANDLE f=CreateFile(path,GENERIC_WRITE,FILE_SHARE_READ,NULL,OPEN_ALWAYS,FILE_ATTRIBUTE_NORMAL,NULL);
    if (f==INVALID_HANDLE_VALUE) return;
    if (!strcmp(event,"start") || GetFileSize(f,NULL)>8192) SetEndOfFile(f);
    else SetFilePointer(f,0,NULL,FILE_END);
    char line[96];
    int count=snprintf(line,sizeof line,"%lu %s=%lu\r\n",GetTickCount(),event,value);
    DWORD written;
    if (count>0 && count<(int)sizeof line) WriteFile(f,line,(DWORD)count,&written,NULL);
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
    if (warming()) AppendMenu(m,MF_STRING|MF_GRAYED,0,L"Микрофон открыт · предзапись 400 мс");
    show_memory(m);
    if (phase==1) AppendMenu(m,MF_STRING,PAUSE_INPUT,is_paused()?L"Продолжить запись":L"Пауза");
    if (phase) AppendMenu(m, MF_STRING, 3, file_active() ? L"Прервать расшифровку" : L"Отменить диктовку");
    else {
        if (failed_count()) {
            WCHAR info[120];
            swprintf(info,COUNT(info),L"Повторить отправку   ·   в памяти %d",failed_count());
            AppendMenu(m,MF_STRING,RETRY_AUDIO,info);
            AppendMenu(m,MF_STRING,DISCARD_AUDIO,L"Удалить неотправленный звук…");
        }
        AppendMenu(m, MF_STRING, 9, L"Открыть файлы для расшифровки…");
        AppendMenu(m, MF_STRING, 4, L"Скопировать последний текст");
        AppendMenu(m, MF_STRING, 11, L"Скопировать исходный текст ASR");
        AppendMenu(m, MF_SEPARATOR, 0, NULL);
        AppendMenu(m, MF_STRING,MEETING,L"Записать встречу в WAV…");
            AppendMenu(m,MF_STRING,IMPORT_URL,L"Импорт по ссылке…");
            AppendMenu(m,MF_SEPARATOR,0,NULL);
            AppendMenu(m,MF_STRING,UPDATES,L"Проверить обновления…");
            if (recovery_available()) {
                AppendMenu(m,MF_STRING,RESTORE_CLIP,L"Восстановить диктовки…");
                AppendMenu(m,MF_STRING,CLEAR_RECOVERED,L"Удалить аварийные копии…");
            }
            AppendMenu(m,MF_STRING,EXPAND,L"Диктовка и приватность…");
        AppendMenu(m, MF_STRING, 5, L"Настройки…");
    }
    AppendMenu(m, MF_SEPARATOR, 0, NULL);
    AppendMenu(m, MF_STRING, 8, L"Выход");
    POINT point;
    GetCursorPos(&point);
    SetForegroundWindow(window);
    paint_menu(m);
    UINT choice = TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON, point.x, point.y, 0, window, NULL);
    menu_release(m);
    if (choice) PostMessage(window, ACTION, choice, 0);
    PostMessage(window, WM_NULL, 0, 0);
}

static HFONT subfont,detailfont,symbolfont;
static UINT panel_dpi=96;
static WCHAR words_live[500];
static int levels[15];
static BOOL has_preview,live_notice;
static int ticks;
static BOOL recorded_text;

static void keep_tail(const WCHAR *s) {
    size_t n=wcslen(s);
    if (n>450) s+=n-450;
    if (IS_LOW_SURROGATE(*s)) s++;
    wcscpy(words_live,s);
    for (WCHAR *p=words_live; *p; p++) if (*p<32) *p=L' ';
}

static HDC overlay_dc;
static HBITMAP overlay_bitmap;
static HGDIOBJ overlay_previous;
static int surface_w,surface_h;
static int hover_action;
static BOOL overlay_dirty=TRUE;
static BOOL no_signal;
static ULONGLONG audio_seen;
static BOOL opening_mic,mic_problem;

static void discard_surface(void) {
    if (!overlay_dc) return;
    SelectObject(overlay_dc,overlay_previous);
    DeleteObject(overlay_bitmap);
    DeleteDC(overlay_dc);
    overlay_dc=NULL;
}

static BOOL dragging;
static POINT grip;
static const WCHAR prefs[]=L"Software\\BloodASR";
static struct { int x,y,placed,compact; } position;
static void remember_panel(void) {
    RegSetKeyValue(HKEY_CURRENT_USER,prefs,L"PanelV2",REG_BINARY,&position,sizeof position);
}
void reset_panel(void) {
    ZeroMemory(&position,sizeof position);
    remember_panel();
}
static void position_panel(HWND h) {
    RECT old;
    GetWindowRect(h,&old);
    MONITORINFO mon={0};
    mon.cbSize=sizeof mon;
    POINT pos={position.x,position.y};
    HMONITOR display=MonitorFromWindow(GetForegroundWindow(),MONITOR_DEFAULTTOPRIMARY);
    if (position.placed && MonitorFromPoint(pos,MONITOR_DEFAULTTONULL)==display)
        display=MonitorFromPoint(pos,MONITOR_DEFAULTTONEAREST);
    else pos=(POINT){INT_MIN,INT_MIN};
    GetMonitorInfo(display,&mon);
    RECT work=mon.rcWork;
    BOOL compact=position.compact && tone<=2;
    UINT dx=96,dy=96;
    if (FAILED(GetDpiForMonitor(display,MDT_EFFECTIVE_DPI,&dx,&dy))) dx=GetDpiForSystem();
#ifdef BLOOD_NETWORK_FIXTURE
    extern UINT fixture_dpi;
    if (fixture_dpi) dx=fixture_dpi;
#endif
    panel_dpi=dx;
    int width=min(px(compact?444:512,dx),work.right-work.left-px(20,dx)),height=px(compact?54:162,dx);
    if (pos.x==INT_MIN) {
        pos.x=work.right-width-px(24,dx);
        pos.y=work.bottom-height-px(24,dx);
    }
    int x=max(work.left,min(work.right-width,pos.x)),y=max(work.top,min(work.bottom-height,pos.y));
    if (width!=old.right-old.left || height!=old.bottom-old.top) {
        int diameter=px(compact?52:38,dx);
        HRGN clip=CreateRoundRectRgn(0,0,width+1,height+1,diameter,diameter);
        if (clip && !SetWindowRgn(h,clip,FALSE)) DeleteObject(clip);
    }
    SetWindowPos(h,HWND_TOPMOST,x,y,width,height,SWP_NOACTIVATE|SWP_SHOWWINDOW|SWP_NOOWNERZORDER);
    overlay_dirty=TRUE;
}
static int panel_hit(HWND h,LPARAM lp) {
    RECT r; GetClientRect(h,&r);
    r.right=dip(r.right,panel_dpi);
    int x=dip((short)LOWORD(lp),panel_dpi),y=dip((short)HIWORD(lp),panel_dpi);
    if (y<8 || y>45) return 0;
    if (x>=r.right-49 && x<=r.right-8) return 2;
    if (mic_problem) {
        if (x>=r.right-218 && x<r.right-52) return 6;
        if (x>=r.right-352 && x<r.right-222) return 7;
        return 0;
    }
    if (tone<=2 && x>=r.right-228 && x<r.right-187) return 4;
    if (tone==1 && x>=r.right-187 && x<r.right-142) return 3;
    if (tone==3 && failed_count() && x>=r.right-172 && x<r.right-52) return 5;
    if (tone==1 && x>=r.right-142 && x<r.right-52) return 1;
    return 0;
}
static void paint_overlay(HWND h) {
    PAINTSTRUCT ps;
    HDC dc=BeginPaint(h,&ps);
    RECT r; GetClientRect(h,&r);
    if (r.right<=1 || r.bottom<=1) { EndPaint(h,&ps); return; }
    if (!overlay_dc || surface_w!=r.right || surface_h!=r.bottom) {
        discard_surface();
        overlay_dc=CreateCompatibleDC(dc);
        overlay_bitmap=CreateCompatibleBitmap(dc,r.right,r.bottom);
        overlay_previous=SelectObject(overlay_dc,overlay_bitmap);
        surface_w=r.right; surface_h=r.bottom;
        overlay_dirty=TRUE;
    }
    HDC mem=overlay_dc;
    int saved=logical_canvas(mem,panel_dpi);
    r.right=dip(r.right,panel_dpi); r.bottom=dip(r.bottom,panel_dpi);
    COLORREF base=RGB(32,26,34),white=RGB(255,251,249),muted=RGB(196,180,197);
    BOOL paused=tone==1 && is_paused(),compact=r.bottom<60;
    BOOL llm=tone==2 && !wcsncmp(caption,L"LLM",3);
    COLORREF accent=tone==1?(paused?RGB(249,194,116):RGB(255,92,124)):tone==3?RGB(255,177,106):
        tone==2?RGB(212,197,255):RGB(111,227,185);
    draw_box(mem,(RECT){0,0,r.right,compact?r.bottom:54},base,0);
    UINT line=DT_SINGLELINE|DT_END_ELLIPSIS|DT_VCENTER|DT_NOPREFIX;
    const WCHAR *symbol=tone==1?(paused?L"\uE769":L"\uE720"):tone==2?(llm?L"\uE70F":L"\uE9D9"):
        tone==3?L"\uE7BA":L"\uE73E";
    draw_box(mem,(RECT){13,9,47,43},tone==1?RGB(83,32,51):RGB(61,50,68),17);
    draw_label(mem,symbolfont,symbol,(RECT){13,9,47,43},accent,line|DT_CENTER);
    WCHAR top[256];
    if (tone==1) {
        DWORD t=audio_ms()/1000;
        swprintf(top,COUNT(top),L"%ls   %02lu:%02lu",paused?L"Пауза":no_signal?L"Нет сигнала":L"Запись",t/60,t%60);
    } else swprintf(top,COUNT(top),L"%.230ls",tone==2?opening_mic?L"Микрофон…":llm?L"Корректирую · LLM":L"Распознаю · ASR":caption);
    if (mic_problem) wcscpy(top,L"Микрофон");
    int pad=mic_problem?356:tone<=2?230:tone==3 && failed_count()?175:50;
    draw_label(mem,subfont,top,(RECT){58,5,r.right-pad,47},accent,line);
    if (((tone==1 && !no_signal) || tone==2) && !compact && r.right>=504) {
        int start=tone==1?180:r.right-173;
        for (int i=0;i<15;i++) {
            int amp=tone==1?(paused?1:min(14,2+levels[i]/8)):max(2,12-2*abs(((ticks%22)-4)-i));
            int x=start+i*5;
            draw_box(mem,(RECT){x,26-amp,x+3,26+amp},accent,2);
        }
    }
    if (tone<=2) {
        RECT fold={r.right-224,9,r.right-190,43};
        if (hover_action==4) draw_box(mem,fold,RGB(81,63,79),9);
        draw_label(mem,symbolfont,compact?L"\uE70D":L"\uE70E",fold,white,line|DT_CENTER);
    }
    if (mic_problem) {
        RECT device={r.right-350,9,r.right-224,43};
        RECT privacy={r.right-216,9,r.right-56,43};
        draw_box(mem,device,hover_action==7?RGB(104,82,99):RGB(66,51,65),10);
        draw_label(mem,subfont,L"Выбрать вход",device,white,line|DT_CENTER);
        draw_box(mem,privacy,hover_action==6?RGB(236,57,90):RGB(191,31,66),10);
        draw_label(mem,subfont,L"Доступ в Windows",privacy,white,line|DT_CENTER);
    } else if (tone==3 && failed_count()) {
        RECT retry={r.right-168,9,r.right-56,43};
        draw_box(mem,retry,hover_action==5?RGB(236,57,90):RGB(191,31,66),10);
        draw_label(mem,subfont,L"Повторить",retry,white,line|DT_CENTER);
    }
    if (tone==1) {
        RECT pause={r.right-182,9,r.right-148,43};
        draw_box(mem,pause,hover_action==3?RGB(104,82,99):RGB(66,51,65),10);
        draw_label(mem,symbolfont,is_paused()?L"\uE768":L"\uE769",pause,white,line|DT_CENTER);
        RECT stop={r.right-139,9,r.right-56,43};
        draw_box(mem,stop,hover_action==1?RGB(236,57,90):RGB(191,31,66),10);
        draw_label(mem,subfont,L"Стоп",stop,white,line|DT_CENTER);
    }
    RECT close={r.right-46,9,r.right-12,43};
    if (hover_action==2) draw_box(mem,close,RGB(94,71,86),10);
    draw_label(mem,symbolfont,L"\uE711",close,muted,line|DT_CENTER);
    if (overlay_dirty && r.bottom>60) {
        draw_box(mem,(RECT){0,54,r.right,r.bottom},base,0);
        draw_box(mem,(RECT){18,126,r.right-18,127},RGB(62,50,64),0);
        const WCHAR *hint=tone==1?(paused?L"Звук на паузе":no_signal?L"Проверьте микрофон":
            voice_command()?L"Голосовая правка":shortcut_action(recording_id)==HOLD_START?L"Отпустите клавишу для отправки":
            has_preview?L"Черновик":!config.enabled?L"Превью выключено":L"Слушаю"):tone==2?(opening_mic?L"Подключение":llm?L"Проверяю текст":local_selected(&config)?L"Распознаю локально":L"Жду ответ сервера"):
            mic_problem?L"После настройки повторите диктовку":tone==3?L"Проверьте запись":L"BloodASR";
        // Preserve the last successful draft, even if a later preview fails.
        BOOL notice=tone==1 && !paused && live_notice && has_preview;
        if (notice) hint=caption;
        COLORREF hint_color=notice || (tone==1 && no_signal)?RGB(255,190,115):muted;
        draw_label(mem,detailfont,hint,(RECT){20,128,r.right-186,159},hint_color,line);
        if (tone<=2) {
            int left=r.right-176;
            const WCHAR *stage[3]={L"Звук",L"ASR",L"LLM"};
            int current=tone==1 || opening_mic?0:llm?2:1;
            for (int j=0;j<3;j++) {
                int x=left+j*54;
                COLORREF ink=j==current?accent:j<current?RGB(120,226,194):RGB(154,141,159);
                draw_box(mem,(RECT){x,141,x+6,147},ink,3);
                draw_label(mem,detailfont,j==2 && !editor.enabled && !llm?L"Текст":stage[j],(RECT){x+10,128,x+54,159},ink,line);
            }
        }
        RECT body={20,56,r.right-20,122};
        const WCHAR *display=tone==1 && no_signal && !has_preview && !live_notice && !paused?
            L"Звука пока нет. Скажите пару слов или проверьте микрофон в настройках.":words_live;
        if (!smooth_text(mem,font,display,body,white,DT_WORDBREAK|0x80000000u))
            draw_label(mem,font,display,body,white,DT_WORDBREAK|DT_END_ELLIPSIS);
        overlay_dirty=FALSE;
    }
    RestoreDC(mem,saved);
    RECT p=ps.rcPaint;
    BitBlt(dc,p.left,p.top,p.right-p.left,p.bottom-p.top,mem,p.left,p.top,SRCCOPY);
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
    if (tone==1) {
        if (audio_level()>1) audio_seen=GetTickCount64();
        BOOL silent=!is_paused() && GetTickCount64()-audio_seen>2300;
        if (no_signal!=silent) { no_signal=silent; overlay_dirty=TRUE; InvalidateRect(window,NULL,FALSE); }
        home_level();
    }
    RECT header={0,0,px(530,panel_dpi),px(54,panel_dpi)};
    InvalidateRect(window,&header,FALSE);
}

static LRESULT CALLBACK wndproc(HWND h, UINT msg, WPARAM w, LPARAM l) {
    if (taskbar_restart && msg == taskbar_restart) {
        Shell_NotifyIcon(NIM_ADD, &icon);
        return 0;
    }
    switch (msg) {
    case WM_MEASUREITEM: if (menu_measure(l)) return TRUE; break;
    case WM_DRAWITEM: if (menu_item(l)) return TRUE; break;
    case TRAY_EVENT:
        if (modal) return 0;
        if (l == WM_RBUTTONUP) menu();
        if (l == WM_LBUTTONUP) send_command(OPEN_HOME);
        return 0;
    case WM_TIMER:
        if (w==96) { local_release(FALSE); return 0; }
        if (w==93) {
            standby_tick(!phase && !settings_dialog && !modal);
            if (extras.learn) learn_tick();
            return 0;
        }
        if (w == HIDE && tone>2) { KillTimer(h,HIDE); ShowWindow(h,SW_HIDE); update_tooltip(); }
        if (w == 43) tick_overlay();
        return 0;
    case WM_CLOSE: PostQuitMessage(0); return 0;
    case WM_DISPLAYCHANGE: if (IsWindowVisible(h)) position_panel(h); return 0;
    case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
    case WM_ERASEBKGND: return 1;
    case WM_LBUTTONDOWN:
        if (!panel_hit(h,l)) {
            RECT r;
            GetWindowRect(h,&r);
            GetCursorPos(&grip);
            grip.x-=r.left; grip.y-=r.top;
            dragging=TRUE; SetCapture(h);
        }
        return 0;
    case WM_CAPTURECHANGED: dragging=FALSE; return 0;
    case WM_MOUSEMOVE: {
        if (dragging && (w&MK_LBUTTON)) {
            POINT p; GetCursorPos(&p);
            SetWindowPos(h,NULL,p.x-grip.x,p.y-grip.y,0,0,SWP_NOSIZE|SWP_NOZORDER|SWP_NOACTIVATE);
            return 0;
        }
        int hit=panel_hit(h,l);
        if (hit!=hover_action) {
            hover_action=hit;
            TRACKMOUSEEVENT track={sizeof track,TME_LEAVE,h,0};
            TrackMouseEvent(&track);
            InvalidateRect(h,NULL,FALSE);
        }
        SetCursor(LoadCursor(NULL,hit?IDC_HAND:IDC_ARROW));
        return 0;
    }
    case WM_MOUSELEAVE: hover_action=0; InvalidateRect(h,NULL,FALSE); return 0;
    case WM_LBUTTONUP:
        if (dragging) {
            RECT r; GetWindowRect(h,&r);
            dragging=FALSE; ReleaseCapture();
            position.x=r.left; position.y=r.top; position.placed=1;
            remember_panel(); position_panel(h);
            return 0;
        }
        if (panel_hit(h,l)==3) send_command(PAUSE_INPUT);
        else if (panel_hit(h,l)==4) {
            position.compact=!position.compact;
            remember_panel(); position_panel(h);
            InvalidateRect(h,NULL,FALSE);
        }
        else if (mic_problem && (panel_hit(h,l)==6 || panel_hit(h,l)==7)) {
            int hit=panel_hit(h,l);
            KillTimer(h,HIDE);
            ShowWindow(h,SW_HIDE);
            if (hit==6) open_mic_settings(NULL,TRUE);
            else send_command(5);
        }
        else if (panel_hit(h,l)==5) send_command(RETRY_AUDIO);
        else if (panel_hit(h,l)==1) send_command(1);
        else if (panel_hit(h,l)==2) {
            if (tone<=2 && phase) send_command(3);
            else { ShowWindow(h,SW_HIDE); KillTimer(h,HIDE); }
        }
        return 0;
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
    if (behind) return;
    int n=0;
    WCHAR *msg=wide(text,len,&n);
    if (!msg) return;
    if (mode==6) { keep_tail(msg); has_preview=TRUE; free(msg); return; }
    live_notice=mode==7;
    BOOL delivered=recorded_text;
    static BOOL sounded;
    if (mode==1 && !sounded) { sounded=TRUE; play_cue(CUE_START); }
    else if (mode==3) { sounded=FALSE; play_cue(CUE_ERROR); }
    else if (sounded && (mode==2 || mode==4)) { sounded=FALSE; play_cue(CUE_STOP); }
    mic_problem=mode==3 && opening_mic;
    if (mic_problem) {
        WCHAR reason[256];
        microphone_failure(reason,COUNT(reason));
        free(msg);
        msg=_wcsdup(reason);
        if (!msg) return;
    }
    opening_mic=mode==8;
    if (mode==8) {
        recorded_text=has_preview=FALSE;
        no_signal=FALSE;
        wcscpy(caption,L"Запись");
        wcscpy(words_live,L"Включаю микрофон…");
        mode=2;
    } else if (mode==1) {
        audio_seen=GetTickCount64();
        no_signal=FALSE;
        has_preview=FALSE;
        recorded_text=FALSE;
        ZeroMemory(levels,sizeof levels);
        swprintf(caption,COUNT(caption),voice_command()?L"Скажите, как изменить выделение":L"Запись   ·   %.95ls",recording_key(recording_id));
        wcscpy(words_live,config.enabled?L"Говорите…":L"Превью выключено. Текст появится после записи.");
    } else if (mode==5) {
        note_draft();
        keep_tail(msg);
        has_preview=TRUE;
        swprintf(caption,COUNT(caption),L"Черновик   ·   %.95ls",recording_key(recording_id));
        mode=1;
    } else if (mode==7) {
        swprintf(caption,COUNT(caption),L"%.180ls",msg);
        if (!has_preview) keep_tail(msg);
        mode=1;
    } else {
        swprintf(caption,COUNT(caption),L"%.230ls",msg);
        if (mode==2 && !has_preview) wcscpy(words_live,L"Распознаю вашу речь…");
        if (mode>=3 && !recorded_text) {
            keep_tail(msg);
            wcscpy(caption,mode==3?L"BloodASR    ·    Внимание":L"BloodASR");
        }
        if (mode>=3) recorded_text=FALSE;
    }
    // A warning after delivery may have private text in the body.
    BOOL mask_body=mode==3 && (config.options&QUIET_MODE) && delivered;
    free(msg);
    int previous_tone=tone;
    tone=mode;
    KillTimer(window,HIDE);
    BOOL error=mode==3;
    BOOL quiet=!!(config.options&QUIET_MODE);
    if (previous_tone!=tone || tone!=1) {
        icon.hIcon=tone==1 && live ? live:tone==2 && processing?processing:standby;
        swprintf(icon.szTip,COUNT(icon.szTip),L"%.120ls",tone==1?L"Идёт запись":tone==2?caption:shortcut_label);
        Shell_NotifyIcon(NIM_MODIFY,&icon);
    }
    home_activity(mode,caption,mode==3 && delivered?caption:words_live);
    if (quiet && !error) {
        KillTimer(window,43);
        ShowWindow(window,SW_HIDE);
        return;
    }
    // Never present private transcript content over other windows in quiet mode.
    if (mask_body) wcscpy(words_live,L"Откройте BloodASR для проверки настроек.");
    if (!IsWindowVisible(window) || opening_mic || (position.compact && (previous_tone<=2)!=(tone<=2)))
        position_panel(window);
    overlay_dirty=TRUE;
    InvalidateRect(window,NULL,FALSE);
    UpdateWindow(window);
    if (mode<=2) {
        if (previous_tone!=mode) SetTimer(window,43,90,NULL);
    } else {
        KillTimer(window,43);
        SetTimer(window,HIDE,mic_problem?15000:error?7000:2300,NULL);
    }
}

int ow_settings(void) {
    modal = TRUE;
    standby_close();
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
    window = CreateWindowEx(WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_LAYERED,
        wc.lpszClassName, TITLE, WS_POPUP, 0, 0, 1, 1, NULL, NULL, wc.hInstance, NULL);
    if (!window) {
        startup_error(L"Не удалось создать окно приложения.", "create-window", GetLastError());
        return 0;
    }
    SetLayeredWindowAttributes(window,0,255,LWA_ALPHA);
    DWORD pos_bytes=sizeof position;
    if (RegGetValue(HKEY_CURRENT_USER,prefs,L"PanelV2",RRF_RT_REG_BINARY,NULL,&position,&pos_bytes)!=ERROR_SUCCESS ||
        pos_bytes!=sizeof position) ZeroMemory(&position,sizeof position);
    preferences_init();
    extras_init();
    recovery_init();
    load_microphone();
    init_shortcut(window);
    font=make_font(18,FW_NORMAL);
    subfont=make_font(16,FW_SEMIBOLD);
    detailfont=make_font(13,FW_NORMAL);
    symbolfont=CreateFont(-16,0,0,0,FW_NORMAL,FALSE,FALSE,FALSE,DEFAULT_CHARSET,0,0,CLEARTYPE_QUALITY,0,L"Segoe MDL2 Assets");
    history_init();
    startup_status("loading-settings", 0);
    BOOL configured = load_settings();
    SetTimer(window,96,15000,NULL);
    update_auto(window);
    if (extras.preroll || extras.learn) SetTimer(window,93,100,NULL);
    icon.cbSize = sizeof icon;
    icon.hWnd = window;
    icon.uID = 1;
    icon.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    icon.uCallbackMessage = TRAY_EVENT;
    standby = LoadImage(wc.hInstance, MAKEINTRESOURCE(IDI_BLOODASR), IMAGE_ICON,
                        GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_DEFAULTCOLOR);
    if (!standby) standby = app_icon;
    live = LoadImage(wc.hInstance,MAKEINTRESOURCE(IDI_MIC),IMAGE_ICON,GetSystemMetrics(SM_CXSMICON),GetSystemMetrics(SM_CYSMICON),LR_DEFAULTCOLOR);
    processing=LoadImage(wc.hInstance,MAKEINTRESOURCE(IDI_SPEECH),IMAGE_ICON,GetSystemMetrics(SM_CXSMICON),GetSystemMetrics(SM_CYSMICON),LR_DEFAULTCOLOR);
    icon.hIcon = standby;
    swprintf(icon.szTip, COUNT(icon.szTip), L"BloodASR   ·   %.96ls",shortcut_label);
    startup_status("adding-tray-icon", 0);
    if (!Shell_NotifyIcon(NIM_ADD, &icon)) {
        startup_error(L"Не удалось добавить значок в трей.", "tray-error", GetLastError());
        return 0;
    }
    if (!background || !configured) {
        startup_status("opening-home",0);
        if (!show_home()) {
            startup_error(L"Не удалось открыть историю.", "home-error",GetLastError());
            return 0;
        }
        startup_status("home-visible",0);
    } else {
        startup_status("background", 0);
    }
    return 1;
}

int ow_next(int next_phase) {
    behind=FALSE;
    if (!file_active() && has_pending() && !final_busy()) {
        behind=next_phase==1;
        return 14;
    }
    if (next_phase!=1) reset_command();
    if (has_pending()) SetTimer(window,POLL,40,NULL);
    if (phase != next_phase) {
        if (!phase) {
            if (!file_active()) RegisterHotKey(window, 2, MOD_NOREPEAT, VK_ESCAPE);
            SetTimer(window, POLL, 40, NULL);
        } else if (!next_phase) {
            UnregisterHotKey(window, 2);
            if (!has_pending()) KillTimer(window, POLL);
        }
        phase = next_phase;
    }
    static BOOL holding;
    static DWORD last_toggle;
    if (phase!=1) holding=FALSE;
    MSG msg;
    while (GetMessage(&msg, NULL, 0, 0) > 0) {
        if (settings_dialog && msg.hwnd == settings_dialog && msg.message == WM_TIMER &&
            msg.wParam == 15 && response_ready(2)) return 12;
        if (settings_dialog && IsDialogMessage(settings_dialog, &msg)) continue;
        if (file_message(&msg) || home_message(&msg)) continue;
        if (msg.hwnd == window) {
            int key_action=msg.message==WM_HOTKEY?shortcut_action(msg.wParam):0;
            if (key_action==PASTE_LAST && !phase && !settings_dialog) {
                select_target();
                return PASTE_LAST;
            }
            if (key_action==1 || key_action==HOLD_START || key_action==EDIT_SELECTION ||
                (msg.message == ACTION && msg.wParam == 1)) {
                if (key_action==HOLD_START && phase==1) continue;
                // Windows may deliver repeated WM_HOTKEY events for an injected
                // key despite MOD_NOREPEAT. The chord matcher already tracks edges.
                if (key_action==1 && msg.lParam) {
                    DWORD prior=last_toggle;
                    last_toggle=msg.time;
                    if (prior && (DWORD)(msg.time-prior)<220) continue;
                }
                holding=key_action==HOLD_START;
                if (!phase) trace_stage("start",msg.message==WM_HOTKEY?1:2);
                if (!phase && (settings_dialog || !*config.url || local_missing())) {
                    trace_stage("settings.required",settings_dialog?1:2);
                    ow_settings();
                    if (settings_dialog && !local_missing()) SetDlgItemText(settings_dialog,410,L"Сохраните настройки или закройте окно перед диктовкой.");
                    continue;
                }
                if (phase!=1 && queue_full()) {
                    const char full[]="Очередь заполнена. Повторите отправку или очистите её в трее.";
                    ow_status(3,full,sizeof full-1);
                    continue;
                }
                if (!phase && final_busy() && file_active()) {
                    const char wait[] = "Завершается предыдущий запрос. Повторите через несколько секунд";
                    ow_status(3, wait, sizeof wait - 1);
                    continue;
                }
                if (file_active()) continue;
                if (phase!=1) {
                    recording_id=key_action?msg.wParam:0;
                    reset_command();
                    if (key_action==EDIT_SELECTION)
                        trace_stage("edit.ready",phase?2:editor.enabled?1:0);
                    if (key_action==EDIT_SELECTION && (phase || !editor.enabled || !prepare_command())) {
                        trace_stage("edit.unavailable",1);
                        const char help[]="Нужны включённая LLM и выделение до 6000 символов в совместимом редакторе.";
                        ow_status(3,help,sizeof help-1);
                        continue;
                    }
                } else if (!voice_command()) select_target();
                return 1;
            }
            if (msg.message == WM_HOTKEY && msg.wParam == 2) return 3;
            if (msg.message == ACTION) {
                if (msg.wParam==HOLD_STOP) {
                    if (holding && phase==1) { holding=FALSE; select_target(); return 1; }
                    continue;
                }
                if (msg.wParam==UPDATES || msg.wParam==IMPORT_URL || msg.wParam==UPDATE_READY) {
                    if (phase || settings_dialog || final_busy() || has_pending() || file_active()) {
                        if (msg.wParam==UPDATE_READY) SetTimer(window,95,1200,NULL);
                        continue;
                    }
                    modal=TRUE; standby_close();
                    HWND owner=FindWindow(L"BloodASRHome",NULL);
                    int next=network_action(IsWindowVisible(owner)?owner:NULL,(int)msg.wParam);
                    modal=FALSE;
                    if (next==8) return 0;
                    if (next==9) return 9;
                    continue;
                }
                if (msg.wParam==MEETING) {
                    if (phase || settings_dialog || final_busy() || has_pending()) continue;
                    modal=TRUE; standby_close();
                    HWND owner=FindWindow(L"BloodASRHome",NULL);
                    BOOL transcribe=meeting_record(IsWindowVisible(owner)?owner:NULL);
                    modal=FALSE;
                    if (transcribe) return 9;
                    continue;
                }
                if (msg.wParam==RESTORE_CLIP || msg.wParam==CLEAR_RECOVERED) {
                    if (phase || settings_dialog || has_pending()) continue;
                    BOOL remove=msg.wParam==CLEAR_RECOVERED;
                    if (MessageBox(NULL,remove?L"Удалить все аварийные копии звука со всех профилей?":
                        L"Отправить сохранённые записи текущего профиля на прежний сервер? Результаты попадут в историю и буфер обмена.",
                        TITLE,MB_YESNO|MB_DEFBUTTON2|MB_ICONQUESTION)!=IDYES) continue;
                    if (!recovery_files(remove)) MessageBox(NULL,L"Нет новых записей для текущего профиля. Проверьте адреса и настройки серверов.",TITLE,MB_OK);
                    home_update();
                    if (has_pending()) return 14;
                    continue;
                }
                if (msg.wParam==EXPAND) {
                    if (phase || settings_dialog) continue;
                    modal=TRUE; standby_close();
                    HWND owner=FindWindow(L"BloodASRHome",NULL);
                    extras_show(IsWindowVisible(owner)?owner:NULL);
                    modal=FALSE;
                    if (extras.preroll || extras.learn) SetTimer(window,93,100,NULL);
                    else KillTimer(window,93);
                    home_update();
                    continue;
                }
                if (msg.wParam == 8) {
                    if ((failed_count() || phase || has_pending()) &&
                        MessageBox(NULL,L"При выходе текущая задача и неотправленный звук будут потеряны. Выйти?",TITLE,MB_YESNO|MB_DEFBUTTON2|MB_ICONWARNING)!=IDYES) continue;
                    return 0;
                }
                if (msg.wParam==PAUSE_INPUT) {
                    if (phase==1) {
                        pause_capture();
                        overlay_dirty=TRUE; audio_seen=GetTickCount64(); no_signal=FALSE;
                        if (is_paused()) ZeroMemory(levels,sizeof levels);
                        wcscpy(icon.szTip,is_paused()?L"BloodASR · Пауза":L"BloodASR · Идёт запись");
                        Shell_NotifyIcon(NIM_MODIFY,&icon);
                        home_activity(1,is_paused()?L"Пауза":caption,words_live);
                        InvalidateRect(window,NULL,FALSE);
                    }
                    continue;
                }
                if (msg.wParam==RETRY_AUDIO && !phase && !settings_dialog && !final_busy() && retry_failed()) return 14;
                if (msg.wParam==DISCARD_AUDIO) {
                    if (!phase && MessageBox(NULL,L"Удалить все неотправленные записи из памяти?",TITLE,MB_YESNO|MB_DEFBUTTON2)==IDYES) {
                        discard_failed();
                        home_update();
                    }
                    continue;
                }
                if (msg.wParam == OPEN_HOME) {
                    if (settings_dialog) ow_settings(); else show_home();
                    continue;
                }
                if (msg.wParam == 9) {
                    if (phase) continue;
                    if (settings_dialog || !*config.url || local_missing()) { ow_settings(); continue; }
                    if (final_busy()) {
                        MessageBox(NULL, L"Ещё завершается прошлый запрос. Повторите позже.", TITLE, MB_ICONINFORMATION);
                        continue;
                    }
                }
                return (int)msg.wParam;
            }
            if (msg.message==WM_TIMER && msg.wParam==95 && !phase && !settings_dialog && !final_busy() &&
                !has_pending() && !failed_count() && update_finished()) {
                KillTimer(window,95); send_command(UPDATE_READY); continue;
            }
            if (msg.message == WM_TIMER && msg.wParam == POLL) {
                if (!file_active() && has_pending() && !final_busy()) {
                    behind=phase==1;
                    return 14;
                }
                if (phase==1 && queue_full()) return 1;
                if (phase==1 && voice_command() && audio_ms()>=55000) return 1;
                if (holding && phase==1 && !hold_pressed()) {
                    holding=FALSE;
                    select_target();
                    return 1;
                }
                if (response_ready(1)) { behind=phase==1; return 7; }
                if (response_ready(0)) return 6;
                if (phase == 3 && file_ready()) return 10;
                if (phase==2 && prefetch_ready()) return 15;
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
    BOOL validated=copy!=0 || can_replace_selection();
    int result=copy_text(value,n);
    if (copy!=1) {
        DWORD sequence=GetClipboardSequenceNumber();
        if (!behind) { keep_tail(value); recorded_text=TRUE; }
        if (validated && result && (copy==2 || (config.options&INSERT_TEXT)) && same_target()) {
            // Wait briefly for the stop shortcut to be released. Never paste over
            // an unrelated clipboard item or into a newly focused window.
            for (int i=0;i<25 && modifiers_held();i++) Sleep(10);
            if (!modifiers_held() && same_target() && sequence==GetClipboardSequenceNumber() &&
                GetClipboardOwner()==window) {
                int native=paste_native(result_focus(),value);
                if (native>0) result=1;
                else if (!native) {
                    WORD order[]={VK_CONTROL,VK_SHIFT,'V'};
                    BOOL terminal=is_terminal(result_window());
                    if (!terminal) order[1]='V';
                    UINT k=terminal?3:2;
                    INPUT keys[6]={0};
                    for (UINT i=0;i<k;i++) {
                        keys[i].type=INPUT_KEYBOARD;
                        keys[i].ki.wVk=order[i];
                        keys[i].ki.dwExtraInfo=OWN_PASTE_INPUT;
                        keys[2*k-1-i]=keys[i];
                        keys[2*k-1-i].ki.dwFlags=KEYEVENTF_KEYUP;
                    }
                    if (SendInput(2*k,keys,sizeof(INPUT))==2*k) result=1;
                }
            }
        }
        if (copy==2) { free(value); return result; }
        trace_stage("delivery",(DWORD)result);
        trace_stage("asr.ms",last_asr);
        trace_stage("llm.ms",last_llm);
        history_notice(history_record(value,raw_text,(Metrics){result_duration(),first_draft(),last_asr,last_llm,(DWORD)result,0}));
    }
    free(value);
    return result;
}

void ow_close(void) {
    reset_learning(); standby_close();
    shutdown_queue();
    release_raw();
    ow_abort();
    if (settings_dialog) DestroyWindow(settings_dialog);
    Shell_NotifyIcon(NIM_DELETE, &icon);
    stop_cues();
    if (processing) DestroyIcon(processing);
    if (live) DestroyIcon(live);
    if (standby && standby != app_icon) DestroyIcon(standby);
    UnregisterHotKey(window, 2);
    release_shortcut();
    home_close();
    DeleteObject(subfont); DeleteObject(detailfont); DeleteObject(symbolfont);
    DestroyWindow(window);
    discard_surface();
    DeleteObject(font);
    paint_shutdown();
    CloseHandle(singleton);
    SecureZeroMemory(&config, sizeof config);
    SecureZeroMemory(&editor, sizeof editor);
}
