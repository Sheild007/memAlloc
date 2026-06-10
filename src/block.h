/* Block layout and the internal interface between the allocator's files.
 * See plan.md "Block layout and alignment" for the design this follows. */
#ifndef BLOCK_H
#define BLOCK_H

#include <stddef.h>
#include <stdint.h>

#define ALIGN     16
#define HDR       8
#define MIN_BLOCK 32 /* header + next + prev + footer */

/* Header flags live in the low bits of the size word. Sizes are multiples of
 * 16, so bits 0-3 are free; bit 3 is deliberately left spare. */
#define USED      1
#define PREV_USED 2
#define MAPPED    4
#define FLAGMASK  15

/* Same default boundary glibc uses (malloc(3)). */
#define MMAP_THRESHOLD (128 * 1024)
#define GROW_STEP      (128 * 1024)

/* Requests above this are refused before any arithmetic. The 1 MiB margin
 * covers every addition done later (header, alignment slack, page and
 * GROW_STEP rounding) so none can wrap around to a tiny size. */
#define MAX_REQ ((size_t)PTRDIFF_MAX - ((size_t)1 << 20))

#define NBINS      64
#define EXACT_BINS 31 /* one bin per size 32, 48, ... 512 */
#define MAX_SEGS   64

typedef struct block {
    size_t head;
    /* next/prev overlay the payload, so they exist only while free. */
    struct block *next, *prev;
} block;

typedef struct {
    block *first; /* first block of the segment */
    block *epi;   /* epilogue header: size 0, always USED */
} segment;

extern block *bins[NBINS];
extern segment segs[MAX_SEGS];
extern int nsegs;

static inline size_t bsize(const block *b) { return b->head & ~(size_t)FLAGMASK; }
static inline block *nextb(block *b) { return (block *)((char *)b + bsize(b)); }
static inline void *payload(block *b) { return (char *)b + HDR; }
static inline block *hdr_of(void *p) { return (block *)((char *)p - HDR); }

/* Block size for an n-byte request. Caller guarantees n <= MAX_REQ. */
static inline size_t block_size(size_t n)
{
    size_t s = (n + HDR + ALIGN - 1) & ~(size_t)(ALIGN - 1);
    return s < MIN_BLOCK ? MIN_BLOCK : s;
}

/* Bytes the caller may use. A mapped block's size field already excludes the
 * header, a heap block's does not. */
static inline size_t usable(const block *b)
{
    return (b->head & MAPPED) ? bsize(b) : bsize(b) - HDR;
}

/* heap.c */
int bin_of(size_t block_sz);
void *heap_alloc(size_t n);
void *heap_alloc_aligned(size_t n, size_t al);
void heap_free(block *b);
int heap_resize(block *b, size_t n);

/* map.c */
void *map_alloc(size_t n, size_t al);
void map_free(block *b);

/* check.c: returns the number of violations found. Caller holds the lock. */
int heap_check(int verbose);

#endif
