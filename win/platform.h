#pragma once
#define WIN32_LEAN_AND_MEAN
#define UNICODE
#define _UNICODE
#define _WIN32_WINNT 0x0A00
#include <windows.h>
#include <winhttp.h>
#include <wchar.h>
#include <stdlib.h>
#include <string.h>
#include "api.h"
static inline int px(int value,UINT dpi) { return MulDiv(value,(int)dpi,96); }
static inline int dip(int value,UINT dpi) { return MulDiv(value,96,(int)dpi); }
static inline UINT window_dpi(HWND window) {
    UINT d=window?GetDpiForWindow(window):GetDpiForSystem();
    return d?d:96;
}
static inline int logical_canvas(HDC dc,UINT dpi) {
    int saved=SaveDC(dc);
    SetMapMode(dc,MM_ANISOTROPIC);
    SetWindowExtEx(dc,96,96,NULL);
    SetViewportExtEx(dc,(int)dpi,(int)dpi,NULL);
    return saved;
}
#define COUNT(a) (sizeof(a)/sizeof((a)[0]))
#define TITLE L"BloodASR"
#define INSERT_TEXT 1u
#define QUIET_MODE 2u
#define MUTE_CUES 8u
void choose_hold(HWND parent);
void hold_label(WCHAR *s,size_t cap);
void reset_panel(void);
void play_cue(int kind);
void stop_cues(void);
enum { CUE_START=1, CUE_STOP, CUE_ERROR };
BOOL smooth_box(HDC dc,RECT r,COLORREF color,int radius);
BOOL smooth_text(HDC dc,HFONT font,const WCHAR *text,RECT r,COLORREF color,UINT flags);
void paint_shutdown(void);
void paint_menu(HMENU menu);
BOOL menu_measure(LPARAM arg);
BOOL menu_item(LPARAM arg);
void menu_release(HMENU menu);

typedef struct {
    WCHAR url[640], model[160], language[16], key[400];
    DWORD enabled, options, plain_http;
} Settings;

typedef struct {
    WCHAR host[640], path[640];
    INTERNET_PORT port;
    BOOL https;
} Endpoint;

extern Settings config, editor;
extern HWND settings_dialog;
void set_dialog_icons(HWND dialog);
void startup_error(const WCHAR *message, const char *stage, DWORD code);
BOOL load_models(const Settings *settings);
void cancel_models(void);
BOOL set_file_input(const WCHAR *path);
BOOL file_ready(void);
BOOL file_active(void);
BOOL file_message(MSG *msg);
void file_status(const char *text, size_t len);
void cancel_from_window(void);
WCHAR *wide(const char *text, size_t len, int *n);
BOOL parse_url(const Settings *settings, Endpoint *ep);
BOOL load_settings(void);
BOOL edit_settings(void);
BOOL response_ready(int slot);
BOOL final_busy(void);
void cancel_requests(void);
void stop_capture(void);
BOOL same_target(void);
#define NO_HISTORY 4u
#define HISTORY_LIMIT 200
#define TEXT_LIMIT (4u * 1024u * 1024u)
#define ACTION (WM_APP + 21)
#define OPEN_HOME 13
typedef struct {
    DWORD audio, first, asr, llm, delivery, changed;
} Metrics;
typedef struct {
    Metrics stats;
    ULONGLONG id;
    SYSTEMTIME time;
    DWORD seconds, words;
    BOOL file;
    WCHAR snippet[240];
} Entry;
extern Entry entries[HISTORY_LIMIT];
extern int entry_count;
void history_init(void);
BOOL history_add(const WCHAR *text, DWORD seconds, BOOL file);
WCHAR *history_text(int index);
BOOL history_remove(int index);
void history_notice(BOOL saved);
BOOL show_home(void);
void home_update(void);
void home_close(void);
void home_activity(int mode, const WCHAR *headline, const WCHAR *body);
void send_command(int id);
int copy_text(const WCHAR *value, int n);
extern WCHAR shortcut_label[100];
WORD current_key(void);
BOOL bind_key(WORD key, BOOL persist);
void update_tooltip(void);
void select_target(void);
DWORD audio_ms(void);
int audio_level(void);
void style_button(DRAWITEMSTRUCT *item, BOOL primary);
void draw_box(HDC dc, RECT r, COLORREF color, int radius);
void draw_label(HDC dc, HFONT font, const WCHAR *label, RECT r, COLORREF color, UINT flags);
HFONT make_font(int height, int weight);
void style_dialog(HWND dlg);
BOOL style_check(HWND dlg, LPARAM lp);
BOOL home_message(MSG *msg);
void choose_key(HWND parent);
void init_shortcut(HWND window);
BOOL is_shortcut(WPARAM id);
void release_shortcut(void);
void load_microphone(void);
void list_microphones(HWND dlg);
BOOL save_microphone(HWND dlg);
int test_microphone(HWND dlg);
void microphone_failure(WCHAR *out,size_t cap);
void home_level(void);
void trace_stage(const char *event,DWORD value);
BOOL capture_registered(WPARAM id);

#define RETRY_AUDIO 16
#define DISCARD_AUDIO 17
#define PASTE_LAST 18
#define PAUSE_INPUT 19
#define SHOW_TOOLS 20
#define EDIT_SELECTION 21
#define SHOW_STATS 22
#define HOLD_START 23
#define HOLD_STOP 24
#define PREVIEW_CANCEL 25
BOOL has_pending(void);
int failed_count(void);
BOOL retry_failed(void);
void discard_failed(void);
void shutdown_queue(void);
void cancel_preview(void);
BOOL is_background_result(void);
BOOL is_paused(void);
void pause_capture(void);
DWORD result_duration(void);
void record_latency(int slot,BOOL llm,DWORD elapsed);
extern WCHAR *raw_text;
void release_raw(void);
int speech_window(const BYTE *pcm,size_t n);
BOOL has_signal(const uint8_t *p,size_t n);
BOOL hold_pressed(void);
int shortcut_action(WPARAM id);
const WCHAR *recording_key(WPARAM id);
void release_extra(void);
const Settings *probe_settings(BOOL asr);
const WCHAR *profile_label(void);
void preferences_init(void);
BOOL dark_theme(void);
int export_format(void);
int parallelism(void);
const WCHAR *instructions_for(HWND h);
void personalize(HWND owner);
INT_PTR theme_dialog(UINT msg,WPARAM wp);
void learn_pair(HWND owner,const WCHAR *before,const WCHAR *after);
HWND result_window(void);
BOOL history_record(const WCHAR *text,const WCHAR *raw,Metrics stats);
WCHAR *history_raw(int index);
void show_metrics(HWND parent);
DWORD first_draft(void);
void note_draft(void);
BOOL prefetch_ready(void);
int claim_prefetch(void);
void cancel_ahead(void);
BOOL prepare_command(void);
BOOL voice_command(void);
void reset_command(void);
const WCHAR *command_source(void);
BOOL can_replace_selection(void);
BOOL queue_full(void);
#define EXPAND 31
#define MEETING 32
BOOL meeting_record(HWND owner);
#define IMPORT_URL 33
#define UPDATES 34
#define RESTORE_CLIP 35
#define CLEAR_RECOVERED 36
typedef struct {
    DWORD preroll, recovery, learn, updates;
    WCHAR prompts[4096];
} Extras;
extern Extras extras;
void extras_init(void);
void extras_show(HWND owner);
BOOL custom_tone(const WCHAR *name,WCHAR *tone,size_t cap);
void monitor_correction(HWND field,const WCHAR *inserted);
void learn_tick(void);
BOOL learn_exact(const WCHAR *before,const WCHAR *after);
int paste_native(HWND field,const WCHAR *value);
BOOL is_terminal(HWND target);
HWND result_focus(void);
void standby_tick(BOOL enabled);
void standby_close(void);
BOOL warming(void);
void reset_learning(void);
void recovery_init(void);
BOOL recovery_available(void);
void recovery_cancel(void);
void recovery_commit(const BYTE *pcm,size_t n,WCHAR *path);
BOOL restore_pcm(const WCHAR *path,const BYTE *pcm,size_t n);
int recovery_files(BOOL remove);
void update_auto(HWND owner);
BOOL update_finished(void);
int network_action(HWND owner,int action);
BOOL update_manifest(const char *text, WCHAR *version, BYTE *digest, BOOL *newer);
#define UPDATE_READY 37
