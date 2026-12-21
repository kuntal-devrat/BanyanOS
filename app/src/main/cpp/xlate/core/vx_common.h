#pragma once
#include <cstdarg>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace vx {

enum class LogLevel { Error = 0, Warn = 1, Info = 2, Debug = 3 };

using LogSink = void (*)(LogLevel, const char*);

void setLogSink(LogSink sink);
void setLogLevel(LogLevel level);
LogLevel logLevel();
void logf(LogLevel level, const char* fmt, ...) __attribute__((format(printf, 2, 3)));

enum class Isa { None, Arm, X86, X86_64, Arm64 };

const char* isaName(Isa isa);

inline uint32_t ld32(const void* p) { uint32_t v; std::memcpy(&v, p, 4); return v; }
inline uint16_t ld16(const void* p) { uint16_t v; std::memcpy(&v, p, 2); return v; }
inline uint64_t ld64(const void* p) { uint64_t v; std::memcpy(&v, p, 8); return v; }
inline void st32(void* p, uint32_t v) { std::memcpy(p, &v, 4); }
inline void st16(void* p, uint16_t v) { std::memcpy(p, &v, 2); }
inline void st64(void* p, uint64_t v) { std::memcpy(p, &v, 8); }

inline bool addOverflows(uint64_t a, uint64_t b) { return a + b < a; }
inline uint64_t alignUp(uint64_t v, uint64_t a) { return (v + a - 1) & ~(a - 1); }
inline uint64_t alignDown(uint64_t v, uint64_t a) { return v & ~(a - 1); }

constexpr uint64_t kPage = 4096;

}  // namespace vx
