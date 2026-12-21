#include <stdarg.h>

#include "rt.h"

#if defined(__arm__)
static long rt_sys3(long n, long a, long b, long c) {
    register long r7 __asm__("r7") = n;
    register long r0 __asm__("r0") = a;
    register long r1 __asm__("r1") = b;
    register long r2 __asm__("r2") = c;
    __asm__ volatile("svc 0" : "+r"(r0) : "r"(r7), "r"(r1), "r"(r2) : "memory");
    return r0;
}
#define SYS_WRITE 4
#define SYS_EXIT 248
#elif defined(__x86_64__)
static long rt_sys3(long n, long a, long b, long c) {
    long r;
    __asm__ volatile("syscall" : "=a"(r) : "0"(n), "D"(a), "S"(b), "d"(c) : "rcx", "r11", "memory");
    return r;
}
#define SYS_WRITE 1
#define SYS_EXIT 231
#else
#error unsupported architecture
#endif

void rt_write(int fd, const void* p, u32 n) { rt_sys3(SYS_WRITE, fd, (long)p, (long)n); }

void rt_exit(int code) {
    for (;;) rt_sys3(SYS_EXIT, code, 0, 0);
}

u32 rt_strlen(const char* s) {
    u32 n = 0;
    while (s[n]) ++n;
    return n;
}

static char outbuf[512];
static u32 outlen;

static void flush(void) {
    if (outlen) rt_write(1, outbuf, outlen);
    outlen = 0;
}

static void putc_(char c) {
    outbuf[outlen++] = c;
    if (outlen == sizeof outbuf) flush();
}

static void put_num(u64 v, int base, int upper, int width, int zero, int neg) {
    char tmp[24];
    int n = 0;
    do {
        int d = (int)(v % (u64)base);
        tmp[n++] = (char)(d < 10 ? '0' + d : (upper ? 'A' : 'a') + d - 10);
        v /= (u64)base;
    } while (v);
    if (neg) ++n, tmp[n - 1] = '-';
    while (n < width) tmp[n++] = zero ? '0' : ' ';
    if (zero && neg && tmp[n - 1] == '0') {
        for (int i = 0; i < n; ++i) {
            if (tmp[i] == '-') {
                tmp[i] = '0';
                tmp[n - 1] = '-';
                break;
            }
        }
    }
    while (n) putc_(tmp[--n]);
}

void rt_printf(const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    for (; *fmt; ++fmt) {
        if (*fmt != '%') {
            putc_(*fmt);
            continue;
        }
        ++fmt;
        int zero = 0, width = 0, lng = 0;
        if (*fmt == '0') zero = 1, ++fmt;
        while (*fmt >= '0' && *fmt <= '9') width = width * 10 + (*fmt++ - '0');
        while (*fmt == 'l') ++lng, ++fmt;
        switch (*fmt) {
            case 'd': {
                s64 v = lng >= 2 ? va_arg(ap, s64) : (s64)va_arg(ap, s32);
                if (v < 0) put_num((u64)(-(v + 1)) + 1, 10, 0, width, zero, 1);
                else put_num((u64)v, 10, 0, width, zero, 0);
                break;
            }
            case 'u': put_num(lng >= 2 ? va_arg(ap, u64) : (u64)va_arg(ap, u32), 10, 0, width, zero, 0); break;
            case 'x': put_num(lng >= 2 ? va_arg(ap, u64) : (u64)va_arg(ap, u32), 16, 0, width, zero, 0); break;
            case 'X': put_num(lng >= 2 ? va_arg(ap, u64) : (u64)va_arg(ap, u32), 16, 1, width, zero, 0); break;
            case 'c': putc_((char)va_arg(ap, int)); break;
            case 's': {
                const char* s = va_arg(ap, const char*);
                while (*s) putc_(*s++);
                break;
            }
            case '%': putc_('%'); break;
            default: putc_('?'); break;
        }
    }
    va_end(ap);
    flush();
}

#if defined(__x86_64__)
__attribute__((force_align_arg_pointer))
#endif
void _start(void) {
    rt_exit(main());
}
