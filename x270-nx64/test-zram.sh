#!/usr/bin/env bash
# Boot the actual built kernel and exercise native ZRAM before publishing packages.
set -euo pipefail
kernel="$(realpath "$1")"
modroot="$(realpath "$2")"
cpu="$3"
ver="$(make -s -C "$kernel" LLVM=1 kernelrelease)"
tmp="$(mktemp -d)"
trap 'rm -rf "$tmp"' EXIT
mkdir -p "$tmp/root"/{bin,dev,proc,sys,modules}
sudo mknod -m 600 "$tmp/root/dev/console" c 5 1
sudo mknod -m 666 "$tmp/root/dev/null" c 1 3
cp /usr/bin/busybox "$tmp/root/bin/busybox"
ln -s busybox "$tmp/root/bin/sh"

# Resolve dependency order using host kmod, then decompress modules if needed.
depmod -b "$modroot" "$ver"
modprobe -d "$modroot" -S "$ver" --show-depends zram > "$tmp/deps"
n=0
while read -r action path rest; do
    case "$action" in
        builtin) continue ;;
        insmod) ;;
        *) echo "Unexpected module dependency line: $action $path"; exit 1 ;;
    esac
    test -f "$path"
    n=$((n+1))
    dst="$tmp/root/modules/$(printf '%03d' "$n").ko"
    case "$path" in
        *.zst) zstd -d -c "$path" > "$dst" ;;
        *.xz) xz -d -c "$path" > "$dst" ;;
        *.gz) gzip -d -c "$path" > "$dst" ;;
        *) cp "$path" "$dst" ;;
    esac
done < "$tmp/deps"
test "$n" -gt 0
python3 - "$tmp/root/corpus" <<'PY'
import random, sys
r = random.Random(270704)
with open(sys.argv[1], 'wb') as f:
    for i in range(2048):
        kind = i % 12
        if kind == 0:
            page = bytes(4096)
        elif kind == 1:
            page = r.randbytes(4096)
        elif kind == 2:
            page = (r.randbytes(13) * 316)[:4096]
        elif kind == 3:
            page = (r.randbytes(8) * 512)
        elif kind == 4:
            page = (r.randbytes(71) * 58)[:4096]
        elif kind == 5:
            page = r.randbytes(2048) * 2
        elif kind == 6:
            page = r.randbytes(3000) + bytes(1096)
        elif kind == 7:
            page = (bytes(range(256)) * 16)
        elif kind == 8:
            page = b''.join((0x1000000000 + r.randrange(65536)).to_bytes(8, 'little') for _ in range(512))
        elif kind == 9:
            page = b''.join((0x10000000 + r.randrange(1024)).to_bytes(4, 'little') for _ in range(1024))
        elif kind == 10:
            page = b''.join(((r.choice([0x1000000000, 0x2000000000, 0x3000000000]) | r.randrange(256))).to_bytes(8, 'little') for _ in range(512))
        else:
            page = b''.join((0 if j % 3 else (0x1000000000 + r.randrange(65536))).to_bytes(8, 'little') for j in range(512))
        assert len(page) == 4096
        f.write(page)
PY
cat > "$tmp/root/init" <<'SH'
#!/bin/sh
export PATH=/bin
bb=/bin/busybox
fail() {
    echo "ALICE_ZRAM_TEST_FAILED: $*"
    $bb poweroff -f
    exit 1
}
$bb mount -t proc proc /proc || fail proc
$bb mount -t sysfs sysfs /sys || fail sysfs
$bb mount -t devtmpfs devtmpfs /dev || fail devtmpfs
for m in /modules/*.ko; do
    $bb insmod "$m" || fail "$m"
done
z=/sys/block/zram0
[ -e "$z/comp_algorithm" ] || fail no-zram
# Ensure the intended default is actually selected, not merely registered.
$bb grep -F '[lzokd-rle]' "$z/comp_algorithm" || fail default
for alg in lzokd-rle lz4kd lz4 zstd lzo-rle; do
    echo "ALICE_CODEC_BEGIN $alg"
    echo 1 > "$z/reset" || fail reset
    echo "$alg" > "$z/comp_algorithm" || fail "$alg selection"
    echo 16777216 > "$z/disksize" || fail disksize
    $bb dd if=/corpus of=/dev/zram0 bs=4096 || fail "$alg write"
    $bb dd if=/dev/zram0 of=/readback bs=4096 count=2048 || fail "$alg read"
    $bb cmp /corpus /readback || fail "$alg roundtrip"
    $bb cat "$z/mm_stat"
    if [ "$alg" = lzokd-rle ] || [ "$alg" = lz4kd ]; then
        set -- $($bb cat "$z/mm_stat")
        [ "$1" -gt 0 ] && [ "$2" -lt "$1" ] || fail no-compression
    fi
    echo "ALICE_CODEC_PASS $alg"
    echo 1 > "$z/reset" || fail reset-after
done
echo ALICE_ZRAM_ROUNDTRIP_OK
$bb poweroff -f
SH
chmod 0755 "$tmp/root/init"
(cd "$tmp/root"; find . -print0 | cpio --null -o -H newc | gzip -1) > "$tmp/initramfs.gz"
timeout 600 qemu-system-x86_64 -machine accel=tcg -cpu "$cpu" -smp 4 -m 1536 \
    -kernel "$kernel/arch/x86/boot/bzImage" -initrd "$tmp/initramfs.gz" \
    -append "console=ttyS0 rdinit=/init panic=1 nokaslr" \
    -display none -serial stdio -monitor none -no-reboot 2>&1 | tee alice-zram-test.log
grep -qx 'ALICE_ZRAM_ROUNDTRIP_OK' <(tr -d '\r' < alice-zram-test.log)
for alg in lzokd-rle lz4kd lz4 zstd lzo-rle; do
    grep -qx "ALICE_CODEC_PASS $alg" <(tr -d '\r' < alice-zram-test.log)
done
if grep -Eq 'ALICE_ZRAM_TEST_FAILED|BUG:|Kernel panic|Oops:' alice-zram-test.log; then
    exit 1
fi
