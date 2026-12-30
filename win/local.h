#pragma once
#include "platform.h"

typedef struct { const BYTE *bytes; size_t size; } ModelBytes;
typedef int (*AbortCheck)(void *);
typedef struct {
    void *(*open)(const ModelBytes *,size_t);
    void (*close)(void *);
    size_t (*run)(const void *,const char *,const char *,const BYTE *,size_t,int,
                  AbortCheck,void *,BYTE *,size_t);
} LocalEngine;
typedef struct { const WCHAR *file,*url; DWORD size; const char *sha256; } ModelFile;
typedef struct { const WCHAR *code,*label; BOOL detect; } ModelLanguage;
typedef struct {
    const WCHAR *id,*label;
    const LocalEngine *engine;
    const ModelLanguage *languages;
    size_t language_count;
    const ModelFile *files;
    size_t file_count, detector_files;  // Optional detector assets are at the end.
} LocalModel;

extern const LocalModel local_models[];
extern const size_t local_count;
const LocalModel *find_local(const WCHAR *id);
int local_language(const LocalModel *model,const WCHAR *lang);
BOOL local_selected(const Settings *settings);
BOOL local_missing(void);
BOOL local_installed(const LocalModel *model);
BOOL local_ready(const LocalModel *model,const WCHAR *language);
ULONGLONG local_download_size(const LocalModel *model,const WCHAR *language);
void local_release(BOOL force);
int local_run(const LocalModel *model,const WCHAR *language,const char *rules,const BYTE *pcm,
              size_t size,BOOL preview,AbortCheck canceled,void *context,BYTE *out,DWORD *used,DWORD capacity);
void local_dictionary(char *out,int cap);

enum { PACKAGE_CHECK, PACKAGE_INSTALL, PACKAGE_REMOVE };
enum { MODEL_BUSY=0, MODEL_OK, MODEL_MISSING, MODEL_NETWORK, MODEL_HASH, MODEL_IO, MODEL_FORMAT, MODEL_CANCEL };
BOOL package_start(const LocalModel *model,const WCHAR *language,int operation);
int package_poll(int *percent);
void package_cancel(void);
