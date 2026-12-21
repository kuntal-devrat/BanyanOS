#ifndef BANYAN_FD_TABLE_H
#define BANYAN_FD_TABLE_H

#include <cstddef>
#include <cstdint>
#include <mutex>
#include <unordered_map>

namespace banyan {

enum class FdKind : uint8_t {
    Regular = 0,
    Binder = 1,
    Framebuffer = 2,
    Ashmem = 3,
    InputEvent0 = 4,
    NetlinkStub = 5,
    SystemAppDir = 6,
};

// Single source of truth for virtualized guest FD metadata.
// Prevents stale/leaked classifications across close(), dup(), dup2(), dup3(), and fcntl(F_DUPFD).
// Lock rank: 4 (strictly after proc_id_mu -> state_mu -> mem.alloc_mu).
class FdTable {
public:
    struct Entry {
        FdKind kind = FdKind::Regular;
        size_t ashmem_size = 0;
    };

    void set_kind(int fd, FdKind kind, size_t ashmem_size = 0) {
        if (fd < 0) return;
        std::lock_guard<std::mutex> lk(mu_);
        entries_[fd] = Entry{kind, ashmem_size};
    }

    FdKind kind_of(int fd) const {
        if (fd < 0) return FdKind::Regular;
        std::lock_guard<std::mutex> lk(mu_);
        auto it = entries_.find(fd);
        return (it == entries_.end()) ? FdKind::Regular : it->second.kind;
    }

    bool is(int fd, FdKind kind) const {
        return kind_of(fd) == kind;
    }

    size_t ashmem_size(int fd) const {
        if (fd < 0) return 0;
        std::lock_guard<std::mutex> lk(mu_);
        auto it = entries_.find(fd);
        return (it != entries_.end() && it->second.kind == FdKind::Ashmem) ? it->second.ashmem_size : 0;
    }

    void dup_entry(int old_fd, int new_fd) {
        if (new_fd < 0 || old_fd == new_fd) return;
        std::lock_guard<std::mutex> lk(mu_);
        auto it = entries_.find(old_fd);
        if (it != entries_.end()) {
            entries_[new_fd] = it->second;
        } else {
            entries_.erase(new_fd);
        }
    }

    void erase(int fd) {
        if (fd < 0) return;
        std::lock_guard<std::mutex> lk(mu_);
        entries_.erase(fd);
    }

    void clear() {
        std::lock_guard<std::mutex> lk(mu_);
        entries_.clear();
    }

    // Exposed strictly for BanyanA32Env::safe_fork() global lock ordering.
    std::mutex& mutex() { return mu_; }

private:
    mutable std::mutex mu_;
    std::unordered_map<int, Entry> entries_;
};

}  // namespace banyan

#endif  // BANYAN_FD_TABLE_H
