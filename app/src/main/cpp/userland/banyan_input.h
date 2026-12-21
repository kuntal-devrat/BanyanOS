#ifndef BANYAN_INPUT_H
#define BANYAN_INPUT_H

#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <fcntl.h>
#include <string>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

namespace banyan::input {

// Linux input event types and codes.
constexpr uint16_t kEvSyn = 0x00;
constexpr uint16_t kEvKey = 0x01;
constexpr uint16_t kEvAbs = 0x03;

constexpr uint16_t kSynReport = 0;
constexpr uint16_t kBtnTouch = 0x14a;

constexpr uint16_t kKeyPower = 116;
constexpr uint16_t kKeyVolumeDown = 114;
constexpr uint16_t kKeyVolumeUp = 115;
constexpr uint16_t kKeyBack = 158;
constexpr uint16_t kKeyHome = 172;
constexpr uint16_t kKeyAppSelect = 580;

constexpr uint16_t kAbsMtSlot = 0x2f;
constexpr uint16_t kAbsMtTouchMajor = 0x30;
constexpr uint16_t kAbsMtPositionX = 0x35;
constexpr uint16_t kAbsMtPositionY = 0x36;
constexpr uint16_t kAbsMtTrackingId = 0x39;
constexpr uint16_t kAbsMtPressure = 0x3a;

constexpr uint32_t kInputPropDirect = 0x01;

// Exact Linux ARM32 / ARM64 evdev ioctl encoding helpers.
constexpr uint32_t ioc(uint32_t dir, uint32_t type, uint32_t nr, uint32_t size) {
    return (dir << 30) | (size << 16) | (type << 8) | nr;
}
constexpr uint32_t kEviocGVersion = ioc(2, 'E', 0x01, 4);
constexpr uint32_t kEviocGId = ioc(2, 'E', 0x02, 8);
constexpr uint32_t kIocTypeE = 'E';

struct InputEvent32 {
    int32_t tv_sec;
    int32_t tv_usec;
    uint16_t type;
    uint16_t code;
    int32_t value;
};
static_assert(sizeof(InputEvent32) == 16, "ARM32 struct input_event must be 16 bytes");

struct InputEvent64 {
    int64_t tv_sec;
    int64_t tv_usec;
    uint16_t type;
    uint16_t code;
    int32_t value;
};
static_assert(sizeof(InputEvent64) == 24, "ARM64 struct input_event must be 24 bytes");

// Wire message sent from Kotlin/host over \0banyan_input_<sid> (16 bytes, host-endian).
struct HostInputMsg {
    uint32_t kind;     // 1 = touch event, 2 = key event
    int32_t slot;      // MT slot [0..9] or keycode (Linux KEY_*)
    int32_t x;         // pixel X (touch) or pressed 1/0 (key)
    int32_t y;         // pixel Y (touch) or tracking_id (-1 on up)
};
static_assert(sizeof(HostInputMsg) == 16, "HostInputMsg must be 16 bytes");

inline bool is_input_event0_path(const std::string& guest_path) {
    return guest_path == "/dev/input/event0";
}

inline bool is_input_dir_path(const std::string& guest_path) {
    return guest_path == "/dev/input" || guest_path == "/dev/input/";
}

inline void set_bit(uint8_t* bits, size_t max_bytes, uint32_t bit) {
    const size_t byte = bit / 8u;
    if (byte < max_bytes) bits[byte] |= static_cast<uint8_t>(1u << (bit % 8u));
}

// Handles all evdev ioctls for our virtual 10-point multi-touch direct touchscreen.
// Returns true if cmd was handled, writing the syscall return value into *out_rc.
inline bool handle_evdev_ioctl(uint32_t cmd, uint8_t* out_buf, uint32_t max_len,
                               uint32_t width, uint32_t height, long* out_rc,
                               uint32_t* out_write_len) {
    if (!out_buf || !out_rc || !out_write_len) return false;
    *out_write_len = 0;

    if (cmd == kEviocGVersion) {
        const uint32_t ver = 0x00010001u;
        std::memcpy(out_buf, &ver, 4);
        *out_write_len = 4;
        *out_rc = 0;
        return true;
    }
    if (cmd == kEviocGId) {
        const uint16_t id[4] = {0x0003 /* BUS_USB */, 0x18d1 /* Google */, 0x4ee7, 0x0100};
        std::memcpy(out_buf, id, sizeof(id));
        *out_write_len = sizeof(id);
        *out_rc = 0;
        return true;
    }

    const uint32_t type = (cmd >> 8) & 0xffu;
    const uint32_t nr = cmd & 0xffu;
    const uint32_t sz = (cmd >> 16) & 0x3fffu;
    if (type != kIocTypeE) return false;

    const uint32_t len = (sz < max_len) ? sz : max_len;
    std::memset(out_buf, 0, len);

    // EVIOCGNAME (0x06), EVIOCGPHYS (0x07), EVIOCGUNIQ (0x08)
    if (nr == 0x06 || nr == 0x07 || nr == 0x08) {
        const char* s = (nr == 0x06) ? "banyan-touch" : (nr == 0x07 ? "banyan/input0" : "banyan-0");
        const size_t slen = std::strlen(s) + 1;
        const size_t copy_n = (slen < len) ? slen : len;
        std::memcpy(out_buf, s, copy_n);
        *out_write_len = static_cast<uint32_t>(copy_n);
        *out_rc = static_cast<long>(copy_n);
        return true;
    }
    // EVIOCGPROP (0x09)
    if (nr == 0x09) {
        set_bit(out_buf, len, kInputPropDirect);
        *out_write_len = len;
        *out_rc = static_cast<long>(len);
        return true;
    }
    // EVIOCGBIT(ev, len): nr = 0x20 + ev
    if (nr >= 0x20 && nr <= 0x3f) {
        const uint32_t ev = nr - 0x20;
        if (ev == 0) {
            set_bit(out_buf, len, kEvSyn);
            set_bit(out_buf, len, kEvKey);
            set_bit(out_buf, len, kEvAbs);
        } else if (ev == kEvKey) {
            set_bit(out_buf, len, kBtnTouch);
            set_bit(out_buf, len, kKeyBack);
            set_bit(out_buf, len, kKeyHome);
            set_bit(out_buf, len, kKeyAppSelect);
            set_bit(out_buf, len, kKeyPower);
            set_bit(out_buf, len, kKeyVolumeUp);
            set_bit(out_buf, len, kKeyVolumeDown);
        } else if (ev == kEvAbs) {
            set_bit(out_buf, len, kAbsMtSlot);
            set_bit(out_buf, len, kAbsMtTouchMajor);
            set_bit(out_buf, len, kAbsMtPositionX);
            set_bit(out_buf, len, kAbsMtPositionY);
            set_bit(out_buf, len, kAbsMtTrackingId);
            set_bit(out_buf, len, kAbsMtPressure);
        }
        *out_write_len = len;
        *out_rc = static_cast<long>(len);
        return true;
    }
    // EVIOCGABS(abs): nr = 0x40 + abs (struct input_absinfo = 24 bytes: value, min, max, fuzz, flat, resolution)
    if (nr >= 0x40 && nr <= 0x7f && len >= 24) {
        const uint32_t abs = nr - 0x40;
        int32_t info[6] = {0, 0, 0, 0, 0, 0};
        if (abs == kAbsMtSlot) {
            info[2] = 9;
        } else if (abs == kAbsMtTrackingId) {
            info[2] = 65535;
        } else if (abs == kAbsMtPositionX) {
            info[2] = static_cast<int32_t>(width > 0 ? width - 1 : 1079);
        } else if (abs == kAbsMtPositionY) {
            info[2] = static_cast<int32_t>(height > 0 ? height - 1 : 1919);
        } else if (abs == kAbsMtTouchMajor) {
            info[2] = 255;
        } else if (abs == kAbsMtPressure) {
            info[2] = 255;
        }
        std::memcpy(out_buf, info, sizeof(info));
        *out_write_len = 24;
        *out_rc = 0;
        return true;
    }
    // EVIOCGMTSLOTS / EVIOCGRAB / EVIOCSCLOCKID: succeed cleanly.
    *out_write_len = 0;
    *out_rc = 0;
    return true;
}

// Binds an abstract Unix SOCK_DGRAM socket (\0<name>) for zero-copy touch/key injection.
inline int bind_abstract_dgram(const std::string& name) {
    const int fd = socket(AF_UNIX, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (fd < 0) return -1;
    struct sockaddr_un au{};
    au.sun_family = AF_UNIX;
    au.sun_path[0] = '\0';
    const size_t n = (name.size() < sizeof(au.sun_path) - 2) ? name.size() : (sizeof(au.sun_path) - 2);
    std::memcpy(au.sun_path + 1, name.data(), n);
    const socklen_t len = static_cast<socklen_t>(offsetof(struct sockaddr_un, sun_path) + 1 + n);
    if (bind(fd, reinterpret_cast<struct sockaddr*>(&au), len) == 0) {
        return fd;
    }
    close(fd);
    return -1;
}

inline bool send_host_msg(const std::string& sock_name, const HostInputMsg& msg) {
    // Cache a persistent non-blocking AF_UNIX DGRAM socket so 120Hz touch drags never open/close sockets per event.
    static thread_local int s_fd = -1;
    if (s_fd < 0) {
        s_fd = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
        if (s_fd < 0) return false;
    }
    struct sockaddr_un au{};
    au.sun_family = AF_UNIX;
    au.sun_path[0] = '\0';
    const size_t n = (sock_name.size() < sizeof(au.sun_path) - 2) ? sock_name.size() : (sizeof(au.sun_path) - 2);
    std::memcpy(au.sun_path + 1, sock_name.data(), n);
    const socklen_t len = static_cast<socklen_t>(offsetof(struct sockaddr_un, sun_path) + 1 + n);
    const ssize_t sent = sendto(s_fd, &msg, sizeof(msg), MSG_DONTWAIT | MSG_NOSIGNAL,
                                reinterpret_cast<struct sockaddr*>(&au), len);
    return sent == static_cast<ssize_t>(sizeof(msg));
}

template <typename EvT>
inline size_t translate_msg_to_evdev(const HostInputMsg& msg, EvT* out, size_t max_events) {
    // Android EventHub expects CLOCK_MONOTONIC timestamps (matches EVIOCSCLOCKID default).
    struct timespec ts{};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    const auto ev_sec = ts.tv_sec;
    const auto ev_usec = ts.tv_nsec / 1000L;
    size_t n = 0;
    auto push = [&](uint16_t type, uint16_t code, int32_t value) {
        if (n >= max_events) return;
        out[n].tv_sec = static_cast<decltype(out[n].tv_sec)>(ev_sec);
        out[n].tv_usec = static_cast<decltype(out[n].tv_usec)>(ev_usec);
        out[n].type = type;
        out[n].code = code;
        out[n].value = value;
        ++n;
    };
    if (msg.kind == 1) {
        // Multi-touch Protocol B frame.
        push(kEvAbs, kAbsMtSlot, msg.slot);
        if (msg.y >= 0) {
            push(kEvAbs, kAbsMtTrackingId, msg.slot + 1);
            push(kEvAbs, kAbsMtPositionX, msg.x);
            push(kEvAbs, kAbsMtPositionY, msg.y);
            push(kEvAbs, kAbsMtTouchMajor, 8);
            push(kEvAbs, kAbsMtPressure, 64);
            push(kEvKey, kBtnTouch, 1);
        } else {
            push(kEvAbs, kAbsMtTrackingId, -1);
            push(kEvKey, kBtnTouch, 0);
        }
        push(kEvSyn, kSynReport, 0);
    } else if (msg.kind == 2) {
        push(kEvKey, static_cast<uint16_t>(msg.slot), msg.x ? 1 : 0);
        push(kEvSyn, kSynReport, 0);
    }
    return n;
}

}  // namespace banyan::input

#endif  // BANYAN_INPUT_H
