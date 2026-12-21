#include "vx_common.h"

#include <cstdio>

namespace vx {

namespace {
LogSink g_sink = nullptr;
LogLevel g_level = LogLevel::Warn;
}  // namespace

void setLogSink(LogSink sink) { g_sink = sink; }
void setLogLevel(LogLevel level) { g_level = level; }
LogLevel logLevel() { return g_level; }

void logf(LogLevel level, const char* fmt, ...) {
    if (static_cast<int>(level) > static_cast<int>(g_level)) return;
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    if (g_sink) {
        g_sink(level, buf);
        return;
    }
    fprintf(stderr, "[vx] %s\n", buf);
}

const char* isaName(Isa isa) {
    switch (isa) {
        case Isa::Arm: return "arm";
        case Isa::X86: return "x86";
        case Isa::X86_64: return "x86_64";
        case Isa::Arm64: return "arm64";
        default: return "none";
    }
}

}  // namespace vx
