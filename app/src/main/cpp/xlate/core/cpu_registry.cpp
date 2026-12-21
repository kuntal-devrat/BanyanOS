#include "cpu_registry.h"

#include <mutex>
#include <vector>

namespace vx {

namespace {
std::mutex& regMu() {
    static std::mutex m;
    return m;
}
std::vector<std::unique_ptr<CpuBackend>>& regList() {
    static std::vector<std::unique_ptr<CpuBackend>> l;
    return l;
}
}  // namespace

void registerCpuBackend(CpuBackend backend) {
    std::lock_guard<std::mutex> lk(regMu());
    auto& l = regList();
    for (auto& b : l) {
        if (b->elfMachine == backend.elfMachine) {
            *b = std::move(backend);
            return;
        }
    }
    l.push_back(std::make_unique<CpuBackend>(std::move(backend)));
}

const CpuBackend* findCpuBackend(int elfMachine) {
    std::lock_guard<std::mutex> lk(regMu());
    for (auto& b : regList()) {
        if (b->elfMachine == elfMachine) return b.get();
    }
    return nullptr;
}

void clearCpuBackends() {
    std::lock_guard<std::mutex> lk(regMu());
    regList().clear();
}

}  // namespace vx
