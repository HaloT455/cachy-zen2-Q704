#!/usr/bin/env bash
# Reconstruct pinned NX64, apply bitstream-preserving R2 fast paths, and test both.
set -euo pipefail
repo="$(cd "$(dirname "$0")/.." && pwd)"
out="$(realpath -m "$1")"
test ! -e "$out"
mkdir -p "$out"
cp -a "$repo/x270-nx64/base/." "$out/"
cd "$out"
test "$(git hash-object crypto/lzokd_rle_encode.c)" = 64dea1badeca97403191cde1904f142e74dfe016
test "$(git hash-object crypto/lzokd_rle_decode.c)" = 6e42fde2e1b760b5b556631a137b0e8e7ac8bd7c
printf '%s  %s\n' '018b6092aa326060f9cb0680df2998f059ef52b7c45063b10f81074c6f528d27' "$repo/ci/nx58-bitmatch.patch" | sha256sum -c -
printf '%s  %s\n' '0f1879be2fab853f40393102405bb587d0e3a0df1ca721fd4a6dc04325f0a659' "$repo/ci/nx59-tokenfast.patch" | sha256sum -c -
printf '%s  %s\n' '2affb2b0f079a9adc3615debfe163cb170c2a8de132c22f06cc68687291e8bc8' "$repo/ci/nx63-wordpack.patch" | sha256sum -c -
git apply --include='crypto/lzokd_rle_*.c' "$repo/ci/nx58-bitmatch.patch"
git apply --include='crypto/lzokd_rle_*.c' "$repo/ci/nx59-tokenfast.patch"
test "$(git hash-object crypto/lzokd_rle_encode.c)" = 77ed33bb7293ff7887bbcbdd7d257c714ed8bf62
test "$(git hash-object crypto/lzokd_rle_decode.c)" = 2511f18d652c324d6181babbd58ae7f54273bd33
flags=(-std=gnu99 -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer)
cc "${flags[@]}" -Dalice_lzokd_encode=nx59enc -Dalice_lzokd_workspace=nx59workspace -c crypto/lzokd_rle_encode.c -o nx59-enc.o
cc "${flags[@]}" -Dalice_lzokd_decode=nx59dec -c crypto/lzokd_rle_decode.c -o nx59-dec.o
git apply --include='crypto/lzokd_rle_*.c' --include='crypto/lzokd_rle.h' "$repo/ci/nx63-wordpack.patch"
# Build a scalar baseline before R2, with all public and internal names
# renamed so the paired test compares both variants in the same process.
symbols=()
while read -r name; do
  symbols+=("-D$name=baseline_$name")
done < <(grep -oE 'alice_[a-z0-9_]+\(' crypto/lzokd_rle.h | tr -d '(' | sort -u)
scalar=(-std=gnu99 -O2 -mno-sse -mno-sse2 -mno-avx)
for c in crypto/lzokd_rle_*.c; do
  cc "${scalar[@]}" "${symbols[@]}" -c "$c" -o "baseline-$(basename "$c" .c).o"
done
printf '%s  %s\n' 'd88f3624eff128f2d7ca82f1a66793e62bd390531c31cc3956f5964c5881a45f' "$repo/ci/nx64-r2-fastpaths.patch" | sha256sum -c -
git apply --check "$repo/ci/nx64-r2-fastpaths.patch"
git apply "$repo/ci/nx64-r2-fastpaths.patch"
for c in crypto/lzokd_rle_*.c; do
  cc "${scalar[@]}" -c "$c" -o "candidate-$(basename "$c" .c).o"
done
cc -O2 -iquote crypto "$repo/ci/test-nx64-r2.c" baseline-*.o candidate-*.o -o nx64-r2-test
./nx64-r2-test | tee "$repo/nx64-r2-perf.log"
grep -Fq 'PASS NX64-R2 32768 distinct pages' "$repo/nx64-r2-perf.log"
for c in adaptive compact wordpack nx63; do
  cc -std=gnu99 -O2 -Wall -Wextra -Werror -Werror=frame-larger-than=1024 -c "crypto/lzokd_rle_${c}.c" -o "nx63-${c}.o"
done
cc "${flags[@]}" -iquote crypto "$repo/ci/test-nx63-wordpack.c" crypto/lzokd_rle_{encode,decode,adaptive,compact,wordpack,nx63}.c nx59-enc.o nx59-dec.o -o nx63-test
ASAN_OPTIONS=detect_leaks=0 UBSAN_OPTIONS=halt_on_error=1 ./nx63-test | tee "$repo/nx64-x86-test.log"
grep -Fq 'PASS NX63 36000 round trips + 36000 NX62 + 36000 exact NX59 compatibility' "$repo/nx64-x86-test.log"
grep -Fq 'PASS NX63 324000 malformed/truncated inputs exercised' "$repo/nx64-x86-test.log"
grep -Fq 'NX63 size regression vs NX62 on targeted set: 0 pages, max +0 B' "$repo/nx64-x86-test.log"
