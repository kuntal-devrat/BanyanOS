#include "../../display/frame_limiter.h"

#include <cstdio>
#include <cstdlib>

using vine::display::FrameLimiter;

static int g_checks = 0;
static int g_failed = 0;

#define CHECK(cond)                                                     \
    do {                                                                \
        ++g_checks;                                                     \
        if (!(cond)) {                                                  \
            ++g_failed;                                                 \
            printf("  FAIL line %d: %s\n", __LINE__, #cond);            \
        }                                                               \
    } while (0)

struct Run {
    int ticks;
    int drawn;
};

static Run simulate(int fps_cap, double display_hz, int seconds, int64_t jitter_ns = 0) {
    FrameLimiter limiter;
    limiter.set_fps(fps_cap);
    const double vsync_ns = 1e9 / display_hz;
    Run run{0, 0};
    srand(7);
    for (int i = 0; i < (int)(display_hz * seconds); ++i) {
        int64_t t = 1000000000LL + (int64_t)(i * vsync_ns);
        if (jitter_ns) t += (rand() % (2 * jitter_ns + 1)) - jitter_ns;
        ++run.ticks;
        if (limiter.allow(t)) ++run.drawn;
    }
    return run;
}

static bool near(int actual, int expected, int slack) { return abs(actual - expected) <= slack; }

int main() {
    printf("[frame limiter]\n");

    FrameLimiter off;
    CHECK(off.interval_ns() == 0);
    for (int i = 0; i < 100; ++i) CHECK(off.allow(i));
    CHECK(simulate(0, 60, 2).drawn == 120);

    CHECK(near(simulate(60, 60, 4).drawn, 240, 2));
    CHECK(near(simulate(30, 60, 4).drawn, 120, 2));
    CHECK(near(simulate(30, 120, 4).drawn, 120, 2));
    CHECK(near(simulate(60, 120, 4).drawn, 240, 2));
    CHECK(near(simulate(24, 90, 5).drawn, 120, 2));
    CHECK(near(simulate(45, 60, 4).drawn, 180, 3));
    CHECK(near(simulate(24, 60, 5).drawn, 120, 2));
    CHECK(near(simulate(120, 60, 2).drawn, 120, 0));

    CHECK(near(simulate(30, 60, 10, 1500000).drawn, 300, 6));
    CHECK(near(simulate(60, 60, 10, 1500000).drawn, 600, 12));

    FrameLimiter l;
    l.set_fps(30);
    CHECK(l.allow(1000000000));
    CHECK(!l.allow(1000000000 + 1000000));
    CHECK(!l.allow(1000000000 + 16000000));
    CHECK(l.allow(1000000000 + 33333333));
    CHECK(!l.allow(1000000000 + 34000000));

    l.reset();
    CHECK(l.allow(5000000000LL));
    CHECK(!l.allow(5000000000LL + 2000000));

    l.set_fps(30);
    CHECK(l.allow(10000000000LL));
    CHECK(l.allow(20000000000LL));
    CHECK(!l.allow(20000000000LL + 1000000));
    CHECK(l.allow(20000000000LL + 33333333));

    FrameLimiter back;
    back.set_fps(30);
    CHECK(back.allow(9000000000LL));
    CHECK(back.allow(1000000000LL));
    CHECK(!back.allow(1000000000LL + 5000000));

    FrameLimiter live;
    live.set_fps(30);
    CHECK(live.allow(100));
    live.set_fps(0);
    CHECK(live.allow(101));
    CHECK(live.allow(102));
    live.set_fps(30);
    CHECK(live.interval_ns() == 33333333);

    printf("\n%d checks, %d failed\n", g_checks, g_failed);
    return g_failed == 0 ? 0 : 1;
}
