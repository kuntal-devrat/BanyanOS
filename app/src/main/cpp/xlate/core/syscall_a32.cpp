#include <fcntl.h>

#include <cerrno>

#include "guest_mem.h"
#include "process.h"
#include "syscall.h"

namespace vx {

namespace {

// ARM EABI numbers, names are canonical (mmap is mmap2, fcntl is fcntl64, getrlimit is ugetrlimit)
const SysNameEntry kA32Table[] = {
    {0, "restart_syscall"}, {1, "exit"}, {2, "fork"}, {3, "read"}, {4, "write"}, {5, "open"}, {6, "close"},
    {8, "creat"}, {10, "unlink"}, {11, "execve"}, {12, "chdir"}, {13, "time"}, {19, "lseek"}, {20, "getpid"},
    {24, "getuid"}, {33, "access"}, {37, "kill"}, {38, "rename"}, {39, "mkdir"}, {40, "rmdir"}, {41, "dup"},
    {42, "pipe"}, {43, "times"}, {45, "brk"}, {47, "getgid"}, {49, "geteuid"}, {50, "getegid"}, {54, "ioctl"},
    {60, "umask"}, {63, "dup2"}, {64, "getppid"}, {66, "setsid"}, {75, "setrlimit"}, {77, "getrusage"},
    {78, "gettimeofday"}, {85, "readlink"}, {91, "munmap"}, {114, "wait4"}, {116, "sysinfo"}, {118, "fsync"},
    {120, "clone"}, {122, "uname"}, {125, "mprotect"}, {132, "getpgid"}, {133, "fchdir"}, {140, "llseek"},
    {143, "flock"}, {144, "msync"}, {145, "readv"}, {146, "writev"}, {147, "getsid"}, {148, "fdatasync"},
    {150, "mlock"}, {151, "munlock"}, {155, "sched_getparam"}, {156, "sched_setscheduler"},
    {157, "sched_getscheduler"}, {158, "sched_yield"}, {159, "sched_get_priority_max"},
    {160, "sched_get_priority_min"}, {162, "nanosleep"}, {163, "mremap"}, {168, "poll"}, {172, "prctl"},
    {173, "rt_sigreturn"}, {174, "rt_sigaction"}, {175, "rt_sigprocmask"}, {176, "sigpending"},
    {177, "rt_sigtimedwait"}, {179, "rt_sigsuspend"}, {180, "pread64"}, {181, "pwrite64"}, {183, "getcwd"},
    {184, "capget"}, {186, "sigaltstack"}, {190, "vfork"}, {191, "getrlimit"}, {192, "mmap"},
    {193, "truncate64"}, {194, "ftruncate64"}, {195, "stat64"}, {196, "lstat64"}, {197, "fstat64"},
    {199, "getuid"}, {200, "getgid"}, {201, "geteuid"}, {202, "getegid"}, {205, "getgroups"}, {213, "setuid"},
    {214, "setgid"}, {217, "getdents64"}, {220, "madvise"}, {221, "fcntl"}, {224, "gettid"}, {238, "tkill"},
    {240, "futex"}, {241, "sched_setaffinity"}, {242, "sched_getaffinity"}, {248, "exit_group"},
    {250, "epoll_create1"}, {251, "epoll_ctl"}, {252, "epoll_wait"}, {256, "set_tid_address"},
    {263, "clock_gettime"}, {264, "clock_getres"}, {265, "clock_nanosleep"}, {266, "statfs64"},
    {267, "fstatfs64"}, {268, "tgkill"}, {270, "fadvise64"}, {281, "socket"}, {282, "bind"}, {283, "connect"},
    {284, "listen"}, {285, "accept"}, {286, "getsockname"}, {287, "getpeername"}, {288, "socketpair"},
    {290, "sendto"}, {292, "recvfrom"}, {293, "shutdown"}, {294, "setsockopt"}, {295, "getsockopt"},
    {322, "openat"}, {323, "mkdirat"}, {327, "fstatat64"}, {328, "unlinkat"}, {329, "renameat"},
    {332, "readlinkat"}, {334, "faccessat"}, {335, "pselect6"}, {336, "ppoll"}, {338, "set_robust_list"},
    {345, "getcpu"}, {346, "epoll_pwait"}, {348, "utimensat"}, {356, "eventfd2"}, {357, "epoll_create1"},
    {358, "dup3"}, {359, "pipe2"}, {366, "accept4"}, {369, "prlimit64"}, {384, "getrandom"},
    {385, "memfd_create"}, {389, "membarrier"}, {398, "rseq"}, {403, "clock_gettime64"},
    {406, "clock_getres_time64"}, {407, "clock_nanosleep_time64"}, {422, "futex_time64"},
};

class A32Abi : public SyscallAbi {
public:
    A32Abi() { setTable(kA32Table, sizeof kA32Table / sizeof kA32Table[0]); }

    Isa isa() const override { return Isa::Arm; }
    unsigned wordSize() const override { return 4; }
    const char* machineName() const override { return "armv7l"; }
    bool epollPacked() const override { return false; }

    OpenFlagBits openFlagBits() const override {
        OpenFlagBits b;
        b.directory = 040000;
        b.nofollow = 0100000;
        b.direct = 0200000;
        b.largefile = 0400000;
        return b;
    }

    void canonicalize(Sys id, uint64_t a[6]) const override {
        for (int i = 0; i < 6; ++i) a[i] &= 0xffffffffull;
        switch (id) {
            case Sys::mmap: a[5] <<= 12; break;
            case Sys::pread64:
            case Sys::pwrite64: a[3] = a[4] | (a[5] << 32); break;
            case Sys::ftruncate64:
            case Sys::truncate64: a[1] = a[2] | (a[3] << 32); break;
            default: break;
        }
    }

    bool archSyscall(GuestThread& t, uint64_t nr, const uint64_t a[6], int64_t* ret) override {
        if (nr == 0xF0005) {
            t.proc->cpu().setTls(*t.ctx, a[0] & 0xffffffffull);
            *ret = 0;
            return true;
        }
        if (nr == 0xF0002) {
            uint64_t lo = a[0] & 0xffffffffull, hi = a[1] & 0xffffffffull;
            if (hi > lo) t.proc->invalidateCode(lo, hi - lo);
            *ret = 0;
            return true;
        }
        return false;
    }

    int putStat(uint64_t g, const struct stat& st) const override {
        uint8_t b[104] = {0};
        st64(b + 0, st.st_dev);
        st32(b + 12, static_cast<uint32_t>(st.st_ino));
        st32(b + 16, st.st_mode);
        st32(b + 20, static_cast<uint32_t>(st.st_nlink));
        st32(b + 24, st.st_uid);
        st32(b + 28, st.st_gid);
        st64(b + 32, st.st_rdev);
        st64(b + 48, static_cast<uint64_t>(st.st_size));
        st32(b + 56, static_cast<uint32_t>(st.st_blksize));
        st64(b + 64, static_cast<uint64_t>(st.st_blocks));
        st32(b + 72, static_cast<uint32_t>(st.st_atim.tv_sec));
        st32(b + 76, static_cast<uint32_t>(st.st_atim.tv_nsec));
        st32(b + 80, static_cast<uint32_t>(st.st_mtim.tv_sec));
        st32(b + 84, static_cast<uint32_t>(st.st_mtim.tv_nsec));
        st32(b + 88, static_cast<uint32_t>(st.st_ctim.tv_sec));
        st32(b + 92, static_cast<uint32_t>(st.st_ctim.tv_nsec));
        st64(b + 96, st.st_ino);
        return mem_ && mem_->write(g, b, sizeof b) ? 0 : -EFAULT;
    }

    int sigReturn(GuestThread& t) override {
        (void)t;
        return -ENOSYS;
    }
};

}  // namespace

std::unique_ptr<SyscallAbi> makeA32SyscallAbi() { return std::make_unique<A32Abi>(); }

}  // namespace vx
