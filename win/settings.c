#include "platform.h"
#include "routes.h"
#include "local.h"
#include <wincred.h>
#include <commctrl.h>
#include <shellapi.h>
#include <dbt.h>

Settings config, editor;
HWND settings_dialog;
static int loading;
// Keep the v0.2.1 credential IDs and Run value across the rename. Saving
// settings refreshes the existing startup path without adding a second entry.
static WCHAR editor_ids[][48]={L"OpenWhisprLite/editor-v1",L"BloodASR/work-editor",L"BloodASR/study-editor"};
static WCHAR vault_ids[][48]={L"OpenWhisprLite/remote-v1",L"BloodASR/work-asr",L"BloodASR/study-asr"};
static DWORD profile,previous;
static const WCHAR prefs[]=L"Software\\BloodASR";
static Settings probe, remote;
typedef struct {
    DWORD active,edit,preview,options;
    WCHAR model[64],lang[16];
} LocalPrefs;
static LocalPrefs local;
static DWORD server_edit;
static const WCHAR *local_ids[]={L"LocalMainV1",L"LocalWorkV1",L"LocalStudyV1"};
static BOOL choosing_local(HWND dlg) { return SendDlgItemMessage(dlg,641,CB_GETCURSEL,0,0)==1; }
static const LocalModel *selected_model(HWND dlg) {
    size_t i=(size_t)SendDlgItemMessage(dlg,652,CB_GETCURSEL,0,0);
    return i<local_count?&local_models[i]:NULL;
}
static const WCHAR *selected_language(HWND dlg) {
    const LocalModel *m=selected_model(dlg);
    size_t i=(size_t)SendDlgItemMessage(dlg,654,CB_GETCURSEL,0,0);
    return m && i<m->language_count ? m->languages[i].code : L"";
}
static void local_config(Settings *dest,const LocalModel *m,const WCHAR *language) {
    SecureZeroMemory(dest,sizeof *dest);
    if (!m || local_language(m,language)<0) return;
    swprintf(dest->url,COUNT(dest->url),L"local:%ls/%ls",m->id,language);
    wcscpy(dest->model,m->id);
    wcscpy(dest->language,language);
}
static int managing=-1;
static void package_status(HWND dlg);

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
    SecureZeroMemory(&remote,sizeof remote);
    SecureZeroMemory(&editor,sizeof editor);
    read_one(editor_id, &editor);
    server_edit=editor.enabled;
    if (!read_one(vault_id,&remote)) {
        wcscpy(remote.model,L"openai/whisper-large-v3-turbo");
        wcscpy(remote.language,L"ru");
        remote.enabled=TRUE;
        remote.options=INSERT_TEXT;
    }
    config=remote;
    DWORD size=sizeof local;
    local=(LocalPrefs){0};
    LONG r=RegGetValue(HKEY_CURRENT_USER,prefs,local_ids[profile],RRF_RT_REG_BINARY,NULL,&local,&size);
    if (r==ERROR_FILE_NOT_FOUND || r==ERROR_PATH_NOT_FOUND) return !!*config.url;
    // A damaged local preference must never silently select an old network endpoint.
    if (r!=ERROR_SUCCESS || size!=sizeof local || local.model[COUNT(local.model)-1] ||
        local.lang[COUNT(local.lang)-1]) local=(LocalPrefs){.active=1};
    // Retired local mode in 0.7.0/0.7.1. Preserve the package and offline
    // preference without requiring a detector download or editing server settings.
    if (!wcscmp(local.model,L"tinyasr-en-ru-uk") && !wcscmp(local.lang,L"uk"))
        wcscpy(local.lang,L"ru");
    if (local.active) {
        const LocalModel *m=find_local(local.model);
        local_config(&config,m,local.lang);
        config.enabled=local.preview;
        config.options=local.options;
        editor.enabled=local.edit && *editor.url;
        return !!*config.url && local_ready(m,config.language);
    }
    return !!*config.url;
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
    Settings *prior = base == 200 ? &remote : &editor;
    GetDlgItemText(dlg, base+1, s->url, COUNT(s->url));
    GetDlgItemText(dlg, base+2, s->model, COUNT(s->model));
    GetDlgItemText(dlg, base+4, s->key, COUNT(s->key));
    s->enabled = IsDlgButtonChecked(dlg, base+6);
    s->plain_http = IsDlgButtonChecked(dlg, base+8);
    if (base == 200) {
        GetDlgItemText(dlg, 203, s->language, COUNT(s->language));
        if (!lookup && choosing_local(dlg)) {
            const LocalModel *m=selected_model(dlg);
            const WCHAR *lang=selected_language(dlg);
            if (!local_ready(m,lang)) return FALSE;
            local_config(s,m,lang);
            s->enabled=IsDlgButtonChecked(dlg,206);
        }
        if (IsDlgButtonChecked(dlg, 207)) s->options |= INSERT_TEXT;
        if (!IsDlgButtonChecked(dlg,402)) s->options |= QUIET_MODE;
        if (!IsDlgButtonChecked(dlg,426)) s->options |= MUTE_CUES;
        if (!IsDlgButtonChecked(dlg,403)) s->options |= NO_HISTORY;
    } else if (!lookup && !s->enabled && !*s->url && !*s->key) {
        SecureZeroMemory(s, sizeof *s);
        return TRUE;
    }
    if (base==200 && !lookup && choosing_local(dlg)) return TRUE;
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
    if (managing>=0) return FALSE;
    Settings a={0}, b={0};
    BOOL offline=choosing_local(dlg);
    if (offline && !local_ready(selected_model(dlg),selected_language(dlg))) {
        page(dlg,TRUE);
        SetDlgItemText(dlg,410,L"Сначала скачайте файлы выбранного режима.");
        return FALSE;
    }
    if (!read_fields(dlg,200,&a,FALSE) || !read_fields(dlg,300,&b,FALSE)) {
        page(dlg,TRUE);
        SetDlgItemText(dlg,410,L"Проверьте адрес, ключ, модель и разрешение HTTP для включённых серверов.");
        goto fail;
    }
    if (failed_count() && (profile!=previous || wcscmp(a.url,config.url) ||
        wcscmp(b.url,editor.url) || b.enabled!=editor.enabled)) {
        MessageBox(dlg,L"Перед сменой сервиса повторите обработку или удалите звук через трей.",TITLE,MB_ICONWARNING);
        goto fail;
    }
    LocalPrefs next=local;
    next.active=offline;
    DWORD use_editor=b.enabled;
    if (offline) {
        wcscpy(next.model,a.model); wcscpy(next.lang,a.language);
        next.preview=a.enabled; next.options=a.options;
        next.edit=b.enabled; b.enabled=server_edit && *b.url;
    } else if (wcscmp(b.url,editor.url)) {
        // A newly configured remote editor needs fresh opt-in for local speech.
        next.edit=FALSE;
    }
    BOOL old_start=startup_enabled();
    if ((!offline && !write_one(vault_id,&a)) || !write_one(editor_id,&b) ||
        !set_startup(IsDlgButtonChecked(dlg,401)) ||
        RegSetKeyValue(HKEY_CURRENT_USER,prefs,L"Profile",REG_DWORD,&profile,sizeof profile)!=ERROR_SUCCESS ||
        RegSetKeyValue(HKEY_CURRENT_USER,prefs,local_ids[profile],REG_BINARY,&next,sizeof next)!=ERROR_SUCCESS) {
        if (!offline) write_one(vault_id,&remote);
        DWORD active=editor.enabled;
        editor.enabled=server_edit;
        write_one(editor_id,&editor);
        editor.enabled=active;
        set_startup(old_start);
        RegSetKeyValue(HKEY_CURRENT_USER,prefs,L"Profile",REG_DWORD,&previous,sizeof previous);
        MessageBox(dlg,L"Не удалось сохранить профиль. Проверьте права, автозапуск и диспетчер учётных данных.",TITLE,MB_ICONWARNING);
        goto fail;
    }
    if (!save_microphone(dlg)) MessageBox(dlg,L"Не удалось сохранить выбор микрофона.",TITLE,MB_ICONWARNING);
    if (a.options & (MUTE_CUES|QUIET_MODE)) stop_cues();
    if (!offline) { remote=a; local_release(TRUE); }
    local=next; server_edit=b.enabled;
    config=a; editor=b; editor.enabled=use_editor;
    committed=TRUE;
fail:
    SecureZeroMemory(&a,sizeof a);
    SecureZeroMemory(&b,sizeof b);
    return committed;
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
    if (IsWindow(dlg) && choosing_local(dlg)) package_status(dlg);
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

// Unpackaged desktop apps share a Windows microphone switch. Only navigate
// on explicit user action. The application never writes to the privacy store.
void open_mic_settings(HWND owner,BOOL privacy) {
    const WCHAR *uri=privacy?L"ms-settings:privacy-microphone":L"ms-settings:sound";
#ifdef BLOOD_NETWORK_FIXTURE
    extern BOOL test_open_settings(HWND,const WCHAR *);
    BOOL launched=test_open_settings(owner,uri);
#else
    SHELLEXECUTEINFOW info={0};
    info.cbSize=sizeof info;
    info.hwnd=owner;
    info.fMask=SEE_MASK_FLAG_NO_UI|SEE_MASK_NOASYNC;
    info.lpVerb=L"open";
    info.lpFile=uri;
    info.nShow=SW_SHOWNORMAL;
    BOOL launched=ShellExecuteExW(&info);
#endif
    if (!launched) {
        WCHAR msg[256];
        swprintf(msg,COUNT(msg),L"Не удалось открыть параметры Windows.\nНажмите Win + R, введите %ls и нажмите Enter.",uri);
        MessageBox(owner,msg,TITLE,MB_OK|MB_ICONINFORMATION|MB_SETFOREGROUND);
    }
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

static void languages(HWND dlg,const WCHAR *prefer);
static void fill_profile(HWND dlg) {
        CheckDlgButton(dlg,403,!(config.options & NO_HISTORY));
        EnableWindow(GetDlgItem(dlg,206),!(config.options & QUIET_MODE));
        EnableWindow(GetDlgItem(dlg,426),!(config.options & QUIET_MODE));
        populate(dlg, 200, &remote);
        CheckDlgButton(dlg,206,config.enabled);
        SendDlgItemMessage(dlg,641,CB_SETCURSEL,local.active?1:0,0);
        size_t selected=0;
        for (size_t i=0;i<local_count;i++) if (!wcscmp(local.model,local_models[i].id)) selected=i;
        SendDlgItemMessage(dlg,652,CB_SETCURSEL,selected,0);
        languages(dlg,*local.lang?local.lang:remote.language);
        populate(dlg, 300, &editor);
        SendDlgItemMessage(dlg, 203, EM_SETLIMITTEXT, COUNT(config.language)-1, 0);
        SetDlgItemText(dlg, 203, remote.language);
        CheckDlgButton(dlg, 207, !!(config.options & INSERT_TEXT));
        CheckDlgButton(dlg,402,!(config.options & QUIET_MODE));
        CheckDlgButton(dlg,426,!(config.options & MUTE_CUES));
}

static BOOL services;
static void languages(HWND dlg,const WCHAR *prefer) {
    const LocalModel *m=selected_model(dlg);
    SendDlgItemMessage(dlg,654,CB_RESETCONTENT,0,0);
    if (!m) return;
    for (size_t i=0;i<m->language_count;i++)
        SendDlgItemMessage(dlg,654,CB_ADDSTRING,0,(LPARAM)m->languages[i].label);
    int index=local_language(m,prefer);
    SendDlgItemMessage(dlg,654,CB_SETCURSEL,index<0?0:index,0);
}

static void package_status(HWND dlg) {
    const LocalModel *m=selected_model(dlg);
    if (!m || !services || !choosing_local(dlg)) return;
    const WCHAR *lang=selected_language(dlg);
    int index=local_language(m,lang);
    BOOL detect=index>=0 && m->languages[index].detect;
    BOOL installed=local_ready(m,lang), busy=managing>=0;
    BOOL supplement=detect && local_installed(m);
    BOOL with_llm=IsDlgButtonChecked(dlg,306);
    ULONGLONG bytes=local_download_size(m,lang);
    WCHAR caption[120];
    ULONGLONG tenths=(bytes+50000)/100000;
    swprintf(caption,COUNT(caption),L"Скачать %ls · %llu,%llu МБ",
        supplement?L"TinyLID":detect?L"пакет":L"модель",tenths/10,tenths%10);
    SetDlgItemText(dlg,656,busy?L"Отменить загрузку":installed?L"Удалить с устройства":caption);
    if (!busy) SetDlgItemText(dlg,655,installed?(detect?L"Модель и TinyLID установлены":L"Установлена · обработка на CPU"):
        supplement?L"Для этого режима нужен TinyLID":detect?L"Модель + определение языка":L"Модель ещё не установлена");
    SetDlgItemText(dlg,657,with_llm?L"Звук остаётся на устройстве. Текст будет отправлен на сервер LLM.":
        !wcscmp(lang,L"ru-en")?L"Русская речь с английскими вставками. Короткие названия лучше добавить в словарь.":
        !wcscmp(lang,L"auto")?L"После пауз язык определяется заново. Для слов на английском внутри фразы выберите смешанный режим.":
        L"Звук и текст обрабатываются здесь. Для ASR не нужны ключ и сервер.");
    EnableWindow(GetDlgItem(dlg,210),installed && !busy);
    EnableWindow(GetDlgItem(dlg,656),!busy || managing==PACKAGE_INSTALL);
    ShowWindow(GetDlgItem(dlg,658),busy?SW_SHOWNA:SW_HIDE);
}

static void package_lock(HWND dlg,BOOL busy) {
    const int ids[]={641,652,654,IDOK,430};
    for (size_t i=0;i<COUNT(ids);i++) EnableWindow(GetDlgItem(dlg,ids[i]),!busy);
    EnableWindow(GetDlgItem(dlg,423),!busy && !failed_count());
    package_status(dlg);
}

static void manage_package(HWND dlg,BOOL check) {
    if (managing>=0) { package_cancel(); return; }
    const LocalModel *m=selected_model(dlg);
    const WCHAR *lang=selected_language(dlg);
    int action=check?PACKAGE_CHECK:local_ready(m,lang)?PACKAGE_REMOVE:PACKAGE_INSTALL;
    if (action==PACKAGE_REMOVE &&
        MessageBox(dlg,L"Удалить пакет для всех профилей на этом компьютере? Для работы локально его понадобится скачать заново.",
                   TITLE,MB_YESNO|MB_ICONQUESTION|MB_DEFBUTTON2)!=IDYES) return;
    if (!package_start(m,lang,action)) {
        SetDlgItemText(dlg,410,L"Дождитесь завершения предыдущей операции и повторите.");
        return;
    }
    managing=action;
    SetDlgItemText(dlg,410,L"");
    SendDlgItemMessage(dlg,658,PBM_SETPOS,0,0);
    package_lock(dlg,TRUE);
    SetTimer(dlg,32,100,NULL);
}

static void package_tick(HWND dlg) {
    int percent=0,code=package_poll(&percent);
    int action=managing;
    if (code==MODEL_BUSY) {
        WCHAR status[96];
        swprintf(status,COUNT(status),L"Скачиваю · %d %%",percent);
        SetDlgItemText(dlg,655,action==PACKAGE_REMOVE?L"Удаляю…":
            action==PACKAGE_CHECK || percent>=95?L"Проверяю модель…":status);
        SendDlgItemMessage(dlg,658,PBM_SETPOS,percent,0);
        return;
    }
    KillTimer(dlg,32);
    managing=-1;
    package_lock(dlg,FALSE);
    const WCHAR *note;
    switch (code) {
        case MODEL_OK:
            note=action==PACKAGE_REMOVE?L"Модель удалена.":action==PACKAGE_CHECK?
                L"Файлы проверены. Движок открыл модель.":L"Готово. Нажмите «Сохранить», чтобы диктовать локально.";
            break;
        case MODEL_CANCEL: note=L"Загрузка отменена."; break;
        case MODEL_HASH: note=L"Контрольная сумма не совпала. Удалите пакет и скачайте заново."; break;
        case MODEL_NETWORK: note=L"Не удалось скачать пакет. Проверьте доступ к Hugging Face и повторите."; break;
        case MODEL_FORMAT: note=L"Движок не смог открыть модель. Проверьте версию приложения."; break;
        default: note=L"Проверьте файлы модели, свободное место и права на папку."; break;
    }
    SetDlgItemText(dlg,410,note);
}

static void page(HWND dlg,BOOL servers) {
    services=servers;
    BOOL offline=choosing_local(dlg);
    for (HWND h=GetWindow(dlg,GW_CHILD);h;h=GetWindow(h,GW_HWNDNEXT)) {
        int id=GetDlgCtrlID(h);
        if (id==1 || id==2 || id==410 || id==423 || id==430 || id==431 || id==600) continue;
        BOOL server=(id>=200 && id<400 && id!=206 && id!=207) || (id>=641 && id<=650);
        BOOL visible=server==servers;
        if (id>=651 && id<=658) visible=servers && offline;
        if (servers && offline && ((id>=642 && id<=646) || (id>=201 && id<=209))) visible=FALSE;
        ShowWindow(h,visible?SW_SHOWNA:SW_HIDE);
    }
    if (servers && offline) package_status(dlg);
    else if (!loading) EnableWindow(GetDlgItem(dlg,210),TRUE);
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
        SendDlgItemMessage(dlg,641,CB_ADDSTRING,0,(LPARAM)L"ASR · Сервер");
        SendDlgItemMessage(dlg,641,CB_ADDSTRING,0,(LPARAM)L"ASR · На устройстве");
        for (size_t i=0;i<local_count;i++) SendDlgItemMessage(dlg,652,CB_ADDSTRING,0,(LPARAM)local_models[i].label);
        for (int i=0;i<3;i++) SendDlgItemMessage(dlg,423,CB_ADDSTRING,0,(LPARAM)profile_names[i]);
        SendDlgItemMessage(dlg,423,CB_SETCURSEL,profile,0);
        EnableWindow(GetDlgItem(dlg,423),!failed_count());
        fill_profile(dlg);
        CheckDlgButton(dlg, 401, startup_enabled());
        page(dlg,FALSE);
        if (local_missing()) {
            page(dlg,TRUE);
            SetDlgItemText(dlg,410,L"Локальный пакет не найден. Скачайте его или выберите другой движок.");
        } else if (!*config.url) SetDlgItemText(dlg,410,L"Выберите способ распознавания на вкладке «Серверы и модели».");
        return TRUE;
    }
    if (theme_dialog(msg,w)) return theme_dialog(msg,w);
    if (msg==WM_DRAWITEM) { style_button((DRAWITEMSTRUCT *)l,w==IDOK || w==(services?431:430)); return TRUE; }
    if (msg==WM_TIMER && w==32 && managing>=0) { package_tick(dlg); return TRUE; }
    if (msg==WM_TIMER && w==26) { check_level(dlg); return TRUE; }
    if (msg==WM_DEVICECHANGE && w==DBT_DEVNODES_CHANGED) {
        SetTimer(dlg,47,400,NULL);
    }
    if ((msg==WM_ACTIVATE && LOWORD(w)!=WA_INACTIVE) || (msg==WM_TIMER && w==47)) {
        KillTimer(dlg,47);
        if (!testing && !SendDlgItemMessage(dlg,420,CB_GETDROPPEDSTATE,0,0))
            list_microphones(dlg);
    }
    if (msg == WM_COMMAND) {
        int id = LOWORD(w);
        if (id==641 && HIWORD(w)==CBN_SELCHANGE) {
            stop_lookup(dlg);
            BOOL offline=choosing_local(dlg);
            CheckDlgButton(dlg,306,offline?local.edit:server_edit);
            SetDlgItemText(dlg,410,L"");
            page(dlg,TRUE);
            return TRUE;
        }
        if (id==652 && HIWORD(w)==CBN_SELCHANGE) {
            languages(dlg,local.lang);
            package_status(dlg);
            SetDlgItemText(dlg,410,L"");
            return TRUE;
        }
        if (id==654 && HIWORD(w)==CBN_SELCHANGE) {
            package_status(dlg);
            SetDlgItemText(dlg,410,L"");
            return TRUE;
        }
        if (id==306 && HIWORD(w)==BN_CLICKED) package_status(dlg);
        if ((id==656 || id==210) && choosing_local(dlg) && HIWORD(w)==BN_CLICKED) {
            manage_package(dlg,id==210);
            return TRUE;
        }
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
                page(dlg,services);
                SetDlgItemText(dlg,410,L"Выбран другой профиль. Нажмите «Сохранить» для переключения.");
            }
            return TRUE;
        }
        if ((id==210 || id==310) && HIWORD(w)==BN_CLICKED) { check_server(dlg,id-10); return TRUE; }
        if ((id==428 || id==429) && HIWORD(w)==BN_CLICKED && !services) {
            end_test(dlg);
            SetDlgItemText(dlg,410,id==428?
                L"Включите доступ для классических приложений. Вернитесь и нажмите «Проверить микрофон».":
                L"Проверьте устройство и громкость в разделе «Ввод». Вернитесь и нажмите «Проверить микрофон».");
            open_mic_settings(dlg,id==428);
            return TRUE;
        }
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
    if (msg == WM_DESTROY) { if (managing>=0) { package_cancel(); managing=-1; } end_test(dlg); stop_lookup(dlg); if (!committed && profile!=previous) { profile=previous; load_profile(); } settings_dialog = NULL; home_update(); }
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
    const WCHAR *value = which==8?(local_selected(&config)?L"local":L""):which==6?command_source():which==7?(export_format()==4 && !local_selected(&config)?L"speakers":L""):which==5?instructions_for(result_window()):which==3?probe.model:which==4?probe.language:which == 2 ? (editor.enabled ? editor.model : L"") :
        which == 1 ? config.language : (*config.url ? config.model : L"");
    int n = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, value, -1, out, (int)cap, NULL, NULL);
    return n > 0 ? (uint64_t)n - 1 : 0;
}
