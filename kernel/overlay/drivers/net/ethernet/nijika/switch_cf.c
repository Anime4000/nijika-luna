/* SPDX-FileCopyrightText: 2026 Andre Ziviani */
/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Source: https://github.com/AndreZiviani/odi-oss, kernel/extra/drivers/net/ethernet/odi/, */
/* commit 6aa8212479e2f3312003a5075f4791d95570694a, odi_switch_cf.c, odi_switch_platform.c. */
/* Changed for Nijika Luna, 2026-12-26: names, one row for each call. The registers around the
 * rows are written once with their last value, not with each rule and each step of the capture.
 */
/* The rows of the classifier and the VLAN table. Facts: docs/hw/bridge.md */
#include <linux/kernel.h>

#include "switch.h"
#include "switch_dal.h"

#define VLAN_ROWS		4096U
#define VLAN_ROW_RESET		0xf0U
#define VLAN_ROW_0		0xffU
#define VLAN_ROW_1		0x0003f800U

#define CLASSIFY_SETUP		0x1600cU
#define CLASSIFY_PATTERN_SEL(n)	(0x16010U + 4U * (n))	/* 1 bit for each row */
#define CLASSIFY_TEMPLATE_1	0x16034U
#define TEMPLATE_S_TAG		0x55U

/* The last value of each register that the capture writes around the rules */
static const struct { u32 off, val; } cf_state[] = {
	{ 0x13000, 0 },		/* each port takes all frames */
	{ 0x13004, 0xf },
	{ 0x13008, 0x18 },	/* no filter by VLAN, VID 0 and 4095 are tags */
	{ 0x1300c, 0 }, { 0x13010, 0 },	/* VID of the ports */
	{ 0x13020, 0 }, { 0x13024, 0 }, { 0x13028, 0 }, { 0x1302c, 0 },
	{ 0x2a000, 0 }, { 0x2a004, 0 }, { 0x2a008, 0 }, { 0x2a00c, 0 },
	/* S-tags: those of the ports, each port sees them */
	{ 0x14004, 0 }, { 0x14008, 0 }, { 0x1400c, 0x9 }, { 0x230c4, 0xf },
	/* Reserved multicast: forward */
	{ 0x1c038, 0 }, { 0x1c03c, 0x20 }, { 0x1c040, 0x20 }, { 0x1c044, 0 },
	{ 0x1c048, 0 }, { 0x1c04c, 0 }, { 0x1c050, 0 }, { 0x1c054, 0 }, { 0x1c058, 0 },
	{ 0x1c05c, 0 }, { 0x1c060, 0 }, { 0x1c064, 0 }, { 0x1c068, 0 }, { 0x1c06c, 0 },
	{ 0x1c070, 0 }, { 0x1c074, 0 }, { 0x1c078, 0 }, { 0x1c07c, 0 }, { 0x1c080, 0 },
	{ 0x1c030, 0 }, { 0x11058, 0 },
	{ 0x1c024, 0x7 },	/* unknown multicast does not go to the CPU */
};

/* Template bit of each row as last written: 32 rows share a register */
static u32 tmpl_bits[256 / 32];

int nj_sw_cf_start(void)
{
	/* What no other row matches on the way down: forward */
	static const u32 rule[2] = { NJ_SW_CF_W0_VALID, NJ_SW_CF_W1_DS };
	static const u32 mask[2] = { 0, 0 };
	static const u32 action[3] = { 0, 0x00240000, 0x80240000 };
	u32 i, v;
	int rc = 0;

	for (i = 0; i < ARRAY_SIZE(cf_state); i++)
		nj_switch_write(cf_state[i].off, cf_state[i].val);
	for (i = 0; i < 16; i++)	/* VLAN by protocol: VLAN 1, not in use */
		nj_switch_write(0x13030U + 4U * i, 1U << 1);
	nj_switch_update(0x17000U, 1U << 21, 0);
	/* Upstream without a rule: to the other ports. Tag actions on the PON port. */
	nj_switch_update(CLASSIFY_SETUP, 3U | 1U << 3, 1U | 1U << 3);
	nj_switch_write(CLASSIFY_TEMPLATE_1, TEMPLATE_S_TAG);
	for (i = 0; i < ARRAY_SIZE(tmpl_bits); i++) {
		tmpl_bits[i] = 0;
		nj_switch_write(CLASSIFY_PATTERN_SEL(i), 0);
	}

	for (i = 0; !rc && i < VLAN_ROWS; i++) {
		v = i == 0 ? VLAN_ROW_0 : i == 1 ? VLAN_ROW_1 :
		    i <= NJ_SW_VLAN_LAST_ROW ? 0 : VLAN_ROW_RESET;
		rc = nj_sw_vlan_row_set(i, v);
	}
	if (!rc)
		rc = nj_table_write(NJ_SW_TBL_CLS_RULE, NJ_SW_CF_DEFAULT_ROW, rule, 2);
	if (!rc)
		rc = nj_table_write(NJ_SW_TBL_CLS_MASK, NJ_SW_CF_DEFAULT_ROW, mask, 2);
	if (!rc)
		rc = nj_table_write(NJ_SW_TBL_CLS_DS_ACTION, NJ_SW_CF_DEFAULT_ROW, action, 3);
	return rc;
}

/* CLASSIFY_SETUP bits 12:5 are how many rows at the top have the second layout */
u32 nj_sw_cf_layout1_row(void)
{
	return 256U - ((nj_switch_read(CLASSIFY_SETUP) >> 5) & 0xffU);
}

int nj_sw_cf_write(u32 row, const struct nj_sw_cf_entry *e, bool first)
{
	u32 rule[2] = { e->rule[0] | NJ_SW_CF_W0_VALID, e->rule[1] };
	/* Bit 48 of the mask: 0 for a new row, 1 for one that is written again */
	u32 mask[2] = { e->mask[0] | (first ? 0 : NJ_SW_CF_W0_VALID), e->mask[1] };
	u32 *bits = &tmpl_bits[row / 32U], bit = 1U << (row % 32U);
	int rc;

	*bits = e->tmpl ? *bits | bit : *bits & ~bit;
	nj_switch_write(CLASSIFY_PATTERN_SEL(row / 32U), *bits);
	rc = nj_table_write(NJ_SW_TBL_CLS_RULE, row, rule, 2);
	if (!rc)
		rc = nj_table_write(NJ_SW_TBL_CLS_MASK, row, mask, 2);
	if (!rc)
		rc = nj_table_write(e->is_us ? NJ_SW_TBL_CLS_US_ACTION : NJ_SW_TBL_CLS_DS_ACTION,
				    row, e->action, 3);
	return rc;
}

int nj_sw_cf_del(u32 row, bool is_us)
{
	static const u32 zero[3] = { 0, 0, 0 };
	int rc = nj_table_write(NJ_SW_TBL_CLS_RULE, row, zero, 2);

	return rc ? rc : nj_table_write(is_us ? NJ_SW_TBL_CLS_US_ACTION : NJ_SW_TBL_CLS_DS_ACTION,
					row, zero, 3);
}

int nj_sw_vlan_row_set(u32 vid, u32 val)
{
	return nj_table_write(NJ_SW_TBL_VLAN_MEMBERS, vid, &val, 1);
}
