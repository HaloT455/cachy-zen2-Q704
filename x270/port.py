#!/usr/bin/env python3
"""Experimental native LZ4KD backend for CachyOS 7.2.8 x86_64."""
import hashlib
import pathlib
import sys
import urllib.request
root = pathlib.Path(sys.argv[1]).resolve()
z = root / 'drivers/block/zram'
blobs = {
    'lz4kd.h': 'cef922d1e1d4f600f1a2aa1e1a0604955e90d873',
    'lz4kd_private.h': '63b62f044ba14d0f6a97ed094022ce21565a26aa',
    'lz4kd_encode_private.h': 'becb1beeb9d0f6bdbe57dc070068b47020c320f3',
    'lz4kd_encode.c': '37ca9243ef042bd4d9566cb2d9bf29129fb1ff81',
    'lz4kd_decode.c': 'e3829eaa604982418659021710d6876b70148a30',
}
for name, expected in blobs.items():
    url = 'https://raw.githubusercontent.com/2108282/hyperos-lz4kd/main/lz4kd_module/' + name
    with urllib.request.urlopen(url, timeout=60) as f:
        data = f.read()
    sha = hashlib.sha1(b'blob '+str(len(data)).encode()+b'\0'+data).hexdigest()
    if sha != expected:
        raise SystemExit(f'Unexpected source hash for {name}: {sha}')
    target = root/'include/linux'/name if name == 'lz4kd.h' else z/name
    if target.exists():
        raise SystemExit(f'Refusing to overwrite {target}')
    target.write_bytes(data)

(z/'backend_lz4kd.c').write_text(r'''// SPDX-License-Identifier: GPL-2.0-only
#include <linux/kernel.h>
#include <linux/mm.h>
#include <linux/lz4kd.h>
#include <linux/string.h>
#include <linux/vmalloc.h>
#include "zcomp.h"

static int lz4kd_setup(struct zcomp_params *p)
{
    if (PAGE_SIZE != 4096 || p->dict_sz || p->level != ZCOMP_PARAM_NOT_SET)
        return -EINVAL;
    return 0;
}
static void lz4kd_release(struct zcomp_params *p) { }
static int lz4kd_create(struct zcomp_params *p, struct zcomp_ctx *ctx)
{
    ctx->context = vzalloc(lz4kd_encode_state_bytes_min());
    return ctx->context ? 0 : -ENOMEM;
}
static void lz4kd_destroy(struct zcomp_ctx *ctx)
{
    vfree(ctx->context);
    ctx->context = NULL;
}
static int lz4kd_compress_page(struct zcomp_params *p, struct zcomp_ctx *ctx,
                               struct zcomp_req *req)
{
    int n;
    if (req->src_len != PAGE_SIZE || req->dst_len < 2 * PAGE_SIZE)
        return -EINVAL;
    n = lz4kd_encode(ctx->context, req->src, req->dst,
                     req->src_len, req->dst_len, 0);
    if (n <= 0 || n >= PAGE_SIZE) {
        memcpy(req->dst, req->src, PAGE_SIZE);
        n = PAGE_SIZE;
    }
    req->dst_len = n;
    return 0;
}
static int lz4kd_decompress_page(struct zcomp_params *p, struct zcomp_ctx *ctx,
                                 struct zcomp_req *req)
{
    int n;
    if (!req->src_len || req->src_len >= PAGE_SIZE || req->dst_len != PAGE_SIZE)
        return -EINVAL;
    n = lz4kd_decode(req->src, req->dst, req->src_len, req->dst_len);
    return n == PAGE_SIZE ? 0 : -EINVAL;
}
const struct zcomp_ops backend_lz4kd = {
    .name = "lz4kd",
    .setup_params = lz4kd_setup,
    .release_params = lz4kd_release,
    .create_ctx = lz4kd_create,
    .destroy_ctx = lz4kd_destroy,
    .compress = lz4kd_compress_page,
    .decompress = lz4kd_decompress_page,
};
''')

def replace_once(path, old, new):
    s = path.read_text()
    if s.count(old) != 1:
        raise SystemExit(f'Unexpected source in {path}: {old!r}')
    path.write_text(s.replace(old, new, 1))

replace_once(z/'zcomp.c', '#include "backend_lz4.h"', '#include "backend_lz4.h"\nextern const struct zcomp_ops backend_lz4kd;')
replace_once(z/'zcomp.c', '\t&backend_lz4,\n#endif', '\t&backend_lz4,\n#endif\n#if IS_ENABLED(CONFIG_ZRAM_BACKEND_LZ4KD)\n\t&backend_lz4kd,\n#endif')
replace_once(z/'Kconfig', 'config ZRAM_BACKEND_LZ4HC\n', 'config ZRAM_BACKEND_LZ4KD\n\tbool "lz4kd compression support (experimental)"\n\tdepends on ZRAM && X86_64\n\nconfig ZRAM_BACKEND_LZ4HC\n')
replace_once(z/'Kconfig', 'def_bool !ZRAM_BACKEND_LZ4 &&', 'def_bool !ZRAM_BACKEND_LZ4KD && !ZRAM_BACKEND_LZ4 &&')
replace_once(z/'Kconfig', 'config ZRAM_DEF_COMP_LZ4HC\n', 'config ZRAM_DEF_COMP_LZ4KD\n\tbool "lz4kd"\n\tdepends on ZRAM_BACKEND_LZ4KD\n\nconfig ZRAM_DEF_COMP_LZ4HC\n')
replace_once(z/'Kconfig', '\tdefault "lz4hc" if', '\tdefault "lz4kd" if ZRAM_DEF_COMP_LZ4KD\n\tdefault "lz4hc" if')
with (z/'Makefile').open('a') as f:
    f.write('\nzram-$(CONFIG_ZRAM_BACKEND_LZ4KD) += backend_lz4kd.o lz4kd_encode.o lz4kd_decode.o\n')
print('LZ4KD backend wired; compilation and runtime checks still required.')
