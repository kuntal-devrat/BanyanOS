#pragma once
#include "choreographer.h"

#include <chrono>
#include <thread>

struct ALooper { int unused = 0; };

inline ALooper* ALooper_prepare(int) {
    static ALooper looper;
    return &looper;
}

// Fires the pending Choreographer callback like a vsync would, and sleeps briefly so loops do not spin a core
inline int ALooper_pollOnce(int, int*, int*, void**) {
    auto& state = vine_stub_choreographer();
    if (state.callback) {
        static thread_local long fake_time_ns = 0;
        fake_time_ns += 16000000;
        auto cb = state.callback;
        void* data = state.data;
        state.callback = nullptr;
        cb(fake_time_ns, data);
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
    return 0;
}
inline void ALooper_wake(ALooper*) {}
