// Linked into dictation-test.exe only. Exercise all model plumbing without any weights.
#include "../win/local.h"
static int token,extended;
static void *open_test(const ModelBytes *files,size_t count) {
    if (files[0].size!=3244 || memcmp(files[0].bytes,"RIFF",4)) return NULL;
    if (count==1) return &token;
    return count==2 && files[1].size==3244 && !memcmp(files[1].bytes,"RIFF",4)?&extended:NULL;
}
static void close_test(void *handle) { (void)handle; }
static size_t run_test(const void *handle,const char *lang,const char *rules,const BYTE *pcm,size_t n,
                       int preview,AbortCheck cancel,void *ctx,BYTE *out,size_t cap) {
    (void)rules;
    BOOL mixed=!strcmp(lang,"ru-en"),automatic=!strcmp(lang,"auto");
    if (handle!=(mixed || automatic?&extended:&token) || (!mixed && !automatic && strcmp(lang,"en")) || n<2000 || n%2 || !memcmp(pcm,"RIFF",4) || cancel(ctx)) return 0;
    const char *json=preview?"{\"text\":\"Черновик\"}":"{\"text\":\"Проверка локального режима.\"}";
    if (!preview && mixed) json="{\"text\":\"Запусти Docker Compose.\"}";
    if (!preview && automatic) json="{\"text\":\"Вторая фраза. Next sentence.\"}";
    if (strlen(json)>cap) return 0;
    memcpy(out,json,strlen(json));
    return strlen(json);
}
const LocalEngine test_engine={open_test,close_test,run_test};
