/* SPDX-License-Identifier: GPL-2.0 */
#ifndef ALICE_LZOKD_RLE_H
#define ALICE_LZOKD_RLE_H
#ifdef __KERNEL__
#include <linux/types.h>
#else
#include <stdint.h>
#include <stddef.h>
typedef uint8_t u8;
#endif
#define ALICE_LZOKD_PAGE 4096U
#define ALICE_LZOKD_WORKSPACE 8192U
#define ALICE_LZOKD_HEADER 0xa2U
/* 4095 cannot be a valid backreference in a 4096-byte page with >=4 bytes
 * remaining. Reserve it as a single-stream explicit zero-run instruction.
 */
#define ALICE_LZOKD_ZERO 4095U
#define ALICE_LZOKD_MIN_MATCH 4U
unsigned int alice_lzokd_workspace(void);
int alice_lzokd_encode(void *work, const u8 *src, u8 *dst, unsigned int *len);
int alice_lzokd_decode(const u8 *src, unsigned int len, u8 *dst, unsigned int *out_len);
#endif
