#ifndef BANYAN_BINDER_H
#define BANYAN_BINDER_H

#include <atomic>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <condition_variable>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <sys/eventfd.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/syscall.h>
#include <sys/un.h>
#include <thread>
#include <unistd.h>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace banyan::binder {

// Linux/Android 4.4 (API 19) Binder ioctl constants (32-bit ARM ABI).
constexpr uint32_t kBinderCurrentProtocolVersion = 7u;  // 32-bit KitKat binder uses protocol v7
constexpr uint32_t kIoctlBinderWriteRead = 0xc0186201u;
constexpr uint32_t kIoctlBinderSetIdleTimeout = 0x40086203u;
constexpr uint32_t kIoctlBinderSetMaxThreads = 0x40046205u;
constexpr uint32_t kIoctlBinderSetIdlePriority = 0x40046206u;
constexpr uint32_t kIoctlBinderSetContextMgr = 0x40046207u;
constexpr uint32_t kIoctlBinderThreadExit = 0x40046208u;
constexpr uint32_t kIoctlBinderVersion = 0xc0046209u;

// KitKat 32-bit binder_driver_command_protocol (BC_*)
constexpr uint32_t kBcTransaction = 0x40286300u;
constexpr uint32_t kBcReply = 0x40286301u;
constexpr uint32_t kBcFreeBuffer = 0x40046303u;
constexpr uint32_t kBcIncrefs = 0x40046304u;
constexpr uint32_t kBcAcquire = 0x40046305u;
constexpr uint32_t kBcRelease = 0x40046306u;
constexpr uint32_t kBcDecrefs = 0x40046307u;
constexpr uint32_t kBcIncrefsDone = 0x40086308u;
constexpr uint32_t kBcAcquireDone = 0x40086309u;
constexpr uint32_t kBcRegisterLooper = 0x0000630bu;
constexpr uint32_t kBcEnterLooper = 0x0000630cu;
constexpr uint32_t kBcExitLooper = 0x0000630du;
constexpr uint32_t kBcRequestDeathNotification = 0x4008630eu;
constexpr uint32_t kBcClearDeathNotification = 0x4008630fu;
constexpr uint32_t kBcDeadBinderDone = 0x40046310u;

// KitKat 32-bit binder_driver_return_protocol (BR_*)
constexpr uint32_t kBrError = 0x80047200u;
constexpr uint32_t kBrOk = 0x00007201u;
constexpr uint32_t kBrTransaction = 0x80287202u;
constexpr uint32_t kBrReply = 0x80287203u;
constexpr uint32_t kBrDeadReply = 0x00007205u;
constexpr uint32_t kBrTransactionComplete = 0x00007206u;
constexpr uint32_t kBrNoop = 0x0000720cu;
constexpr uint32_t kBrSpawnLooper = 0x0000720du;
constexpr uint32_t kBrDeadBinder = 0x8004720fu;
constexpr uint32_t kBrClearDeathNotificationDone = 0x80047210u;

constexpr uint32_t kTfOneWay = 0x01u;

// KitKat 32-bit flat_binder_object types (packed 's''b'*' | 's''h'*' | 'f''d'*').
constexpr uint32_t kBinderTypeBinder = 0x73622a85u;
constexpr uint32_t kBinderTypeHandle = 0x73682a85u;
constexpr uint32_t kBinderTypeFd = 0x66642a85u;

struct FlatBinderObject32 {
    uint32_t type = 0;
    uint32_t flags = 0;
    uint32_t binder = 0;  // binder ptr (for BINDER_TYPE_BINDER) or handle (for BINDER_TYPE_HANDLE)
    uint32_t cookie = 0;
};
static_assert(sizeof(FlatBinderObject32) == 16, "KitKat ARM32 flat_binder_object must be 16 bytes");

// KitKat 32-bit struct binder_transaction_data (40 bytes exact layout).
struct BinderTxnData32 {
    uint32_t target = 0;       // [0] handle (BC_*) or binder ptr (BR_*)
    uint32_t cookie = 0;       // [4]
    uint32_t code = 0;         // [8]
    uint32_t flags = 0;        // [12]
    int32_t sender_pid = 0;    // [16]
    uint32_t sender_euid = 0;  // [20]
    uint32_t data_size = 0;    // [24]
    uint32_t offsets_size = 0; // [28]
    uint32_t data_ptr = 0;     // [32]
    uint32_t offsets_ptr = 0;  // [36]
};
static_assert(sizeof(BinderTxnData32) == 40, "KitKat ARM32 binder_transaction_data must be 40 bytes");

struct Transaction {
    uint32_t target_handle = 0;  // 0 = context manager (servicemanager)
    uint32_t cookie = 0;
    uint32_t code = 0;
    uint32_t flags = 0;
    int32_t sender_pid = 0;
    int32_t sender_tid = 0;
    uint32_t sender_euid = 0;
    int32_t reply_to_pid = 0;
    bool is_reply = false;
    bool is_dead_binder = false;
    std::vector<uint8_t> data;
    std::vector<uint32_t> offsets;
    std::vector<int> fds;  // broker-owned dup'd FDs for BINDER_TYPE_FD (transferred via SCM_RIGHTS)
};

struct BinderNode {
    uint32_t handle = 0;
    std::string name;
    int32_t owner_pid = 0;
};

enum class BrokerOp : uint32_t {
    SetContextMgr = 1,
    RegisterService = 2,
    FindService = 3,
    SendTransaction = 4,
    RecvTransaction = 5,
    SendReply = 6,
    RecvReply = 7,
    RegisterRing = 8,
    SetProcName = 9,
    AsyncDone = 10,
    RequestDeath = 11,
    ClearDeath = 12,
};

struct BrokerHeader {
    uint32_t op = 0;
    uint32_t handle = 0;
    uint32_t code = 0;
    uint32_t flags = 0;
    int32_t pid = 0;
    int32_t tid = 0;
    uint32_t euid = 0;
    uint32_t cookie = 0;
    uint32_t data_len = 0;
    uint32_t offsets_len = 0;
    uint32_t fd_count = 0;
    int32_t reply_pid = 0;
    int32_t reply_tid = 0;
};

// Phase 3 shared-memory Binder ring (2 MiB memfd + EFD_SEMAPHORE eventfd).
constexpr size_t kBinderShmRingSize = 2u * 1024u * 1024u;
constexpr uint32_t kBinderShmHeaderSize = 64u;
constexpr uint32_t kBinderShmRecordMagic = 0x42525458u;  // "BRTX"
constexpr uint32_t kBinderShmWrapMagic = 0x57524150u;    // "WRAP"
constexpr uint32_t kBinderShmDeadMagic = 0x44454144u;    // "DEAD" (BR_DEAD_BINDER)

struct BinderShmRingHeader {
    std::atomic<uint32_t> write_pos{0};
    std::atomic<uint32_t> read_pos{0};
    uint32_t capacity = 0;
    uint32_t pad[13]{};
};
static_assert(sizeof(BinderShmRingHeader) == kBinderShmHeaderSize, "BinderShmRingHeader must be 64 bytes");

struct BinderShmRecord {
    uint32_t magic = 0;
    uint32_t target = 0;
    uint32_t cookie = 0;
    uint32_t code = 0;
    uint32_t flags = 0;
    int32_t sender_pid = 0;
    int32_t sender_tid = 0;
    uint32_t sender_euid = 0;
    uint32_t data_len = 0;
    uint32_t offsets_len = 0;
    uint32_t fd_count = 0;
};

inline uint32_t align4_binder(uint32_t n) { return (n + 3u) & ~3u; }

inline void signal_eventfd(int efd) {
    if (efd < 0) return;
    const uint64_t one = 1u;
    const ssize_t w = write(efd, &one, sizeof(one));
    (void)w;
}

inline bool pop_tx_from_shm_ring(uint8_t* base, Transaction& out) {
    if (!base) return false;
    auto* hdr = reinterpret_cast<BinderShmRingHeader*>(base);
    uint8_t* data_base = base + kBinderShmHeaderSize;
    const uint32_t cap = hdr->capacity;
    if (cap == 0) return false;

    for (;;) {
        const uint32_t rp = hdr->read_pos.load(std::memory_order_relaxed);
        const uint32_t wp = hdr->write_pos.load(std::memory_order_acquire);
        if (rp == wp) return false;
        if (rp + sizeof(BinderShmRecord) > cap) {
            hdr->read_pos.store(0u, std::memory_order_release);
            continue;
        }
        BinderShmRecord rec{};
        std::memcpy(&rec, data_base + rp, sizeof(rec));
        if (rec.magic == kBinderShmWrapMagic) {
            hdr->read_pos.store(0u, std::memory_order_release);
            continue;
        }
        if (rec.magic == kBinderShmDeadMagic) {
            out = Transaction{};
            out.is_dead_binder = true;
            out.cookie = rec.cookie;
            const uint32_t total = static_cast<uint32_t>(sizeof(BinderShmRecord));
            const uint32_t next_rp = (rp + total == cap) ? 0u : (rp + total);
            hdr->read_pos.store(next_rp, std::memory_order_release);
            return true;
        }
        if (rec.magic != kBinderShmRecordMagic) {
            // Corrupt/desynced ring guard: reset read_pos to write_pos safely.
            hdr->read_pos.store(wp, std::memory_order_release);
            return false;
        }
        const uint32_t d_align = align4_binder(rec.data_len);
        const uint32_t total = static_cast<uint32_t>(sizeof(BinderShmRecord)) + d_align + rec.offsets_len;
        if (rp + total > cap) {
            hdr->read_pos.store(wp, std::memory_order_release);
            return false;
        }
        out.target_handle = rec.target;
        out.cookie = rec.cookie;
        out.code = rec.code;
        out.flags = rec.flags;
        out.sender_pid = rec.sender_pid;
        out.sender_tid = rec.sender_tid;
        out.sender_euid = rec.sender_euid;
        out.is_reply = false;
        out.is_dead_binder = false;
        out.fds.clear();
        out.data.resize(rec.data_len);
        if (rec.data_len > 0) {
            std::memcpy(out.data.data(), data_base + rp + sizeof(BinderShmRecord), rec.data_len);
        }
        const uint32_t off_count = rec.offsets_len / 4u;
        out.offsets.resize(off_count);
        if (off_count > 0) {
            std::memcpy(out.offsets.data(), data_base + rp + sizeof(BinderShmRecord) + d_align, off_count * 4u);
        }
        const uint32_t next_rp = (rp + total == cap) ? 0u : (rp + total);
        hdr->read_pos.store(next_rp, std::memory_order_release);
        return true;
    }
}

struct PidRing {
    int ring_fd = -1;
    int tx_efd = -1;
    uint8_t* base = nullptr;
    size_t size = 0;
    std::mutex write_mu;

    ~PidRing() {
        if (base && base != MAP_FAILED && size > 0) munmap(base, size);
        if (tx_efd >= 0) close(tx_efd);
        if (ring_fd >= 0) close(ring_fd);
    }

    bool try_push(const Transaction& tx) {
        if (!base || !tx.fds.empty()) return false;
        auto* hdr = reinterpret_cast<BinderShmRingHeader*>(base);
        const uint32_t cap = hdr->capacity;
        if (cap == 0) return false;
        const uint32_t data_len = static_cast<uint32_t>(tx.data.size());
        const uint32_t d_align = align4_binder(data_len);
        const uint32_t offs_len = static_cast<uint32_t>(tx.offsets.size() * 4u);
        const uint32_t total = static_cast<uint32_t>(sizeof(BinderShmRecord)) + d_align + offs_len;
        if (total + sizeof(BinderShmRecord) > cap / 2u) return false;

        std::lock_guard<std::mutex> lk(write_mu);
        const uint32_t wp = hdr->write_pos.load(std::memory_order_relaxed);
        const uint32_t rp = hdr->read_pos.load(std::memory_order_acquire);
        uint8_t* data_base = base + kBinderShmHeaderSize;

        auto write_at = [&](uint32_t pos) {
            BinderShmRecord rec{};
            rec.magic = tx.is_dead_binder ? kBinderShmDeadMagic : kBinderShmRecordMagic;
            rec.target = tx.target_handle;
            rec.cookie = tx.cookie;
            rec.code = tx.code;
            rec.flags = tx.flags;
            rec.sender_pid = tx.sender_pid;
            rec.sender_tid = tx.sender_tid;
            rec.sender_euid = tx.sender_euid;
            rec.data_len = data_len;
            rec.offsets_len = offs_len;
            rec.fd_count = 0;
            std::memcpy(data_base + pos, &rec, sizeof(rec));
            if (data_len > 0) std::memcpy(data_base + pos + sizeof(rec), tx.data.data(), data_len);
            if (offs_len > 0) std::memcpy(data_base + pos + sizeof(rec) + d_align, tx.offsets.data(), offs_len);
            const uint32_t next_wp = (pos + total == cap) ? 0u : (pos + total);
            hdr->write_pos.store(next_wp, std::memory_order_release);
            signal_eventfd(tx_efd);
        };

        if (wp >= rp) {
            if (cap - wp >= total + 4u && !(rp == 0u && wp + total == cap)) {
                write_at(wp);
                return true;
            }
            // Need to wrap around to offset 0; ensure room before rp (keep >= 4 bytes gap so wp != rp).
            if (rp > total) {
                if (cap - wp >= sizeof(BinderShmRecord)) {
                    BinderShmRecord wrap{};
                    wrap.magic = kBinderShmWrapMagic;
                    std::memcpy(data_base + wp, &wrap, sizeof(wrap));
                }
                write_at(0u);
                return true;
            }
            return false;
        }
        // wp < rp
        if (rp - wp > total) {
            write_at(wp);
            return true;
        }
        return false;
    }
};

inline bool send_all(int fd, const void* buf, size_t len) {
    const auto* p = static_cast<const uint8_t*>(buf);
    while (len > 0) {
        const ssize_t n = send(fd, p, len, MSG_NOSIGNAL);
        if (n <= 0) return false;
        p += n;
        len -= static_cast<size_t>(n);
    }
    return true;
}

inline bool recv_all(int fd, void* buf, size_t len) {
    auto* p = static_cast<uint8_t*>(buf);
    while (len > 0) {
        const ssize_t n = recv(fd, p, len, 0);
        if (n <= 0) return false;
        p += n;
        len -= static_cast<size_t>(n);
    }
    return true;
}

// Sends one or more file descriptors over a Unix stream socket using SCM_RIGHTS.
inline bool send_fds(int sock, const std::vector<int>& fds) {
    if (fds.empty()) return true;
    const size_t nbytes = fds.size() * sizeof(int);
    std::vector<uint8_t> cmsg_buf(CMSG_SPACE(nbytes));
    uint8_t dummy = static_cast<uint8_t>(fds.size());
    struct iovec iov{&dummy, 1};
    struct msghdr msg{};
    msg.msg_iov = &iov;
    msg.msg_iovlen = 1;
    msg.msg_control = cmsg_buf.data();
    msg.msg_controllen = cmsg_buf.size();
    struct cmsghdr* cmsg = CMSG_FIRSTHDR(&msg);
    cmsg->cmsg_level = SOL_SOCKET;
    cmsg->cmsg_type = SCM_RIGHTS;
    cmsg->cmsg_len = CMSG_LEN(nbytes);
    std::memcpy(CMSG_DATA(cmsg), fds.data(), nbytes);
    return sendmsg(sock, &msg, MSG_NOSIGNAL) == 1;
}

// Receives `expected` file descriptors sent via send_fds().
inline bool recv_fds(int sock, uint32_t expected, std::vector<int>& out_fds) {
    out_fds.clear();
    if (expected == 0) return true;
    const size_t nbytes = static_cast<size_t>(expected) * sizeof(int);
    std::vector<uint8_t> cmsg_buf(CMSG_SPACE(nbytes));
    uint8_t dummy = 0;
    struct iovec iov{&dummy, 1};
    struct msghdr msg{};
    msg.msg_iov = &iov;
    msg.msg_iovlen = 1;
    msg.msg_control = cmsg_buf.data();
    msg.msg_controllen = cmsg_buf.size();
    if (recvmsg(sock, &msg, 0) <= 0) return false;
    struct cmsghdr* cmsg = CMSG_FIRSTHDR(&msg);
    if (!cmsg || cmsg->cmsg_level != SOL_SOCKET || cmsg->cmsg_type != SCM_RIGHTS) return false;
    const size_t got_bytes = cmsg->cmsg_len - CMSG_LEN(0);
    const size_t got_count = std::min<size_t>(got_bytes / sizeof(int), expected);
    out_fds.resize(got_count);
    std::memcpy(out_fds.data(), CMSG_DATA(cmsg), got_count * sizeof(int));
    return got_count == expected;
}

class VirtualBinderRegistry {
public:
    struct HandleEntry {
        uint32_t handle = 0;
        int32_t owner_pid = 0;
        uint32_t binder_ptr = 0;
        uint32_t cookie = 0;
    };

    bool set_context_manager(int32_t pid) {
        std::lock_guard<std::mutex> lk(mu_);
        if (context_mgr_pid_ >= 0 && context_mgr_pid_ != pid) return false;
        context_mgr_pid_ = pid;
        nodes_[0] = BinderNode{0, "servicemanager", pid};
        handles_[0] = HandleEntry{0, pid, 0, 0};
        return true;
    }

    bool register_pid_ring(int32_t pid, int ring_fd, int tx_efd, uint32_t size, pid_t host_pid = 0) {
        if (pid <= 0 || ring_fd < 0 || tx_efd < 0 || size < 65536u || size > 16u * 1024u * 1024u) {
            if (ring_fd >= 0) close(ring_fd);
            if (tx_efd >= 0) close(tx_efd);
            return false;
        }
        void* base = mmap(nullptr, size, PROT_READ | PROT_WRITE, MAP_SHARED, ring_fd, 0);
        if (base == MAP_FAILED) {
            close(ring_fd);
            close(tx_efd);
            return false;
        }
        auto ring = std::make_shared<PidRing>();
        ring->ring_fd = ring_fd;
        ring->tx_efd = tx_efd;
        ring->base = static_cast<uint8_t*>(base);
        ring->size = size;
        std::lock_guard<std::mutex> lk(mu_);
        pid_rings_[pid] = std::move(ring);
        if (host_pid > 0) host_pids_[pid] = host_pid;
        last_activity_ms_[pid] = now_ms();
        // Drain any already-queued fallback transactions immediately via eventfd.
        auto qit = pid_queues_.find(pid);
        if (qit != pid_queues_.end() && !qit->second.empty()) {
            for (size_t i = 0; i < qit->second.size(); ++i) signal_eventfd(tx_efd);
        }
        return true;
    }

    void set_proc_name(int32_t pid, pid_t host_pid, const std::string& name) {
        if (pid <= 0 || name.empty()) return;
        std::lock_guard<std::mutex> lk(mu_);
        if (host_pid > 0) host_pids_[pid] = host_pid;
        proc_names_[pid] = name;
        last_activity_ms_[pid] = now_ms();
        if (std::getenv("BANYAN_FREEZE_LOG") || std::getenv("BANYAN_BINDER_DEBUG")) {
            std::fprintf(stderr, "[binder freeze] proc gpid=%d hpid=%d name='%s' freezable=%d\n",
                         pid, static_cast<int>(host_pid), name.c_str(), is_freezable_bg_name(name) ? 1 : 0);
        }
    }

    // Freeze idle broadcast-spawned background guest apps (only when no pending Binder replies/queues).
    // Returns number of newly frozen PIDs.
    size_t freeze_idle_background(uint64_t idle_threshold_ms = 8000u) {
        const uint64_t now = now_ms();
        std::lock_guard<std::mutex> lk(mu_);
        size_t newly_frozen = 0;
        for (const auto& kv : proc_names_) {
            const int32_t gpid = kv.first;
            if (gpid == context_mgr_pid_ || frozen_pids_.count(gpid)) continue;
            if (!is_freezable_bg_name(kv.second)) continue;
            auto hit = host_pids_.find(gpid);
            if (hit == host_pids_.end() || hit->second <= 0) continue;
            auto ait = last_activity_ms_.find(gpid);
            if (ait != last_activity_ms_.end() && now > ait->second && (now - ait->second) < idle_threshold_ms) continue;
            auto pit = pending_reply_pid_.find(gpid);
            if (pit != pending_reply_pid_.end() && !pit->second.empty()) continue;
            auto qit = pid_queues_.find(gpid);
            if (qit != pid_queues_.end() && !qit->second.empty()) continue;
            if (kill(hit->second, SIGSTOP) == 0) {
                frozen_pids_.insert(gpid);
                ++newly_frozen;
                if (std::getenv("BANYAN_FREEZE_LOG") || std::getenv("BANYAN_BINDER_DEBUG")) {
                    std::fprintf(stderr, "[binder freeze] SIGSTOP gpid=%d hpid=%d name='%s'\n",
                                 gpid, static_cast<int>(hit->second), kv.second.c_str());
                }
            }
        }
        return newly_frozen;
    }

    void thaw_all_frozen() {
        std::lock_guard<std::mutex> lk(mu_);
        for (int32_t gpid : frozen_pids_) {
            auto hit = host_pids_.find(gpid);
            if (hit != host_pids_.end() && hit->second > 0) {
                kill(hit->second, SIGCONT);
            }
        }
        frozen_pids_.clear();
    }

    void request_death(uint32_t handle, int32_t watcher_pid, uint32_t cookie) {
        if (watcher_pid <= 0 || cookie == 0) return;
        std::lock_guard<std::mutex> lk(mu_);
        auto hit = handles_.find(handle);
        if (hit == handles_.end() || hit->second.owner_pid <= 0) {
            // Handle already dead — deliver BR_DEAD_BINDER immediately so AMS cleans up.
            Transaction dead_tx{};
            dead_tx.is_dead_binder = true;
            dead_tx.cookie = cookie;
            dead_tx.flags = kTfOneWay;
            push_to_pid_locked(watcher_pid, std::move(dead_tx));
            return;
        }
        auto& list = death_watchers_[handle];
        for (const auto& entry : list) {
            if (entry.first == watcher_pid && entry.second == cookie) return;
        }
        list.emplace_back(watcher_pid, cookie);
    }

    void clear_death(uint32_t handle, int32_t watcher_pid, uint32_t cookie) {
        if (watcher_pid <= 0) return;
        std::lock_guard<std::mutex> lk(mu_);
        auto it = death_watchers_.find(handle);
        if (it == death_watchers_.end()) return;
        auto& list = it->second;
        for (auto lit = list.begin(); lit != list.end(); ) {
            if (lit->first == watcher_pid && lit->second == cookie) lit = list.erase(lit);
            else ++lit;
        }
        if (list.empty()) death_watchers_.erase(it);
    }

    void unregister_pid(int32_t pid) {
        std::lock_guard<std::mutex> lk(mu_);
        thaw_pid_locked(pid);
        pid_rings_.erase(pid);
        pid_cvs_.erase(pid);
        pid_queues_.erase(pid);
        host_pids_.erase(pid);
        proc_names_.erase(pid);
        last_activity_ms_.erase(pid);
        const uint64_t prefix = static_cast<uint64_t>(static_cast<uint32_t>(pid)) << 32;
        for (auto it = async_in_flight_.begin(); it != async_in_flight_.end(); ) {
            if ((*it & 0xFFFFFFFF00000000ull) == prefix) it = async_in_flight_.erase(it);
            else ++it;
        }
        for (auto it = async_todo_.begin(); it != async_todo_.end(); ) {
            if ((it->first & 0xFFFFFFFF00000000ull) == prefix) it = async_todo_.erase(it);
            else ++it;
        }
        // Remove handles owned by this dead PID and fire BR_DEAD_BINDER to all registered watchers
        // (e.g. system_server AMS removing the dead ProcessRecord so relaunch spawns a new process).
        std::vector<uint32_t> dead_handles;
        for (auto it = handles_.begin(); it != handles_.end(); ) {
            if (it->first != 0 && it->second.owner_pid == pid) {
                dead_handles.push_back(it->first);
                nodes_.erase(it->first);
                it = handles_.erase(it);
            } else {
                ++it;
            }
        }
        for (auto it = ptr_to_handle_.begin(); it != ptr_to_handle_.end(); ) {
            if ((it->first & 0xFFFFFFFF00000000ull) == prefix) it = ptr_to_handle_.erase(it);
            else ++it;
        }
        for (auto it = name_to_handle_.begin(); it != name_to_handle_.end(); ) {
            bool gone = false;
            for (uint32_t dh : dead_handles) {
                if (it->second == dh) { gone = true; break; }
            }
            if (gone) it = name_to_handle_.erase(it);
            else ++it;
        }
        for (uint32_t dh : dead_handles) {
            auto wit = death_watchers_.find(dh);
            if (wit == death_watchers_.end()) continue;
            auto watchers = std::move(wit->second);
            death_watchers_.erase(wit);
            for (const auto& [watcher_pid, cookie] : watchers) {
                if (watcher_pid == pid || watcher_pid <= 0) continue;
                Transaction dead_tx{};
                dead_tx.is_dead_binder = true;
                dead_tx.cookie = cookie;
                dead_tx.flags = kTfOneWay;
                thaw_pid_locked(watcher_pid);
                push_to_pid_locked(watcher_pid, std::move(dead_tx));
            }
        }
        // Drop death registrations that the dead PID itself had created.
        for (auto it = death_watchers_.begin(); it != death_watchers_.end(); ) {
            auto& list = it->second;
            for (auto lit = list.begin(); lit != list.end(); ) {
                if (lit->first == pid) lit = list.erase(lit);
                else ++lit;
            }
            if (list.empty()) it = death_watchers_.erase(it);
            else ++it;
        }
        // Notify any caller waiting for a reply from this dead PID so AMS never hangs 20s.
        auto pit = pending_reply_pid_.find(pid);
        if (pit != pending_reply_pid_.end()) {
            for (const auto& caller : pit->second) {
                const uint64_t rk = pt_key(caller.first, caller.second);
                dead_replies_[rk] = true;
                notify_reply_locked(rk);
            }
            pending_reply_pid_.erase(pit);
        }
    }

    int32_t context_manager_pid() const {
        std::lock_guard<std::mutex> lk(mu_);
        return context_mgr_pid_;
    }

    uint32_t register_service(const std::string& name, int32_t owner_pid) {
        std::lock_guard<std::mutex> lk(mu_);
        auto it = name_to_handle_.find(name);
        if (it != name_to_handle_.end()) {
            nodes_[it->second].owner_pid = owner_pid;
            handles_[it->second].owner_pid = owner_pid;
            return it->second;
        }
        const uint32_t h = next_handle_++;
        name_to_handle_[name] = h;
        nodes_[h] = BinderNode{h, name, owner_pid};
        handles_[h] = HandleEntry{h, owner_pid, 0, 0};
        return h;
    }

    uint32_t find_service(const std::string& name) const {
        std::lock_guard<std::mutex> lk(mu_);
        auto it = name_to_handle_.find(name);
        return (it == name_to_handle_.end()) ? 0u : it->second;
    }

    // Rewrites flat_binder_object entries across process boundaries (like Linux drivers/staging/android/binder.c).
    void translate_objects_locked(Transaction& tx, int32_t dst_pid) {
        for (uint32_t off : tx.offsets) {
            if (off + sizeof(FlatBinderObject32) > tx.data.size()) continue;
            FlatBinderObject32 obj{};
            std::memcpy(&obj, tx.data.data() + off, sizeof(obj));
            if (obj.type == kBinderTypeBinder) {
                uint64_t key = (static_cast<uint64_t>(static_cast<uint32_t>(tx.sender_pid)) << 32) | obj.binder;
                uint32_t h = 0;
                auto it = ptr_to_handle_.find(key);
                if (it != ptr_to_handle_.end()) {
                    h = it->second;
                } else {
                    h = next_handle_++;
                    ptr_to_handle_[key] = h;
                    handles_[h] = HandleEntry{h, tx.sender_pid, obj.binder, obj.cookie};
                    nodes_[h] = BinderNode{h, "", tx.sender_pid};
                }
                if (std::getenv("BANYAN_BINDER_DEBUG")) {
                    std::fprintf(stderr, "  [binder obj] BINDER->HANDLE h=%u owner=%d ptr=0x%x cookie=0x%x off=%u\n",
                                 h, tx.sender_pid, obj.binder, obj.cookie, off);
                }
                obj.type = kBinderTypeHandle;
                obj.binder = h;
                obj.cookie = 0;
                std::memcpy(tx.data.data() + off, &obj, sizeof(obj));
            } else if (obj.type == kBinderTypeHandle) {
                auto it = handles_.find(obj.binder);
                if (it != handles_.end() && it->second.owner_pid == dst_pid && it->second.binder_ptr != 0) {
                    if (std::getenv("BANYAN_BINDER_DEBUG")) {
                        std::fprintf(stderr, "  [binder obj] HANDLE(%u)->BINDER dst=%d ptr=0x%x cookie=0x%x off=%u\n",
                                     obj.binder, dst_pid, it->second.binder_ptr, it->second.cookie, off);
                    }
                    obj.type = kBinderTypeBinder;
                    obj.binder = it->second.binder_ptr;
                    obj.cookie = it->second.cookie;
                    std::memcpy(tx.data.data() + off, &obj, sizeof(obj));
                }
            }
        }
    }

    static bool parcel_matches_service(const std::vector<uint8_t>& data, const char* ascii_name) {
        const size_t n = std::strlen(ascii_name);
        if (n == 0 || data.size() < 4 + (n + 1) * 2) return false;
        // Android Parcel string16: uint32_t char_count followed by UTF-16LE chars + null terminator.
        for (size_t i = 0; i + 4 + (n + 1) * 2 <= data.size(); i += 4) {
            uint32_t len = 0;
            std::memcpy(&len, data.data() + i, 4);
            if (len != n) continue;
            bool ok = true;
            for (size_t j = 0; j < n; ++j) {
                if (data[i + 4 + j * 2] != static_cast<uint8_t>(ascii_name[j]) || data[i + 4 + j * 2 + 1] != 0) {
                    ok = false;
                    break;
                }
            }
            if (ok) return true;
        }
        return false;
    }

    static constexpr uint32_t kVirtualBatteryHandle = 999901u;

    bool enqueue(Transaction tx) {
        std::lock_guard<std::mutex> lk(mu_);
        const uint64_t rk_vbat = pt_key(tx.sender_pid, tx.sender_tid);
        // Virtual healthd ("batterypropreg" in KitKat 4.4.2) for rootless images without ramdisk.img /sbin/healthd.
        if (tx.target_handle == 0 && (tx.code == 1 || tx.code == 2) &&
            (parcel_matches_service(tx.data, "batterypropreg") ||
             parcel_matches_service(tx.data, "batteryproperties"))) {
            if (!(tx.flags & kTfOneWay)) {
                Transaction rep;
                rep.is_reply = true;
                FlatBinderObject32 obj{};
                obj.type = kBinderTypeHandle;
                obj.flags = 0x17fu;
                obj.binder = kVirtualBatteryHandle;
                obj.cookie = 0;
                rep.data.resize(sizeof(obj));
                std::memcpy(rep.data.data(), &obj, sizeof(obj));
                rep.offsets.push_back(0);
                reply_queues_[rk_vbat].push_back(std::move(rep));
                notify_reply_locked(rk_vbat);
            }
            return true;
        }
        if (tx.target_handle == kVirtualBatteryHandle) {
            if (!(tx.flags & kTfOneWay)) {
                Transaction rep;
                rep.is_reply = true;
                // Write NO_ERROR (0) exception code (+ 0 int32 for getProperty).
                rep.data.assign(tx.code == 2 ? 8 : 4, 0);
                reply_queues_[rk_vbat].push_back(std::move(rep));
                notify_reply_locked(rk_vbat);
            }
            // Push initial KitKat BatteryProperties to registered listener so BatteryService.mBatteryProps is non-null.
            if (tx.code == 1 && !tx.offsets.empty()) {
                const uint32_t off = tx.offsets[0];
                if (off + sizeof(FlatBinderObject32) <= tx.data.size()) {
                    FlatBinderObject32 lobj{};
                    std::memcpy(&lobj, tx.data.data() + off, sizeof(lobj));
                    if (lobj.type == kBinderTypeBinder && lobj.binder != 0) {
                        Transaction ev;
                        ev.target_handle = lobj.binder;
                        ev.cookie = lobj.cookie;
                        ev.code = 1;  // IBatteryPropertiesListener.TRANSACTION_batteryPropertiesChanged
                        ev.flags = kTfOneWay;
                        ev.sender_pid = 1;
                        ev.sender_euid = 0;
                        auto put32 = [&](uint32_t v) {
                            const size_t pos = ev.data.size();
                            ev.data.resize(pos + 4);
                            std::memcpy(ev.data.data() + pos, &v, 4);
                        };
                        auto put_str16 = [&](const char* s) {
                            const uint32_t len = static_cast<uint32_t>(std::strlen(s));
                            put32(len);
                            const size_t bytes = (len + 1) * 2;
                            const size_t padded = (bytes + 3) & ~size_t(3);
                            const size_t pos = ev.data.size();
                            ev.data.resize(pos + padded, 0);
                            for (uint32_t i = 0; i < len; ++i) ev.data[pos + i * 2] = static_cast<uint8_t>(s[i]);
                        };
                        put32(0u);  // strictModePolicy
                        put_str16("android.os.IBatteryPropertiesListener");
                        put32(1u);  // non-null BatteryProperties parcelable
                        put32(1u);  // chargerAcOnline = true
                        put32(0u);  // chargerUsbOnline = false
                        put32(0u);  // chargerWirelessOnline = false
                        put32(2u);  // batteryStatus = CHARGING
                        put32(2u);  // batteryHealth = GOOD
                        put32(1u);  // batteryPresent = true
                        put32(100u);   // batteryLevel = 100%
                        put32(4200u);  // batteryVoltage = 4200 mV
                        put32(0u);     // batteryCurrentNow
                        put32(0u);     // batteryChargeCounter
                        put32(250u);   // batteryTemperature = 25.0 C
                        put_str16("Li-ion");  // batteryTechnology
                        auto qit_b = pid_queues_.find(tx.sender_pid);
                        const bool empty_b = (qit_b == pid_queues_.end() || qit_b->second.empty());
                        auto rit_b = pid_rings_.find(tx.sender_pid);
                        if (empty_b && rit_b != pid_rings_.end() && rit_b->second && ev.fds.empty() &&
                            rit_b->second->try_push(ev)) {
                            // Delivered via SHM ring + eventfd.
                        } else {
                            pid_queues_[tx.sender_pid].push_back(std::move(ev));
                            if (rit_b != pid_rings_.end() && rit_b->second) {
                                signal_eventfd(rit_b->second->tx_efd);
                            }
                            notify_pid_locked(tx.sender_pid);
                        }
                    }
                }
            }
            return true;
        }
        auto it = handles_.find(tx.target_handle);
        if (it == handles_.end()) return false;
        const int32_t dst_pid = it->second.owner_pid;
        // Always resume a frozen target PID before delivering an incoming Binder tx so AMS never ANRs.
        thaw_pid_locked(dst_pid);
        const uint64_t now = now_ms();
        last_activity_ms_[tx.sender_pid] = now;
        last_activity_ms_[dst_pid] = now;
        tx.target_handle = it->second.binder_ptr;  // target = local binder ptr for receiver (0 for servicemanager)
        tx.cookie = it->second.cookie;
        translate_objects_locked(tx, dst_pid);
        // Match real Linux Binder async serialization: at most one TF_ONE_WAY tx in flight
        // per (dst_pid, binder_ptr) so e.g. BIND_APPLICATION finishes before SCHEDULE_*.
        if ((tx.flags & kTfOneWay) && tx.target_handle != 0 && !tx.data.empty()) {
            const uint64_t akey = async_key(dst_pid, tx.target_handle);
            if (async_in_flight_.count(akey) != 0) {
                async_todo_[akey].push_back(std::move(tx));
                return true;
            }
            async_in_flight_.insert(akey);
        }
        push_to_pid_locked(dst_pid, std::move(tx));
        return true;
    }

    void finish_async(int32_t dst_pid, uint32_t binder_ptr) {
        std::lock_guard<std::mutex> lk(mu_);
        if (binder_ptr == 0) return;
        const uint64_t akey = async_key(dst_pid, binder_ptr);
        async_in_flight_.erase(akey);
        auto it = async_todo_.find(akey);
        if (it == async_todo_.end() || it->second.empty()) return;
        Transaction next = std::move(it->second.front());
        it->second.pop_front();
        if (it->second.empty()) async_todo_.erase(it);
        async_in_flight_.insert(akey);
        push_to_pid_locked(dst_pid, std::move(next));
    }

    static uint64_t pt_key(int32_t pid, int32_t tid) {
        return (static_cast<uint64_t>(static_cast<uint32_t>(pid)) << 32) | static_cast<uint32_t>(tid);
    }

    bool dequeue_for_pid_wait(int32_t pid, int32_t server_tid, uint32_t timeout_ms, Transaction& out) {
        std::unique_lock<std::mutex> lk(mu_);
        auto& cv = get_pid_cv_locked(pid);
        const bool ok = cv->wait_for(lk, std::chrono::milliseconds(timeout_ms), [&]() {
            auto it = pid_queues_.find(pid);
            return it != pid_queues_.end() && !it->second.empty();
        });
        if (!ok) return false;
        auto& q = pid_queues_[pid];
        out = std::move(q.front());
        q.pop_front();
        if (!(out.flags & kTfOneWay) && !out.is_dead_binder) {
            const uint64_t sk = pt_key(pid, server_tid);
            const std::pair<int32_t, int32_t> caller{out.sender_pid, out.sender_tid};
            pending_reply_by_server_tid_[sk].push_back(caller);
            pending_reply_pid_[pid].push_back(caller);
        }
        return true;
    }

    bool dequeue(uint32_t handle, Transaction& out) {
        std::lock_guard<std::mutex> lk(mu_);
        auto it = handles_.find(handle);
        if (it == handles_.end()) return false;
        auto qit = pid_queues_.find(it->second.owner_pid);
        if (qit == pid_queues_.end() || qit->second.empty()) return false;
        out = std::move(qit->second.front());
        qit->second.pop_front();
        return true;
    }

    bool dequeue_wait(uint32_t handle, uint32_t timeout_ms, Transaction& out) {
        std::unique_lock<std::mutex> lk(mu_);
        auto hit = handles_.find(handle);
        if (hit == handles_.end()) return false;
        const int32_t dst_pid = hit->second.owner_pid;
        auto& cv = get_pid_cv_locked(dst_pid);
        const bool ok = cv->wait_for(lk, std::chrono::milliseconds(timeout_ms), [&]() {
            auto it = pid_queues_.find(dst_pid);
            return it != pid_queues_.end() && !it->second.empty();
        });
        if (!ok) return false;
        auto& q = pid_queues_[dst_pid];
        out = std::move(q.front());
        q.pop_front();
        if (!(out.flags & kTfOneWay)) {
            pending_reply_pid_[dst_pid].push_back({out.sender_pid, out.sender_tid});
        }
        return true;
    }

    void enqueue_reply(int32_t target_pid, int32_t target_tid, int32_t server_tid, uint32_t /*from_handle*/, Transaction tx) {
        std::lock_guard<std::mutex> lk(mu_);
        int32_t dst_pid = target_pid;
        int32_t dst_tid = target_tid;
        if (dst_pid == 0) {
            const uint64_t sk = pt_key(tx.sender_pid, server_tid);
            auto sit = pending_reply_by_server_tid_.find(sk);
            if (sit != pending_reply_by_server_tid_.end() && !sit->second.empty()) {
                dst_pid = sit->second.back().first;
                dst_tid = sit->second.back().second;
                sit->second.pop_back();
                auto pit = pending_reply_pid_.find(tx.sender_pid);
                if (pit != pending_reply_pid_.end()) {
                    for (auto rit = pit->second.rbegin(); rit != pit->second.rend(); ++rit) {
                        if (rit->first == dst_pid && rit->second == dst_tid) {
                            pit->second.erase(std::next(rit).base());
                            break;
                        }
                    }
                }
            } else {
                auto it = pending_reply_pid_.find(tx.sender_pid);
                if (it != pending_reply_pid_.end() && !it->second.empty()) {
                    dst_pid = it->second.back().first;
                    dst_tid = it->second.back().second;
                    it->second.pop_back();
                }
            }
        }
        if (dst_pid <= 0) return;
        thaw_pid_locked(dst_pid);
        const uint64_t now = now_ms();
        last_activity_ms_[tx.sender_pid] = now;
        last_activity_ms_[dst_pid] = now;
        // Remove matched waiter from pending_reply_pid_ so dead-reply cleanup won't falsely fire later.
        auto pit = pending_reply_pid_.find(tx.sender_pid);
        if (pit != pending_reply_pid_.end()) {
            for (auto rit = pit->second.rbegin(); rit != pit->second.rend(); ++rit) {
                if (rit->first == dst_pid && rit->second == dst_tid) {
                    pit->second.erase(std::next(rit).base());
                    break;
                }
            }
        }
        translate_objects_locked(tx, dst_pid);
        tx.is_reply = true;
        const uint64_t rk = pt_key(dst_pid, dst_tid);
        reply_queues_[rk].push_back(std::move(tx));
        notify_reply_locked(rk);
    }

    // Returns 1 = got reply, 0 = timeout, -1 = peer dead (emit BR_DEAD_REPLY).
    int dequeue_reply_wait_status(int32_t pid, int32_t tid, uint32_t timeout_ms, Transaction& out) {
        std::unique_lock<std::mutex> lk(mu_);
        const uint64_t rk = pt_key(pid, tid);
        auto& cv = get_reply_cv_locked(rk);
        const bool ok = cv->wait_for(lk, std::chrono::milliseconds(timeout_ms), [&]() {
            auto it = reply_queues_.find(rk);
            if (it != reply_queues_.end() && !it->second.empty()) return true;
            return dead_replies_.count(rk) != 0;
        });
        if (!ok) return 0;
        auto dit = dead_replies_.find(rk);
        auto qit = reply_queues_.find(rk);
        if (qit != reply_queues_.end() && !qit->second.empty()) {
            out = std::move(qit->second.front());
            qit->second.pop_front();
            return 1;
        }
        if (dit != dead_replies_.end()) {
            dead_replies_.erase(dit);
            return -1;
        }
        return 0;
    }

    bool dequeue_reply_wait(int32_t pid, int32_t tid, uint32_t timeout_ms, Transaction& out) {
        return dequeue_reply_wait_status(pid, tid, timeout_ms, out) == 1;
    }

    static bool is_binder_path(const std::string& guest_path) {
        return guest_path == "/dev/binder" || guest_path == "/dev/hwbinder" || guest_path == "/dev/vndbinder";
    }

    static uint32_t protocol_version() { return kBinderCurrentProtocolVersion; }

    static int connect_broker(const char* sock_path) {
        if (!sock_path || !sock_path[0]) return -1;
        struct sockaddr_un addr{};
        if (std::strlen(sock_path) >= sizeof(addr.sun_path)) return -1;
        const int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
        if (fd < 0) return -1;
        addr.sun_family = AF_UNIX;
        std::strncpy(addr.sun_path, sock_path, sizeof(addr.sun_path) - 1);
        if (connect(fd, reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr)) != 0) {
            close(fd);
            return -1;
        }
        return fd;
    }

private:
    static uint64_t now_ms() {
        return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count());
    }
    static bool is_freezable_bg_name(const std::string& name) {
        static const char* const kAllow[] = {
            "com.android.music",
            "com.android.providers.calendar",
            "com.android.calendar",
            "com.android.dialer",
            "com.android.contacts",
            "android.process.media",
            "android.process.acore",
            "com.android.mms",
            "com.android.email",
            "com.android.deskclock",
            "com.android.gallery3d",
        };
        for (const char* p : kAllow) {
            const size_t plen = std::strlen(p);
            if (name == p) return true;
            // KitKat Process.setArgV0 truncates process names to 15 chars (suffix in AOSP 4.4) for PR_SET_NAME.
            if (name.size() == 15 && plen > 15 && std::strcmp(p + plen - 15, name.c_str()) == 0) {
                return true;
            }
            if (name.size() == 15 && plen > 15 && std::strncmp(p, name.c_str(), 15) == 0) {
                return true;
            }
        }
        return false;
    }
    void thaw_pid_locked(int32_t gpid) {
        if (!frozen_pids_.erase(gpid)) return;
        auto hit = host_pids_.find(gpid);
        if (hit != host_pids_.end() && hit->second > 0) {
            kill(hit->second, SIGCONT);
            if (std::getenv("BANYAN_FREEZE_LOG") || std::getenv("BANYAN_BINDER_DEBUG")) {
                std::fprintf(stderr, "[binder freeze] SIGCONT gpid=%d hpid=%d\n",
                             gpid, static_cast<int>(hit->second));
            }
        }
        last_activity_ms_[gpid] = now_ms();
    }
    std::shared_ptr<std::condition_variable>& get_pid_cv_locked(int32_t pid) {
        auto& p = pid_cvs_[pid];
        if (!p) p = std::make_shared<std::condition_variable>();
        return p;
    }
    void notify_pid_locked(int32_t pid) {
        auto it = pid_cvs_.find(pid);
        if (it != pid_cvs_.end() && it->second) it->second->notify_one();
    }
    std::shared_ptr<std::condition_variable>& get_reply_cv_locked(uint64_t rk) {
        auto& p = reply_cvs_[rk];
        if (!p) p = std::make_shared<std::condition_variable>();
        return p;
    }
    void notify_reply_locked(uint64_t rk) {
        auto it = reply_cvs_.find(rk);
        if (it != reply_cvs_.end() && it->second) it->second->notify_one();
    }

    static uint64_t async_key(int32_t pid, uint32_t binder_ptr) {
        return (static_cast<uint64_t>(static_cast<uint32_t>(pid)) << 32) | binder_ptr;
    }
    void push_to_pid_locked(int32_t dst_pid, Transaction&& tx) {
        // Never bypass non-empty pid_queues_ so FIFO order is preserved across ring & socket queue.
        auto qit = pid_queues_.find(dst_pid);
        const bool fallback_queue_empty = (qit == pid_queues_.end() || qit->second.empty());
        auto rit = pid_rings_.find(dst_pid);
        if (fallback_queue_empty && rit != pid_rings_.end() && rit->second && tx.fds.empty()) {
            if (rit->second->try_push(tx)) {
                if (!(tx.flags & kTfOneWay)) {
                    pending_reply_pid_[dst_pid].push_back({tx.sender_pid, tx.sender_tid});
                }
                return;
            }
        }
        pid_queues_[dst_pid].push_back(std::move(tx));
        if (rit != pid_rings_.end() && rit->second) {
            signal_eventfd(rit->second->tx_efd);
        }
        notify_pid_locked(dst_pid);
    }

    mutable std::mutex mu_;
    int32_t context_mgr_pid_ = -1;
    uint32_t next_handle_ = 1;
    std::unordered_map<std::string, uint32_t> name_to_handle_;
    std::unordered_map<uint32_t, BinderNode> nodes_;
    std::unordered_map<uint32_t, HandleEntry> handles_;
    std::unordered_map<uint64_t, uint32_t> ptr_to_handle_;
    std::unordered_map<int32_t, std::shared_ptr<PidRing>> pid_rings_;
    std::unordered_map<int32_t, std::shared_ptr<std::condition_variable>> pid_cvs_;
    std::unordered_map<uint64_t, std::shared_ptr<std::condition_variable>> reply_cvs_;
    std::unordered_map<int32_t, std::deque<Transaction>> pid_queues_;
    std::unordered_map<uint64_t, std::vector<std::pair<int32_t, int32_t>>> pending_reply_by_server_tid_;
    std::unordered_map<int32_t, std::vector<std::pair<int32_t, int32_t>>> pending_reply_pid_;
    std::unordered_map<uint64_t, std::deque<Transaction>> reply_queues_;
    std::unordered_map<uint64_t, bool> dead_replies_;
    std::unordered_map<int32_t, pid_t> host_pids_;
    std::unordered_map<int32_t, std::string> proc_names_;
    std::unordered_map<int32_t, uint64_t> last_activity_ms_;
    std::unordered_set<int32_t> frozen_pids_;
    std::unordered_set<uint64_t> async_in_flight_;
    std::unordered_map<uint64_t, std::deque<Transaction>> async_todo_;
    std::unordered_map<uint32_t, std::vector<std::pair<int32_t, uint32_t>>> death_watchers_;
};

// Multi-threaded Unix-socket Binder broker server shared by servicemanager, surfaceflinger, and app_process.
inline int run_binder_broker_server(const char* sock_path, std::atomic<bool>* stop_flag = nullptr) {
    if (!sock_path || !sock_path[0]) return 2;
    struct sockaddr_un addr{};
    if (std::strlen(sock_path) >= sizeof(addr.sun_path)) return 2;

    unlink(sock_path);
    const int srv = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (srv < 0) return 1;
    addr.sun_family = AF_UNIX;
    std::strncpy(addr.sun_path, sock_path, sizeof(addr.sun_path) - 1);
    if (bind(srv, reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr)) != 0 || listen(srv, 64) != 0) {
        close(srv);
        return 1;
    }

    VirtualBinderRegistry reg;
    const bool debug_log = (std::getenv("BANYAN_BINDER_DEBUG") != nullptr);
    const char* freeze_env = std::getenv("BANYAN_FREEZE_BG");
    const bool freeze_enabled = (freeze_env && freeze_env[0] == '1');
    std::atomic<bool> sweeper_stop{false};
    std::thread freezer_thread;
    if (freeze_enabled) {
        freezer_thread = std::thread([&reg, &sweeper_stop, stop_flag]() {
            while (!sweeper_stop.load(std::memory_order_acquire) &&
                   (!stop_flag || !stop_flag->load(std::memory_order_acquire))) {
                std::this_thread::sleep_for(std::chrono::milliseconds(2500));
                if (sweeper_stop.load(std::memory_order_acquire)) break;
                reg.freeze_idle_background(15000u);
            }
            reg.thaw_all_frozen();
        });
    }
    std::vector<std::thread> workers;
    while (!stop_flag || !stop_flag->load(std::memory_order_acquire)) {
        const int cfd = accept(srv, nullptr, nullptr);
        if (cfd < 0) {
            if (errno == EINTR) continue;
            break;
        }
        pid_t peer_host_pid = 0;
        {
            struct ucred cred{};
            socklen_t clen = sizeof(cred);
            if (getsockopt(cfd, SOL_SOCKET, SO_PEERCRED, &cred, &clen) == 0) {
                peer_host_pid = cred.pid;
            }
        }
        workers.emplace_back([cfd, peer_host_pid, &reg, debug_log]() {
            BrokerHeader hdr{};
            int32_t ring_owner_pid = 0;
            while (recv_all(cfd, &hdr, sizeof(hdr))) {
                const auto op = static_cast<BrokerOp>(hdr.op);
                if (debug_log && op != BrokerOp::RecvTransaction && op != BrokerOp::RecvReply) {
                    std::fprintf(stderr, "[binder] op=%u handle=%u code=%u flags=0x%x pid=%d dlen=%u olen=%u\n",
                                 hdr.op, hdr.handle, hdr.code, hdr.flags, hdr.pid, hdr.data_len, hdr.offsets_len);
                }
                if (op == BrokerOp::RegisterRing) {
                    std::vector<int> fds;
                    int32_t rc = -EINVAL;
                    if (hdr.fd_count == 2 && recv_fds(cfd, 2, fds)) {
                        if (reg.register_pid_ring(hdr.pid, fds[0], fds[1], hdr.data_len, peer_host_pid)) {
                            ring_owner_pid = hdr.pid;
                            rc = 0;
                        }
                    }
                    if (!send_all(cfd, &rc, sizeof(rc))) break;
                } else if (op == BrokerOp::AsyncDone) {
                    reg.finish_async(hdr.pid, hdr.handle);
                    const int32_t rc = 0;
                    if (!send_all(cfd, &rc, sizeof(rc))) break;
                } else if (op == BrokerOp::RequestDeath) {
                    reg.request_death(hdr.handle, hdr.pid, hdr.cookie);
                    const int32_t rc = 0;
                    if (!send_all(cfd, &rc, sizeof(rc))) break;
                } else if (op == BrokerOp::ClearDeath) {
                    reg.clear_death(hdr.handle, hdr.pid, hdr.cookie);
                    const int32_t rc = 0;
                    if (!send_all(cfd, &rc, sizeof(rc))) break;
                } else if (op == BrokerOp::SetProcName) {
                    std::string name;
                    if (hdr.data_len > 0 && hdr.data_len <= 256u) {
                        name.resize(hdr.data_len);
                        if (!recv_all(cfd, name.data(), hdr.data_len)) break;
                    }
                    reg.set_proc_name(hdr.pid, peer_host_pid, name);
                    const int32_t rc = 0;
                    if (!send_all(cfd, &rc, sizeof(rc))) break;
                } else if (op == BrokerOp::SetContextMgr) {
                    const int32_t rc = reg.set_context_manager(hdr.pid) ? 0 : -EBUSY;
                    if (!send_all(cfd, &rc, sizeof(rc))) break;
                } else if (op == BrokerOp::RegisterService) {
                    std::string name(hdr.data_len, '\0');
                    if (hdr.data_len > 0 && !recv_all(cfd, name.data(), hdr.data_len)) break;
                    const uint32_t h = reg.register_service(name, hdr.pid);
                    if (!send_all(cfd, &h, sizeof(h))) break;
                } else if (op == BrokerOp::FindService) {
                    std::string name(hdr.data_len, '\0');
                    if (hdr.data_len > 0 && !recv_all(cfd, name.data(), hdr.data_len)) break;
                    const uint32_t h = reg.find_service(name);
                    if (!send_all(cfd, &h, sizeof(h))) break;
                } else if (op == BrokerOp::SendTransaction) {
                    Transaction tx;
                    tx.target_handle = hdr.handle;
                    tx.code = hdr.code;
                    tx.flags = hdr.flags;
                    tx.sender_pid = hdr.pid;
                    tx.sender_tid = hdr.tid;
                    tx.sender_euid = hdr.euid;
                    tx.cookie = hdr.cookie;
                    tx.data.resize(hdr.data_len);
                    if (hdr.data_len > 0 && !recv_all(cfd, tx.data.data(), hdr.data_len)) break;
                    const uint32_t off_count = hdr.offsets_len / 4u;
                    tx.offsets.resize(off_count);
                    if (hdr.offsets_len > 0 && !recv_all(cfd, tx.offsets.data(), off_count * 4u)) break;
                    if (hdr.fd_count > 0 && !recv_fds(cfd, hdr.fd_count, tx.fds)) break;
                    if (debug_log) {
                        std::string printable;
                        for (uint8_t b : tx.data) {
                            if (b >= 32 && b < 127) printable.push_back(static_cast<char>(b));
                            else if (b != 0) printable.push_back('.');
                        }
                        std::fprintf(stderr, "  [binder tx] code=%u off=%u fds=%u pid=%d tid=%d euid=%u data='%s'\n",
                                     tx.code, off_count, hdr.fd_count, tx.sender_pid, tx.sender_tid, tx.sender_euid, printable.c_str());
                    }
                    const int32_t rc = reg.enqueue(std::move(tx)) ? 0 : -EPIPE;
                    if (!send_all(cfd, &rc, sizeof(rc))) break;
                } else if (op == BrokerOp::SendReply) {
                    Transaction tx;
                    tx.target_handle = hdr.handle;
                    tx.code = hdr.code;
                    tx.flags = hdr.flags;
                    tx.sender_pid = hdr.pid;
                    tx.sender_tid = hdr.tid;
                    tx.sender_euid = hdr.euid;
                    tx.cookie = hdr.cookie;
                    tx.data.resize(hdr.data_len);
                    if (hdr.data_len > 0 && !recv_all(cfd, tx.data.data(), hdr.data_len)) break;
                    const uint32_t off_count = hdr.offsets_len / 4u;
                    tx.offsets.resize(off_count);
                    if (hdr.offsets_len > 0 && !recv_all(cfd, tx.offsets.data(), off_count * 4u)) break;
                    if (hdr.fd_count > 0 && !recv_fds(cfd, hdr.fd_count, tx.fds)) break;
                    reg.enqueue_reply(hdr.reply_pid, hdr.reply_tid, hdr.tid, hdr.handle, std::move(tx));
                    const int32_t rc = 0;
                    if (!send_all(cfd, &rc, sizeof(rc))) break;
                } else if (op == BrokerOp::RecvTransaction || op == BrokerOp::RecvReply) {
                    Transaction tx;
                    const uint32_t timeout_ms = hdr.flags ? hdr.flags : 100u;
                    BrokerHeader resp{};
                    if (op == BrokerOp::RecvTransaction) {
                        if (reg.dequeue_for_pid_wait(hdr.pid, hdr.tid, timeout_ms, tx)) {
                            resp.op = tx.is_dead_binder ? 0xFFFFFFFEu : static_cast<uint32_t>(op);
                            if (tx.is_dead_binder) resp.cookie = tx.cookie;
                        }
                    } else {
                        const int st = reg.dequeue_reply_wait_status(hdr.pid, hdr.tid, timeout_ms, tx);
                        if (st == 1) resp.op = static_cast<uint32_t>(op);
                        else if (st == -1) resp.op = 0xFFFFFFFFu;  // BR_DEAD_REPLY
                    }
                    if (resp.op == static_cast<uint32_t>(op)) {
                        resp.handle = tx.target_handle;
                        resp.code = tx.code;
                        resp.flags = tx.flags;
                        resp.pid = tx.sender_pid;
                        resp.tid = tx.sender_tid;
                        resp.euid = tx.sender_euid;
                        resp.cookie = tx.cookie;
                        resp.data_len = static_cast<uint32_t>(tx.data.size());
                        resp.offsets_len = static_cast<uint32_t>(tx.offsets.size() * 4u);
                        resp.fd_count = static_cast<uint32_t>(tx.fds.size());
                        if (!send_all(cfd, &resp, sizeof(resp))) break;
                        if (!tx.data.empty() && !send_all(cfd, tx.data.data(), tx.data.size())) break;
                        if (!tx.offsets.empty() && !send_all(cfd, tx.offsets.data(), tx.offsets.size() * 4u)) break;
                        if (!tx.fds.empty()) {
                            send_fds(cfd, tx.fds);
                            for (int f : tx.fds) close(f);
                        }
                    } else {
                        if (!send_all(cfd, &resp, sizeof(resp))) break;
                    }
                } else {
                    break;
                }
            }
            if (ring_owner_pid > 0) reg.unregister_pid(ring_owner_pid);
            close(cfd);
        });
        workers.back().detach();
    }
    sweeper_stop.store(true, std::memory_order_release);
    if (freezer_thread.joinable()) freezer_thread.join();
    reg.thaw_all_frozen();
    close(srv);
    unlink(sock_path);
    return 0;
}

}  // namespace banyan::binder

#endif  // BANYAN_BINDER_H
