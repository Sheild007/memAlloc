/* Heap checker: walks every block and every list and tests the rules in
 * plan.md "Testing". Memory bugs surface far from their cause; this closes
 * the gap. Reports with write(2) because stdio may allocate. */
#include <string.h>
#include <unistd.h>

#include "block.h"

static void emit(const char *msg, uintptr_t v)
{
    char buf[128];
    size_t i = 0;
    const char *pre = "myalloc check: ";
    for (; *pre; pre++)
        buf[i++] = *pre;
    for (; *msg && i < 96; msg++)
        buf[i++] = *msg;
    buf[i++] = ' ';
    buf[i++] = '0';
    buf[i++] = 'x';
    for (int sh = 60; sh >= 0; sh -= 4)
        buf[i++] = "0123456789abcdef"[(v >> sh) & 15];
    buf[i++] = '\n';
    if (write(2, buf, i) < 0) { /* best effort */ }
}

#define BAD(m, a)                          \
    do {                                   \
        errs++;                            \
        if (verbose)                       \
            emit(m, (uintptr_t)(a));       \
    } while (0)

int heap_check(int verbose)
{
    int errs = 0;
    size_t walked_free = 0, listed = 0;

    for (int s = 0; s < nsegs; s++) {
        block *b = segs[s].first, *epi = segs[s].epi;
        int prev_used = 1; /* nothing precedes the first block */
        int walk_ok = 1;
        while (b < epi) {
            size_t sz = bsize(b);
            if (((uintptr_t)b + HDR) % ALIGN)
                BAD("payload misaligned", b);
            if (sz < MIN_BLOCK || sz % ALIGN) {
                BAD("bad block size", b);
                walk_ok = 0;
                break; /* the next header can't be located */
            }
            if ((char *)b + sz > (char *)epi) {
                BAD("block runs past segment end", b);
                walk_ok = 0;
                break;
            }
            if (((b->head & PREV_USED) != 0) != prev_used)
                BAD("PREV_USED does not match previous block", b);
            if (!(b->head & USED)) {
                walked_free++;
                if (!prev_used)
                    BAD("two free blocks are adjacent", b);
                if (*(size_t *)((char *)b + sz - HDR) != sz)
                    BAD("footer differs from header size", b);
            }
            prev_used = (b->head & USED) != 0;
            b = nextb(b);
        }
        if (walk_ok) {
            if (b != epi || !(epi->head & USED) || bsize(epi) != 0)
                BAD("epilogue damaged", epi);
            else if (((epi->head & PREV_USED) != 0) != prev_used)
                BAD("epilogue PREV_USED wrong", epi);
        }
    }

    int cyclic = 0;
    for (int i = 0; i < NBINS && !cyclic; i++) {
        if (bins[i] && bins[i]->prev)
            BAD("list head has a prev link", bins[i]);
        for (block *b = bins[i]; b; b = b->next) {
            listed++;
            if (listed > walked_free) {
                BAD("lists hold more blocks than the heap walk (cycle?)", b);
                cyclic = 1;
                break;
            }
            if (b->head & USED)
                BAD("used block on a free list", b);
            if (bin_of(bsize(b)) != i)
                BAD("block in the wrong size class", b);
            if (b->next && b->next->prev != b)
                BAD("next->prev != this", b);
        }
    }
    if (!cyclic && listed != walked_free)
        BAD("free block count differs between walk and lists", listed);
    return errs;
}
