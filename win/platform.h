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
#define COUNT(a) (sizeof(a)/sizeof((a)[0]))
#define TITLE L"BloodASR"
#define INSERT_TEXT 1u
#define QUIET_MODE 2u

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
