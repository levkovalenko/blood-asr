// Linked into dictation-test.exe only. Exercise all model plumbing without any weights.
#include "../win/local.h"
static int token;
static void *open_test(const ModelBytes *files,size_t count) {
    return count==1 && files[0].size==3244 && !memcmp(files[0].bytes,"RIFF",4)?&token:NULL;
}
static void close_test(void *handle) { (void)handle; }
static size_t run_test(const void *handle,const char *lang,const char *rules,const BYTE *pcm,size_t n,
                       int preview,AbortCheck cancel,void *ctx,BYTE *out,size_t cap) {
    (void)rules;
    if (handle!=&token || strcmp(lang,"uk") || n<2000 || n%2 || !memcmp(pcm,"RIFF",4) || cancel(ctx)) return 0;
    const char *json=preview?"{\"text\":\"Черновик\"}":"{\"text\":\"Проверка локального режима.\"}";
    if (strlen(json)>cap) return 0;
    memcpy(out,json,strlen(json));
    return strlen(json);
}
const LocalEngine test_engine={open_test,close_test,run_test};
