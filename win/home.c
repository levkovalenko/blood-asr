#include "platform.h"
#include "resource_ids.h"
#include <commctrl.h>
#include <stdio.h>
#include <windowsx.h>

#define INK RGB(41,17,28)
#define SUB RGB(106,101,117)
#define RULE RGB(231,228,234)
#define PAPER RGB(255,255,255)
#define TINT RGB(251,247,247)
#define RED RGB(179,8,39)
#define ROSE RGB(255,235,240)
#define ONE (DT_SINGLELINE|DT_VCENTER|DT_END_ELLIPSIS)
#define CENTER (ONE|DT_CENTER)
enum { RECORD=610, FILE_BUTTON, SETTINGS, FILTER, RESULTS, CLEAR, HOTKEY_BUTTON };
static HWND home, list, filter, viewer;
static HFONT small, normal, bold, large, number, glyph;
static HICON mark;
static int activity, selected[HISTORY_LIMIT];
static BOOL save_error;
static ULONGLONG copied_id;
static WCHAR headline[200], snippet[500];
static ULONGLONG viewer_id;

HFONT make_font(int height, int weight) {
    return CreateFont(-height,0,0,0,weight,FALSE,FALSE,FALSE,DEFAULT_CHARSET,0,0,ANTIALIASED_QUALITY,0,L"Segoe UI");
}

static void fonts(void) {
    if (normal) return;
    glyph=CreateFont(-17,0,0,0,FW_NORMAL,FALSE,FALSE,FALSE,DEFAULT_CHARSET,0,0,CLEARTYPE_QUALITY,0,L"Segoe MDL2 Assets");
    small=make_font(13,FW_NORMAL);
    normal=make_font(16,FW_NORMAL);
    bold=make_font(15,FW_SEMIBOLD);
    large=make_font(29,FW_BOLD);
    number=make_font(24,FW_SEMIBOLD);
}

void draw_box(HDC dc, RECT r, COLORREF color, int radius) {
    HGDIOBJ b=SelectObject(dc,GetStockObject(DC_BRUSH));
    HGDIOBJ p=SelectObject(dc,GetStockObject(NULL_PEN));
    SetDCBrushColor(dc,color);
    if (radius) RoundRect(dc,r.left,r.top,r.right+1,r.bottom+1,radius*2,radius*2);
    else FillRect(dc,&r,(HBRUSH)GetStockObject(DC_BRUSH));
    SelectObject(dc,b);
    SelectObject(dc,p);
}

void draw_label(HDC dc, HFONT font, const WCHAR *label, RECT r, COLORREF color, UINT flags) {
    HGDIOBJ prev=SelectObject(dc,font);
    SetBkMode(dc,TRANSPARENT);
    SetTextColor(dc,color);
    DrawText(dc,label,-1,&r,DT_NOPREFIX|flags);
    SelectObject(dc,prev);
}

static void box(HDC dc,int x,int y,int w,int h,COLORREF color,int rad) {
    draw_box(dc,(RECT){x,y,x+w,y+h},color,rad);
}
static void label(HDC dc,HFONT font,const WCHAR *s,int x,int y,int w,int h,COLORREF c,UINT flags) {
    draw_label(dc,font,s,(RECT){x,y,x+w,y+h},c,flags);
}

static void art(HDC dc,int id,int x,int y,int size) {
    HICON icon=LoadImage(GetModuleHandle(NULL),MAKEINTRESOURCE(id),IMAGE_ICON,size,size,LR_DEFAULTCOLOR);
    if (icon) { DrawIconEx(dc,x,y,icon,size,size,0,NULL,DI_NORMAL); DestroyIcon(icon); }
}

void style_button(DRAWITEMSTRUCT *item, BOOL primary) {
    fonts();
    BOOL pressed=item->itemState&ODS_SELECTED, disabled=item->itemState&ODS_DISABLED;
    WCHAR text[110];
    GetWindowText(item->hwndItem,text,COUNT(text));
    RECT r=item->rcItem;
    HDC dc=item->hDC;
    draw_box(dc,r,PAPER,0);
    BOOL link=item->CtlID==CLEAR || item->CtlID==HOTKEY_BUTTON;
    COLORREF bg=disabled ? TINT : primary ? (pressed?RGB(144,20,50):RED) : pressed ? ROSE : link ? PAPER : TINT;
    draw_box(dc,r,primary ? bg : link ? PAPER : RULE,10);
    InflateRect(&r,-1,-1);
    draw_box(dc,r,bg,9);
    COLORREF c=disabled?SUB:primary?PAPER:link?RED:INK;
    int pic=item->CtlID==RECORD && !activity?IDI_MIC:item->CtlID==FILE_BUTTON?IDI_FOLDER:
            item->CtlID==SETTINGS?IDI_PREFERENCES:0;
    const WCHAR *symbol=item->CtlID==RECORD && activity?L"\uE71A":
        item->CtlID==HOTKEY_BUTTON ? L"\uE765" : NULL;
    if (symbol || pic) {
        SIZE size;
        HGDIOBJ prev=SelectObject(dc,bold);
        GetTextExtentPoint32(dc,text,(int)wcslen(text),&size);
        SelectObject(dc,prev);
        int x=max(4,(r.right-size.cx-(pic?34:24))/2);
        if (pic) art(dc,pic,x,(r.bottom+r.top-28)/2,28);
        else label(dc,glyph,symbol,x,r.top,20,r.bottom-r.top,c,CENTER);
        r.left+=pic?34:24;
    }
    draw_label(dc, item->CtlID==CLEAR?small:bold,text,r,c,CENTER);
    if (item->itemState&ODS_FOCUS) { InflateRect(&r,-4,-4); DrawFocusRect(dc,&r); }
}

void style_dialog(HWND dlg) {
    fonts();
    set_dialog_icons(dlg);
    for (int id=601;id<=602;id++) SendDlgItemMessage(dlg,id,WM_SETFONT,(WPARAM)bold,FALSE);
}

static void format_time(WCHAR *s, DWORD sec) {
    if (sec>=3600) swprintf(s,40,L"%lu:%02lu:%02lu",sec/3600,sec/60%60,sec%60);
    else swprintf(s,40,L"%02lu:%02lu",sec/60,sec%60);
}

static int day_number(SYSTEMTIME t) {
    FILETIME ft={0};
    t.wHour=t.wMinute=t.wSecond=t.wMilliseconds=0;
    SystemTimeToFileTime(&t,&ft);
    return (int)((((ULONGLONG)ft.dwHighDateTime<<32)|ft.dwLowDateTime)/864000000000ULL);
}

static void stats(HDC dc,int w) {
    unsigned total=0, secs=0, mic_words=0, mic_secs=0, week[7]={0}, peak=1;
    SYSTEMTIME now;
    GetLocalTime(&now);
    int today=day_number(now);
    for (int i=0;i<entry_count;i++) {
        Entry *e=&entries[i];
        total+=e->words; secs+=e->seconds;
        if (!e->file) { mic_words+=e->words; mic_secs+=e->seconds; }
        int day=today-day_number(e->time);
        if (day>=0 && day<7) { week[6-day]+=e->words; peak=max(peak,week[6-day]); }
    }
    WCHAR val[4][40]={0};
    swprintf(val[0],40,L"%d",entry_count);
    swprintf(val[1],40,L"%u",total);
    format_time(val[2],secs);
    if (mic_secs) swprintf(val[3],40,L"%.0f",60.0*mic_words/mic_secs);
    else wcscpy(val[3],L"—");
    const WCHAR *names[]={L"Записей",L"Слов",L"Длина аудио",L"Слов в минуту"};
    int step=(w-60)/5;
    for (int i=0;i<4;i++) {
        int x=30+i*step;
        label(dc,small,names[i],x+14,158,step-16,21,SUB,ONE);
        label(dc,number,val[i],x+14,180,step-15,34,INK,ONE);
        box(dc,x+step,166,1,40,RULE,0);
    }
    int x=30+step*4;
    label(dc,small,L"Слова за 7 дней",x+17,158,step-19,21,SUB,ONE);
    int bar=(step-32)/7;
    for (int i=0;i<7;i++) {
        int h=week[i] ? 4+(int)(24.0*week[i]/peak) : 3;
        box(dc,x+18+bar*i,208-h,bar-4,h,week[i]?RED:RGB(218,211,221),3);
    }
}

static void paint(HWND h,HDC dc) {
    RECT r; GetClientRect(h,&r);
    int w=r.right;
    draw_box(dc,r,PAPER,0);
    DrawIconEx(dc,30,17,mark,38,38,0,NULL,DI_NORMAL);
    label(dc,number,TITLE,78,15,160,40,INK,ONE);
    box(dc,30,70,w-60,1,RULE,0);
    label(dc,large,L"Расшифровки",30,86,285,45,INK,ONE);
    box(dc,30,144,w-60,85,activity?ROSE:TINT,15);
    if (!activity) stats(dc,w);
    else {
        label(dc,bold,headline,49,152,w-98,26,RED,ONE);
        label(dc,normal,snippet,49,178,w-98,39,INK,DT_WORDBREAK|DT_END_ELLIPSIS);
    }
    art(dc,IDI_HISTORY,29,249,28);
    label(dc,bold,L"История",63,246,86,35,INK,ONE);
    box(dc,150,246,w-330,36,RULE,9);
    box(dc,151,247,w-332,34,TINT,8);
    label(dc,glyph,L"\uE721",162,245,20,36,SUB,CENTER);
    box(dc,30,295,w-60,1,RULE,0);
    if (SendMessage(list,LB_GETCOUNT,0,0)==0) {
        int y=296+(r.bottom-345)/2;
        art(dc,IDI_SPEECH,w/2-36,y-84,72);
        BOOL searching=GetWindowTextLength(filter)>0;
        BOOL off=(config.options & NO_HISTORY)!=0;
        label(dc,number,searching?L"Ничего не найдено":off?L"История отключена":L"Здесь появятся ваши записи",20,y-12,w-40,34,INK,CENTER);
        WCHAR tip[220];
        if (searching) wcscpy(tip,L"Попробуйте другой запрос");
        else if (off) wcscpy(tip,L"Сохранение можно включить в настройках");
        else if (!*config.url) wcscpy(tip,L"Подключите сервер распознавания в настройках");
        else swprintf(tip,COUNT(tip),L"Нажмите %ls в любом текстовом поле или откройте файл",shortcut_label);
        label(dc,normal,tip,10,y+24,w-20,30,SUB,CENTER);
    }
    box(dc,30,r.bottom-48,w-60,1,RULE,0);
    BOOL ready=!!*config.url;
    box(dc,31,r.bottom-27,8,8,ready?RGB(24,148,107):RED,4);
    WCHAR info[380];
    if (save_error) wcscpy(info,L"Не удалось сохранить запись в истории");
    else if (!ready) wcscpy(info,L"Укажите сервер ASR в настройках");
    else swprintf(info,COUNT(info),L"%ls   ·   %ls   ·   %ls",
        config.options & QUIET_MODE ? L"Скрытый режим" : config.enabled ? L"Превью включено":L"Превью выключено",
        editor.enabled?L"ASR + LLM":L"ASR",config.model);
    label(dc,small,info,47,r.bottom-46,w-265,46,save_error?RED:SUB,ONE);
    label(dc,small,config.options&NO_HISTORY?L"Сохранение отключено":L"Локально   ·   до 200 записей",w-239,r.bottom-46,209,46,SUB,ONE|DT_RIGHT);
}

static void row(DRAWITEMSTRUCT *d) {
    if (d->itemID>=HISTORY_LIMIT) return;
    RECT r=d->rcItem;
    Entry *e=&entries[selected[d->itemID]];
    HDC dc=d->hDC;
    BOOL chosen=d->itemState&ODS_SELECTED;
    int x=r.left+8,y=r.top,w=r.right-x;
    draw_box(dc,r,chosen?TINT:PAPER,0);
    box(dc,x,y+19,4,40,e->file?RGB(98,92,181):RED,2);
    WCHAR meta[160],elapsed[40];
    format_time(elapsed,e->seconds);
    SYSTEMTIME t=e->time;
    swprintf(meta,COUNT(meta),L"%02u.%02u.%04u    %02u:%02u      /      %ls      /      %ls      /      Слов  %lu",
        t.wDay,t.wMonth,t.wYear,t.wHour,t.wMinute,e->file?L"Файл":L"Диктовка",elapsed,e->words);
    label(dc,small,meta,x+19,y+10,w-153,23,SUB,ONE);
    label(dc,normal,e->snippet,x+19,y+33,w-153,33,INK,ONE);
    art(dc,IDI_COPY,r.right-125,y+27,24);
    label(dc,bold,copied_id==e->id?L"Готово":L"Копировать",r.right-101,y+20,99,38,RED,CENTER);
    box(dc,x,y+77,w,1,RULE,0);
}

static void refresh_list(void) {
    WCHAR q[140];
    GetWindowText(filter,q,COUNT(q));
    SendMessage(list,WM_SETREDRAW,FALSE,0);
    SendMessage(list,LB_RESETCONTENT,0,0);
    int k=0;
    for (int i=0;i<entry_count;i++) {
        if (*q && FindNLSStringEx(LOCALE_NAME_USER_DEFAULT,FIND_FROMSTART|NORM_IGNORECASE,entries[i].snippet,-1,q,-1,NULL,NULL,NULL,0)<0) {
            if (wcslen(entries[i].snippet)<238) continue;
            WCHAR *text=history_text(i);
            BOOL hit=text && FindNLSStringEx(LOCALE_NAME_USER_DEFAULT,FIND_FROMSTART|NORM_IGNORECASE,text,-1,q,-1,NULL,NULL,NULL,0)>=0;
            free(text);
            if (!hit) continue;
        }
        selected[k++]=i;
        SendMessage(list,LB_ADDSTRING,0,(LPARAM)i);
    }
    SendMessage(list,WM_SETREDRAW,TRUE,0);
    ShowWindow(list,k?SW_SHOWNA:SW_HIDE);
    InvalidateRect(list,NULL,TRUE);
    InvalidateRect(home,NULL,FALSE);
}
static BOOL copy_entry(int index) {
    WCHAR *text=history_text(index);
    BOOL ok=text && copy_text(text,(int)wcslen(text));
    free(text);
    if (ok) {
        copied_id=entries[index].id;
        InvalidateRect(list,NULL,FALSE);
        SetTimer(home,8,1400,NULL);
    } else MessageBox(home,L"Не удалось скопировать текст.",TITLE,MB_ICONWARNING);
    return ok;
}

static INT_PTR CALLBACK details(HWND dlg,UINT msg,WPARAM wp,LPARAM lp) {
    if (msg==WM_INITDIALOG) {
        int i=(int)lp;
        viewer_id=entries[i].id;
        style_dialog(dlg);
        WCHAR title[140];
        SYSTEMTIME t=entries[i].time;
        swprintf(title,COUNT(title),L"%ls   ·   %02u.%02u.%04u    %02u:%02u",
            entries[i].file?L"Файл":L"Диктовка",t.wDay,t.wMonth,t.wYear,t.wHour,t.wMinute);
        SetWindowText(dlg,title);
        WCHAR *text=history_text(i);
        SendDlgItemMessage(dlg,702,EM_SETLIMITTEXT,TEXT_LIMIT,0);
        SetDlgItemText(dlg,702,text?text:L"Не удалось открыть запись.");
        free(text);
        return TRUE;
    }
    if (msg==WM_DRAWITEM) { style_button((DRAWITEMSTRUCT *)lp,wp==703); return TRUE; }
    if (msg==WM_CTLCOLORDLG || msg==WM_CTLCOLORSTATIC) {
        SetBkColor((HDC)wp,PAPER);
        return (INT_PTR)GetStockObject(WHITE_BRUSH);
    }
    if (msg==WM_COMMAND && (LOWORD(wp)==703 || LOWORD(wp)==704)) {
        for (int i=0;i<entry_count;i++) if (entries[i].id==viewer_id) {
            if (LOWORD(wp)==703) {
                if (copy_entry(i)) SetDlgItemText(dlg,703,L"Скопировано");
            } else if (MessageBox(dlg,L"Удалить запись из истории? Исходный файл и TXT останутся на диске.",
                                TITLE,MB_YESNO|MB_DEFBUTTON2|MB_ICONQUESTION)==IDYES) {
                if (history_remove(i)) { DestroyWindow(dlg); refresh_list(); }
                else MessageBox(dlg,L"Не удалось удалить запись.",TITLE,MB_ICONERROR);
            }
            break;
        }
        return TRUE;
    }
    if (msg==WM_CLOSE || (msg==WM_COMMAND && LOWORD(wp)==IDCANCEL)) { DestroyWindow(dlg); return TRUE; }
    if (msg==WM_DESTROY) viewer=NULL;
    return FALSE;
}

static void open_entry(int row_index) {
    if (row_index<0 || row_index>=SendMessage(list,LB_GETCOUNT,0,0)) return;
    if (viewer) DestroyWindow(viewer);
    viewer=CreateDialogParam(GetModuleHandle(NULL),MAKEINTRESOURCE(103),home,details,selected[row_index]);
    if (viewer) ShowWindow(viewer,SW_SHOW);
}

static LRESULT CALLBACK list_input(HWND h,UINT msg,WPARAM wp,LPARAM lp,UINT_PTR id,DWORD_PTR data) {
    (void)id; (void)data;
    if (msg==WM_LBUTTONUP) {
        DWORD item=(DWORD)SendMessage(h,LB_ITEMFROMPOINT,0,lp);
        LRESULT r=DefSubclassProc(h,msg,wp,lp);
        if (!HIWORD(item) && LOWORD(item)<SendMessage(h,LB_GETCOUNT,0,0)) {
            RECT bounds; GetClientRect(h,&bounds);
            if (GET_X_LPARAM(lp)>bounds.right-124) copy_entry(selected[LOWORD(item)]);
            else open_entry(LOWORD(item));
        }
        return r;
    }
    if (msg==WM_KEYDOWN && (wp==VK_RETURN || (wp=='C' && GetKeyState(VK_CONTROL)<0))) {
        int row_index=(int)SendMessage(h,LB_GETCURSEL,0,0);
        if (row_index>=0) {
            if (wp==VK_RETURN) open_entry(row_index);
            else copy_entry(selected[row_index]);
        }
        return 0;
    }
    return DefSubclassProc(h,msg,wp,lp);
}

static void button(HWND h,int id,const WCHAR *s) {
    HWND b=CreateWindow(L"BUTTON",s,WS_CHILD|WS_VISIBLE|WS_TABSTOP|BS_OWNERDRAW,
                        0,0,1,1,h,(HMENU)(INT_PTR)id,GetModuleHandle(NULL),NULL);
    SendMessage(b,WM_SETFONT,(WPARAM)bold,FALSE);
}
static void layout(HWND h,int w,int height) {
    MoveWindow(GetDlgItem(h,SETTINGS),w-182,15,152,42,TRUE);
    MoveWindow(GetDlgItem(h,HOTKEY_BUTTON),w-426,17,234,36,TRUE);
    MoveWindow(GetDlgItem(h,RECORD),w-195,88,165,42,TRUE);
    MoveWindow(GetDlgItem(h,FILE_BUTTON),w-385,88,178,42,TRUE);
    MoveWindow(GetDlgItem(h,CLEAR),w-168,246,138,36,TRUE);
    MoveWindow(filter,192,253,w-387,23,TRUE);
    MoveWindow(list,30,296,w-60,height-345,TRUE);
}

static LRESULT CALLBACK home_proc(HWND h,UINT msg,WPARAM wp,LPARAM lp) {
    switch (msg) {
    case WM_CREATE:
        fonts();
        mark=LoadImage(GetModuleHandle(NULL),MAKEINTRESOURCE(IDI_BLOODASR),IMAGE_ICON,48,48,LR_DEFAULTCOLOR);
        set_dialog_icons(h);
        button(h,RECORD,L"Диктовать");
        button(h,FILE_BUTTON,L"Открыть файл");
        button(h,SETTINGS,L"Настройки");
        button(h,HOTKEY_BUTTON,shortcut_label);
        button(h,CLEAR,L"Очистить всё");
        filter=CreateWindow(L"EDIT",NULL,WS_CHILD|WS_VISIBLE|WS_TABSTOP|ES_AUTOHSCROLL,
            0,0,1,1,h,(HMENU)FILTER,GetModuleHandle(NULL),NULL);
        SendMessage(filter,WM_SETFONT,(WPARAM)normal,FALSE);
        SendMessage(filter,EM_SETLIMITTEXT,139,0);
        SendMessage(filter,EM_SETCUEBANNER,TRUE,(LPARAM)L"Поиск по тексту");
        list=CreateWindow(L"LISTBOX",NULL,WS_CHILD|WS_TABSTOP|WS_VSCROLL|LBS_OWNERDRAWFIXED|LBS_NOINTEGRALHEIGHT|LBS_NOTIFY,
            0,0,1,1,h,(HMENU)RESULTS,GetModuleHandle(NULL),NULL);
        SendMessage(list,LB_SETITEMHEIGHT,0,78);
        SetWindowSubclass(list,list_input,1,0);
        return 0;
    case WM_GETMINMAXINFO:
        ((MINMAXINFO *)lp)->ptMinTrackSize=(POINT){735,585}; return 0;
    case WM_SIZE:
        if (wp!=SIZE_MINIMIZED) layout(h,LOWORD(lp),HIWORD(lp));
        return 0;
    case WM_COMMAND:
        switch (LOWORD(wp)) {
        case SETTINGS: send_command(5); break;
        case HOTKEY_BUTTON: if (settings_dialog) choose_key(settings_dialog); else choose_key(h); break;
        case RECORD: send_command(activity==2?3:1); break;
        case FILE_BUTTON: send_command(9); break;
        case FILTER: if (HIWORD(wp)==EN_CHANGE) SetTimer(h,7,160,NULL); break;
        case CLEAR:
            if (viewer) DestroyWindow(viewer);
            if (entry_count && MessageBox(h,L"Удалить всю историю и статистику? Сохранённые TXT останутся на диске.",
                TITLE,MB_YESNO|MB_ICONWARNING|MB_DEFBUTTON2)==IDYES) {
                while (entry_count && history_remove(entry_count-1)) {}
                if (entry_count) MessageBox(h,L"Часть записей не удалось удалить.",TITLE,MB_ICONWARNING);
                home_update();
            }
            break;
        case IDCANCEL: ShowWindow(h,SW_HIDE); break;
        }
        return 0;
    case WM_TIMER:
        KillTimer(h,wp);
        if (wp==7) refresh_list();
        if (wp==8) { copied_id=0; InvalidateRect(list,NULL,FALSE); }
        return 0;
    case WM_CTLCOLOREDIT:
        SetBkColor((HDC)wp,TINT); SetTextColor((HDC)wp,INK); SetDCBrushColor((HDC)wp,TINT);
        return (LRESULT)GetStockObject(DC_BRUSH);
    case WM_CTLCOLORLISTBOX: return (LRESULT)GetStockObject(WHITE_BRUSH);
    case WM_MEASUREITEM: ((MEASUREITEMSTRUCT *)lp)->itemHeight=78; return TRUE;
    case WM_DRAWITEM:
        if (wp==RESULTS) row((DRAWITEMSTRUCT *)lp);
        else style_button((DRAWITEMSTRUCT *)lp,wp==RECORD);
        return TRUE;
    case WM_ERASEBKGND:return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc=BeginPaint(h,&ps);
        RECT r; GetClientRect(h,&r);
        HDC buf=CreateCompatibleDC(dc);
        HBITMAP image=CreateCompatibleBitmap(dc,r.right,r.bottom);
        HGDIOBJ old=SelectObject(buf,image);
        paint(h,buf);
        BitBlt(dc,0,0,r.right,r.bottom,buf,0,0,SRCCOPY);
        SelectObject(buf,old); DeleteObject(image); DeleteDC(buf);
        EndPaint(h,&ps);
        return 0;
    }
    case WM_MOUSEWHEEL: if (IsWindowVisible(list)) return SendMessage(list,msg,wp,lp); break;
    case WM_CLOSE: if (viewer) DestroyWindow(viewer); ShowWindow(h,SW_HIDE); return 0;
    case WM_TIMECHANGE: InvalidateRect(h,NULL,FALSE); break;
    }
    return DefWindowProc(h,msg,wp,lp);
}

BOOL home_message(MSG *msg) {
    if (viewer && IsDialogMessage(viewer,msg)) return TRUE;
    if (!home || !IsWindowVisible(home) || !IsChild(home,msg->hwnd)) return FALSE;
    if (msg->hwnd==list && msg->message==WM_KEYDOWN && msg->wParam==VK_RETURN) return FALSE;
    return IsDialogMessage(home,msg);
}

void home_activity(int mode, const WCHAR *title, const WCHAR *body) {
    activity=mode==1 || mode==2?mode:0;
    if (title!=headline) swprintf(headline,COUNT(headline),L"%.190ls",title);
    if (body!=snippet) {
        size_t n=wcslen(body);
        const WCHAR *tail=n>88?body+n-88:body;
        if (IS_LOW_SURROGATE(*tail)) tail++;
        swprintf(snippet,COUNT(snippet),L"%ls%ls",tail!=body?L"…":L"",tail);
    }
    if (!home) return;
    SetWindowText(GetDlgItem(home,RECORD),activity==1?L"Завершить":activity==2?L"Отменить":L"Диктовать");
    EnableWindow(GetDlgItem(home,CLEAR),!activity && entry_count>0);
    int buttons[]={FILE_BUTTON,SETTINGS,HOTKEY_BUTTON};
    for (size_t i=0;i<COUNT(buttons);i++) EnableWindow(GetDlgItem(home,buttons[i]),!activity);
    InvalidateRect(home,NULL,FALSE);
}

void home_update(void) {
    if (!home) return;
    SetWindowText(GetDlgItem(home,HOTKEY_BUTTON),shortcut_label);
    EnableWindow(GetDlgItem(home,CLEAR),!activity && entry_count>0);
    refresh_list();
}
void history_notice(BOOL saved) {
    save_error=!saved;
    if (home && saved) SetWindowText(filter,L"");
    home_update();
}

BOOL show_home(void) {
    if (!home) {
        WNDCLASS wc={0};
        wc.style=CS_HREDRAW|CS_VREDRAW;
        wc.lpfnWndProc=home_proc;
        wc.hInstance=GetModuleHandle(NULL);
        wc.hIcon=LoadIcon(wc.hInstance,MAKEINTRESOURCE(IDI_BLOODASR));
        wc.hCursor=LoadCursor(NULL,IDC_ARROW);
        wc.lpszClassName=L"BloodASRHome";
        if (!RegisterClass(&wc)) return FALSE;
        RECT r; SystemParametersInfo(SPI_GETWORKAREA,0,&r,0);
        int width=min(945,r.right-r.left-20),height=min(735,r.bottom-r.top-15);
        home=CreateWindow(wc.lpszClassName,L"BloodASR   ·   Расшифровки",WS_OVERLAPPEDWINDOW|WS_CLIPCHILDREN,
            (r.left+r.right-width)/2,(r.top+r.bottom-height)/2,width,height,NULL,NULL,wc.hInstance,NULL);
        if (!home) return FALSE;
        home_activity(activity,headline,snippet);
    }
    home_update();
    ShowWindow(home,IsIconic(home)?SW_RESTORE:SW_SHOW);
    SetForegroundWindow(home);
    return TRUE;
}
void home_close(void) {
    if (home) DestroyWindow(home);
    if (mark) DestroyIcon(mark);
    DeleteObject(small); DeleteObject(normal); DeleteObject(bold); DeleteObject(large); DeleteObject(number); DeleteObject(glyph);
}
