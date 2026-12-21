#pragma once
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/uio.h>
#include <ctime>
#include <memory>
#include <string>
#include <vector>

#include "vx_common.h"

namespace vx {

struct GuestThread;
class GuestMem;

#define VX_SYS_LIST(X) \
    X(read) X(write) X(readv) X(writev) X(pread64) X(pwrite64) X(open) X(openat) X(creat) X(close) \
    X(lseek) X(llseek) X(dup) X(dup2) X(dup3) X(pipe) X(pipe2) X(fcntl) X(ioctl) \
    X(stat64) X(lstat64) X(fstat64) X(fstatat64) X(access) X(faccessat) X(unlink) X(unlinkat) \
    X(rename) X(renameat) X(mkdir) X(mkdirat) X(rmdir) X(readlink) X(readlinkat) X(getcwd) X(chdir) \
    X(fchdir) X(getdents64) X(ftruncate64) X(truncate64) X(fsync) X(fdatasync) X(umask) X(chmod) \
    X(fchmod) X(flock) X(mmap) X(munmap) X(mprotect) X(mremap) X(madvise) X(msync) X(mlock) \
    X(munlock) X(brk) X(exit) X(exit_group) X(gettid) X(getpid) X(getppid) X(getuid) X(getgid) \
    X(geteuid) X(getegid) X(set_tid_address) X(set_robust_list) X(futex) X(futex_time64) X(clone) \
    X(sched_yield) X(nanosleep) X(clock_nanosleep) X(clock_gettime) X(clock_getres) X(gettimeofday) \
    X(time) X(getrandom) X(uname) X(getrlimit) X(setrlimit) X(prlimit64) X(getrusage) X(rt_sigaction) \
    X(rt_sigprocmask) X(rt_sigreturn) X(sigaltstack) X(kill) X(tkill) X(tgkill) X(sched_getaffinity) \
    X(sched_setaffinity) X(prctl) X(poll) X(ppoll) X(select) X(pselect6) X(times) X(sysinfo) \
    X(getcpu) X(socket) X(socketpair) X(bind) X(connect) X(listen) X(accept) X(accept4) \
    X(getsockname) X(getpeername) X(shutdown) X(setsockopt) X(getsockopt) X(sendto) X(recvfrom) \
    X(epoll_create1) X(epoll_ctl) X(epoll_wait) X(epoll_pwait) X(eventfd2) X(memfd_create) \
    X(fadvise64) X(sched_getparam) X(sched_setscheduler) X(sched_getscheduler) X(setpriority) \
    X(getpriority) X(clock_gettime64) X(clock_nanosleep_time64) X(clock_getres_time64) X(utimensat) \
    X(wait4) X(execve) X(fork) X(vfork) X(statfs64) X(fstatfs64) X(rseq) X(restart_syscall) \
    X(getpgid) X(setsid) X(getsid) X(setuid) X(setgid) X(getgroups) X(capget) X(membarrier) \
    X(sched_get_priority_max) X(sched_get_priority_min) X(sigpending) X(rt_sigtimedwait) X(rt_sigsuspend)

enum class Sys : uint16_t {
    Invalid = 0,
#define X(n) n,
    VX_SYS_LIST(X)
#undef X
    Count
};

const char* sysName(Sys s);
Sys sysByName(const char* name);

struct SysNameEntry {
    uint32_t nr;
    const char* name;
};

struct OpenFlagBits {
    uint32_t directory;
    uint32_t nofollow;
    uint32_t direct;
    uint32_t largefile;
};

struct CloneArgs {
    uint64_t flags = 0;
    uint64_t stack = 0;
    uint64_t ptid = 0;
    uint64_t tls = 0;
    uint64_t ctid = 0;
};

struct GuestSigAction {
    uint64_t handler = 0;
    uint64_t flags = 0;
    uint64_t restorer = 0;
    uint64_t mask = 0;
};

class SyscallAbi {
public:
    virtual ~SyscallAbi() = default;

    virtual Isa isa() const = 0;
    virtual unsigned wordSize() const = 0;
    virtual const char* machineName() const = 0;
    virtual OpenFlagBits openFlagBits() const = 0;
    virtual bool epollPacked() const = 0;

    // Rewrites the ISA argument layout into the canonical layout the core expects (see README)
    virtual void canonicalize(Sys id, uint64_t a[6]) const = 0;
    virtual bool archSyscall(GuestThread& t, uint64_t nr, const uint64_t a[6], int64_t* ret) {
        (void)t; (void)nr; (void)a; (void)ret;
        return false;
    }
    virtual int putStat(uint64_t g, const struct stat& st) const = 0;
    virtual int sigReturn(GuestThread& t) = 0;
    virtual int64_t cloneChildResult() const { return 0; }

    void setTable(const SysNameEntry* t, size_t n);
    void attach(const GuestMem* m) { mem_ = m; }
    uint64_t numberOf(Sys s) const;
    Sys lookup(uint64_t nr) const { return nr < table_.size() ? table_[nr] : Sys::Invalid; }

    int getTimespec(uint64_t g, struct timespec* out, bool wide = false) const;
    int putTimespec(uint64_t g, const struct timespec& v, bool wide = false) const;
    int getTimeval(uint64_t g, struct timeval* out) const;
    int putTimeval(uint64_t g, const struct timeval& v) const;
    int getIovecs(uint64_t g, uint64_t cnt, std::vector<struct iovec>& out) const;
    int putRlimit(uint64_t g, uint64_t cur, uint64_t max, bool wide) const;
    int getRlimit(uint64_t g, uint64_t* cur, uint64_t* max, bool wide) const;
    int getSigaction(uint64_t g, GuestSigAction* out) const;
    int putSigaction(uint64_t g, const GuestSigAction& in) const;
    int putRusage(uint64_t g, const struct rusage& ru) const;
    int putSysinfo(uint64_t g) const;
    int putTms(uint64_t g, uint64_t ticks) const;
    int putUtsname(uint64_t g) const;
    uint32_t openFlagsToHost(uint32_t g) const;
    uint32_t openFlagsFromHost(uint32_t h) const;

protected:
    const GuestMem* mem_ = nullptr;
    uint64_t rdWord(uint64_t addr) const;
    void wrWord(uint64_t addr, uint64_t v) const;

private:
    std::vector<Sys> table_;
};

constexpr int64_t kSysNotImplemented = INT64_MIN;

// Host syscall number for a canonical name, or -1 when the host has none
long hostSyscallNr(Sys s);

std::unique_ptr<SyscallAbi> makeA32SyscallAbi();

}  // namespace vx
