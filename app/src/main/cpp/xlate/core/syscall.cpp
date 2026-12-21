#ifndef _FILE_OFFSET_BITS
#define _FILE_OFFSET_BITS 64
#endif
#include "syscall.h"

#include <fcntl.h>
#include <poll.h>
#include <sched.h>
#include <signal.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/random.h>
#include <sys/sysinfo.h>
#include <sys/syscall.h>
#include <sys/time.h>
#include <sys/times.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <climits>
#include <type_traits>

#include "guest_mem.h"
#include "process.h"

namespace vx {

namespace {

const char* const kSysNames[] = {
    "invalid",
#define X(n) #n,
    VX_SYS_LIST(X)
#undef X
};

constexpr uint64_t kMaxIo = 0x7ffff000;
constexpr int kFutexWait = 0, kFutexWake = 1, kFutexRequeue = 3, kFutexCmpRequeue = 4, kFutexWaitBitset = 9, kFutexWakeBitset = 10;
constexpr uint64_t kBit9 = 1ull << 8, kBit19 = 1ull << 18;

template <class T>
long toLong(T v) {
    if constexpr (std::is_pointer<T>::value) return static_cast<long>(reinterpret_cast<uintptr_t>(v));
    else return static_cast<long>(v);
}

template <class... A>
int64_t hostCall(Sys id, A... args) {
    long nr = hostSyscallNr(id);
    if (nr < 0) return -ENOSYS;
    long v[7] = {toLong(args)..., 0};
    long r = ::syscall(nr, v[0], v[1], v[2], v[3], v[4], v[5]);
    return r < 0 ? -errno : r;
}

int64_t errnoRet(int64_t r) { return r < 0 ? -errno : r; }

struct Sc {
    GuestThread& t;
    Process& p;
    GuestMem& mem;
    SyscallAbi& abi;
    uint64_t* a;
    unsigned ws;

    bool rd(uint64_t g, uint64_t n) const { return n == 0 || (!addOverflows(g, n) && mem.isMapped(g, n, PROT_READ)); }
    bool wr(uint64_t g, uint64_t n) const { return n == 0 || (!addOverflows(g, n) && mem.isMapped(g, n, PROT_WRITE)); }
    int64_t sw(uint64_t v) const { return ws == 4 ? static_cast<int32_t>(v) : static_cast<int64_t>(v); }
    int fd(int i) const { return static_cast<int32_t>(a[i]); }
    bool path(int i, std::string& s) const { return mem.readCString(a[i], s, 4096); }
    int64_t put(uint64_t g, const void* src, uint64_t n) const { return mem.write(g, src, n) ? 0 : -EFAULT; }
};

int64_t doFile(Sc& c, Sys id) {
    uint64_t* a = c.a;
    std::string path;
    switch (id) {
        case Sys::read: {
            uint64_t n = std::min<uint64_t>(a[2], kMaxIo);
            if (!c.wr(a[1], n)) return -EFAULT;
            return hostCall(Sys::read, c.fd(0), a[1], n);
        }
        case Sys::write: {
            uint64_t n = std::min<uint64_t>(a[2], kMaxIo);
            if (!c.rd(a[1], n)) return -EFAULT;
            return hostCall(Sys::write, c.fd(0), a[1], n);
        }
        case Sys::pread64: {
            uint64_t n = std::min<uint64_t>(a[2], kMaxIo);
            if (!c.wr(a[1], n)) return -EFAULT;
            return errnoRet(::pread(c.fd(0), reinterpret_cast<void*>(a[1]), n, static_cast<off_t>(a[3])));
        }
        case Sys::pwrite64: {
            uint64_t n = std::min<uint64_t>(a[2], kMaxIo);
            if (!c.rd(a[1], n)) return -EFAULT;
            return errnoRet(::pwrite(c.fd(0), reinterpret_cast<const void*>(a[1]), n, static_cast<off_t>(a[3])));
        }
        case Sys::readv:
        case Sys::writev: {
            if (a[2] > 1024) return -EINVAL;
            std::vector<struct iovec> v;
            int r = c.abi.getIovecs(a[1], a[2], v);
            if (r) return r;
            uint64_t total = 0;
            for (const iovec& e : v) {
                total += e.iov_len;
                if (total > kMaxIo) return -EINVAL;
                uint64_t b = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(e.iov_base));
                if (!(id == Sys::readv ? c.wr(b, e.iov_len) : c.rd(b, e.iov_len))) return -EFAULT;
            }
            int n = static_cast<int>(v.size());
            return errnoRet(id == Sys::readv ? ::readv(c.fd(0), v.data(), n) : ::writev(c.fd(0), v.data(), n));
        }
        case Sys::open:
        case Sys::creat:
        case Sys::openat: {
            int at = id == Sys::openat ? 1 : 0;
            if (!c.path(at, path)) return -EFAULT;
            uint32_t gf = id == Sys::creat ? (O_CREAT | O_WRONLY | O_TRUNC) : static_cast<uint32_t>(a[at + 1]);
            mode_t mode = id == Sys::creat ? static_cast<mode_t>(a[1]) : static_cast<mode_t>(a[at + 2]);
            int dirfd = at ? c.fd(0) : AT_FDCWD;
            return errnoRet(::openat(dirfd, path.c_str(), static_cast<int>(c.abi.openFlagsToHost(gf)), mode));
        }
        case Sys::close: return hostCall(Sys::close, c.fd(0));
        case Sys::lseek: {
            off_t r = ::lseek(c.fd(0), static_cast<off_t>(c.sw(a[1])), static_cast<int>(a[2]));
            if (r < 0) return -errno;
            if (c.ws == 4 && r > 0x7fffffff) return -EOVERFLOW;
            return r;
        }
        case Sys::llseek: {
            off_t r = ::lseek(c.fd(0), static_cast<off_t>((a[1] << 32) | (a[2] & 0xffffffffu)), static_cast<int>(a[4]));
            if (r < 0) return -errno;
            int64_t out = r;
            return c.put(a[3], &out, 8);
        }
        case Sys::dup: return hostCall(Sys::dup, c.fd(0));
        case Sys::dup2: return errnoRet(::dup2(c.fd(0), c.fd(1)));
        case Sys::dup3: return errnoRet(::dup3(c.fd(0), c.fd(1), static_cast<int>(c.abi.openFlagsToHost(static_cast<uint32_t>(a[2])))));
        case Sys::pipe:
        case Sys::pipe2: {
            int fds[2];
            int fl = id == Sys::pipe2 ? static_cast<int>(c.abi.openFlagsToHost(static_cast<uint32_t>(a[1]))) : 0;
            if (!c.wr(a[0], 8)) return -EFAULT;
            if (::pipe2(fds, fl) < 0) return -errno;
            int32_t o[2] = {fds[0], fds[1]};
            return c.put(a[0], o, 8);
        }
        case Sys::fcntl: {
            int cmd = static_cast<int>(a[1]);
            switch (cmd) {
                case 0: case 1030: return errnoRet(::fcntl(c.fd(0), cmd == 0 ? F_DUPFD : F_DUPFD_CLOEXEC, static_cast<int>(a[2])));
                case 1: case 2: return errnoRet(::fcntl(c.fd(0), cmd == 1 ? F_GETFD : F_SETFD, static_cast<int>(a[2])));
                case 3: {
                    int r = ::fcntl(c.fd(0), F_GETFL);
                    return r < 0 ? -errno : static_cast<int64_t>(c.abi.openFlagsFromHost(static_cast<uint32_t>(r)));
                }
                case 4: return errnoRet(::fcntl(c.fd(0), F_SETFL, static_cast<int>(c.abi.openFlagsToHost(static_cast<uint32_t>(a[2])))));
                default: return -EINVAL;
            }
        }
        case Sys::ioctl: {
            uint64_t req = a[1];
            if (req == 0x5401) {
                uint8_t buf[36];
                if (!c.wr(a[2], sizeof buf)) return -EFAULT;
                if (::ioctl(c.fd(0), 0x5401, buf) < 0) return -errno;
                return c.put(a[2], buf, sizeof buf);
            }
            if (req == 0x5413) {
                uint16_t ws[4];
                if (!c.wr(a[2], sizeof ws)) return -EFAULT;
                if (::ioctl(c.fd(0), 0x5413, ws) < 0) return -errno;
                return c.put(a[2], ws, sizeof ws);
            }
            return -ENOTTY;
        }
        case Sys::stat64:
        case Sys::lstat64: {
            if (!c.path(0, path)) return -EFAULT;
            struct stat st;
            if (::fstatat(AT_FDCWD, path.c_str(), &st, id == Sys::lstat64 ? AT_SYMLINK_NOFOLLOW : 0) < 0) return -errno;
            return c.abi.putStat(a[1], st);
        }
        case Sys::fstat64: {
            struct stat st;
            if (::fstat(c.fd(0), &st) < 0) return -errno;
            return c.abi.putStat(a[1], st);
        }
        case Sys::fstatat64: {
            if (!c.path(1, path)) return -EFAULT;
            struct stat st;
            if (::fstatat(c.fd(0), path.c_str(), &st, static_cast<int>(a[3]) & (AT_SYMLINK_NOFOLLOW | AT_EMPTY_PATH)) < 0) return -errno;
            return c.abi.putStat(a[2], st);
        }
        case Sys::access:
        case Sys::faccessat: {
            int at = id == Sys::faccessat ? 1 : 0;
            if (!c.path(at, path)) return -EFAULT;
            return errnoRet(::faccessat(at ? c.fd(0) : AT_FDCWD, path.c_str(), static_cast<int>(a[at + 1]), 0));
        }
        case Sys::unlink:
        case Sys::unlinkat: {
            int at = id == Sys::unlinkat ? 1 : 0;
            if (!c.path(at, path)) return -EFAULT;
            return errnoRet(::unlinkat(at ? c.fd(0) : AT_FDCWD, path.c_str(), at ? static_cast<int>(a[2]) & AT_REMOVEDIR : 0));
        }
        case Sys::rmdir:
            if (!c.path(0, path)) return -EFAULT;
            return errnoRet(::rmdir(path.c_str()));
        case Sys::mkdir:
        case Sys::mkdirat: {
            int at = id == Sys::mkdirat ? 1 : 0;
            if (!c.path(at, path)) return -EFAULT;
            return errnoRet(::mkdirat(at ? c.fd(0) : AT_FDCWD, path.c_str(), static_cast<mode_t>(a[at + 1])));
        }
        case Sys::rename:
        case Sys::renameat: {
            std::string to;
            int at = id == Sys::renameat ? 1 : 0;
            if (!c.path(at, path) || !c.path(at + 1 + at, to)) return -EFAULT;
            return errnoRet(::renameat(at ? c.fd(0) : AT_FDCWD, path.c_str(), at ? c.fd(2) : AT_FDCWD, to.c_str()));
        }
        case Sys::readlink:
        case Sys::readlinkat: {
            int at = id == Sys::readlinkat ? 1 : 0;
            if (!c.path(at, path)) return -EFAULT;
            uint64_t n = std::min<uint64_t>(a[at + 2], 4096);
            if (!c.wr(a[at + 1], n)) return -EFAULT;
            std::vector<char> buf(n ? n : 1);
            ssize_t r = ::readlinkat(at ? c.fd(0) : AT_FDCWD, path.c_str(), buf.data(), n);
            if (r < 0) return -errno;
            int64_t pr = c.put(a[at + 1], buf.data(), static_cast<uint64_t>(r));
            return pr ? pr : r;
        }
        case Sys::getcwd: {
            char buf[4096];
            if (!::getcwd(buf, sizeof buf)) return -errno;
            uint64_t n = strlen(buf) + 1;
            if (a[1] < n) return -ERANGE;
            int64_t pr = c.put(a[0], buf, n);
            return pr ? pr : static_cast<int64_t>(n);
        }
        case Sys::chdir:
            if (!c.path(0, path)) return -EFAULT;
            return errnoRet(::chdir(path.c_str()));
        case Sys::fchdir: return errnoRet(::fchdir(c.fd(0)));
        case Sys::getdents64: {
            uint64_t n = std::min<uint64_t>(a[2], 1u << 20);
            if (!c.wr(a[1], n)) return -EFAULT;
            return hostCall(Sys::getdents64, c.fd(0), a[1], n);
        }
        case Sys::ftruncate64: return errnoRet(::ftruncate(c.fd(0), static_cast<off_t>(a[1])));
        case Sys::truncate64:
            if (!c.path(0, path)) return -EFAULT;
            return errnoRet(::truncate(path.c_str(), static_cast<off_t>(a[1])));
        case Sys::fsync: return hostCall(Sys::fsync, c.fd(0));
        case Sys::fdatasync: return hostCall(Sys::fdatasync, c.fd(0));
        case Sys::flock: return hostCall(Sys::flock, c.fd(0), static_cast<int>(a[1]));
        case Sys::umask: return ::umask(static_cast<mode_t>(a[0]));
        case Sys::fadvise64: return 0;
        default: return kSysNotImplemented;
    }
}

int64_t doMem(Sc& c, Sys id) {
    uint64_t* a = c.a;
    GuestMem& m = c.mem;
    switch (id) {
        case Sys::mmap: {
            uint64_t len = a[1];
            int prot = static_cast<int>(a[2]) & 7;
            int fl = static_cast<int>(a[3]);
            int fd = c.fd(4);
            int sh = fl & 3;
            if (len == 0 || (sh != 1 && sh != 2)) return -EINVAL;
            if (len > m.limit()) return -ENOMEM;
            len = alignUp(len, kPage);
            bool fixed = (fl & 0x10) != 0;
            if (fl & 0x20) return m.map(a[0], len, prot, fixed, "mmap");
            if (fd < 0) return -EBADF;
            return m.mapFd(a[0], len, prot, fl, fd, a[5], fixed);
        }
        case Sys::munmap:
            if ((a[0] & (kPage - 1)) || a[1] == 0 || a[1] > m.limit()) return -EINVAL;
            return m.unmap(a[0], alignUp(a[1], kPage));
        case Sys::mprotect:
            if ((a[0] & (kPage - 1)) || a[1] > m.limit() || (a[2] & ~7ull)) return -EINVAL;
            return m.protect(a[0], alignUp(a[1], kPage), static_cast<int>(a[2]));
        case Sys::mremap:
            if ((a[3] & ~1ull) || (a[0] & (kPage - 1)) || a[1] > m.limit() || a[2] > m.limit()) return -EINVAL;
            return m.remap(a[0], alignUp(a[1], kPage), alignUp(a[2], kPage), (a[3] & 1) != 0);
        case Sys::madvise: {
            if ((a[0] & (kPage - 1)) || a[1] > m.limit()) return -EINVAL;
            uint64_t n = alignUp(a[1], kPage);
            if (!m.isMapped(a[0], n)) return -ENOMEM;
            if (a[2] == 4) return errnoRet(::madvise(reinterpret_cast<void*>(a[0]), n, MADV_DONTNEED));
            return 0;
        }
        case Sys::msync:
        case Sys::mlock:
        case Sys::munlock: return 0;
        case Sys::brk: return m.brk(a[0]);
        default: return kSysNotImplemented;
    }
}

int64_t doTime(Sc& c, Sys id) {
    uint64_t* a = c.a;
    bool wide = id == Sys::clock_gettime64 || id == Sys::clock_nanosleep_time64 || id == Sys::clock_getres_time64;
    switch (id) {
        case Sys::clock_gettime:
        case Sys::clock_gettime64:
        case Sys::clock_getres:
        case Sys::clock_getres_time64: {
            int clk = c.fd(0);
            if (clk < 0 || clk > 15) return -EINVAL;
            struct timespec ts;
            bool res = id == Sys::clock_getres || id == Sys::clock_getres_time64;
            if ((res ? ::clock_getres(clk, a[1] ? &ts : nullptr) : ::clock_gettime(clk, &ts)) < 0) return -errno;
            if (res && !a[1]) return 0;
            return c.abi.putTimespec(a[1], ts, wide);
        }
        case Sys::gettimeofday: {
            if (a[0]) {
                struct timeval tv;
                ::gettimeofday(&tv, nullptr);
                int r = c.abi.putTimeval(a[0], tv);
                if (r) return r;
            }
            if (a[1]) {
                uint32_t z[2] = {0, 0};
                return c.put(a[1], z, 8);
            }
            return 0;
        }
        case Sys::time: {
            time_t now = ::time(nullptr);
            if (a[0]) {
                uint32_t v = static_cast<uint32_t>(now);
                int64_t r = c.put(a[0], &v, 4);
                if (r) return r;
            }
            return static_cast<int64_t>(static_cast<int32_t>(now));
        }
        case Sys::nanosleep: {
            struct timespec req, rem = {0, 0};
            int r = c.abi.getTimespec(a[0], &req);
            if (r) return r;
            if (a[1] && !c.wr(a[1], c.ws == 4 ? 8 : 16)) return -EFAULT;
            if (::nanosleep(&req, &rem) < 0) {
                int e = errno;
                if (e == EINTR && a[1]) c.abi.putTimespec(a[1], rem);
                return -e;
            }
            return 0;
        }
        case Sys::clock_nanosleep:
        case Sys::clock_nanosleep_time64: {
            struct timespec req, rem = {0, 0};
            int r = c.abi.getTimespec(a[2], &req, wide);
            if (r) return r;
            int clk = c.fd(0), fl = static_cast<int>(a[1]);
            if (clk < 0 || clk > 15 || (fl & ~1)) return -EINVAL;
            int e = ::clock_nanosleep(clk, fl, &req, &rem);
            if (e == EINTR && a[3] && !(fl & 1)) c.abi.putTimespec(a[3], rem, wide);
            return -e;
        }
        default: return kSysNotImplemented;
    }
}

int64_t doFutex(Sc& c, Sys id) {
    uint64_t* a = c.a;
    int op = static_cast<int>(a[1]);
    int cmd = op & 127;
    long hop = (op & (128 | 256)) | cmd;
    if ((a[0] & 3) || !c.rd(a[0], 4)) return (a[0] & 3) ? -EINVAL : -EFAULT;
    switch (cmd) {
        case kFutexWait:
        case kFutexWaitBitset: {
            struct timespec ts;
            struct timespec* pts = nullptr;
            if (a[3]) {
                int r = c.abi.getTimespec(a[3], &ts, id == Sys::futex_time64);
                if (r) return r;
                pts = &ts;
            }
            return hostCall(Sys::futex, a[0], hop, static_cast<uint32_t>(a[2]), pts, 0, cmd == kFutexWaitBitset ? static_cast<uint32_t>(a[5]) : 0u);
        }
        case kFutexWake:
        case kFutexWakeBitset:
            return hostCall(Sys::futex, a[0], hop, static_cast<int>(a[2]), 0, 0, cmd == kFutexWakeBitset ? static_cast<uint32_t>(a[5]) : 0u);
        case kFutexRequeue:
        case kFutexCmpRequeue:
            if ((a[4] & 3) || !c.rd(a[4], 4)) return -EFAULT;
            return hostCall(Sys::futex, a[0], hop, static_cast<int>(a[2]), static_cast<long>(a[3]), a[4], static_cast<uint32_t>(a[5]));
        default: return -ENOSYS;
    }
}

int64_t doProc(Sc& c, Sys id) {
    uint64_t* a = c.a;
    GuestThread& t = c.t;
    Process& p = c.p;
    switch (id) {
        case Sys::exit:
            t.exitCode = static_cast<int>(a[0] & 0xff);
            t.ctx->stopReq = StopReason::ThreadExit;
            t.ctx->stopCode = t.exitCode;
            t.ctx->attn.fetch_or(kAttnStop);
            return 0;
        case Sys::exit_group:
            t.ctx->stopReq = StopReason::ProcessExit;
            t.ctx->stopCode = static_cast<int>(a[0] & 0xff);
            p.requestExit(static_cast<int>(a[0] & 0xff));
            t.ctx->attn.fetch_or(kAttnExit);
            return 0;
        case Sys::getpid: return p.pid();
        case Sys::gettid: return t.tid;
        case Sys::getppid: return ::getppid();
        case Sys::getuid: return ::getuid();
        case Sys::geteuid: return ::geteuid();
        case Sys::getgid: return ::getgid();
        case Sys::getegid: return ::getegid();
        case Sys::set_tid_address:
            t.clearChildTid = a[0];
            return t.tid;
        case Sys::set_robust_list: return 0;
        case Sys::sched_yield: return hostCall(Sys::sched_yield);
        case Sys::futex:
        case Sys::futex_time64: return doFutex(c, id);
        case Sys::clone: {
            CloneArgs ca;
            ca.flags = a[0];
            ca.stack = a[1];
            ca.ptid = a[2];
            ca.tls = a[3];
            ca.ctid = a[4];
            return p.cloneThread(t, ca);
        }
        case Sys::getrandom: {
            uint64_t n = std::min<uint64_t>(a[1], 1u << 25);
            if ((a[2] & ~3ull) || !c.wr(a[0], n)) return (a[2] & ~3ull) ? -EINVAL : -EFAULT;
            return hostCall(Sys::getrandom, a[0], n, a[2]);
        }
        case Sys::uname: return c.abi.putUtsname(a[0]);
        case Sys::getrlimit:
        case Sys::prlimit64: {
            bool pr = id == Sys::prlimit64;
            int res = c.fd(pr ? 1 : 0);
            uint64_t outG = pr ? a[3] : a[1];
            if (pr) {
                int pid = c.fd(0);
                if (pid != 0 && pid != p.pid()) return -ESRCH;
                if (a[2]) {
                    uint64_t cur, mx;
                    int r = c.abi.getRlimit(a[2], &cur, &mx, true);
                    if (r) return r;
                }
            }
            if (res < 0 || res > 15) return -EINVAL;
            struct rlimit rl;
            if (res == RLIMIT_STACK) rl.rlim_cur = rl.rlim_max = p.config().stackSize;
            else if (hostCall(Sys::prlimit64, 0, res, 0, &rl) < 0) return -ENOSYS;
            if (!outG) return 0;
            return c.abi.putRlimit(outG, rl.rlim_cur, rl.rlim_max, pr);
        }
        case Sys::setrlimit: {
            uint64_t cur, mx;
            return c.abi.getRlimit(a[1], &cur, &mx, false);
        }
        case Sys::getrusage: {
            struct rusage ru;
            if (::getrusage(c.fd(0) == 1 ? RUSAGE_THREAD : RUSAGE_SELF, &ru) < 0) return -errno;
            return c.abi.putRusage(a[1], ru);
        }
        case Sys::rt_sigaction: {
            int sig = c.fd(0);
            if (sig < 1 || sig > 64 || a[3] != 8) return -EINVAL;
            GuestSigAction old, fresh;
            {
                std::lock_guard<std::mutex> lk(p.sigMu);
                old = p.sigActions[sig];
            }
            if (a[1]) {
                if (sig == SIGKILL || sig == SIGSTOP) return -EINVAL;
                int r = c.abi.getSigaction(a[1], &fresh);
                if (r) return r;
            }
            if (a[2]) {
                int r = c.abi.putSigaction(a[2], old);
                if (r) return r;
            }
            if (a[1]) {
                std::lock_guard<std::mutex> lk(p.sigMu);
                p.sigActions[sig] = fresh;
            }
            return 0;
        }
        case Sys::rt_sigprocmask: {
            if (a[3] != 8) return -EINVAL;
            uint64_t set = 0, cur;
            {
                std::lock_guard<std::mutex> lk(p.sigMu);
                cur = t.sigMask;
            }
            if (a[1] && !c.mem.read(a[1], &set, 8)) return -EFAULT;
            if (a[2]) {
                int64_t r = c.put(a[2], &cur, 8);
                if (r) return r;
            }
            if (a[1]) {
                set &= ~(kBit9 | kBit19);
                std::lock_guard<std::mutex> lk(p.sigMu);
                switch (c.fd(0)) {
                    case 0: t.sigMask |= set; break;
                    case 1: t.sigMask &= ~set; break;
                    case 2: t.sigMask = set; break;
                    default: return -EINVAL;
                }
                if (t.sigPending.load() & ~t.sigMask) t.ctx->attn.fetch_or(kAttnSignal);
            }
            return 0;
        }
        case Sys::rt_sigreturn: return c.abi.sigReturn(t);
        case Sys::sigaltstack: {
            uint64_t sz = c.ws == 4 ? 12 : 24;
            if (a[1] && !c.wr(a[1], sz)) return -EFAULT;
            uint8_t nb[24] = {0};
            if (a[0]) {
                if (!c.mem.read(a[0], nb, sz)) return -EFAULT;
                uint64_t sp = c.ws == 4 ? ld32(nb) : ld64(nb);
                int fl = static_cast<int>(ld32(nb + c.ws));
                uint64_t size = c.ws == 4 ? ld32(nb + 8) : ld64(nb + 16);
                if (fl & ~(2 | 0x80000000)) return -EINVAL;
                if (!(fl & 2) && size < 2048) return -ENOMEM;
                t.altStackSp = sp;
                t.altStackSize = size;
                t.altStackFlags = fl & 2;
            }
            if (a[1]) {
                uint8_t ob[24] = {0};
                if (c.ws == 4) {
                    st32(ob, static_cast<uint32_t>(t.altStackSp));
                    st32(ob + 4, static_cast<uint32_t>(t.altStackFlags));
                    st32(ob + 8, static_cast<uint32_t>(t.altStackSize));
                } else {
                    st64(ob, t.altStackSp);
                    st32(ob + 8, static_cast<uint32_t>(t.altStackFlags));
                    st64(ob + 16, t.altStackSize);
                }
                return c.put(a[1], ob, sz);
            }
            return 0;
        }
        case Sys::kill:
        case Sys::tkill:
        case Sys::tgkill: {
            int sig = c.fd(id == Sys::tgkill ? 2 : 1);
            int pid = c.fd(0);
            GuestThread* target = &t;
            if (id == Sys::kill) {
                if (pid != 0 && pid != p.pid()) return -ESRCH;
            } else {
                int tid = c.fd(id == Sys::tgkill ? 1 : 0);
                if (id == Sys::tgkill && pid != p.pid()) return -ESRCH;
                target = p.findThread(tid);
                if (!target) return -ESRCH;
            }
            if (sig < 0 || sig > 64) return -EINVAL;
            if (sig == 0) return 0;
            SignalInfo si;
            si.sig = sig;
            si.pid = p.pid();
            p.queueSignal(*target, si);
            return 0;
        }
        case Sys::sched_getaffinity: {
            if (a[1] < 8 || a[1] > 4096) return -EINVAL;
            long n = ::sysconf(_SC_NPROCESSORS_ONLN);
            uint64_t bits = n >= 64 ? ~0ull : ((1ull << (n < 1 ? 1 : n)) - 1);
            std::vector<uint8_t> buf(a[1], 0);
            memcpy(buf.data(), &bits, 8);
            int64_t r = c.put(a[2], buf.data(), a[1]);
            return r ? r : static_cast<int64_t>(a[1]);
        }
        case Sys::sched_setaffinity: return 0;
        case Sys::prctl: {
            switch (static_cast<int>(a[0])) {
                case 1: case 4: case 15: case 0x53564d41: return 0;
                case 16: {
                    char nm[16] = "vinex";
                    return c.put(a[1], nm, sizeof nm);
                }
                default: return -EINVAL;
            }
        }
        case Sys::times: {
            struct tms tm;
            clock_t ticks = ::times(&tm);
            int r = c.abi.putTms(a[0], static_cast<uint64_t>(ticks));
            return r ? r : static_cast<int64_t>(static_cast<int32_t>(ticks));
        }
        case Sys::sysinfo: return c.abi.putSysinfo(a[0]);
        case Sys::getcpu: {
            uint32_t z = 0;
            if (a[0] && c.put(a[0], &z, 4)) return -EFAULT;
            if (a[1] && c.put(a[1], &z, 4)) return -EFAULT;
            return 0;
        }
        case Sys::sched_get_priority_max: return ::sched_get_priority_max(c.fd(0));
        case Sys::sched_get_priority_min: return ::sched_get_priority_min(c.fd(0));
        default: return kSysNotImplemented;
    }
}

}  // namespace

const char* sysName(Sys s) {
    size_t i = static_cast<size_t>(s);
    return i < sizeof(kSysNames) / sizeof(kSysNames[0]) ? kSysNames[i] : "invalid";
}

Sys sysByName(const char* name) {
    if (!name) return Sys::Invalid;
    for (size_t i = 1; i < sizeof(kSysNames) / sizeof(kSysNames[0]); ++i) {
        if (strcmp(kSysNames[i], name) == 0) return static_cast<Sys>(i);
    }
    return Sys::Invalid;
}

long hostSyscallNr(Sys s) {
    switch (s) {
#define HOSTNR(n) case Sys::n: return SYS_##n;
#ifdef SYS_read
        HOSTNR(read)
#endif
#ifdef SYS_write
        HOSTNR(write)
#endif
#ifdef SYS_close
        HOSTNR(close)
#endif
#ifdef SYS_dup
        HOSTNR(dup)
#endif
#ifdef SYS_fsync
        HOSTNR(fsync)
#endif
#ifdef SYS_fdatasync
        HOSTNR(fdatasync)
#endif
#ifdef SYS_flock
        HOSTNR(flock)
#endif
#ifdef SYS_getdents64
        HOSTNR(getdents64)
#endif
#ifdef SYS_futex
        HOSTNR(futex)
#endif
#ifdef SYS_getrandom
        HOSTNR(getrandom)
#endif
#ifdef SYS_sched_yield
        HOSTNR(sched_yield)
#endif
#ifdef SYS_gettid
        HOSTNR(gettid)
#endif
#ifdef SYS_getpid
        HOSTNR(getpid)
#endif
#ifdef SYS_prlimit64
        HOSTNR(prlimit64)
#endif
#undef HOSTNR
        default: return -1;
    }
}

void SyscallAbi::setTable(const SysNameEntry* t, size_t n) {
    uint32_t mx = 0;
    for (size_t i = 0; i < n; ++i) {
        if (t[i].nr < 4096) mx = std::max(mx, t[i].nr);
    }
    table_.assign(mx + 1, Sys::Invalid);
    for (size_t i = 0; i < n; ++i) {
        if (t[i].nr >= 4096) continue;
        Sys s = sysByName(t[i].name);
        if (s == Sys::Invalid) {
            logf(LogLevel::Warn, "syscall table names an unknown call %s", t[i].name);
            continue;
        }
        table_[t[i].nr] = s;
    }
}

uint64_t SyscallAbi::numberOf(Sys s) const {
    for (size_t i = 0; i < table_.size(); ++i) {
        if (table_[i] == s) return i;
    }
    return ~0ull;
}

uint64_t SyscallAbi::rdWord(uint64_t addr) const {
    uint8_t b[8] = {0};
    if (!mem_ || !mem_->read(addr, b, wordSize())) return 0;
    return wordSize() == 4 ? ld32(b) : ld64(b);
}

void SyscallAbi::wrWord(uint64_t addr, uint64_t v) const {
    uint8_t b[8];
    if (wordSize() == 4) st32(b, static_cast<uint32_t>(v));
    else st64(b, v);
    if (mem_) mem_->write(addr, b, wordSize());
}

int SyscallAbi::getTimespec(uint64_t g, struct timespec* out, bool wide) const {
    uint8_t b[16];
    bool w64 = wide || wordSize() == 8;
    if (!mem_ || !mem_->read(g, b, w64 ? 16 : 8)) return -EFAULT;
    int64_t sec = w64 ? static_cast<int64_t>(ld64(b)) : static_cast<int32_t>(ld32(b));
    int64_t nsec = w64 ? static_cast<int64_t>(ld64(b + 8)) : static_cast<int32_t>(ld32(b + 4));
    if (nsec < 0 || nsec >= 1000000000) return -EINVAL;
    out->tv_sec = static_cast<time_t>(sec);
    out->tv_nsec = static_cast<long>(nsec);
    return 0;
}

int SyscallAbi::putTimespec(uint64_t g, const struct timespec& v, bool wide) const {
    uint8_t b[16];
    bool w64 = wide || wordSize() == 8;
    if (w64) {
        st64(b, static_cast<uint64_t>(v.tv_sec));
        st64(b + 8, static_cast<uint64_t>(v.tv_nsec));
    } else {
        if (v.tv_sec > INT32_MAX || v.tv_sec < INT32_MIN) return -EOVERFLOW;
        st32(b, static_cast<uint32_t>(v.tv_sec));
        st32(b + 4, static_cast<uint32_t>(v.tv_nsec));
    }
    return mem_ && mem_->write(g, b, w64 ? 16 : 8) ? 0 : -EFAULT;
}

int SyscallAbi::getTimeval(uint64_t g, struct timeval* out) const {
    uint8_t b[16];
    bool w64 = wordSize() == 8;
    if (!mem_ || !mem_->read(g, b, w64 ? 16 : 8)) return -EFAULT;
    int64_t sec = w64 ? static_cast<int64_t>(ld64(b)) : static_cast<int32_t>(ld32(b));
    int64_t usec = w64 ? static_cast<int64_t>(ld64(b + 8)) : static_cast<int32_t>(ld32(b + 4));
    if (usec < 0 || usec >= 1000000) return -EINVAL;
    out->tv_sec = static_cast<time_t>(sec);
    out->tv_usec = static_cast<suseconds_t>(usec);
    return 0;
}

int SyscallAbi::putTimeval(uint64_t g, const struct timeval& v) const {
    uint8_t b[16];
    bool w64 = wordSize() == 8;
    if (w64) {
        st64(b, static_cast<uint64_t>(v.tv_sec));
        st64(b + 8, static_cast<uint64_t>(v.tv_usec));
    } else {
        if (v.tv_sec > INT32_MAX || v.tv_sec < INT32_MIN) return -EOVERFLOW;
        st32(b, static_cast<uint32_t>(v.tv_sec));
        st32(b + 4, static_cast<uint32_t>(v.tv_usec));
    }
    return mem_ && mem_->write(g, b, w64 ? 16 : 8) ? 0 : -EFAULT;
}

int SyscallAbi::getIovecs(uint64_t g, uint64_t cnt, std::vector<struct iovec>& out) const {
    out.clear();
    if (cnt > 1024) return -EINVAL;
    const unsigned ws = wordSize();
    std::vector<uint8_t> raw(cnt * 2 * ws);
    if (!raw.empty() && (!mem_ || !mem_->read(g, raw.data(), raw.size()))) return -EFAULT;
    for (uint64_t i = 0; i < cnt; ++i) {
        const uint8_t* e = raw.data() + i * 2 * ws;
        uint64_t base = ws == 4 ? ld32(e) : ld64(e);
        uint64_t len = ws == 4 ? ld32(e + 4) : ld64(e + 8);
        struct iovec v;
        v.iov_base = reinterpret_cast<void*>(static_cast<uintptr_t>(base));
        v.iov_len = static_cast<size_t>(len);
        out.push_back(v);
    }
    return 0;
}

int SyscallAbi::putRlimit(uint64_t g, uint64_t cur, uint64_t max, bool wide) const {
    uint8_t b[16];
    if (wide || wordSize() == 8) {
        st64(b, cur);
        st64(b + 8, max);
        return mem_ && mem_->write(g, b, 16) ? 0 : -EFAULT;
    }
    st32(b, cur > 0xfffffffeull ? 0xffffffffu : static_cast<uint32_t>(cur));
    st32(b + 4, max > 0xfffffffeull ? 0xffffffffu : static_cast<uint32_t>(max));
    return mem_ && mem_->write(g, b, 8) ? 0 : -EFAULT;
}

int SyscallAbi::getRlimit(uint64_t g, uint64_t* cur, uint64_t* max, bool wide) const {
    uint8_t b[16];
    bool w64 = wide || wordSize() == 8;
    if (!mem_ || !mem_->read(g, b, w64 ? 16 : 8)) return -EFAULT;
    *cur = w64 ? ld64(b) : ld32(b);
    *max = w64 ? ld64(b + 8) : ld32(b + 4);
    return 0;
}

int SyscallAbi::getSigaction(uint64_t g, GuestSigAction* out) const {
    const unsigned ws = wordSize();
    uint8_t b[32];
    if (!mem_ || !mem_->read(g, b, 3 * ws + 8)) return -EFAULT;
    out->handler = ws == 4 ? ld32(b) : ld64(b);
    out->flags = ws == 4 ? ld32(b + 4) : ld64(b + 8);
    out->restorer = ws == 4 ? ld32(b + 8) : ld64(b + 16);
    out->mask = ld64(b + 3 * ws);
    return 0;
}

int SyscallAbi::putSigaction(uint64_t g, const GuestSigAction& in) const {
    const unsigned ws = wordSize();
    uint8_t b[32] = {0};
    if (ws == 4) {
        st32(b, static_cast<uint32_t>(in.handler));
        st32(b + 4, static_cast<uint32_t>(in.flags));
        st32(b + 8, static_cast<uint32_t>(in.restorer));
    } else {
        st64(b, in.handler);
        st64(b + 8, in.flags);
        st64(b + 16, in.restorer);
    }
    st64(b + 3 * ws, in.mask);
    return mem_ && mem_->write(g, b, 3 * ws + 8) ? 0 : -EFAULT;
}

int SyscallAbi::putRusage(uint64_t g, const struct rusage& ru) const {
    const unsigned ws = wordSize();
    std::vector<uint8_t> b(4 * ws + 14 * ws, 0);
    auto put = [&](size_t idx, int64_t v) {
        if (ws == 4) st32(b.data() + idx * 4, static_cast<uint32_t>(v));
        else st64(b.data() + idx * 8, static_cast<uint64_t>(v));
    };
    put(0, ru.ru_utime.tv_sec);
    put(1, ru.ru_utime.tv_usec);
    put(2, ru.ru_stime.tv_sec);
    put(3, ru.ru_stime.tv_usec);
    put(4, ru.ru_maxrss);
    put(8, ru.ru_minflt);
    put(9, ru.ru_majflt);
    put(16, ru.ru_nvcsw);
    put(17, ru.ru_nivcsw);
    return mem_ && mem_->write(g, b.data(), b.size()) ? 0 : -EFAULT;
}

int SyscallAbi::putSysinfo(uint64_t g) const {
    struct sysinfo si;
    if (::sysinfo(&si) < 0) return -errno;
    const unsigned ws = wordSize();
    std::vector<uint8_t> b(ws == 4 ? 64 : 112, 0);
    auto put = [&](size_t off, uint64_t v) {
        if (ws == 4) st32(b.data() + off, v > 0xffffffffull ? 0xffffffffu : static_cast<uint32_t>(v));
        else st64(b.data() + off, v);
    };
    uint64_t unit = si.mem_unit ? si.mem_unit : 1;
    size_t w = ws;
    put(0, static_cast<uint64_t>(si.uptime));
    for (int i = 0; i < 3; ++i) put(w * (1 + i), si.loads[i]);
    put(w * 4, si.totalram * unit);
    put(w * 5, si.freeram * unit);
    put(w * 6, si.sharedram * unit);
    put(w * 7, si.bufferram * unit);
    put(w * 8, si.totalswap * unit);
    put(w * 9, si.freeswap * unit);
    st16(b.data() + w * 10, si.procs);
    st32(b.data() + (ws == 4 ? 52 : 104), 1);
    return mem_ && mem_->write(g, b.data(), b.size()) ? 0 : -EFAULT;
}

int SyscallAbi::putTms(uint64_t g, uint64_t ticks) const {
    (void)ticks;
    struct tms tm;
    ::times(&tm);
    const unsigned ws = wordSize();
    std::vector<uint8_t> b(4 * ws, 0);
    int64_t v[4] = {tm.tms_utime, tm.tms_stime, tm.tms_cutime, tm.tms_cstime};
    for (int i = 0; i < 4; ++i) {
        if (ws == 4) st32(b.data() + 4 * i, static_cast<uint32_t>(v[i]));
        else st64(b.data() + 8 * i, static_cast<uint64_t>(v[i]));
    }
    return mem_ && mem_->write(g, b.data(), b.size()) ? 0 : -EFAULT;
}

int SyscallAbi::putUtsname(uint64_t g) const {
    char b[65 * 6] = {0};
    auto put = [&](int i, const char* s) { strncpy(b + 65 * i, s, 64); };
    put(0, "Linux");
    put(1, "vinex");
    put(2, "5.10.0-vinex");
    put(3, "#1 VineOS Vine Translate");
    put(4, machineName());
    put(5, "(none)");
    return mem_ && mem_->write(g, b, sizeof b) ? 0 : -EFAULT;
}

uint32_t SyscallAbi::openFlagsToHost(uint32_t g) const {
    OpenFlagBits b = openFlagBits();
    uint32_t h = g & ~(b.directory | b.nofollow | b.direct | b.largefile);
    if (g & b.directory) h |= O_DIRECTORY;
    if (g & b.nofollow) h |= O_NOFOLLOW;
    if (g & b.direct) h |= O_DIRECT;
    if (g & b.largefile) h |= O_LARGEFILE;
    return h;
}

uint32_t SyscallAbi::openFlagsFromHost(uint32_t h) const {
    OpenFlagBits b = openFlagBits();
    uint32_t r = h & ~static_cast<uint32_t>(O_DIRECTORY | O_NOFOLLOW | O_DIRECT | O_LARGEFILE);
    if (h & O_DIRECTORY) r |= b.directory;
    if (h & O_NOFOLLOW) r |= b.nofollow;
    if (h & O_DIRECT) r |= b.direct;
    if (O_LARGEFILE && (h & O_LARGEFILE)) r |= b.largefile;
    return r;
}

int64_t sysCore(GuestThread& t, Sys id, uint64_t a[6]) {
    Process& p = *t.proc;
    Sc c{t, p, p.mem, p.abi(), a, p.abi().wordSize()};
    int64_t r = doFile(c, id);
    if (r != kSysNotImplemented) return r;
    r = doMem(c, id);
    if (r != kSysNotImplemented) return r;
    r = doTime(c, id);
    if (r != kSysNotImplemented) return r;
    return doProc(c, id);
}

}  // namespace vx
