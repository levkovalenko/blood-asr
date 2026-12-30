#include "platform.h"
#include <wincrypt.h>
#include <stdio.h>
#include <wctype.h>

// A single per-user encrypted registry value. Rules are applied locally,
// never embedded in model requests as a list.
typedef struct {
    WCHAR rules[4096],instructions[2048];
    DWORD context, dark, format, workers;
} Preferences;
static Preferences prefs;
static const WCHAR key[]=L"Software\\BloodASR";
static BOOL store_preferences(const Preferences *data) {
    DATA_BLOB raw={sizeof *data,(BYTE *)data}, protected={0};
    if (!CryptProtectData(&raw,NULL,NULL,NULL,NULL,CRYPTPROTECT_UI_FORBIDDEN,&protected)) return FALSE;
    BOOL ok=RegSetKeyValue(HKEY_CURRENT_USER,key,L"Preferences",REG_BINARY,protected.pbData,protected.cbData)==ERROR_SUCCESS;
    LocalFree(protected.pbData);
    return ok;
}
void preferences_init(void) {
    DWORD size=sizeof prefs+8192;
    BYTE bytes[sizeof prefs+8192];
    if (RegGetValue(HKEY_CURRENT_USER,key,L"Preferences",RRF_RT_REG_BINARY,NULL,bytes,&size)!=ERROR_SUCCESS) return;
    DATA_BLOB enc={size,bytes}, clear={0};
    if (!CryptUnprotectData(&enc,NULL,NULL,NULL,NULL,CRYPTPROTECT_UI_FORBIDDEN,&clear)) return;
    if (clear.cbData==sizeof prefs) {
        memcpy(&prefs,clear.pbData,sizeof prefs);
        prefs.rules[COUNT(prefs.rules)-1]=prefs.instructions[COUNT(prefs.instructions)-1]=0;
    }
    SecureZeroMemory(clear.pbData,clear.cbData);
    LocalFree(clear.pbData);
}
BOOL dark_theme(void) { return !!prefs.dark; }
int export_format(void) { return (int)min(5u,prefs.format); }
void local_dictionary(char *out,int cap) {
    if (!WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,prefs.rules,-1,out,cap,NULL,NULL)) out[0]=0;
}
int parallelism(void) { return 1+(int)min(2u,prefs.workers); }

const WCHAR *instructions_for(HWND h) {
    static WCHAR out[2600];
    const WCHAR *tone=L"";
    WCHAR custom[501];
    if (h && (prefs.context || *extras.prompts)) {
        DWORD pid;
        if (GetWindowThreadProcessId(h,&pid)) {
            HANDLE process=OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION,FALSE,pid);
            if (process) {
                WCHAR name[MAX_PATH]; DWORD n=COUNT(name);
                if (QueryFullProcessImageName(process,0,name,&n)) {
                    WCHAR *exe=wcsrchr(name,L'\\');
                    if (exe) {
                        exe++;
                        if (custom_tone(exe,custom,COUNT(custom))) tone=custom;
                        else if (prefs.context) {
                        if (!_wcsicmp(exe,L"Code.exe") || !_wcsicmp(exe,L"pycharm64.exe") || !_wcsicmp(exe,L"Cursor.exe"))
                            tone=L"Сохрани идентификаторы, код, команды и написание технических терминов.";
                        if (!_wcsicmp(exe,L"Telegram.exe") || !_wcsicmp(exe,L"Discord.exe") || !_wcsicmp(exe,L"slack.exe"))
                            tone=L"Сохрани разговорный стиль переписки.";
                        if (!_wcsicmp(exe,L"OUTLOOK.EXE") || !_wcsicmp(exe,L"olk.exe") || !_wcsicmp(exe,L"thunderbird.exe"))
                            tone=L"Оформи текст как деловое письмо. Не добавляй обращение или подпись от себя.";
                        }
                    }
                }
                CloseHandle(process);
            }
        }
    }
    swprintf(out,COUNT(out),L"%ls%ls%ls",prefs.instructions,*tone?L"\n":L"",tone);
    return out;
}

static WCHAR *trim(WCHAR *s) {
    while (iswspace(*s)) s++;
    size_t n=wcslen(s);
    while (n && iswspace(s[n-1])) s[--n]=0;
    return s;
}
static BOOL word(WCHAR c) { return IsCharAlphaNumeric(c) || c==L'_'; }
uint64_t ow_rewrite(const char *text,size_t n,char *out,size_t cap) {
    if (!prefs.rules[0] || !n) return 0;
    int length;
    WCHAR *input=wide(text,n,&length);
    if (!input) return 0;
    WCHAR *result=calloc(cap+1,sizeof(WCHAR));
    if (!result) { free(input); return 0; }
    WCHAR buf[COUNT(prefs.rules)],*from[128],*to[128],*ctx=NULL;
    wcscpy(buf,prefs.rules);
    size_t count=0,sizes[128];
    for (WCHAR *p=wcstok(buf,L"\r\n",&ctx);p && count<128;p=wcstok(NULL,L"\r\n",&ctx)) {
        WCHAR *eq=wcschr(p,L'=');
        if (!eq) continue;
        *eq++=0;
        from[count]=trim(p); to[count]=trim(eq);
        sizes[count]=wcslen(from[count]);
        if (sizes[count] && *to[count]) count++;
    }
    size_t used=0;
    int bytes=0;
    for (size_t i=0;i<(size_t)length;) {
        size_t best=0; const WCHAR *value=NULL;
        if (!i || !word(input[i-1])) for (size_t j=0;j<count;j++) {
            size_t k=sizes[j];
            if (k>best && i+k<=(size_t)length && !word(input[i+k]) &&
                CompareStringOrdinal(input+i,(int)k,from[j],(int)k,TRUE)==CSTR_EQUAL) {
                best=k; value=to[j];
            }
        }
        size_t amount=value?wcslen(value):1;
        if (used+amount>=cap) goto cleanup;
        memcpy(result+used,value?value:input+i,amount*sizeof(WCHAR));
        used+=amount; i+=best?best:1;
    }
    bytes=WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,result,(int)used,out,(int)cap,NULL,NULL);
cleanup:
    free(input); free(result);
    return bytes>0?(uint64_t)bytes:0;
}

static INT_PTR CALLBACK procedure(HWND dlg,UINT msg,WPARAM wp,LPARAM lp) {
    if (msg==WM_NOTIFY && style_check(dlg,lp)) return TRUE;
    if (msg==WM_INITDIALOG) {
        style_dialog(dlg);
        const WCHAR *fmt[]={L"Текст   ·   TXT",L"Markdown   ·   MD",L"Субтитры   ·   SRT",L"Субтитры   ·   VTT",L"Спикеры  ·  сервер",L"Спикеры  ·  локально (бета)"};
        for (size_t i=0;i<COUNT(fmt);i++) SendDlgItemMessage(dlg,805,CB_ADDSTRING,0,(LPARAM)fmt[i]);
        SendDlgItemMessage(dlg,805,CB_SETCURSEL,export_format(),0);
        const WCHAR *streams[]={L"1 фрагмент",L"2 фрагмента",L"3 фрагмента"};
        for (int i=0;i<3;i++) SendDlgItemMessage(dlg,806,CB_ADDSTRING,0,(LPARAM)streams[i]);
        SendDlgItemMessage(dlg,806,CB_SETCURSEL,parallelism()-1,0);
        SendDlgItemMessage(dlg,801,EM_SETLIMITTEXT,COUNT(prefs.rules)-1,0);
        SendDlgItemMessage(dlg,802,EM_SETLIMITTEXT,COUNT(prefs.instructions)-1,0);
        SetDlgItemText(dlg,801,prefs.rules);
        SetDlgItemText(dlg,802,prefs.instructions);
        CheckDlgButton(dlg,803,prefs.context);
        CheckDlgButton(dlg,804,prefs.dark);
        return TRUE;
    }
    if (msg==WM_COMMAND && LOWORD(wp)==IDOK) {
        Preferences next={0};
        GetDlgItemText(dlg,801,next.rules,COUNT(next.rules));
        GetDlgItemText(dlg,802,next.instructions,COUNT(next.instructions));
        next.context=IsDlgButtonChecked(dlg,803);
        next.dark=IsDlgButtonChecked(dlg,804);
        next.format=(DWORD)SendDlgItemMessage(dlg,805,CB_GETCURSEL,0,0);
        next.workers=(DWORD)SendDlgItemMessage(dlg,806,CB_GETCURSEL,0,0);
        WCHAR rules[COUNT(next.rules)],*ctx=NULL;
        wcscpy(rules,next.rules);
        int count=0;
        for (WCHAR *p=wcstok(rules,L"\r\n",&ctx);p;p=wcstok(NULL,L"\r\n",&ctx)) {
            if (!*trim(p)) continue;
            WCHAR *sep=wcschr(p,L'=');
            if (sep) *sep++=0;
            if (!sep || !*trim(p) || !*trim(sep) || ++count>128) {
                MessageBox(dlg,L"Нужно до 128 строк вида «как слышится = как писать».",TITLE,MB_ICONWARNING);
                return TRUE;
            }
        }
        if (!store_preferences(&next)) { MessageBox(dlg,L"Не удалось сохранить настройки.",TITLE,MB_ICONERROR); return TRUE; }
        prefs=next;
        EndDialog(dlg,IDOK); return TRUE;
    }
    if (msg==WM_COMMAND && LOWORD(wp)==807) {
        if (GetWindowTextLength(GetDlgItem(dlg,801)) && MessageBox(dlg,L"Заменить содержимое поля примером?",TITLE,MB_YESNO|MB_DEFBUTTON2)!=IDYES) return TRUE;
        SetDlgItemText(dlg,801,L"ви эл эл эм = vLLM\r\nкувен = Qwen\r\nлангфьюз = Langfuse\r\nджи пи ю стак = GPUStack");
        return TRUE;
    }
    if (msg==WM_COMMAND && LOWORD(wp)==IDCANCEL) { EndDialog(dlg,IDCANCEL); return TRUE; }
    if (msg==WM_DRAWITEM) { style_button((DRAWITEMSTRUCT *)lp,wp==IDOK); return TRUE; }
    return theme_dialog(msg,wp);
}
void personalize(HWND owner) {
    DialogBox(GetModuleHandle(NULL),MAKEINTRESOURCE(105),owner,procedure);
    home_update();
}
void learn_pair(HWND owner,const WCHAR *before,const WCHAR *after) {
    size_t i=0,n=wcslen(before),m=wcslen(after);
    while (i<n && i<m && before[i]==after[i]) i++;
    if (i==n && i==m) return;
    while (i && word(before[i-1])) i--;
    while (n>i && m>i && before[n-1]==after[m-1]) { n--; m--; }
    while (word(before[n])) n++;
    while (word(after[m])) m++;
    if (n<=i || m<=i || n-i>72 || m-i>72) { MessageBox(owner,L"Исправьте одно слово или короткую фразу.",TITLE,MB_OK); return; }
    WCHAR pair[164],note[260];
    swprintf(pair,COUNT(pair),L"%.*ls = %.*ls",(int)(n-i),before+i,(int)(m-i),after+i);
    if (wcspbrk(pair,L"\r\n") || wcschr(pair,L'=')!=wcsrchr(pair,L'=')) return;
    swprintf(note,COUNT(note),L"Добавить замену в словарь?\n\n%ls",pair);
    if (MessageBox(owner,note,TITLE,MB_YESNO|MB_ICONQUESTION)!=IDYES) return;
    Preferences next=prefs;
    if (wcslen(pair)+wcslen(next.rules)+3>=COUNT(next.rules)) { MessageBox(owner,L"Словарь заполнен.",TITLE,MB_OK); return; }
    wcscat(next.rules,L"\r\n"); wcscat(next.rules,pair);
    if (store_preferences(&next)) prefs=next;
}
BOOL learn_exact(const WCHAR *before,const WCHAR *after) {
    Preferences next=prefs;
    WCHAR buf[COUNT(prefs.rules)],*ctx=NULL;
    wcscpy(buf,prefs.rules);
    unsigned count=0;
    for (WCHAR *p=wcstok(buf,L"\r\n",&ctx);p;p=wcstok(NULL,L"\r\n",&ctx)) {
        WCHAR *eq=wcschr(p,L'=');
        if (!eq) continue;
        *eq=0;
        if (!_wcsicmp(trim(p),before)) return FALSE;
        count++;
    }
    size_t n=wcslen(next.rules),cap=COUNT(next.rules)-n;
    if (count>=128 || cap<wcslen(before)+wcslen(after)+6) return FALSE;
    swprintf(next.rules+n,cap,L"%ls%ls = %ls",n?L"\r\n":L"",before,after);
    if (!store_preferences(&next)) return FALSE;
    prefs=next;
    return TRUE;
}
