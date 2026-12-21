
#pragma once

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

namespace vinefb {

constexpr uint32_t kMagic = 0x31424656;
constexpr uint32_t kVersion = 1;
constexpr uint32_t kHeaderSize = 4096;

enum Format : uint32_t { RGBA_8888 = 0, BGRA_8888 = 1, RGB_565 = 2, RGBX_8888 = 3 };

struct Header {
    uint32_t magic, version, width, height, stride, format, data_offset, capacity;
    uint32_t frame_seq, frame_count;
    uint32_t reserved[6];
};
static_assert(sizeof(Header) == 64, "Header is part of the guest ABI");

class Writer {
public:
    Writer() = default;
    ~Writer() { close(); }
    Writer(const Writer&) = delete;
    Writer& operator=(const Writer&) = delete;

    bool open(const char* path = "/vine/vinefb") {
        const int fd = ::open(path, O_RDWR | O_CLOEXEC);
        if (fd < 0) return false;
        struct stat st {};
        if (fstat(fd, &st) != 0 || st.st_size < (off_t)kHeaderSize) {
            ::close(fd);
            return false;
        }
        void* p = mmap(nullptr, (size_t)st.st_size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
        ::close(fd);
        if (p == MAP_FAILED) return false;
        base_ = static_cast<uint8_t*>(p);
        size_ = (size_t)st.st_size;
        const Header* h = header();
        const bool ok = h->magic == kMagic && h->version == kVersion && h->data_offset == kHeaderSize && h->stride >= h->width * bpp(h->format) &&
                        (uint64_t)h->stride * h->height <= h->capacity && (uint64_t)kHeaderSize + h->capacity <= size_;
        if (!ok) close();
        return ok;
    }

    // Makes the file and replaces any old one by rename, so a reader that has the old one mapped never touches a truncated page.
    bool create(uint32_t width, uint32_t height, Format format, const char* path = "/vine/vinefb") {
        close();
        if (width == 0 || height == 0 || width > 16384 || height > 16384) return false;
        char tmp[256];
        if (snprintf(tmp, sizeof tmp, "%s.tmp", path) >= (int)sizeof tmp) return false;
        const int fd = ::open(tmp, O_RDWR | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
        if (fd < 0) return false;
        Header h{};
        h.magic = kMagic;
        h.version = kVersion;
        h.width = width;
        h.height = height;
        h.stride = width * bpp(format);
        h.format = format;
        h.data_offset = kHeaderSize;
        h.capacity = h.stride * height;
        const bool ok = ftruncate(fd, (off_t)(kHeaderSize + h.capacity)) == 0 && pwrite(fd, &h, sizeof h, 0) == (ssize_t)sizeof h;
        ::close(fd);
        if (!ok || rename(tmp, path) != 0) {
            unlink(tmp);
            return false;
        }
        return open(path);
    }

    void close() {
        if (base_) munmap(base_, size_);
        base_ = nullptr;
        size_ = 0;
    }

    bool is_open() const { return base_ != nullptr; }
    const Header* header() const { return reinterpret_cast<const Header*>(base_); }
    uint32_t width() const { return header()->width; }
    uint32_t height() const { return header()->height; }
    uint32_t format() const { return header()->format; }

    bool present(const void* pixels, uint32_t src_stride) {
        if (!base_ || !pixels) return false;
        Header* h = hdr();
        const uint32_t row = h->width * bpp(h->format);
        if (src_stride < row) return false;
        const uint32_t base_seq = h->frame_seq & ~1u;
        __atomic_store_n(&h->frame_seq, base_seq + 1, __ATOMIC_RELAXED);
        __atomic_thread_fence(__ATOMIC_RELEASE);
        uint8_t* dst = base_ + h->data_offset;
        const uint8_t* src = static_cast<const uint8_t*>(pixels);
        if (src_stride == h->stride) {
            memcpy(dst, src, (size_t)h->stride * h->height);
        } else {
            for (uint32_t y = 0; y < h->height; ++y) memcpy(dst + (size_t)y * h->stride, src + (size_t)y * src_stride, row);
        }
        h->frame_count = h->frame_count + 1;
        __atomic_store_n(&h->frame_seq, base_seq + 2, __ATOMIC_RELEASE);
        return true;
    }

private:
    static uint32_t bpp(uint32_t format) { return format == RGB_565 ? 2u : 4u; }
    Header* hdr() { return reinterpret_cast<Header*>(base_); }

    uint8_t* base_ = nullptr;
    size_t size_ = 0;
};

}
