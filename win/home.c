#include "platform.h"
#include "local.h"
#include "resource_ids.h"
#include <commctrl.h>
#include <stdio.h>
#include <windowsx.h>

#define INK (dark_theme()?RGB(241,235,240):RGB(41,17,28))
#define SUB (dark_theme()?RGB(190,177,190):RGB(106,101,117))
#define RULE (dark_theme()?RGB(68,57,70):RGB(231,228,234))
#define PAPER (dark_theme()?RGB(25,21,29):RGB(255,255,255))
#define TINT (dark_theme()?RGB(39,34,44):RGB(251,247,247))
#define RED (dark_theme()?RGB(233,55,94):RGB(202,22,58))
#define NIGHT (dark_theme()?RGB(53,32,49):RGB(39,24,35))
#define ROUGE RGB(232,43,76)
#define ROSE (dark_theme()?RGB(78,34,54):RGB(255,235,240))
#define ONE (DT_SINGLELINE|DT_VCENTER|DT_END_ELLIPSIS)
#define CENTER (ONE|DT_CENTER)
enum { RECORD=610, FILE_BUTTON, SETTINGS, FILTER, RESULTS, CLEAR, HOTKEY_BUTTON, PERSONAL, METRICS, MORE, PTT };
static HWND home, list, filter, viewer;
static HBRUSH paper_brush(void) {
    static HBRUSH dark;
    if (!dark) dark=CreateSolidBrush(RGB(25,21,29));
    return dark_theme()?dark:(HBRUSH)GetStockObject(WHITE_BRUSH);
}
INT_PTR theme_dialog(UINT msg,WPARAM wp) {
    if (msg==WM_CTLCOLORDLG || msg==WM_CTLCOLORSTATIC || msg==WM_CTLCOLOREDIT || msg==WM_CTLCOLORLISTBOX) {
        SetBkColor((HDC)wp,PAPER);
        SetTextColor((HDC)wp,INK);
        return (INT_PTR)paper_brush();
    }
    return FALSE;
}
static HFONT small, normal, bold, large, number, glyph, searchfont;
static void resize_fonts(HWND h) {
    UINT d=window_dpi(h);
    SendMessage(list,LB_SETITEMHEIGHT,0,px(78,d));
    HFONT next=make_font(px(16,d),FW_NORMAL);
    SendMessage(filter,WM_SETFONT,(WPARAM)next,TRUE);
    if (searchfont) DeleteObject(searchfont);
    searchfont=next;
}
static HICON mark;
static int activity, selected[HISTORY_LIMIT];
static BOOL save_error,failed;
static HWND hovered;
static DWORD meter_seconds;
static HICON icons[8];
static ULONGLONG copied_id;
static WCHAR headline[200], snippet[500];
static ULONGLONG viewer_id;

HFONT make_font(int height, int weight) {
    return CreateFont(-height,0,0,0,weight,FALSE,FALSE,FALSE,DEFAULT_CHARSET,0,0,CLEARTYPE_QUALITY,0,L"Segoe UI");
}

static void fonts(void) {
    if (normal) return;
    glyph=CreateFont(-17,0,0,0,FW_NORMAL,FALSE,FALSE,FALSE,DEFAULT_CHARSET,0,0,CLEARTYPE_QUALITY,0,L"Segoe MDL2 Assets");
    small=make_font(14,FW_NORMAL);
    normal=make_font(17,FW_NORMAL);
    bold=make_font(15,FW_SEMIBOLD);
    large=make_font(22,FW_SEMIBOLD);
    number=make_font(24,FW_SEMIBOLD);
}

void draw_box(HDC dc, RECT r, COLORREF color, int radius) {
    if (radius && smooth_box(dc,r,color,radius)) return;
    HGDIOBJ b=SelectObject(dc,GetStockObject(DC_BRUSH));
    HGDIOBJ p=SelectObject(dc,GetStockObject(NULL_PEN));
    SetDCBrushColor(dc,color);
    if (radius) RoundRect(dc,r.left,r.top,r.right+1,r.bottom+1,radius*2,radius*2);
    else FillRect(dc,&r,(HBRUSH)GetStockObject(DC_BRUSH));
    SelectObject(dc,b);
    SelectObject(dc,p);
}

void draw_label(HDC dc, HFONT font, const WCHAR *label, RECT r, COLORREF color, UINT flags) {
    if (smooth_text(dc,font,label,r,color,flags)) return;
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
    if (!icons[id]) icons[id]=LoadImage(GetModuleHandle(NULL),MAKEINTRESOURCE(id),IMAGE_ICON,size,size,LR_DEFAULTCOLOR);
    if (icons[id]) DrawIconEx(dc,x,y,icons[id],size,size,0,NULL,DI_NORMAL);
}

static LRESULT CALLBACK hover_button(HWND h,UINT msg,WPARAM wp,LPARAM lp,UINT_PTR id,DWORD_PTR data) {
    (void)id; (void)data;
    // Auto-save can return to this same button within Windows' double-click
    // interval. Owner-drawn buttons otherwise emit BN_DOUBLECLICKED, not a click.
    if (msg==WM_LBUTTONDBLCLK) {
        int control=GetDlgCtrlID(h);
        if (control==HOTKEY_BUTTON || control==PTT || control==405 || control==425) msg=WM_LBUTTONDOWN;
    }
    if (msg==WM_SETCURSOR) { SetCursor(LoadCursor(NULL,IDC_HAND)); return TRUE; }
    if (msg==WM_ERASEBKGND) return TRUE;
    if (msg==WM_MOUSEMOVE && hovered!=h) {
        TRACKMOUSEEVENT track={sizeof track,TME_LEAVE,h,0};
        TrackMouseEvent(&track);
        hovered=h;
        InvalidateRect(h,NULL,FALSE);
    }
    if (msg==WM_MOUSELEAVE || msg==WM_NCDESTROY) {
        if (hovered==h) hovered=NULL;
        if (msg==WM_MOUSELEAVE) InvalidateRect(h,NULL,FALSE);
    }
    return DefSubclassProc(h,msg,wp,lp);
}

void style_button(DRAWITEMSTRUCT *item, BOOL primary) {
    fonts();
    BOOL pressed=item->itemState&ODS_SELECTED, disabled=item->itemState&ODS_DISABLED;
    UINT id=item->CtlID;
    BOOL hot=hovered==item->hwndItem && !disabled;
    WCHAR text[768];
    GetWindowText(item->hwndItem,text,COUNT(text));
    RECT r=item->rcItem;
    HDC dc=CreateCompatibleDC(item->hDC);
    HBITMAP image=CreateCompatibleBitmap(item->hDC,r.right,r.bottom);
    HGDIOBJ old=SelectObject(dc,image);
    UINT dpi=window_dpi(item->hwndItem);
    int saved=logical_canvas(dc,dpi);
    r.right=dip(r.right,dpi); r.bottom=dip(r.bottom,dpi);
    draw_box(dc,r,id==RECORD?NIGHT:PAPER,0);
    BOOL link=id==CLEAR;
    COLORREF bg=disabled ? TINT : primary ? (pressed?RGB(159,12,48):hot?RGB(245,54,94):id==RECORD?ROUGE:RED) :
                pressed ? RGB(250,214,224) : hot ? ROSE : id==406?TINT:PAPER;
    draw_box(dc,r,primary || link ? bg : hot || id==406 ? RED : RULE,11);
    InflateRect(&r,-1,-1);
    draw_box(dc,r,bg,10);
    COLORREF c=disabled?RGB(154,144,153):primary?RGB(255,255,255):link?(hot?RED:SUB):INK;
    int pic=id==FILE_BUTTON?IDI_FOLDER:id==SETTINGS?IDI_PREFERENCES:0;
    const WCHAR *symbol=id==RECORD?(activity==1?L"\uE71A":activity==2?L"\uE711":L"\uE720"):
        id==HOTKEY_BUTTON ? L"\uE765" : NULL;
    if (id==PTT && r.right<218 && wcsstr(text,L"Назначить")) wcscpy(text,L"Push-to-Talk");
    if (r.right>142 && (symbol || pic) && (id!=HOTKEY_BUTTON || r.right>200)) {
        SIZE size;
        HGDIOBJ prev=SelectObject(dc,bold);
        GetTextExtentPoint32(dc,text,(int)wcslen(text),&size);
        SelectObject(dc,prev);
        int x=max(4,(r.right-size.cx-(pic?32:26))/2);
        if (pic) art(dc,pic,x,(r.bottom+r.top-26)/2,26);
        else label(dc,glyph,symbol,x,r.top,20,r.bottom-r.top,c,CENTER);
        r.left+=pic?32:26;
    }
    if (id==406 && wcslen(text)>54) {
        RECT body=r; InflateRect(&body,-12,-8);
        draw_label(dc,bold,text,body,c,DT_CENTER|DT_WORDBREAK|DT_END_ELLIPSIS);
    } else draw_label(dc,id==CLEAR?small:bold,text,r,c,CENTER);
    if ((item->itemState&ODS_FOCUS) && !(item->itemState&ODS_NOFOCUSRECT)) {
        r.left=5; r.top=5; r.right-=4; r.bottom-=4; DrawFocusRect(dc,&r);
    }
    RestoreDC(dc,saved);
    BitBlt(item->hDC,0,0,item->rcItem.right,item->rcItem.bottom,dc,0,0,SRCCOPY);
    SelectObject(dc,old); DeleteObject(image); DeleteDC(dc);
}

// Keep native focus, accessible name, checkbox state and keyboard behaviour.
// A themed Button normally paints its label black even on a dark dialog.
BOOL style_check(HWND dlg, LPARAM lp) {
    NMCUSTOMDRAW *cd=(NMCUSTOMDRAW *)lp;
    if (!cd || cd->hdr.code!=NM_CUSTOMDRAW || cd->dwDrawStage!=CDDS_PREPAINT) return FALSE;
    HWND h=cd->hdr.hwndFrom;
    WCHAR cls[20];
    if (!GetClassName(h,cls,COUNT(cls)) || _wcsicmp(cls,L"Button") ||
        (GetWindowLongPtr(h,GWL_STYLE)&BS_TYPEMASK)!=BS_AUTOCHECKBOX) return FALSE;
    HDC dc=cd->hdc;
    int saved=SaveDC(dc);
    RECT r=cd->rc;
    WCHAR caption[128];
    GetWindowText(h,caption,COUNT(caption));
    UINT dpi=window_dpi(dlg);
    int a=min(px(16,dpi),r.bottom-r.top-2),x=r.left+1,y=(r.top+r.bottom-a)/2;
    BOOL checked=SendMessage(h,BM_GETCHECK,0,0)==BST_CHECKED;
    BOOL enabled=IsWindowEnabled(h);
    draw_box(dc,r,PAPER,0);
    COLORREF border=enabled && (checked || (cd->uItemState&CDIS_HOT))?RED:SUB;
    box(dc,x,y,a,a,border,4);
    if (checked) {
        HPEN pen=CreatePen(PS_SOLID,2,RGB(255,255,255));
        HGDIOBJ old=SelectObject(dc,pen);
        MoveToEx(dc,x+a/5,y+a/2,NULL);
        LineTo(dc,x+2*a/5,y+3*a/4);
        LineTo(dc,x+4*a/5,y+a/4);
        SelectObject(dc,old);
        DeleteObject(pen);
    } else box(dc,x+1,y+1,a-2,a-2,PAPER,3);
    r.left=x+a+px(7,dpi);
    int drawn=logical_canvas(dc,dpi);
    r.left=dip(r.left,dpi); r.right=dip(r.right,dpi); r.bottom=dip(r.bottom,dpi);
    draw_label(dc,small,caption,r,enabled?INK:SUB,ONE);
    RestoreDC(dc,drawn);
    r.left=px(r.left,dpi); r.right=px(r.right,dpi); r.bottom=px(r.bottom,dpi);
    if (GetFocus()==h && !(SendMessage(h,WM_QUERYUISTATE,0,0)&UISF_HIDEFOCUS)) DrawFocusRect(dc,&r);
    RestoreDC(dc,saved);
    SetWindowLongPtr(dlg,DWLP_MSGRESULT,CDRF_SKIPDEFAULT);
    return TRUE;
}

static LRESULT CALLBACK restyle_label(HWND h,UINT msg,WPARAM wp,LPARAM lp,UINT_PTR id,DWORD_PTR data) {
    (void)data; (void)id;
    if (msg==WM_ERASEBKGND) return TRUE;
    if (msg==WM_PAINT || msg==WM_PRINTCLIENT) {
        PAINTSTRUCT ps;
        HDC dc=msg==WM_PAINT?BeginPaint(h,&ps):(HDC)wp;
        RECT rc; GetClientRect(h,&rc);
        WCHAR caption[512]; GetWindowText(h,caption,COUNT(caption));
        draw_box(dc,rc,PAPER,0);
        int control=GetDlgCtrlID(h);
        BOOL title=control==601 || control==602 || control==641 || control==647 || control==632;
        int saved=logical_canvas(dc,window_dpi(h));
        rc.right=dip(rc.right,window_dpi(h)); rc.bottom=dip(rc.bottom,window_dpi(h));
        draw_label(dc,title?bold:small,caption,rc,title?INK:SUB,rc.bottom<30?ONE:DT_WORDBREAK|DT_END_ELLIPSIS);
        RestoreDC(dc,saved);
        if (msg==WM_PAINT) EndPaint(h,&ps);
        return 0;
    }
    return DefSubclassProc(h,msg,wp,lp);
}

void style_dialog(HWND dlg) {
    fonts();
    set_dialog_icons(dlg);
    for (HWND h=GetWindow(dlg,GW_CHILD);h;h=GetWindow(h,GW_HWNDNEXT)) {
        WCHAR cls[20];
        GetClassName(h,cls,COUNT(cls));
        if (!_wcsicmp(cls,L"Static") && !(GetWindowLongPtr(h,GWL_STYLE)&SS_PATHELLIPSIS))
            SetWindowSubclass(h,restyle_label,51,0);
        if (!_wcsicmp(cls,L"Button") && (GetWindowLongPtr(h,GWL_STYLE)&BS_TYPEMASK)==BS_OWNERDRAW)
            SetWindowSubclass(h,hover_button,52,0);
    }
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
        label(dc,small,names[i],x+8,190,step-16,21,SUB,ONE);
        label(dc,number,val[i],x+8,210,step-15,34,INK,ONE);
        box(dc,x+step-8,198,1,40,RULE,0);
    }
    int x=30+step*4;
    label(dc,small,L"Слова за 7 дней",x+8,190,step-19,21,SUB,ONE);
    int bar=(step-32)/7;
    for (int i=0;i<7;i++) {
        int h=week[i] ? 4+(int)(24.0*week[i]/peak) : 3;
        box(dc,x+8+bar*i,238-h,bar-4,h,week[i]?RED:RGB(218,211,221),3);
    }
}

static void banner(HDC dc,int w) {
    box(dc,28,76,w-56,102,NIGHT,19);
    WCHAR state[255],hint[300];
    const WCHAR *title=state,*tip=hint;
    if (activity) {
        if (activity==1) {
            WCHAR time[40]; format_time(time,meter_seconds);
            swprintf(state,COUNT(state),L"%ls    %ls",time,headline);
        } else title=headline;
        tip=snippet;
    } else if (failed) {
        title=L"Проверьте диктовку";
        tip=snippet;
    } else if (config.options&QUIET_MODE) {
        title=L"Панель диктовки скрыта";
        tip=L"Включите панель в настройках диктовки.";
    } else if (!*config.url) {
        title=L"Подключите распознавание";
        tip=L"Выберите сервер или модель на устройстве";
    } else {
        title=local_selected(&config)?(editor.enabled?L"Локально + LLM":L"Локальная диктовка"):L"Готов к диктовке";
        if (primary_assigned()) swprintf(hint,COUNT(hint),L"%ls в любом поле ввода. Ещё раз для остановки.",shortcut_label);
        else if (shortcuts_ready()) tip=L"Используйте назначенные клавиши или кнопку «Диктовать».";
        else tip=L"Нажмите «Назначить» или «Push-to-Talk» для выбора клавиш.";
    }
    COLORREF accent=failed?RGB(255,176,112):RGB(255,91,126);
    int bars[]={4,9,16,10,23,14,7,12,4};
    for (int i=0;i<9;i++) box(dc,51+i*5,127-bars[i],3,2*bars[i],accent,2);
    label(dc,large,title,114,89,w-370,34,RGB(255,255,255),ONE);
    label(dc,bold,tip,114,124,w-370,43,RGB(227,213,225),DT_WORDBREAK|DT_END_ELLIPSIS);
}

static void paint(HWND h,HDC dc) {
    RECT r; GetClientRect(h,&r);
    UINT dpi=window_dpi(h); r.right=dip(r.right,dpi); r.bottom=dip(r.bottom,dpi);
    int w=r.right;
    draw_box(dc,r,PAPER,0);
    DrawIconEx(dc,28,16,mark,40,40,0,NULL,DI_NORMAL);
    label(dc,large,TITLE,76,15,130,40,INK,ONE);
    banner(dc,w);
    stats(dc,w);
    label(dc,large,L"Расшифровки",30,258,180,40,INK,ONE);
    box(dc,213,258,w-424,40,RULE,11);
    box(dc,214,259,w-426,38,TINT,10);
    label(dc,glyph,L"\uE721",225,259,20,38,SUB,CENTER);
    box(dc,30,313,w-60,1,RULE,0);
    if (SendMessage(list,LB_GETCOUNT,0,0)==0) {
        int y=314+(r.bottom-363)/2;
        art(dc,IDI_SPEECH,w/2-36,y-84,72);
        BOOL searching=GetWindowTextLength(filter)>0;
        BOOL off=(config.options & NO_HISTORY)!=0;
        label(dc,number,searching?L"Ничего не найдено":off?L"История отключена":L"Здесь появятся ваши записи",20,y-12,w-40,34,INK,CENTER);
        WCHAR tip[220];
        if (searching) wcscpy(tip,L"Попробуйте другой запрос");
        else if (off) wcscpy(tip,L"Сохранение можно включить в настройках");
        else if (!*config.url) wcscpy(tip,L"Выберите распознавание в настройках");
        else if (primary_assigned()) swprintf(tip,COUNT(tip),L"Нажмите %ls в любом текстовом поле или откройте файл",shortcut_label);
        else wcscpy(tip,L"Начните диктовку или откройте файл");
        label(dc,normal,tip,10,y+24,w-20,30,SUB,CENTER);
    }
    box(dc,30,r.bottom-48,w-60,1,RULE,0);
    BOOL ready=!!*config.url;
    box(dc,31,r.bottom-27,8,8,ready?RGB(24,148,107):RED,4);
    WCHAR info[380];
    if (failed_count()) swprintf(info,COUNT(info),L"Повторить через трей   ·   записей в памяти %d",failed_count());
    else if (recovery_available()) wcscpy(info,L"Есть незавершённые записи   ·   Ещё → Восстановить");
    else if (extras.preroll) wcscpy(info,L"Предзапись включена   ·   400 мс");
    else if (save_error) wcscpy(info,L"Не удалось сохранить запись в истории");
    else if (!ready) wcscpy(info,L"Выберите модель ASR в настройках");
    else swprintf(info,COUNT(info),L"%ls   ·   %ls   ·   %ls   ·   %ls",profile_label(),
        config.options & QUIET_MODE ? L"Скрытый режим" : config.enabled ? L"Превью включено":L"Превью выключено",
        editor.enabled?L"ASR + LLM":L"ASR",local_selected(&config) && find_local(config.model)?find_local(config.model)->label:config.model);
    label(dc,small,info,47,r.bottom-46,w-457,46,save_error?RED:SUB,ONE);

}

static void row(DRAWITEMSTRUCT *d) {
    if (d->itemID>=HISTORY_LIMIT) return;
    RECT r=d->rcItem;
    Entry *e=&entries[selected[d->itemID]];
    HDC dc=d->hDC;
    UINT dpi=window_dpi(d->hwndItem);
    int saved=logical_canvas(dc,dpi);
    r.top=dip(r.top,dpi); r.bottom=dip(r.bottom,dpi); r.right=dip(r.right,dpi);
    BOOL chosen=d->itemState&ODS_SELECTED;
    int x=r.left+8,y=r.top,w=r.right-x;
    draw_box(dc,r,chosen?TINT:PAPER,0);
    box(dc,x,y+18,42,42,chosen?PAPER:ROSE,14);
    art(dc,e->file?IDI_FOLDER:IDI_MIC,x+8,y+26,26);
    WCHAR meta[160],elapsed[40];
    format_time(elapsed,e->seconds);
    SYSTEMTIME t=e->time;
    swprintf(meta,COUNT(meta),L"%02u.%02u.%04u в %02u:%02u    ·    %ls    ·    %ls    ·    Слов %lu",
        t.wDay,t.wMonth,t.wYear,t.wHour,t.wMinute,e->file?L"Файл":L"Диктовка",elapsed,e->words);
    label(dc,normal,e->snippet,x+58,y+10,w-212,30,INK,ONE);
    label(dc,small,meta,x+58,y+39,w-212,24,SUB,ONE);
    box(dc,r.right-143,y+21,140,36,chosen?PAPER:TINT,10);
    art(dc,IDI_COPY,r.right-136,y+28,22);
    label(dc,bold,copied_id==e->id?L"Готово":L"Копировать",r.right-111,y+20,108,38,RED,CENTER);
    box(dc,x,y+77,w,1,RULE,0);
    RestoreDC(dc,saved);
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
        WCHAR *raw=history_raw(i);
        if (raw && text) {
            SetDlgItemText(dlg,710,raw);
            size_t n=wcslen(raw),m=wcslen(text),i0=0;
            while (i0<n && i0<m && raw[i0]==text[i0]) i0++;
            while (n>i0 && m>i0 && raw[n-1]==text[m-1]) { n--; m--; }
            SendDlgItemMessage(dlg,710,EM_SETSEL,i0,n);
            SendDlgItemMessage(dlg,702,EM_SETSEL,i0,m);
        } else {
            ShowWindow(GetDlgItem(dlg,710),SW_HIDE);
            ShowWindow(GetDlgItem(dlg,711),SW_HIDE);
            RECT label={14,10,376,23},box={14,25,376,196};
            MapDialogRect(dlg,&label); MapDialogRect(dlg,&box);
            MoveWindow(GetDlgItem(dlg,712),label.left,label.top,label.right-label.left,label.bottom-label.top,TRUE);
            MoveWindow(GetDlgItem(dlg,702),box.left,box.top,box.right-box.left,box.bottom-box.top,TRUE);
        }
        free(raw);
        free(text);
        return TRUE;
    }
    if (msg==WM_DRAWITEM) { style_button((DRAWITEMSTRUCT *)lp,wp==703); return TRUE; }
    if (theme_dialog(msg,wp)) return theme_dialog(msg,wp);
    if (msg==WM_COMMAND && LOWORD(wp)==706) {
        for (int i=0;i<entry_count;i++) if (entries[i].id==viewer_id) {
            WCHAR *original=history_text(i);
            int n=GetWindowTextLength(GetDlgItem(dlg,702));
            WCHAR *edited=calloc(n+1,sizeof(WCHAR));
            if (edited && original) {
                GetDlgItemText(dlg,702,edited,n+1);
                learn_pair(dlg,original,edited);
            }
            free(original); free(edited);
            break;
        }
        return TRUE;
    }
    if (msg==WM_COMMAND && (LOWORD(wp)==703 || LOWORD(wp)==704)) {
        for (int i=0;i<entry_count;i++) if (entries[i].id==viewer_id) {
            if (LOWORD(wp)==703) {
                int n=GetWindowTextLength(GetDlgItem(dlg,702));
                WCHAR *edited=calloc(n+1,sizeof(WCHAR));
                if (edited && GetDlgItemText(dlg,702,edited,n+1) && copy_text(edited,n)) SetDlgItemText(dlg,703,L"Скопировано");
                free(edited);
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
    if (msg==WM_SETCURSOR && LOWORD(lp)==HTCLIENT) {
        POINT p;
        GetCursorPos(&p); ScreenToClient(h,&p);
        DWORD item=(DWORD)SendMessage(h,LB_ITEMFROMPOINT,0,MAKELPARAM(p.x,p.y));
        RECT line;
        if (!HIWORD(item) && SendMessage(h,LB_GETITEMRECT,LOWORD(item),(LPARAM)&line)!=LB_ERR && PtInRect(&line,p)) {
            SetCursor(LoadCursor(NULL,IDC_HAND)); return TRUE;
        }
    }
    if (msg==WM_LBUTTONUP) {
        DWORD item=(DWORD)SendMessage(h,LB_ITEMFROMPOINT,0,lp);
        LRESULT r=DefSubclassProc(h,msg,wp,lp);
        if (!HIWORD(item) && LOWORD(item)<SendMessage(h,LB_GETCOUNT,0,0)) {
            RECT bounds; GetClientRect(h,&bounds);
            RECT line;
            SendMessage(h,LB_GETITEMRECT,LOWORD(item),(LPARAM)&line);
            int y=GET_Y_LPARAM(lp)-line.top;
            if (y<0 || y>=line.bottom-line.top) return r;
            UINT dpi=window_dpi(h);
            if (GET_X_LPARAM(lp)>bounds.right-px(144,dpi) && y>=px(16,dpi) && y<=px(62,dpi)) copy_entry(selected[LOWORD(item)]);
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
    SetWindowSubclass(b,hover_button,52,0);
    SendMessage(b,WM_SETFONT,(WPARAM)bold,FALSE);
}
static void place(HWND child,int x,int y,int w,int h,UINT d) {
    MoveWindow(child,px(x,d),px(y,d),px(w,d),px(h,d),TRUE);
}
static void layout(HWND h,int width,int height) {
    UINT d=window_dpi(h);
    int w=dip(width,d),bottom=dip(height,d);
    int roww=w-262, holdw=roww*33/100, keyw=roww*29/100, dictw=roww*16/100;
    place(GetDlgItem(h,PERSONAL),210,16,dictw,40,d);
    place(GetDlgItem(h,PTT),218+dictw,16,holdw,40,d);
    int keys=226+dictw+holdw;
    place(GetDlgItem(h,SETTINGS),keys+keyw+8,16,w-keys-keyw-36,40,d);
    place(GetDlgItem(h,HOTKEY_BUTTON),keys,16,keyw,40,d);
    place(GetDlgItem(h,MORE),w-402,bottom-42,105,36,d);
    place(GetDlgItem(h,METRICS),w-289,bottom-42,120,36,d);
    place(GetDlgItem(h,RECORD),w-225,103,170,48,d);
    place(GetDlgItem(h,FILE_BUTTON),w-198,258,170,40,d);
    place(GetDlgItem(h,CLEAR),w-161,bottom-42,133,36,d);
    place(filter,254,267,w-479,23,d);
    place(list,30,314,w-60,max(0,bottom-363),d);
}

static LRESULT CALLBACK home_proc(HWND h,UINT msg,WPARAM wp,LPARAM lp) {
    switch (msg) {
    case WM_CREATE:
        fonts();
        mark=LoadImage(GetModuleHandle(NULL),MAKEINTRESOURCE(IDI_BLOODASR),IMAGE_ICON,48,48,LR_DEFAULTCOLOR);
        set_dialog_icons(h);
        button(h,RECORD,L"Диктовать");
        button(h,FILE_BUTTON,L"Открыть файл");
        button(h,PERSONAL,L"Словарь");
        button(h,PTT,L"Push-to-Talk");
        button(h,MORE,L"Ещё  ⌃");
        button(h,METRICS,L"Аналитика");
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
        resize_fonts(h);
        SetWindowSubclass(list,list_input,1,0);
        return 0;
    case WM_GETMINMAXINFO: {
        UINT d=window_dpi(h);
        ((MINMAXINFO *)lp)->ptMinTrackSize=(POINT){px(780,d),px(535,d)}; return 0;
    }
    case WM_DPICHANGED: {
        RECT *area=(RECT *)lp;
        SetWindowPos(h,NULL,area->left,area->top,area->right-area->left,area->bottom-area->top,SWP_NOZORDER|SWP_NOACTIVATE);
        resize_fonts(h);
        InvalidateRect(h,NULL,FALSE);
        return 0;
    }
    case WM_SIZE:
        if (wp!=SIZE_MINIMIZED) layout(h,LOWORD(lp),HIWORD(lp));
        return 0;
    case WM_COMMAND:
        if (LOWORD(wp)!=FILTER && HIWORD(wp)!=BN_CLICKED) return 0;
        switch (LOWORD(wp)) {
        case MORE: {
            if (activity || settings_dialog) break;
            HMENU menu=CreatePopupMenu();
            AppendMenu(menu, MF_STRING,MEETING,L"Записать встречу в WAV…");
            AppendMenu(menu,MF_STRING,IMPORT_URL,L"Импорт по ссылке…");
            AppendMenu(menu,MF_SEPARATOR,0,NULL);
            AppendMenu(menu,MF_STRING,UPDATES,L"Проверить обновления…");
            if (recovery_available()) {
                AppendMenu(menu,MF_STRING,RESTORE_CLIP,L"Восстановить диктовки…");
                AppendMenu(menu,MF_STRING,CLEAR_RECOVERED,L"Удалить аварийные копии…");
            }
            AppendMenu(menu,MF_STRING,EXPAND,L"Диктовка и приватность…");
            RECT r; GetWindowRect(GetDlgItem(h,MORE),&r);
            paint_menu(menu);
            UINT id=TrackPopupMenu(menu,TPM_RETURNCMD|TPM_BOTTOMALIGN|TPM_RIGHTBUTTON,r.left,r.top,0,h,NULL);
            menu_release(menu);
            if (id) send_command(id);
            break;
        }
        case PTT: choose_hold(settings_dialog?settings_dialog:h); break;
        case PERSONAL: if (!activity && !settings_dialog) personalize(h); break;
        case METRICS: if (!activity) show_metrics(h); break;
        case SETTINGS: send_command(5); break;
        case HOTKEY_BUTTON: if (settings_dialog) choose_key(settings_dialog); else choose_key(h); break;
        case RECORD: send_command(activity==2?3:1); break;
        case FILE_BUTTON: send_command(9); break;
        case FILTER: if (HIWORD(wp)==EN_CHANGE) SetTimer(h,7,160,NULL); break;
        case CLEAR:
            if (viewer) DestroyWindow(viewer);
            if (entry_count && MessageBox(h,L"Удалить всю историю и статистику? Сохранённые файлы останутся на диске.",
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
    case WM_CTLCOLORLISTBOX: return (LRESULT)paper_brush();
    case WM_MEASUREITEM: if (menu_measure(lp)) return TRUE;
        ((MEASUREITEMSTRUCT *)lp)->itemHeight=px(78,window_dpi(h)); return TRUE;
    case WM_DRAWITEM:
        if (menu_item(lp)) return TRUE;
        if (wp==RESULTS) row((DRAWITEMSTRUCT *)lp);
        else style_button((DRAWITEMSTRUCT *)lp,wp==RECORD);
        return TRUE;
    case WM_ERASEBKGND:return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc=BeginPaint(h,&ps);
        RECT r; GetClientRect(h,&r);
        HDC buf=CreateCompatibleDC(dc);
        HBITMAP image=CreateCompatibleBitmap(dc,r.right,ps.rcPaint.bottom);
        HGDIOBJ old=SelectObject(buf,image);
        UINT d=window_dpi(h);
        int saved=logical_canvas(buf,d);
        if (ps.rcPaint.top>=px(76,d) && ps.rcPaint.bottom<=px(178,d)) banner(buf,dip(r.right,d));
        else paint(h,buf);
        RestoreDC(buf,saved);
        BitBlt(dc,0,ps.rcPaint.top,r.right,ps.rcPaint.bottom-ps.rcPaint.top,buf,0,ps.rcPaint.top,SRCCOPY);
        SelectObject(buf,old); DeleteObject(image); DeleteDC(buf);
        EndPaint(h,&ps);
        return 0;
    }
    case WM_MOUSEWHEEL:
        if (IsWindowVisible(list)) {
            int top=(int)SendMessage(list,LB_GETTOPINDEX,0,0);
            int count=(int)SendMessage(list,LB_GETCOUNT,0,0);
            SendMessage(list,LB_SETTOPINDEX,max(0,min(count-1,top-GET_WHEEL_DELTA_WPARAM(wp)/WHEEL_DELTA*3)),0);
        }
        return 0;
    case WM_CLOSE: if (viewer) DestroyWindow(viewer); ShowWindow(h,SW_HIDE); return 0;
    case WM_TIMECHANGE: InvalidateRect(h,NULL,FALSE); break;
    }
    return DefWindowProc(h,msg,wp,lp);
}

BOOL home_message(MSG *msg) {
    if (viewer && IsDialogMessage(viewer,msg)) return TRUE;
    if (!home || !IsWindowVisible(home) || !IsChild(home,msg->hwnd)) return FALSE;
    if (msg->hwnd==list && msg->message==WM_KEYDOWN && msg->wParam==VK_RETURN) return FALSE;
    return msg->message==WM_KEYDOWN && msg->wParam==VK_TAB && IsDialogMessage(home,msg);
}

static void invalidate_banner(void) {
    if (!home) return;
    RECT r; GetClientRect(home,&r);
    r.top=px(76,window_dpi(home)); r.bottom=px(178,window_dpi(home));
    InvalidateRect(home,&r,FALSE);
}

void home_level(void) {
    DWORD elapsed=audio_ms()/1000;
    if (elapsed!=meter_seconds) {
        meter_seconds=elapsed;
        if (activity==1 && home && IsWindowVisible(home) && !IsIconic(home)) invalidate_banner();
    }
}

static void action_label(void) {
    const WCHAR *text=activity==1?L"Завершить":activity==2?L"Отменить":*config.url?L"Диктовать":L"Настроить ASR";
    WCHAR current[80];
    GetDlgItemText(home,RECORD,current,COUNT(current));
    if (wcscmp(current,text)) SetDlgItemText(home,RECORD,text);
}

void home_activity(int mode, const WCHAR *title, const WCHAR *body) {
    int previous=activity;
    activity=mode==1 || mode==2?mode:0;
    failed=mode==3;
    if (activity==1 && previous!=1) meter_seconds=0;
    if (title!=headline) swprintf(headline,COUNT(headline),L"%.190ls",title);
    if (body!=snippet) {
        size_t n=wcslen(body);
        const WCHAR *tail=n>88?body+n-88:body;
        if (IS_LOW_SURROGATE(*tail)) tail++;
        swprintf(snippet,COUNT(snippet),L"%ls%ls",tail!=body?L"…":L"",tail);
    }
    if (!home) return;
    if (previous!=activity) {
        action_label();
        EnableWindow(GetDlgItem(home,CLEAR),!activity && entry_count>0);
        int buttons[]={FILE_BUTTON,SETTINGS,HOTKEY_BUTTON,PERSONAL,METRICS,MORE,PTT};
        for (size_t i=0;i<COUNT(buttons);i++) EnableWindow(GetDlgItem(home,buttons[i]),!activity);
    }
    invalidate_banner();
}

void home_update(void) {
    if (!home) return;
    action_label();
    SetWindowText(GetDlgItem(home,HOTKEY_BUTTON),shortcut_label);
    WCHAR hold[160]; hold_label(hold,COUNT(hold));
    SetWindowText(GetDlgItem(home,PTT),hold);
    EnableWindow(GetDlgItem(home,CLEAR),!activity && entry_count>0);
    refresh_list();
    RedrawWindow(home,NULL,NULL,RDW_INVALIDATE|RDW_ALLCHILDREN);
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
        UINT dpi=GetDpiForSystem();
        int width=min(px(1010,dpi),r.right-r.left-20),height=min(px(760,dpi),r.bottom-r.top-15);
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
    for (int i=0;i<8;i++) if (icons[i]) DestroyIcon(icons[i]);
    if (searchfont) DeleteObject(searchfont);
    DeleteObject(small); DeleteObject(normal); DeleteObject(bold); DeleteObject(large); DeleteObject(number); DeleteObject(glyph);
}
