// Separate Windows-only UI fixture, never linked into the distributed client.
#include "../win/platform.h"
#include "../win/chord.h"
#include "../win/local.h"
extern BOOL test_primary(WORD key,BOOL persist);
#include <commctrl.h>
#include <stdio.h>
#define CHECK(x) do { if (!(x)) { fprintf(stderr,"FAIL line %d: %s (%lu)\n",__LINE__,#x,GetLastError()); exit(1); } } while(0)

UINT fixture_dpi;
// Intercept the final OS launch, never open Settings or change device policy on CI.
static int privacy_opens,sound_opens;
BOOL test_open_settings(HWND owner,const WCHAR *uri) {
    CHECK(!owner || owner==settings_dialog);
    if (!wcscmp(uri,L"ms-settings:privacy-microphone")) ++privacy_opens;
    else if (!wcscmp(uri,L"ms-settings:sound")) ++sound_opens;
    else CHECK(0);
    return TRUE;
}
static void pump(void) {
    for (int i=0;i<20;i++) {
        MSG m;
        while (PeekMessage(&m,NULL,0,0,PM_REMOVE)) { TranslateMessage(&m); DispatchMessage(&m); }
        Sleep(10);
    }
}

static void snapshot(HWND h,const char *name) {
    pump();
    CHECK(h && IsWindowVisible(h));
    RECT r;
    GetClientRect(h,&r);
    HDC dc=GetDC(h),mem=CreateCompatibleDC(dc);
    HBITMAP image=CreateCompatibleBitmap(dc,r.right,r.bottom);
    HGDIOBJ prev=SelectObject(mem,image);
    CHECK(PrintWindow(h,mem,PW_CLIENTONLY));
    SelectObject(mem,prev);
    BITMAPINFO bi={0};
    BITMAPINFOHEADER *b=&bi.bmiHeader;
    b->biSize=sizeof *b; b->biWidth=r.right; b->biHeight=r.bottom;
    b->biPlanes=1; b->biBitCount=32;
    DWORD size=r.right*r.bottom*4;
    BYTE *data=malloc(size);
    CHECK(data && GetDIBits(mem,image,0,r.bottom,data,&bi,DIB_RGB_COLORS));
    BITMAPFILEHEADER f={0x4d42, sizeof f+sizeof *b+size,0,0,sizeof f+sizeof *b};
    FILE *out=fopen(name,"wb");
    CHECK(out && fwrite(&f,sizeof f,1,out) && fwrite(b,sizeof *b,1,out) && fwrite(data,size,1,out));
    fclose(out); free(data); DeleteObject(image); DeleteDC(mem); ReleaseDC(h,dc);
}
static void status(int mode,const char *s) { ow_status(mode,s,strlen(s)); }

static int editor_child(void) {
    HWND h=CreateWindow(L"EDIT",L"",WS_POPUP|WS_VISIBLE|ES_MULTILINE,50,50,500,130,NULL,NULL,GetModuleHandle(NULL),NULL);
    CHECK(h);
    SetProp(h,L"BloodASRTest",(HANDLE)1);
    SetForegroundWindow(h); SetFocus(h);
    for (int i=0; i<1000 && IsWindow(h); ++i) pump();
    return 0;
}

static BOOL CALLBACK find_editor(HWND h,LPARAM lp) {
    if (GetProp(h,L"BloodASRTest")) { *(HWND *)lp=h; return FALSE; }
    return TRUE;
}

static void CALLBACK try_shortcut(HWND h,UINT msg,UINT_PTR timer,DWORD time) {
    (void)h; (void)msg; (void)time;
    KillTimer(NULL,timer);
    HWND d=FindWindow(L"#32770",L"Клавиши диктовки");
    CHECK(d && GetDlgItem(d,406));
    SetForegroundWindow(d);
    CHECK(GetFocus()==GetDlgItem(d,406));
    CHECK(!GetDlgItem(d,407) && !GetDlgItem(d,409) && !GetDlgItem(d,411));
    CHECK(!IsWindowVisible(GetDlgItem(d,IDOK)));
    keybd_event(VK_F8,0,0,0);
    pump();
    WCHAR caption[60];
    GetDlgItemText(d,406,caption,COUNT(caption));
    CHECK(!wcscmp(caption,L"F8"));
    snapshot(d,"shortcut.bmp");
    keybd_event(VK_F8,0,KEYEVENTF_KEYUP,0);
}

static void CALLBACK extras_test(HWND h,UINT msg,UINT_PTR timer,DWORD time) {
    (void)h; (void)msg; (void)time;
    KillTimer(NULL,timer);
    HWND d=FindWindow(L"#32770",L"Диктовка и приватность");
    CHECK(d && GetDlgItem(d,951));
    snapshot(d,"privacy.bmp");
    PostMessage(d,WM_COMMAND,IDCANCEL,0);
}
static void CALLBACK capture_menu(HWND h,UINT msg,UINT_PTR timer,DWORD time) {
    (void)h; (void)msg; (void)time;
    KillTimer(NULL,timer);
    HWND pop=FindWindow(L"#32768",NULL);
    CHECK(pop && IsWindowVisible(pop));
    snapshot(pop,"menu.bmp");
    EndMenu();
}
static void CALLBACK style_test(HWND h,UINT msg,UINT_PTR timer,DWORD time) {
    (void)h; (void)msg; (void)time;
    KillTimer(NULL,timer);
    HWND d=FindWindow(L"#32770",L"Словарь и стиль");
    CHECK(d && GetDlgItem(d,801));
    SetDlgItemText(d,801,L"север = Север\r\nсевер тест = ST");
    CheckDlgButton(d,804,!dark_theme());
    snapshot(d,"personal.bmp");
    PostMessage(d,WM_COMMAND,IDOK,0);
}

int main(int argc, char **argv) {
    (void)argv;
    setvbuf(stdout,NULL,_IONBF,0);
    CHECK(getenv("RUNNER_ENVIRONMENT") && !strcmp(getenv("RUNNER_ENVIRONMENT"),"github-hosted"));
    if (argc>1 && !strcmp(argv[1],"update-test")) {
        extern int test_update_download(void);
        return test_update_download();
    }
    if (argc>1) return editor_child();
    // Reproduce a v0.7.1 profile on a disposable runner without model files.
    const WCHAR *prefs=L"Software\\BloodASR";
    struct {
        DWORD active,edit,preview,options;
        WCHAR model[64],lang[16];
    } legacy={1,0,1,INSERT_TEXT,L"tinyasr-en-ru-uk",L"uk"};
    DWORD existing=0;
    LONG prior=RegGetValue(HKEY_CURRENT_USER,prefs,L"LocalMainV1",RRF_RT_ANY,NULL,NULL,&existing);
    CHECK(prior==ERROR_FILE_NOT_FOUND || prior==ERROR_PATH_NOT_FOUND);
    CHECK(RegSetKeyValue(HKEY_CURRENT_USER,prefs,L"LocalMainV1",REG_BINARY,&legacy,sizeof legacy)==ERROR_SUCCESS);
    CHECK(!load_settings()); // Package missing, never select a remote endpoint.
    CHECK(local_selected(&config) && !wcscmp(config.language,L"ru") && !wcscmp(config.model,legacy.model));
    CHECK(config.enabled && config.options==INSERT_TEXT && local_missing());
    CHECK(RegDeleteKeyValue(HKEY_CURRENT_USER,prefs,L"LocalMainV1")==ERROR_SUCCESS);
    puts("PASS: prior TinyASR profile stays offline in Russian and preserves settings");
    CHECK(ow_open());
    HWND app=FindWindow(L"BloodASRHome",NULL), overlay=FindWindow(L"OWLiteWindow",L"BloodASR");
    CHECK(app && overlay && entry_count==0 && shortcut_action(1)==1);
    snapshot(app,"empty.bmp");
    CHECK(test_primary(MAKEWORD('M',HOTKEYF_CONTROL|HOTKEYF_ALT),FALSE));
    CHECK(!test_primary(MAKEWORD('V',HOTKEYF_CONTROL),FALSE));
    CHECK(!wcscmp(shortcut_label,L"Ctrl + Alt + M"));
    puts("PASS: shortcut reassigned and bad key rejected");
    CHECK(ow_settings() && GetDlgItem(settings_dialog,201) && GetDlgItem(settings_dialog,301));
    CHECK(SetTimer(NULL,0,250,try_shortcut));
    choose_key(settings_dialog);
    CHECK(!wcscmp(shortcut_label,L"F8"));
    KeyChord saved[5]={0};
    DWORD bytes=sizeof saved;
    CHECK(RegGetValue(HKEY_CURRENT_USER,L"Software\\BloodASR",L"ShortcutsV2",RRF_RT_REG_BINARY,NULL,saved,&bytes)==ERROR_SUCCESS);
    CHECK(bytes==sizeof saved && chord_size(&saved[0])==1 && contains_key(&saved[0],VK_F8));
    release_shortcut();
    CHECK(RegisterHotKey(app,77,MOD_NOREPEAT,VK_F8));
    init_shortcut(overlay);
    CHECK(!primary_assigned() && wcsstr(shortcut_label,L"заняты"));
    CHECK(UnregisterHotKey(app,77));
    init_shortcut(overlay);
    CHECK(primary_assigned() && !wcscmp(shortcut_label,L"F8"));
    puts("PASS: restore after occupied shortcut without losing the saved key");
    CHECK(test_primary(MAKEWORD(VK_SPACE,HOTKEYF_CONTROL|HOTKEYF_ALT),TRUE));
    SetDlgItemText(settings_dialog,405,shortcut_label);
    puts("PASS: native shortcut picker and saved key preference");
    CHECK(IsWindowVisible(GetDlgItem(settings_dialog,425)));
    CHECK(IsDlgButtonChecked(settings_dialog,426) && IsDlgButtonChecked(settings_dialog,402));
    snapshot(settings_dialog,"settings.bmp");
    CHECK(IsWindowVisible(GetDlgItem(settings_dialog,428)) && IsWindowVisible(GetDlgItem(settings_dialog,429)));
    CHECK(!privacy_opens && !sound_opens);
    SendDlgItemMessage(settings_dialog,428,BM_CLICK,0,0);
    WCHAR info[256];
    GetDlgItemText(settings_dialog,410,info,COUNT(info));
    CHECK(wcsstr(info,L"классических") && privacy_opens==1 && !sound_opens);
    SendDlgItemMessage(settings_dialog,429,BM_CLICK,0,0);
    CHECK(privacy_opens==1 && sound_opens==1);
    // Keep an unsaved device selection through a round trip to Windows.
    HWND inputs=GetDlgItem(settings_dialog,420);
    int missing=SendMessage(inputs,CB_ADDSTRING,0,(LPARAM)L"BloodASR-missing-mic");
    CHECK(missing>0 && SendMessage(inputs,CB_SETCURSEL,missing,0)==missing);
    SendMessage(settings_dialog,WM_ACTIVATE,WA_ACTIVE,0);
    GetDlgItemText(settings_dialog,420,info,COUNT(info));
    CHECK(wcsstr(info,L"Отключён") && wcsstr(info,L"BloodASR-missing-mic"));
    SendDlgItemMessage(settings_dialog,421,BM_CLICK,0,0);
    GetDlgItemText(settings_dialog,410,info,COUNT(info));
    CHECK(wcsstr(info,L"WinMM 2") && wcsstr(info,L"вход"));
    snapshot(settings_dialog,"mic-missing.bmp");
    SendMessage(inputs,CB_SETCURSEL,0,0);
    SetDlgItemText(settings_dialog,410,L"");
    puts("PASS: explicit microphone privacy and sound links, refresh preserves missing input");
    SendDlgItemMessage(settings_dialog,431,BM_CLICK,0,0);
    CHECK(IsWindowVisible(GetDlgItem(settings_dialog,201)) && !IsWindowVisible(GetDlgItem(settings_dialog,425)));
    SendMessage(settings_dialog,WM_ACTIVATE,WA_ACTIVE,0);
    CHECK(!IsWindowVisible(inputs) && !IsWindowVisible(GetDlgItem(settings_dialog,428)));
    snapshot(settings_dialog,"servers.bmp");
    HWND settings=settings_dialog;
    CHECK(local_count==1 && find_local(L"tinyasr-en-ru-uk")==local_models && !find_local(L"unknown"));
    CHECK(local_language(local_models,L"ru")==0 && local_language(local_models,L"en")==1);
    CHECK(local_language(local_models,L"ru-en")==2 && local_language(local_models,L"auto")==3);
    CHECK(local_language(local_models,L"uk")<0 && local_language(local_models,L"bogus")<0);
    CHECK(!local_download_size(local_models,L"uk") && !local_ready(local_models,L"uk"));
    CHECK(!local_installed(local_models));
    SendDlgItemMessage(settings,641,CB_SETCURSEL,1,0);
    SendMessage(settings,WM_COMMAND,MAKEWPARAM(641,CBN_SELCHANGE),0);
    CHECK(IsWindowVisible(GetDlgItem(settings,652)) && !IsWindowVisible(GetDlgItem(settings,201)));
    CHECK(!IsWindowVisible(GetDlgItem(settings,204)) && !IsDlgButtonChecked(settings,306));
    CHECK(SendDlgItemMessage(settings,652,CB_GETCOUNT,0,0)==1);
    CHECK(SendDlgItemMessage(settings,654,CB_GETCOUNT,0,0)==4);
    WCHAR auto_label[64];
    CHECK(SendDlgItemMessage(settings,654,CB_GETLBTEXTLEN,3,0)<(LRESULT)COUNT(auto_label));
    CHECK(SendDlgItemMessage(settings,654,CB_GETLBTEXT,3,(LPARAM)auto_label)>0);
    CHECK(!wcscmp(auto_label,L"Авто · RU / EN"));
    puts("PASS: exactly four modes, only Russian and English");
    CHECK(!IsWindowEnabled(GetDlgItem(settings,210)) && IsWindowEnabled(GetDlgItem(settings,656)));
    SendDlgItemMessage(settings,IDOK,BM_CLICK,0,0);
    CHECK(IsWindow(settings) && !local_installed(local_models));
    snapshot(settings,"local.bmp");
    CHECK(local_download_size(local_models,L"ru")==35337796);
    CHECK(local_download_size(local_models,L"ru-en")==39215792);
    CHECK(local_download_size(local_models,L"auto")==39215792);
    for (int i=2;i<=3;i++) {
        SendDlgItemMessage(settings,654,CB_SETCURSEL,i,0);
        SendMessage(settings,WM_COMMAND,MAKEWPARAM(654,CBN_SELCHANGE),0);
        WCHAR title[96]; GetDlgItemText(settings,656,title,COUNT(title));
        CHECK(wcsstr(title,L"39,2") && !local_installed(local_models));
        snapshot(settings,i==2?"mixed.bmp":"detect.bmp");
    }
    puts("PASS: fixed, bilingual and auto catalog sizes, selection does not fetch files");
    SendDlgItemMessage(settings,641,CB_SETCURSEL,0,0);
    SendMessage(settings,WM_COMMAND,MAKEWPARAM(641,CBN_SELCHANGE),0);
    CHECK(IsWindowVisible(GetDlgItem(settings,201)) && !IsWindowVisible(GetDlgItem(settings,652)));
    puts("PASS: local catalog, languages, offline defaults, missing pack and switch back without downloading");
    extern int test_cues(void);
    CHECK(test_cues());
    puts("PASS: PTT directly in settings, switch tabs, preview and sounds on, distinct bounded PCM cues");
    SendMessage(settings_dialog,WM_CLOSE,0,0);
    wcscpy(config.url,L"https://localhost/v1/audio/transcriptions");
    CHECK(history_add(L"Встречу перенесли на пятницу. Подготовить примеры и отправить участникам материалы.",170,TRUE));
    Sleep(25);
    CHECK(history_add(L"Напомни мне проверить результаты эксперимента после обеда.",5,FALSE));
    Sleep(25);
    CHECK(history_add(L"Итоги за неделю готовы. В отчёте осталось обновить два графика и добавить выводы.",8,FALSE));
    history_init();
    CHECK(entry_count==3 && entries[2].file && entries[1].words==7 && entries[0].seconds==8);
    WCHAR *text=history_text(1);
    CHECK(text && wcsstr(text,L"эксперимента"));
    free(text);
    home_update();
    snapshot(app,"history.bmp");
    CHECK(SetTimer(NULL,0,240,capture_menu));
    SendDlgItemMessage(app,619,BM_CLICK,0,0);
    puts("PASS: opened the actual More menu with keyboard-accessible items");
    CHECK(SetTimer(NULL,0,180,extras_test)); extras_show(app);
    SendDlgItemMessage(app,614,LB_SETCURSEL,1,0);
    SendDlgItemMessage(app,614,WM_KEYDOWN,VK_RETURN,0);
    pump();
    HWND details=GetWindow(app,GW_ENABLEDPOPUP);
    if (!details || !GetDlgItem(details,702)) details=FindWindow(L"#32770",NULL);
    CHECK(details && GetDlgItem(details,702));
    WCHAR full[200];
    GetDlgItemText(details,702,full,COUNT(full));
    CHECK(wcsstr(full,L"эксперимента"));
    SendMessage(details,WM_CLOSE,0,0);
    puts("PASS: full history viewer");
    SetDlgItemText(app,613,L"ПЯТНИЦУ"); pump(); pump();
    CHECK(SendDlgItemMessage(app,614,LB_GETCOUNT,0,0)==1);
    SetDlgItemText(app,613,L""); pump();
    puts("PASS: encrypted history reloaded, metadata and Cyrillic search");
    status(8,"Открываю микрофон");
    status(3,"Сбой записи");
    snapshot(overlay,"mic-error.bmp");
    RECT mic_bounds; GetClientRect(overlay,&mic_bounds);
    LPARAM access=MAKELPARAM(mic_bounds.right*3/4,mic_bounds.bottom/6);
    CHECK(privacy_opens==1);
    SendMessage(overlay,WM_LBUTTONDOWN,MK_LBUTTON,access);
    SendMessage(overlay,WM_LBUTTONUP,0,access);
    CHECK(!IsWindowVisible(overlay) && privacy_opens==2 && sound_opens==1);
    puts("PASS: microphone failure panel opens privacy settings only on click");
    status(1,"Говорите");
    status(5,"Договорились, что завтра проверим обновлённую версию распознавания речи и сравним результаты.");
    snapshot(overlay,"recording.bmp");
    status(7,"Превью · HTTP 503");
    snapshot(overlay,"preview-failure.bmp");
    status(2,"ASR · распознаю полную запись…");
    snapshot(overlay,"recognizing.bmp");
    status(4,"Готово");
    for (UINT dpi=120;dpi<=192;dpi+=dpi==120?24:48) {
        fixture_dpi=dpi;
        status(8,"Открываю микрофон");
        status(1,"Говорите");
        status(5,"Мы собираемся проверить распознавание в браузере и редакторе и посмотреть, остаётся ли самое последнее произнесённое слово в окне. Конец фразы.");
        RECT panel; GetClientRect(overlay,&panel);
        CHECK(panel.bottom==MulDiv(162,dpi,96));
        if (dpi==144) snapshot(overlay,"large-panel.bmp");
        CHECK(SendMessage(overlay,WM_MOUSEACTIVATE,0,0)==MA_NOACTIVATE);
        status(4,"Готово");
    }
    fixture_dpi=0;
    status(8,"Открываю микрофон");
    status(1,"Говорите");
    puts("PASS: overlay 125/150/200 percent layout and non-activation");
    Sleep(2400);
    snapshot(overlay,"silent.bmp");
    editor.enabled=TRUE;
    status(2,"ASR · распознаю полную запись…");
    CHECK(IsWindowVisible(overlay));
    status(6,"Сначала распознаём речь, потом проверяем пунктуацию.");
    status(2,"LLM · корректирую текст…");
    snapshot(overlay,"correcting.bmp");
    editor.enabled=FALSE;
    status(4,"Готово");
    config.options |= QUIET_MODE;
    status(1,"Говорите");
    CHECK(!IsWindowVisible(overlay));
    status(4,"Готово");
    config.options=INSERT_TEXT;
    puts("PASS: preview, ASR, editing overlay and quiet mode");
    STARTUPINFO si={0}; si.cb=sizeof si;
    PROCESS_INFORMATION pi;
    WCHAR command[]=L"desktop-test.exe editor";
    CHECK(CreateProcess(NULL,command,NULL,NULL,FALSE,0,NULL,NULL,&si,&pi));
    HWND target=NULL;
    for (int i=0;i<12 && !target;i++) { pump(); EnumWindows(find_editor,(LPARAM)&target); }
    CHECK(target);
    SetForegroundWindow(target); pump();
    select_target();
    CHECK(same_target());
    const char *line="Готовая расшифровка!";
    CHECK(ow_deliver(line,strlen(line),0)==1);
    pump(); pump();
    WCHAR value[100]={0};
    SendMessage(target,WM_GETTEXT,COUNT(value),(LPARAM)value);
    CHECK(!wcscmp(value,L"Готовая расшифровка!"));
    CHECK(OpenClipboard(NULL));
    HANDLE data=GetClipboardData(CF_UNICODETEXT);
    CHECK(data && !wcscmp(GlobalLock(data),value));
    GlobalUnlock(data); CloseClipboard();
    extras.learn=1;
    wcscpy(extras.prompts,L"desktop-test.exe = Keep case");
    CHECK(wcsstr(instructions_for(target),L"Keep case"));
    for (int attempt=0;attempt<2;attempt++) {
        SendMessage(target,WM_SETTEXT,0,(LPARAM)L"Виспер работает.");
        SendMessage(target,EM_SETSEL,16,16);
        monitor_correction(target,L"Виспер работает.");
        SendMessage(target,WM_SETTEXT,0,(LPARAM)L"Whisper работает.");
        learn_tick(); Sleep(1610); learn_tick();
    }
    char fixed[128]={0};
    CHECK(ow_rewrite("Виспер",strlen("Виспер"),fixed,sizeof fixed)>0 && !strcmp(fixed,"Whisper"));
    extras.learn=0; extras.prompts[0]=0;
    puts("PASS: focused native field learned a repeated replacement, custom prompt selected");
    PostMessage(target,WM_CLOSE,0,0);
    WaitForSingleObject(pi.hProcess,10000);
    CloseHandle(pi.hThread); CloseHandle(pi.hProcess);
    const char *fallback="В четверг проверю качество распознавания на длинной записи.";
    CHECK(ow_deliver(fallback,strlen(fallback),0)==2 && entry_count==5);
    config.options|=NO_HISTORY;
    CHECK(history_add(L"private",1,FALSE) && entry_count==5);
    config.options=INSERT_TEXT;
    CHECK(history_record(L"Проверить Whisper на сервере vLLM.",L"Проверить виспер на сервере ви эл эл эм",(Metrics){2200,2030,120,380,1,1}));
    history_init();
    WCHAR *original=history_raw(0);
    CHECK(original && !wcscmp(original,L"Проверить виспер на сервере ви эл эл эм") && entries[0].stats.llm==380 && entries[0].stats.changed);
    free(original);
    CHECK(SetTimer(NULL,0,180,style_test)); personalize(app);
    snapshot(app,"dark.bmp");
    CHECK(dark_theme());
    char out[160]={0};
    const char sample[]="Север тест, севера, СЕВЕР";
    CHECK(ow_rewrite(sample,strlen(sample),out,sizeof out)>0 && !strcmp(out,"ST, севера, Север"));
    CHECK(SetTimer(NULL,0,180,style_test)); personalize(app);
    CHECK(!dark_theme());
    puts("PASS: longest whole-word replacement, original and metrics round trip, dark and light");
    while (entry_count) CHECK(history_remove(0));
    history_init(); CHECK(entry_count==0);
    puts("PASS: Unicode clipboard, external edit paste, focus loss and history removal");
    char manifest[]="1.0.0\n81108a85958d1c330f3151235e23cd3a978216489057a244a3db79bda01b708d\n";
    BYTE digest[32]; WCHAR version[32]; BOOL newer=FALSE;
    CHECK(update_manifest(manifest,version,digest,&newer) && newer && digest[0]==0x81 && digest[31]==0x8d);
    manifest[0]='0'; CHECK(update_manifest(manifest,version,digest,&newer) && !newer);
    manifest[10]='z'; CHECK(!update_manifest(manifest,version,digest,&newer));
    CHECK(!update_manifest("https://test.invalid/file",version,digest,&newer));
    puts("PASS: fixed-origin update manifest, version ordering and malformed data");
    BYTE pcm[64000]={0},restored[64000]={0};
    CHECK(!speech_window(pcm,sizeof pcm));
    for (size_t i=0;i<sizeof pcm;i++) pcm[i]=(BYTE)(i%241);
    extras.recovery=1;
    ow_snapshot(pcm,sizeof pcm);
    recovery_init();
    CHECK(recovery_available());
    wcscpy(config.url,L"https://another.invalid/v1");
    CHECK(!recovery_files(FALSE));
    wcscpy(config.url,L"https://localhost/v1/audio/transcriptions");
    CHECK(recovery_files(FALSE)==1);
    CHECK(ow_dequeue(restored,sizeof restored)==sizeof pcm && !memcmp(pcm,restored,sizeof pcm));
    ow_settle(1);
    CHECK(!recovery_available());
    recovery_cancel();
    puts("PASS: silence VAD, DPAPI snapshot recovery, wrong server rejected and success removed backup");
    ow_close();
    return 0;
}
