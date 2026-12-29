#include "platform.h"
#include <shellscalingapi.h>

// Preserve the native popup's keyboard navigation, dismiss and screen-edge handling.
typedef struct {
    WCHAR label[160];
    UINT id,dpi;
    BOOL separator;
} Choice;
typedef struct {
    HFONT text,small,icon;
    HBRUSH paper;
    int count;
    Choice rows[];
} Palette;
static COLORREF surface(void) { return dark_theme()?RGB(34,28,38):RGB(255,255,255); }
static const WCHAR *symbol_for(UINT id) {
    switch (id) {
        case OPEN_HOME: return L"\uE81C";
        case 4: case 11: return L"\uE8C8";
        case 5: return L"\uE713";
        case 8: return L"\uE7E8";
        case 3: return L"\uE711";
        case 9: return L"\uE8E5";
        case PAUSE_INPUT: return is_paused()?L"\uE768":L"\uE769";
        case MEETING: return L"\uE720";
        case IMPORT_URL: return L"\uE71B";
        case UPDATES: return L"\uE777";
        case RETRY_AUDIO: return L"\uE72C";
        case RESTORE_CLIP: return L"\uE81C";
        case DISCARD_AUDIO: case CLEAR_RECOVERED: return L"\uE74D";
        case EXPAND: return L"\uE72E";
        default: return L"";
    }
}
static Palette *palette_of(HMENU m) {
    MENUINFO mi={0}; mi.cbSize=sizeof mi; mi.fMask=MIM_MENUDATA;
    return GetMenuInfo(m,&mi)?(Palette *)mi.dwMenuData:NULL;
}
static void free_palette(Palette *v) {
    if (!v) return;
    DeleteObject(v->paper); DeleteObject(v->text); DeleteObject(v->small); DeleteObject(v->icon);
    free(v);
}
void paint_menu(HMENU m) {
    int count=GetMenuItemCount(m);
    if (count<=0) return;
    Palette *v=calloc(1,sizeof *v+count*sizeof(Choice));
    if (!v) return;
    v->count=count;
    v->paper=CreateSolidBrush(surface());
    v->text=make_font(15,FW_NORMAL);
    v->small=make_font(13,FW_NORMAL);
    v->icon=CreateFont(-16,0,0,0,FW_NORMAL,FALSE,FALSE,FALSE,DEFAULT_CHARSET,0,0,CLEARTYPE_QUALITY,0,L"Segoe MDL2 Assets");
    MENUINFO info={0};
    info.cbSize=sizeof info; info.fMask=MIM_BACKGROUND|MIM_MENUDATA;
    info.hbrBack=v->paper; info.dwMenuData=(ULONG_PTR)v;
    if (!SetMenuInfo(m,&info)) { free_palette(v); return; }
    POINT point; GetCursorPos(&point);
    UINT dpi=96,dy=96;
    if (FAILED(GetDpiForMonitor(MonitorFromPoint(point,MONITOR_DEFAULTTONEAREST),MDT_EFFECTIVE_DPI,&dpi,&dy))) dpi=GetDpiForSystem();
    for (int i=0;i<count;i++) {
        Choice *row=v->rows+i;
        MENUITEMINFO item={0}; item.cbSize=sizeof item;
        item.fMask=MIIM_FTYPE|MIIM_ID|MIIM_STRING;
        item.dwTypeData=row->label; item.cch=COUNT(row->label);
        if (!GetMenuItemInfo(m,i,TRUE,&item)) continue;
        row->separator=!!(item.fType&MFT_SEPARATOR); row->id=item.wID; row->dpi=dpi;
        item.fMask=MIIM_FTYPE|MIIM_DATA;
        item.fType=MFT_OWNERDRAW;
        if (row->separator) { item.fMask|=MIIM_STATE; item.fState=MFS_DISABLED; }
        item.dwItemData=(ULONG_PTR)row;
        SetMenuItemInfo(m,i,TRUE,&item);
    }
}
void menu_release(HMENU menu) {
    Palette *v=palette_of(menu);
    DestroyMenu(menu);
    free_palette(v);
}
BOOL menu_measure(LPARAM arg) {
    MEASUREITEMSTRUCT *ms=(MEASUREITEMSTRUCT *)arg;
    if (ms->CtlType!=ODT_MENU || !ms->itemData) return FALSE;
    Choice *r=(Choice *)ms->itemData;
    ms->itemWidth=px(320,r->dpi);
    ms->itemHeight=px(r->separator?11:!r->id?27:40,r->dpi);
    return TRUE;
}
BOOL menu_item(LPARAM arg) {
    DRAWITEMSTRUCT *it=(DRAWITEMSTRUCT *)arg;
    if (it->CtlType!=ODT_MENU || !it->itemData) return FALSE;
    Palette *v=palette_of((HMENU)it->hwndItem);
    if (!v) return FALSE;
    Choice *row=(Choice *)it->itemData;
    int dpi=(int)row->dpi;
    RECT r=it->rcItem;
    HDC dc=it->hDC;
    int save=logical_canvas(dc,dpi);
    r.left=dip(r.left,dpi); r.right=dip(r.right,dpi);
    r.top=dip(r.top,dpi); r.bottom=dip(r.bottom,dpi);
    draw_box(dc,r,surface(),0);
    if (row->separator) {
        draw_box(dc,(RECT){r.left+16,r.top+5,r.right-16,r.top+6},dark_theme()?RGB(73,57,73):RGB(235,228,234),0);
    } else {
        COLORREF muted=dark_theme()?RGB(192,180,193):RGB(107,98,113);
        COLORREF red=dark_theme()?RGB(255,103,137):RGB(187,21,59);
        COLORREF ink=dark_theme()?RGB(250,243,250):RGB(46,27,42);
        BOOL hot=(it->itemState&ODS_SELECTED) && !(it->itemState&ODS_DISABLED);
        if (hot) {
            RECT active=r; InflateRect(&active,-6,-2);
            draw_box(dc,active,dark_theme()?RGB(84,38,57):RGB(255,235,240),10);
        }
        UINT align=DT_SINGLELINE|DT_VCENTER|DT_END_ELLIPSIS;
        if (row->id) draw_label(dc,v->icon,symbol_for(row->id),(RECT){r.left+14,r.top,r.left+42,r.bottom},hot?red:muted,align|DT_CENTER);
        r.left+=row->id?50:20; r.right-=13;
        BOOL destructive=row->id==DISCARD_AUDIO || row->id==CLEAR_RECOVERED;
        draw_label(dc,row->id?v->text:v->small,row->label,r,!row->id?muted:destructive||hot?red:ink,align);
    }
    RestoreDC(dc,save);
    return TRUE;
}
