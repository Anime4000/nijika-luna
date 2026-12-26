/* SPDX-FileCopyrightText: 2026 Andre Ziviani */
/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Source: https://github.com/AndreZiviani/odi-oss, kernel/extra/drivers/net/ethernet/odi/ */
/* odi_switch_tbl.c, commit 6aa8212479e2f3312003a5075f4791d95570694a. */
/* Changed for Nijika Luna, 2026-12-26: names, only the engine for table rows, the lock is that of bridge.c, the ACL. */
/* One row of a table of the switch: write and read. Facts: docs/hw/switch.md, docs/hw/bridge.md */
#include <linux/errno.h>
#include <linux/kernel.h>
#include <linux/printk.h>

#include "switch.h"
#include "switch_dal.h"

/* 1000 reads, 1 us apart */
#define TABLE_POLL_DELAY_US	1U
#define TABLE_POLL_US		1000U

struct nj_table_desc {
	u32 kind, rows, words, offset;
};

static const struct nj_table_desc nj_table_desc[] = {
	[NJ_SW_TBL_CLS_DS_ACTION]	= { 5, 256, 3, 0 },
	[NJ_SW_TBL_CLS_US_ACTION]	= { 5, 256, 3, 0 },
	[NJ_SW_TBL_CLS_MASK]		= { 4, 256, 2, 0 },
	[NJ_SW_TBL_CLS_RULE]		= { 4, 256, 2, 256 },
	[NJ_SW_TBL_VLAN_MEMBERS]	= { 1, 4096, 1, 0 },
	[NJ_SW_TBL_ACL_ZEROS]		= { 2, 96, 5, 0 },
	[NJ_SW_TBL_ACL_ONES]		= { 2, 96, 5, 128 },
	[NJ_SW_TBL_ACL_ACTION]		= { 3, 96, 3, 0 },
};

static int table_go(const struct nj_table_desc *desc, u32 index, bool write)
{
	u32 ctrl = nj_switch_read(NJ_SW_TABLE_CMD_OFF);
	int rc;

	ctrl &= ~(NJ_SW_TABLE_CMD_ROW_MASK | NJ_SW_TABLE_CMD_METHOD_MASK |
		  NJ_SW_TABLE_CMD_IS_WRITE | NJ_SW_TABLE_CMD_KIND_MASK);
	ctrl |= (index + desc->offset) << NJ_SW_TABLE_CMD_ROW_SHIFT;
	ctrl |= NJ_SW_TABLE_CMD_BY_ROW | (write ? NJ_SW_TABLE_CMD_IS_WRITE : 0) | desc->kind;
	nj_switch_write(NJ_SW_TABLE_CMD_OFF, ctrl | NJ_SW_TABLE_CMD_START);

	rc = nj_switch_wait(NJ_SW_TABLE_STATUS_OFF, NJ_SW_TABLE_STATUS_IN_PROGRESS, 0,
			    TABLE_POLL_DELAY_US, TABLE_POLL_US, NULL);
	if (rc)
		pr_err_ratelimited("nijika-bridge: table %u row %u timed out\n", desc->kind, index);
	return rc;
}

/* The words go in from the last one to the first one, as in the captured writes. The caller
 * holds the lock of bridge.c: there is one engine for all tables.
 */
int nj_table_write(enum nj_sw_table table, u32 index, const u32 *data, u32 n_words)
{
	const struct nj_table_desc *desc = &nj_table_desc[table];
	u32 i;

	if (n_words != desc->words || index >= desc->rows)
		return -EINVAL;
	for (i = 0; i < n_words; i++)
		nj_switch_write(NJ_SW_TABLE_WRITE_WORD(i), data[n_words - 1U - i]);
	return table_go(desc, index, true);
}
