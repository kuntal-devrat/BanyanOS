#ifndef BANYAN_NET_H
#define BANYAN_NET_H

#include <arpa/inet.h>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <netdb.h>
#include <sstream>
#include <string>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>
#include <vector>

namespace banyan::net {

// AOSP KitKat (android-4.4.2_r1) bionic dnsproxyd wire format verified against libc.so:
//   getaddrinfo:  "222\0" + repeat{ BE32(32) + GuestAddrInfo32(LE) + BE32(addrlen) + sockaddr + BE32(clen) + canon } + BE32(0)
//   gethostbyname: "222\0" + BE32(namelen) + name + BE32(0) + BE32(af) + BE32(hlen) + repeat{ BE32(hlen) + ip } + BE32(0)
//   error:         "401\0" + BE32(rv)
struct GuestAddrInfo32 {
    int32_t ai_flags;
    int32_t ai_family;
    int32_t ai_socktype;
    int32_t ai_protocol;
    uint32_t ai_addrlen;
    uint32_t ai_canonname;
    uint32_t ai_addr;
    uint32_t ai_next;
};
static_assert(sizeof(GuestAddrInfo32) == 32, "ARM32 bionic addrinfo must be 32 bytes");

struct GuestAddrInfo64 {
    int32_t ai_flags;
    int32_t ai_family;
    int32_t ai_socktype;
    int32_t ai_protocol;
    uint32_t ai_addrlen;
    uint32_t _pad;
    uint64_t ai_canonname;
    uint64_t ai_addr;
    uint64_t ai_next;
};
static_assert(sizeof(GuestAddrInfo64) == 48, "ARM64 bionic addrinfo must be 48 bytes");

inline void send_u32_be(int fd, uint32_t v) {
    const uint32_t be = htonl(v);
    send(fd, &be, 4, MSG_NOSIGNAL);
}

inline void send_dns_fail(int fd, int rv) {
    const char code[4] = {'4', '0', '1', '\0'};
    send(fd, code, 4, MSG_NOSIGNAL);
    send_u32_be(fd, static_cast<uint32_t>(rv));
}

inline void handle_dnsproxyd_conn_impl(int sfd, bool is_64bit) {
    std::string req;
    char buf[1024];
    for (;;) {
        const ssize_t n = recv(sfd, buf, sizeof(buf), 0);
        if (n <= 0) break;
        req.append(buf, static_cast<size_t>(n));
        if (req.find('\0') != std::string::npos) break;
    }
    const size_t z = req.find('\0');
    if (z != std::string::npos) req.resize(z);
    if (req.empty()) {
        close(sfd);
        return;
    }

    std::istringstream iss(req);
    std::vector<std::string> tok;
    std::string t;
    while (iss >> t) tok.push_back(t);

    if (tok.size() >= 2 && tok[0] == "getaddrinfo") {
        // KitKat format: getaddrinfo <host> <service> <flags> <family> <socktype> <protocol> <iface>
        const std::string host = (tok[1] == "^") ? "" : tok[1];
        const std::string serv = (tok.size() > 2 && tok[2] != "^") ? tok[2] : "";
        struct addrinfo hints{};
        // KitKat libc sends -1 -1 -1 -1 when hints == NULL; ignore negative fields.
        if (tok.size() > 3) { const int v = std::atoi(tok[3].c_str()); if (v >= 0) hints.ai_flags = v; }
        if (tok.size() > 4) { const int v = std::atoi(tok[4].c_str()); if (v >= 0) hints.ai_family = v; }
        if (tok.size() > 5) { const int v = std::atoi(tok[5].c_str()); if (v >= 0) hints.ai_socktype = v; }
        if (tok.size() > 6) { const int v = std::atoi(tok[6].c_str()); if (v >= 0) hints.ai_protocol = v; }
        // Guard against unsupported bionic-only ai_flags on glibc/host.
        hints.ai_flags &= (AI_PASSIVE | AI_CANONNAME | AI_NUMERICHOST | AI_NUMERICSERV | AI_ADDRCONFIG);

        struct addrinfo* res = nullptr;
        const int rc = getaddrinfo(host.empty() ? nullptr : host.c_str(),
                                   serv.empty() ? nullptr : serv.c_str(),
                                   &hints, &res);
        if (getenv("BANYAN_DEBUG_DNS")) {
            static int s_dns_log = 0;
            if (s_dns_log++ < 24) {
                fprintf(stderr, "[dns%d] q='%s' host='%s' serv='%s' fam=%d st=%d proto=%d rc=%d\n",
                        is_64bit ? 64 : 32, req.c_str(), host.c_str(), serv.c_str(),
                        hints.ai_family, hints.ai_socktype, hints.ai_protocol, rc);
                fflush(stderr);
            }
        }
        if (rc == 0 && res) {
            const char ok[4] = {'2', '2', '2', '\0'};
            send(sfd, ok, 4, MSG_NOSIGNAL);
            for (struct addrinfo* ai = res; ai != nullptr; ai = ai->ai_next) {
                if (!ai->ai_addr || ai->ai_addrlen == 0 || ai->ai_addrlen > 128) continue;
                if (is_64bit) {
                    GuestAddrInfo64 gai{};
                    gai.ai_flags = ai->ai_flags;
                    gai.ai_family = ai->ai_family;
                    gai.ai_socktype = ai->ai_socktype;
                    gai.ai_protocol = ai->ai_protocol;
                    gai.ai_addrlen = static_cast<uint32_t>(ai->ai_addrlen);
                    send_u32_be(sfd, static_cast<uint32_t>(sizeof(gai)));
                    send(sfd, &gai, sizeof(gai), MSG_NOSIGNAL);
                } else {
                    GuestAddrInfo32 gai{};
                    gai.ai_flags = ai->ai_flags;
                    gai.ai_family = ai->ai_family;
                    gai.ai_socktype = ai->ai_socktype;
                    gai.ai_protocol = ai->ai_protocol;
                    gai.ai_addrlen = static_cast<uint32_t>(ai->ai_addrlen);
                    send_u32_be(sfd, static_cast<uint32_t>(sizeof(gai)));
                    send(sfd, &gai, sizeof(gai), MSG_NOSIGNAL);
                }
                send_u32_be(sfd, static_cast<uint32_t>(ai->ai_addrlen));
                send(sfd, ai->ai_addr, ai->ai_addrlen, MSG_NOSIGNAL);
                const uint32_t clen = ai->ai_canonname ? static_cast<uint32_t>(std::strlen(ai->ai_canonname) + 1) : 0u;
                send_u32_be(sfd, clen);
                if (clen > 0) send(sfd, ai->ai_canonname, clen, MSG_NOSIGNAL);
            }
            send_u32_be(sfd, 0u);  // end-of-list sentinel
            freeaddrinfo(res);
        } else {
            send_dns_fail(sfd, rc != 0 ? rc : EAI_FAIL);
        }
        close(sfd);
        return;
    }

    if (tok.size() >= 2 && tok[0] == "gethostbyname") {
        // KitKat format: gethostbyname <iface> <name> <af>
        const std::string host = (tok.size() >= 3) ? tok[2] : tok[1];
        int af = (tok.size() >= 4) ? std::atoi(tok[3].c_str()) : AF_INET;
        if (af != AF_INET && af != AF_INET6) af = AF_INET;

        struct addrinfo hints{};
        hints.ai_family = af;
        hints.ai_socktype = SOCK_STREAM;
        struct addrinfo* res = nullptr;
        const int rc = getaddrinfo(host.c_str(), nullptr, &hints, &res);
        if (rc == 0 && res) {
            const uint32_t hlen = (af == AF_INET6) ? 16u : 4u;
            std::vector<std::vector<uint8_t>> addrs;
            for (struct addrinfo* ai = res; ai != nullptr && addrs.size() < 16; ai = ai->ai_next) {
                if (ai->ai_family != af || !ai->ai_addr) continue;
                const uint8_t* raw = (af == AF_INET6)
                    ? reinterpret_cast<const uint8_t*>(&reinterpret_cast<const struct sockaddr_in6*>(ai->ai_addr)->sin6_addr)
                    : reinterpret_cast<const uint8_t*>(&reinterpret_cast<const struct sockaddr_in*>(ai->ai_addr)->sin_addr);
                std::vector<uint8_t> ip(raw, raw + hlen);
                bool dup = false;
                for (const auto& prev : addrs) if (prev == ip) { dup = true; break; }
                if (!dup) addrs.push_back(std::move(ip));
            }
            freeaddrinfo(res);
            if (!addrs.empty()) {
                const char ok[4] = {'2', '2', '2', '\0'};
                send(sfd, ok, 4, MSG_NOSIGNAL);
                const uint32_t nlen = static_cast<uint32_t>(host.size() + 1);
                send_u32_be(sfd, nlen);
                send(sfd, host.c_str(), nlen, MSG_NOSIGNAL);
                send_u32_be(sfd, 0u);  // end of h_aliases
                send_u32_be(sfd, static_cast<uint32_t>(af));
                send_u32_be(sfd, hlen);
                for (const auto& ip : addrs) {
                    send_u32_be(sfd, hlen);
                    send(sfd, ip.data(), hlen, MSG_NOSIGNAL);
                }
                send_u32_be(sfd, 0u);  // end of h_addr_list
                close(sfd);
                return;
            }
        }
        send_dns_fail(sfd, rc != 0 ? rc : 1);
        close(sfd);
        return;
    }

    // Fallback reply for gethostbyaddr/other resolver queries.
    send_dns_fail(sfd, 1);
    close(sfd);
}

inline void handle_dnsproxyd_conn(int sfd) {
    handle_dnsproxyd_conn_impl(sfd, false);
}

inline void handle_dnsproxyd_conn64(int sfd) {
    handle_dnsproxyd_conn_impl(sfd, true);
}

inline void handle_native_daemon_conn(int sfd, bool is_vold, bool is_mdns) {
    std::string acc;
    char buf[1024];
    for (;;) {
        const ssize_t n = recv(sfd, buf, sizeof(buf), 0);
        if (n <= 0) break;
        acc.append(buf, static_cast<size_t>(n));
        size_t zpos = 0;
        while ((zpos = acc.find('\0')) != std::string::npos) {
            std::string cmd = acc.substr(0, zpos);
            acc.erase(0, zpos + 1);
            std::string seq = "0";
            const size_t sp = cmd.find(' ');
            if (sp != std::string::npos && sp > 0) seq = cmd.substr(0, sp);
            std::string reply;
            if (is_vold && cmd.find("volume list") != std::string::npos) {
                reply = "110 " + seq + " sdcard /storage/sdcard 4";
                send(sfd, reply.c_str(), reply.size() + 1, MSG_NOSIGNAL);
                reply = "200 " + seq + " Volumes listed.";
            } else if (!is_vold && !is_mdns && cmd.find("interface list") != std::string::npos) {
                reply = "110 " + seq + " lo";
                send(sfd, reply.c_str(), reply.size() + 1, MSG_NOSIGNAL);
                reply = "110 " + seq + " wlan0";
                send(sfd, reply.c_str(), reply.size() + 1, MSG_NOSIGNAL);
                reply = "200 " + seq + " Interface list completed";
            } else if (!is_vold && !is_mdns && cmd.find("interface getcfg") != std::string::npos) {
                reply = "213 " + seq + " 02:00:00:00:00:01 10.0.2.15 24 up broadcast running multicast";
            } else if (!is_vold && !is_mdns && cmd.find("resolver") != std::string::npos) {
                reply = "200 " + seq + " Resolver command succeeded";
            } else {
                reply = "200 " + seq + " Command succeeded";
            }
            send(sfd, reply.c_str(), reply.size() + 1, MSG_NOSIGNAL);
        }
    }
    close(sfd);
}

// Handles virtual Unix domain sockets required by rootless Android 4/5/6/7+ guests.
// Returns true if upath was virtualized and a socketpair was dup2()'d onto cfd.
inline bool try_connect_virtual_socket(int cfd, const std::string& upath) {
    if (upath == "/dev/socket/dnsproxyd") {
        int sv[2]{-1, -1};
        if (socketpair(AF_UNIX, SOCK_STREAM, 0, sv) == 0) {
            dup2(sv[0], cfd);
            close(sv[0]);
            const int sfd = sv[1];
            std::thread([sfd]() { handle_dnsproxyd_conn(sfd); }).detach();
            return true;
        }
    }
    if (upath == "/dev/socket/netd" || upath == "/dev/socket/vold" ||
        upath == "/dev/socket/mdns" || upath == "/dev/socket/mdnsd") {
        int sv[2]{-1, -1};
        if (socketpair(AF_UNIX, SOCK_STREAM, 0, sv) == 0) {
            dup2(sv[0], cfd);
            close(sv[0]);
            const int sfd = sv[1];
            const bool is_vold = (upath == "/dev/socket/vold");
            const bool is_mdns = (upath == "/dev/socket/mdns" || upath == "/dev/socket/mdnsd");
            std::thread([sfd, is_vold, is_mdns]() { handle_native_daemon_conn(sfd, is_vold, is_mdns); }).detach();
            return true;
        }
    }
    if (upath == "/dev/socket/property_service") {
        int sv[2]{-1, -1};
        if (socketpair(AF_UNIX, SOCK_STREAM, 0, sv) == 0) {
            dup2(sv[0], cfd);
            close(sv[0]);
            const int sfd = sv[1];
            std::thread([sfd]() {
                uint8_t msg[256];
                const ssize_t n = recv(sfd, msg, sizeof(msg), 0);
                (void)n;
                close(sfd);
            }).detach();
            return true;
        }
    }
    return false;
}

}  // namespace banyan::net

#endif  // BANYAN_NET_H
