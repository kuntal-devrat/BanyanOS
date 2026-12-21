#pragma once
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "guest_mem.h"

namespace vx {

constexpr int kEmI386 = 3;
constexpr int kEmArm = 40;
constexpr int kEmX86_64 = 62;
constexpr int kEmAarch64 = 183;

struct ElfInfo {
    bool is64 = false;
    int type = 0;
    int machine = 0;
    uint64_t entry = 0;
    uint64_t phoff = 0;
    uint32_t phentsize = 0;
    uint32_t phnum = 0;
};

// Validates the ELF header and the program header table bounds only
bool elfIdentify(const uint8_t* data, size_t size, ElfInfo* out, std::string* err);

struct ElfSymTables {
    std::vector<uint8_t> sym;
    std::vector<uint8_t> str;
    std::vector<uint32_t> sysv;
    std::vector<uint32_t> gnu;
    uint32_t nsyms = 0;
};

struct ElfModule {
    std::string name;
    std::string soname;
    std::string interp;
    int machine = 0;
    int type = 0;
    bool is64 = false;
    uint64_t base = 0;
    uint64_t entry = 0;
    uint64_t lo = 0;
    uint64_t hi = 0;
    uint64_t phdr = 0;
    uint32_t phentsize = 0;
    uint32_t phnum = 0;
    uint64_t dynamic = 0;
    bool hasTls = false;
    uint64_t tlsImage = 0;
    uint64_t tlsFileSize = 0;
    uint64_t tlsMemSize = 0;
    uint64_t tlsAlign = 1;
    uint64_t tlsOffset = 0;
    uint32_t tlsModuleId = 0;
    uint64_t initFunc = 0;
    uint64_t finiFunc = 0;
    std::vector<uint64_t> initArray;
    std::vector<uint64_t> finiArray;
    std::vector<std::string> needed;
    std::vector<ElfModule*> deps;
    ElfSymTables syms;

    // Absolute address of an exported symbol or 0, size is optional
    uint64_t lookup(const char* name, uint64_t* size = nullptr) const;
};

struct ElfLoaderOptions {
    uint32_t maxModules = 64;
    uint32_t maxDepth = 16;
    uint64_t maxFileSize = 256ull << 20;
    uint64_t maxSpan = 1ull << 30;
    bool allowUnresolved = false;
};

class ElfLoader {
public:
    using Resolver = std::function<bool(const std::string& needed, std::vector<uint8_t>& out)>;
    using Options = ElfLoaderOptions;

    explicit ElfLoader(GuestMem& mem, Resolver resolver = Resolver(), Options opts = Options());
    ~ElfLoader();
    ElfLoader(const ElfLoader&) = delete;
    ElfLoader& operator=(const ElfLoader&) = delete;

    // Loads the module and its DT_NEEDED closure, nothing stays mapped when it fails
    ElfModule* load(const uint8_t* data, size_t size, const std::string& name, std::string* err);
    ElfModule* loadFile(const std::string& path, std::string* err);

    ElfModule* find(const std::string& name) const;
    const std::vector<std::unique_ptr<ElfModule>>& modules() const { return mods_; }
    uint64_t lookup(const char* name, uint64_t* size = nullptr) const;
    std::vector<uint64_t> initOrder() const;
    std::vector<uint64_t> finiOrder() const;
    uint64_t tlsTotal() const { return tlsTotal_; }

private:
    struct Parsed;
    ElfModule* loadRec(const uint8_t* data, size_t size, const std::string& name, std::string* err, uint32_t depth, size_t root);
    bool mapModule(Parsed& p, const uint8_t* data, size_t size, ElfModule& m, std::string* err);
    bool parseDynamic(Parsed& p, const uint8_t* data, size_t size, ElfModule& m, std::string* err);
    bool relocate(Parsed& p, const uint8_t* data, ElfModule& m, size_t root, std::string* err);
    bool relocTable(const uint8_t* tab, uint64_t bytes, bool rela, ElfModule& m, size_t root, std::string* err);
    bool finish(Parsed& p, ElfModule& m, std::string* err);
    void rollback(size_t mark);

    GuestMem& mem_;
    Resolver resolver_;
    Options opts_;
    std::vector<std::unique_ptr<ElfModule>> mods_;
    uint64_t tlsTotal_ = 8;
};

}  // namespace vx
