#pragma once
#include <atomic>
#include <map>
#include <mutex>
#include <string>

#include "../core/cpu.h"
#include "../core/cpu_registry.h"
#include "../core/elf_loader.h"
#include "../core/process.h"

namespace vx {

// Architectural state of one ARM thread, kept apart so it can be saved and restored as a block
struct A32Regs {
    uint32_t r[16] = {};  // r[15] holds the address of the next instruction
    uint32_t n = 0, z = 0, c = 0, v = 0, q = 0, ge = 0;
    uint32_t thumb = 0;
    uint32_t itState = 0;
    uint32_t tpidrurw = 0;
    uint32_t curPc = 0;
    uint32_t exAddr = 0;
    uint32_t exSize = 0;
    uint64_t exVal = 0;
    uint32_t faultAddr = 0;
    uint32_t lastInsn = 0;
};

struct A32Context : CpuContext {
    A32Regs st;
    uint32_t tlsReg = 0;

    int regCount() const override { return 16; }
    uint64_t reg(int i) const override { return st.r[i & 15]; }
    void setReg(int i, uint64_t v) override { st.r[i & 15] = static_cast<uint32_t>(v); }
    uint64_t pc() const override { return st.r[15]; }
    void setPc(uint64_t v) override;
    uint64_t sp() const override { return st.r[13]; }
    void setSp(uint64_t v) override { st.r[13] = static_cast<uint32_t>(v); }
};

enum class Exec { Ok, Undef, Svc, Bkpt, Align };

// Runs one ARM state instruction, the caller has already set curPc and advanced r[15] to the next instruction
Exec a32ExecArm(A32Context& x, uint32_t insn);

// Branch to an address using the interworking rule (bit 0 selects Thumb)
void a32Interwork(A32Regs& s, uint32_t target);

std::unique_ptr<Cpu> makeA32Cpu();
void registerA32Backend();

}  // namespace vx
