// Only the operating system file pickers are replaced. Win32 decoding,
// parallel requests, ordering, checkpoint recovery and export remain real.
#include "../win/platform.h"
#include <commdlg.h>
static BOOL test_input(OPENFILENAMEW *picker) {
    DWORD n=GetFullPathNameW(L"fixture.wav",picker->nMaxFile,picker->lpstrFile,NULL);
    return n && n<picker->nMaxFile;
}
static BOOL test_output(OPENFILENAMEW *picker) {
    static int sequence;
    DWORD n=GetFullPathNameW(sequence++?L"resume.srt":L"test.srt",picker->nMaxFile,picker->lpstrFile,NULL);
    return n && n<picker->nMaxFile;
}
#define GetOpenFileNameW test_input
#define GetSaveFileNameW test_output
#include "../win/files.c"
