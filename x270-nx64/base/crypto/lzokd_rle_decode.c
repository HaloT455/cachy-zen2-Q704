// SPDX-License-Identifier: GPL-2.0
/* ALICE LZOKD-RLE v2 single-stream checked decoder.
 * LZ4KD dictionary copies and LZO-RLE explicit zero fills share the same
 * instruction stream; no dispatch to another decoder.
 */
#include "lzokd_rle.h"
#include "../lib/lz4kd/lz4kd_private.h"
#ifdef __KERNEL__
#include <linux/errno.h>
#else
#include <errno.h>
#endif

#define FIELD_MAX 63U

/* Decode canonical one- or two-byte extension only. */
static inline const u8 *get_ext(const u8 *ip, const u8 *end,
				 unsigned int *v)
{
	unsigned int x, high;

	if (*v != FIELD_MAX)
		return ip;
	if (ip == end)
		return NULL;
	x = *ip++;
	if (x & 128) {
		if (ip == end)
			return NULL;
		high = *ip++;
		if (!high || high >= 128)
			return NULL;
		x = (x & 127) | high << 7;
	}
	if (x > ALICE_LZOKD_PAGE - FIELD_MAX)
		return NULL;
	*v += x;
	return ip;
}

/* A short literal often costs more in function-call overhead than copy.
 * Fast fixed-width copies may write ahead of the produced prefix, but
 * never outside the verified output page or compressed input. Subsequent
 * instructions overwrite the unproduced suffix before it can be referenced.
 */
static inline void copy_literals(u8 *op, const u8 *ip, unsigned int n,
				 u8 *out_end, const u8 *in_end)
{
	if (!n)
		return;
	if (n <= 8 && out_end - op >= 8 && in_end - ip >= 8)
		m_copy(op, ip, 8);
	else if (n <= 16 && out_end - op >= 16 && in_end - ip >= 16)
		m_copy(op, ip, 16);
	else if (n <= 32 && out_end - op >= 32 && in_end - ip >= 32)
		m_copy(op, ip, 32);
	else if (n <= 64 && out_end - op >= 64 && in_end - ip >= 64)
		m_copy(op, ip, 64);
	else
		m_copy(op, ip, n);
}

static inline void fill_zero(u8 *op, unsigned int n, u8 *out_end)
{
	if (n <= 16 && out_end - op >= 16)
		m_set(op, 0, 16);
	else if (n <= 32 && out_end - op >= 32)
		m_set(op, 0, 32);
	else if (n <= 64 && out_end - op >= 64)
		m_set(op, 0, 64);
	else if (n <= 128 && out_end - op >= 128)
		m_set(op, 0, 128);
	else
		m_set(op, 0, n);
}

/* Checked distances and bounded stores; no over-copy beyond page end.
 * Double an overlapping pattern with disjoint memcpy ranges.
 */
static inline void copy_match(u8 *op, unsigned int offset, unsigned int run, u8 *out_end)
{
	unsigned int done, n;

	if (offset == 1) {
		m_set(op, op[-1], run);
		return;
	}
	if (offset >= run) {
		if (run <= 8 && offset >= 8 && out_end - op >= 8)
			m_copy(op, op - offset, 8);
		else if (run <= 16 && offset >= 16 && out_end - op >= 16)
			m_copy(op, op - offset, 16);
		else
			m_copy(op, op - offset, run);
		return;
	}
	m_copy(op, op - offset, offset);
	done = offset;
	while (done < run) {
		n = min_u64(done, run - done);
		m_copy(op + done, op, n);
		done += n;
	}
}

int alice_lzokd_decode(const u8 *src, unsigned int len, u8 *dst,
			unsigned int *out_len)
{
	const u8 *ip = src;
	const u8 *end = src + len;
	u8 *op = dst;
	u8 *out_end = dst + ALICE_LZOKD_PAGE;

	if (*out_len < ALICE_LZOKD_PAGE)
		return -ENOSPC;
	if (len == ALICE_LZOKD_PAGE) {
		m_copy(dst, src, len);
		*out_len = ALICE_LZOKD_PAGE;
		return 0;
	}
	if (len < 4 || len >= ALICE_LZOKD_PAGE ||
	    *ip++ != ALICE_LZOKD_HEADER)
		return -EINVAL;
	while (ip < end) {
		unsigned int tag, offset, literal, match;

		if ((size_t)(end - ip) < 3)
			return -EINVAL;
		tag = ip[0] | ((unsigned int)ip[1] << 8) |
		      ((unsigned int)ip[2] << 16);
		ip += 3;
		offset = tag & 4095;
		match = (tag >> 12) & FIELD_MAX;
		literal = tag >> 18;
		ip = get_ext(ip, end, &literal);
		if (!ip || literal > (size_t)(end - ip) ||
		    literal > (size_t)(out_end - op))
			return -EINVAL;
		copy_literals(op, ip, literal, out_end, end);
		op += literal;
		ip += literal;
		ip = get_ext(ip, end, &match);
		if (!ip)
			return -EINVAL;
		if (!offset) {
			if (match || !literal || ip != end || op != out_end)
				return -EINVAL;
			*out_len = ALICE_LZOKD_PAGE;
			return 0;
		}
		match += ALICE_LZOKD_MIN_MATCH;
		if (match > (size_t)(out_end - op))
			return -EINVAL;
		if (offset == ALICE_LZOKD_ZERO) {
			fill_zero(op, match, out_end);
		} else {
			if (offset > (size_t)(op - dst))
				return -EINVAL;
			copy_match(op, offset, match, out_end);
		}
		op += match;
		if (op == out_end) {
			if (ip != end)
				return -EINVAL;
			*out_len = ALICE_LZOKD_PAGE;
			return 0;
		}
	}
	return -EINVAL;
}
