#include "platform.h"
#include <commctrl.h>
#include <stdio.h>
#define HOT_WIN 16
#define DEFAULT_KEY MAKEWORD(VK_SPACE,HOTKEYF_CONTROL|HOTKEYF_ALT)
static HWND receiver, picker;
static BOOL choosing;
static const WCHAR prefs[]=L"Software\\BloodASR";
static UINT active_id;
static WORD bound, candidate;
static WORD extra[4];
static UINT extra_id[4];
static int purpose,initial_purpose;
static HHOOK side_hook;
static const WCHAR *names[]={L"HoldKey",L"AlternateKey",L"PasteKey",L"EditKey"};
static BOOL bind_extra(int slot,WORD key,BOOL persist);
static WORD selected_key(void) { return purpose?extra[purpose-1]:current_key(); }
int shortcut_action(WPARAM id) {
    if (choosing || !id) return 0;
    if (id==active_id || id==extra_id[1]) return 1;
    if (id==extra_id[0]) return HOLD_START;
    if (id==extra_id[2]) return PASTE_LAST;
    if (id==extra_id[3]) return EDIT_SELECTION;
    return 0;
}
static BYTE held(BOOL async);
BOOL hold_pressed(void) {
    BYTE required=HIBYTE(extra[0])&~HOTKEYF_EXT;
    return (GetAsyncKeyState(LOBYTE(extra[0])) & 0x8000) && (held(TRUE)&required)==required;
}
void release_extra(void) {
    if (side_hook) UnhookWindowsHookEx(side_hook);
    for (int i=0;i<4;i++) if (extra_id[i]) UnregisterHotKey(receiver,(int)extra_id[i]);
}
static HHOOK modifier_hook;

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
    for (int i=0;i<4;i++) {
        size=sizeof key;
        if (RegGetValue(HKEY_CURRENT_USER,prefs,names[i],RRF_RT_REG_DWORD,NULL,&key,&size)==ERROR_SUCCESS)
            bind_extra(i,(WORD)key,FALSE);
    }
}

// Only the selected physical hold key is relevant. Other inputs pass through.
static LRESULT CALLBACK observe_hold(int code,WPARAM event,LPARAM data) {
    if (code==HC_ACTION && !choosing && (event==WM_KEYDOWN || event==WM_SYSKEYDOWN)) {
        const KBDLLHOOKSTRUCT *k=(const KBDLLHOOKSTRUCT *)data;
        if (k->vkCode==LOBYTE(extra[0]) && !(k->flags&LLKHF_INJECTED) && !held(TRUE))
            PostMessage(receiver,WM_HOTKEY,extra_id[0],0);
    }
    return CallNextHookEx(NULL,code,event,data);
}
static BOOL bind_extra(int slot,WORD key,BOOL persist) {
    if (key==extra[slot]) return TRUE;
    BYTE vk=LOBYTE(key), f=HIBYTE(key);
    UINT mods=((f&HOTKEYF_CONTROL)?MOD_CONTROL:0) | ((f&HOTKEYF_ALT)?MOD_ALT:0) |
              ((f&HOTKEYF_SHIFT)?MOD_SHIFT:0) | ((f&HOT_WIN)?MOD_WIN:0);
    BOOL side=slot==0 && (vk==VK_LCONTROL || vk==VK_RCONTROL || vk==VK_LMENU || vk==VK_RMENU);
    if (key && (!vk || (vk=='V' && mods==MOD_CONTROL) || vk==VK_ESCAPE || vk==VK_F12 ||
        vk==VK_RETURN || vk==VK_TAB || (modifier(vk) && !side))) return FALSE;
    UINT id=40+slot*2;
    if (id==extra_id[slot]) id++;
    HHOOK hook=NULL;
    if (side) {
        hook=SetWindowsHookEx(WH_KEYBOARD_LL,observe_hold,GetModuleHandle(NULL),0);
        if (!hook) return FALSE;
    } else if (key && !RegisterHotKey(receiver,(int)id,mods|MOD_NOREPEAT,vk)) return FALSE;
    DWORD stored=key;
    if (persist && RegSetKeyValue(HKEY_CURRENT_USER,prefs,names[slot],REG_DWORD,&stored,sizeof stored)!=ERROR_SUCCESS) {
        if (hook) UnhookWindowsHookEx(hook);
        else if (key) UnregisterHotKey(receiver,(int)id);
        return FALSE;
    }
    if (!slot && side_hook) UnhookWindowsHookEx(side_hook);
    else if (extra_id[slot]) UnregisterHotKey(receiver,(int)extra_id[slot]);
    if (!slot) side_hook=hook;
    extra[slot]=key;
    extra_id[slot]=key?id:0;
    return TRUE;
}

static void key_name(WORD value,WCHAR *label) {
    format_key(value,label,100);
    if (!value) wcscpy(label,L"Не назначено");
    if (value==VK_LCONTROL || value==VK_RCONTROL) wcscpy(label,value==VK_LCONTROL?L"Левый Ctrl":L"Правый Ctrl");
    if (value==VK_LMENU || value==VK_RMENU) wcscpy(label,value==VK_LMENU?L"Левый Alt":L"Правый Alt");
}

const WCHAR *recording_key(WPARAM id) {
    for (int i=0;i<4;i++) if (id && extra_id[i]==id) {
        static WCHAR label[100];
        key_name(extra[i],label);
        return label;
    }
    return shortcut_label;
}

static void show_candidate(HWND dlg,WORD value) {
    candidate=value;
    WCHAR label[100];
    key_name(value,label);
    SetDlgItemText(dlg,406,label);
    EnableWindow(GetDlgItem(dlg,413),purpose!=0);
    if (purpose) {
        SetDlgItemText(dlg,408,purpose==1?L"Держите клавишу, пока говорите. Отпустите для расшифровки. Один Ctrl или Alt может мешать сочетаниям.":
            purpose==2?L"Второе сочетание запускает и завершает диктовку.":purpose==3?L"Вставить последний результат в активное поле.":L"По этой клавише выделенный текст и голосовая команда отправляются в LLM.");
        return;
    }
    SetDlgItemText(dlg,408,!LOBYTE(value)?L"Быстро нажмите и отпустите. Сочетания с другими клавишами не запустят запись.":
        !(HIBYTE(value)&~HOTKEYF_EXT) && LOBYTE(value)<VK_F1 ?
        L"Эта клавиша будет занята во всех приложениях. Для набора текста выберите F8.":
        L"Первое нажатие начинает запись, второе завершает.");
}

BOOL capture_registered(WPARAM id) {
    if (!picker || GetFocus()!=GetDlgItem(picker,406)) return FALSE;
    if (id==active_id) show_candidate(picker,bound);
    else for (int i=0;i<4;i++) if (id==extra_id[i]) show_candidate(picker,extra[i]);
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
            if (purpose==1 && (wp==VK_CONTROL || wp==VK_MENU)) {
                BOOL right=!!(lp & (1L<<24));
                show_candidate(GetParent(h),wp==VK_CONTROL?(right?VK_RCONTROL:VK_LCONTROL):(right?VK_RMENU:VK_LMENU));
            } else show_candidate(GetParent(h),MAKEWORD(m?0:wp,f));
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
        purpose=initial_purpose;
        const WCHAR *actions[]={L"Начать и закончить",L"Push-to-Talk   ·   удержание",L"Второе сочетание",L"Повторить вставку",L"Изменить выделение голосом"};
        for (size_t i=0;i<COUNT(actions);i++) SendDlgItemMessage(dlg,412,CB_ADDSTRING,0,(LPARAM)actions[i]);
        SendDlgItemMessage(dlg,412,CB_SETCURSEL,purpose,0);
        show_candidate(dlg,selected_key());
        if (purpose) { SetFocus(GetDlgItem(dlg,406)); return FALSE; }
        return TRUE;
    }
    if (msg==WM_DRAWITEM) { style_button((DRAWITEMSTRUCT *)lp,wp==IDOK); return TRUE; }
    if (theme_dialog(msg,wp)) return theme_dialog(msg,wp);
    if (msg==WM_COMMAND && LOWORD(wp)==412 && HIWORD(wp)==CBN_SELCHANGE) {
        purpose=(int)SendDlgItemMessage(dlg,412,CB_GETCURSEL,0,0);
        if (purpose<0 || purpose>4) purpose=0;
        show_candidate(dlg,selected_key());
        SetFocus(GetDlgItem(dlg,406));
        return TRUE;
    }
    if (msg==WM_COMMAND && HIWORD(wp)==BN_CLICKED) {
        if (LOWORD(wp)==413 && purpose) { show_candidate(dlg,0); return TRUE; }
        int id=LOWORD(wp);
        if (id==407 || id==409 || id==411) {
            show_candidate(dlg,id==407?DEFAULT_KEY:id==409?VK_F8:MAKEWORD(VK_SPACE,HOTKEYF_CONTROL));
            SetFocus(GetDlgItem(dlg,406));
            return TRUE;
        }
        if (id==IDOK) {
            if (!(purpose?bind_extra(purpose-1,candidate,TRUE):bind_key(candidate,TRUE))) {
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

void hold_label(WCHAR *s,size_t cap) {
    WCHAR value[100];
    key_name(extra[0],value);
    swprintf(s,cap,L"Push-to-Talk   ·   %ls",extra[0]?value:L"Назначить");
}
static void open_picker(HWND parent,int initial) {
    initial_purpose=initial;
    choosing=TRUE;
    DialogBox(GetModuleHandle(NULL),MAKEINTRESOURCE(104),parent,shortcut_proc);
    picker=NULL;
    choosing=FALSE;
    armed=other_key=FALSE;
    if (settings_dialog) {
        WCHAR label[160]; hold_label(label,COUNT(label));
        SetDlgItemText(settings_dialog,405,shortcut_label);
        SetDlgItemText(settings_dialog,425,label);
    }
    home_update();
}
void choose_key(HWND parent) { open_picker(parent,0); }
void choose_hold(HWND parent) { open_picker(parent,1); }
