#ifndef BANYAN_BINDER64_H
#define BANYAN_BINDER64_H

// Native ARM64 Android Binder protocol v8 (verified against Android 5.1.1 libbinder.so & servicemanager).
// Runs lossless 64-bit binder pointers, cookies, offsets, SCM_RIGHTS FDs, death notifications,
// TF_ONE_WAY serialization, and virtual batteryproperties. Separate from KitKat 32-bit banyan_binder.h
// so Android 4.4.2 remains 100% untouched.

#include <atomic>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <sys/socket.h>
#include <sys/un.h>
#include <thread>
#include <unistd.h>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace banyan::binder64 {

constexpr uint32_t kProtocolVersion = 8u;

constexpr uint32_t kIoctlBinderWriteRead = 0xc0306201u;
constexpr uint32_t kIoctlBinderSetIdleTimeout = 0x40086203u;
constexpr uint32_t kIoctlBinderSetMaxThreads = 0x40046205u;
constexpr uint32_t kIoctlBinderSetIdlePriority = 0x40046206u;
constexpr uint32_t kIoctlBinderSetContextMgr = 0x40046207u;
constexpr uint32_t kIoctlBinderThreadExit = 0x40046208u;
constexpr uint32_t kIoctlBinderVersion = 0xc0046209u;

constexpr uint32_t kBcTransaction = 0x40406300u;
constexpr uint32_t kBcReply = 0x40406301u;
constexpr uint32_t kBcFreeBuffer = 0x40086303u;
constexpr uint32_t kBcIncrefs = 0x40046304u;
constexpr uint32_t kBcAcquire = 0x40046305u;
constexpr uint32_t kBcRelease = 0x40046306u;
constexpr uint32_t kBcDecrefs = 0x40046307u;
constexpr uint32_t kBcIncrefsDone = 0x40106308u;
constexpr uint32_t kBcAcquireDone = 0x40106309u;
constexpr uint32_t kBcRegisterLooper = 0x0000630bu;
constexpr uint32_t kBcEnterLooper = 0x0000630cu;
constexpr uint32_t kBcExitLooper = 0x0000630du;
// Verified in AOSP 5.1.1 libbinder.so: _IOW('c', 14/15, 12) packed handle+uintptr!
constexpr uint32_t kBcRequestDeathNotification = 0x400c630eu;
constexpr uint32_t kBcClearDeathNotification = 0x400c630fu;
constexpr uint32_t kBcDeadBinderDone = 0x40086310u;

constexpr uint32_t kBrError = 0x80047200u;
constexpr uint32_t kBrOk = 0x00007201u;
constexpr uint32_t kBrTransaction = 0x80407202u;
constexpr uint32_t kBrReply = 0x80407203u;
constexpr uint32_t kBrDeadReply = 0x00007205u;
constexpr uint32_t kBrTransactionComplete = 0x00007206u;
constexpr uint32_t kBrIncrefs = 0x80107207u;
constexpr uint32_t kBrAcquire = 0x80107208u;
constexpr uint32_t kBrRelease = 0x80107209u;
constexpr uint32_t kBrDecrefs = 0x8010720au;
constexpr uint32_t kBrNoop = 0x0000720cu;
constexpr uint32_t kBrSpawnLooper = 0x0000720du;
constexpr uint32_t kBrDeadBinder = 0x8008720fu;
constexpr uint32_t kBrClearDeathNotificationDone = 0x80087210u;

constexpr uint32_t kTfOneWay = 0x01u;
constexpr uint32_t kBinderTypeBinder = 0x73622a85u;
constexpr uint32_t kBinderTypeHandle = 0x73682a85u;
constexpr uint32_t kBinderTypeFd = 0x66642a85u;

struct BinderWriteRead64 {
    int64_t write_size;
    int64_t write_consumed;
    uint64_t write_buffer;
    int64_t read_size;
    int64_t read_consumed;
    uint64_t read_buffer;
};
static_assert(sizeof(BinderWriteRead64) == 48, "ARM64 binder_write_read must be 48 bytes");

struct FlatBinderObject64 {
    uint32_t type;
    uint32_t flags;
    uint64_t binder;
    uint64_t cookie;
};
static_assert(sizeof(FlatBinderObject64) == 24, "ARM64 flat_binder_object must be 24 bytes");

struct BinderTxnData64 {
    uint64_t target;
    uint64_t cookie;
    uint32_t code;
    uint32_t flags;
    int32_t sender_pid;
    uint32_t sender_euid;
    uint64_t data_size;
    uint64_t offsets_size;
    uint64_t data_ptr;
    uint64_t offsets_ptr;
};
static_assert(sizeof(BinderTxnData64) == 64, "ARM64 binder_transaction_data must be 64 bytes");

struct HandleCookiePacked64 {
    uint32_t handle;
    uint64_t cookie;
} __attribute__((packed));
static_assert(sizeof(HandleCookiePacked64) == 12, "ARM64 binder_handle_cookie must be 12 bytes");

enum class BrokerOp : uint32_t {
    SetContextMgr = 1,
    SendTransaction = 4,
    RecvTransaction = 5,
    SendReply = 6,
    RecvReply = 7,
    AsyncDone = 10,
    RequestDeath = 11,
    ClearDeath = 12,
};

struct BrokerHeader64 {
    uint32_t op = 0;
    uint32_t code = 0;
    uint32_t flags = 0;
    int32_t pid = 0;
    int32_t tid = 0;
    uint32_t euid = 0;
    int32_t reply_pid = 0;
    int32_t reply_tid = 0;
    uint64_t target = 0;
    uint64_t cookie = 0;
    uint32_t data_len = 0;
    uint32_t offsets_len = 0;
    uint32_t fd_count = 0;
    uint32_t pad = 0;
};

struct Tx64 {
    uint64_t target = 0;
    uint64_t cookie = 0;
    uint32_t code = 0;
    uint32_t flags = 0;
    int32_t sender_pid = 0;
    int32_t sender_tid = 0;
    uint32_t sender_euid = 0;
    bool is_dead_binder = false;
    std::vector<uint8_t> data;
    std::vector<uint64_t> offsets;
    std::vector<int> fds;
};

inline bool send_all(int fd, const void* buf, size_t len) {
    const uint8_t* p = static_cast<const uint8_t*>(buf);
    while (len > 0) {
        const ssize_t n = send(fd, p, len, MSG_NOSIGNAL);
        if (n < 0) {
            if (errno == EINTR) continue;
            return false;
        }
        if (n == 0) return false;
        p += n;
        len -= static_cast<size_t>(n);
    }
    return true;
}

inline bool recv_all(int fd, void* buf, size_t len) {
    uint8_t* p = static_cast<uint8_t*>(buf);
    while (len > 0) {
        const ssize_t n = recv(fd, p, len, 0);
        if (n < 0) {
            if (errno == EINTR) continue;
            return false;
        }
        if (n == 0) return false;
        p += n;
        len -= static_cast<size_t>(n);
    }
    return true;
}

inline bool send_fds(int sock, const std::vector<int>& fds) {
    if (fds.empty()) return true;
    const size_t n = fds.size();
    char dummy = 'F';
    struct iovec iov{};
    iov.iov_base = &dummy;
    iov.iov_len = 1;
    std::vector<uint8_t> cbuf(CMSG_SPACE(sizeof(int) * n), 0);
    struct msghdr msg{};
    msg.msg_iov = &iov;
    msg.msg_iovlen = 1;
    msg.msg_control = cbuf.data();
    msg.msg_controllen = cbuf.size();
    struct cmsghdr* cmsg = CMSG_FIRSTHDR(&msg);
    cmsg->cmsg_level = SOL_SOCKET;
    cmsg->cmsg_type = SCM_RIGHTS;
    cmsg->cmsg_len = CMSG_LEN(sizeof(int) * n);
    std::memcpy(CMSG_DATA(cmsg), fds.data(), sizeof(int) * n);
    return sendmsg(sock, &msg, MSG_NOSIGNAL) == 1;
}

inline bool recv_fds(int sock, size_t count, std::vector<int>& out) {
    out.clear();
    if (count == 0) return true;
    char dummy = 0;
    struct iovec iov{};
    iov.iov_base = &dummy;
    iov.iov_len = 1;
    std::vector<uint8_t> cbuf(CMSG_SPACE(sizeof(int) * count), 0);
    struct msghdr msg{};
    msg.msg_iov = &iov;
    msg.msg_iovlen = 1;
    msg.msg_control = cbuf.data();
    msg.msg_controllen = cbuf.size();
    ssize_t r;
    do {
        r = recvmsg(sock, &msg, 0);
    } while (r < 0 && errno == EINTR);
    if (r <= 0) return false;
    struct cmsghdr* cmsg = CMSG_FIRSTHDR(&msg);
    if (!cmsg || cmsg->cmsg_level != SOL_SOCKET || cmsg->cmsg_type != SCM_RIGHTS) return false;
    const size_t bytes = cmsg->cmsg_len - CMSG_LEN(0);
    const size_t got = std::min(count, bytes / sizeof(int));
    out.resize(got);
    std::memcpy(out.data(), CMSG_DATA(cmsg), got * sizeof(int));
    return got == count;
}

struct PtrKey64 {
    int32_t pid = 0;
    uint64_t ptr = 0;
    bool operator==(const PtrKey64& o) const { return pid == o.pid && ptr == o.ptr; }
};
struct PtrKey64Hash {
    size_t operator()(const PtrKey64& k) const {
        return std::hash<uint64_t>{}(k.ptr) ^ (std::hash<int32_t>{}(k.pid) * 0x9e3779b97f4a7c15ULL);
    }
};

struct AsyncKey64 {
    int32_t pid = 0;
    uint64_t ptr = 0;
    bool operator==(const AsyncKey64& o) const { return pid == o.pid && ptr == o.ptr; }
};
struct AsyncKey64Hash {
    size_t operator()(const AsyncKey64& k) const {
        return std::hash<uint64_t>{}(k.ptr) ^ (std::hash<int32_t>{}(k.pid) * 0x517cc1b727220a95ULL);
    }
};

class Registry64 {
public:
    struct HandleEntry {
        uint32_t handle = 0;
        int32_t owner_pid = 0;
        uint64_t binder_ptr = 0;
        uint64_t cookie = 0;
    };

    static uint64_t pt_key(int32_t pid, int32_t tid) {
        return (static_cast<uint64_t>(static_cast<uint32_t>(pid)) << 32) | static_cast<uint32_t>(tid);
    }

    bool set_context_manager(int32_t pid) {
        std::lock_guard<std::mutex> lk(mu_);
        if (context_mgr_pid_ >= 0 && context_mgr_pid_ != pid) {
            // Allow restart if previous context manager died.
            if (active_pids_.count(context_mgr_pid_) != 0) return false;
        }
        context_mgr_pid_ = pid;
        active_pids_.insert(pid);
        handles_[0] = HandleEntry{0, pid, 0, 0};
        return true;
    }

    void register_conn(int32_t pid) {
        if (pid <= 0) return;
        std::lock_guard<std::mutex> lk(mu_);
        active_pids_.insert(pid);
        active_conns_[pid]++;
    }

    void unregister_conn(int32_t pid) {
        if (pid <= 0) return;
        std::lock_guard<std::mutex> lk(mu_);
        auto cit = active_conns_.find(pid);
        if (cit != active_conns_.end()) {
            if (--cit->second > 0) return;
            active_conns_.erase(cit);
        }
        unregister_pid_locked(pid);
    }

    void register_pid(int32_t pid) {
        if (pid <= 0) return;
        std::lock_guard<std::mutex> lk(mu_);
        active_pids_.insert(pid);
    }

    void request_death(uint32_t handle, int32_t watcher_pid, uint64_t cookie) {
        std::lock_guard<std::mutex> lk(mu_);
        if (handle == 0 || handles_.find(handle) == handles_.end()) {
            Tx64 dead{};
            dead.is_dead_binder = true;
            dead.cookie = cookie;
            dead.flags = kTfOneWay;
            push_locked(watcher_pid, std::move(dead));
            return;
        }
        death_watchers_[handle].push_back({watcher_pid, cookie});
    }

    void clear_death(uint32_t handle, int32_t watcher_pid, uint64_t cookie) {
        std::lock_guard<std::mutex> lk(mu_);
        auto it = death_watchers_.find(handle);
        if (it == death_watchers_.end()) return;
        auto& vec = it->second;
        for (auto vit = vec.begin(); vit != vec.end(); ) {
            if (vit->first == watcher_pid && vit->second == cookie) vit = vec.erase(vit);
            else ++vit;
        }
        if (vec.empty()) death_watchers_.erase(it);
    }

    void unregister_pid(int32_t pid) {
        std::lock_guard<std::mutex> lk(mu_);
        unregister_pid_locked(pid);
    }

    void unregister_pid_locked(int32_t pid) {
        active_pids_.erase(pid);
        if (context_mgr_pid_ == pid) context_mgr_pid_ = -1;
        std::vector<uint32_t> dead_handles;
        for (auto it = handles_.begin(); it != handles_.end(); ) {
            if (it->second.owner_pid == pid) {
                dead_handles.push_back(it->first);
                it = handles_.erase(it);
            } else {
                ++it;
            }
        }
        for (auto it = ptr_to_handle_.begin(); it != ptr_to_handle_.end(); ) {
            if (it->first.pid == pid) it = ptr_to_handle_.erase(it);
            else ++it;
        }
        for (uint32_t dh : dead_handles) {
            auto wit = death_watchers_.find(dh);
            if (wit == death_watchers_.end()) continue;
            auto list = std::move(wit->second);
            death_watchers_.erase(wit);
            for (const auto& [wpid, cookie] : list) {
                if (wpid == pid || wpid <= 0) continue;
                Tx64 dead{};
                dead.is_dead_binder = true;
                dead.cookie = cookie;
                dead.flags = kTfOneWay;
                push_locked(wpid, std::move(dead));
            }
        }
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

    static bool parcel_matches_service(const std::vector<uint8_t>& data, const char* ascii_name) {
        const size_t n = std::strlen(ascii_name);
        if (n == 0 || data.size() < 4 + (n + 1) * 2) return false;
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
    static constexpr uint32_t kVirtualMediaHandle = 999902u;

    bool enqueue(Tx64 tx) {
        std::lock_guard<std::mutex> lk(mu_);
        active_pids_.insert(tx.sender_pid);
        const uint64_t rk = pt_key(tx.sender_pid, tx.sender_tid);
        if (tx.target == 0 && (tx.code == 1 || tx.code == 2) &&
            (parcel_matches_service(tx.data, "batterypropreg") ||
             parcel_matches_service(tx.data, "batteryproperties"))) {
            if (!(tx.flags & kTfOneWay)) {
                Tx64 rep{};
                FlatBinderObject64 obj{};
                obj.type = kBinderTypeHandle;
                obj.flags = 0x17fu;
                obj.binder = kVirtualBatteryHandle;
                obj.cookie = 0;
                rep.data.resize(sizeof(obj));
                std::memcpy(rep.data.data(), &obj, sizeof(obj));
                rep.offsets.push_back(0);
                reply_queues_[rk].push_back(std::move(rep));
                notify_reply_locked(rk);
            }
            return true;
        }
        if (tx.target == 0 && (tx.code == 1 || tx.code == 2) &&
            (parcel_matches_service(tx.data, "media.sound_trigger_hw") ||
             (stub_media_ &&
              (parcel_matches_service(tx.data, "media.audio_flinger") ||
               parcel_matches_service(tx.data, "media.audio_policy") ||
               parcel_matches_service(tx.data, "media.player") ||
               parcel_matches_service(tx.data, "android.security.keystore"))))) {
            if (!(tx.flags & kTfOneWay)) {
                Tx64 rep{};
                FlatBinderObject64 obj{};
                obj.type = kBinderTypeHandle;
                obj.flags = 0x17fu;
                obj.binder = kVirtualMediaHandle;
                obj.cookie = 0;
                rep.data.resize(sizeof(obj));
                std::memcpy(rep.data.data(), &obj, sizeof(obj));
                rep.offsets.push_back(0);
                reply_queues_[rk].push_back(std::move(rep));
                notify_reply_locked(rk);
            }
            return true;
        }
        if (tx.target == kVirtualBatteryHandle || tx.target == kVirtualMediaHandle) {
            if (tx.target == kVirtualBatteryHandle && tx.code == 1 && !tx.offsets.empty()) {
                const uint64_t off = tx.offsets[0];
                if (off + sizeof(FlatBinderObject64) <= tx.data.size()) {
                    FlatBinderObject64 listener{};
                    std::memcpy(&listener, tx.data.data() + off, sizeof(listener));
                    if (listener.type == kBinderTypeBinder && listener.binder != 0 && listener.cookie != 0) {
                        Tx64 cb{};
                        cb.target = listener.binder;
                        cb.cookie = listener.cookie;
                        cb.code = 1;  // IBatteryPropertiesListener.batteryPropertiesChanged
                        cb.flags = kTfOneWay;
                        cb.sender_pid = 0;
                        cb.sender_euid = 0;
                        auto wr_u32 = [&](uint32_t v) {
                            const size_t p = cb.data.size();
                            cb.data.resize(p + 4);
                            std::memcpy(cb.data.data() + p, &v, 4);
                        };
                        auto wr_str16 = [&](const char* s) {
                            const uint32_t n = static_cast<uint32_t>(std::strlen(s));
                            wr_u32(n);
                            for (uint32_t i = 0; i <= n; ++i) {
                                cb.data.push_back(static_cast<uint8_t>(s[i]));
                                cb.data.push_back(0);
                            }
                            while ((cb.data.size() & 3u) != 0) cb.data.push_back(0);
                        };
                        // writeInterfaceToken("android.os.IBatteryPropertiesListener")
                        wr_u32(0x00000100u);  // STRICT_MODE_PENALTY_GATHER
                        wr_str16("android.os.IBatteryPropertiesListener");
                        // Non-null BatteryProperties
                        wr_u32(1u);
                        wr_u32(1u);     // chargerAcOnline
                        wr_u32(0u);     // chargerUsbOnline
                        wr_u32(0u);     // chargerWirelessOnline
                        wr_u32(2u);     // batteryStatus = BATTERY_STATUS_CHARGING
                        wr_u32(2u);     // batteryHealth = BATTERY_HEALTH_GOOD
                        wr_u32(1u);     // batteryPresent
                        wr_u32(100u);   // batteryLevel = 100%
                        wr_u32(4200u);  // batteryVoltage = 4200 mV
                        wr_u32(280u);   // batteryTemperature = 28.0 C
                        wr_str16("Li-ion");
                        push_locked(tx.sender_pid, std::move(cb));
                    }
                }
            }
            if (!(tx.flags & kTfOneWay)) {
                Tx64 rep{};
                rep.data.assign(tx.code == 2 ? 8 : 4, 0);
                reply_queues_[rk].push_back(std::move(rep));
                notify_reply_locked(rk);
            }
            return true;
        }
        auto it = handles_.find(static_cast<uint32_t>(tx.target));
        if (it == handles_.end()) return false;
        const int32_t dst_pid = it->second.owner_pid;
        tx.target = it->second.binder_ptr;
        tx.cookie = it->second.cookie;
        translate_objects_locked(tx, dst_pid);
        if ((tx.flags & kTfOneWay) && tx.target != 0 && !tx.data.empty()) {
            AsyncKey64 akey{dst_pid, tx.target};
            if (async_in_flight_.count(akey) != 0) {
                async_todo_[akey].push_back(std::move(tx));
                return true;
            }
            async_in_flight_.insert(akey);
        }
        if (!(tx.flags & kTfOneWay)) {
            pending_reply_pid_[dst_pid].push_back({tx.sender_pid, tx.sender_tid});
        }
        push_locked(dst_pid, std::move(tx));
        return true;
    }

    void finish_async(int32_t pid, uint64_t binder_ptr) {
        std::lock_guard<std::mutex> lk(mu_);
        AsyncKey64 akey{pid, binder_ptr};
        auto it = async_todo_.find(akey);
        if (it != async_todo_.end() && !it->second.empty()) {
            Tx64 next = std::move(it->second.front());
            it->second.pop_front();
            if (it->second.empty()) async_todo_.erase(it);
            push_locked(pid, std::move(next));
        } else {
            async_in_flight_.erase(akey);
        }
    }

    void enqueue_reply(int32_t reply_pid, int32_t reply_tid, int32_t server_pid, Tx64 tx) {
        std::lock_guard<std::mutex> lk(mu_);
        translate_objects_locked(tx, reply_pid);
        const uint64_t rk = pt_key(reply_pid, reply_tid);
        auto pit = pending_reply_pid_.find(server_pid);
        if (pit != pending_reply_pid_.end()) {
            auto& vec = pit->second;
            for (auto vit = vec.begin(); vit != vec.end(); ++vit) {
                if (vit->first == reply_pid && vit->second == reply_tid) {
                    vec.erase(vit);
                    break;
                }
            }
        }
        reply_queues_[rk].push_back(std::move(tx));
        notify_reply_locked(rk);
    }

    bool recv_tx(int32_t pid, uint32_t timeout_ms, Tx64& out) {
        std::unique_lock<std::mutex> lk(mu_);
        auto& cv = pid_cvs_[pid];
        if (!cv) cv = std::make_shared<std::condition_variable>();
        auto& q = pid_queues_[pid];
        if (q.empty()) {
            cv->wait_for(lk, std::chrono::milliseconds(timeout_ms), [&]() { return !q.empty(); });
        }
        if (q.empty()) return false;
        out = std::move(q.front());
        q.pop_front();
        return true;
    }

    int recv_reply(int32_t pid, int32_t tid, uint32_t timeout_ms, Tx64& out) {
        std::unique_lock<std::mutex> lk(mu_);
        const uint64_t rk = pt_key(pid, tid);
        auto& cv = reply_cvs_[rk];
        if (!cv) cv = std::make_shared<std::condition_variable>();
        auto& q = reply_queues_[rk];
        if (q.empty() && !dead_replies_[rk]) {
            cv->wait_for(lk, std::chrono::milliseconds(timeout_ms), [&]() { return !q.empty() || dead_replies_[rk]; });
        }
        if (!q.empty()) {
            out = std::move(q.front());
            q.pop_front();
            return 1;
        }
        if (dead_replies_[rk]) {
            dead_replies_.erase(rk);
            return -1;
        }
        return 0;
    }

    void set_stub_media(bool v) { stub_media_ = v; }

private:
    bool stub_media_ = false;
    void translate_objects_locked(Tx64& tx, int32_t dst_pid) {
        for (uint64_t off : tx.offsets) {
            if (off + sizeof(FlatBinderObject64) > tx.data.size()) continue;
            FlatBinderObject64 obj{};
            std::memcpy(&obj, tx.data.data() + off, sizeof(obj));
            if (obj.type == kBinderTypeBinder) {
                PtrKey64 key{tx.sender_pid, obj.binder};
                uint32_t h = 0;
                auto it = ptr_to_handle_.find(key);
                if (it != ptr_to_handle_.end()) {
                    h = it->second;
                } else {
                    h = next_handle_++;
                    ptr_to_handle_[key] = h;
                    handles_[h] = HandleEntry{h, tx.sender_pid, obj.binder, obj.cookie};
                }
                obj.type = kBinderTypeHandle;
                obj.binder = h;
                obj.cookie = 0;
                std::memcpy(tx.data.data() + off, &obj, sizeof(obj));
            } else if (obj.type == kBinderTypeHandle) {
                auto it = handles_.find(static_cast<uint32_t>(obj.binder));
                if (it != handles_.end() && it->second.owner_pid == dst_pid && it->second.binder_ptr != 0) {
                    obj.type = kBinderTypeBinder;
                    obj.binder = it->second.binder_ptr;
                    obj.cookie = it->second.cookie;
                    std::memcpy(tx.data.data() + off, &obj, sizeof(obj));
                }
            }
        }
    }

    void push_locked(int32_t dst_pid, Tx64&& tx) {
        pid_queues_[dst_pid].push_back(std::move(tx));
        auto it = pid_cvs_.find(dst_pid);
        if (it != pid_cvs_.end() && it->second) it->second->notify_one();
    }

    void notify_reply_locked(uint64_t rk) {
        auto it = reply_cvs_.find(rk);
        if (it != reply_cvs_.end() && it->second) it->second->notify_one();
    }

    std::mutex mu_;
    int32_t context_mgr_pid_ = -1;
    uint32_t next_handle_ = 1;
    std::unordered_set<int32_t> active_pids_;
    std::unordered_map<int32_t, int32_t> active_conns_;
    std::unordered_map<uint32_t, HandleEntry> handles_;
    std::unordered_map<PtrKey64, uint32_t, PtrKey64Hash> ptr_to_handle_;
    std::unordered_map<int32_t, std::shared_ptr<std::condition_variable>> pid_cvs_;
    std::unordered_map<uint64_t, std::shared_ptr<std::condition_variable>> reply_cvs_;
    std::unordered_map<int32_t, std::deque<Tx64>> pid_queues_;
    std::unordered_map<uint64_t, std::deque<Tx64>> reply_queues_;
    std::unordered_map<uint64_t, bool> dead_replies_;
    std::unordered_map<int32_t, std::vector<std::pair<int32_t, int32_t>>> pending_reply_pid_;
    std::unordered_set<AsyncKey64, AsyncKey64Hash> async_in_flight_;
    std::unordered_map<AsyncKey64, std::deque<Tx64>, AsyncKey64Hash> async_todo_;
    std::unordered_map<uint32_t, std::vector<std::pair<int32_t, uint64_t>>> death_watchers_;
};

inline int run_broker_server(const char* sock_path, const char* session_id) {
    if (!sock_path || !sock_path[0]) return 1;
    unlink(sock_path);
    const int srv = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (srv < 0) return 1;
    struct sockaddr_un au{};
    au.sun_family = AF_UNIX;
    std::strncpy(au.sun_path, sock_path, sizeof(au.sun_path) - 1);
    if (bind(srv, reinterpret_cast<struct sockaddr*>(&au), sizeof(au)) != 0 || listen(srv, 64) != 0) {
        std::fprintf(stderr, "[binder64] failed to bind %s: %s\n", sock_path, strerror(errno));
        close(srv);
        return 1;
    }

    Registry64 reg;
    reg.set_stub_media(std::getenv("BANYAN_STUB_MEDIA") != nullptr);
    const bool debug_log = (std::getenv("BANYAN_BINDER_DEBUG") != nullptr);
    (void)session_id;

    for (;;) {
        const int cfd = accept(srv, nullptr, nullptr);
        if (cfd < 0) {
            if (errno == EINTR) continue;
            break;
        }
        std::thread([cfd, &reg, debug_log]() {
            BrokerHeader64 hdr{};
            int32_t owner_pid = 0;
            while (recv_all(cfd, &hdr, sizeof(hdr))) {
                const auto op = static_cast<BrokerOp>(hdr.op);
                if (hdr.pid > 0 && owner_pid == 0) {
                    owner_pid = hdr.pid;
                    reg.register_conn(owner_pid);
                }
                if (debug_log && op != BrokerOp::RecvTransaction && op != BrokerOp::RecvReply) {
                    std::fprintf(stderr, "[binder64] op=%u target=0x%llx code=%u flags=0x%x pid=%d tid=%d dlen=%u olen=%u fds=%u\n",
                                 hdr.op, static_cast<unsigned long long>(hdr.target), hdr.code, hdr.flags,
                                 hdr.pid, hdr.tid, hdr.data_len, hdr.offsets_len, hdr.fd_count);
                }
                if (op == BrokerOp::SetContextMgr) {
                    const int32_t rc = reg.set_context_manager(hdr.pid) ? 0 : -EBUSY;
                    if (!send_all(cfd, &rc, sizeof(rc))) break;
                } else if (op == BrokerOp::AsyncDone) {
                    reg.finish_async(hdr.pid, hdr.target);
                    const int32_t rc = 0;
                    if (!send_all(cfd, &rc, sizeof(rc))) break;
                } else if (op == BrokerOp::RequestDeath) {
                    reg.request_death(static_cast<uint32_t>(hdr.target), hdr.pid, hdr.cookie);
                    const int32_t rc = 0;
                    if (!send_all(cfd, &rc, sizeof(rc))) break;
                } else if (op == BrokerOp::ClearDeath) {
                    reg.clear_death(static_cast<uint32_t>(hdr.target), hdr.pid, hdr.cookie);
                    const int32_t rc = 0;
                    if (!send_all(cfd, &rc, sizeof(rc))) break;
                } else if (op == BrokerOp::SendTransaction) {
                    Tx64 tx{};
                    tx.target = hdr.target;
                    tx.cookie = hdr.cookie;
                    tx.code = hdr.code;
                    tx.flags = hdr.flags;
                    tx.sender_pid = hdr.pid;
                    tx.sender_tid = hdr.tid;
                    tx.sender_euid = hdr.euid;
                    if (hdr.data_len > 16u * 1024u * 1024u || hdr.offsets_len > 1024u * 1024u) break;
                    tx.data.resize(hdr.data_len);
                    if (hdr.data_len > 0 && !recv_all(cfd, tx.data.data(), hdr.data_len)) break;
                    const size_t off_n = hdr.offsets_len / 8u;
                    tx.offsets.resize(off_n);
                    if (hdr.offsets_len > 0 && !recv_all(cfd, tx.offsets.data(), off_n * 8u)) break;
                    if (hdr.fd_count > 0 && !recv_fds(cfd, hdr.fd_count, tx.fds)) break;
                    if (debug_log && op == BrokerOp::SendTransaction && tx.target == 0 && !tx.data.empty()) {
                        std::string s;
                        for (size_t i = 0; i + 1 < tx.data.size(); i += 2) {
                            if (tx.data[i] >= 32 && tx.data[i] < 127 && tx.data[i + 1] == 0) s.push_back((char)tx.data[i]);
                            else if (!s.empty() && s.back() != ' ') s.push_back(' ');
                        }
                        std::fprintf(stderr, "[binder64]   sm-req: %s\n", s.c_str());
                    }
                    const int32_t rc = reg.enqueue(std::move(tx)) ? 0 : -EPIPE;
                    if (!send_all(cfd, &rc, sizeof(rc))) break;
                } else if (op == BrokerOp::SendReply) {
                    Tx64 tx{};
                    tx.target = hdr.target;
                    tx.cookie = hdr.cookie;
                    tx.code = hdr.code;
                    tx.flags = hdr.flags;
                    tx.sender_pid = hdr.pid;
                    tx.sender_tid = hdr.tid;
                    tx.sender_euid = hdr.euid;
                    if (hdr.data_len > 16u * 1024u * 1024u || hdr.offsets_len > 1024u * 1024u) break;
                    tx.data.resize(hdr.data_len);
                    if (hdr.data_len > 0 && !recv_all(cfd, tx.data.data(), hdr.data_len)) break;
                    const size_t off_n = hdr.offsets_len / 8u;
                    tx.offsets.resize(off_n);
                    if (hdr.offsets_len > 0 && !recv_all(cfd, tx.offsets.data(), off_n * 8u)) break;
                    if (hdr.fd_count > 0 && !recv_fds(cfd, hdr.fd_count, tx.fds)) break;
                    if (debug_log && tx.data.size() == 24 && tx.offsets.size() == 1) {
                        FlatBinderObject64 o{};
                        std::memcpy(&o, tx.data.data(), sizeof(o));
                        std::fprintf(stderr, "[binder64]   reply-obj: type=0x%x flags=0x%x binder=0x%llx cookie=0x%llx off=%llu\n",
                                     o.type, o.flags, (unsigned long long)o.binder, (unsigned long long)o.cookie,
                                     (unsigned long long)tx.offsets[0]);
                    }
                    reg.enqueue_reply(hdr.reply_pid, hdr.reply_tid, hdr.pid, std::move(tx));
                    const int32_t rc = 0;
                    if (!send_all(cfd, &rc, sizeof(rc))) break;
                } else if (op == BrokerOp::RecvTransaction || op == BrokerOp::RecvReply) {
                    Tx64 tx{};
                    BrokerHeader64 resp{};
                    const uint32_t wait_ms = hdr.flags ? hdr.flags : 100u;
                    if (op == BrokerOp::RecvTransaction) {
                        if (reg.recv_tx(hdr.pid, wait_ms, tx)) {
                            resp.op = tx.is_dead_binder ? 0xFFFFFFFEu : static_cast<uint32_t>(op);
                            if (tx.is_dead_binder) resp.cookie = tx.cookie;
                        }
                    } else {
                        const int st = reg.recv_reply(hdr.pid, hdr.tid, wait_ms, tx);
                        if (st == 1) resp.op = static_cast<uint32_t>(op);
                        else if (st == -1) resp.op = 0xFFFFFFFFu;
                    }
                    if (resp.op == static_cast<uint32_t>(op)) {
                        resp.target = tx.target;
                        resp.cookie = tx.cookie;
                        resp.code = tx.code;
                        resp.flags = tx.flags;
                        resp.pid = tx.sender_pid;
                        resp.tid = tx.sender_tid;
                        resp.euid = tx.sender_euid;
                        resp.data_len = static_cast<uint32_t>(tx.data.size());
                        resp.offsets_len = static_cast<uint32_t>(tx.offsets.size() * 8u);
                        resp.fd_count = static_cast<uint32_t>(tx.fds.size());
                        if (!send_all(cfd, &resp, sizeof(resp))) break;
                        if (!tx.data.empty() && !send_all(cfd, tx.data.data(), tx.data.size())) break;
                        if (!tx.offsets.empty() && !send_all(cfd, tx.offsets.data(), tx.offsets.size() * 8u)) break;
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
            if (owner_pid > 0) reg.unregister_conn(owner_pid);
            close(cfd);
        }).detach();
    }
    close(srv);
    unlink(sock_path);
    return 0;
}

}  // namespace banyan::binder64

#endif  // BANYAN_BINDER64_H
