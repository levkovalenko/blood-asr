#include "platform.h"
#include <commctrl.h>
#include "chord.h"
#include <stdio.h>

#define DEFAULT_KEY MAKEWORD(VK_SPACE,HOTKEYF_CONTROL|HOTKEYF_ALT)
#define ANY_WIN 255
#define CAPTURE_CHANGED (WM_APP+70)
#define CAPTURE_READY (WM_APP+71)
enum { TOGGLE, HOLD, SECOND, PASTE, EDIT, SLOTS };
static const UINT ids[SLOTS]={1,41,42,43,44};
static const int actions[SLOTS]={1,HOLD_START,1,PASTE_LAST,EDIT_SELECTION};
static const WCHAR *names[SLOTS]={L"Начать и закончить",L"Push-to-Talk   ·   удержание",L"Второе сочетание",
                                  L"Повторить вставку",L"Изменить выделение голосом"};
static const WCHAR prefs[]=L"Software\\BloodASR",store_name[]=L"ShortcutsV2";
static HWND receiver,picker;
static HHOOK monitor;
static KeyChord bindings[SLOTS],watched,pressed,consumed;
static ChordMatch match[SLOTS];
static BOOL registered[SLOTS],enabled[SLOTS],only_mods[SLOTS],prefix[SLOTS];
static BOOL choosing,ready;
static int purpose;
static ChordCapture capture;
static KeyChord candidate;
WCHAR shortcut_label[100]=L"Выбрать клавиши";

static const struct { BYTE left,right,any; const WCHAR *name; } modifiers[]={
    {VK_LCONTROL,VK_RCONTROL,VK_CONTROL,L"Ctrl"},{VK_LMENU,VK_RMENU,VK_MENU,L"Alt"},
    {VK_LSHIFT,VK_RSHIFT,VK_SHIFT,L"Shift"},{VK_LWIN,VK_RWIN,ANY_WIN,L"Win"}
};
static BOOL is_mod(UINT vk) {
    for (size_t i=0;i<COUNT(modifiers);i++)
        if (vk==modifiers[i].left || vk==modifiers[i].right || vk==modifiers[i].any) return TRUE;
    return FALSE;
}
static BYTE physical(const KBDLLHOOKSTRUCT *event) {
    BOOL right=!!(event->flags&LLKHF_EXTENDED);
    if (event->vkCode==VK_CONTROL) return right?VK_RCONTROL:VK_LCONTROL;
    if (event->vkCode==VK_MENU) return right?VK_RMENU:VK_LMENU;
    if (event->vkCode==VK_SHIFT) return event->scanCode==0x36?VK_RSHIFT:VK_LSHIFT;
    return (BYTE)event->vkCode;
}
// A single modifier keeps its side. With other keys either side works unless
// both were pressed together. A combination containing both Ctrl keys stays distinct.
static KeyChord normalize(KeyChord chord) {
    if (chord_size(&chord)<2) return chord;
    for (size_t i=0;i<COUNT(modifiers);i++) {
        BYTE l=modifiers[i].left,r=modifiers[i].right;
        if (contains_key(&chord,l)!=contains_key(&chord,r)) {
            mark_key(&chord,l,0); mark_key(&chord,r,0);
            mark_key(&chord,modifiers[i].any,1);
        }
    }
    return chord;
}
static KeyChord legacy(WORD key) {
    KeyChord out={0};
    if (LOBYTE(key)) mark_key(&out,LOBYTE(key),1);
    BYTE flags[]={HOTKEYF_CONTROL,HOTKEYF_ALT,HOTKEYF_SHIFT,16};
    for (size_t i=0;i<COUNT(flags);i++)
        if (HIBYTE(key)&flags[i]) mark_key(&out,modifiers[i].any,1);
    return out;
}
static BOOL allowed(const KeyChord *value) {
    // Esc cancels an active dictation. Ctrl+V is used to deliver its result.
    KeyChord paste=legacy(MAKEWORD('V',HOTKEYF_CONTROL));
    return !contains_key(value,0) && !contains_key(value,VK_ESCAPE) && !same_chord(value,&paste);
}
static void append(WCHAR *s,size_t cap,const WCHAR *word) {
    size_t n=wcslen(s);
    if (n+wcslen(word)+4>=cap) return;
    if (n) wcscat(s,L" + ");
    wcscat(s,word);
}
static void label(const KeyChord *value,WCHAR *out,size_t cap) {
    *out=0;
    int count=chord_size(value);
    if (!count) { wcscpy(out,L"Не назначено"); return; }
    if (count>16 || (count>10 && cap<=100)) {
        swprintf(out,cap,L"Клавиш в сочетании: %d",count); return;
    }
    WCHAR text[768]={0},word[64];
    for (size_t i=0;i<COUNT(modifiers);i++) {
        if (contains_key(value,modifiers[i].any)) append(text,COUNT(text),modifiers[i].name);
        for (int right=0;right<2;right++)
            if (contains_key(value,right?modifiers[i].right:modifiers[i].left)) {
                swprintf(word,COUNT(word),L"%ls %ls",right?L"Правый":L"Левый",modifiers[i].name);
                append(text,COUNT(text),word);
            }
    }
    for (int k=1;k<255;k++) if (contains_key(value,k) && !is_mod(k)) {
        UINT sc=MapVirtualKey(k,MAPVK_VK_TO_VSC_EX);
        LONG scan=(LONG)(((sc&255)<<16)|((sc>>8)==0xe0?1u<<24:0));
        if (k==VK_SPACE) wcscpy(word,L"Space");
        else if (k>=VK_F1 && k<=VK_F24) swprintf(word,COUNT(word),L"F%d",k-VK_F1+1);
        else if ((k>='A' && k<='Z') || (k>='0' && k<='9')) swprintf(word,COUNT(word),L"%lc",k);
        else if (!GetKeyNameText(scan,word,COUNT(word))) swprintf(word,COUNT(word),L"VK %d",k);
        append(text,COUNT(text),word);
    }
    if (wcslen(text)>=cap) swprintf(out,cap,L"Клавиш в сочетании: %d",count);
    else wcscpy(out,text);
}
void hold_label(WCHAR *s,size_t cap) {
    WCHAR value[100];
    label(&bindings[HOLD],value,COUNT(value));
    swprintf(s,cap,L"Push-to-Talk  ·  %ls",enabled[HOLD]?value:
        chord_size(&bindings[HOLD])?L"Занято":L"Назначить");
}
int shortcut_action(WPARAM id) {
    if (!choosing) for (int i=0;i<SLOTS;i++) if (enabled[i] && id==ids[i]) return actions[i];
    return 0;
}
const WCHAR *recording_key(WPARAM id) {
    static WCHAR key[100];
    for (int i=1;i<SLOTS;i++) if (id==ids[i]) {
        label(&bindings[i],key,COUNT(key));
        return key;
    }
    return shortcut_label;
}
BOOL shortcuts_ready(void) { return !choosing && (enabled[TOGGLE] || enabled[HOLD] || enabled[SECOND]); }
BOOL primary_assigned(void) { return enabled[TOGGLE]; }
BOOL hold_pressed(void) {
    if (!registered[HOLD]) return match[HOLD].active;
    for (int k=1;k<255;k++)
        if (contains_key(&bindings[HOLD],k) && !(GetAsyncKeyState(k)&0x8000)) return FALSE;
    return TRUE;
}

static void trigger(int slot) { PostMessage(receiver,WM_HOTKEY,ids[slot],0); }
static void CALLBACK resolve_hold(HWND h,UINT message,UINT_PTR timer,DWORD time) {
    (void)message; (void)time;
    KillTimer(h,timer);
    if (choosing || !match[HOLD].pending) return;
    match[HOLD].pending=0;
    match[HOLD].active=1;
    trigger(HOLD);
}
#define HOLD_WINDOW 87
static BOOL runtime_event(BYTE vk,BOOL down) {
    // Outside the picker only configured keys and modifiers have held state.
    if (!contains_key(&watched,vk)) {
        if (down) for (int i=0;i<SLOTS;i++) match[i].pending=0;
        return FALSE;
    }
    BOOL swallow=contains_key(&consumed,vk);
    if (contains_key(&pressed,vk)==down) {
        if (down && !is_mod(vk)) for (int i=0;i<SLOTS;i++)
            if (match[i].active && contains_key(&bindings[i],vk)) return TRUE;
        return swallow;
    }
    mark_key(&pressed,vk,down);
    if (!down) mark_key(&consumed,vk,0);
    KeyChord normalized=normalize(pressed);
    for (int i=0;i<SLOTS;i++) {
        if (!enabled[i] || registered[i]) continue;
        const KeyChord *keys=&bindings[i];
        // Side-specific single modifiers still match while other keys are held.
        KeyChord state=normalized;
        for (size_t j=0;j<COUNT(modifiers);j++) {
            BYTE l=modifiers[j].left,r=modifiers[j].right,any=modifiers[j].any;
            if (contains_key(keys,l) || contains_key(keys,r)) {
                mark_key(&state,any,0);
                mark_key(&state,l,contains_key(&pressed,l));
                mark_key(&state,r,contains_key(&pressed,r));
            } else if (contains_key(keys,any) && (contains_key(&pressed,l) || contains_key(&pressed,r))) {
                mark_key(&state,l,0); mark_key(&state,r,0); mark_key(&state,any,1);
            }
        }
        BOOL full=includes_chord(&state,keys),exact=same_chord(&state,keys);
        BOOL wait=prefix[i] || (only_mods[i] && i!=HOLD);
        int result=match_step(&match[i],full,exact,down,wait);
        if (i==HOLD && match[i].pending && !SetTimer(receiver,HOLD_WINDOW,90,resolve_hold)) {
            match[i].pending=0; match[i].active=1; result=MATCH_PRESS;
        }
        if (result==MATCH_PRESS || (result==MATCH_TAP && i!=HOLD)) {
            // A longer chord cannot toggle a recording already started by its hold prefix.
            if (i==HOLD || !match[HOLD].active) trigger(i);
        }
        if (result==MATCH_RELEASE && i==HOLD) send_command(HOLD_STOP);
        if (down && exact && !is_mod(vk)) {
            mark_key(&consumed,vk,1);
            swallow=TRUE;
        }
    }
    return swallow;
}

static LRESULT CALLBACK observe(int code,WPARAM event,LPARAM data) {
    if (code!=HC_ACTION) return CallNextHookEx(NULL,code,event,data);
    const KBDLLHOOKSTRUCT *k=(const KBDLLHOOKSTRUCT *)data;
    if (k->dwExtraInfo==OWN_PASTE_INPUT) return CallNextHookEx(NULL,code,event,data);
    BYTE vk=physical(k);
    BOOL down=event==WM_KEYDOWN || event==WM_SYSKEYDOWN;
    if (choosing) {
        if (picker && GetForegroundWindow()==picker && GetFocus()==GetDlgItem(picker,406)) {
            if (vk==VK_ESCAPE) { if (down) PostMessage(picker,WM_CLOSE,0,0); return 1; }
            if (!ready) {
                int change=capture_step(&capture,vk,down);
                if (change==CHORD_COMPLETE) {
                    ready=TRUE;
                    PostMessage(picker,CAPTURE_READY,0,0);
                } else if (change==KEY_CHANGED) PostMessage(picker,CAPTURE_CHANGED,0,0);
            }
            return 1;
        }
    } else if (runtime_event(vk,down)) return 1;
    return CallNextHookEx(NULL,code,event,data);
}

void release_shortcut(void) {
    if (monitor) { UnhookWindowsHookEx(monitor); monitor=NULL; }
    KillTimer(receiver,HOLD_WINDOW);
    for (int i=0;i<SLOTS;i++) if (registered[i]) UnregisterHotKey(receiver,(int)ids[i]);
    ZeroMemory(registered,sizeof registered);
    ZeroMemory(enabled,sizeof enabled);
    ZeroMemory(match,sizeof match);
    ZeroMemory(prefix,sizeof prefix);
    ZeroMemory(only_mods,sizeof only_mods);
    watched=pressed=consumed=(KeyChord){0};
}
static BOOL subset(KeyChord shorter,const KeyChord *longer) {
    for (size_t j=0;j<COUNT(modifiers);j++) {
        BYTE l=modifiers[j].left,r=modifiers[j].right,any=modifiers[j].any;
        if (contains_key(longer,any) && contains_key(&shorter,l)!=contains_key(&shorter,r)) {
            mark_key(&shorter,l,0); mark_key(&shorter,r,0); mark_key(&shorter,any,1);
        }
    }
    return includes_chord(longer,&shorter);
}
static BOOL install(const KeyChord *next,UINT optional) {
    release_shortcut();
    UINT mods[SLOTS]={0},regular[SLOTS]={0};
    BOOL custom=FALSE;
    for (int i=0;i<SLOTS;i++) {
        int count=chord_size(&next[i]);
        if (!count) continue;
        if (!allowed(&next[i])) return FALSE;
        enabled[i]=TRUE;
        for (unsigned k=1;k<256;k++) if (contains_key(&next[i],k)) {
            mark_key(&watched,k,1);
            if (k==VK_CONTROL) mods[i]|=MOD_CONTROL;
            else if (k==VK_MENU) mods[i]|=MOD_ALT;
            else if (k==VK_SHIFT) mods[i]|=MOD_SHIFT;
            else if (k==ANY_WIN) mods[i]|=MOD_WIN;
            else if (is_mod(k)) custom=TRUE;
            else {
                if (regular[i]) custom=TRUE;
                regular[i]=k;
            }
        }
        only_mods[i]=!regular[i];
        if (only_mods[i] || (i==HOLD && count>1)) custom=TRUE;
        for (int j=0;j<SLOTS;j++) if (i!=j && subset(next[i],&next[j])) {
            if (same_chord(&next[j],&next[i])) return FALSE;
            prefix[i]=TRUE;
            custom=TRUE;
        }
    }
    if (custom) {
        for (size_t j=0;j<COUNT(modifiers);j++) {
            mark_key(&watched,modifiers[j].left,1);
            mark_key(&watched,modifiers[j].right,1);
        }
        monitor=SetWindowsHookEx(WH_KEYBOARD_LL,observe,GetModuleHandle(NULL),0);
        if (!monitor) return FALSE;
    } else {
        for (int i=0;i<SLOTS;i++) if (enabled[i]) {
            if (!RegisterHotKey(receiver,(int)ids[i],MOD_NOREPEAT|mods[i],regular[i])) {
                // A different application may now own one of the saved keys.
                // Keep all other bindings usable, without overwriting the saved key.
                if (!(optional & (1u<<i))) return FALSE;
                enabled[i]=FALSE;
                continue;
            }
            registered[i]=TRUE;
        }
    }
    memcpy(bindings,next,sizeof bindings);
    label(&bindings[TOGGLE],shortcut_label,COUNT(shortcut_label));
    if (!enabled[TOGGLE]) wcscpy(shortcut_label,chord_size(&bindings[TOGGLE])?L"Клавиши заняты":L"Назначить");
    return TRUE;
}

static BOOL apply(const KeyChord *next,BOOL persist) {
    KeyChord old[SLOTS];
    memcpy(old,bindings,sizeof old);
    UINT optional=0;
    for (int i=0;i<SLOTS;i++)
        if (!enabled[i] && same_chord(&next[i],&old[i])) optional|=1u<<i;
    if (install(next,optional) && (!persist ||
        RegSetKeyValue(HKEY_CURRENT_USER,prefs,store_name,REG_BINARY,next,sizeof bindings)==ERROR_SUCCESS)) {
        if (persist) { update_tooltip(); home_update(); }
        return TRUE;
    }
    if (!install(old,~0u)) release_shortcut();
    return FALSE;
}
void init_shortcut(HWND h) {
    receiver=h;
    KeyChord next[SLOTS]={0};
    DWORD size=sizeof next;
    if (RegGetValue(HKEY_CURRENT_USER,prefs,store_name,RRF_RT_REG_BINARY,NULL,next,&size)!=ERROR_SUCCESS ||
        size!=sizeof next) {
        const WCHAR *old[]={L"DictationKey",L"HoldKey",L"AlternateKey",L"PasteKey",L"EditKey"};
        for (int i=0;i<SLOTS;i++) {
            DWORD key;
            size=sizeof key;
            if (RegGetValue(HKEY_CURRENT_USER,prefs,old[i],RRF_RT_REG_DWORD,NULL,&key,&size)!=ERROR_SUCCESS)
                key=i==TOGGLE?DEFAULT_KEY:0;
            next[i]=legacy((WORD)key);
        }
    }
    if (!install(next,~0u)) release_shortcut();
}
#ifdef BLOOD_NETWORK_FIXTURE
BOOL test_primary(WORD key,BOOL persist) {
    KeyChord next[SLOTS]; memcpy(next,bindings,sizeof next);
    next[TOGGLE]=legacy(key);
    return apply(next,persist);
}
#endif
static int duplicate(void) {
    if (chord_size(&candidate)) for (int i=0;i<SLOTS;i++)
        if (i!=purpose && same_chord(&bindings[i],&candidate)) return i;
    return -1;
}
static void reset_capture(HWND dlg) {
    ZeroMemory(&capture,sizeof capture);
    ready=FALSE;
    candidate=(KeyChord){0};
    ShowWindow(GetDlgItem(dlg,IDOK),SW_HIDE);
    EnableWindow(GetDlgItem(dlg,413),chord_size(&bindings[purpose])!=0);
    WCHAR value[250],current[308];
    label(&bindings[purpose],value,COUNT(value));
    swprintf(current,COUNT(current),L"%ls   ·   %ls",
        !enabled[purpose] && chord_size(&bindings[purpose])?L"Занято другой программой":L"Сейчас",value);
    SetDlgItemText(dlg,414,current);
    SetDlgItemText(dlg,406,L"Нажмите нужные клавиши");
    SetDlgItemText(dlg,408,purpose==HOLD?
        L"Отпустите все клавиши, чтобы сохранить. Для диктовки держите их, пока говорите.":
        L"Можно зажать одну или несколько клавиш. Отпустите все, чтобы сохранить.");
}
static void save(HWND dlg,BOOL move) {
    int other=duplicate();
    if (other>=0 && !move) {
        WCHAR msg[200];
        swprintf(msg,COUNT(msg),L"Уже назначено для «%ls». Перенесите сюда или нажмите другое сочетание.",names[other]);
        SetDlgItemText(dlg,408,msg);
        ShowWindow(GetDlgItem(dlg,IDOK),SW_SHOWNA);
        return;
    }
    KeyChord next[SLOTS]; memcpy(next,bindings,sizeof next);
    if (other>=0) next[other]=(KeyChord){0};
    next[purpose]=candidate;
    if (!allowed(&candidate)) {
        SetDlgItemText(dlg,408,L"Ctrl + V используется для вставки текста. Нажмите другие клавиши.");
    } else if (apply(next,TRUE)) {
        EndDialog(dlg,IDOK);
    } else {
        SetDlgItemText(dlg,408,L"Не удалось сохранить сочетание. Проверьте, не занято ли оно другой программой.");
    }
}
static INT_PTR CALLBACK shortcut_proc(HWND dlg,UINT msg,WPARAM wp,LPARAM lp) {
    if (msg==WM_INITDIALOG) {
        picker=dlg;
        style_dialog(dlg);
        for (int i=0;i<SLOTS;i++) SendDlgItemMessage(dlg,412,CB_ADDSTRING,0,(LPARAM)names[i]);
        SendDlgItemMessage(dlg,412,CB_SETCURSEL,purpose,0);
        reset_capture(dlg);
        SetFocus(GetDlgItem(dlg,406));
        return FALSE;
    }
    if (msg==WM_DRAWITEM) { style_button((DRAWITEMSTRUCT *)lp,wp==IDOK); return TRUE; }
    if (theme_dialog(msg,wp)) return theme_dialog(msg,wp);
    if (msg==WM_ACTIVATE && LOWORD(wp)==WA_INACTIVE && chord_size(&capture.peak)) reset_capture(dlg);
    if (msg==CAPTURE_CHANGED || msg==CAPTURE_READY) {
        if (!chord_size(&capture.peak)) return TRUE;
        WCHAR value[768];
        candidate=normalize(capture.peak);
        label(&candidate,value,COUNT(value));
        SetDlgItemText(dlg,406,value);
        ShowWindow(GetDlgItem(dlg,IDOK),SW_HIDE);
        if (msg==CAPTURE_READY && ready) {
            ZeroMemory(&capture,sizeof capture);
            ready=FALSE;
            save(dlg,FALSE);
        } else if (!ready) {
            WCHAR amount[120];
            swprintf(amount,COUNT(amount),L"Зажато клавиш: %d. Отпустите все, чтобы сохранить.",chord_size(&capture.down));
            SetDlgItemText(dlg,408,amount);
        }
        return TRUE;
    }
    if (msg==WM_COMMAND && LOWORD(wp)==412 && HIWORD(wp)==CBN_SELCHANGE) {
        int selected=(int)SendDlgItemMessage(dlg,412,CB_GETCURSEL,0,0);
        if (selected>=0 && selected<SLOTS) purpose=selected;
        reset_capture(dlg);
        SetFocus(GetDlgItem(dlg,406));
        return TRUE;
    }
    if (msg==WM_COMMAND && HIWORD(wp)==BN_CLICKED) {
        int id=LOWORD(wp);
        if (id==413) { candidate=(KeyChord){0}; save(dlg,FALSE); return TRUE; }
        if (id==IDOK && IsWindowVisible(GetDlgItem(dlg,IDOK))) { save(dlg,TRUE); return TRUE; }
        if (id==IDCANCEL) { EndDialog(dlg,IDCANCEL); return TRUE; }
    }
    if (msg==WM_CLOSE) { EndDialog(dlg,IDCANCEL); return TRUE; }
    return FALSE;
}
static void open_picker(HWND parent,int initial) {
    if (choosing) return;
    choosing=TRUE;
    purpose=initial;
    HHOOK recorder=SetWindowsHookEx(WH_KEYBOARD_LL,observe,GetModuleHandle(NULL),0);
    if (recorder) {
        DialogBox(GetModuleHandle(NULL),MAKEINTRESOURCE(104),parent,shortcut_proc);
        UnhookWindowsHookEx(recorder);
    } else MessageBox(parent,L"Windows не разрешила выбор клавиш.",TITLE,MB_ICONWARNING);
    picker=NULL;
    ZeroMemory(&capture,sizeof capture);
    ZeroMemory(match,sizeof match);
    pressed=consumed=candidate=(KeyChord){0};
    choosing=FALSE;
    if (settings_dialog) {
        WCHAR value[160]; hold_label(value,COUNT(value));
        SetDlgItemText(settings_dialog,405,shortcut_label);
        SetDlgItemText(settings_dialog,425,value);
    }
    home_update();
}
void choose_key(HWND parent) { open_picker(parent,TOGGLE); }
void choose_hold(HWND parent) { open_picker(parent,HOLD); }
