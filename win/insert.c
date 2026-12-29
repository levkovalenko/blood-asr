#include "platform.h"
#include <stdio.h>
#include <wctype.h>

// No global input monitor. Only a just-pasted, focused, bounded Edit control
// participates. Never accept passwords or read-only fields.
static BOOL native_edit(HWND h) {
    WCHAR cls[32];
    DWORD_PTR hidden=1;
    return h && GetClassName(h,cls,COUNT(cls)) && !_wcsicmp(cls,L"Edit") &&
        !(GetWindowLongPtr(h,GWL_STYLE)&(ES_PASSWORD|ES_READONLY)) &&
        SendMessageTimeout(h,EM_GETPASSWORDCHAR,0,0,SMTO_BLOCK|SMTO_ABORTIFHUNG,160,&hidden) && !hidden;
}
BOOL is_terminal(HWND target) {
    WCHAR cls[80];
    return target && GetClassName(target,cls,COUNT(cls)) && !_wcsicmp(cls,L"CASCADIA_HOSTING_WINDOW_CLASS");
}
static BOOL focused_edit(HWND field) {
    GUITHREADINFO t={0}; t.cbSize=sizeof t;
    return GetGUIThreadInfo(0,&t) && t.hwndFocus==field && native_edit(field);
}
BOOL paste_native(HWND h,const WCHAR *value) {
    if (!value || !focused_edit(h)) return FALSE;
    DWORD_PTR unused;
    // Do not issue Ctrl+V as well on a timeout. The paste may complete later.
    if (!SendMessageTimeout(h,WM_PASTE,0,0,SMTO_BLOCK|SMTO_ABORTIFHUNG,350,&unused)) return TRUE;
    if (extras.learn && !*command_source()) monitor_correction(h,value);
    return TRUE;
}
static struct {
    HWND h;
    ULONGLONG until,stable;
    int start,len,suffix;
    WCHAR original[2049],candidate[2049],left[25],right[25];
} watch;
static WCHAR proposal[100];
static void stop_watching(void) { SecureZeroMemory(&watch,sizeof watch); }
void reset_learning(void) { stop_watching(); SecureZeroMemory(proposal,sizeof proposal); }

static int field_text(HWND h,WCHAR *buf) {
    DWORD_PTR n=0,got=0;
    if (!focused_edit(h) || !SendMessageTimeout(h,WM_GETTEXTLENGTH,0,0,SMTO_BLOCK,100,&n) || n>8192 ||
        !SendMessageTimeout(h,WM_GETTEXT,8193,(LPARAM)buf,SMTO_BLOCK,100,&got) || got!=n) return -1;
    return (int)n;
}
void monitor_correction(HWND h,const WCHAR *text) {
    stop_watching();
    size_t n=wcslen(text);
    if (!extras.learn || !n || n>=COUNT(watch.original) || wcspbrk(text,L"\r\n")) return;
    DWORD_PTR range=0;
    if (!SendMessageTimeout(h,EM_GETSEL,0,0,SMTO_BLOCK,100,&range) || HIWORD(range)!=LOWORD(range)) return;
    WCHAR buf[8193];
    int end=(int)LOWORD(range),len=field_text(h,buf),start=end-(int)n;
    if (start>=0 && len>=end && !wcsncmp(buf+start,text,n)) {
        watch.h=h; watch.start=start; watch.len=(int)n; watch.suffix=len-end;
        watch.until=GetTickCount64()+20000;
        wcscpy(watch.original,text);
        int prefix=min(start,24);
        wcsncpy(watch.left,buf+start-prefix,prefix);
        wcsncpy(watch.right,buf+end,24);
    }
    SecureZeroMemory(buf,sizeof buf);
}
static BOOL letters(WCHAR c) { return IsCharAlphaW(c) || c==L'-'; }
static void correction(void) {
    const WCHAR *a=watch.original,*b=watch.candidate;
    int i=0,x=watch.len,y=(int)wcslen(b);
    while (i<x && i<y && a[i]==b[i]) i++;
    if (i==x || i==y) return; // unrelated appending, deletion or continued typing
    while (i && letters(a[i-1])) i--;
    while (x>i && y>i && a[x-1]==b[y-1]) { x--; y--; }
    while (letters(a[x])) x++;
    while (letters(b[y])) y++;
    if (x-i<2 || y-i<2 || x-i>40 || y-i>40 || wcscmp(a+x,b+y)) return;
    for (int j=i;j<x;j++) if (!letters(a[j])) return;
    for (int j=i;j<y;j++) if (!letters(b[j])) return;
    WCHAR from[48]={0},to[48]={0},pair[100];
    wcsncpy(from,a+i,x-i); wcsncpy(to,b+i,y-i);
    swprintf(pair,COUNT(pair),L"%ls=%ls",from,to);
    if (wcscmp(proposal,pair)) wcscpy(proposal,pair);
    else { learn_exact(from,to); SecureZeroMemory(proposal,sizeof proposal); }
}
void learn_tick(void) {
    if (!watch.h) return;
    ULONGLONG t=GetTickCount64();
    if (t>watch.until || !extras.learn) { stop_watching(); return; }
    WCHAR buf[8193];
    int len=field_text(watch.h,buf),end=len-watch.suffix,start=watch.start;
    int left=(int)wcslen(watch.left);
    if (end<=start || end-start>2048 || abs(end-start-watch.len)>40 ||
        wcsncmp(buf+start-left,watch.left,left) || wcsncmp(buf+end,watch.right,wcslen(watch.right))) {
        stop_watching();
    } else {
        buf[end]=0;
        if (!wcscmp(buf+start,watch.original)) watch.stable=0;
        else if (!watch.stable || wcscmp(buf+start,watch.candidate)) {
            wcscpy(watch.candidate,buf+start); watch.stable=t;
        } else if (t-watch.stable>=1500) { correction(); stop_watching(); }
    }
    SecureZeroMemory(buf,sizeof buf);
}
