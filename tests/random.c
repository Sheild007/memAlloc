/* Long random sequences of malloc/free/realloc/aligned_alloc over 4000 slots.
 * Each block is filled with a pattern derived from its slot and checked before
 * it is freed or moved, so overlapping blocks or lost data are caught.
 * Usage: random [seed] [steps]   (the seed is printed so failures replay) */
#define _GNU_SOURCE
#include <malloc.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

extern int myalloc_check(int verbose);

#define SLOTS 4000

static uint64_t rng;
static uint64_t rnd(void)
{
    rng ^= rng >> 12;
    rng ^= rng << 25;
    rng ^= rng >> 27;
    return rng * 2685821657736338717ull;
}

static unsigned char *ptr[SLOTS];
static size_t len[SLOTS];
static unsigned char tag[SLOTS];

static size_t pick_size(void)
{
    unsigned r = rnd() % 100;
    if (r < 70)
        return 1 + rnd() % 256;
    if (r < 95)
        return 257 + rnd() % 8000;
    if (r < 99)
        return 8257 + rnd() % 100000;
    return 108257 + rnd() % 300000; /* crosses the mmap threshold */
}

static void fill(int s, size_t from)
{
    memset(ptr[s] + from, tag[s], len[s] - from);
}

static void verify(int s, size_t n, uint64_t step)
{
    for (size_t i = 0; i < n; i++) {
        if (ptr[s][i] != tag[s]) {
            fprintf(stderr, "step %llu: slot %d byte %zu corrupted\n",
                    (unsigned long long)step, s, i);
            exit(1);
        }
    }
}

int main(int argc, char **argv)
{
    uint64_t seed = argc > 1 ? strtoull(argv[1], NULL, 0) : (uint64_t)time(NULL);
    uint64_t steps = argc > 2 ? strtoull(argv[2], NULL, 0) : 400000;
    rng = seed * 0x9E3779B97F4A7C15ull | 1;
    printf("random: seed=%llu steps=%llu\n", (unsigned long long)seed,
           (unsigned long long)steps);

    for (uint64_t step = 0; step < steps; step++) {
        int s = rnd() % SLOTS;
        if (!ptr[s]) {
            size_t n = pick_size();
            if (rnd() % 8 == 0) {
                size_t al = (size_t)16 << (rnd() % 9);
                ptr[s] = aligned_alloc(al, n);
                if (ptr[s] && (uintptr_t)ptr[s] % al) {
                    fprintf(stderr, "step %llu: misaligned\n", (unsigned long long)step);
                    return 1;
                }
            } else {
                ptr[s] = malloc(n);
            }
            if (!ptr[s] || (uintptr_t)ptr[s] % 16 || malloc_usable_size(ptr[s]) < n) {
                fprintf(stderr, "step %llu: bad allocation of %zu\n",
                        (unsigned long long)step, n);
                return 1;
            }
            len[s] = n;
            tag[s] = (unsigned char)(s * 7 + step);
            fill(s, 0);
        } else if (rnd() % 10 < 6) {
            verify(s, len[s], step);
            free(ptr[s]);
            ptr[s] = NULL;
        } else {
            size_t n = pick_size();
            verify(s, len[s], step);
            unsigned char *q = realloc(ptr[s], n);
            if (!q) {
                fprintf(stderr, "step %llu: realloc failed\n", (unsigned long long)step);
                return 1;
            }
            ptr[s] = q;
            size_t keep = len[s] < n ? len[s] : n;
            verify(s, keep, step);
            len[s] = n;
            fill(s, 0);
        }
        if (step % 500 == 0 && myalloc_check(1) != 0) {
            fprintf(stderr, "step %llu: heap check failed (seed %llu)\n",
                    (unsigned long long)step, (unsigned long long)seed);
            return 1;
        }
    }
    for (int s = 0; s < SLOTS; s++) {
        if (ptr[s]) {
            verify(s, len[s], steps);
            free(ptr[s]);
        }
    }
    if (myalloc_check(1) != 0)
        return 1;
    printf("random: passed\n");
    return 0;
}
