/* Public malloc API: argument checking, the lock, and the choice between the
 * sbrk heap and mmap. Semantics follow malloc(3) / posix_memalign(3). */
#include <errno.h>
#include <malloc.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "block.h"

#define EXPORT __attribute__((visibility("default")))

/* One lock around the whole heap path is enough for version 1. Mapped blocks
 * never touch shared state, so they skip it. */
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static int atfork_registered;

/* A child must not inherit the lock held by a thread that no longer exists,
 * so fork takes it first and both sides release it. */
static void fork_prepare(void) { pthread_mutex_lock(&lock); }
static void fork_after(void) { pthread_mutex_unlock(&lock); }

/* Must run WITHOUT the lock: pthread_atfork may itself call malloc. The flag
 * is set first so that recursive call sees it as done instead of looping. */
static void ensure_init(void)
{
    if (__atomic_exchange_n(&atfork_registered, 1, __ATOMIC_ACQ_REL))
        return;
    pthread_atfork(fork_prepare, fork_after, fork_after);
}

static int is_pow2(size_t x) { return x && !(x & (x - 1)); }

/* al: power of two >= ALIGN. */
static void *alloc(size_t n, size_t al)
{
    if (n > MAX_REQ || al > MAX_REQ || n + al > MAX_REQ) {
        errno = ENOMEM;
        return NULL;
    }
    ensure_init();
    void *p;
    if (n >= MMAP_THRESHOLD || (al > ALIGN && n + al >= MMAP_THRESHOLD)) {
        p = map_alloc(n, al);
    } else {
        pthread_mutex_lock(&lock);
        p = al > ALIGN ? heap_alloc_aligned(n, al) : heap_alloc(n);
        pthread_mutex_unlock(&lock);
    }
    if (!p)
        errno = ENOMEM;
    return p;
}

EXPORT void *malloc(size_t n) { return alloc(n, ALIGN); }

EXPORT void free(void *p)
{
    if (!p)
        return;
    int saved = errno; /* munmap may change errno; free must not */
    block *b = hdr_of(p);
    if (b->head & MAPPED) {
        map_free(b);
    } else {
        pthread_mutex_lock(&lock);
        heap_free(b);
        pthread_mutex_unlock(&lock);
    }
    errno = saved;
}

EXPORT void *calloc(size_t a, size_t b)
{
    size_t n;
    if (__builtin_mul_overflow(a, b, &n)) {
        errno = ENOMEM;
        return NULL;
    }
    void *p = alloc(n, ALIGN);
    /* Fresh mappings are already zero, and zeroing 100 MiB would touch every page. */
    if (p && !(hdr_of(p)->head & MAPPED))
        memset(p, 0, n);
    return p;
}

EXPORT void *realloc(void *p, size_t n)
{
    if (!p)
        return malloc(n);
    if (n == 0) {
        free(p);
        return NULL;
    }
    if (n > MAX_REQ) {
        errno = ENOMEM;
        return NULL;
    }
    block *b = hdr_of(p);
    if (b->head & MAPPED) {
        /* Keep a mapping only if it is still mostly used; otherwise a big
         * shrink would hold on to pages the kernel could have back. */
        if (n <= bsize(b) && n >= bsize(b) / 2 && n >= MMAP_THRESHOLD)
            return p;
    } else {
        pthread_mutex_lock(&lock);
        int ok = heap_resize(b, n);
        pthread_mutex_unlock(&lock);
        if (ok)
            return p;
    }
    void *q = malloc(n);
    if (!q)
        return NULL;
    size_t old = usable(b);
    memcpy(q, p, old < n ? old : n);
    free(p);
    return q;
}

EXPORT void *reallocarray(void *p, size_t a, size_t b)
{
    size_t n;
    if (__builtin_mul_overflow(a, b, &n)) {
        errno = ENOMEM;
        return NULL;
    }
    return realloc(p, n);
}

EXPORT int posix_memalign(void **out, size_t al, size_t n)
{
    if (al % sizeof(void *) || !is_pow2(al))
        return EINVAL;
    int saved = errno; /* posix_memalign reports through its return value only */
    void *p = alloc(n, al < ALIGN ? ALIGN : al);
    errno = saved;
    if (!p)
        return ENOMEM;
    *out = p;
    return 0;
}

EXPORT void *aligned_alloc(size_t al, size_t n)
{
    if (!is_pow2(al)) {
        errno = EINVAL;
        return NULL;
    }
    return alloc(n, al < ALIGN ? ALIGN : al);
}

EXPORT void *memalign(size_t al, size_t n) { return aligned_alloc(al, n); }

/* glibc's own valloc/pvalloc use glibc's internal heap, so a program calling
 * them under LD_PRELOAD would hand us pointers we did not make. */
EXPORT void *valloc(size_t n) { return alloc(n, (size_t)sysconf(_SC_PAGESIZE)); }

EXPORT void *pvalloc(size_t n)
{
    size_t page = (size_t)sysconf(_SC_PAGESIZE);
    if (n > MAX_REQ) {
        errno = ENOMEM;
        return NULL;
    }
    return alloc((n + page - 1) & ~(page - 1), page);
}

EXPORT size_t malloc_usable_size(void *p)
{
    return p ? usable(hdr_of(p)) : 0;
}

/* Test hook: returns the number of heap-rule violations (0 = healthy). */
EXPORT int myalloc_check(int verbose)
{
    pthread_mutex_lock(&lock);
    int e = heap_check(verbose);
    pthread_mutex_unlock(&lock);
    return e;
}
