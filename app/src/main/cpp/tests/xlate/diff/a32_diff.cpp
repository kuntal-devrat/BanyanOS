// Runs single ARM instructions from a vector file for the differential test against Unicorn (a32_diff.py)
#include <sys/mman.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "a32_cpu.h"

using namespace vx;

namespace {

constexpr uint32_t kCode = 0x00100000;
constexpr uint32_t kData = 0x20000000;
constexpr uint32_t kDataLen = 3 * 4096;

uint8_t patternByte(uint32_t i) { return static_cast<uint8_t>((i * 2654435761u) >> 13); }

}  // namespace

int main(int argc, char** argv) {
    if (argc < 3) {
        fprintf(stderr, "usage: a32_diff vectors results\n");
        return 64;
    }
    FILE* in = fopen(argv[1], "r");
    FILE* out = fopen(argv[2], "w");
    if (!in || !out) return 1;

    Process proc;
    proc.setBackend(makeA32Cpu(), makeA32SyscallAbi());
    GuestThread* t = proc.newMainThread();
    if (proc.mem.map(kCode, 4096, PROT_READ | PROT_WRITE | PROT_EXEC, true, "code") < 0) return 1;
    if (proc.mem.map(kData, kDataLen, PROT_READ | PROT_WRITE, true, "data") < 0) return 1;
    uint8_t pristine[kDataLen];
    for (uint32_t i = 0; i < kDataLen; ++i) pristine[i] = patternByte(i);

    char line[1024];
    while (fgets(line, sizeof line, in)) {
        unsigned long long v[17];
        char* p = line;
        int n = 0;
        for (; n < 17; ++n) {
            char* end;
            v[n] = strtoull(p, &end, 16);
            if (end == p) break;
            p = end;
        }
        if (n < 17) continue;
        A32Context& x = static_cast<A32Context&>(*t->ctx);
        A32Regs& s = x.st;
        s = A32Regs();
        for (int i = 0; i < 15; ++i) s.r[i] = static_cast<uint32_t>(v[2 + i]);
        uint32_t f = static_cast<uint32_t>(v[1]);
        s.n = f >> 31;
        s.z = (f >> 30) & 1;
        s.c = (f >> 29) & 1;
        s.v = (f >> 28) & 1;
        s.q = (f >> 27) & 1;
        s.ge = (f >> 16) & 15;
        s.thumb = (f >> 5) & 1;
        s.r[15] = kCode;
        x.attn.store(0);
        memcpy(reinterpret_cast<void*>(kData), pristine, kDataLen);
        uint32_t insn = static_cast<uint32_t>(v[0]);
        memset(reinterpret_cast<void*>(kCode), 0, 4096);
        memcpy(reinterpret_cast<void*>(kCode), &insn, 4);

        StopInfo si = proc.cpu().run(x, 0, 1);
        if (si.reason == StopReason::Illegal) {
            fprintf(out, "UNDEF\n");
            continue;
        }
        if (si.reason == StopReason::Fault) {
            fprintf(out, "FAULT\n");
            continue;
        }
        fprintf(out, "OK");
        for (int i = 0; i < 15; ++i) fprintf(out, " %x", s.r[i]);
        uint32_t flags = (s.n << 31) | (s.z << 30) | (s.c << 29) | (s.v << 28) | (s.q << 27) | (s.ge << 16) | (s.thumb << 5);
        fprintf(out, " %x %x", s.r[15], flags);
        const uint8_t* d = reinterpret_cast<const uint8_t*>(kData);
        for (uint32_t i = 0; i < kDataLen; ++i) {
            if (d[i] != pristine[i]) fprintf(out, " %x=%x", i, d[i]);
        }
        fprintf(out, "\n");
    }
    fclose(out);
    return 0;
}
