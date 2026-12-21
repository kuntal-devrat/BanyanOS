#define _GNU_SOURCE
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

int ashmem_valid(int fd);
int ashmem_create_region(const char* name, size_t size);
int ashmem_set_prot_region(int fd, int prot);
int ashmem_pin_region(int fd, size_t offset, size_t len);
int ashmem_unpin_region(int fd, size_t offset, size_t len);
int ashmem_get_size_region(int fd);

static int g_checks = 0;
static int g_failed = 0;

#define CHECK(cond)                                                      \
    do {                                                                 \
        ++g_checks;                                                      \
        if (!(cond)) {                                                   \
            ++g_failed;                                                  \
            fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #cond);      \
        }                                                                \
    } while (0)

int main(void) {
    const size_t size = 8192;
    int fd = ashmem_create_region("vine-test-region", size);
    CHECK(fd >= 0);
    CHECK(ashmem_valid(fd) == 1);
    CHECK(ashmem_valid(0) == 0);
    CHECK(ashmem_valid(-1) == 0);
    CHECK(ashmem_get_size_region(fd) == (int)size);
    CHECK(ashmem_pin_region(fd, 0, 0) == 0);
    CHECK(ashmem_unpin_region(fd, 0, 0) == 0);

    char* a = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    char* b = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    CHECK(a != MAP_FAILED && b != MAP_FAILED);
    if (a != MAP_FAILED && b != MAP_FAILED) {
        strcpy(a, "shared through memfd");
        CHECK(strcmp(b, "shared through memfd") == 0);
        CHECK(a[size - 1] == 0);
    }

    int fd2 = ashmem_create_region(NULL, 0);
    CHECK(fd2 >= 0);
    CHECK(ashmem_get_size_region(fd2) == 0);

    int ro = ashmem_create_region("vine-readonly", 4096);
    CHECK(ro >= 0);
    CHECK(ashmem_set_prot_region(ro, PROT_READ) == 0);
    void* w = mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_SHARED, ro, 0);
    CHECK(w == MAP_FAILED && errno == EPERM);
    void* r = mmap(NULL, 4096, PROT_READ, MAP_SHARED, ro, 0);
    CHECK(r != MAP_FAILED);

    CHECK(ashmem_set_prot_region(-1, PROT_READ) == -1);
    CHECK(ashmem_get_size_region(-1) == -1);

    int rw = ashmem_create_region("vine-rw", 4096);
    CHECK(ashmem_set_prot_region(rw, PROT_READ | PROT_WRITE) == 0);

    printf("%d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
