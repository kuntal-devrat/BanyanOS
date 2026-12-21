#pragma once
#include <csetjmp>
#include <cstdint>

namespace vx {

struct FaultCatcher {
    sigjmp_buf jb;
    uint64_t addr = 0;
    int sig = 0;
    FaultCatcher* prev = nullptr;
};

bool installFaultHandler();
FaultCatcher*& faultCatcherSlot();

}  // namespace vx
