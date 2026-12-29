#include "platform.h"
#include <commctrl.h>
#include <stdio.h>
#define HOT_WIN 16
#define DEFAULT_KEY MAKEWORD(VK_SPACE,HOTKEYF_CONTROL|HOTKEYF_ALT)
static HWND receiver, picker;
static const WCHAR prefs[]=L"Software\\BloodASR";
static UINT active_id;
static WORD bound, candidate;
static HHOOK modifier_hook;
static BOOL choosing;
WCHAR shortcut_label[100]=L"Выбрать клавиши";

BOOL is_shortcut(WPARAM id) { return !choosing && active_id && id==active_id; }
WORD current_key(void) { return bound ? bound : DEFAULT_KEY; }

static BYTE modifier(UINT vk) {
    switch (vk) {
    case VK_LCONTROL: case VK_RCONTROL: case VK_CONTROL: return HOTKEYF_CONTROL;
    case VK_LSHIFT: case VK_RSHIFT: case VK_SHIFT: return HOTKEYF_SHIFT;
    case VK_LMENU: case VK_RMENU: case VK_MENU: return HOTKEYF_ALT;
    case VK_LWIN: case VK_RWIN: return HOT_WIN;
    default: return 0;
    }
}

static BYTE held(BOOL async) {
    BYTE keys=0;
    UINT mods[]={VK_CONTROL,VK_SHIFT,VK_MENU,VK_LWIN,VK_RWIN};
    for (size_t i=0;i<COUNT(mods);i++)
        if ((async?GetAsyncKeyState(mods[i]):GetKeyState(mods[i]))&0x8000) keys|=modifier(mods[i]);
    return keys;
}

static void format_key(WORD key,WCHAR *out,size_t cap) {
    BYTE vk=LOBYTE(key), f=HIBYTE(key);
    WCHAR name[50]={0};
    LONG scan=(LONG)(MapVirtualKey(vk,MAPVK_VK_TO_VSC)<<16);
    if (f&HOTKEYF_EXT) scan|=1<<24;
    if (vk==VK_SPACE) wcscpy(name,L"Space");
    else if (vk>=VK_F1 && vk<=VK_F24) swprintf(name,COUNT(name),L"F%u",vk-VK_F1+1);
    else if (vk>='A' && vk<='Z') swprintf(name,COUNT(name),L"%lc",vk);
    else if (vk && !GetKeyNameText(scan,name,COUNT(name))) swprintf(name,COUNT(name),L"VK %u",vk);
    swprintf(out,cap,L"%ls%ls%ls%ls%ls",f&HOTKEYF_CONTROL?L"Ctrl + ":L"",
        f&HOTKEYF_ALT?L"Alt + ":L"",f&HOTKEYF_SHIFT?L"Shift + ":L"",f&HOT_WIN?L"Win + ":L"",name);
    if (!vk && wcslen(out)>=3) out[wcslen(out)-3]=0;
}

// Only for a shortcut made exclusively of modifier keys. Never suppress
// keystrokes. A normal shortcut such as Ctrl+C invalidates the tap immediately.
static BOOL armed, other_key;
static DWORD down_at;
static LRESULT CALLBACK observe_modifiers(int code,WPARAM event,LPARAM data) {
    if (code==HC_ACTION && !choosing) {
        const KBDLLHOOKSTRUCT *k=(const KBDLLHOOKSTRUCT *)data;
        if (!(k->flags&LLKHF_INJECTED)) {
            BYTE bit=modifier(k->vkCode);
            BYTE before=held(TRUE);
            if (event==WM_KEYDOWN || event==WM_SYSKEYDOWN) {
                if (!before) { armed=FALSE; other_key=FALSE; }
                if (!bit || !(bit&HIBYTE(bound))) { other_key=TRUE; armed=FALSE; }
                if (bit && !other_key && !armed && (before|bit)==HIBYTE(bound)) {
                    armed=TRUE; down_at=k->time;
                }
            } else if (armed && bit && (HIBYTE(bound)&bit)) {
                armed=FALSE;
                if (k->time-down_at<=600) PostMessage(receiver,WM_HOTKEY,active_id,0);
            }
        }
    }
    return CallNextHookEx(NULL,code,event,data);
}

void release_shortcut(void) {
    if (modifier_hook) { UnhookWindowsHookEx(modifier_hook); modifier_hook=NULL; }
    else if (active_id) UnregisterHotKey(receiver,(int)active_id);
    active_id=0;
    armed=other_key=FALSE;
}

BOOL bind_key(WORD key,BOOL persist) {
    BYTE vk=LOBYTE(key), f=HIBYTE(key);
    UINT mods=((f&HOTKEYF_CONTROL)?MOD_CONTROL:0) | ((f&HOTKEYF_ALT)?MOD_ALT:0) |
              ((f&HOTKEYF_SHIFT)?MOD_SHIFT:0) | ((f&HOT_WIN)?MOD_WIN:0);
    if ((!vk && !mods) || (vk=='V' && mods==MOD_CONTROL) || vk==VK_ESCAPE || vk==VK_F12 ||
        vk==VK_RETURN || vk==VK_TAB || modifier(vk)) return FALSE;
    if (key==bound && active_id) return TRUE;
    UINT id=active_id==1?3:1;
    HHOOK hook=NULL;
    if (vk) {
        if (!RegisterHotKey(receiver,(int)id,mods|MOD_NOREPEAT,vk)) return FALSE;
    } else {
        hook=SetWindowsHookEx(WH_KEYBOARD_LL,observe_modifiers,GetModuleHandle(NULL),0);
        if (!hook) return FALSE;
    }
    DWORD stored=key;
    if (persist && RegSetKeyValue(HKEY_CURRENT_USER,prefs,L"DictationKey",REG_DWORD,&stored,sizeof stored)!=ERROR_SUCCESS) {
        if (hook) UnhookWindowsHookEx(hook);
        else UnregisterHotKey(receiver,(int)id);
        return FALSE;
    }
    release_shortcut();
    bound=key;
    active_id=id;
    modifier_hook=hook;
    format_key(key,shortcut_label,COUNT(shortcut_label));
    if (persist) { update_tooltip(); home_update(); }
    return TRUE;
}

void init_shortcut(HWND h) {
    receiver=h;
    DWORD key=DEFAULT_KEY,size=sizeof key;
    if (RegGetValue(HKEY_CURRENT_USER,prefs,L"DictationKey",RRF_RT_REG_DWORD,NULL,&key,&size)!=ERROR_SUCCESS) key=DEFAULT_KEY;
    bind_key((WORD)key,FALSE);
}

static void show_candidate(HWND dlg,WORD value) {
    candidate=value;
    WCHAR label[100];
    format_key(value,label,COUNT(label));
    SetDlgItemText(dlg,406,label);
    SetDlgItemText(dlg,408,!LOBYTE(value)?L"Быстро нажмите и отпустите. Сочетания с другими клавишами не запустят запись.":
        !(HIBYTE(value)&~HOTKEYF_EXT) && LOBYTE(value)<VK_F1 ?
        L"Эта клавиша будет занята во всех приложениях. Для набора текста выберите F8.":
        L"Первое нажатие начинает запись, второе завершает.");
}

BOOL capture_registered(WPARAM id) {
    if (!picker || id!=active_id || GetFocus()!=GetDlgItem(picker,406)) return FALSE;
    show_candidate(picker,bound);
    return TRUE;
}

static LRESULT CALLBACK capture(HWND h,UINT msg,WPARAM wp,LPARAM lp,UINT_PTR id,DWORD_PTR data) {
    (void)id; (void)data;
    if (msg==WM_GETDLGCODE && wp!=VK_TAB && wp!=VK_ESCAPE && wp!=VK_RETURN) return DLGC_WANTALLKEYS;
    if ((msg==WM_KEYDOWN || msg==WM_SYSKEYDOWN) && wp!=VK_ESCAPE && wp!=VK_TAB && wp!=VK_RETURN) {
        if (!(lp & (1L<<30))) {
            BYTE m=modifier((UINT)wp);
            BYTE f=held(FALSE)|m;
            if (!m && (lp & (1L<<24))) f|=HOTKEYF_EXT;
            show_candidate(GetParent(h),MAKEWORD(m?0:wp,f));
        }
        return 0;
    }
    if (msg==WM_CHAR || msg==WM_SYSCHAR) return 0;
    return DefSubclassProc(h,msg,wp,lp);
}

static INT_PTR CALLBACK shortcut_proc(HWND dlg,UINT msg,WPARAM wp,LPARAM lp) {
    if (msg==WM_INITDIALOG) {
        picker=dlg;
        style_dialog(dlg);
        SetWindowSubclass(GetDlgItem(dlg,406),capture,1,0);
        show_candidate(dlg,current_key());
        return TRUE;
    }
    if (msg==WM_DRAWITEM) { style_button((DRAWITEMSTRUCT *)lp,wp==IDOK); return TRUE; }
    if (msg==WM_CTLCOLORDLG || msg==WM_CTLCOLORSTATIC) {
        SetBkColor((HDC)wp,RGB(255,255,255)); return (INT_PTR)GetStockObject(WHITE_BRUSH);
    }
    if (msg==WM_COMMAND && HIWORD(wp)==BN_CLICKED) {
        int id=LOWORD(wp);
        if (id==407 || id==409 || id==411) {
            show_candidate(dlg,id==407?DEFAULT_KEY:id==409?VK_F8:MAKEWORD(VK_SPACE,HOTKEYF_CONTROL));
            SetFocus(GetDlgItem(dlg,406));
            return TRUE;
        }
        if (id==IDOK) {
            if (!bind_key(candidate,TRUE)) {
                SetDlgItemText(dlg,408,L"Сочетание занято или зарезервировано. Попробуйте F8 или Ctrl + Space.");
                SetFocus(GetDlgItem(dlg,406));
                return TRUE;
            }
            EndDialog(dlg,IDOK);
            return TRUE;
        }
        if (id==IDCANCEL) { EndDialog(dlg,IDCANCEL); return TRUE; }
    }
    if (msg==WM_CLOSE) { EndDialog(dlg,IDCANCEL); return TRUE; }
    return FALSE;
}

void choose_key(HWND parent) {
    choosing=TRUE;
    DialogBox(GetModuleHandle(NULL),MAKEINTRESOURCE(104),parent,shortcut_proc);
    picker=NULL;
    choosing=FALSE;
    armed=other_key=FALSE;
    if (settings_dialog) SetDlgItemText(settings_dialog,405,shortcut_label);
}
