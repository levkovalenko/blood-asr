#include "platform.h"
#include "routes.h"
#include <wincred.h>
#include <commctrl.h>

Settings config, editor;
HWND settings_dialog;
static int loading;
// Keep the v0.2.1 credential IDs and Run value across the rename. Saving
// settings refreshes the existing startup path without adding a second entry.
static WCHAR editor_ids[][48]={L"OpenWhisprLite/editor-v1",L"BloodASR/work-editor",L"BloodASR/study-editor"};
static WCHAR vault_ids[][48]={L"OpenWhisprLite/remote-v1",L"BloodASR/work-asr",L"BloodASR/study-asr"};
static DWORD profile,previous;
static const WCHAR prefs[]=L"Software\\BloodASR";
static Settings probe;
static BOOL probing,committed;
#define vault_id vault_ids[profile]
#define editor_id editor_ids[profile]
static const WCHAR *profile_names[]={L"Основной",L"Работа",L"Учёба"};
const WCHAR *profile_label(void) { return profile_names[profile]; }

// Windows 10+ allows 5 * 512 bytes (the MinGW macro still uses the old 512 limit).
_Static_assert(sizeof(Settings) <= 5 * 512, "credential too large");

BOOL parse_url(const Settings *s, Endpoint *ep) {
    URL_COMPONENTS c = {0};
    c.dwStructSize = sizeof(c);
    c.lpszHostName = ep->host;
    c.dwHostNameLength = COUNT(ep->host);
    c.lpszUrlPath = ep->path;
    c.dwUrlPathLength = COUNT(ep->path);
    if (wcspbrk(s->url, L" \r\n\t#?@\\") ||
        !WinHttpCrackUrl(s->url, 0, 0, &c) || !c.dwHostNameLength || !c.nPort ||
        !c.dwUrlPathLength || ep->path[0] != L'/' || !ep->path[1]) return FALSE;
    ep->port = c.nPort;
    ep->https = c.nScheme == INTERNET_SCHEME_HTTPS;
    return ep->https || (c.nScheme == INTERNET_SCHEME_HTTP && s->plain_http);
}

static BOOL valid(const Settings *s) {
    Endpoint ep;
    if (s->url[COUNT(s->url)-1] || s->key[COUNT(s->key)-1] ||
        s->model[COUNT(s->model)-1] || s->language[COUNT(s->language)-1]) return FALSE;
    for (const WCHAR *p = s->key; *p; ++p) if (*p < 33 || *p > 126) return FALSE;
    return *s->model && !wcspbrk(s->model, L"\r\n\t") &&
           !wcspbrk(s->language, L" \r\n\t") && parse_url(s, &ep);
}

static const WCHAR run_path[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
static const WCHAR run_name[] = L"OpenWhisprLite";
static BOOL startup_enabled(void) {
    DWORD bytes = 0;
    return RegGetValueW(HKEY_CURRENT_USER, run_path, run_name, RRF_RT_REG_SZ,
                        NULL, NULL, &bytes) == ERROR_SUCCESS;
}

static BOOL set_startup(BOOL enable) {
    if (!enable) {
        if (!startup_enabled()) return TRUE;
        return RegDeleteKeyValueW(HKEY_CURRENT_USER, run_path, run_name) == ERROR_SUCCESS;
    }
    WCHAR path[260], command[261];
    DWORD len = GetModuleFileNameW(NULL, path, COUNT(path));
    if (!len || len + 15 > 260) return FALSE;
    swprintf(command, COUNT(command), L"\"%ls\" --background", path);
    return RegSetKeyValueW(HKEY_CURRENT_USER, run_path, run_name, REG_SZ, command,
                (DWORD)((wcslen(command)+1)*sizeof(WCHAR))) == ERROR_SUCCESS;
}

static BOOL read_one(WCHAR *id, Settings *dest) {
    PCREDENTIALW saved = NULL;
    if (!CredReadW(id, CRED_TYPE_GENERIC, 0, &saved)) return FALSE;
    if (saved->CredentialBlobSize == sizeof *dest)
        memcpy(dest, saved->CredentialBlob, sizeof *dest);
    SecureZeroMemory(saved->CredentialBlob, saved->CredentialBlobSize);
    CredFree(saved);
    if (valid(dest)) return TRUE;
    SecureZeroMemory(dest, sizeof *dest);
    return FALSE;
}

static BOOL load_profile(void) {
    SecureZeroMemory(&config,sizeof config);
    SecureZeroMemory(&editor,sizeof editor);
    read_one(editor_id, &editor);
    if (read_one(vault_id, &config)) return TRUE;
    wcscpy(config.model, L"openai/whisper-large-v3-turbo");
    wcscpy(config.language, L"ru");
    config.enabled = TRUE;
    config.options = INSERT_TEXT;
    return FALSE;
}

BOOL load_settings(void) {
    DWORD bytes=sizeof profile;
    if (RegGetValue(HKEY_CURRENT_USER,prefs,L"Profile",RRF_RT_REG_DWORD,NULL,&profile,&bytes)!=ERROR_SUCCESS || profile>=3) profile=0;
    return load_profile();
}

static BOOL write_one(WCHAR *id, Settings *s) {
    if (!*s->url) return CredDeleteW(id, CRED_TYPE_GENERIC, 0) || GetLastError() == ERROR_NOT_FOUND;
    CREDENTIALW item = {0};
    item.Type = CRED_TYPE_GENERIC;
    item.TargetName = id;
    item.UserName = L"dictation";
    item.Persist = CRED_PERSIST_LOCAL_MACHINE;
    item.CredentialBlob = (LPBYTE)s;
    item.CredentialBlobSize = sizeof *s;
    return CredWriteW(&item, 0);
}

static BOOL read_fields(HWND dlg, int base, Settings *s, BOOL lookup) {
    Settings *prior = base == 200 ? &config : &editor;
    GetDlgItemText(dlg, base+1, s->url, COUNT(s->url));
    GetDlgItemText(dlg, base+2, s->model, COUNT(s->model));
    GetDlgItemText(dlg, base+4, s->key, COUNT(s->key));
    s->enabled = IsDlgButtonChecked(dlg, base+6);
    s->plain_http = IsDlgButtonChecked(dlg, base+8);
    if (base == 200) {
        GetDlgItemText(dlg, 203, s->language, COUNT(s->language));
        if (IsDlgButtonChecked(dlg, 207)) s->options |= INSERT_TEXT;
        if (!IsDlgButtonChecked(dlg,402)) s->options |= QUIET_MODE;
        if (!IsDlgButtonChecked(dlg,426)) s->options |= MUTE_CUES;
        if (!IsDlgButtonChecked(dlg,403)) s->options |= NO_HISTORY;
    } else if (!lookup && !s->enabled && !*s->url && !*s->key) {
        SecureZeroMemory(s, sizeof *s);
        return TRUE;
    }
    if (!normalize(s->url, COUNT(s->url), base)) return FALSE;
    if (IsDlgButtonChecked(dlg, base+5)) SecureZeroMemory(s->key, sizeof s->key);
    else if (!*s->key && !wcscmp(prior->url, s->url)) wcscpy(s->key, prior->key);
    if (lookup) {
        wcscpy(s->model, L"catalog");
        if (!catalog_url(s->url, base)) return FALSE;
    }
    return valid(s);
}

static void page(HWND dlg,BOOL servers);
static BOOL save(HWND dlg) {
    Settings a = {0}, b = {0};
    BOOL ok = FALSE;
    const WCHAR *warning = NULL;
    if (!read_fields(dlg, 200, &a, FALSE) || !read_fields(dlg, 300, &b, FALSE)) {
        page(dlg,TRUE);
        warning = L"Проверьте адреса, модели и ключи. Для HTTP нужно отдельное разрешение. "
                  L"Чтобы отключить LLM без настройки, очистите её адрес и ключ.";
    } else if (failed_count() && (profile!=previous || wcscmp(a.url,config.url) || wcscmp(b.url,editor.url))) {
        warning=L"Перед сменой сервера повторите отправку или удалите звук через меню в трее.";
    } else if (!write_one(vault_id, &a)) {
        warning = L"Не удалось сохранить настройки ASR в диспетчере учётных данных.";
    } else if (!write_one(editor_id, &b)) {
        write_one(vault_id, &config);
        warning = L"Не удалось сохранить параметры LLM.";
    } else if (RegSetKeyValue(HKEY_CURRENT_USER,prefs,L"Profile",REG_DWORD,&profile,sizeof profile)!=ERROR_SUCCESS ||
               !set_startup(IsDlgButtonChecked(dlg, 401))) {
        RegSetKeyValue(HKEY_CURRENT_USER,prefs,L"Profile",REG_DWORD,&previous,sizeof previous);
        write_one(vault_id, &config);
        write_one(editor_id, &editor);
        warning = L"Не удалось изменить автозапуск. Проверьте права и длину пути к приложению.";
    } else {
        if (!save_microphone(dlg)) MessageBox(dlg,L"Не удалось сохранить выбор микрофона.",TITLE,MB_ICONWARNING);
        if (a.options & (MUTE_CUES|QUIET_MODE)) stop_cues();
        config = a;
        editor = b;
        committed=TRUE;
        ok = TRUE;
    }
    SecureZeroMemory(&a, sizeof a);
    SecureZeroMemory(&b, sizeof b);
    if (warning) MessageBox(dlg, warning, TITLE, MB_ICONWARNING);
    return ok;
}

static void populate(HWND dlg, int base, const Settings *s) {
    SendDlgItemMessage(dlg, base+1, EM_SETLIMITTEXT, COUNT(s->url)-1, 0);
    SendDlgItemMessage(dlg, base+2, CB_LIMITTEXT, COUNT(s->model)-1, 0);
    SendDlgItemMessage(dlg, base+4, EM_SETLIMITTEXT, COUNT(s->key)-1, 0);
    SendDlgItemMessage(dlg,base+2,CB_RESETCONTENT,0,0);
    SetDlgItemText(dlg,base+4,L"");
    CheckDlgButton(dlg,base+5,FALSE);
    SendDlgItemMessage(dlg,base+4,EM_SETCUEBANNER,TRUE,(LPARAM)L"");
    SetDlgItemText(dlg, base+1, s->url);
    SendDlgItemMessage(dlg, base+1, EM_SETCUEBANNER, TRUE, (LPARAM)L"https://server/v1");
    SetDlgItemText(dlg, base+2, s->model);
    if (*s->key) SendDlgItemMessage(dlg, base+4, EM_SETCUEBANNER, TRUE,
        (LPARAM)L"Сохранён для прежнего адреса");
    EnableWindow(GetDlgItem(dlg, base+5), *s->key != 0);
    CheckDlgButton(dlg, base+6, s->enabled);
    CheckDlgButton(dlg, base+8, s->plain_http);
}

static void stop_lookup(HWND dlg) {
    KillTimer(dlg, 15);
    cancel_models();
    probing=FALSE;
    SecureZeroMemory(&probe,sizeof probe);
    EnableWindow(GetDlgItem(dlg,210),TRUE);
    EnableWindow(GetDlgItem(dlg,310),TRUE);
    loading = 0;
    EnableWindow(GetDlgItem(dlg, 209), TRUE);
    EnableWindow(GetDlgItem(dlg, 309), TRUE);
}

static void check_server(HWND dlg,int base) {
    if (loading) return;
    if (!read_fields(dlg,base,&probe,FALSE) || !*probe.url || !*probe.model) {
        SecureZeroMemory(&probe,sizeof probe);
        SetDlgItemText(dlg,410,L"Проверьте адрес и модель для теста.");
        return;
    }
    probing=TRUE;
    loading=base;
    EnableWindow(GetDlgItem(dlg,210),FALSE); EnableWindow(GetDlgItem(dlg,310),FALSE);
    EnableWindow(GetDlgItem(dlg,209),FALSE); EnableWindow(GetDlgItem(dlg,309),FALSE);
    SetDlgItemText(dlg,410,base==200?L"Отправляю секунду тишины…":L"Отправляю тестовую фразу…");
    send_command(base==200?26:27);
    SetTimer(dlg,15,75,NULL);
}
const Settings *probe_settings(BOOL asr) {
    return probing && loading==(asr?200:300)?&probe:NULL;
}
static void query(HWND dlg, int base) {
    Settings s = {0};
    if (!read_fields(dlg, base, &s, TRUE)) {
        SetDlgItemText(dlg, 410, L"Укажите сервер или URL /v1. Для HTTP включите разрешение.");
    } else if (!load_models(&s)) {
        SetDlgItemText(dlg, 410, L"Повторите запрос позже или введите имя модели вручную.");
    } else {
        loading = base;
        EnableWindow(GetDlgItem(dlg, 209), FALSE);
        EnableWindow(GetDlgItem(dlg, 309), FALSE);
        SetDlgItemText(dlg, 410, L"Запрашиваю список моделей…");
        SetTimer(dlg, 15, 75, NULL);
    }
    SecureZeroMemory(&s, sizeof s);
}

void ow_models(int code, const char *names, size_t len) {
    HWND dlg = settings_dialog;
    if (!dlg || !loading) return;
    if (probing) {
        WCHAR value[160];
        const WCHAR *service=loading==200?L"ASR":L"LLM";
        if (code==200 && len) swprintf(value,COUNT(value),L"%ls отвечает. Формат ответа подходит.",service);
        else if (code==200) swprintf(value,COUNT(value),L"%ls · HTTP 200, неожиданный формат ответа",service);
        else if (code) swprintf(value,COUNT(value),L"%ls · HTTP %d. Проверьте адрес, ключ и модель.",service,code);
        else swprintf(value,COUNT(value),L"%ls · нет связи. Проверьте адрес и сеть.",service);
        stop_lookup(dlg);
        SetDlgItemText(dlg,410,value);
        return;
    }
    HWND combo = GetDlgItem(dlg, loading + 2);
    stop_lookup(dlg);
    int n = 0;
    WCHAR *items = wide(names, len, &n);
    if (!items) {
        WCHAR status[190];
        if (code > 0) swprintf(status, COUNT(status),
            L"Список моделей недоступен (HTTP %d). Введите имя вручную.", code);
        else wcscpy(status, L"Нет связи с сервером. Проверьте адрес или укажите модель вручную.");
        SetDlgItemText(dlg, 410, status);
        return;
    }
    WCHAR old[160];
    GetWindowText(combo, old, COUNT(old));
    SendMessage(combo, CB_RESETCONTENT, 0, 0);
    for (WCHAR *p = items; p && *p; ) {
        WCHAR *next = wcschr(p, L'\n');
        if (next) *next++ = 0;
        SendMessage(combo, CB_ADDSTRING, 0, (LPARAM)p);
        p = next;
    }
    free(items);
    int found = *old ? (int)SendMessage(combo, CB_FINDSTRINGEXACT, -1, (LPARAM)old) : -1;
    SendMessage(combo, CB_SETCURSEL, found < 0 ? 0 : found, 0);
    SetDlgItemText(dlg, 410, L"Список получен. Проверьте имя модели перед сохранением.");
    SetFocus(combo);
    SendMessage(combo, CB_SHOWDROPDOWN, TRUE, 0);
}

static BOOL testing;
static int max_level;
static DWORD started;

static void end_test(HWND dlg) {
    if (!testing) return;
    KillTimer(dlg,26);
    stop_capture();
    testing=FALSE;
    EnableWindow(GetDlgItem(dlg,420),TRUE);
    SendDlgItemMessage(dlg,422,PBM_SETPOS,0,0);
    SetDlgItemText(dlg,421,L"Проверить микрофон");
    SetDlgItemText(dlg,410,max_level>1 ? L"Сигнал есть. Можно диктовать." :
        L"Тишина. Выберите другой микрофон или проверьте уровень входа Windows.");
}

static void test_level(HWND dlg) {
    if (testing) { end_test(dlg); return; }
    if (!test_microphone(dlg)) {
        WCHAR msg[256];
        microphone_failure(msg,COUNT(msg));
        SetDlgItemText(dlg,410,msg);
        return;
    }
    testing=TRUE;
    max_level=0;
    started=GetTickCount();
    EnableWindow(GetDlgItem(dlg,420),FALSE);
    SetDlgItemText(dlg,410,L"Скажите пару слов. Проверка завершится через 5 секунд.");
    SetDlgItemText(dlg,421,L"Остановить");
    SetTimer(dlg,26,60,NULL);
}

static void check_level(HWND dlg) {
    if (!testing) return;
    uint8_t frames[25600];
    int bytes=ow_capture(0,frames,sizeof frames);
    SecureZeroMemory(frames,sizeof frames);
    if (bytes<0) {
        end_test(dlg);
        SetDlgItemText(dlg,410,L"Микрофон не передаёт звук. Выберите другое устройство.");
        return;
    }
    int input=audio_level();
    max_level=max(max_level,input);
    SendDlgItemMessage(dlg,422,PBM_SETPOS,input,0);
    if (GetTickCount()-started>=5000) end_test(dlg);
}

static void fill_profile(HWND dlg) {
        CheckDlgButton(dlg,403,!(config.options & NO_HISTORY));
        EnableWindow(GetDlgItem(dlg,206),!(config.options & QUIET_MODE));
        EnableWindow(GetDlgItem(dlg,426),!(config.options & QUIET_MODE));
        populate(dlg, 200, &config);
        populate(dlg, 300, &editor);
        SendDlgItemMessage(dlg, 203, EM_SETLIMITTEXT, COUNT(config.language)-1, 0);
        SetDlgItemText(dlg, 203, config.language);
        CheckDlgButton(dlg, 207, !!(config.options & INSERT_TEXT));
        CheckDlgButton(dlg,402,!(config.options & QUIET_MODE));
        CheckDlgButton(dlg,426,!(config.options & MUTE_CUES));
}

static BOOL services;
static void page(HWND dlg,BOOL servers) {
    services=servers;
    for (HWND h=GetWindow(dlg,GW_CHILD);h;h=GetWindow(h,GW_HWNDNEXT)) {
        int id=GetDlgCtrlID(h);
        if (id==1 || id==2 || id==410 || id==423 || id==430 || id==431 || id==600) continue;
        BOOL server=(id>=200 && id<400 && id!=206 && id!=207) || (id>=641 && id<=650);
        ShowWindow(h,server==servers?SW_SHOWNA:SW_HIDE);
    }
    InvalidateRect(GetDlgItem(dlg,430),NULL,FALSE);
    InvalidateRect(GetDlgItem(dlg,431),NULL,FALSE);
}
static INT_PTR CALLBACK procedure(HWND dlg, UINT msg, WPARAM w, LPARAM l) {
    (void)l;
    if (msg==WM_NOTIFY && style_check(dlg,l)) return TRUE;
    if (msg == WM_INITDIALOG) {
        style_dialog(dlg);
        list_microphones(dlg);
        SetDlgItemText(dlg,405,shortcut_label);
        WCHAR hold[160]; hold_label(hold,COUNT(hold));
        SetDlgItemText(dlg,425,hold);
        previous=profile; committed=FALSE;
        for (int i=0;i<3;i++) SendDlgItemMessage(dlg,423,CB_ADDSTRING,0,(LPARAM)profile_names[i]);
        SendDlgItemMessage(dlg,423,CB_SETCURSEL,profile,0);
        EnableWindow(GetDlgItem(dlg,423),!failed_count());
        fill_profile(dlg);
        CheckDlgButton(dlg, 401, startup_enabled());
        page(dlg,FALSE);
        if (!*config.url) SetDlgItemText(dlg,410,L"Сначала укажите адрес ASR на вкладке «Серверы и модели».");
        return TRUE;
    }
    if (theme_dialog(msg,w)) return theme_dialog(msg,w);
    if (msg==WM_DRAWITEM) { style_button((DRAWITEMSTRUCT *)l,w==IDOK || w==(services?431:430)); return TRUE; }
    if (msg==WM_TIMER && w==26) { check_level(dlg); return TRUE; }
    if (msg == WM_COMMAND) {
        int id = LOWORD(w);
        if (id==430 || id==431) {
            if (services!=(id==431)) { end_test(dlg); page(dlg,id==431); }
            return TRUE;
        }
        if (id==423 && HIWORD(w)==CBN_SELCHANGE) {
            int next=(int)SendDlgItemMessage(dlg,423,CB_GETCURSEL,0,0);
            if (next>=0 && next<3 && !failed_count()) {
                stop_lookup(dlg);
                profile=(DWORD)next;
                load_profile();
                fill_profile(dlg);
                SetDlgItemText(dlg,410,L"Выбран другой профиль. Нажмите «Сохранить» для переключения.");
            }
            return TRUE;
        }
        if ((id==210 || id==310) && HIWORD(w)==BN_CLICKED) { check_server(dlg,id-10); return TRUE; }
        if (id==421 && HIWORD(w)==BN_CLICKED) { test_level(dlg); return TRUE; }
        if (id==405 && HIWORD(w)==BN_CLICKED) choose_key(dlg);
        if (id==425 && HIWORD(w)==BN_CLICKED) choose_hold(dlg);
        if (id==427 && HIWORD(w)==BN_CLICKED) {
            reset_panel(); CheckDlgButton(dlg,402,TRUE);
            EnableWindow(GetDlgItem(dlg,206),TRUE);
            EnableWindow(GetDlgItem(dlg,426),TRUE);
            SetDlgItemText(dlg,410,L"Панель вернётся в правый нижний угол.");
        }
        if (id==IDOK || id==IDCANCEL) end_test(dlg);
        if (id==402) {
            BOOL show=IsDlgButtonChecked(dlg,402);
            EnableWindow(GetDlgItem(dlg,206),show);
            EnableWindow(GetDlgItem(dlg,426),show);
            SetDlgItemText(dlg,410,show?L"":L"В скрытом режиме нет панели, звуков и запросов превью. Ошибки остаются видны.");
        }
        if ((id == 201 || id == 301) && HIWORD(w) == EN_CHANGE)
            CheckDlgButton(dlg, id+7, BST_UNCHECKED);
        if (loading && ((HIWORD(w) == EN_CHANGE && (id == loading+1 || id == loading+4)) ||
                        id == loading+5 || id == loading+8)) {
            stop_lookup(dlg);
            SetDlgItemText(dlg, 410, L"Данные изменились. Обновите список.");
        }
        if (id == 209 || id == 309) query(dlg, id-9);
        if (id == IDCANCEL || (id == IDOK && save(dlg))) DestroyWindow(dlg);
    }
    if (msg == WM_CLOSE) { DestroyWindow(dlg); return TRUE; }
    if (msg == WM_DESTROY) { end_test(dlg); stop_lookup(dlg); if (!committed && profile!=previous) { profile=previous; load_profile(); } settings_dialog = NULL; home_update(); }
    return FALSE;
}

BOOL edit_settings(void) {
    if (!settings_dialog) settings_dialog = CreateDialog(GetModuleHandle(NULL), MAKEINTRESOURCE(101), NULL, procedure);
    if (!settings_dialog) {
        startup_error(L"Не удалось открыть настройки.", "create-settings", GetLastError());
        return FALSE;
    }
    ShowWindow(settings_dialog, IsIconic(settings_dialog) ? SW_RESTORE : SW_SHOW);
    if (!IsWindowVisible(settings_dialog))
        SetWindowPos(settings_dialog, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW);
    SetForegroundWindow(settings_dialog);
    return TRUE;
}

int ow_preview(void) { return config.enabled && !(config.options & QUIET_MODE); }

uint64_t ow_option(int which, char *out, size_t cap) {
    const WCHAR *value = which==6?command_source():which==7?(export_format()==4?L"speakers":L""):which==5?instructions_for(result_window()):which==3?probe.model:which==4?probe.language:which == 2 ? (editor.enabled ? editor.model : L"") :
        which == 1 ? config.language : (*config.url ? config.model : L"");
    int n = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, value, -1, out, (int)cap, NULL, NULL);
    return n > 0 ? (uint64_t)n - 1 : 0;
}
