#!/bin/sh
# Compares libmyalloc.so with the system allocator on one fixed sequence.
cd "$(dirname "$0")/.." || exit 1
best() { # best-of-3 on time; peak and utilisation are the same every run
    for i in 1 2 3; do "$@"; done | sort -n | head -1
}
g=$(best bench/bench)
m=$(LD_PRELOAD="$PWD/libmyalloc.so" best bench/bench)
echo "$g $m" | awk '{
    printf "%-10s %10s %12s %12s\n", "", "time (ms)", "peak (KiB)", "utilisation"
    printf "%-10s %10.1f %12d %12.3f\n", "glibc", $1, $2, $3
    printf "%-10s %10.1f %12d %12.3f\n", "myalloc", $4, $5, $6
    printf "speed ratio (myalloc/glibc): %.2f   peak ratio: %.2f\n", $4/$1, $5/$2
}'
