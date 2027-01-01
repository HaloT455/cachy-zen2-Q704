# ALICE X270 NX64 native ZRAM experiment

Base: X270 R1 commit 42da0706596c309913dce08a65c599a02e9cac26; CachyOS 7.2.8-1 commit 2b929db2eff77a4b1801fc43f6cc736728fd1706.
Codec: NX64 build 52806796883, exact NX63 memory delta based on NX52 source a08bb26e3202a7d338d169e9ba95deddbea5489f and verified NX58/NX59/NX63 patches. NX64 Bluetooth/UART and Samsung-specific drivers are intentionally excluded.
Native zcomp_ops backend named lzokd-rle, default selected in the experimental package. R1 LZ4KD, LZ4, ZSTD and LZO-RLE are preserved. 28 KiB scratch per context; no allocations on encode/decode hot path.
CI gates: existing NX63 x86 ASAN/UBSAN regression, real Debian package build, QEMU multi-codec round-trip with extra word-pattern corpus. Guest tests are not physical X270 tests or performance evidence. No changes to CPU governor, thermal or GPU or power permissions. Keep original kernel installed and select it at boot if regression.

This branch is based directly on the X270 R1 source and builds in HaloT455/cachy-zen2-Q704. No Samsung-only patches, firmware, boot images or private credentials are included.
