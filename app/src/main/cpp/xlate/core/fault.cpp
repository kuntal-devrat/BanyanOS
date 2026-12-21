#include "fault.h"

#include <signal.h>

#include <atomic>
#include <mutex>

namespace vx {

namespace {
thread_local FaultCatcher* tl_catcher = nullptr;
struct sigaction g_oldSegv;
struct sigaction g_oldBus;
std::once_flag g_once;
std::atomic<bool> g_ok{false};

void chain(const struct sigaction& old, int sig, siginfo_t* si, void* uc) {
    if (old.sa_flags & SA_SIGINFO) {
        old.sa_sigaction(sig, si, uc);
    } else if (old.sa_handler != SIG_DFL && old.sa_handler != SIG_IGN) {
        old.sa_handler(sig);
    } else {
        struct sigaction dfl;
        sigemptyset(&dfl.sa_mask);
        dfl.sa_flags = 0;
        dfl.sa_handler = SIG_DFL;
        sigaction(sig, &dfl, nullptr);
    }
}

void onFault(int sig, siginfo_t* si, void* uc) {
    FaultCatcher* fc = tl_catcher;
    if (fc) {
        fc->addr = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(si->si_addr));
        fc->sig = sig;
        siglongjmp(fc->jb, 1);
    }
    chain(sig == SIGSEGV ? g_oldSegv : g_oldBus, sig, si, uc);
}
}  // namespace

FaultCatcher*& faultCatcherSlot() { return tl_catcher; }

bool installFaultHandler() {
    std::call_once(g_once, [] {
        struct sigaction sa;
        sigemptyset(&sa.sa_mask);
        sa.sa_flags = SA_SIGINFO | SA_NODEFER;
        sa.sa_sigaction = onFault;
        bool a = sigaction(SIGSEGV, &sa, &g_oldSegv) == 0;
        bool b = sigaction(SIGBUS, &sa, &g_oldBus) == 0;
        g_ok.store(a && b);
    });
    return g_ok.load();
}

}  // namespace vx
