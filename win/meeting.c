#define COBJMACROS
#include "platform.h"
#include <initguid.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <commdlg.h>
#include <stdio.h>
#include "mix.h"

typedef struct {
    IAudioClient *client;
    IAudioCaptureClient *read;
    WAVEFORMATEX *fmt;
    BOOL floating,started;
    MixBuffer buffer;
    HANDLE output;
    DWORD size,last;
} Meeting;
static BOOL open_output(Meeting *m) {
    IMMDeviceEnumerator *enumerator=NULL;
    IMMDevice *device=NULL;
    HRESULT hr=CoCreateInstance(&CLSID_MMDeviceEnumerator,NULL,CLSCTX_ALL,&IID_IMMDeviceEnumerator,(void **)&enumerator);
    if (SUCCEEDED(hr)) hr=IMMDeviceEnumerator_GetDefaultAudioEndpoint(enumerator,eRender,eConsole,&device);
    if (SUCCEEDED(hr)) hr=IMMDevice_Activate(device,&IID_IAudioClient,CLSCTX_ALL,NULL,(void **)&m->client);
    if (enumerator) IMMDeviceEnumerator_Release(enumerator);
    if (device) IMMDevice_Release(device);
    if (FAILED(hr) || FAILED(IAudioClient_GetMixFormat(m->client,&m->fmt))) return FALSE;
    WAVEFORMATEX *f=m->fmt;
    DWORD type=f->wFormatTag;
    if (type==WAVE_FORMAT_EXTENSIBLE && f->cbSize>=22)
        type=((WAVEFORMATEXTENSIBLE *)f)->SubFormat.Data1;
    m->floating=type==3;
    if (!f->nChannels || f->nChannels>32 || f->nSamplesPerSec<8000 || f->nSamplesPerSec>384000 ||
        (m->floating?f->wBitsPerSample!=32:(type!=1 ||
        (f->wBitsPerSample!=16 && f->wBitsPerSample!=24 && f->wBitsPerSample!=32))) ||
        f->nBlockAlign!=f->nChannels*(f->wBitsPerSample/8)) return FALSE;
    return SUCCEEDED(IAudioClient_Initialize(m->client,AUDCLNT_SHAREMODE_SHARED,
        AUDCLNT_STREAMFLAGS_LOOPBACK,8000000,0,f,NULL)) &&
        SUCCEEDED(IAudioClient_GetService(m->client,&IID_IAudioCaptureClient,(void **)&m->read)) &&
        SUCCEEDED(IAudioClient_Start(m->client));
}
static BOOL collect(Meeting *m) {
    UINT32 count=0;
    for (int batch=0;batch<100;batch++) {
        if (FAILED(IAudioCaptureClient_GetNextPacketSize(m->read,&count))) return FALSE;
        if (!count) break;
        BYTE *p=NULL;
        DWORD flags=0;
        HRESULT hr=IAudioCaptureClient_GetBuffer(m->read,&p,&count,&flags,NULL,NULL);
        if (hr==AUDCLNT_S_BUFFER_EMPTY) break;
        if (FAILED(hr)) return FALSE;
        int stride=m->fmt->wBitsPerSample/8,channels=m->fmt->nChannels;
        for (UINT32 i=0;i<count;i++) {
            double sample=0;
            if (!(flags&AUDCLNT_BUFFERFLAGS_SILENT)) for (int k=0;k<channels;k++,p+=stride) {
                if (m->floating) { float v; memcpy(&v,p,4); sample+=32768.0*v; }
                else { int16_t v; memcpy(&v,p+stride-2,2); sample+=v; }
            }
            render_sample(&m->buffer,sample/channels,m->fmt->nSamplesPerSec);
        }
        if (FAILED(IAudioCaptureClient_ReleaseBuffer(m->read,count))) return FALSE;
    }
    return TRUE;
}
static BOOL header(Meeting *m) {
    BYTE wav[44]={'R','I','F','F',0,0,0,0,'W','A','V','E','f','m','t',' ',16,0,0,0,1,0,1,0,
        128,62,0,0,0,125,0,0,2,0,16,0,'d','a','t','a',0,0,0,0};
    DWORD riff=m->size+36,wrote=0;
    memcpy(wav+4,&riff,4); memcpy(wav+40,&m->size,4);
    LARGE_INTEGER at={0};
    return SetFilePointerEx(m->output,at,NULL,FILE_BEGIN) &&
        WriteFile(m->output,wav,sizeof wav,&wrote,NULL) && wrote==sizeof wav &&
        SetFilePointerEx(m->output,at,NULL,FILE_END);
}
static BOOL save_audio(Meeting *m,BOOL stop) {
    BYTE pcm[65536];
    if (!collect(m)) return FALSE;
    int n=ow_capture(stop,pcm,sizeof pcm);
    if (n<0 || m->size>0xfff00000u) return FALSE;
    if (!n) return TRUE;
    mix_audio(&m->buffer,pcm,(size_t)n);
    DWORD wrote;
    if (!WriteFile(m->output,pcm,(DWORD)n,&wrote,NULL) || wrote!=(DWORD)n) return FALSE;
    m->size+=wrote;
    return TRUE;
}
static INT_PTR CALLBACK procedure(HWND h,UINT msg,WPARAM wp,LPARAM lp) {
    Meeting *m=(Meeting *)GetWindowLongPtr(h,DWLP_USER);
    if (msg==WM_INITDIALOG) {
        SetWindowLongPtr(h,DWLP_USER,lp);
        style_dialog(h);
        SetTimer(h,92,40,NULL);
        return TRUE;
    }
    if (msg==WM_TIMER && m && wp==92) {
        if (!save_audio(m,FALSE)) { EndDialog(h,IDCANCEL); return TRUE; }
        if (m->size-m->last>=32000) {
            if (!header(m)) { EndDialog(h,IDCANCEL); return TRUE; }
            m->last=m->size;
            DWORD sec=m->size/32000;
            WCHAR status[96];
            swprintf(status,COUNT(status),L"Идёт запись   ·   %02lu:%02lu:%02lu",sec/3600,sec/60%60,sec%60);
            SetDlgItemText(h,970,status);
        }
        return TRUE;
    }
    if (msg==WM_CLOSE || (msg==WM_COMMAND && (LOWORD(wp)==IDOK || LOWORD(wp)==IDCANCEL))) {
        EndDialog(h,m && save_audio(m,TRUE)?IDOK:IDCANCEL); return TRUE;
    }
    if (msg==WM_DRAWITEM) { style_button((DRAWITEMSTRUCT *)lp,TRUE); return TRUE; }
    return theme_dialog(msg,wp);
}
BOOL meeting_record(HWND owner) {
    WCHAR path[4050]=L"Встреча.wav";
    OPENFILENAMEW dialog={0};
    dialog.lStructSize=sizeof dialog; dialog.hwndOwner=owner;
    dialog.lpstrFilter=L"Запись встречи\0*.wav\0\0";
    dialog.lpstrTitle=L"Микрофон и звук компьютера · выберите новый WAV для начала записи";
    dialog.lpstrDefExt=L"wav"; dialog.lpstrFile=path; dialog.nMaxFile=COUNT(path);
    dialog.Flags=OFN_EXPLORER|OFN_NOCHANGEDIR|OFN_PATHMUSTEXIST;
    if (!GetSaveFileNameW(&dialog)) return FALSE;
    Meeting m={0};
    m.output=CreateFile(path,GENERIC_WRITE,FILE_SHARE_READ,NULL,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,NULL);
    if (m.output==INVALID_HANDLE_VALUE) {
        MessageBox(owner,L"Нужно новое имя файла и доступная для записи папка.",TITLE,MB_ICONWARNING);
        return FALSE;
    }
    HRESULT com=CoInitializeEx(NULL,COINIT_APARTMENTTHREADED);
    BOOL ok=FALSE;
    BOOL output_ready=(SUCCEEDED(com) || com==RPC_E_CHANGED_MODE) && open_output(&m) && header(&m);
    BOOL mic_failed=output_ready && !ow_start();
    if (output_ready && !mic_failed) {
        ok=DialogBoxParam(GetModuleHandle(NULL),MAKEINTRESOURCE(108),owner,procedure,(LPARAM)&m)==IDOK;
        stop_capture();
    }
    if (m.client) IAudioClient_Stop(m.client);
    if (m.read) IAudioCaptureClient_Release(m.read);
    if (m.client) IAudioClient_Release(m.client);
    if (m.fmt) CoTaskMemFree(m.fmt);
    if (SUCCEEDED(com)) CoUninitialize();
    if (m.size) ok=header(&m) && ok;
    CloseHandle(m.output);
    if (!m.size) {
        DeleteFile(path);
        if (mic_failed) {
            WCHAR reason[256],msg[384];
            microphone_failure(reason,COUNT(reason));
            swprintf(msg,COUNT(msg),L"%ls\n\nОткрыть разрешения микрофона в Windows?",reason);
            if (MessageBox(owner,msg,TITLE,MB_YESNO|MB_ICONWARNING)==IDYES)
                open_mic_settings(owner,TRUE);
        } else MessageBox(owner,L"Не удалось записать звук. Проверьте устройство воспроизведения Windows.",TITLE,MB_ICONWARNING);
        return FALSE;
    }
    if (!ok) MessageBox(owner,L"Запись прервалась. Проверьте сохранённую часть WAV.",TITLE,MB_ICONWARNING);
    if (!*config.url || !ok) return FALSE;
    return MessageBox(owner,L"WAV сохранён. Отправить запись на настроенный сервер распознавания?",
        TITLE,MB_YESNO|MB_DEFBUTTON2|MB_ICONQUESTION)==IDYES && set_file_input(path);
}
