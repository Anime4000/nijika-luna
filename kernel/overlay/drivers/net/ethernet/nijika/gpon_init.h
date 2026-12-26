/* SPDX-FileCopyrightText: 2026 Andre Ziviani */
/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Source: https://github.com/AndreZiviani/odi-oss, kernel/extra/drivers/net/ethernet/odi/odi_gpon_init.h, */
/* commit 6aa8212479e2f3312003a5075f4791d95570694a. */
/* Changed for Nijika Luna, 2026-12-26: names, only the reset and the clean of the tables. */
/* gpon_init.h -- the reset of the GPON MAC and the clean of its tables, see gpon_init.c. */
#ifndef NJ_GPON_INIT_H
#define NJ_GPON_INIT_H

/* Rows in use, and type words that are not 0 */
struct nj_gpon_table_count {
	unsigned int gem, alloc, mcast, type;
};

struct nj_gpon_clean_report {
	struct nj_gpon_table_count before, after;
	unsigned int passes;
};

/* The stock driver read the register about 100 times until the reset was complete. The
 * limit is about 20 ms, 1 us for each read.
 */
#define NJ_GPON_INIT_RESET_POLLS	20000U
/* 0 and the number of reads, or -ETIMEDOUT */
int nj_gpon_init_reset_wait(unsigned int *polls);

/* Clears all rows and reads them back, a second time when a row is left. 0, -EIO when a row
 * is left after that, -ETIMEDOUT when the block does not answer.
 */
int nj_gpon_init_clean_tables(struct nj_gpon_clean_report *r);

#endif
