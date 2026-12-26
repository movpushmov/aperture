// Only the worker thread reads this pipe. Child ownership, cancellation and
// timeouts are handled by std/process in the parent. No named endpoint.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdlib.h>
#include <string.h>
#define API __declspec(dllexport)

int ap_live;
void ap_end_request(void);

API int ap_live_enabled(void) {
    const char *value = getenv("APERTURE_LIVE");
    return !value || strcmp(value, "0");
}

API const char *ap_live_next(void) {
    static char line[65536];
    HANDLE input = GetStdHandle(STD_INPUT_HANDLE);
    if (GetFileType(input) != FILE_TYPE_PIPE) return NULL;
    DWORD used = 0;
    while (used < sizeof(line) - 1) {
        DWORD count;
        if (!ReadFile(input, line + used, (DWORD)sizeof(line) - used - 1, &count, NULL) || !count) return NULL;
        if (memchr(line + used, 0, count)) return NULL;
        char *end = memchr(line + used, '\n', count);
        used += count;
        if (end) {
            if (end != line + used - 1) return NULL; // no pipelining
            *end = 0;
            ap_live = 1;
            return line;
        }
    }
    return NULL;
}

API int ap_live_reply(const char *json) {
    ap_end_request();
    if (!json || strlen(json) >= 65535 || strchr(json, '\n')) return 0;
    HANDLE output = GetStdHandle(STD_OUTPUT_HANDLE);
    DWORD count, length = (DWORD)strlen(json);
    return WriteFile(output, json, length, &count, NULL) && count == length &&
           WriteFile(output, "\n", 1, &count, NULL) && count == 1;
}
