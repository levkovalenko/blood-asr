#include "platform.h"
#include <commctrl.h>
#include <stdio.h>
#define DEFAULT_KEY MAKEWORD(VK_SPACE,HOTKEYF_CONTROL|HOTKEYF_ALT)
static HWND receiver;
static const WCHAR prefs[]=L"Software\\BloodASR";
static UINT active_id;
static WORD bound;
WCHAR shortcut_label[100]=L"Выбрать клавиши";

BOOL is_shortcut(WPARAM id) { return active_id && id==active_id; }
WORD current_key(void) { return bound ? bound : DEFAULT_KEY; }
void release_shortcut(void) { if (active_id) UnregisterHotKey(receiver,(int)active_id); }

BOOL bind_key(WORD key,BOOL persist) {
    WORD vk=LOBYTE(key), f=HIBYTE(key);
    UINT mods=((f&HOTKEYF_CONTROL)?MOD_CONTROL:0) | ((f&HOTKEYF_ALT)?MOD_ALT:0) | ((f&HOTKEYF_SHIFT)?MOD_SHIFT:0);
    if (!vk || (vk=='V' && mods==MOD_CONTROL) || vk==VK_ESCAPE || vk==VK_F12 || vk==VK_RETURN || vk==VK_TAB ||
        (!(mods&(MOD_CONTROL|MOD_ALT)) && !(vk>=VK_F1 && vk<=VK_F11))) return FALSE;
    if (key==bound && active_id) return TRUE;
    UINT id=active_id==1?3:1;
    if (!RegisterHotKey(receiver,(int)id,mods|MOD_NOREPEAT,vk)) return FALSE;
    DWORD stored=key;
    if (persist && RegSetKeyValue(HKEY_CURRENT_USER,prefs,L"DictationKey",REG_DWORD,&stored,sizeof stored)!=ERROR_SUCCESS) {
        UnregisterHotKey(receiver,(int)id);
        return FALSE;
    }
    release_shortcut();
    bound=key;
    active_id=id;
    WCHAR name[50]={0};
    LONG scan=(LONG)(MapVirtualKey(vk,MAPVK_VK_TO_VSC)<<16);
    if (f&HOTKEYF_EXT) scan|=1<<24;
    if (vk==VK_SPACE) wcscpy(name,L"Space");
    else if (!GetKeyNameText(scan,name,COUNT(name))) swprintf(name,COUNT(name),L"VK %u",vk);
    swprintf(shortcut_label,COUNT(shortcut_label),L"%ls%ls%ls%ls",
        mods&MOD_CONTROL?L"Ctrl + ":L"",mods&MOD_ALT?L"Alt + ":L"",mods&MOD_SHIFT?L"Shift + ":L"",name);
    if (persist) { update_tooltip(); home_update(); }
    return TRUE;
}

void init_shortcut(HWND h) {
    receiver=h;
    DWORD key=DEFAULT_KEY,size=sizeof key;
    if (RegGetValue(HKEY_CURRENT_USER,prefs,L"DictationKey",RRF_RT_REG_DWORD,NULL,&key,&size)!=ERROR_SUCCESS) key=DEFAULT_KEY;
    bind_key((WORD)key,FALSE);
}

static INT_PTR CALLBACK shortcut_proc(HWND dlg,UINT msg,WPARAM wp,LPARAM lp) {
    if (msg==WM_INITDIALOG) {
        style_dialog(dlg);
        SendDlgItemMessage(dlg,406,HKM_SETHOTKEY,current_key(),0);
        return TRUE;
    }
    if (msg==WM_DRAWITEM) { style_button((DRAWITEMSTRUCT *)lp,wp==IDOK); return TRUE; }
    if (msg==WM_CTLCOLORDLG || msg==WM_CTLCOLORSTATIC) {
        SetBkColor((HDC)wp,RGB(255,255,255)); return (INT_PTR)GetStockObject(WHITE_BRUSH);
    }
    if (msg==WM_COMMAND && LOWORD(wp)==407) {
        SendDlgItemMessage(dlg,406,HKM_SETHOTKEY,DEFAULT_KEY,0);
        return TRUE;
    }
    if (msg==WM_COMMAND && LOWORD(wp)==IDOK) {
        WORD key=(WORD)SendDlgItemMessage(dlg,406,HKM_GETHOTKEY,0,0);
        if (!bind_key(key,TRUE)) {
            SetDlgItemText(dlg,408,L"Сочетание занято или недоступно. Выберите другое.");
            return TRUE;
        }
        EndDialog(dlg,IDOK);
        return TRUE;
    }
    if (msg==WM_CLOSE || (msg==WM_COMMAND && LOWORD(wp)==IDCANCEL)) { EndDialog(dlg,IDCANCEL); return TRUE; }
    return FALSE;
}

void choose_key(HWND parent) {
    DialogBox(GetModuleHandle(NULL),MAKEINTRESOURCE(104),parent,shortcut_proc);
    if (settings_dialog) SetDlgItemText(settings_dialog,405,shortcut_label);
}
