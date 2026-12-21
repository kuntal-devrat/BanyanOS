#pragma once

// A report of what this phone's kernel and tools allow: namespaces, loop devices, binderfs, ashmem, cgroups, helpers.

#include <string>

namespace vine::diagnostics {

// Yes or no answers plus the errno of the attempts that failed.
struct HostCapabilities {
    int uid = -1;
    bool unshare_ok = false;
    bool mount_ok = false;
    int unshare_errno = 0;
    int mount_errno = 0;
    bool loop_control = false;
    bool loop_supported = false;
    bool binderfs = false;
    bool ashmem = false;
    bool cgroup_v1 = false;
    bool cgroup_v2 = false;
    bool freezer = false;
    bool mke2fs = false;
    bool resize2fs = false;
    bool ip_tool = false;
    bool iptables = false;
    bool aarch32 = false;
    std::string selinux;
    std::string kernel;
};

// Reads kernel and device facts, and runs the namespace attempts for real in a child process.
HostCapabilities probe_host();

// One "key=value" line per capability.
std::string capabilities_to_text(const HostCapabilities& c);

}
