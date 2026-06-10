# Build a memory allocator: project plan

git remote add origin git@github.com:Sheild007/miniSh.git

git branch -M main

git push -u origin mainDec 16, 2026 · @Usman

This project is a drop-in replacement for malloc in C. It takes memory from the kernel with sbrk and mmap, splits and merges blocks, keeps everything 16-byte aligned, and runs real programs such as ls and python3 through LD\_PRELOAD.

## Scope

The allocator is finished when unmodified programs run on it and cannot tell the difference:

```sh
LD_PRELOAD=./libmyalloc.so python3 -c 'print(sum(range(10**6)))'
```

**Included**

- `malloc`, `free`, `calloc`, `realloc`, and the aligned calls
- Splitting large free blocks and merging neighbouring ones
- Separate free lists by size, so a search stays short
- Heap memory from `sbrk`, and large requests from `mmap`
- Safe use from several threads and after `fork`
- A heap checker that finds corruption early

**Left out of version 1:** per-thread caches, returning heap memory to the kernel, and protection against deliberate attacks.

**You need:** comfort with C pointers, and 64-bit Linux (WSL 2 is fine). The allocator is about 250 lines of C plus tests. The 17 working days in the plan are an estimate, and most of them go on testing and debugging.

## Public API

Real programs depend on the edge cases, so match what glibc documents.

| Call | Returns | Edge cases |
| --- | --- | --- |
| `malloc(n)` | At least n bytes, 16-byte aligned | `malloc(0)` returns a unique pointer that can be freed. Failure returns NULL and sets `errno` to ENOMEM. |
| `free(p)` | Nothing | `free(NULL)` does nothing. Leaves `errno` unchanged. |
| `calloc(a, b)` | a × b bytes, all zero | Fails if a × b overflows. |
| `realloc(p, n)` | A block of n bytes with the old contents | NULL p acts as `malloc(n)`. n = 0 frees p and returns NULL. On failure, the old block is untouched. |
| `posix_memalign(&p, al, n)` | 0, or an error number | `al` must be a power of two and a multiple of 8. |
| `aligned_alloc(al, n)`, `memalign(al, n)` | A block aligned to `al` | `al` must be a power of two. |
| `malloc_usable_size(p)` | Bytes the caller may really use | May be more than was requested. |

Reject any request close to `PTRDIFF_MAX` before doing arithmetic on it. Otherwise adding the header size can overflow and return a tiny block for a huge request.

## Architecture

*Diagram: Small requests share one heap; large ones get their own pages (Allocator architecture: one API, two paths to the kernel)*

The split between `sbrk` and `mmap` is about what happens on `free`. Memory in the middle of the heap is kept for reuse, which is fast. A large mapping can be returned to the kernel straight away, which stops one big allocation from inflating the process for good. glibc uses the same default boundary of 128 KiB.

## Block layout and alignment

*Diagram: A used block costs 8 bytes; a free block stores its links inside itself (Block layout: used, free, and the bits of the header)*

Block sizes are always multiples of 16, so the lowest four bits of a size are always zero. The header uses three of them as flags and leaves bit 3 spare.

**The footer is only needed when a block is free.** It lets the next block find where this one starts, so the two can merge. A used block is never merged, so it gives those 8 bytes to the program. The `PREV_USED` flag tells the next block whether a footer is there to read.

**Alignment** comes from placing every header at 8 bytes past a multiple of 16. The payload, 8 bytes later, is then always on a multiple of 16. After the first `sbrk`, skip up to 15 bytes to reach such an address.

The smallest block is 32 bytes, because a free block must hold a header, two links and a footer:

```c
#define ALIGN     16
#define HDR       8
#define MIN_BLOCK 32

static size_t block_size(size_t n)
{
    size_t s = (n + HDR + ALIGN - 1) & ~(size_t)(ALIGN - 1);
    return s < MIN_BLOCK ? MIN_BLOCK : s;
}
```

| Request (bytes) | Block (bytes) |
| --- | --- |
| 1 | 32 |
| 24 | 32 |
| 25 | 48 |
| 40 | 48 |
| 100 | 112 |

## Allocating

*Diagram: malloc reuses a free block first and asks the kernel only when none fits (malloc, step by step: three decisions)*

### Size classes

Blocks of 32 to 512 bytes get one list per exact size (32, 48, 64, ... 512). All blocks in such a list are the same size, so the first one is as good as any. Above 512, each class covers a doubling: up to 1 KiB, up to 2 KiB, and so on.

In the doubling classes a block may be too small, so check sizes. Take the best fit among the first 32 blocks, then move to the next class. The cap keeps `malloc` fast on long lists, and the price is that it sometimes misses a block that would have fitted.

New free blocks go at the front of their list. Recently freed memory is likely to be in the CPU cache still.

### Splitting

Cut a block only if the leftover can stand as a block of its own, which means 32 bytes or more. Otherwise hand out the whole thing.

```c
/* b is already off its free list; s is the block size we need */
static void place(block *b, size_t s)
{
    size_t rest = bsize(b) - s;
    if (rest >= MIN_BLOCK) {
        b->head = s | USED | (b->head & PREV_USED);
        block *r = nextb(b);
        r->head = rest | PREV_USED;
        r = coalesce(r);            /* writes the footer, merges right */
        push(r);
    } else {
        b->head |= USED;            /* hand out the whole block */
        nextb(b)->head |= PREV_USED;
    }
}
```

### Growing the heap

Ask `sbrk` for the size needed plus a little overhead, rounded up to 128 KiB. Then merge the new space with the last block if that block is free.

End the heap with an **epilogue**: a header with size 0, marked used. Mark the first block `PREV_USED` as well. Merging then stops at both ends without special cases.

Another library may also call `sbrk`. If the new address does not follow the old end of the heap, start a separate segment with its own epilogue.

## Freeing and merging

`free` merges the block with any free neighbour immediately, so two free blocks never sit side by side. Without this, the heap breaks into pieces too small to use even when plenty of memory is free.

| Previous block | Next block | Result |
| --- | --- | --- |
| Used | Used | The block is listed on its own |
| Used | Free | Absorbs the next block |
| Free | Used | The previous block absorbs this one |
| Free | Free | All three become one block |

One function handles all four cases in constant time:

```c
/* returns the merged block; the caller pushes it onto a free list */
static block *coalesce(block *b)
{
    size_t s = bsize(b);
    block *n = nextb(b);
    if (!(n->head & USED)) {                        /* merge right */
        unlink_block(n);
        s += bsize(n);
    }
    if (!(b->head & PREV_USED)) {                   /* merge left */
        size_t before = *(size_t *)((char *)b - 8); /* its footer */
        b = (block *)((char *)b - before);
        unlink_block(b);
        s += before;
    }
    b->head = s | (b->head & PREV_USED);            /* now free */
    *(size_t *)((char *)b + s - 8) = s;             /* new footer */
    nextb(b)->head &= ~(size_t)PREV_USED;
    return b;
}
```

Take a neighbour off its list **before** changing its size. The size decides which list it is on.

To catch simple double frees, stop the program with a message if `free` gets a block whose `USED` flag is already clear. This is best effort, because a merged block's old header may be overwritten.

## realloc, large blocks and threads

**`realloc`** tries the cheapest option first:

1. The block is already big enough: keep it, and split off any spare space.
2. The next block is free and the two together fit: absorb it, then split.
3. Neither works: allocate a new block, copy the smaller of the two sizes, and free the old one.

**Mapped blocks** put two 8-byte words before the payload: the distance back to the start of the mapping, then the usual header with `MAPPED` set. `free` uses the first to find the address for `munmap` and the second for its length. Round lengths up to the page size from `sysconf(_SC_PAGESIZE)`.

**Larger alignments** use extra space. Ask for `n + al + 32` bytes, move forward to the first aligned address that leaves at least 32 bytes in front, and free that front part as a block of its own.

**Threads:** one `pthread_mutex_t` around the heap path is enough for version 1. Mapped blocks need no lock. Register `pthread_atfork` handlers that take the lock before `fork` and release it on both sides. Otherwise a child can start with the lock held by a thread that no longer exists.

**Never call anything that allocates while holding the lock.** That includes `printf`. For debug output, format into a stack buffer and use `write(2)`.

## Implementation plan

Get a slow allocator correct, then make it fast. Run the heap checker after every step from step 3 on. Days are estimates for someone comfortable with pointers.

| Step | Build | Done when | Days |
| --- | --- | --- | --- |
| 1. Bump allocator | `malloc` moves `sbrk` forward; `free` does nothing | A test program runs and every pointer is a multiple of 16 | 1 |
| 2. Headers and reuse | Header with size and flags; first fit by walking the whole heap | Freeing a block and asking for the same size returns the same address | 2 |
| 3. Heap checker | `heap_check()` walks every block and tests the rules below | It reports a header you corrupt on purpose | 1 |
| 4. Splitting | `place()` with the 32-byte minimum | After freeing 1,000 bytes, two 100-byte requests both land inside that space | 1 |
| 5. Merging | Footers, `PREV_USED`, epilogue, `coalesce()` | Three neighbours freed in all 6 possible orders leave one free block | 2 |
| 6. Free lists | Doubly linked lists by size class | The random test passes and runs clearly faster than step 5 | 2 |
| 7. Full API | `calloc`, `realloc`, aligned calls, overflow checks | Every edge case in the API table has a passing test | 2 |
| 8. Large blocks | The `mmap` path | Freeing 100 MiB lowers `VmRSS` in `/proc/self/status` by about that much | 1 |
| 9. Threads | Lock and `fork` handlers | 8 threads allocating at once leave a clean heap | 1 |
| 10. Real programs | Build as a shared library | `ls`, `sort`, `git`, `python3` and `gcc` run under `LD_PRELOAD` | 2 |
| 11. Measure and tune | Benchmarks against glibc | You have a results table and can explain each gap | 2 |

For a shorter project, stop after step 5: splitting, merging and alignment all work, in about 7 days.

## Code layout and build

```
myalloc/
  Makefile
  src/
    block.h      header layout, flags, pointer helpers
    bins.c       size classes, push, unlink, search
    heap.c       place, coalesce, grow
    map.c        mmap path
    api.c        malloc, free, calloc, realloc, aligned calls, lock
    check.c      heap checker
  tests/
    unit.c       one small test per rule
    random.c     long random sequences
    threads.c    many threads at once
    programs.sh  real programs under LD_PRELOAD
  bench/
    bench.c      timing and peak memory
```

```make
CFLAGS = -std=gnu11 -O2 -g -Wall -Wextra -fPIC -fno-builtin -fvisibility=hidden

libmyalloc.so: $(wildcard src/*.c) src/block.h
	$(CC) $(CFLAGS) -shared -o $@ $(wildcard src/*.c) -pthread
```

- `-fno-builtin` stops the compiler from treating your functions as the standard ones and optimising on that basis. For example, it may rewrite `malloc` plus `memset` as a call to `calloc`.
- `-fvisibility=hidden` keeps helper names out of other programs. Mark the public functions with `__attribute__((visibility("default")))`.

## Testing

Memory bugs show up far from where they were caused. The heap checker closes that gap by testing these rules on every block:

- Every payload is a multiple of 16, and every size is a multiple of 16 and at least 32.
- `PREV_USED` matches the real state of the block before.
- No two free blocks are next to each other.
- Every free block's footer equals the size in its header.
- Every listed block is free and in the right class, and `b->next->prev == b`.
- The heap walk and the lists count the same number of free blocks.

Then test in four layers:

1. **Unit tests**, one per rule and one per row of the API table.
2. **Random test:** keep 4,000 slots and randomly `malloc`, `free`, `realloc` and `aligned_alloc` into them. Fill each block with its slot number and check the bytes before freeing. Print the random seed so any failure can be replayed.
3. **Real programs** under `LD_PRELOAD`.
4. **Benchmarks** against glibc:

| Measure | How |
| --- | --- |
| Speed | Time for a fixed random sequence, as a ratio to glibc |
| Peak memory | Highest heap size plus mapped bytes |
| Utilisation | Most bytes in use at once ÷ peak memory; closer to 1 is better |

To debug under `gdb`, set the library for the program only, not for `gdb` itself:

```
gdb --args ls
(gdb) set environment LD_PRELOAD ./libmyalloc.so
(gdb) set startup-with-shell off
```

A prototype of this design passed a 400,000-step random test and an 8-thread test with a clean heap. It also ran `ls`, `sort`, `git`, `python3`, `bash` and `gcc`. It was not benchmarked against glibc.

## Common bugs and extensions

| What you see | Cause | Fix |
| --- | --- | --- |
| A crash inside `malloc`, long after the mistake | A block was resized while still on its old list | Unlink, then change the size, then push |
| Crashes only in programs using SSE instructions | Payloads are 8-byte aligned, not 16 | Check the offset after the first `sbrk` |
| The heap grows without limit | Neighbours are not merging | Check that `PREV_USED` is cleared on free and set on reuse |
| The program hangs at startup | `printf` or another allocating call inside the allocator | Use `write(2)` |
| A child process hangs after `fork` | The lock was copied while held | Add `pthread_atfork` handlers |
| Odd errors from unrelated library calls | `free` changed `errno` through `munmap` | Save and restore `errno` in `free` |

Worthwhile next steps, easiest first:

1. **Bitmap of non-empty classes**, so the search jumps straight to a usable list.
2. **Give memory back:** when the last heap block is free and large, shrink the heap with a negative `sbrk`.
3. **`mremap` in `realloc`**, so large blocks grow without copying.
4. **Per-thread caches** of small blocks, which remove most locking. This is the biggest speed gain for threaded programs.
5. **Hardening:** guard values in headers and delayed reuse, to catch overflows and use after free.

## Sources

- [CS 341 Malloc, part 2](https://cs341.cs.illinois.edu/assignments/malloc_part2), University of Illinois: the starting idea, and the case for a heap checker. The course allows only `sbrk`; this plan adds `mmap`, aligned calls, threads and use with real programs.
- [CS 341 coursebook, Memory Allocators](https://cs341.cs.illinois.edu/coursebook/Malloc): boundary tags, splitting, merging and size-class lists.
- [malloc(3), Linux manual](https://man7.org/linux/man-pages/man3/malloc.3.html): edge cases, `errno` rules and the 128 KiB `mmap` default.
