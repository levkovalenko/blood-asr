#pragma once
#include <wchar.h>

static const wchar_t *suffix(int base) {
    return base == 200 ? L"/audio/transcriptions" : L"/chat/completions";
}

static int ends(const wchar_t *s, const wchar_t *tail) {
    size_t n = wcslen(s), k = wcslen(tail);
    return n >= k && wcscmp(s+n-k, tail) == 0;
}

static int normalize(wchar_t *url, size_t cap, int base) {
    wchar_t *host = wcsstr(url, L"://");
    size_t n = wcslen(url);
    if (!host || !host[3] || host[3] == L'/' || n + 32 > cap) return 0;
    while (n && url[n-1] == L'/') url[--n] = 0;
    if (!wcschr(host+3, L'/')) wcscat(url, L"/v1");
    if (ends(url, L"/v1")) wcscat(url, suffix(base));
    if (ends(url, suffix(base == 200 ? 300 : 200))) return 0;
    return 1;
}

static int catalog_url(wchar_t *url, int base) {
    if (!ends(url, suffix(base))) return 0;
    url[wcslen(url)-wcslen(suffix(base))] = 0;
    wcscat(url, L"/models");
    return 1;
}
