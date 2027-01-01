#!/usr/bin/env python3
"""Native x86-64 ZRAM adapter for NX64 R2 (bitstream-preserving fast paths)."""
import pathlib
import sys
root = pathlib.Path(sys.argv[1]).resolve()
codec = pathlib.Path(sys.argv[2]).resolve()
z = root / 'drivers/block/zram'

def replace_once(path, old, new):
    text = path.read_text()
    if text.count(old) != 1:
        raise SystemExit(f"Unexpected upstream contents in {path}: {old!r}")
    path.write_text(text.replace(old, new, 1))

def create(path, data):
    if path.exists():
        raise SystemExit(f"Refusing overwrite: {path}")
    path.write_text(data)

# Only the include path changes; the six algorithm translation units retain
# the tested NX64 R2 logic. R1's LZ4KD remains independent.
for suffix in ('encode.c', 'decode.c', 'adaptive.c', 'compact.c', 'wordpack.c', 'nx63.c'):
    name = 'lzokd_rle_' + suffix
    data = (codec / 'crypto' / name).read_text()
    data = data.replace('../lib/lz4kd/lz4kd_private.h', 'alice_lz4kd_private.h')
    create(z / name, data)
create(z / 'lzokd_rle.h', (codec / 'crypto/lzokd_rle.h').read_text())
helper = (codec / 'lib/lz4kd/lz4kd_private.h').read_text()
# Kernel build uses the kernel-provided definitions rather than libc stddef.
helper = helper.replace('#include <stddef.h>\n\ntypedef uint64_t uint_fast32_t;', '#include <linux/stddef.h>\n\ntypedef uint64_t uint_fast32_t;')
create(z / 'alice_lz4kd_private.h', helper)
create(z / 'backend_alice_nx64.c', r'''// SPDX-License-Identifier: GPL-2.0-only
#include <linux/errno.h>
#include <linux/mm.h>
#include <linux/string.h>
#include <linux/vmalloc.h>
#include "zcomp.h"
#include "lzokd_rle.h"

static int nx64_setup(struct zcomp_params *p)
{
    if (PAGE_SIZE != ALICE_LZOKD_PAGE || p->dict_sz ||
        p->level != ZCOMP_PARAM_NOT_SET)
        return -EINVAL;
    return 0;
}

static void nx64_release(struct zcomp_params *p) { }

static int nx64_create(struct zcomp_params *p, struct zcomp_ctx *ctx)
{
    ctx->context = vzalloc(alice_lzokd_workspace());
    return ctx->context ? 0 : -ENOMEM;
}

static void nx64_destroy(struct zcomp_ctx *ctx)
{
    vfree(ctx->context);
    ctx->context = NULL;
}

static int nx64_compress(struct zcomp_params *p, struct zcomp_ctx *ctx,
                         struct zcomp_req *req)
{
    unsigned int n = 2 * ALICE_LZOKD_PAGE;
    int rc;

    if (req->src_len != ALICE_LZOKD_PAGE || req->dst_len < n)
        return -EINVAL;
    rc = alice_lzokd_encode(ctx->context, req->src, req->dst, &n);
    if (rc)
        return rc;
    if (!n || n > 2 * ALICE_LZOKD_PAGE)
        return -EINVAL;
    /* Native ZRAM stores incompressible pages without a codec stream. */
    if (n >= ALICE_LZOKD_PAGE) {
        memcpy(req->dst, req->src, ALICE_LZOKD_PAGE);
        n = ALICE_LZOKD_PAGE;
    }
    req->dst_len = n;
    return 0;
}

static int nx64_decompress(struct zcomp_params *p, struct zcomp_ctx *ctx,
                           struct zcomp_req *req)
{
    unsigned int n = ALICE_LZOKD_PAGE;
    int rc;

    if (!req->src_len || req->src_len > ALICE_LZOKD_PAGE ||
        req->dst_len != n)
        return -EINVAL;
    rc = alice_lzokd_decode(ctx->context, req->src, req->src_len, req->dst, &n);
    if (rc)
        return rc;
    return n == ALICE_LZOKD_PAGE ? 0 : -EINVAL;
}

const struct zcomp_ops backend_alice_nx64 = {
    .name = "lzokd-rle",
    .setup_params = nx64_setup,
    .release_params = nx64_release,
    .create_ctx = nx64_create,
    .destroy_ctx = nx64_destroy,
    .compress = nx64_compress,
    .decompress = nx64_decompress,
};
''')
replace_once(z/'zcomp.c', 'extern const struct zcomp_ops backend_lz4kd;',
             'extern const struct zcomp_ops backend_lz4kd;\nextern const struct zcomp_ops backend_alice_nx64;')
replace_once(z/'zcomp.c', '\t&backend_lz4kd,\n#endif',
             '\t&backend_lz4kd,\n#endif\n#if IS_ENABLED(CONFIG_ZRAM_BACKEND_ALICE_NX64)\n\t&backend_alice_nx64,\n#endif')
replace_once(z/'Kconfig', 'config ZRAM_BACKEND_LZ4HC\n',
             'config ZRAM_BACKEND_ALICE_NX64\n\tbool "ALICE NX64 LZOKD-RLE compression support"\n\tdepends on ZRAM && X86_64\n\nconfig ZRAM_BACKEND_LZ4HC\n')
replace_once(z/'Kconfig', 'def_bool !ZRAM_BACKEND_LZ4KD &&',
             'def_bool !ZRAM_BACKEND_ALICE_NX64 && !ZRAM_BACKEND_LZ4KD &&')
replace_once(z/'Kconfig', 'config ZRAM_DEF_COMP_LZ4HC\n',
             'config ZRAM_DEF_COMP_ALICE_NX64\n\tbool "lzokd-rle (ALICE NX64)"\n\tdepends on ZRAM_BACKEND_ALICE_NX64\n\nconfig ZRAM_DEF_COMP_LZ4HC\n')
replace_once(z/'Kconfig', '\tdefault "lz4hc" if',
             '\tdefault "lzokd-rle" if ZRAM_DEF_COMP_ALICE_NX64\n\tdefault "lz4hc" if')
with (z/'Makefile').open('a') as f:
    f.write('\nzram-$(CONFIG_ZRAM_BACKEND_ALICE_NX64) += backend_alice_nx64.o lzokd_rle_encode.o lzokd_rle_decode.o lzokd_rle_adaptive.o lzokd_rle_compact.o lzokd_rle_wordpack.o lzokd_rle_nx63.o\n')
    for name in ('adaptive', 'compact', 'wordpack', 'nx63'):
        f.write(f'CFLAGS_lzokd_rle_{name}.o += -Wno-declaration-after-statement -Wframe-larger-than=1024 -Werror=frame-larger-than\n')
print('ALICE NX64 native zcomp backend wired; build and guest test required.')
