#include <fcntl.h>
#include <unistd.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "../a32/a32_cpu.h"
#include "../core/cpu_registry.h"
#include "../core/elf_loader.h"
#include "../core/process.h"

extern char** environ;

namespace {

constexpr uint64_t kMaxProgramBytes = 256ull << 20;

void usage() {
    fprintf(stderr,
            "usage: vinex [--coverage] [--stats] [--trace] [--no-env] program [args...]\n"
            "Runs a guest ELF program with translated Linux system calls.\n"
            "VINEX_LIB_PATH (colon separated) lists folders searched for DT_NEEDED libraries.\n");
}

bool readFile(const std::string& path, std::vector<uint8_t>& out) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return false;
    f.seekg(0, std::ios::end);
    std::streamoff n = f.tellg();
    if (n < 0 || static_cast<uint64_t>(n) > kMaxProgramBytes) return false;
    f.seekg(0);
    out.resize(static_cast<size_t>(n));
    return n == 0 || static_cast<bool>(f.read(reinterpret_cast<char*>(out.data()), n));
}

std::vector<std::string> libDirs(const std::string& programPath) {
    std::vector<std::string> dirs;
    size_t slash = programPath.rfind('/');
    dirs.push_back(slash == std::string::npos ? "." : programPath.substr(0, slash));
    const char* env = getenv("VINEX_LIB_PATH");
    std::string list = env ? env : "";
    size_t pos = 0;
    while (pos <= list.size() && !list.empty()) {
        size_t colon = list.find(':', pos);
        std::string d = list.substr(pos, colon == std::string::npos ? std::string::npos : colon - pos);
        if (!d.empty()) dirs.push_back(d);
        if (colon == std::string::npos) break;
        pos = colon + 1;
    }
    return dirs;
}

}  // namespace

int main(int argc, char** argv) {
    vx::registerA32Backend();
    bool coverage = false, trace = false, noEnv = false, stats = false;
    int i = 1;
    for (; i < argc && argv[i][0] == '-'; ++i) {
        if (!strcmp(argv[i], "--coverage")) coverage = true;
        else if (!strcmp(argv[i], "--stats")) stats = true;
        else if (!strcmp(argv[i], "--trace")) trace = true;
        else if (!strcmp(argv[i], "--no-env")) noEnv = true;
        else if (!strcmp(argv[i], "--")) {
            ++i;
            break;
        } else {
            usage();
            return 64;
        }
    }
    if (i >= argc) {
        usage();
        return 64;
    }
    std::string program = argv[i];
    std::vector<std::string> guestArgv(argv + i, argv + argc);
    std::vector<std::string> guestEnv;
    if (!noEnv) {
        for (char** e = environ; e && *e; ++e) guestEnv.emplace_back(*e);
    }
    if (trace) vx::setLogLevel(vx::LogLevel::Debug);

    std::vector<uint8_t> image;
    if (!readFile(program, image)) {
        fprintf(stderr, "vinex: cannot read %s\n", program.c_str());
        return 1;
    }
    vx::ElfInfo info;
    std::string err;
    if (!vx::elfIdentify(image.data(), image.size(), &info, &err)) {
        fprintf(stderr, "vinex: %s: %s\n", program.c_str(), err.c_str());
        return 1;
    }
    const vx::CpuBackend* backend = vx::findCpuBackend(info.machine);
    if (!backend) {
        fprintf(stderr, "vinex: no CPU backend for this ISA yet (ELF machine %d)\n", info.machine);
        return 2;
    }

    vx::ProcessConfig cfg;
    cfg.low32 = !info.is64;
    vx::Process proc(cfg);
    proc.setBackend(backend->makeCpu(), backend->makeAbi());

    std::vector<std::string> dirs = libDirs(program);
    vx::ElfLoader loader(proc.mem, [&dirs](const std::string& needed, std::vector<uint8_t>& out) {
        for (const auto& d : dirs) {
            if (readFile(d + "/" + needed, out)) return true;
        }
        return false;
    });
    vx::ElfModule* exe = loader.load(image.data(), image.size(), program, &err);
    if (!exe) {
        fprintf(stderr, "vinex: %s\n", err.c_str());
        return 1;
    }
    vx::GuestThread* main = proc.newMainThread();
    if (!main || !proc.prepareStart(*main, *exe, guestArgv, guestEnv, &err)) {
        fprintf(stderr, "vinex: %s\n", err.empty() ? "cannot start the program" : err.c_str());
        return 1;
    }

    auto t0 = std::chrono::steady_clock::now();
    int code = proc.runMain(*main);
    double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    fflush(stdout);
    if (stats) {
        uint64_t insns = 0;
        for (vx::GuestThread* t : proc.threads()) insns += t->ctx->insnCount;
        fprintf(stderr, "vinex: %llu instructions in %.3f s, %.1f MIPS\n", static_cast<unsigned long long>(insns), secs,
                secs > 0 ? static_cast<double>(insns) / secs / 1e6 : 0.0);
    }
    if (coverage) {
        fprintf(stderr, "vinex: %llu syscalls, %llu unknown\n", static_cast<unsigned long long>(proc.syscallCount()),
                static_cast<unsigned long long>(proc.unknownSyscalls()));
        for (const auto& u : proc.unknownSyscallList()) {
            fprintf(stderr, "  unknown syscall %llu x%llu\n", static_cast<unsigned long long>(u.first),
                    static_cast<unsigned long long>(u.second));
        }
        std::string rep = proc.cpu().coverageReport();
        if (!rep.empty()) fprintf(stderr, "%s\n", rep.c_str());
    }
    fflush(stderr);
    _exit(code);
}
