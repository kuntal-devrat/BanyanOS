#pragma once
#include <functional>
#include <memory>
#include <string>

#include "cpu.h"
#include "syscall.h"

namespace vx {

struct CpuBackend {
    int elfMachine = 0;
    Isa isa = Isa::None;
    std::string name;
    std::function<std::unique_ptr<Cpu>()> makeCpu;
    std::function<std::unique_ptr<SyscallAbi>()> makeAbi;
};

void registerCpuBackend(CpuBackend backend);
const CpuBackend* findCpuBackend(int elfMachine);
void clearCpuBackends();

struct CpuBackendRegistrar {
    explicit CpuBackendRegistrar(CpuBackend backend) { registerCpuBackend(std::move(backend)); }
};

}  // namespace vx
