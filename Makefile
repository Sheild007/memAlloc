CC       ?= cc
CFLAGS    = -std=gnu11 -O2 -g -Wall -Wextra -fPIC -fno-builtin -fvisibility=hidden
# -fno-builtin in tests too: otherwise the compiler may delete malloc/free
# pairs or fold malloc+memset into calloc, and the tests would stop testing us.
TESTFLAGS = -std=gnu11 -O1 -g -Wall -Wextra -fno-builtin
# Linking the tests against the .so interposes malloc exactly as LD_PRELOAD does.
TESTLINK  = -L. -lmyalloc -Wl,-rpath,'$$ORIGIN/..' -pthread

TESTS = tests/unit tests/random tests/threads

all: libmyalloc.so

libmyalloc.so: $(wildcard src/*.c) src/block.h
	$(CC) $(CFLAGS) -shared -o $@ $(wildcard src/*.c) -pthread

tests/%: tests/%.c libmyalloc.so
	$(CC) $(TESTFLAGS) -o $@ $< $(TESTLINK)

bench/bench: bench/bench.c
	$(CC) -std=gnu11 -O2 -g -fno-builtin -o $@ $<

test: $(TESTS)
	tests/unit
	tests/random
	tests/threads
	sh tests/programs.sh

bench: libmyalloc.so bench/bench
	sh bench/bench.sh

clean:
	rm -f libmyalloc.so $(TESTS) bench/bench

.PHONY: all test bench clean
