#include <cstdio>
#include <cstring>

#include "test_util.h"

namespace vxtest {

using namespace vx;

namespace {

using Bytes = std::vector<uint8_t>;

constexpr uint32_t kPtLoad = 1, kPtDynamic = 2;

Bytes readFile(const std::string& path) {
    Bytes out;
    FILE* f = fopen(path.c_str(), "rb");
    CHECK(f != nullptr);
    if (!f) return out;
    uint8_t chunk[4096];
    size_t n;
    while ((n = fread(chunk, 1, sizeof chunk, f)) > 0) out.insert(out.end(), chunk, chunk + n);
    fclose(f);
    return out;
}

struct Ph {
    size_t at = 0;
    uint32_t type = 0, offset = 0, vaddr = 0, filesz = 0, memsz = 0, flags = 0, align = 0;
};

std::vector<Ph> phdrs(const Bytes& b) {
    std::vector<Ph> out;
    if (b.size() < 52) return out;
    uint32_t phoff = ld32(&b[28]);
    uint32_t n = ld16(&b[44]);
    for (uint32_t i = 0; i < n; ++i) {
        size_t at = phoff + 32ull * i;
        if (at + 32 > b.size()) break;
        Ph p;
        p.at = at;
        p.type = ld32(&b[at]);
        p.offset = ld32(&b[at + 4]);
        p.vaddr = ld32(&b[at + 8]);
        p.filesz = ld32(&b[at + 16]);
        p.memsz = ld32(&b[at + 20]);
        p.flags = ld32(&b[at + 24]);
        p.align = ld32(&b[at + 28]);
        out.push_back(p);
    }
    return out;
}

ElfLoader::Resolver depResolver(const Bytes& dep) {
    return [dep](const std::string& name, Bytes& out) {
        if (name != "libdep.so") return false;
        out = dep;
        return true;
    };
}

struct Outcome {
    bool loaded = false;
    std::string err;
};

Outcome tryLoad(const Bytes& data, ElfLoader::Resolver res = ElfLoader::Resolver(), ElfLoader::Options opts = ElfLoader::Options()) {
    GuestMem mem(true);
    size_t before = mem.regions().size();
    Outcome o;
    {
        ElfLoader loader(mem, res, opts);
        ElfModule* m = loader.load(data.data(), data.size(), "t.so", &o.err);
        o.loaded = m != nullptr;
        if (m) {
            m->lookup("fix_add");
            m->lookup("");
            loader.lookup("dep_func");
            loader.initOrder();
            loader.finiOrder();
        } else {
            CHECK(!o.err.empty());
            CHECK_EQ(mem.regions().size(), before);
        }
    }
    return o;
}

void testStaticExe(const std::string& dir) {
    Bytes exe = readFile(dir + "/exe.elf");
    ElfInfo info;
    std::string err;
    CHECK(elfIdentify(exe.data(), exe.size(), &info, &err));
    CHECK_EQ(info.machine, kEmArm);
    CHECK(!info.is64);
    CHECK_EQ(info.type, 2);
    CHECK(info.entry >= GuestMem::kLowMin);

    GuestMem mem(true);
    ElfLoader loader(mem);
    ElfModule* m = loader.load(exe.data(), exe.size(), "exe.elf", &err);
    CHECK(m != nullptr);
    if (!m) {
        fprintf(stderr, "load: %s\n", err.c_str());
        return;
    }
    CHECK_EQ(m->entry, info.entry);
    CHECK_EQ(m->base, 0);
    CHECK_EQ(m->phnum, info.phnum);
    CHECK_EQ(m->phentsize, 32);
    CHECK(!m->hasTls);
    CHECK(m->interp.empty());
    CHECK_EQ(loader.modules().size(), 1);
    CHECK(loader.initOrder().empty());
    int loads = 0;
    for (const Ph& p : phdrs(exe)) {
        if (p.type != kPtLoad) continue;
        loads++;
        Bytes mapped(p.memsz);
        CHECK(mem.read(p.vaddr, mapped.data(), p.memsz));
        CHECK(memcmp(mapped.data(), &exe[p.offset], p.filesz) == 0);
        bool zero = true;
        for (uint32_t i = p.filesz; i < p.memsz; ++i) zero = zero && mapped[i] == 0;
        CHECK(zero);
        CHECK_EQ(mem.isMapped(p.vaddr, 4, PROT_WRITE), (p.flags & 2) != 0);
        CHECK_EQ(mem.isMapped(p.vaddr, 4, PROT_EXEC), (p.flags & 1) != 0);
    }
    CHECK(loads >= 2);
}

void testSharedLib(const std::string& dir, const char* style) {
    Bytes lib = readFile(dir + "/libfix_" + style + ".so");
    Bytes dep = readFile(dir + "/libdep.so");
    GuestMem mem(true);
    int asked = 0;
    ElfLoader loader(mem, [&](const std::string& n, Bytes& out) {
        asked++;
        return depResolver(dep)(n, out);
    });
    std::string err;
    ElfModule* m = loader.load(lib.data(), lib.size(), "libfix.so", &err);
    CHECK(m != nullptr);
    if (!m) {
        fprintf(stderr, "load %s: %s\n", style, err.c_str());
        return;
    }
    CHECK_EQ(asked, 1);
    CHECK_EQ(loader.modules().size(), 2);
    CHECK_EQ(m->needed.size(), 1);
    CHECK(m->needed.size() == 1 && m->needed[0] == "libdep.so");
    CHECK_EQ(m->deps.size(), 1);
    ElfModule* dm = loader.find("libdep.so");
    CHECK(dm != nullptr);
    if (!dm) return;
    CHECK(m->soname == "libfix.so");
    CHECK(m->base != 0);
    CHECK_EQ(m->type, 3);

    uint64_t add = loader.lookup("fix_add");
    uint64_t table = m->lookup("fix_table");
    uint64_t ptr = m->lookup("fix_dep_ptr");
    uint64_t depv = dm->lookup("dep_value");
    CHECK(add >= m->lo && add < m->hi);
    CHECK(table >= m->lo && table < m->hi);
    CHECK(depv >= dm->lo && depv < dm->hi);
    uint32_t w[2] = {};
    CHECK(mem.read(table, w, 8));
    CHECK_EQ(w[0], add);
    CHECK_EQ(w[1], add);
    uint32_t p = 0, dv = 0;
    CHECK(mem.read(ptr, &p, 4));
    CHECK_EQ(p, depv);
    CHECK(mem.read(depv, &dv, 4));
    CHECK_EQ(dv, 42);
    CHECK_EQ(loader.lookup("not_there"), 0);
    CHECK_EQ(m->lookup("dep_value"), 0);
    uint64_t sz = 0;
    CHECK_EQ(m->lookup("fix_add", &sz), add);
    CHECK(sz > 0);

    CHECK(m->hasTls);
    CHECK_EQ(m->tlsMemSize, 4);
    CHECK_EQ(m->tlsFileSize, 4);
    CHECK(loader.tlsTotal() >= 12);
    CHECK_EQ(m->initArray.size(), 1);
    if (m->initArray.size() == 1) CHECK(m->initArray[0] >= m->lo && m->initArray[0] < m->hi);
    std::vector<uint64_t> init = loader.initOrder();
    CHECK(!init.empty());
    if (!init.empty() && m->initArray.size() == 1) CHECK_EQ(init.back(), m->initArray[0]);
    CHECK(loader.finiOrder().empty());
    uint32_t inited = 9;
    CHECK(mem.read(m->lookup("fix_inited"), &inited, 4));
    CHECK_EQ(inited, 0);
}

void testMissingDependency(const std::string& dir) {
    Bytes lib = readFile(dir + "/libfix_gnu.so");
    Outcome o = tryLoad(lib, [](const std::string&, Bytes&) { return false; });
    CHECK(!o.loaded);
    CHECK(o.err.find("libdep.so") != std::string::npos);
    Bytes dep = readFile(dir + "/libdep.so");
    ElfLoader::Options opts;
    opts.maxModules = 1;
    CHECK(!tryLoad(lib, depResolver(dep), opts).loaded);
    opts = ElfLoader::Options();
    opts.maxFileSize = 100;
    CHECK(!tryLoad(lib, depResolver(dep), opts).loaded);
    opts = ElfLoader::Options();
    opts.maxDepth = 0;
    CHECK(!tryLoad(lib, depResolver(dep), opts).loaded);
}

void testElf64Stub() {
    Bytes b(64 + 56, 0);
    const uint8_t ident[8] = {0x7f, 'E', 'L', 'F', 2, 1, 1, 0};
    memcpy(b.data(), ident, 8);
    st16(&b[16], 3);
    st16(&b[18], kEmAarch64);
    st32(&b[20], 1);
    st64(&b[24], 0x1000);
    st64(&b[32], 64);
    st16(&b[52], 64);
    st16(&b[54], 56);
    st16(&b[56], 1);
    st16(&b[58], 64);
    st32(&b[64], 1);
    st32(&b[68], 5);
    st64(&b[96], 120);
    st64(&b[104], 120);
    st64(&b[112], 0x1000);
    ElfInfo info;
    std::string err;
    CHECK(elfIdentify(b.data(), b.size(), &info, &err));
    CHECK(info.is64);
    CHECK_EQ(info.machine, kEmAarch64);
    Outcome o = tryLoad(b);
    CHECK(!o.loaded);
    CHECK(o.err.find("ELF64") != std::string::npos);
    CHECK(!elfIdentify(b.data(), 10, &info, &err));
    CHECK(!elfIdentify(nullptr, 0, &info, &err));
}

void testHostileHeaders(const std::string& dir) {
    Bytes exe = readFile(dir + "/exe.elf");
    std::vector<Ph> ph = phdrs(exe);
    auto expectFail = [&](const char* what, const std::function<void(Bytes&)>& edit) {
        Bytes b = exe;
        edit(b);
        Outcome o = tryLoad(b);
        if (o.loaded) fprintf(stderr, "accepted: %s\n", what);
        CHECK(!o.loaded);
    };
    expectFail("class 64", [](Bytes& b) { b[4] = 2; });
    expectFail("big endian", [](Bytes& b) { b[5] = 2; });
    expectFail("bad magic", [](Bytes& b) { b[1] = 'X'; });
    expectFail("relocatable type", [](Bytes& b) { st16(&b[16], 1); });
    expectFail("unknown machine", [](Bytes& b) { st16(&b[18], 0xffff); });
    expectFail("phnum beyond file", [](Bytes& b) { st16(&b[44], 0xffff); });
    expectFail("phoff beyond file", [](Bytes& b) { st32(&b[28], 0xffffffffu); });
    expectFail("small phentsize", [](Bytes& b) { st16(&b[42], 8); });
    expectFail("no program headers", [](Bytes& b) { st16(&b[44], 0); });
    expectFail("empty", [](Bytes& b) { b.clear(); });
    expectFail("one byte", [](Bytes& b) { b.resize(1); });
    expectFail("header only", [](Bytes& b) { b.resize(52); });
    CHECK(!ph.empty());
    if (ph.empty() || ph[0].type != kPtLoad) return;
    size_t first = ph[0].at;
    expectFail("filesz past file", [&](Bytes& b) { st32(&b[first + 16], static_cast<uint32_t>(b.size()) + 1); });
    expectFail("offset past file", [&](Bytes& b) { st32(&b[first + 4], 0xfffffff0u); });
    expectFail("memsz huge", [&](Bytes& b) { st32(&b[first + 20], 0xffffffffu); });
    expectFail("vaddr wraps", [&](Bytes& b) {
        st32(&b[first + 8], 0xfffff000u);
        st32(&b[first + 20], 0x3000);
    });
    expectFail("vaddr zero", [&](Bytes& b) { st32(&b[first + 8], 0); });
    expectFail("filesz above memsz", [&](Bytes& b) {
        st32(&b[first + 16], 0x200);
        st32(&b[first + 20], 0x100);
    });
    std::vector<size_t> loads;
    for (const Ph& p : ph) {
        if (p.type == kPtLoad) loads.push_back(p.at);
    }
    CHECK(loads.size() >= 2);
    if (loads.size() >= 2) {
        expectFail("overlapping loads", [&](Bytes& b) { st32(&b[loads[1] + 8], ld32(&b[loads[0] + 8])); });
    }
    for (size_t cut : {size_t(0), size_t(4), size_t(16), size_t(51), size_t(52), size_t(84), size_t(100), exe.size() / 2, exe.size() - 1}) {
        Bytes b(exe.begin(), exe.begin() + std::min(cut, exe.size()));
        tryLoad(b);
    }
}

void testHostileDynamic(const std::string& dir) {
    Bytes lib = readFile(dir + "/libfix_gnu.so");
    Bytes dep = readFile(dir + "/libdep.so");
    std::vector<Ph> ph = phdrs(lib);
    size_t dynOff = 0, dynSize = 0;
    for (const Ph& p : ph) {
        if (p.type == kPtDynamic) {
            dynOff = p.offset;
            dynSize = p.filesz;
        }
    }
    CHECK(dynSize >= 16);
    const uint32_t values[] = {0, 1, 3, 5, 0x7fffffffu, 0xffffffffu, 0xfffffff0u, static_cast<uint32_t>(lib.size()), 0x10000};
    int rejected = 0, accepted = 0;
    for (size_t e = 0; e + 8 <= dynSize; e += 8) {
        if (ld32(&lib[dynOff + e]) == 0) break;
        for (uint32_t v : values) {
            Bytes b = lib;
            st32(&b[dynOff + e + 4], v);
            (tryLoad(b, depResolver(dep)).loaded ? accepted : rejected)++;
        }
    }
    CHECK(rejected > 20);
    for (size_t e = 0; e + 8 <= dynSize; e += 8) {
        uint32_t tag = ld32(&lib[dynOff + e]);
        if (tag == 0) break;
        if (tag == 1) {
            Bytes b = lib;
            st32(&b[dynOff + e + 4], 0x7ffffff0u);
            CHECK(!tryLoad(b, depResolver(dep)).loaded);
        }
        if (tag == 5) {
            Bytes b = lib;
            st32(&b[dynOff + e + 4], 0xfffff000u);
            CHECK(!tryLoad(b, depResolver(dep)).loaded);
        }
    }
    printf("  dynamic table edits: %d rejected, %d accepted\n", rejected, accepted);
}

struct Rng {
    uint64_t s = 0x9e3779b97f4a7c15ull;
    uint32_t next() {
        s ^= s << 13;
        s ^= s >> 7;
        s ^= s << 17;
        return static_cast<uint32_t>(s >> 11);
    }
};

void fuzzOne(const Bytes& base, const Bytes& dep, int rounds, size_t window, Rng& rng, int* loaded, int* failed) {
    for (int i = 0; i < rounds; ++i) {
        Bytes b = base;
        int edits = 1 + rng.next() % 4;
        for (int k = 0; k < edits; ++k) {
            size_t pos = rng.next() % std::min(window, b.size());
            if (rng.next() % 4 == 0) pos = rng.next() % b.size();
            uint32_t mode = rng.next() % 3;
            if (mode == 0) b[pos] = static_cast<uint8_t>(rng.next());
            else if (mode == 1) b[pos] ^= static_cast<uint8_t>(1u << (rng.next() % 8));
            else b[pos] = (rng.next() & 1) ? 0xff : 0x00;
        }
        if (rng.next() % 16 == 0) b.resize(rng.next() % (b.size() + 1));
        (tryLoad(b, depResolver(dep)).loaded ? *loaded : *failed)++;
    }
}

void testFuzz(const std::string& dir) {
    Bytes lib = readFile(dir + "/libfix_gnu.so");
    Bytes sysv = readFile(dir + "/libfix_sysv.so");
    Bytes dep = readFile(dir + "/libdep.so");
    Bytes exe = readFile(dir + "/exe.elf");
    Rng rng;
    int loaded = 0, failed = 0;
    fuzzOne(lib, dep, 1500, 1024, rng, &loaded, &failed);
    fuzzOne(sysv, dep, 1000, 1024, rng, &loaded, &failed);
    fuzzOne(dep, dep, 500, 1024, rng, &loaded, &failed);
    fuzzOne(exe, dep, 500, 512, rng, &loaded, &failed);
    CHECK(failed > 0);
    printf("  fuzz: %d loaded, %d rejected\n", loaded, failed);
}

}  // namespace

void runElfTests(const std::string& dir) {
    RUN_TEST(testStaticExe(dir));
    RUN_TEST(testSharedLib(dir, "gnu"));
    RUN_TEST(testSharedLib(dir, "sysv"));
    RUN_TEST(testMissingDependency(dir));
    RUN_TEST(testElf64Stub());
    RUN_TEST(testHostileHeaders(dir));
    RUN_TEST(testHostileDynamic(dir));
    RUN_TEST(testFuzz(dir));
}

}  // namespace vxtest
