#!/bin/sh
# Runs real, unmodified programs on the allocator via LD_PRELOAD.
# A program that isn't installed is skipped, not failed.
LIB="$(cd "$(dirname "$0")/.." && pwd)/libmyalloc.so"
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT
fail=0

run() {
    name=$1; shift
    command -v "$1" >/dev/null 2>&1 || { echo "skip  $name (not installed)"; return; }
    if LD_PRELOAD="$LIB" "$@" >"$TMP/out" 2>"$TMP/err"; then
        echo "ok    $name"
    else
        echo "FAIL  $name"; head -5 "$TMP/err"; fail=1
    fi
}

printf 'b\na\nc\n' > "$TMP/unsorted"
printf 'int main(void){return 0;}\n' > "$TMP/t.c"

run "ls"      ls -l /usr
run "sort"    sort "$TMP/unsorted"
run "git"     git --version
run "bash"    bash -c 'for i in 1 2 3; do echo $i; done | sort -r'
run "python3" python3 -c 'import sys; assert sum(range(10**6)) == 499999500000'
run "gcc"     gcc -o "$TMP/t" "$TMP/t.c"

# sort must also give the right answer, not just exit 0
if command -v sort >/dev/null 2>&1; then
    [ "$(LD_PRELOAD="$LIB" sort "$TMP/unsorted" | tr -d '\n')" = "abc" ] \
        && echo "ok    sort output" || { echo "FAIL  sort output"; fail=1; }
fi
exit $fail
