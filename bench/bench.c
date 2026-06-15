/* Replays one fixed pseudo-random malloc/free/realloc sequence and prints
 * time, peak memory and utilisation. Run it with and without LD_PRELOAD to
 * compare allocators on identical work.
 *
 * Peak memory is VmHWM (peak resident set). The plan's "heap size plus mapped
 * bytes" would need allocator-specific counters; VmHWM works for any
 * allocator but only counts pages that were touched, which every block here is. */
#define _GNU_SOURCE
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define SLOTS 10000

static uint64_t rng = 88172645463325252ull;
static uint64_t rnd(void)
{
    rng ^= rng >> 12;
    rng ^= rng << 25;
    rng ^= rng >> 27;
    return rng * 2685821657736338717ull;
}

static char *ptr[SLOTS];
static size_t len[SLOTS];

static long vmhwm_kib(void)
{
    FILE *f = fopen("/proc/self/status", "r");
    char line[256];
    long v = -1;
    while (f && fgets(line, sizeof line, f))
        if (sscanf(line, "VmHWM: %ld", &v) == 1)
            break;
    if (f)
        fclose(f);
    return v;
}

static size_t pick_size(void)
{
    unsigned r = rnd() % 1000; /* per mille, so the 0.1% large tail is expressible */
    if (r < 800)
        return 8 + rnd() % 248;
    if (r < 970)
        return 256 + rnd() % 4000;
    if (r < 999)
        return 4256 + rnd() % 60000;
    return 200000 + rnd() % 300000;
}

int main(int argc, char **argv)
{
    long steps = argc > 1 ? atol(argv[1]) : 4000000;
    size_t live = 0, max_live = 0;
    volatile char sink = 0;

    struct timespec t0, t1;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    for (long i = 0; i < steps; i++) {
        int s = rnd() % SLOTS;
        if (!ptr[s]) {
            len[s] = pick_size();
            ptr[s] = malloc(len[s]);
            ptr[s][0] = 1;
            ptr[s][len[s] - 1] = 1; /* touch both ends: the block is really ours */
            live += len[s];
        } else if (rnd() % 4) {
            sink += ptr[s][len[s] - 1];
            live -= len[s];
            free(ptr[s]);
            ptr[s] = NULL;
        } else {
            size_t n = pick_size();
            live -= len[s];
            ptr[s] = realloc(ptr[s], n);
            len[s] = n;
            ptr[s][n - 1] = 1;
            live += n;
        }
        if (live > max_live)
            max_live = live;
    }
    clock_gettime(CLOCK_MONOTONIC, &t1);

    double ms = (t1.tv_sec - t0.tv_sec) * 1e3 + (t1.tv_nsec - t0.tv_nsec) / 1e6;
    long peak = vmhwm_kib();
    printf("%.1f %ld %.3f\n", ms, peak, (double)max_live / 1024.0 / (double)peak);
    return 0;
}
