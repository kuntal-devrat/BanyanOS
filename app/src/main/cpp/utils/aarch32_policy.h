#pragma once

namespace vine {

enum class Tri { Unknown, No, Yes };

struct Aarch32Evidence {
    bool abilist32_set = false;
    bool abilist_has_armeabi = false;
    Tri sysfs_list = Tri::Unknown;
    int el0_field = -1;
    bool compat_knobs = false;
    bool cpuinfo_flag = false;
};

enum class Aarch32Source { Property, Sysfs, IdRegister, CompatKnobs, CpuInfo, None };

struct Aarch32Verdict {
    bool supported = false;
    Aarch32Source source = Aarch32Source::None;
};

// The vendor ABI list wins, then the kernel AArch32 CPU list and ID_AA64PFR0_EL1, and only then the /proc/sys/abi knobs.
inline Aarch32Verdict decide_aarch32(const Aarch32Evidence& e) {
    if (e.abilist32_set || e.abilist_has_armeabi) return {true, Aarch32Source::Property};
    if (e.sysfs_list != Tri::Unknown) return {e.sysfs_list == Tri::Yes, Aarch32Source::Sysfs};
    if (e.el0_field == 1) return {false, Aarch32Source::IdRegister};
    if (e.el0_field == 2) return {true, Aarch32Source::IdRegister};
    if (e.compat_knobs) return {true, Aarch32Source::CompatKnobs};
    if (e.cpuinfo_flag) return {true, Aarch32Source::CpuInfo};
    return {false, Aarch32Source::None};
}

}  // namespace vine
