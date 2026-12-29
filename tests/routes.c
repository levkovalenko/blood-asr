#include "../win/routes.h"
#include <assert.h>
#include "../win/segments.h"
#include <string.h>

int main(void) {
    wchar_t asr[640] = L"https://asr:8443/";
    wchar_t llm[640] = L"http://127.0.0.1:8000/proxy/v1/";
    wchar_t full[640] = L"https://server/v1/audio/transcriptions";
    wchar_t custom[640] = L"https://server/asr/custom";
    wchar_t invalid[640] = L"https://";
    assert(normalize(asr,640,200) && !wcscmp(asr,L"https://asr:8443/v1/audio/transcriptions"));
    assert(normalize(llm,640,300) && !wcscmp(llm,L"http://127.0.0.1:8000/proxy/v1/chat/completions"));
    assert(normalize(full,640,200) && !wcscmp(full,L"https://server/v1/audio/transcriptions"));
    assert(!normalize(full,640,300));
    assert(!normalize(invalid,640,200));
    assert(catalog_url(asr,200) && !wcscmp(asr,L"https://asr:8443/v1/models"));
    assert(catalog_url(llm,300) && !wcscmp(llm,L"http://127.0.0.1:8000/proxy/v1/models"));
    assert(normalize(custom,640,200) && !catalog_url(custom,200));
    char label[144];
    assert(format_prefix(label,sizeof label,2,1234,3600234,2)>0);
    assert(!strcmp(label,"2\r\n00:00:01,234 --> 01:00:00,234\r\n"));
    assert(format_prefix(label,sizeof label,3,2000,8400,1)>0);
    assert(!strcmp(label,"1\r\n00:00:02.000 --> 00:00:08.400\r\n"));
    assert(format_prefix(label,sizeof label,1,1234,8000,1)>0);
    assert(!strcmp(label,"**00:00:01**  \r\n"));
    return 0;
}
