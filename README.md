# myalloc

A drop-in replacement for `malloc` in C. Unmodified programs run on it without noticing:

```sh
LD_PRELOAD=./libmyalloc.so python3 -c 'print(sum(range(10**6)))'
```

## Why care

It is a complete allocator in about 450 lines of C: boundary-tag blocks, splitting and merging, size-class free lists, `sbrk` for small requests and `mmap` for large ones, thread and `fork` safety, and a heap checker. It is small enough to read in one sitting, and it is verified on real programs (`ls`, `sort`, `git`, `bash`, `python3`, `gcc`). The design and its reasoning are in [plan.md](plan.md).

## Use

```sh
LD_PRELOAD=$PWD/libmyalloc.so some-program      # run any program on it
```

Or link a C program against it: `cc prog.c -L. -lmyalloc -Wl,-rpath,$PWD`.

`myalloc_check(verbose)` is exported for tests. It walks every block and free list and returns the number of rule violations (0 means healthy).

Implemented: `malloc`, `free`, `calloc`, `realloc`, `reallocarray`, `posix_memalign`, `aligned_alloc`, `memalign`, `valloc`, `pvalloc`, `malloc_usable_size`. `valloc`, `pvalloc` and `reallocarray` are not in the plan. glibc's own versions would hand a preloaded program memory this allocator did not make.

Not in version 1: per-thread caches, returning heap memory to the kernel (large blocks are returned), and hardening against deliberate attacks.

## Test and benchmark

```sh
make test     # unit, random (400k steps), threads (8 threads + forks), real programs
make bench    # same fixed workload on glibc and on myalloc
```

A failing random test prints its seed. Replay it with `tests/random <seed>`.

Benchmark on this machine (4M operations, sizes 8 B to 500 KB):

| | time (ms) | peak RSS (KiB) | utilisation |
| --- | --- | --- | --- |
| glibc | 435 | 17888 | 0.772 |
| myalloc | 543 | 14572 | 0.948 |

myalloc is about 1.25x slower and uses about 19% less peak memory. The two causes of the speed gap below are untested guesses, not profiled:

- Every heap call takes a global mutex. glibc uses per-thread caches for small blocks (plan "next steps" item 4).
- Every block of 128 KiB or more is its own `mmap` and `munmap`. glibc raises its threshold as it sees large frees, so it avoids many of those system calls.

## Install

Linux x86-64 and a C compiler:

```sh
make            # builds libmyalloc.so
```

## Layout

```
src/block.h   header layout, flags, shared declarations
src/heap.c    free lists, place/trim, coalesce, grow
src/map.c     mmap path
src/api.c     public API, the lock, fork handlers
src/check.c   heap checker
tests/        unit.c  random.c  threads.c  programs.sh
bench/        bench.c  bench.sh
```
