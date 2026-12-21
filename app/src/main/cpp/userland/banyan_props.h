#ifndef BANYAN_PROPS_H
#define BANYAN_PROPS_H

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sys/stat.h>
#include <string>
#include <unordered_map>
#include <vector>

namespace banyan::props {

// Android 4.4.2 (KitKat, API 19) bionic prop_area constants.
constexpr uint32_t kPropAreaMagic = 0x504f5250u;    // "PROP"
constexpr uint32_t kPropAreaVersion = 0xfc6ed0abu;  // KitKat libc.so PROP_AREA_VERSION
constexpr size_t kPropAreaSize = 128u * 1024u;
constexpr size_t kPropAreaHeaderSize = 128u;
constexpr size_t kPropValueMax = 92u;
constexpr size_t kPropBtHeaderSize = 20u;
constexpr size_t kPropInfoHeaderSize = 96u;

inline size_t align4(size_t n) { return (n + 3u) & ~size_t{3u}; }

inline uint32_t read_u32(const uint8_t* p) {
    uint32_t v = 0;
    std::memcpy(&v, p, 4);
    return v;
}

inline void write_u32(uint8_t* p, uint32_t v) { std::memcpy(p, &v, 4); }

inline int cmp_prop_name(const char* a, uint32_t alen, const char* b, uint32_t blen) {
    if (alen < blen) return -1;
    if (alen > blen) return 1;
    return std::memcmp(a, b, alen);
}

class PropAreaBuilder {
public:
    std::vector<uint8_t> buf;

    PropAreaBuilder() : buf(kPropAreaSize, 0) {
        write_u32(buf.data() + 0, 0u);  // bytes_used relative to data[]
        write_u32(buf.data() + 4, 0u);  // serial
        write_u32(buf.data() + 8, kPropAreaMagic);
        write_u32(buf.data() + 12, kPropAreaVersion);
        // Reserve root prop_bt node with empty name at data offset 0.
        alloc_bt("", 0);
    }

    std::string get(const std::string& name) const {
        auto it = kv_.find(name);
        return (it == kv_.end()) ? std::string{} : it->second;
    }

    bool set(const std::string& name, const std::string& value) {
        if (name.empty() || name[0] == '.' || name.back() == '.') return false;
        kv_[name] = value;
        const std::string clipped = value.size() >= kPropValueMax ? value.substr(0, kPropValueMax - 1) : value;

        uint32_t bt_off = 0;  // root node
        const char* p = name.c_str();
        while (true) {
            const char* dot = std::strchr(p, '.');
            const uint32_t seg_len = dot ? static_cast<uint32_t>(dot - p) : static_cast<uint32_t>(std::strlen(p));
            if (seg_len == 0) return false;

            uint32_t child_off = read_u32(data() + bt_off + 16);
            if (child_off == 0) {
                child_off = alloc_bt(p, seg_len);
                if (child_off == 0) return false;
                write_u32(data() + bt_off + 16, child_off);
                bt_off = child_off;
            } else {
                uint32_t cur = child_off;
                while (true) {
                    const uint32_t cur_len = read_u32(data() + cur + 0);
                    const char* cur_name = reinterpret_cast<const char*>(data() + cur + kPropBtHeaderSize);
                    const int c = cmp_prop_name(p, seg_len, cur_name, cur_len);
                    if (c == 0) {
                        bt_off = cur;
                        break;
                    }
                    const size_t link_off = (c < 0) ? 8u : 12u;
                    const uint32_t next = read_u32(data() + cur + link_off);
                    if (next == 0) {
                        const uint32_t neo = alloc_bt(p, seg_len);
                        if (neo == 0) return false;
                        write_u32(data() + cur + link_off, neo);
                        bt_off = neo;
                        break;
                    }
                    cur = next;
                }
            }

            if (!dot) break;
            p = dot + 1;
        }

        uint32_t prop_off = read_u32(data() + bt_off + 4);
        if (prop_off == 0) {
            prop_off = alloc_info(name, clipped);
            if (prop_off == 0) return false;
            write_u32(data() + bt_off + 4, prop_off);
        } else {
            // Update existing value in place
            uint8_t* pi = data() + prop_off;
            std::memset(pi + 4, 0, kPropValueMax);
            std::memcpy(pi + 4, clipped.data(), clipped.size());
            write_u32(pi + 0, (static_cast<uint32_t>(clipped.size()) << 24) | 2u);
        }
        return true;
    }

    void load_prop_file(const std::string& host_path) {
        std::ifstream in(host_path);
        if (!in.is_open()) return;
        std::string line;
        while (std::getline(in, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            const size_t first = line.find_first_not_of(" \t");
            if (first == std::string::npos || line[first] == '#') continue;
            const size_t eq = line.find('=', first);
            if (eq == std::string::npos) continue;
            std::string key = line.substr(first, eq - first);
            const size_t key_end = key.find_last_not_of(" \t");
            if (key_end == std::string::npos) continue;
            key.resize(key_end + 1);
            std::string val = line.substr(eq + 1);
            set(key, val);
        }
    }

    bool write_to(const std::string& host_path) const {
        chmod(host_path.c_str(), 0644);
        FILE* fp = std::fopen(host_path.c_str(), "wb");
        if (!fp) return false;
        const size_t written = std::fwrite(buf.data(), 1, buf.size(), fp);
        std::fclose(fp);
        chmod(host_path.c_str(), 0644);
        return written == buf.size();
    }

private:
    std::unordered_map<std::string, std::string> kv_;
    uint8_t* data() { return buf.data() + kPropAreaHeaderSize; }
    const uint8_t* data() const { return buf.data() + kPropAreaHeaderSize; }

    uint32_t alloc_bytes(size_t size) {
        const size_t aligned = align4(size);
        const uint32_t used = read_u32(buf.data() + 0);
        if (kPropAreaHeaderSize + used + aligned > buf.size()) return 0;
        write_u32(buf.data() + 0, used + static_cast<uint32_t>(aligned));
        return used;
    }

    uint32_t alloc_bt(const char* seg, uint32_t len) {
        const uint32_t off = alloc_bytes(kPropBtHeaderSize + len + 1u);
        if (off == 0 && len > 0) return 0;
        uint8_t* node = data() + off;
        write_u32(node + 0, len);
        write_u32(node + 4, 0u);
        write_u32(node + 8, 0u);
        write_u32(node + 12, 0u);
        write_u32(node + 16, 0u);
        if (len > 0) std::memcpy(node + kPropBtHeaderSize, seg, len);
        node[kPropBtHeaderSize + len] = '\0';
        return off;
    }

    uint32_t alloc_info(const std::string& name, const std::string& value) {
        const uint32_t off = alloc_bytes(kPropInfoHeaderSize + name.size() + 1u);
        if (off == 0) return 0;
        uint8_t* pi = data() + off;
        write_u32(pi + 0, static_cast<uint32_t>(value.size()) << 24);
        std::memcpy(pi + 4, value.data(), value.size());
        pi[4 + value.size()] = '\0';
        std::memcpy(pi + kPropInfoHeaderSize, name.data(), name.size());
        pi[kPropInfoHeaderSize + name.size()] = '\0';
        return off;
    }
};

// Rebuilds <rootfs>/dev/__properties__ from default.prop, system/build.prop, and Banyan virtual identity props.
// Supports Android 4.4 (API 19), Android 5.0/5.1 Lollipop (API 21/22), and Android 6/7 (API 23/24/25).
inline void populate_kitkat_properties(const std::string& rootfs, const std::string& prop_file) {
    PropAreaBuilder pa;
    pa.load_prop_file(rootfs + "/default.prop");
    pa.load_prop_file(rootfs + "/system/build.prop");

    const std::string sdk_str = pa.get("ro.build.version.sdk");
    const int sdk = sdk_str.empty() ? 19 : std::atoi(sdk_str.c_str());

    // Consistent synthetic device identity (never reads host phone IMEI/SIM)
    const char* serial = std::getenv("BANYAN_SERIALNO");
    const char* imei = std::getenv("BANYAN_VIRTUAL_IMEI");
    const char* def_serial = (sdk >= 21) ? "BANYAN51L00001" : "BANYAN44K00001";
    pa.set("ro.serialno", (serial && serial[0]) ? serial : def_serial);
    pa.set("ro.boot.serialno", (serial && serial[0]) ? serial : def_serial);
    pa.set("ro.banyan.virtual_imei", (imei && imei[0]) ? imei : "358240051111110");
    const std::string abi64 = pa.get("ro.product.cpu.abilist64");
    const bool is_arm64 = !abi64.empty();
    pa.set("ro.banyan.engine", is_arm64 ? "banyan-arm64-native" : ((sdk >= 21) ? "banyan-a32-lollipop" : "banyan-a32-dynarmic"));
    pa.set("ro.banyan.guest_sdk", std::to_string(sdk));
    if (const char* sid = std::getenv("BANYAN_SESSION_ID"); sid && sid[0]) {
        pa.set("ro.banyan.gpu_sock", std::string("banyan_gpu_") + sid);
        pa.set("ro.banyan.audio_sock", std::string("banyan_audio_") + sid);
    }
    // Force AOSP software GLES renderer into zero-copy fb0.rgba (presented by host Mali-G615 GLES2 quad),
    // avoiding missing QEMU goldfish pipe emulation while staying ready for future GPU command forwarding.
    const char* gpu_mode = std::getenv("BANYAN_GPU_PASSTHROUGH");
    const bool use_hw_gpu = (gpu_mode && gpu_mode[0] == '1');
    // Hardware UI rendering is opt-in (BANYAN_HWUI=1) on KitKat until Phase 2 SHM lands so
    // SystemUI/ImageWallpaper never stalls on detached HWUI pbuffers while SurfaceFlinger runs on Mali-G615.
    const char* hwui_mode = std::getenv("BANYAN_HWUI");
    const bool use_hwui = use_hw_gpu && (hwui_mode && hwui_mode[0] == '1');
    // Set ro.kernel.qemu=0 when hw GPU passthrough is active so KitKat libEGL.so reads egl.cfg ("0 1 banyan")
    // instead of forcing goldfish *_emulation.so or software libGLES_android.so.
    pa.set("ro.kernel.qemu", use_hw_gpu ? "0" : "1");
    pa.set("qemu.gles", "0");
    pa.set("ro.crypto.state", "unencrypted");
    pa.set("debug.egl.hw", use_hw_gpu ? "1" : "0");
    if (use_hw_gpu) {
        pa.set("ro.opengles.version", "131072");
    }
    pa.set("persist.sys.ui.hw", use_hwui ? "true" : "false");
    const char* bw_env = std::getenv("BANYAN_WIDTH");
    const int guest_w = (bw_env && bw_env[0]) ? std::atoi(bw_env) : 720;
    pa.set("ro.sf.lcd_density", guest_w >= 1000 ? "420" : (guest_w >= 680 ? "320" : "240"));
    pa.set("debug.hwui.render_dirty_regions", "false");
    pa.set("ro.build.type", "userdebug");
    pa.set("persist.sys.strictmode.visual", "0");
    pa.set("persist.sys.strictmode.disable", "1");
    // Larger initial Dalvik heap avoids constant 128-263ms GC_FOR_ALLOC / WAIT_FOR_CONCURRENT_GC
    // stalls during app launches and UI clicks (was 4m start / 64m limit).
    pa.set("dalvik.vm.heapstartsize", "16m");
    pa.set("dalvik.vm.heapgrowthlimit", "96m");
    pa.set("dalvik.vm.heapsize", "192m");
    pa.set("dalvik.vm.heaptargetutilization", "0.75");
    pa.set("dalvik.vm.heapminfree", "2m");
    pa.set("dalvik.vm.heapmaxfree", "8m");
    // Keep cached background apps tight on rootless phones so KitKat cleanly reaps idle JIT processes
    // instead of keeping 10+ unshared processes pinned in zRAM (zero apps removed from the ROM).
    pa.set("ro.sys.fw.bg_apps_limit", "2");
    // Android 4.4 Project Svelte: keep low_ram=true when HWUI is off so ImageWallpaper uses Canvas,
    // and flip to false when BANYAN_HWUI=1 so apps render directly on Mali-G615 via PUBLISH_SHM_SURF.
    pa.set("ro.config.low_ram", use_hwui ? "false" : "true");
    pa.set("ro.debuggable", "1");
    pa.set("ro.secure", "0");
    pa.set("gsm.version.baseband", "BANYAN-VIRTUAL-RIL");
    pa.set("gsm.sim.state", "READY");
    pa.set("gsm.operator.alpha", "Banyan");
    // Host-backed networking / DNS defaults for KitKat/Lollipop rootless guests.
    pa.set("net.dns1", "8.8.8.8");
    pa.set("net.dns2", "1.1.1.1");
    pa.set("net.change", "net.dns1");
    pa.set("wlan.driver.status", "ok");
    pa.set("wifi.interface", "wlan0");
    pa.set("init.svc.wpa_supplicant", "running");
    const char* tz = std::getenv("BANYAN_TIMEZONE");
    pa.set("persist.sys.timezone", (tz && tz[0]) ? tz : "UTC");
    pa.set("sys.boot_completed", "1");
    if (sdk >= 21) {
        // Lollipop (API 21/22) ART defaults for fast boot and low RAM pressure in userland.
        pa.set("persist.sys.dalvik.vm.lib.2", "libart.so");
        pa.set("ro.dalvik.vm.native.bridge", "0");
        pa.set("ro.zygote", is_arm64 ? "zygote64" : "zygote32");
        pa.set("dalvik.vm.dex2oat-threads", is_arm64 ? "4" : "2");
        pa.set("dalvik.vm.image-dex2oat-threads", is_arm64 ? "4" : "2");
        pa.set("ro.hardware", "banyan");
        if (is_arm64) {
            pa.set("ro.product.cpu.abilist", abi64);
            pa.set("ro.product.cpu.abilist32", "");
            pa.set("ro.product.cpu.abilist64", abi64);
            if (abi64.find("arm64") != std::string::npos) {
                pa.set("ro.dalvik.vm.isa.arm64", "arm64");
            }
        }
        pa.set("dalvik.vm.extra-opts", "-Xnorelocate");
    }
    pa.write_to(prop_file);
}

}  // namespace banyan::props

#endif  // BANYAN_PROPS_H
