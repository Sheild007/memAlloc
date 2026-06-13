/* One small test per rule in plan.md: the API table, splitting, merging,
 * mapped blocks and the heap checker itself. Linked against libmyalloc.so,
 * so malloc/free here are ours. */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <malloc.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

extern int myalloc_check(int verbose);

/* volatile so the compiler can't warn about (or fold away) deliberately absurd sizes */
static volatile size_t huge = SIZE_MAX;
static int failures;
#define CHECK(c)                                                          \
    do {                                                                  \
        if (!(c)) {                                                       \
            failures++;                                                   \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);  \
        }                                                                 \
    } while (0)
#define HEALTHY() CHECK(myalloc_check(1) == 0)

/* Reads VmRSS without malloc/stdio so the measurement doesn't disturb itself. */
static long rss_kib(void)
{
    char buf[4096];
    int fd = open("/proc/self/status", O_RDONLY);
    ssize_t n = read(fd, buf, sizeof buf - 1);
    close(fd);
    if (n <= 0)
        return -1;
    buf[n] = 0;
    char *p = strstr(buf, "VmRSS:");
    return p ? strtol(p + 6, NULL, 10) : -1;
}

static void test_alignment(void)
{
    void *p[512];
    for (size_t i = 0; i < 512; i++) {
        p[i] = malloc(i * 9 + 1);
        CHECK(p[i] && (uintptr_t)p[i] % 16 == 0);
    }
    for (size_t i = 0; i < 512; i++)
        free(p[i]);
    HEALTHY();
}

static void test_merge_all_orders(void)
{
    static const int perms[6][3] = {{0, 1, 2}, {0, 2, 1}, {1, 0, 2},
                                    {1, 2, 0}, {2, 0, 1}, {2, 1, 0}};
    for (int k = 0; k < 6; k++) {
        void *g1 = malloc(16);
        char *x[3];
        for (int i = 0; i < 3; i++)
            x[i] = malloc(100); /* 112-byte blocks */
        void *g2 = malloc(16);
        CHECK(x[1] == x[0] + 112 && x[2] == x[1] + 112);
        for (int i = 0; i < 3; i++)
            free(x[perms[k][i]]);
        HEALTHY(); /* includes "no two free blocks adjacent" */
        /* One merged 336-byte block has 328 usable bytes and starts at x[0]. */
        void *big = malloc(3 * 112 - 8);
        CHECK(big == x[0]);
        free(big);
        free(g1);
        free(g2);
    }
    HEALTHY();
}

static void test_reuse_and_split(void)
{
    void *a = malloc(16);
    void *p = malloc(100);
    void *g = malloc(16);
    free(p);
    void *q = malloc(100);
    CHECK(q == p);
    free(q);
    free(a);
    free(g);

    char *big = malloc(1000);
    void *guard = malloc(16);
    free(big);
    char *s1 = malloc(100), *s2 = malloc(100);
    CHECK(s1 >= big && s1 < big + 1000);
    CHECK(s2 >= big && s2 < big + 1000);
    free(s1);
    free(s2);
    free(guard);
    HEALTHY();
}

static void test_edge_cases(void)
{
    void *z1 = malloc(0), *z2 = malloc(0);
    CHECK(z1 && z2 && z1 != z2);
    free(z1);
    free(z2);

    errno = 0;
    CHECK(malloc(huge) == NULL && errno == ENOMEM);
    errno = 0;
    CHECK(malloc(huge >> 1) == NULL && errno == ENOMEM);
    errno = 0;
    CHECK(malloc(huge - 8) == NULL && errno == ENOMEM);

    errno = 1234;
    free(NULL);
    CHECK(errno == 1234);
    void *m = malloc(1 << 20);
    errno = 1234;
    free(m); /* goes through munmap */
    CHECK(errno == 1234);

    char *c = malloc(4096);
    memset(c, 0xAB, 4096);
    free(c);
    c = calloc(512, 8); /* likely reuses the dirty block */
    int zero = 1;
    for (int i = 0; i < 4096; i++)
        zero &= c[i] == 0;
    CHECK(zero);
    free(c);
    errno = 0;
    CHECK(calloc(huge / 2, 3) == NULL && errno == ENOMEM);
    char *cm = calloc(1, 4 << 20); /* mapped path skips memset */
    CHECK(cm && cm[0] == 0 && cm[(4 << 20) - 1] == 0);
    free(cm);
    HEALTHY();
}

static void test_realloc(void)
{
    char *p = realloc(NULL, 50);
    CHECK(p != NULL);
    memset(p, 7, 50);
    p = realloc(p, 5000);
    int ok = 1;
    for (int i = 0; i < 50; i++)
        ok &= p[i] == 7;
    CHECK(ok);
    p = realloc(p, 20);
    ok = 1;
    for (int i = 0; i < 20; i++)
        ok &= p[i] == 7;
    CHECK(ok);
    p = realloc(p, 1 << 20);
    ok = 1;
    for (int i = 0; i < 20; i++)
        ok &= p[i] == 7;
    CHECK(ok);
    p = realloc(p, 100);
    ok = 1;
    for (int i = 0; i < 20; i++)
        ok &= p[i] == 7;
    CHECK(ok);
    CHECK(realloc(p, 0) == NULL);

    char *q = malloc(64);
    memset(q, 9, 64);
    errno = 0;
    CHECK(realloc(q, huge) == NULL && errno == ENOMEM);
    ok = 1;
    for (int i = 0; i < 64; i++)
        ok &= q[i] == 9;
    CHECK(ok);
    free(q);

    char *a = malloc(100), *b = malloc(100), *g = malloc(16);
    free(b);
    char *a2 = realloc(a, 200);
    CHECK(a2 == a);
    free(a2);
    free(g);
    HEALTHY();
}

static void test_aligned(void)
{
    void *p;
    CHECK(posix_memalign(&p, 3, 10) == EINVAL);
    CHECK(posix_memalign(&p, 4, 10) == EINVAL); /* power of 2, not multiple of 8 */
    CHECK(posix_memalign(&p, 0, 10) == EINVAL);
    CHECK(posix_memalign(&p, 8, 10) == 0 && (uintptr_t)p % 8 == 0);
    free(p);
    CHECK(posix_memalign(&p, (size_t)1 << 40, 10) == ENOMEM);
    CHECK(posix_memalign(&p, 64, huge) == ENOMEM);

    for (size_t al = 16; al <= (1 << 20); al <<= 1) {
        size_t sizes[] = {1, 24, 100, 5000, 200000};
        for (int i = 0; i < 5; i++) {
            char *a = aligned_alloc(al, sizes[i]);
            char *b = memalign(al, sizes[i]);
            CHECK(a && (uintptr_t)a % al == 0 && malloc_usable_size(a) >= sizes[i]);
            CHECK(b && (uintptr_t)b % al == 0);
            memset(a, 1, sizes[i]); /* whole block is really ours */
            memset(b, 2, sizes[i]);
            free(a);
            free(b);
        }
        HEALTHY();
    }
    errno = 0;
    CHECK(aligned_alloc(24, 10) == NULL && errno == EINVAL);
    errno = 0;
    CHECK(aligned_alloc(0, 10) == NULL && errno == EINVAL);

    long page = sysconf(_SC_PAGESIZE);
    char *v = valloc(10), *pv = pvalloc(10);
    CHECK((uintptr_t)v % page == 0 && (uintptr_t)pv % page == 0);
    CHECK(malloc_usable_size(pv) >= (size_t)page);
    free(v);
    free(pv);
    errno = 0;
    CHECK(reallocarray(NULL, huge / 2, 4) == NULL && errno == ENOMEM);
    HEALTHY();
}

static void test_usable_size(void)
{
    CHECK(malloc_usable_size(NULL) == 0);
    for (size_t n = 0; n < 3000; n += 7) {
        void *p = malloc(n);
        CHECK(malloc_usable_size(p) >= n);
        free(p);
    }
    void *m = malloc(1 << 20);
    CHECK(malloc_usable_size(m) >= (1 << 20));
    free(m);
}

static void test_mapped_returns_memory(void)
{
    size_t len = 100u << 20;
    char *p = malloc(len);
    CHECK(p != NULL);
    memset(p, 1, len);
    long before = rss_kib();
    free(p);
    long after = rss_kib();
    CHECK(before - after > 90 * 1024);
}

static void test_checker_detects_corruption(void)
{
    char *p = malloc(100);
    char *q = malloc(100);
    HEALTHY();
    size_t *h = (size_t *)(q - 8);
    size_t saved = *h;
    *h ^= 2; /* flip PREV_USED on a used block */
    CHECK(myalloc_check(0) > 0);
    *h = saved;
    HEALTHY();
    free(p);
    free(q);
}

static void test_double_free_aborts(void)
{
    void *p = malloc(100);
    void *g = malloc(16);
    free(p);
    fflush(NULL);
    pid_t pid = fork();
    if (pid == 0) {
        freopen("/dev/null", "w", stderr);
        free(p);
        _exit(0);
    }
    int st = 0;
    waitpid(pid, &st, 0);
    CHECK(WIFSIGNALED(st) && WTERMSIG(st) == SIGABRT);
    free(g);
}

int main(void)
{
    test_alignment();
    test_merge_all_orders();
    test_reuse_and_split();
    test_edge_cases();
    test_realloc();
    test_aligned();
    test_usable_size();
    test_mapped_returns_memory();
    test_checker_detects_corruption();
    test_double_free_aborts();
    HEALTHY();
    printf(failures ? "unit: %d FAILED\n" : "unit: all passed\n", failures);
    return failures != 0;
}
