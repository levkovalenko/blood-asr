#include "platform.h"
#include <stdio.h>
#include <psapi.h>

static ULONGLONG prev_cpu,prev_time;
static ULONGLONG hundred_ns(FILETIME ft) { return ((ULONGLONG)ft.dwHighDateTime<<32)|ft.dwLowDateTime; }
static void usage(HWND dlg) {
    PROCESS_MEMORY_COUNTERS pm={0};
    pm.cb=sizeof pm;
    FILETIME creation,exit_time,kernel,user;
    SYSTEM_INFO sys;
    GetSystemInfo(&sys);
    if (!GetProcessMemoryInfo(GetCurrentProcess(),&pm,sizeof pm) ||
        !GetProcessTimes(GetCurrentProcess(),&creation,&exit_time,&kernel,&user)) return;
    ULONGLONG current=hundred_ns(kernel)+hundred_ns(user),t=GetTickCount64();
    WCHAR s[200],cpu[42]=L"…";
    if (prev_time && t>prev_time)
        swprintf(cpu,COUNT(cpu),L"%.2f %%",100.0*(current-prev_cpu)/(10000.0*(t-prev_time)*sys.dwNumberOfProcessors));
    prev_cpu=current; prev_time=t;
    swprintf(s,COUNT(s),L"RAM  %.1f МиБ     ·     Пик  %.1f МиБ     ·     CPU  %ls",pm.WorkingSetSize/1048576.0,pm.PeakWorkingSetSize/1048576.0,cpu);
    SetDlgItemText(dlg,907,s);
}

static INT_PTR CALLBACK procedure(HWND dlg,UINT msg,WPARAM wp,LPARAM lp) {
    if (msg==WM_INITDIALOG) {
        style_dialog(dlg);
        unsigned count=0,edited=0,sent=0,drafts=0,corrections=0,words=0;
        double audio=0,asr=0,llm=0,first=0;
        for (int i=0;i<entry_count;i++) {
            Metrics m=entries[i].stats;
            if (!m.audio || entries[i].file) continue;
            count++;
            audio+=m.audio; asr+=m.asr; llm+=m.llm;
            words+=entries[i].words;
            if (m.llm) corrections++;
            if (m.first) { first+=m.first; drafts++; }
            if (m.changed) edited++;
            if (m.delivery==1) sent++;
        }
        WCHAR s[240];
        swprintf(s,COUNT(s),L"Диктовок с измерениями  %u     ·     Слов  %u     ·     Минут речи  %.1f",count,words,audio/60000);
        SetDlgItemText(dlg,901,s);
        if (count) {
            swprintf(s,COUNT(s),L"ASR  %.0f мс     ·     RTF  %.3f     ·     Темп  %.0f слов/мин",asr/count,asr/audio,words*60000.0/audio);
            SetDlgItemText(dlg,902,s);
            swprintf(s,COUNT(s),L"Текст изменён в %u из %u     ·     Отправлена вставка  %.0f %%",edited,count,100.0*sent/count);
            SetDlgItemText(dlg,904,s);
            swprintf(s,COUNT(s),L"Экономия при наборе 40 слов/мин   ≈   %.1f мин",max(0.0,words/40.0-(audio+asr+llm)/60000));
            SetDlgItemText(dlg,905,s);
        }
        if (drafts) {
            swprintf(s,COUNT(s),L"До черновика   %.0f мс",first/drafts);
            SetDlgItemText(dlg,903,s);
        }
        if (corrections) {
            swprintf(s,COUNT(s),L"LLM   %.0f мс",llm/corrections);
            SetDlgItemText(dlg,906,s);
        }
        prev_time=0; usage(dlg);
        SetTimer(dlg,81,1200,NULL);
        return TRUE;
    }
    if (msg==WM_TIMER && wp==81) { usage(dlg); return TRUE; }
    if (msg==WM_COMMAND && LOWORD(wp)==IDCANCEL) { EndDialog(dlg,0); return TRUE; }
    if (msg==WM_DRAWITEM) { style_button((DRAWITEMSTRUCT *)lp,TRUE); return TRUE; }
    return theme_dialog(msg,wp);
}
void show_metrics(HWND parent) {
    DialogBox(GetModuleHandle(NULL),MAKEINTRESOURCE(106),parent,procedure);
}
