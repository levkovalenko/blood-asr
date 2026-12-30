// Only the operating system file pickers are replaced. Win32 decoding,
// parallel requests, ordering, checkpoint recovery and export remain real.
#include "../win/platform.h"
#include "../win/local.h"
#include <commdlg.h>
static BOOL test_input(OPENFILENAMEW *picker) {
    static unsigned request;
    if (++request==4) {
        DWORD length=GetCurrentDirectory(picker->nMaxFile,picker->lpstrFile);
        static const WCHAR selected[]=L"one.wav\0two.wav\0";
        if (!length || length+1+COUNT(selected)>picker->nMaxFile) return FALSE;
        memcpy(picker->lpstrFile+length+1,selected,sizeof selected);
        return TRUE;
    }
    DWORD n=GetFullPathNameW(L"fixture.wav",picker->nMaxFile,picker->lpstrFile,NULL);
    return n && n<picker->nMaxFile;
}
static BOOL test_output(OPENFILENAMEW *picker) {
    if (local_selected(&config)) {
        DWORD n=GetFullPathNameW(L"offline.srt",picker->nMaxFile,picker->lpstrFile,NULL);
        return n && n<picker->nMaxFile;
    }
    static int sequence;
    const WCHAR *names[]={L"test.srt",L"partial.srt",L"resume.srt"};
    if (sequence>=(int)COUNT(names)) return FALSE;
    DWORD n=GetFullPathNameW(names[sequence++],picker->nMaxFile,picker->lpstrFile,NULL);
    return n && n<picker->nMaxFile;
}
#define GetOpenFileNameW test_input
#define GetSaveFileNameW test_output
#include "../win/files.c"
