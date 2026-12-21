#include <cstdio>

#include "test_util.h"

std::atomic<int> g_checks{0};
std::atomic<int> g_failures{0};

int main(int argc, char** argv) {
    if (argc < 2) {
        fprintf(stderr, "usage: test_xlate <fixture dir>\n");
        return 64;
    }
    std::string dir = argv[1];
    vxtest::runCoreTests();
    vxtest::runStartFrameTest(dir);
    vxtest::runElfTests(dir);
    vxtest::runA32Tests(dir);
    printf("xlate tests: %d checks, %d failures\n", g_checks.load(), g_failures.load());
    return g_failures.load() ? 1 : 0;
}
