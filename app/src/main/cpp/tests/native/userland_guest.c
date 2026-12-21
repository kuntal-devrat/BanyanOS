#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/auxv.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>

extern char **environ;
static volatile int got_usr1;

static void on_usr1(int s) {
    (void)s;
    got_usr1 = 1;
}

static void *set_value(void *arg) {
    *(int *)arg = 42;
    return arg;
}

static void *nap(void *arg) {
    (void)arg;
    sleep(1);
    return NULL;
}

static int mode_basic(void) {
    char exe[256] = {0};
    ssize_t n = readlink("/proc/self/exe", exe, sizeof exe - 1);
    printf("exe=%s random=%d clktck=%ld secure=%lu\n", n > 0 ? exe : "?", getauxval(AT_RANDOM) != 0, sysconf(_SC_CLK_TCK), getauxval(AT_SECURE));
    return 0;
}

static int mode_thread(void) {
    pthread_t t;
    int v = 0;
    if (pthread_create(&t, NULL, set_value, &v) || pthread_join(t, NULL)) return 1;
    printf("thread=%d\n", v);
    return v == 42 ? 0 : 1;
}

static int mode_signal(void) {
    signal(SIGUSR1, on_usr1);
    raise(SIGUSR1);
    printf("signal=%d\n", got_usr1);
    return got_usr1 ? 0 : 1;
}

static int mode_mmap(void) {
    size_t big = 3u << 20;
    char *p = mmap(NULL, 1 << 20, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (p == MAP_FAILED) return 1;
    memset(p, 7, 1 << 20);
    munmap(p, 1 << 20);
    char *h = malloc(big);
    if (!h) return 1;
    memset(h, 1, big);
    free(h);
    puts("mmap=ok");
    return 0;
}

static int mode_fork(void) {
    pid_t c = fork();
    if (c == 0) {
        puts("child");
        fflush(stdout);
        _exit(5);
    }
    int st = 0;
    waitpid(c, &st, 0);
    printf("fork=%d\n", WEXITSTATUS(st));
    return WEXITSTATUS(st) == 5 ? 0 : 1;
}

static int mode_spawn(void) {
    pid_t c;
    char *args[] = {"/bin/echo", "spawned", NULL};
    int rc = posix_spawn(&c, "/bin/echo", NULL, NULL, args, environ);
    int st = 0;
    if (rc == 0) waitpid(c, &st, 0);
    printf("spawn=%d status=%d\n", rc, WEXITSTATUS(st));
    return rc || WEXITSTATUS(st) ? 1 : 0;
}

static int mode_system(void) {
    int rc = system("echo from-system");
    printf("system=%d\n", rc);
    return rc;
}

static int mode_execself(int argc, char **argv) {
    if (argc > 2 && !strcmp(argv[2], "second")) {
        puts("execself=second");
        return 9;
    }
    pid_t c = fork();
    if (c == 0) {
        execl(argv[0], argv[0], "execself", "second", (char *)NULL);
        _exit(99);
    }
    int st = 0;
    waitpid(c, &st, 0);
    printf("execself=%d\n", WEXITSTATUS(st));
    return WEXITSTATUS(st) == 9 ? 0 : 1;
}

static int mode_cloexec(int argc, char **argv) {
    if (argc > 3) {
        int closed = atoi(argv[2]);
        int keep = atoi(argv[3]);
        int again = open("/dev/null", O_RDONLY);
        int keep_ok = fcntl(keep, F_GETFD) >= 0;
        printf("cloexec reused=%d keep=%d\n", again == closed, keep_ok);
        return again == closed && keep_ok ? 0 : 1;
    }
    int closed = open("/dev/null", O_RDONLY | O_CLOEXEC);
    int keep = open("/dev/null", O_RDONLY);
    char a[16], b[16];
    snprintf(a, sizeof a, "%d", closed);
    snprintf(b, sizeof b, "%d", keep);
    execl(argv[0], argv[0], "cloexec", a, b, (char *)NULL);
    return 2;
}

static int mode_threadexec(void) {
    pthread_t t;
    if (pthread_create(&t, NULL, nap, NULL)) return 1;
    execl("/bin/true", "true", (char *)NULL);
    printf("threadexec errno=%d\n", errno);
    return errno == ENOSYS ? 0 : 1;
}

static int mode_sigreset(int argc, char **argv) {
    if (argc > 2) {
        raise(SIGUSR1);
        puts("sigreset=survived");
        return 1;
    }
    signal(SIGUSR1, on_usr1);
    execl(argv[0], argv[0], "sigreset", "x", (char *)NULL);
    return 2;
}

static int mode_launch(int argc, char **argv) {
    sigset_t art;
    sigemptyset(&art);
    sigaddset(&art, SIGUSR1);
    sigaddset(&art, SIGQUIT);
    sigaddset(&art, SIGPIPE);
    sigprocmask(SIG_BLOCK, &art, NULL);
    if (argc < 3) return 64;
    execv(argv[2], argv + 2);
    return 127;
}

int main(int argc, char **argv) {
    const char *mode = argc > 1 ? argv[1] : "basic";
    if (!strcmp(mode, "basic")) return mode_basic();
    if (!strcmp(mode, "thread")) return mode_thread();
    if (!strcmp(mode, "signal")) return mode_signal();
    if (!strcmp(mode, "mmap")) return mode_mmap();
    if (!strcmp(mode, "fork")) return mode_fork();
    if (!strcmp(mode, "spawn")) return mode_spawn();
    if (!strcmp(mode, "system")) return mode_system();
    if (!strcmp(mode, "execself")) return mode_execself(argc, argv);
    if (!strcmp(mode, "cloexec")) return mode_cloexec(argc, argv);
    if (!strcmp(mode, "threadexec")) return mode_threadexec();
    if (!strcmp(mode, "sigreset")) return mode_sigreset(argc, argv);
    if (!strcmp(mode, "launch")) return mode_launch(argc, argv);
    fprintf(stderr, "unknown mode %s\n", mode);
    return 64;
}
