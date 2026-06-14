/* 8 threads allocating at once, while the main thread keeps forking.
 * The forks check the pthread_atfork handlers: without them a child can start
 * with the heap lock held by a worker that doesn't exist in the child. */
#define _GNU_SOURCE
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

extern int myalloc_check(int verbose);

#define NTHREADS 8
#define SLOTS 256
#define ITERS 200000

static int stop;
static int bad;

static void *worker(void *arg)
{
    uintptr_t id = (uintptr_t)arg;
    uint64_t r = id * 0x9E3779B97F4A7C15ull | 1;
    unsigned char *ptr[SLOTS] = {0};
    size_t len[SLOTS] = {0};
    for (int i = 0; i < ITERS; i++) {
        r ^= r >> 12; r ^= r << 25; r ^= r >> 27;
        int s = (r >> 8) % SLOTS;
        unsigned char tag = (unsigned char)(id * 31 + s);
        if (ptr[s]) {
            for (size_t j = 0; j < len[s]; j++) {
                if (ptr[s][j] != tag) {
                    __atomic_store_n(&bad, 1, __ATOMIC_RELAXED);
                    return NULL;
                }
            }
            free(ptr[s]);
            ptr[s] = NULL;
        } else {
            len[s] = 1 + (r >> 20) % (i % 50 == 0 ? 200000 : 600);
            ptr[s] = malloc(len[s]);
            memset(ptr[s], tag, len[s]);
        }
    }
    for (int s = 0; s < SLOTS; s++)
        free(ptr[s]);
    return NULL;
}

static void *stopper(void *arg)
{
    pthread_t *t = arg;
    for (int i = 0; i < NTHREADS; i++)
        pthread_join(t[i], NULL);
    __atomic_store_n(&stop, 1, __ATOMIC_RELEASE);
    return NULL;
}

int main(void)
{
    alarm(120); /* a deadlocked child would otherwise hang the suite */
    pthread_t t[NTHREADS], joiner;
    for (uintptr_t i = 0; i < NTHREADS; i++)
        pthread_create(&t[i], NULL, worker, (void *)(i + 1));
    pthread_create(&joiner, NULL, stopper, t);

    int forks = 0;
    while (!__atomic_load_n(&stop, __ATOMIC_ACQUIRE)) {
        pid_t pid = fork();
        if (pid == 0) {
            for (int i = 0; i < 2000; i++)
                free(malloc(1 + i % 500));
            _exit(0);
        }
        int st;
        waitpid(pid, &st, 0);
        if (!WIFEXITED(st) || WEXITSTATUS(st) != 0) {
            fprintf(stderr, "threads: forked child failed\n");
            return 1;
        }
        forks++;
    }
    pthread_join(joiner, NULL);

    if (bad || myalloc_check(1) != 0) {
        fprintf(stderr, "threads: FAILED\n");
        return 1;
    }
    printf("threads: passed (%d forks during the run)\n", forks);
    return 0;
}
