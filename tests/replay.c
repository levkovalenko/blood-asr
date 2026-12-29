// Real Blood event loop with a deterministic desktop and loopback transport.
#include "../win/api.h"
#include "../win/segments.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <curl/curl.h>

static int pos, sent, delivered, seen_preview, canceled, enabled, models, fallbacks;
static int status[3];
static unsigned char response[3][4096];
static size_t used[3];
static unsigned file_no, batch, retries, raw_count, edited_count, file_done;
static FILE *recording;
static int equals(const char *text, size_t len, const char *want) {
    return len == strlen(want) && !memcmp(text, want, len);
}

int ow_open(void) { return curl_global_init(CURL_GLOBAL_DEFAULT) == CURLE_OK; }
int ow_settings(void) { return 1; }
int ow_start(void) { return 1; }
int ow_preview(void) { return 1; }
void ow_abort(void) { ++canceled; }
void ow_close(void) {
    assert(delivered == 4 && seen_preview == 1 && canceled >= 4);
    assert(models == 1 && fallbacks == 2 && retries == 1 && file_done == 2);
    assert(raw_count == 7 && edited_count == 7);
    curl_global_cleanup();
    printf("PASS: %d POSTs + model lookup, preview, raw/edited dictation, fallback, 7 file chunks, retry, silence, cancellation\n",sent);
}

static unsigned char queue[70000];
static size_t queued;
static int failed;
int ow_enqueue(const uint8_t *pcm,size_t len) {
    assert(!queued && len<=sizeof queue);
    memcpy(queue,pcm,len);
    queued=len;
    return (int)len;
}
int ow_dequeue(uint8_t *out,size_t cap) {
    assert(queued && queued<=cap);
    memcpy(out,queue,queued);
    int n=(int)queued;
    queued=0;
    return n;
}
void ow_settle(int action) { if (!action) failed++; }
void ow_original(const char *text,size_t n) { assert(text && n); }
void ow_stop_input(void) { ++canceled; }
int ow_next(int phase) {
    if (queued) { assert(!phase); return 14; }
    // Model lookup. Mic with preview, user cancellation, failed ASR, corrected
    // ASR, copy raw, fallback. Then a long recording and a canceled file.
    static const int events[] = {12, 1,2,6,1,7, 1,3, 1,1,7, 1,1,7,7,11, 1,1,7,7, 9};
    static const int phases[] = {0, 0,1,1,1,2, 0,1, 0,1,2, 0,1,2,2,0, 0,1,2,2, 0};
    if (pos < (int)(sizeof events / sizeof *events)) {
        assert(phase == phases[pos]);
        enabled = pos >= 11;
        return events[pos++];
    }
    assert(failed==1);
    assert(pos++ < 65);
    if (!phase) return file_done == 1 ? 9 : 0;
    if (file_no == 2) return 3;
    assert(phase == 2 || phase == 3);
    return phase == 3 ? 10 : 7;
}

void ow_models(int code, const char *names, size_t len) {
    assert(code == 200 && equals(names,len,"test/model\nqwen"));
    ++models;
}

int ow_select_file(void) {
    ++file_no;
    batch = 0;
    recording = fopen(getenv("OW_RECORDING"), "rb");
    assert(recording);
    return 1;
}

// Same native split policy, with PCM supplied in place of Windows decoding.
int ow_read_file(uint8_t *buf, size_t cap) {
    assert(cap == BLOCK_BYTES);
    size_t n = fread(buf,1,cap,recording);
    if (n == cap) {
        size_t keep = split_point(buf);
        assert(keep == (batch == 0 ? 57*PCM_SECOND : 57*PCM_SECOND + PCM_SECOND/10));
        assert(fseek(recording,-(long)(n-keep),SEEK_CUR)==0);
        n = keep;
    }
    if (n) ++batch;
    return (int)n;
}
int ow_save_part(int raw, const char *text, size_t len) {
    char wanted[120] = {0};
    if (batch != 4) snprintf(wanted,sizeof wanted,raw || batch == 5 ? "фрагмент %u" : "Фрагмент %u.",batch);
    assert(equals(text,len,wanted));
    if (raw) { assert(raw_count == edited_count); ++raw_count; }
    else { assert(raw_count == edited_count+1); ++edited_count; }
    return 1;
}
void ow_advance(void) { assert(batch == edited_count); }
void ow_end_file(int ok, const char *text, size_t len) {
    assert(text && len && ok == (file_no == 1));
    if (ok) assert(batch == 7 && edited_count == 7);
    else assert(batch == 0);
    fclose(recording);
    ++file_done;
}
int ow_retry(const char *text, size_t len) {
    assert(batch == 3 && equals(text,len,"ASR · HTTP 503"));
    ++retries;
    return 1;
}

uint64_t ow_option(int which, char *out, size_t cap) {
    if (which>2) return 0;
    return (uint64_t)snprintf(out,cap,"%s", which == 2 ? (enabled ? "qwen" : "") : which ? "ru" : "test/model");
}
void ow_status(int mode, const char *text, size_t len) {
    if (mode == 3 && equals(text,len,"LLM · HTTP 503 · оставлен текст ASR")) ++fallbacks;
    if (mode == 5 && equals(text,len,"Промежуточный текст")) ++seen_preview;
}
int ow_capture(int stop, uint8_t *out, size_t cap) {
    size_t n = stop ? 1600 : 64000;
    assert(cap >= n);
    memset(out, stop ? 2 : 1, n);
    return (int)n;
}
int ow_deliver(const char *text, size_t len, int copy) {
    const char *want[] = {"Финальная фраза!", "Привет, мир!", "привет мир", "текст без правок"};
    assert(delivered < 4 && copy == (delivered == 2));
    assert(equals(text,len,want[delivered]));
    ++delivered;
    return copy ? 2 : 1;
}

static size_t collect(char *data, size_t width, size_t count, void *ctx) {
    int slot = *(int *)ctx;
    size_t n = width*count;
    assert(used[slot] + n <= sizeof response[slot]);
    memcpy(response[slot]+used[slot], data, n);
    used[slot] += n;
    return n;
}

int ow_submit(int slot, const char *boundary, size_t len, const uint8_t *body, size_t size) {
    if (slot != 2) {
        assert(slot == (sent == 0 ? 0 : 1));
        ++sent;
    }
    used[slot] = 0;
    char ct[160], url[240];
    if (len) snprintf(ct, sizeof ct, "Content-Type: multipart/form-data; boundary=%.*s", (int)len, boundary);
    else strcpy(ct, slot == 2 ? "Accept: application/json" : "Content-Type: application/json");
    snprintf(url,sizeof url,"%s/v1/%s",getenv("OW_TEST_URL"),slot == 2 ? "models" :
             len ? "audio/transcriptions" : "chat/completions");
    struct curl_slist *headers = curl_slist_append(NULL, ct);
    headers = curl_slist_append(headers, "Expect:");
    CURL *client = curl_easy_init();
    assert(client && headers);
    curl_easy_setopt(client, CURLOPT_URL, url);
    curl_easy_setopt(client, CURLOPT_NOPROXY, "*");
    curl_easy_setopt(client, CURLOPT_TIMEOUT, 10L);
    curl_easy_setopt(client, CURLOPT_HTTPHEADER, headers);
    if (slot != 2) {
        curl_easy_setopt(client, CURLOPT_POSTFIELDS, body);
        curl_easy_setopt(client, CURLOPT_POSTFIELDSIZE, (long)size);
    }
    curl_easy_setopt(client, CURLOPT_WRITEFUNCTION, collect);
    curl_easy_setopt(client, CURLOPT_WRITEDATA, &slot);
    assert(curl_easy_perform(client) == CURLE_OK);
    long code;
    curl_easy_getinfo(client, CURLINFO_RESPONSE_CODE, &code);
    status[slot] = (int)code;
    curl_easy_cleanup(client);
    curl_slist_free_all(headers);
    return 1;
}
int ow_receive(int slot, uint8_t *out, size_t cap, uint64_t *size) {
    if (slot == 2) assert(ow_submit(2, NULL, 0, NULL, 0));
    assert(cap >= used[slot]);
    *size = used[slot];
    memcpy(out, response[slot], used[slot]);
    return status[slot];
}
uint64_t ow_rewrite(const char *text,size_t n,char *out,size_t cap) { (void)text; (void)n; (void)out; (void)cap; return 0; }
int ow_prefetch(uint8_t *buf,size_t cap) { (void)buf; (void)cap; return 0; }
int ow_prefetch_slot(void) { return 0; }
int ow_speech(const uint8_t *pcm,size_t n) { (void)pcm; (void)n; return 1; }
void ow_snapshot(const uint8_t *p,size_t n) { (void)p; (void)n; }
