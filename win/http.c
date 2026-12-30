#include "platform.h"
#include "version.h"
#include "local.h"
#include <process.h>

// One preview, one foreground job and one model lookup. Only the UI thread touches slots.
// Each worker has its own immutable endpoint, credentials and audio snapshot.
typedef struct {
    HANDLE thread;
    volatile LONG canceled;
    BOOL preview, catalog;
    Settings settings;
    WCHAR headers[640];
    uint8_t *body;
    DWORD length;
    uint8_t response[262144];
    DWORD used;
    int status;
    DWORD error,elapsed;
    BOOL llm,local;
    char rules[12288];
} Job;
static Job *jobs[5];

static BOOL canceled(Job *job) {
    return InterlockedCompareExchange(&job->canceled, 0, 0) != 0;
}

static int aborted(void *opaque) { return canceled(opaque); }

static unsigned __stdcall perform(void *opaque) {
    Job *j = opaque;
    HINTERNET session = NULL, host = NULL, req = NULL;
    Endpoint ep;
    DWORD policy = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
    DWORD disable = WINHTTP_DISABLE_COOKIES | WINHTTP_DISABLE_AUTHENTICATION;
    DWORD status = 0, bytes = sizeof status;
    int timeout = j->preview ? 10000 : 60000;
    ULONGLONG start=GetTickCount64(),until = start + timeout;
    if (j->local) {
        j->status=local_run(find_local(j->settings.model),j->settings.language,j->rules,
                            j->body,j->length,j->preview,aborted,j,j->response,&j->used,sizeof j->response);
        SecureZeroMemory(j->rules,sizeof j->rules);
        goto end;
    }
    if (!parse_url(&j->settings, &ep) || canceled(j)) goto end;
    session = WinHttpOpen(APP_USER_AGENT, WINHTTP_ACCESS_TYPE_NO_PROXY,
                          NULL, NULL, 0);
    if (!session || !WinHttpSetTimeouts(session, 5000, 5000, timeout, timeout)) goto end;
    host = WinHttpConnect(session, ep.host, ep.port, 0);
    if (!host) goto end;
    req = WinHttpOpenRequest(host, j->catalog ? L"GET" : L"POST", ep.path, NULL, NULL, NULL,
                             ep.https ? WINHTTP_FLAG_SECURE : 0);
    if (!req || !WinHttpSetOption(req, WINHTTP_OPTION_REDIRECT_POLICY, &policy, sizeof policy) ||
        !WinHttpSetOption(req, WINHTTP_OPTION_DISABLE_FEATURE, &disable, sizeof disable) ||
        canceled(j)) goto end;
    if (!WinHttpSendRequest(req, j->headers, (DWORD)-1, j->body, j->length, j->length, 0)) goto end;
    if (canceled(j) || !WinHttpReceiveResponse(req, NULL)) goto end;
    if (!WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                             NULL, &status, &bytes, NULL)) goto end;
    if (status != 200) { j->status = (int)status; goto end; }
    while (!canceled(j) && GetTickCount64() < until && j->used < sizeof j->response) {
        DWORD got = 0;
        if (!WinHttpReadData(req, j->response + j->used, (DWORD)sizeof j->response - j->used, &got)) break;
        if (!got) { j->status = 200; break; }
        j->used += got;
    }
end:
    if (!j->status) j->error=GetLastError();
    j->elapsed=(DWORD)(GetTickCount64()-start);
    if (req) WinHttpCloseHandle(req);
    if (host) WinHttpCloseHandle(host);
    if (session) WinHttpCloseHandle(session);
    SecureZeroMemory(j->headers, sizeof j->headers);
    SecureZeroMemory(&j->settings, sizeof j->settings);
    if (j->body) SecureZeroMemory(j->body, j->length);
    free(j->body);
    j->body = NULL;
    return 0;
}

static void release(int slot) {
    Job *j = jobs[slot];
    CloseHandle(j->thread);
    SecureZeroMemory(j, sizeof *j);
    free(j);
    jobs[slot] = NULL;
}

BOOL response_ready(int slot) {
    Job *j = jobs[slot];
    if (!j || WaitForSingleObject(j->thread, 0) != WAIT_OBJECT_0) return FALSE;
    if (canceled(j)) { release(slot); return FALSE; }
    return TRUE;
}

BOOL final_busy(void) {
    response_ready(1);
    return jobs[1] != NULL;
}

void cancel_preview(void) {
    if (jobs[0]) InterlockedExchange(&jobs[0]->canceled,1);
    response_ready(0);
}

void cancel_requests(void) {
    for (int i=0; i<2; ++i) {
        if (jobs[i]) InterlockedExchange(&jobs[i]->canceled, 1);
        response_ready(i);
    }
}

static int launch(int slot, const Settings *endpoint, const char *boundary, size_t len, const uint8_t *data, size_t size) {
    if (slot<0 || slot>=(int)COUNT(jobs)) return 0;
    BOOL pcm=len==5 && !memcmp(boundary,"pcm16",5);
    // Fail closed on a stale mode snapshot. Raw PCM is never an HTTP body.
    if (pcm!=local_selected(endpoint) || (pcm && (slot==2 || !size || size%2))) return 0;
    response_ready(slot);
    if (jobs[slot] || len > 70 || size > 10000000) return 0;
    Job *j = calloc(1, sizeof *j);
    if (!j) return 0;
    if (size) {
        j->body = malloc(size);
        if (!j->body) { free(j); return 0; }
        memcpy(j->body, data, size);
    }
    j->local=pcm;
    if (pcm) local_dictionary(j->rules,sizeof j->rules);
    j->catalog = slot == 2 && !size;
    j->llm = !len && !j->catalog;
    j->length = (DWORD)size;
    j->settings = *endpoint;
    j->preview = slot==0 || slot==2;
    WCHAR delim[71] = {0};
    for (size_t n=0; n<len; n++) delim[n] = (WCHAR)boundary[n];
    const WCHAR *type = j->catalog ? L"Accept: application/json" :
        len ? L"Content-Type: multipart/form-data; boundary=" : L"Content-Type: application/json";
    int written = swprintf(j->headers, COUNT(j->headers), L"%ls%ls%ls%ls\r\n",
        type, delim, *endpoint->key ? L"\r\nAuthorization: Bearer " : L"", endpoint->key);
    if (written > 0) j->thread = (HANDLE)_beginthreadex(NULL, 0, perform, j, 0, NULL);
    if (!j->thread) {
        SecureZeroMemory(j->body, size);
        free(j->body);
        SecureZeroMemory(j, sizeof *j);
        free(j);
        return 0;
    }
    jobs[slot] = j;
    return 1;
}

int ow_receive(int slot, uint8_t *out, size_t cap, uint64_t *size) {
    *size = 0;
    if (!response_ready(slot)) return 0;
    Job *j = jobs[slot];
    int code = j->status;
    if (slot!=2) record_latency(slot,j->llm,j->elapsed);
    if (slot!=2 && !file_active()) {
        if (j->local) trace_stage(j->preview?"preview.local":"asr.local",code==200?200:0);
        else trace_stage(j->llm?"llm.http":j->preview?"preview.http":"asr.http",(DWORD)code);
        if (!code) trace_stage("winhttp.error",j->error);
    }
    if (code == 200 && j->used <= cap) {
        memcpy(out, j->response, j->used);
        *size = j->used;
    }
    release(slot);
    return code;
}
int ow_submit(int slot, const char *boundary, size_t len, const uint8_t *data, size_t size) {
    if (slot==1 && len && file_active()) {
        int prior=claim_prefetch();
        if (prior) {
            response_ready(prior);
            if (jobs[prior] && !canceled(jobs[prior]) && !jobs[1]) {
                jobs[1]=jobs[prior];
                jobs[prior]=NULL;
                return 1;
            }
        }
    }
    if (slot==2) {
        const Settings *settings=probe_settings(len!=0);
        return settings && launch(2,settings,boundary,len,data,size);
    }
    if (!len && !editor.enabled) return 0;
    return launch(slot, len ? &config : &editor, boundary, len, data, size);
}

BOOL load_models(const Settings *settings) {
    return launch(2, settings, NULL, 0, NULL, 0);
}

void cancel_models(void) {
    if (jobs[2]) InterlockedExchange(&jobs[2]->canceled, 1);
    response_ready(2);
}

void cancel_ahead(void) {
    for (int i=3;i<5;i++) {
        if (jobs[i]) InterlockedExchange(&jobs[i]->canceled,1);
        response_ready(i);
    }
}
