/* Large blocks: one mmap per allocation, returned to the kernel on free.
 *
 * Layout inside the mapping (m = mapping start, page aligned):
 *   m ... hdr-8 : unused padding when alignment pushed the payload forward
 *   hdr-8       : word holding (hdr - m), so free can find m again
 *   hdr         : normal header, size = bytes from payload to mapping end
 *   hdr+8       : payload, aligned as requested
 * The size field excludes the header (unlike heap blocks) because
 * m+len-hdr is 8 mod 16 and sizes must be multiples of 16. */
#include <sys/mman.h>
#include <unistd.h>

#include "block.h"

void *map_alloc(size_t n, size_t al)
{
    size_t page = (size_t)sysconf(_SC_PAGESIZE);
    size_t len = (n + al + 2 * HDR + page - 1) & ~(page - 1);
    char *m = mmap(NULL, len, PROT_READ | PROT_WRITE,
                   MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (m == MAP_FAILED)
        return NULL;
    uintptr_t p = ((uintptr_t)m + 2 * HDR + al - 1) & ~(uintptr_t)(al - 1);
    block *b = (block *)(p - HDR);
    *(size_t *)((char *)b - HDR) = (size_t)((char *)b - m);
    b->head = ((size_t)(m + len) - p) | USED | MAPPED;
    return (void *)p;
}

void map_free(block *b)
{
    size_t back = *(size_t *)((char *)b - HDR);
    munmap((char *)b - back, bsize(b) + back + HDR);
}
