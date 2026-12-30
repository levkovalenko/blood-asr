#include "local.h"

extern void *blood_tiny_open(const ModelBytes *,size_t);
extern void blood_tiny_close(void *);
extern size_t blood_tiny_run(const void *,const char *,const char *,const BYTE *,size_t,int,
                             AbortCheck,void *,BYTE *,size_t);
static const LocalEngine tiny={blood_tiny_open,blood_tiny_close,blood_tiny_run};

#define TG L"https://huggingface.co/TelegramMessenger/TinyASR/resolve/0b8ad96c026b90e3d47e20fa2b3d7b0c87a68239/models/"
static const ModelFile tg_files[]={
    {L"en-ru-uk.tzf.gz", TG L"en-ru-uk.tzf.gz",33400935,"5215d4e6c90b9c119f1267862d83833ba5b6ea9c28c5df4ebefe4265e26f2f53"},
    {L"silero_vad.onnx.gz", TG L"silero_vad.onnx.gz",1936861,"4f4fd094f7d05a852d037c5c190c91fd2c0b87047f4f788da63ad7322e7fbc13"},
    {L"tinylid.bin.gz", TG L"tinylid.bin.gz",3877996,"40237963d6012b31ac8a62a3efe887f0a1a1a07ed6dd99bf0b3e48b739029876"}
};
static const ModelLanguage tg_languages[]={
    {L"ru",L"Русский",FALSE},{L"en",L"English",FALSE},{L"uk",L"Українська",FALSE},
    {L"ru-en",L"Русский + English · бета",TRUE},{L"auto",L"Авто · RU / EN / UK",TRUE}
};

// IDs are stable across catalog reordering and become per-package directory names.
// Adding another engine does not require changing the dialog or the HTTP transport.
#ifdef BLOOD_LOCAL_FIXTURE
extern const LocalEngine test_engine;
static const ModelFile fixture[]={{L"test.bin",
    L"https://raw.githubusercontent.com/levkovalenko/blood-asr/53598382a475fd52d984eb1717021f5fe765e169/tests/silence.wav",
    3244,"2976da01e205a110c9fa41d47659e238a5c6d3c3f3137582f2949853faa201dd"},
    {L"test-lid.bin",
    L"https://raw.githubusercontent.com/levkovalenko/blood-asr/53598382a475fd52d984eb1717021f5fe765e169/tests/silence.wav",
    3244,"2976da01e205a110c9fa41d47659e238a5c6d3c3f3137582f2949853faa201dd"}};
#endif
const LocalModel local_models[]={
    {L"tinyasr-en-ru-uk",L"TinyASR · Telegram",&tiny,tg_languages,COUNT(tg_languages),tg_files,COUNT(tg_files),1},
#ifdef BLOOD_LOCAL_FIXTURE
    {L"fixture",L"Test fixture",&test_engine,tg_languages,COUNT(tg_languages),fixture,COUNT(fixture),1}
#endif
};
const size_t local_count=COUNT(local_models);

const LocalModel *find_local(const WCHAR *id) {
    for (size_t i=0;i<local_count;i++) if (!wcscmp(local_models[i].id,id)) return &local_models[i];
    return NULL;
}
int local_language(const LocalModel *m,const WCHAR *lang) {
    if (m) for (size_t i=0;i<m->language_count;i++) if (!wcscmp(m->languages[i].code,lang)) return (int)i;
    return -1;
}
BOOL local_selected(const Settings *s) { return !wcsncmp(s->url,L"local:",6); }
