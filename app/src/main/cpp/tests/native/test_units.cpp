#include "../../container/namespace_manager.h"
#include "../../container/spoof.h"
#include "../../container/translator.h"
#include "../../utils/aarch32_policy.h"
#include "../../utils/vine_utils.h"

#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

using namespace vine;

namespace {

int g_failed = 0;
int g_checks = 0;

#define CHECK(cond, ...)                                                    \
    do {                                                                    \
        ++g_checks;                                                         \
        if (!(cond)) {                                                      \
            ++g_failed;                                                     \
            printf("  FAIL %s:%d  %s  ", __FILE__, __LINE__, #cond);        \
            printf(__VA_ARGS__);                                            \
            printf("\n");                                                   \
        }                                                                   \
    } while (0)

bool has(const PropList& l, const std::string& k, const std::string& v) {
    for (const auto& kv : l) {
        if (kv.first == k && kv.second == v) return true;
    }
    return false;
}

void test_spoof_validation() {
    printf("[spoof validation]\n");
    CHECK(spoof_key_known("model") && spoof_key_known("fingerprint") && spoof_key_known("serial"), "known keys");
    CHECK(!spoof_key_known("ro.product.model") && !spoof_key_known("") && !spoof_key_known("persist.sys.x"), "raw property names are not accepted");
    CHECK(spoof_value_valid("Pixel 9 Pro"), "plain value");
    CHECK(!spoof_value_valid(""), "empty");
    CHECK(!spoof_value_valid("two\nlines"), "newline would inject a property");
    CHECK(!spoof_value_valid("tab\there"), "control character");
    CHECK(!spoof_value_valid(" leading"), "leading space");
    CHECK(!spoof_value_valid("trailing "), "trailing space");
    CHECK(!spoof_value_valid(std::string(kSpoofValueMax + 1, 'a')), "over the property value limit");
    CHECK(spoof_value_valid(std::string(kSpoofValueMax, 'a')), "exactly at the limit");
    CHECK(!spoof_value_valid("caf\xc3\xa9"), "non ASCII");
    std::vector<std::string> rejected;
    SpoofMap out = sanitize_spoof({{"model", "ok"}, {"bogus", "x"}, {"brand", "bad\nvalue"}}, &rejected);
    CHECK(out.size() == 1 && out.count("model"), "only the valid pair survives");
    CHECK(rejected.size() == 2, "two rejected, got %zu", rejected.size());
}

void test_prop_names() {
    printf("[property names]\n");
    CHECK(prop_name_valid("debug.vine.test") && prop_name_valid("persist.sys.x-y_z"), "normal names");
    CHECK(!prop_name_valid("") && !prop_name_valid(".lead") && !prop_name_valid("trail."), "dots at the ends");
    CHECK(!prop_name_valid("has space") && !prop_name_valid("semi;colon") && !prop_name_valid("new\nline") && !prop_name_valid("eq=ual"), "separators and controls");
    CHECK(!prop_name_valid(std::string(32, 'a')) && prop_name_valid(std::string(31, 'a')), "length limit");
}

void test_spoof_expand() {
    printf("[spoof expansion]\n");
    PropList l = expand_spoof({{"model", "M"}, {"fingerprint", "F"}, {"serial", "S"}, {"platform", "P"}});
    CHECK(has(l, "ro.product.model", "M") && has(l, "ro.product.system.model", "M") && has(l, "ro.product.vendor.model", "M") &&
              has(l, "ro.product.odm.model", "M") && has(l, "ro.product.product.model", "M") && has(l, "ro.product.system_ext.model", "M"),
          "model fans out to every partition");
    CHECK(has(l, "ro.build.fingerprint", "F") && has(l, "ro.vendor.build.fingerprint", "F") && has(l, "ro.system.build.fingerprint", "F"), "fingerprint");
    CHECK(has(l, "ro.serialno", "S") && has(l, "ro.boot.serialno", "S"), "serial");
    CHECK(has(l, "ro.board.platform", "P"), "platform");
    CHECK(expand_spoof({}).empty(), "empty in, empty out");
}

void test_apply_overrides() {
    printf("[build.prop rewriting]\n");
    const std::string orig = "# header\nro.a=1\nro.model=old\n\nro.model=old2\n  ro.spaced = x \nbad line\nro.last=z";
    PropList ov = {{"ro.model", "new"}, {"ro.spaced", "y"}, {"ro.added", "n"}};
    const std::string out = apply_prop_overrides(orig, ov);
    CHECK(out.find("# header\n") == 0, "comment first");
    CHECK(out.find("ro.a=1\n") != std::string::npos, "untouched key");
    CHECK(out.find("old") == std::string::npos, "every occurrence of a key is replaced, the first one wins in Android");
    size_t first = out.find("ro.model=new\n");
    CHECK(first != std::string::npos && out.find("ro.model=new\n", first + 1) != std::string::npos, "both duplicate lines rewritten");
    CHECK(out.find("ro.spaced=y\n") != std::string::npos, "keys with spaces around the equals sign");
    CHECK(out.find("bad line\n") != std::string::npos, "unparseable lines are preserved");
    CHECK(out.find("ro.last=z\n") != std::string::npos, "last line without newline is kept and terminated");
    CHECK(out.find("# vine spoof\nro.added=n\n") != std::string::npos, "missing keys appended under a header");
    CHECK(apply_prop_overrides("", {{"ro.x", "1"}}) == "\n# vine spoof\nro.x=1\n", "empty original");
    CHECK(apply_prop_overrides("ro.a=1\n", {}) == "ro.a=1\n", "no overrides is the identity");
    const std::string once = apply_prop_overrides(orig, ov);
    CHECK(apply_prop_overrides(once, ov) == once, "applying twice changes nothing");
}

void test_binfmt_rule() {
    printf("[binfmt rule format]\n");
    const std::string magic = "\\x7fELF\\x01\\x01\\x01\\x00\\x00\\x00\\x00\\x00\\x00\\x00\\x00\\x00\\x02\\x00\\x28\\x00";
    const std::string mask = "\\xff\\xff\\xff\\xff\\xff\\xff\\xff\\x00\\xff\\xff\\xff\\xff\\xff\\xff\\xff\\xff\\xfe\\xff\\xff\\xff";
    const std::string rule = binfmt_rule_string("/data/vine-translate-arm", "OCFP");
    CHECK(rule.find(":M::" + magic + ":" + mask + ":/data/vine-translate-arm:OCFP") != std::string::npos, "rule: %s", rule.c_str());
    CHECK(rule[0] == ':', "starts with the delimiter");
    CHECK(binfmt_rule_string("/q", "F").size() < rule.size(), "flags are variable");
}

void test_elf() {
    printf("[ELF header parsing]\n");
    auto bytes = [](const std::string& path) { return read_file_prefix(path, 4096).value_or(""); };
    const std::string sh = bytes("/bin/sh");
    translator::ElfInfo dyn = translator::parse_elf_header(reinterpret_cast<const uint8_t*>(sh.data()), sh.size());
    CHECK(dyn.valid && dyn.bits == 64 && dyn.dynamic, "a normal dynamic binary is flagged dynamic");
    CHECK(dyn.machine == translator::host_elf_machine(), "machine %d vs host %d", dyn.machine, translator::host_elf_machine());
    const char* st = getenv("VINE_TEST_STATIC");
    if (st) {
        const std::string fs = bytes(st);
        translator::ElfInfo s = translator::parse_elf_header(reinterpret_cast<const uint8_t*>(fs.data()), fs.size());
        CHECK(s.valid && !s.dynamic && s.phdrs_seen, "a static binary is not dynamic");
        std::string detail;
        CHECK(translator::verify_translator_binary(st, &detail), "static host binary should verify: %s", detail.c_str());
    }
    std::string detail;
    CHECK(!translator::verify_translator_binary("/bin/sh", &detail) && detail.find("dynamically linked") != std::string::npos, "dynamic rejected: %s", detail.c_str());
    CHECK(!translator::verify_translator_binary("/nonexistent/translator", &detail), "missing file");
    CHECK(!translator::verify_translator_binary("/etc/passwd", &detail) && detail.find("ELF") != std::string::npos, "non ELF: %s", detail.c_str());
    CHECK(!translator::parse_elf_header(nullptr, 0).valid, "null");
    uint8_t junk[64] = {0x7f, 'E', 'L', 'F', 9};
    CHECK(!translator::parse_elf_header(junk, sizeof(junk)).valid, "bad class byte");
    uint8_t arm32[64] = {0x7f, 'E', 'L', 'F', 1, 1, 1};
    arm32[16] = 2;
    arm32[18] = 40;
    translator::ElfInfo a = translator::parse_elf_header(arm32, sizeof(arm32));
    CHECK(a.valid && a.bits == 32 && a.machine == translator::kElfMachineArm, "32-bit ARM header");
    CHECK(std::string(translator::elf_machine_name(183)) == "aarch64" && std::string(translator::elf_machine_name(1)) == "unknown", "names");
}

void test_kernel_flags() {
    printf("[binfmt flag support by kernel]\n");
    CHECK(translator::kernel_supports_binfmt_preserve_argv0("4.8.0"), "4.8");
    CHECK(translator::kernel_supports_binfmt_preserve_argv0("5.15.1-android13"), "5.15");
    CHECK(translator::kernel_supports_binfmt_preserve_argv0("6.6.30"), "6.6");
    CHECK(!translator::kernel_supports_binfmt_preserve_argv0("4.4.205"), "4.4 predates the flag");
    CHECK(!translator::kernel_supports_binfmt_preserve_argv0("4.7.9"), "4.7");
    CHECK(!translator::kernel_supports_binfmt_preserve_argv0("garbage"), "garbage");
}

void test_aarch32_policy() {
    printf("[aarch32 detection]\n");
    Aarch32Evidence e;
    CHECK(!decide_aarch32(e).supported && decide_aarch32(e).source == Aarch32Source::None, "no evidence means no support");

    e = {};
    e.abilist32_set = true;
    e.el0_field = 1;
    CHECK(decide_aarch32(e).supported && decide_aarch32(e).source == Aarch32Source::Property, "a vendor 32 bit ABI list wins over a mismatched core");

    e = {};
    e.abilist_has_armeabi = true;
    CHECK(decide_aarch32(e).supported, "armeabi in the ABI list");

    e = {};
    e.compat_knobs = true;
    e.el0_field = 1;
    CHECK(!decide_aarch32(e).supported && decide_aarch32(e).source == Aarch32Source::IdRegister,
          "compat knobs do not prove AArch32 when the CPU says AArch64 only");

    e = {};
    e.compat_knobs = true;
    e.sysfs_list = Tri::No;
    CHECK(!decide_aarch32(e).supported && decide_aarch32(e).source == Aarch32Source::Sysfs, "an empty kernel CPU list is final");

    e = {};
    e.sysfs_list = Tri::Yes;
    e.el0_field = 1;
    CHECK(decide_aarch32(e).supported && decide_aarch32(e).source == Aarch32Source::Sysfs, "the kernel list is read before the ID register");

    e = {};
    e.el0_field = 2;
    CHECK(decide_aarch32(e).supported && decide_aarch32(e).source == Aarch32Source::IdRegister, "EL0 field 2 means AArch32 is implemented");

    e = {};
    e.compat_knobs = true;
    CHECK(decide_aarch32(e).supported && decide_aarch32(e).source == Aarch32Source::CompatKnobs, "old kernels fall back to the knobs");

    e = {};
    e.cpuinfo_flag = true;
    CHECK(decide_aarch32(e).supported && decide_aarch32(e).source == Aarch32Source::CpuInfo, "last resort is the cpuinfo flag");
}

}

int main() {
    test_aarch32_policy();
    test_spoof_validation();
    test_prop_names();
    test_spoof_expand();
    test_apply_overrides();
    test_binfmt_rule();
    test_elf();
    test_kernel_flags();
    printf("\n%d checks, %d failed\n", g_checks, g_failed);
    return g_failed == 0 ? 0 : 1;
}
