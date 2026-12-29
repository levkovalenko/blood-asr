#include "platform.h"
#include <wincrypt.h>
#include <stdio.h>
#include <wctype.h>

// Per-user DPAPI. Keep only dates, metrics and short excerpts in memory.
Entry entries[HISTORY_LIMIT];
int entry_count;
static WCHAR dir[MAX_PATH];
typedef struct { DWORD version, seconds, file, chars; } Header;

static void path_for(WCHAR *path, ULONGLONG id) {
    swprintf(path, MAX_PATH, L"%ls\\%016llx.basr", dir, id);
}

static DWORD words(const WCHAR *s) {
    BOOL inside = FALSE;
    DWORD count = 0;
    for (; *s; s++) {
        if (IsCharAlphaNumericW(*s)) {
            if (!inside) count++;
            inside = TRUE;
        } else if (*s != L'-' && *s != L'’' && *s != L'\'') inside = FALSE;
    }
    return count;
}

static void describe(Entry *entry, ULONGLONG id, const WCHAR *text, DWORD sec, BOOL file) {
    entry->id = id;
    FILETIME ft = {(DWORD)id, (DWORD)(id >> 32)};
    SYSTEMTIME utc;
    FileTimeToSystemTime(&ft, &utc);
    SystemTimeToTzSpecificLocalTime(NULL, &utc, &entry->time);
    entry->seconds = sec;
    entry->words = words(text);
    entry->file = file;
    size_t i = 0;
    for (; i+1 < COUNT(entry->snippet) && text[i]; i++)
        entry->snippet[i] = text[i] < 32 ? L' ' : text[i];
    if (i && IS_HIGH_SURROGATE(entry->snippet[i-1])) i--;
    entry->snippet[i] = 0;
}

static WCHAR *load(ULONGLONG id, Entry *entry) {
    WCHAR path[MAX_PATH];
    path_for(path,id);
    HANDLE f = CreateFile(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) return NULL;
    DWORD size = GetFileSize(f, NULL), got;
    DATA_BLOB enc = {size, size && size < TEXT_LIMIT*2+65536 ? malloc(size) : NULL}, plain = {0};
    BOOL ok = enc.pbData && ReadFile(f, enc.pbData, size, &got, NULL) && got == size;
    CloseHandle(f);
    if (ok) ok = CryptUnprotectData(&enc, NULL, NULL, NULL, NULL, CRYPTPROTECT_UI_FORBIDDEN, &plain);
    free(enc.pbData);
    if (!ok) return NULL;
    Header *h = (Header *)plain.pbData;
    WCHAR *result = NULL;
    if (plain.cbData >= sizeof(Header) && h->version == 1 && h->chars <= TEXT_LIMIT &&
        plain.cbData == sizeof(Header) + h->chars*sizeof(WCHAR)) {
        result = calloc((size_t)h->chars+1, sizeof(WCHAR));
        if (result) {
            memcpy(result, h+1, h->chars*sizeof(WCHAR));
            if (entry) describe(entry, id, result, h->seconds, !!h->file);
        }
    }
    SecureZeroMemory(plain.pbData, plain.cbData);
    LocalFree(plain.pbData);
    return result;
}

WCHAR *history_text(int index) {
    return index >= 0 && index < entry_count ? load(entries[index].id,NULL) : NULL;
}

BOOL history_remove(int index) {
    if (index < 0 || index >= entry_count) return FALSE;
    WCHAR path[MAX_PATH];
    path_for(path, entries[index].id);
    if (!DeleteFile(path) && GetLastError() != ERROR_FILE_NOT_FOUND) return FALSE;
    --entry_count;
    memmove(entries+index, entries+index+1, (entry_count-index)*sizeof(Entry));
    SecureZeroMemory(&entries[entry_count], sizeof(Entry));
    return TRUE;
}

void history_init(void) {
    DWORD n = GetEnvironmentVariable(L"LOCALAPPDATA", dir, COUNT(dir));
    if (!n || n+48 > COUNT(dir)) { dir[0]=0; return; }
    wcscat(dir,L"\\BloodASR");
    CreateDirectory(dir,NULL);
    wcscat(dir,L"\\History");
    WCHAR mask[MAX_PATH];
    swprintf(mask,COUNT(mask),L"%ls\\*.basr",dir);
    WIN32_FIND_DATA item;
    HANDLE scan = FindFirstFile(mask,&item);
    if (scan == INVALID_HANDLE_VALUE) return;
    ULONGLONG ids[HISTORY_LIMIT];
    int count = 0;
    do {
        if ((item.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT)) ||
            wcslen(item.cFileName)!=21 || wcsspn(item.cFileName,L"0123456789abcdef")!=16) continue;
        ULONGLONG id = wcstoull(item.cFileName,NULL,16);
        int i = count;
        while (i && ids[i-1]<id) {
            if (i<HISTORY_LIMIT) ids[i]=ids[i-1];
            i--;
        }
        if (i<HISTORY_LIMIT) ids[i]=id;
        if (count<HISTORY_LIMIT) count++;
    } while (FindNextFile(scan,&item));
    FindClose(scan);
    entry_count = 0;
    for (int i=0; i<count; i++) {
        WCHAR *text = load(ids[i], &entries[entry_count]);
        if (text) { free(text); entry_count++; }
    }
}

BOOL history_add(const WCHAR *text, DWORD seconds, BOOL file) {
    if ((config.options & NO_HISTORY) || !*text) return TRUE;
    size_t n=wcslen(text);
    if (!*dir || n>TEXT_LIMIT) return FALSE;
    if (!CreateDirectory(dir,NULL) && GetLastError()!=ERROR_ALREADY_EXISTS) return FALSE;
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    ULONGLONG id = ((ULONGLONG)ft.dwHighDateTime<<32) | ft.dwLowDateTime;
    WCHAR path[MAX_PATH], temp[MAX_PATH];
    path_for(path,id);
    swprintf(temp,COUNT(temp),L"%ls.tmp",path);
    DWORD size=(DWORD)(sizeof(Header)+n*sizeof(WCHAR));
    Header *h=malloc(size);
    if (!h) return FALSE;
    *h=(Header){1,seconds,(DWORD)file,(DWORD)n};
    memcpy(h+1,text,n*sizeof(WCHAR));
    DATA_BLOB plain={size,(BYTE *)h}, enc={0};
    BOOL ok=CryptProtectData(&plain,NULL,NULL,NULL,NULL,CRYPTPROTECT_UI_FORBIDDEN,&enc);
    SecureZeroMemory(h,size);
    free(h);
    if (!ok) return FALSE;
    HANDLE f=CreateFile(temp,GENERIC_WRITE,0,NULL,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,NULL);
    DWORD wrote;
    ok=f!=INVALID_HANDLE_VALUE && WriteFile(f,enc.pbData,enc.cbData,&wrote,NULL) && wrote==enc.cbData;
    LocalFree(enc.pbData);
    if (f==INVALID_HANDLE_VALUE) return FALSE;
    CloseHandle(f);
    if (!ok || !MoveFile(temp,path)) { DeleteFile(temp); return FALSE; }
    if (entry_count==HISTORY_LIMIT && !history_remove(entry_count-1)) {
        DeleteFile(path);
        return FALSE;
    }
    memmove(entries+1,entries,entry_count*sizeof(Entry));
    describe(entries,id,text,seconds,file);
    entry_count++;
    return TRUE;
}
