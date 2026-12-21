#pragma once
typedef unsigned long long u64;
typedef long long s64;
typedef unsigned int u32;
typedef int s32;
typedef unsigned short u16;
typedef short s16;
typedef unsigned char u8;
typedef signed char s8;

void rt_write(int fd, const void* p, u32 n);
void rt_exit(int code) __attribute__((noreturn));
void rt_printf(const char* fmt, ...);
u32 rt_strlen(const char* s);
int main(void);
