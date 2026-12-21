#pragma once
struct AChoreographer;
typedef void (*AChoreographer_frameCallback)(long frameTimeNanos, void* data);

// The host has no display, so the stub keeps the posted callback and the stub looper fires it, which acts as a vsync
struct StubChoreographerState {
    AChoreographer_frameCallback callback = nullptr;
    void* data = nullptr;
};

inline StubChoreographerState& vine_stub_choreographer() {
    static thread_local StubChoreographerState state;
    return state;
}

inline AChoreographer* AChoreographer_getInstance() { return nullptr; }
inline void AChoreographer_postFrameCallback(AChoreographer*, AChoreographer_frameCallback cb, void* data) {
    vine_stub_choreographer().callback = cb;
    vine_stub_choreographer().data = data;
}
