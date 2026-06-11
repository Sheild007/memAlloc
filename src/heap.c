/* The sbrk heap: free lists, splitting, merging and growth.
 * Every function here assumes the caller holds the heap lock. */
#include <stdlib.h>
#include <unistd.h>

#include "block.h"

block *bins[NBINS];
segment segs[MAX_SEGS];
int nsegs;

/* Doubling classes are searched for best fit among only this many blocks.
 * It bounds malloc's time on long lists; chosen to match plan.md. */
#define SEARCH_CAP 32

static void die(const char *msg, size_t len)
{
    /* write(2), not stdio: stdio may allocate, and we hold the lock. */
    if (write(2, msg, len) < 0) { /* nothing useful left to do */ }
    abort();
}

int bin_of(size_t s)
{
    if (s <= 512)
        return (int)((s - MIN_BLOCK) / ALIGN);
    /* s-1 so an exact power of two stays in the class below it:
     * 513..1024 -> k=10 -> bin 31, 1025..2048 -> bin 32, ... */
    int k = 64 - __builtin_clzl(s - 1);
    int i = EXACT_BINS + k - 10;
    return i < NBINS ? i : NBINS - 1;
}

static void push(block *b)
{
    int i = bin_of(bsize(b));
    b->prev = NULL;
    b->next = bins[i];
    if (bins[i])
        bins[i]->prev = b;
    bins[i] = b;
}

/* Load-bearing: bin_of(bsize(b)) picks the list head to patch, so the size
 * must still be the one the block was pushed with. Unlink BEFORE resizing. */
static void unlink_block(block *b)
{
    if (b->prev)
        b->prev->next = b->next;
    else
        bins[bin_of(bsize(b))] = b->next;
    if (b->next)
        b->next->prev = b->prev;
}

/* Merges free neighbours into b (which must already be marked free, i.e. its
 * USED bit clear) and writes the footer. Returns the merged block, not yet on
 * any list. Neighbours are unlinked before their size is used. */
static block *coalesce(block *b)
{
    size_t s = bsize(b);
    block *n = nextb(b);
    if (!(n->head & USED)) {
        unlink_block(n);
        s += bsize(n);
    }
    if (!(b->head & PREV_USED)) {
        size_t before = *(size_t *)((char *)b - HDR);
        b = (block *)((char *)b - before);
        unlink_block(b);
        s += before;
    }
    b->head = s | (b->head & PREV_USED);
    *(size_t *)((char *)b + s - HDR) = s;
    nextb(b)->head &= ~(size_t)PREV_USED;
    return b;
}

/* Why this ordering is correct: every class above the one s falls in holds
 * only blocks >= s (class k covers (2^(k-1), 2^k]), and exact classes hold
 * one size. So only the doubling class containing s needs a size check. */
static block *find_fit(size_t s)
{
    int c = bin_of(s);
    for (int i = c; i < NBINS; i++) {
        block *b = bins[i];
        if (!b)
            continue;
        if (i == c && c >= EXACT_BINS) {
            block *best = NULL;
            int seen = 0;
            for (; b && seen < SEARCH_CAP; b = b->next, seen++) {
                if (bsize(b) >= s && (!best || bsize(b) < bsize(best)))
                    best = b;
                if (best && bsize(best) == s)
                    break;
            }
            if (!best)
                continue;
            b = best;
        }
        unlink_block(b);
        return b;
    }
    return NULL;
}

/* b is marked USED and bigger than needed: keep s bytes, free the rest if the
 * rest can stand as a block (>= MIN_BLOCK), else keep the slack. */
static void trim(block *b, size_t s)
{
    size_t rest = bsize(b) - s;
    if (rest < MIN_BLOCK)
        return;
    b->head = s | USED | (b->head & PREV_USED);
    block *r = nextb(b);
    r->head = rest | PREV_USED;
    push(coalesce(r));
}

/* Returns 0 on success. Asks sbrk for generously more than s (see below) and
 * either extends the last segment or, if something else moved the break,
 * starts a new one. */
static int grow(size_t s)
{
    /* 4*ALIGN of slack: a fresh segment can lose up to 15 bytes aligning its
     * start, 15 aligning its end, and 8 to the epilogue; it must still hold s. */
    size_t incr = (s + 4 * ALIGN + GROW_STEP - 1) & ~(size_t)(GROW_STEP - 1);
    char *old_end = nsegs ? (char *)segs[nsegs - 1].epi + HDR : NULL;
    char *p = sbrk((intptr_t)incr);
    if (p == (char *)-1)
        return -1;

    if (p == old_end) {
        /* The old epilogue becomes the new block's header; a new epilogue
         * goes at the end. PREV_USED is inherited from the old epilogue. */
        segment *g = &segs[nsegs - 1];
        block *b = g->epi;
        b->head = incr | (b->head & PREV_USED);
        g->epi = (block *)((char *)b + incr);
        g->epi->head = USED;
        push(coalesce(b));
        return 0;
    }

    if (nsegs == MAX_SEGS)
        return -1; /* leaks this sbrk; only reachable with very hostile sbrk users */
    /* Headers sit 8 bytes past a multiple of 16 so payloads are 16-aligned. */
    uintptr_t h = (uintptr_t)p + ((8 - (uintptr_t)p) & 15);
    uintptr_t e = (uintptr_t)p + incr - HDR;
    e -= (e - 8) & 15;
    block *b = (block *)h;
    block *epi = (block *)e;
    epi->head = USED;
    b->head = (e - h) | PREV_USED; /* free; nothing precedes it, so "used" */
    segs[nsegs].first = b;
    segs[nsegs].epi = epi;
    nsegs++;
    push(coalesce(b));
    return 0;
}

static void place(block *b, size_t s)
{
    b->head |= USED;
    nextb(b)->head |= PREV_USED;
    trim(b, s);
}

void *heap_alloc(size_t n)
{
    size_t s = block_size(n);
    block *b = find_fit(s);
    if (!b) {
        if (grow(s) != 0)
            return NULL;
        b = find_fit(s);
        if (!b)
            return NULL;
    }
    place(b, s);
    return payload(b);
}

void heap_free(block *b)
{
    if (!(b->head & USED))
        die("myalloc: double free or corruption\n", 35);
    b->head &= ~(size_t)USED;
    push(coalesce(b));
}

/* al is a power of two > ALIGN. Over-allocates by al + MIN_BLOCK, then frees
 * the unaligned front as a block of its own. MIN_BLOCK extra guarantees the
 * front is big enough to be a block when the aligned address is close. */
void *heap_alloc_aligned(size_t n, size_t al)
{
    char *p0 = heap_alloc(n + al + MIN_BLOCK);
    if (!p0)
        return NULL;
    size_t need = block_size(n);
    uintptr_t a = ((uintptr_t)p0 + al - 1) & ~(uintptr_t)(al - 1);
    if (a == (uintptr_t)p0) {
        trim(hdr_of(p0), need);
        return p0;
    }
    if (a - (uintptr_t)p0 < MIN_BLOCK)
        a += al;
    block *b = hdr_of(p0);
    block *c = (block *)(a - HDR);
    size_t front = (size_t)((char *)c - (char *)b);
    c->head = (bsize(b) - front) | USED; /* PREV_USED clear: front is freed */
    b->head = front | (b->head & PREV_USED);
    push(coalesce(b));
    trim(c, need);
    return (void *)a;
}

/* Tries to make b hold n bytes without moving it. Returns 1 on success. */
int heap_resize(block *b, size_t n)
{
    size_t s = block_size(n);
    if (bsize(b) < s) {
        block *nx = nextb(b);
        if ((nx->head & USED) || bsize(b) + bsize(nx) < s)
            return 0;
        unlink_block(nx);
        b->head = (bsize(b) + bsize(nx)) | USED | (b->head & PREV_USED);
        nextb(b)->head |= PREV_USED;
    }
    trim(b, s);
    return 1;
}
