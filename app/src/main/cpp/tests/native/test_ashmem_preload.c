#include <stdio.h>
#include <stddef.h>
#include <unistd.h>

int ashmem_create_region(const char* name, size_t size);

int main(void) {
    int fd = ashmem_create_region("preload-check", 4096);
    if (fd < 0) {
        printf("preload did not take over: got %d\n", fd);
        return 1;
    }
    close(fd);
    printf("preload took over ashmem_create_region\n");
    return 0;
}
