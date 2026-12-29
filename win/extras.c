#include "platform.h"
#include <wincrypt.h>
#include <wctype.h>
#include <stdio.h>

Extras extras;
static const WCHAR reg[]=L"Software\\BloodASR";
static WCHAR *strip(WCHAR *s) {
    while (iswspace(*s)) s++;
    size_t i=wcslen(s);
    while (i && iswspace(s[i-1])) s[--i]=0;
    return s;
}
static BOOL parse(const Extras *x,const WCHAR *app,WCHAR *out,size_t cap) {
    WCHAR copy[4096],*state=NULL;
    wcscpy(copy,x->prompts);
    for (WCHAR *p=wcstok(copy,L"\r\n",&state);p;p=wcstok(NULL,L"\r\n",&state)) {
        if (!*strip(p)) continue;
        WCHAR *eq=wcschr(p,L'=');
        if (!eq) return FALSE;
        *eq++=0;
        WCHAR *name=strip(p),*tone=strip(eq);
        size_t n=wcslen(name);
        if (n<5 || _wcsicmp(name+n-4,L".exe") || wcspbrk(name,L"\\/:") || !*tone || wcslen(tone)>500) return FALSE;
        if (app && !_wcsicmp(name,app) && wcslen(tone)<cap) { wcscpy(out,tone); return TRUE; }
    }
    return !app;
}
BOOL custom_tone(const WCHAR *app,WCHAR *out,size_t cap) { return parse(&extras,app,out,cap); }

void extras_init(void) {
    BYTE blob[sizeof extras+4096];
    DWORD size=sizeof blob;
    if (RegGetValue(HKEY_CURRENT_USER,reg,L"Extras",RRF_RT_REG_BINARY,NULL,blob,&size)) return;
    DATA_BLOB raw={size,blob},plain={0};
    if (!CryptUnprotectData(&raw,NULL,NULL,NULL,NULL,CRYPTPROTECT_UI_FORBIDDEN,&plain)) return;
    if (plain.cbData==sizeof extras) {
        memcpy(&extras,plain.pbData,sizeof extras);
        extras.prompts[COUNT(extras.prompts)-1]=0;
    }
    SecureZeroMemory(plain.pbData,plain.cbData); LocalFree(plain.pbData);
}
static INT_PTR CALLBACK procedure(HWND h,UINT msg,WPARAM wp,LPARAM lp) {
    if (msg==WM_INITDIALOG) {
        style_dialog(h);
        CheckDlgButton(h,951,extras.preroll);
        CheckDlgButton(h,952,extras.recovery);
        CheckDlgButton(h,953,extras.learn);
        CheckDlgButton(h,954,extras.updates);
        SendDlgItemMessage(h,955,EM_SETLIMITTEXT,COUNT(extras.prompts)-1,0);
        SetDlgItemText(h,955,extras.prompts);
        return TRUE;
    }
    if (msg==WM_NOTIFY && style_check(h,lp)) return TRUE;
    if (msg==WM_COMMAND && LOWORD(wp)==IDOK) {
        Extras x={0};
        x.preroll=IsDlgButtonChecked(h,951);
        x.recovery=IsDlgButtonChecked(h,952);
        x.learn=IsDlgButtonChecked(h,953);
        x.updates=IsDlgButtonChecked(h,954);
        GetDlgItemText(h,955,x.prompts,COUNT(x.prompts));
        if (!parse(&x,NULL,NULL,0)) {
            MessageBox(h,L"Введите имя программы с .exe, знак = и инструкцию до 500 символов.",TITLE,MB_ICONWARNING);
            return TRUE;
        }
        DATA_BLOB plain={sizeof x,(BYTE *)&x},enc={0};
        BOOL ok=CryptProtectData(&plain,NULL,NULL,NULL,NULL,CRYPTPROTECT_UI_FORBIDDEN,&enc) &&
            !RegSetKeyValue(HKEY_CURRENT_USER,reg,L"Extras",REG_BINARY,enc.pbData,enc.cbData);
        LocalFree(enc.pbData);
        if (!ok) { MessageBox(h,L"Не удалось сохранить параметры.",TITLE,MB_ICONERROR); return TRUE; }
        extras=x;
        if (!extras.learn) reset_learning();
        EndDialog(h,IDOK); return TRUE;
    }
    if (msg==WM_COMMAND && LOWORD(wp)==IDCANCEL) { EndDialog(h,IDCANCEL); return TRUE; }
    if (msg==WM_DRAWITEM) { style_button((DRAWITEMSTRUCT *)lp,wp==IDOK); return TRUE; }
    return theme_dialog(msg,wp);
}
void extras_show(HWND owner) { DialogBox(GetModuleHandle(NULL),MAKEINTRESOURCE(107),owner,procedure); }
