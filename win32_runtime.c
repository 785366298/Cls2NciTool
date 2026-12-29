/* Small freestanding bridge for the Windows build. Only OS DLLs are imported.
   The core itself uses the same C allocation and byte operations on Linux. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stddef.h>

/* Zig's COFF linker requests this symbol even when no TLS is used. */
DWORD _tls_index;

/* The x64 GUI links without a CRT. FPATAN computes atan2(y, x) directly
   on the x87 stack, including quadrants and half turns. */
long double atan2l(long double y, long double x) {
    long double angle;
    __asm__("fpatan" : "=t"(angle) : "0"(x), "u"(y) : "st(1)");
    return angle;
}

void wWinMainCRTStartup(void) {
    ExitProcess((UINT)wWinMain(GetModuleHandleW(NULL), NULL, GetCommandLineW(), SW_SHOWDEFAULT));
}

void *malloc(size_t n) {
    return HeapAlloc(GetProcessHeap(), 0, n);
}
void *realloc(void *p, size_t n) {
    return p ? HeapReAlloc(GetProcessHeap(), 0, p, n) : malloc(n);
}
void free(void *p) {
    if (p) HeapFree(GetProcessHeap(), 0, p);
}

void *memcpy(void *dst, const void *src, size_t n) {
    unsigned char *d = dst;
    const unsigned char *s = src;
    for (size_t i = 0; i < n; ++i) d[i] = s[i];
    return dst;
}
void *memset(void *dst, int ch, size_t n) {
    unsigned char *d = dst;
    for (size_t i = 0; i < n; ++i) d[i] = (unsigned char)ch;
    return dst;
}
int memcmp(const void *a, const void *b, size_t n) {
    const unsigned char *x = a, *y = b;
    for (size_t i = 0; i < n; ++i)
        if (x[i] != y[i]) return x[i] - y[i];
    return 0;
}
size_t strlen(const char *s) {
    const char *end = s;
    while (*end) ++end;
    return (size_t)(end - s);
}
int strcmp(const char *s, const char *t) {
    while (*s && *s == *t) { ++s; ++t; }
    return (unsigned char)*s - (unsigned char)*t;
}
char *strcpy(char *dst, const char *src) {
    char *p = dst;
    while ((*p++ = *src++) != 0) {}
    return dst;
}
char *strchr(const char *s, int ch) {
    while (*s) { if (*s == (char)ch) return (char *)s; ++s; }
    return ch == 0 ? (char *)s : NULL;
}
