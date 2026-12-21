#include "elf_loader.h"

#include <sys/mman.h>

#include <algorithm>
#include <cstdarg>
#include <cstdio>

namespace vx {

namespace {

constexpr uint32_t kPtLoad = 1, kPtDynamic = 2, kPtInterp = 3, kPtPhdr = 6, kPtTls = 7, kPtRelro = 0x6474e552;
constexpr uint32_t kPfX = 1, kPfW = 2, kPfR = 4;
constexpr uint64_t k4G = 0x100000000ull;
constexpr uint32_t kMaxSyms = 1u << 22;
constexpr uint64_t kMaxTls = 1ull << 28;
constexpr uint64_t kMaxCopy = 1ull << 26;

bool fail(std::string* e, const char* fmt, ...) __attribute__((format(printf, 2, 3)));
bool fail(std::string* e, const char* fmt, ...) {
    if (e) {
        char b[256];
        va_list ap;
        va_start(ap, fmt);
        vsnprintf(b, sizeof b, fmt, ap);
        va_end(ap);
        *e = b;
    }
    return false;
}

struct Phdr {
    uint32_t type = 0;
    uint32_t flags = 0;
    uint64_t off = 0;
    uint64_t vaddr = 0;
    uint64_t filesz = 0;
    uint64_t memsz = 0;
    uint64_t align = 0;
};

struct SymE {
    uint32_t name = 0;
    uint32_t value = 0;
    uint32_t size = 0;
    uint8_t info = 0;
    uint16_t shndx = 0;
};

void readPhdrs(const uint8_t* d, const ElfInfo& i, std::vector<Phdr>& out) {
    out.clear();
    out.reserve(i.phnum);
    for (uint32_t k = 0; k < i.phnum; ++k) {
        const uint8_t* p = d + i.phoff + static_cast<uint64_t>(k) * i.phentsize;
        Phdr h;
        h.type = ld32(p);
        if (!i.is64) {
            h.off = ld32(p + 4);
            h.vaddr = ld32(p + 8);
            h.filesz = ld32(p + 16);
            h.memsz = ld32(p + 20);
            h.flags = ld32(p + 24);
            h.align = ld32(p + 28);
        } else {
            h.flags = ld32(p + 4);
            h.off = ld64(p + 8);
            h.vaddr = ld64(p + 16);
            h.filesz = ld64(p + 32);
            h.memsz = ld64(p + 40);
            h.align = ld64(p + 48);
        }
        out.push_back(h);
    }
}

const uint8_t* fileAt(const std::vector<Phdr>& loads, const uint8_t* data, uint64_t vaddr, uint64_t len) {
    if (addOverflows(vaddr, len)) return nullptr;
    for (const Phdr& l : loads) {
        if (vaddr >= l.vaddr && vaddr + len <= l.vaddr + l.filesz) return data + l.off + (vaddr - l.vaddr);
    }
    return nullptr;
}

const char* strAt(const std::vector<uint8_t>& tab, uint64_t off) {
    if (off >= tab.size()) return nullptr;
    if (!memchr(tab.data() + off, 0, tab.size() - off)) return nullptr;
    return reinterpret_cast<const char*>(tab.data() + off);
}

bool symAt(const ElfModule& m, uint32_t idx, SymE* e) {
    if (idx >= m.syms.nsyms) return false;
    const uint8_t* p = m.syms.sym.data() + static_cast<size_t>(idx) * 16;
    e->name = ld32(p);
    e->value = ld32(p + 4);
    e->size = ld32(p + 8);
    e->info = p[12];
    e->shndx = ld16(p + 14);
    return true;
}

uint32_t sysvHash(const char* n) {
    uint32_t h = 0;
    for (; *n; ++n) {
        h = (h << 4) + static_cast<uint8_t>(*n);
        uint32_t g = h & 0xf0000000u;
        if (g) h ^= g >> 24;
        h &= ~g;
    }
    return h;
}

uint32_t gnuHash(const char* n) {
    uint32_t h = 5381;
    for (; *n; ++n) h = h * 33 + static_cast<uint8_t>(*n);
    return h;
}

bool exported(const ElfModule& m, uint32_t idx, const char* name, SymE* out) {
    SymE e;
    if (!symAt(m, idx, &e) || e.shndx == 0) return false;
    unsigned bind = e.info >> 4;
    if (bind != 1 && bind != 2) return false;
    const char* s = strAt(m.syms.str, e.name);
    if (!s || strcmp(s, name) != 0) return false;
    *out = e;
    return true;
}

bool findDefined(const ElfModule& m, const char* name, SymE* out) {
    const auto& g = m.syms.gnu;
    if (g.size() >= 4) {
        uint32_t nb = g[0], so = g[1], bs = g[2], sh = g[3];
        uint32_t h = gnuHash(name);
        uint32_t w = g[4 + (h / 32) % bs];
        uint32_t mask = (1u << (h % 32)) | (1u << ((h >> (sh & 31)) % 32));
        if ((w & mask) != mask || nb == 0) return false;
        uint32_t i = g[4 + bs + h % nb];
        if (i < so) return false;
        size_t chainBase = 4 + static_cast<size_t>(bs) + nb;
        for (; i < m.syms.nsyms && chainBase + (i - so) < g.size(); ++i) {
            uint32_t c = g[chainBase + (i - so)];
            if ((c | 1) == (h | 1) && exported(m, i, name, out)) return true;
            if (c & 1) break;
        }
        return false;
    }
    const auto& s = m.syms.sysv;
    if (s.size() >= 2 && s[0] != 0) {
        uint32_t nb = s[0], nc = s[1];
        uint32_t i = s[2 + sysvHash(name) % nb];
        for (uint32_t guard = 0; i != 0 && guard <= nc; ++guard) {
            if (exported(m, i, name, out)) return true;
            size_t at = 2 + static_cast<size_t>(nb) + i;
            if (at >= s.size()) break;
            i = s[at];
        }
    }
    return false;
}

}  // namespace

uint64_t ElfModule::lookup(const char* name, uint64_t* size) const {
    SymE e;
    if (!findDefined(*this, name, &e)) return 0;
    if (size) *size = e.size;
    return (e.info & 0xf) == 6 ? e.value : base + e.value;
}

bool elfIdentify(const uint8_t* d, size_t n, ElfInfo* out, std::string* err) {
    if (n < 16 || memcmp(d, "\x7f" "ELF", 4) != 0) return fail(err, "not an ELF file");
    int cls = d[4];
    if (cls != 1 && cls != 2) return fail(err, "bad ELF class %d", cls);
    if (d[5] != 1) return fail(err, "only little endian ELF files are supported");
    if (d[6] != 1) return fail(err, "bad ELF identification version");
    size_t ehs = cls == 1 ? 52 : 64;
    if (n < ehs) return fail(err, "truncated ELF header");
    ElfInfo i;
    i.is64 = cls == 2;
    i.type = ld16(d + 16);
    i.machine = ld16(d + 18);
    if (ld32(d + 20) != 1) return fail(err, "bad ELF version");
    uint32_t ehsize;
    if (!i.is64) {
        i.entry = ld32(d + 24);
        i.phoff = ld32(d + 28);
        ehsize = ld16(d + 40);
        i.phentsize = ld16(d + 42);
        i.phnum = ld16(d + 44);
    } else {
        i.entry = ld64(d + 24);
        i.phoff = ld64(d + 32);
        ehsize = ld16(d + 52);
        i.phentsize = ld16(d + 54);
        i.phnum = ld16(d + 56);
    }
    if (i.type != 2 && i.type != 3) return fail(err, "unsupported ELF type %d (need ET_EXEC or ET_DYN)", i.type);
    if (ehsize < ehs) return fail(err, "bad ELF header size");
    if (i.phnum == 0) return fail(err, "no program headers");
    if (i.phentsize != (i.is64 ? 56u : 32u)) return fail(err, "bad program header entry size %u", i.phentsize);
    if (i.phoff > n || static_cast<uint64_t>(i.phnum) * i.phentsize > n - i.phoff) return fail(err, "program headers are outside the file");
    if (out) *out = i;
    return true;
}

struct ElfLoader::Parsed {
    ElfInfo info;
    std::vector<Phdr> ph;
    std::vector<Phdr> loads;
    Phdr dyn, tls, interp, relro, phdrSeg;
    bool hasDyn = false, hasTls = false, hasInterp = false, hasRelro = false, hasPhdr = false;
    uint64_t lo = 0, hi = 0;
    std::vector<uint32_t> needOff;
    uint64_t strtab = 0, strsz = 0, symtab = 0, syment = 16, hash = 0, gnuhash = 0;
    uint64_t rel = 0, relsz = 0, relent = 8, rela = 0, relasz = 0, relaent = 12, jmprel = 0, pltrelsz = 0, pltrel = 0;
    uint64_t init = 0, fini = 0, initArr = 0, initArrSz = 0, finiArr = 0, finiArrSz = 0, sonameOff = 0;
    bool hasStr = false, hasSoname = false;
    const uint8_t* relPtr = nullptr;
    const uint8_t* relaPtr = nullptr;
    const uint8_t* jmpPtr = nullptr;
};

ElfLoader::ElfLoader(GuestMem& mem, Resolver resolver, Options opts) : mem_(mem), resolver_(std::move(resolver)), opts_(opts) {}

ElfLoader::~ElfLoader() = default;

bool ElfLoader::parseDynamic(Parsed& p, const uint8_t* data, size_t size, ElfModule& m, std::string* err) {
    (void)size;
    const Phdr& d = p.dyn;
    const uint8_t* t = data + d.off;
    bool term = false;
    for (uint64_t i = 0; i + 8 <= d.filesz; i += 8) {
        int32_t tag = static_cast<int32_t>(ld32(t + i));
        uint32_t v = ld32(t + i + 4);
        if (tag == 0) {
            term = true;
            break;
        }
        switch (tag) {
            case 1:
                if (p.needOff.size() >= 256) return fail(err, "too many DT_NEEDED entries");
                p.needOff.push_back(v);
                break;
            case 2: p.pltrelsz = v; break;
            case 4: p.hash = v; break;
            case 5: p.strtab = v; p.hasStr = true; break;
            case 6: p.symtab = v; break;
            case 7: p.rela = v; break;
            case 8: p.relasz = v; break;
            case 9: p.relaent = v; break;
            case 10: p.strsz = v; break;
            case 11: p.syment = v; break;
            case 12: p.init = v; break;
            case 13: p.fini = v; break;
            case 14: p.sonameOff = v; p.hasSoname = true; break;
            case 17: p.rel = v; break;
            case 18: p.relsz = v; break;
            case 19: p.relent = v; break;
            case 20: p.pltrel = v; break;
            case 23: p.jmprel = v; break;
            case 25: p.initArr = v; break;
            case 26: p.finiArr = v; break;
            case 27: p.initArrSz = v; break;
            case 28: p.finiArrSz = v; break;
            case 0x6ffffef5: p.gnuhash = v; break;
            default: break;
        }
    }
    if (!term) return fail(err, "unterminated dynamic table");
    if (p.syment != 16) return fail(err, "bad DT_SYMENT %llu", static_cast<unsigned long long>(p.syment));
    if (p.relent != 8 || p.relaent != 12) return fail(err, "bad relocation entry size");
    if (p.pltrel != 0 && p.pltrel != 17 && p.pltrel != 7) return fail(err, "bad DT_PLTREL");
    if (p.relsz % 8 || p.relasz % 12 || p.pltrelsz % (p.pltrel == 7 ? 12 : 8)) return fail(err, "bad relocation table size");
    if (p.initArrSz % 4 || p.finiArrSz % 4) return fail(err, "bad init or fini array size");

    if (p.hasStr) {
        const uint8_t* s = p.strsz ? fileAt(p.loads, data, p.strtab, p.strsz) : nullptr;
        if (!s) return fail(err, "string table is outside the file");
        if (s[p.strsz - 1] != 0) return fail(err, "string table is not terminated");
        m.syms.str.assign(s, s + p.strsz);
    } else if (!p.needOff.empty() || p.hasSoname) {
        return fail(err, "dynamic strings are used without a string table");
    }
    for (uint32_t off : p.needOff) {
        const char* s = strAt(m.syms.str, off);
        if (!s || strlen(s) == 0 || strlen(s) > 255) return fail(err, "bad DT_NEEDED name");
        m.needed.push_back(s);
    }
    if (p.hasSoname) {
        const char* s = strAt(m.syms.str, p.sonameOff);
        if (!s || strlen(s) > 255) return fail(err, "bad DT_SONAME");
        m.soname = s;
    }

    uint32_t nsyms = 0;
    if (p.gnuhash) {
        const uint8_t* h = fileAt(p.loads, data, p.gnuhash, 16);
        if (!h) return fail(err, "GNU hash table is outside the file");
        uint32_t nb = ld32(h), so = ld32(h + 4), bs = ld32(h + 8);
        if (bs == 0 || (bs & (bs - 1)) || bs > kMaxSyms || nb > kMaxSyms || so > kMaxSyms) return fail(err, "bad GNU hash header");
        uint64_t fixed = 16 + 4ull * bs + 4ull * nb;
        const uint8_t* hb = fileAt(p.loads, data, p.gnuhash, fixed);
        if (!hb) return fail(err, "GNU hash table is outside the file");
        uint32_t maxSym = 0;
        for (uint32_t i = 0; i < nb; ++i) maxSym = std::max(maxSym, ld32(hb + 16 + 4ull * bs + 4ull * i));
        if (maxSym < so) {
            nsyms = so;
        } else {
            uint32_t i = maxSym;
            for (;;) {
                if (i >= kMaxSyms) return fail(err, "GNU hash chain is too long");
                const uint8_t* c = fileAt(p.loads, data, p.gnuhash + fixed + 4ull * (i - so), 4);
                if (!c) return fail(err, "GNU hash chain is outside the file");
                ++i;
                if (ld32(c) & 1) break;
            }
            nsyms = i;
        }
        uint64_t words = (fixed + 4ull * (nsyms - so)) / 4;
        const uint8_t* all = fileAt(p.loads, data, p.gnuhash, words * 4);
        if (!all) return fail(err, "GNU hash table is outside the file");
        m.syms.gnu.resize(words);
        for (uint64_t i = 0; i < words; ++i) m.syms.gnu[i] = ld32(all + 4 * i);
    }
    if (p.hash) {
        const uint8_t* h = fileAt(p.loads, data, p.hash, 8);
        if (!h) return fail(err, "hash table is outside the file");
        uint32_t nb = ld32(h), nc = ld32(h + 4);
        if (nb > kMaxSyms || nc > kMaxSyms) return fail(err, "bad hash table header");
        uint64_t words = 2ull + nb + nc;
        const uint8_t* all = fileAt(p.loads, data, p.hash, words * 4);
        if (!all) return fail(err, "hash table is outside the file");
        m.syms.sysv.resize(words);
        for (uint64_t i = 0; i < words; ++i) m.syms.sysv[i] = ld32(all + 4 * i);
        nsyms = std::max(nsyms, nc);
    }
    if (nsyms > 0) {
        const uint8_t* s = p.symtab ? fileAt(p.loads, data, p.symtab, 16ull * nsyms) : nullptr;
        if (!s) {
            m.syms.gnu.clear();
            m.syms.sysv.clear();
        } else {
            m.syms.sym.assign(s, s + 16ull * nsyms);
            m.syms.nsyms = nsyms;
        }
    }
    if (p.relsz && !(p.relPtr = fileAt(p.loads, data, p.rel, p.relsz))) return fail(err, "REL table is outside the file");
    if (p.relasz && !(p.relaPtr = fileAt(p.loads, data, p.rela, p.relasz))) return fail(err, "RELA table is outside the file");
    if (p.pltrelsz && !(p.jmpPtr = fileAt(p.loads, data, p.jmprel, p.pltrelsz))) return fail(err, "PLT relocation table is outside the file");
    return true;
}

bool ElfLoader::mapModule(Parsed& p, const uint8_t* data, size_t size, ElfModule& m, std::string* err) {
    if (size > opts_.maxFileSize) return fail(err, "file is too large");
    if (!elfIdentify(data, size, &p.info, err)) return false;
    readPhdrs(data, p.info, p.ph);
    if (p.info.is64) return fail(err, "ELF64 guests are not supported yet");
    if (p.info.machine != kEmArm) return fail(err, "unsupported ELF machine %d (only EM_ARM is supported)", p.info.machine);
    for (const Phdr& h : p.ph) {
        bool inFile = h.off <= size && h.filesz <= size - h.off;
        switch (h.type) {
            case kPtLoad:
                if (h.memsz == 0) break;
                if (h.filesz > h.memsz) return fail(err, "segment file size exceeds its memory size");
                if (!inFile) return fail(err, "segment is outside the file");
                if (h.align > 1 && (h.align & (h.align - 1))) return fail(err, "segment alignment is not a power of two");
                if (addOverflows(h.vaddr, h.memsz) || h.vaddr + h.memsz > k4G) return fail(err, "segment is outside the 32 bit address space");
                p.loads.push_back(h);
                break;
            case kPtDynamic:
                if (p.hasDyn) return fail(err, "more than one PT_DYNAMIC");
                if (!inFile) return fail(err, "dynamic table is outside the file");
                p.dyn = h;
                p.hasDyn = true;
                break;
            case kPtInterp:
                if (!inFile || h.filesz == 0 || h.filesz > 4096) return fail(err, "bad PT_INTERP");
                p.interp = h;
                p.hasInterp = true;
                break;
            case kPtTls:
                if (p.hasTls) return fail(err, "more than one PT_TLS");
                p.tls = h;
                p.hasTls = true;
                break;
            case kPtPhdr: p.phdrSeg = h; p.hasPhdr = true; break;
            case kPtRelro: p.relro = h; p.hasRelro = true; break;
            default: break;
        }
    }
    if (p.loads.empty()) return fail(err, "no loadable segments");
    std::sort(p.loads.begin(), p.loads.end(), [](const Phdr& a, const Phdr& b) { return a.vaddr < b.vaddr; });
    uint64_t maxEnd = 0;
    for (const Phdr& l : p.loads) {
        if (l.vaddr < maxEnd) return fail(err, "loadable segments overlap");
        maxEnd = l.vaddr + l.memsz;
    }
    p.lo = alignDown(p.loads.front().vaddr, kPage);
    p.hi = alignUp(maxEnd, kPage);
    if (p.hi > k4G) return fail(err, "segments end beyond the 32 bit address space");
    if (p.hi - p.lo > opts_.maxSpan) return fail(err, "module is too large");
    auto inSpan = [&](uint64_t a, uint64_t n) { return a >= p.lo && !addOverflows(a, n) && a + n <= p.hi; };

    if (p.hasInterp) {
        const char* s = reinterpret_cast<const char*>(data + p.interp.off);
        const void* z = memchr(s, 0, p.interp.filesz);
        if (!z || z == s) return fail(err, "PT_INTERP is not terminated");
        m.interp = s;
    }
    if (p.hasDyn && !parseDynamic(p, data, size, m, err)) return false;
    if (p.hasDyn && (!inSpan(p.dyn.vaddr, p.dyn.filesz))) return fail(err, "dynamic table is outside the module");
    if (p.initArrSz && !inSpan(p.initArr, p.initArrSz)) return fail(err, "init array is outside the module");
    if (p.finiArrSz && !inSpan(p.finiArr, p.finiArrSz)) return fail(err, "fini array is outside the module");
    if (p.init && !inSpan(p.init, 1)) return fail(err, "DT_INIT is outside the module");
    if (p.fini && !inSpan(p.fini, 1)) return fail(err, "DT_FINI is outside the module");
    if (p.info.entry == 0 ? p.info.type == 2 : !inSpan(p.info.entry, 1)) return fail(err, "entry point is outside the module");

    uint64_t tlsOff = 0;
    if (p.hasTls) {
        const Phdr& t = p.tls;
        if (t.filesz > t.memsz || t.memsz > kMaxTls) return fail(err, "bad PT_TLS size");
        if (t.align > 1 && ((t.align & (t.align - 1)) || t.align > 65536)) return fail(err, "bad PT_TLS alignment");
        if (t.filesz && !inSpan(t.vaddr, t.filesz)) return fail(err, "TLS image is outside the module");
        uint64_t a = std::max<uint64_t>(1, t.align);
        tlsOff = alignUp(tlsTotal_, a);
        if (tlsOff + t.memsz > kMaxTls) return fail(err, "TLS is too large");
    }

    uint64_t span = p.hi - p.lo;
    if (p.info.type == 2) {
        if (p.lo < GuestMem::kLowMin) return fail(err, "ET_EXEC segment is below the minimum guest address");
        for (const MemRegion& r : mem_.regions()) {
            if (r.start < p.hi && p.lo < r.start + r.len) return fail(err, "segment overlaps an existing mapping");
        }
        int64_t r = mem_.map(p.lo, span, PROT_READ | PROT_WRITE, true, m.name.c_str());
        if (r < 0) return fail(err, "cannot map the module (errno %d)", static_cast<int>(-r));
        m.base = 0;
    } else {
        int64_t r = mem_.map(0, span, PROT_READ | PROT_WRITE, false, m.name.c_str());
        if (r < 0) return fail(err, "cannot map the module (errno %d)", static_cast<int>(-r));
        m.base = static_cast<uint64_t>(r) - p.lo;
    }
    m.lo = m.base + p.lo;
    m.hi = m.base + p.hi;
    for (const Phdr& l : p.loads) {
        if (l.filesz && !mem_.write(m.base + l.vaddr, data + l.off, l.filesz)) {
            mem_.unmap(m.lo, span);
            m.lo = m.hi = 0;
            return fail(err, "cannot copy a segment");
        }
    }
    m.type = p.info.type;
    m.machine = p.info.machine;
    m.entry = p.info.entry ? m.base + p.info.entry : 0;
    m.phentsize = p.info.phentsize;
    m.phnum = p.info.phnum;
    m.phdr = 0;
    if (p.hasPhdr && inSpan(p.phdrSeg.vaddr, p.phdrSeg.memsz)) {
        m.phdr = m.base + p.phdrSeg.vaddr;
    } else {
        uint64_t bytes = static_cast<uint64_t>(p.info.phnum) * p.info.phentsize;
        for (const Phdr& l : p.loads) {
            if (p.info.phoff >= l.off && p.info.phoff + bytes <= l.off + l.filesz) m.phdr = m.base + l.vaddr + (p.info.phoff - l.off);
        }
    }
    if (p.hasDyn) m.dynamic = m.base + p.dyn.vaddr;
    if (p.hasTls) {
        m.hasTls = true;
        m.tlsImage = m.base + p.tls.vaddr;
        m.tlsFileSize = p.tls.filesz;
        m.tlsMemSize = p.tls.memsz;
        m.tlsAlign = std::max<uint64_t>(1, p.tls.align);
        m.tlsOffset = tlsOff;
        tlsTotal_ = tlsOff + p.tls.memsz;
    }
    m.initFunc = p.init ? m.base + p.init : 0;
    m.finiFunc = p.fini ? m.base + p.fini : 0;
    return true;
}

bool ElfLoader::relocTable(const uint8_t* tab, uint64_t bytes, bool rela, ElfModule& m, size_t root, std::string* err) {
    const uint64_t ent = rela ? 12 : 8;
    for (uint64_t off = 0; off + ent <= bytes; off += ent) {
        uint32_t roff = ld32(tab + off), info = ld32(tab + off + 4);
        uint32_t type = info & 0xff, sidx = info >> 8;
        if (type == 0) continue;
        uint64_t P = m.base + roff;
        if (P < m.lo || P + 4 > m.hi) return fail(err, "relocation target is outside %s", m.name.c_str());
        uint32_t A = 0;
        if (rela) A = ld32(tab + off + 8);
        else if (type != 20 && !mem_.read(P, &A, 4)) return fail(err, "cannot read a relocation target");

        uint64_t S = 0, symSize = 0, tpoff = m.tlsOffset, symValue = 0, modId = m.tlsModuleId;
        bool need = type == 2 || type == 3 || type == 21 || type == 22 || type == 17 || type == 18 || type == 19 || type == 20;
        if (need && sidx != 0) {
            SymE e;
            if (!symAt(m, sidx, &e)) return fail(err, "relocation symbol index %u is out of range in %s", sidx, m.name.c_str());
            const char* nm = strAt(m.syms.str, e.name);
            if (!nm) return fail(err, "bad symbol name offset in %s", m.name.c_str());
            const ElfModule* def = nullptr;
            SymE de;
            bool isTls = (e.info & 0xf) == 6;
            if (e.shndx != 0 && type != 20) {
                def = &m;
                de = e;
            } else {
                for (size_t i = root; i < mods_.size() && !def; ++i) {
                    const ElfModule* c = mods_[i].get();
                    if (type == 20 && c == &m) continue;
                    if (findDefined(*c, nm, &de)) def = c;
                }
            }
            if (!def) {
                if ((e.info >> 4) != 2 && !opts_.allowUnresolved) return fail(err, "unresolved symbol %s in %s", nm, m.name.c_str());
            } else {
                isTls = (de.info & 0xf) == 6;
                symValue = de.value;
                symSize = de.size;
                S = isTls ? de.value : def->base + de.value;
                tpoff = def->tlsOffset;
                modId = def->tlsModuleId;
            }
        }
        uint32_t V;
        switch (type) {
            case 2: case 21: case 22: V = static_cast<uint32_t>(S + A); break;
            case 3: V = static_cast<uint32_t>(S + A - P); break;
            case 23: V = static_cast<uint32_t>(m.base + A); break;
            case 17: V = static_cast<uint32_t>(modId); break;
            case 18: V = static_cast<uint32_t>(symValue + A); break;
            case 19: V = static_cast<uint32_t>(tpoff + symValue + A); break;
            case 20: {
                if (symSize > kMaxCopy || P + symSize > m.hi || (S == 0 && symSize)) return fail(err, "bad R_ARM_COPY in %s", m.name.c_str());
                std::vector<uint8_t> buf(symSize);
                if (symSize && (!mem_.read(S, buf.data(), symSize) || !mem_.write(P, buf.data(), symSize))) return fail(err, "cannot copy a symbol");
                continue;
            }
            default: return fail(err, "unsupported relocation type %u in %s", type, m.name.c_str());
        }
        if (!mem_.write(P, &V, 4)) return fail(err, "cannot write a relocation");
    }
    return true;
}

bool ElfLoader::relocate(Parsed& p, const uint8_t* data, ElfModule& m, size_t root, std::string* err) {
    (void)data;
    if (p.relPtr && !relocTable(p.relPtr, p.relsz, false, m, root, err)) return false;
    if (p.relaPtr && !relocTable(p.relaPtr, p.relasz, true, m, root, err)) return false;
    if (p.jmpPtr && !relocTable(p.jmpPtr, p.pltrelsz, p.pltrel == 7, m, root, err)) return false;
    return true;
}

bool ElfLoader::finish(Parsed& p, ElfModule& m, std::string* err) {
    auto readArray = [&](uint64_t vaddr, uint64_t bytes, std::vector<uint64_t>& out) {
        for (uint64_t i = 0; i < bytes; i += 4) {
            uint32_t w;
            if (!mem_.read(m.base + vaddr + i, &w, 4)) return false;
            if (w != 0 && w != 0xffffffffu) out.push_back(w);
        }
        return true;
    };
    if (!readArray(p.initArr, p.initArrSz, m.initArray) || !readArray(p.finiArr, p.finiArrSz, m.finiArray)) return fail(err, "cannot read init or fini array");

    size_t pages = static_cast<size_t>((p.hi - p.lo) / kPage);
    std::vector<uint8_t> fl(pages, 0);
    for (const Phdr& l : p.loads) {
        size_t a = static_cast<size_t>((alignDown(l.vaddr, kPage) - p.lo) / kPage);
        size_t b = static_cast<size_t>((alignUp(l.vaddr + l.memsz, kPage) - p.lo) / kPage);
        for (size_t i = a; i < b && i < pages; ++i) fl[i] |= static_cast<uint8_t>(l.flags & (kPfR | kPfW | kPfX));
    }
    if (p.hasRelro && p.relro.vaddr >= p.lo && !addOverflows(p.relro.vaddr, p.relro.memsz)) {
        uint64_t a = alignUp(p.relro.vaddr, kPage), b = alignDown(p.relro.vaddr + p.relro.memsz, kPage);
        for (uint64_t v = a; v < b && v < p.hi; v += kPage) fl[static_cast<size_t>((v - p.lo) / kPage)] = kPfR;
    }
    for (size_t i = 0; i < pages;) {
        size_t j = i;
        while (j < pages && fl[j] == fl[i]) ++j;
        int prot = ((fl[i] & kPfR) ? PROT_READ : 0) | ((fl[i] & kPfW) ? PROT_WRITE : 0) | ((fl[i] & kPfX) ? PROT_EXEC : 0);
        if (mem_.protect(m.lo + i * kPage, (j - i) * kPage, prot) != 0) return fail(err, "cannot set segment protection");
        i = j;
    }
    return true;
}

ElfModule* ElfLoader::loadRec(const uint8_t* data, size_t size, const std::string& name, std::string* err, uint32_t depth, size_t root) {
    Parsed p;
    auto mod = std::make_unique<ElfModule>();
    mod->name = name;
    if (!mapModule(p, data, size, *mod, err)) return nullptr;
    ElfModule* m = mod.get();
    mods_.push_back(std::move(mod));
    if (m->hasTls) m->tlsModuleId = static_cast<uint32_t>(mods_.size());
    for (const std::string& dn : m->needed) {
        ElfModule* have = find(dn);
        if (have) {
            m->deps.push_back(have);
            continue;
        }
        if (!resolver_) {
            fail(err, "missing dependency %s", dn.c_str());
            return nullptr;
        }
        if (depth + 1 > opts_.maxDepth || mods_.size() >= opts_.maxModules) {
            fail(err, "too many dependencies at %s", dn.c_str());
            return nullptr;
        }
        std::vector<uint8_t> bytes;
        if (!resolver_(dn, bytes)) {
            fail(err, "cannot find dependency %s", dn.c_str());
            return nullptr;
        }
        ElfModule* d = loadRec(bytes.data(), bytes.size(), dn, err, depth + 1, root);
        if (!d) return nullptr;
        m->deps.push_back(d);
    }
    if (!relocate(p, data, *m, root, err) || !finish(p, *m, err)) return nullptr;
    return m;
}

void ElfLoader::rollback(size_t mark) {
    while (mods_.size() > mark) {
        ElfModule& m = *mods_.back();
        if (m.hi > m.lo) mem_.unmap(m.lo, m.hi - m.lo);
        mods_.pop_back();
    }
}

ElfModule* ElfLoader::load(const uint8_t* data, size_t size, const std::string& name, std::string* err) {
    size_t mark = mods_.size();
    uint64_t tlsMark = tlsTotal_;
    ElfModule* m = loadRec(data, size, name, err, 0, mark);
    if (!m) {
        rollback(mark);
        tlsTotal_ = tlsMark;
    }
    return m;
}

ElfModule* ElfLoader::loadFile(const std::string& path, std::string* err) {
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) {
        fail(err, "cannot open %s", path.c_str());
        return nullptr;
    }
    std::vector<uint8_t> buf;
    uint8_t chunk[65536];
    size_t n;
    bool big = false;
    while ((n = fread(chunk, 1, sizeof chunk, f)) > 0) {
        if (buf.size() + n > opts_.maxFileSize) {
            big = true;
            break;
        }
        buf.insert(buf.end(), chunk, chunk + n);
    }
    fclose(f);
    if (big) {
        fail(err, "file is too large");
        return nullptr;
    }
    return load(buf.data(), buf.size(), path, err);
}

ElfModule* ElfLoader::find(const std::string& name) const {
    for (const auto& m : mods_) {
        if (m->name == name || (!m->soname.empty() && m->soname == name)) return m.get();
    }
    return nullptr;
}

uint64_t ElfLoader::lookup(const char* name, uint64_t* size) const {
    for (const auto& m : mods_) {
        uint64_t a = m->lookup(name, size);
        if (a) return a;
    }
    return 0;
}

namespace {
void postOrder(ElfModule* m, std::vector<ElfModule*>& out, std::vector<ElfModule*>& seen) {
    if (std::find(seen.begin(), seen.end(), m) != seen.end()) return;
    seen.push_back(m);
    for (ElfModule* d : m->deps) postOrder(d, out, seen);
    out.push_back(m);
}
}  // namespace

std::vector<uint64_t> ElfLoader::initOrder() const {
    std::vector<ElfModule*> order, seen;
    for (const auto& m : mods_) postOrder(m.get(), order, seen);
    std::vector<uint64_t> r;
    for (ElfModule* m : order) {
        if (m->initFunc) r.push_back(m->initFunc);
        r.insert(r.end(), m->initArray.begin(), m->initArray.end());
    }
    return r;
}

std::vector<uint64_t> ElfLoader::finiOrder() const {
    std::vector<ElfModule*> order, seen;
    for (const auto& m : mods_) postOrder(m.get(), order, seen);
    std::vector<uint64_t> r;
    for (auto it = order.rbegin(); it != order.rend(); ++it) {
        r.insert(r.end(), (*it)->finiArray.rbegin(), (*it)->finiArray.rend());
        if ((*it)->finiFunc) r.push_back((*it)->finiFunc);
    }
    return r;
}

}  // namespace vx
