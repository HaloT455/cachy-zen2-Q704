// SPDX-License-Identifier: GPL-2.0
/*
 * ALICE LZOKD-RLE v2: unified LZ/RLE page stream.
 * LZ4KD's 4096-entry 5-byte hash and adaptive match search are derived
 * from Huawei Technologies Co., Ltd. 2022 LZ4KD (in lib/lz4kd).
 * Explicit zero-run detection uses the word/CTZ technique from Linux LZO-RLE
 * (Markus F.X.J. Oberhumer 1996-2012, kernel LZO and Arm contributors).
 * The token format and integration are new. Neither backend is invoked.
 */
#include "lzokd_rle.h"
#include "../lib/lz4kd/lz4kd_private.h"
#ifdef __KERNEL__
#include <linux/errno.h>
#else
#include <errno.h>
#endif

#define HT_LOG2 12U
#define STEP_LOG2 5U
#define FIELD_MAX 63U

unsigned int alice_lzokd_workspace(void)
{
	return ALICE_LZOKD_WORKSPACE;
}

/* Same stream uses compact bounded base-128 extensions for long literals,
 * matches and zero runs. Page bounds guarantee at most two bytes.
 */
static inline unsigned int ext_size(unsigned int v)
{
	return v < FIELD_MAX ? 0 : (v - FIELD_MAX < 128 ? 1 : 2);
}

static inline u8 *put_ext(u8 *op, unsigned int v)
{
	if (v >= FIELD_MAX) {
		v -= FIELD_MAX;
		if (v >= 128) {
			*op++ = (v & 127) | 128;
			v >>= 7;
		}
		*op++ = v;
	}
	return op;
}

/* Short literal spans are exact-width copies. No generic memcpy and
 * no writes outside the encoded span, including 0-length literals.
 */
static inline void emit_literals(u8 *op, const u8 *p, unsigned int n)
{
	if (n >= 8 && n <= 16) {
		m_copy(op, p, 8);
		m_copy(op + n - 8, p + n - 8, 8);
	} else if (n >= 4 && n < 8) {
		m_copy(op, p, 4);
		m_copy(op + n - 4, p + n - 4, 4);
	} else if (n < 4) {
		if (n & 2)
			m_copy(op, p, 2);
		if (n & 1)
			op[n - 1] = p[n - 1];
	} else {
		m_copy(op, p, n);
	}
}

/* LZ4KD 24-bit tag: 12 offset bits, six match bits, six literal bits.
 * 0 is terminal (match code must be 0), 4095 is explicit zero run.
 * Literal extension precedes literals; match extension follows literals.
 */
static inline u8 *emit(u8 *op, const u8 *end, const u8 *start,
		       unsigned int literals, unsigned int offset,
		       unsigned int run)
{
	unsigned int m = run - ALICE_LZOKD_MIN_MATCH;
	unsigned int need = 3 + literals + ext_size(literals) + ext_size(m);
	unsigned int tag;

	if (need > (size_t)(end - op))
		return NULL;
	tag = offset | ((m < FIELD_MAX ? m : FIELD_MAX) << 12) |
		((literals < FIELD_MAX ? literals : FIELD_MAX) << 18);
	op[0] = tag;
	op[1] = tag >> 8;
	op[2] = tag >> 16;
	op = put_ext(op + 3, literals);
	emit_literals(op, start, literals);
	return put_ext(op + literals, m);
}

/* Word-at-a-time match extension, bounded on both sides since q < r. */
static inline const u8 *match_end(const u8 *q, const u8 *r,
				  const u8 *end)
{
	while ((size_t)(end - r) >= 8) {
		uint64_t x = read8_at(q) ^ read8_at(r);

		if (x)
			return r + (__builtin_ctzll(x) >> 3);
		q += 8;
		r += 8;
	}
	while (r < end && *q == *r) {
		q++;
		r++;
	}
	return r;
}

/* LZO-RLE's long-zero-run scan strategy: test four words at once,
 * then pinpoint the first nonzero byte using trailing-zero count.
 */
static inline const u8 *zero_end(const u8 *r, const u8 *end)
{
	while ((size_t)(end - r) >= 32) {
		if (read8_at(r) | read8_at(r + 8) |
		    read8_at(r + 16) | read8_at(r + 24))
			break;
		r += 32;
	}
	while ((size_t)(end - r) >= 8) {
		uint64_t word = read8_at(r);

		if (word)
			return r + (__builtin_ctzll(word) >> 3);
		r += 8;
	}
	while (r < end && !*r)
		r++;
	return r;
}

/* Search is token-based within ONE codec, not selection between codecs.
 * Dictionary and zero instructions can freely interleave in a page.
 */
static inline bool token(const u8 *base, uint16_t *ht, const u8 *r,
			 const u8 *end, unsigned int *offset,
			 const u8 **finish)
{
	uint64_t word = read8_at(r);
	unsigned int h = hash64v_5b(word, HT_LOG2);
	const u8 *q = base + ht[h];

	ht[h] = r - base;
	if (unlikely(!word)) {
		const u8 *z = zero_end(r + 8, end);

		*offset = ALICE_LZOKD_ZERO;
		*finish = z;
		/* If a dictionary match spans the end of the zero run, use
		 * the longer match, avoiding unnecessary token fragmentation.
		 */
		if (q < r && z < end &&
		    read4_at(q) == 0 && q[z - r] == *z) {
			const u8 *m = match_end(q + 4, r + 4, end);

			if (m > z) {
				*offset = r - q;
				*finish = m;
			}
		}
		return true;
	}
	if (q < r && equal4pv(q, word)) {
		*offset = r - q;
		*finish = match_end(q + 4, r + 4, end);
		return true;
	}
	/* A four-to-seven-byte zero run can still be represented without
	 * any prior zero in the dictionary.
	 */
	if (unlikely((uint32_t)word == 0)) {
		*offset = ALICE_LZOKD_ZERO;
		*finish = zero_end(r + 4, end);
		return true;
	}
	return false;
}

int alice_lzokd_encode(void *work, const u8 *src, u8 *dst, unsigned int *len)
{
	uint16_t *ht = work;
	const u8 *end = src + ALICE_LZOKD_PAGE;
	const u8 *safe = end - 16;
	const u8 *literal = src;
	const u8 *r = src;
	u8 *op = dst + 1;
	const u8 *out_end = dst + ALICE_LZOKD_PAGE - 1;

	if (*len < 2 * ALICE_LZOKD_PAGE)
		return -ENOSPC;
	m_set(ht, 0, ALICE_LZOKD_WORKSPACE);
	dst[0] = ALICE_LZOKD_HEADER;
	while (r <= safe) {
		const u8 *finish = NULL;
		unsigned int offset = 0;
		unsigned int step = 1U << STEP_LOG2;

		for (;;) {
			if (token(src, ht, r, end, &offset, &finish))
				break;
			r++;
			if (r > safe)
				goto tail;
			if (token(src, ht, r, end, &offset, &finish))
				break;
			if ((++step >> STEP_LOG2) > (size_t)(safe - r))
				goto tail;
			r += step >> STEP_LOG2;
			if (r > safe)
				goto tail;
		}
		/* Recover any leading zeros skipped by the adaptive search. */
		if (offset == ALICE_LZOKD_ZERO)
			while (r > literal && !r[-1])
				r--;
		op = emit(op, out_end, literal, r - literal, offset, finish - r);
		if (!op)
			goto raw;
		r = literal = finish;
		if (r > safe)
			break;
		ht[hash64_5b(r - 1, HT_LOG2)] = r - 1 - src;
	}
tail:
	if (literal != end) {
		op = emit(op, out_end, literal, end - literal, 0,
			  ALICE_LZOKD_MIN_MATCH);
		if (!op)
			goto raw;
	}
	*len = op - dst;
	return 0;
raw:
	m_copy(dst, src, ALICE_LZOKD_PAGE);
	*len = ALICE_LZOKD_PAGE;
	return 0;
}
