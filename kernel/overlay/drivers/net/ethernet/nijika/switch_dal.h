/* SPDX-FileCopyrightText: 2026 Andre Ziviani */
/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Source: https://github.com/AndreZiviani/odi-oss, kernel/extra/drivers/net/ethernet/odi/, */
/* commit 6aa8212479e2f3312003a5075f4791d95570694a, odi_switch_dal.h and odi_switch_hw.h. */
/* Changed for Nijika Luna, 2026-12-26: names, only what bridge.c uses. */
/* The rows of the classifier and the VLAN table, and the PON queues. Fields: docs/hw/bridge.md */
#ifndef NJ_SWITCH_DAL_H
#define NJ_SWITCH_DAL_H

#include <linux/types.h>

/* --- switch_tbl.c */

#define NJ_SW_TABLE_CMD_OFF		0x12000U
#define  NJ_SW_TABLE_CMD_START		(1U << 31)
#define  NJ_SW_TABLE_CMD_ROW_SHIFT	9
#define  NJ_SW_TABLE_CMD_ROW_MASK	(0xfffU << 9)
#define  NJ_SW_TABLE_CMD_METHOD_MASK	(7U << 4)
#define  NJ_SW_TABLE_CMD_BY_ROW		(1U << 4)
#define  NJ_SW_TABLE_CMD_IS_WRITE	(1U << 3)
#define  NJ_SW_TABLE_CMD_KIND_MASK	7U
#define NJ_SW_TABLE_STATUS_OFF		0x12004U
#define  NJ_SW_TABLE_STATUS_IN_PROGRESS	(1U << 13)
#define NJ_SW_TABLE_WRITE_WORD(n)	(0x12008U + 4U * (n))

enum nj_sw_table {
	NJ_SW_TBL_CLS_DS_ACTION,
	NJ_SW_TBL_CLS_US_ACTION,
	NJ_SW_TBL_CLS_MASK,
	NJ_SW_TBL_CLS_RULE,
	NJ_SW_TBL_VLAN_MEMBERS,
	NJ_SW_TBL_ACL_ZEROS,	/* bits that must be 0 */
	NJ_SW_TBL_ACL_ONES,	/* bits that must be 1, and the valid bit */
	NJ_SW_TBL_ACL_ACTION,
};

/* 0, -ETIMEDOUT, or -EINVAL for a wrong row or number of words */
int nj_table_write(enum nj_sw_table table, u32 index, const u32 *data, u32 n_words);

/* --- switch_cf.c */

/* Match and action of one row. Word 0 is the most significant one. */
struct nj_sw_cf_entry {
	u32 rule[2], mask[2], action[3];
	u8 used, is_us, tmpl;	/* tmpl 1: the row compares the S-tag */
};

#define NJ_SW_CF_FIRST_ROW		64U
#define NJ_SW_CF_LAST_ROW		254U
#define NJ_SW_CF_DEFAULT_ROW		255U

#define NJ_SW_CF_W0_VALID		(1U << 16)
#define NJ_SW_CF_W0_ET_MASK		0xffffU
#define NJ_SW_CF_W1_DS			(1U << 31)
#define NJ_SW_CF_W1_VID_SHIFT		11
#define NJ_SW_CF_W1_VID_MASK		(0xfffU << NJ_SW_CF_W1_VID_SHIFT)
#define NJ_SW_CF_W1_PRI_SHIFT		8
#define NJ_SW_CF_W1_PRI_MASK		(0x7U << NJ_SW_CF_W1_PRI_SHIFT)
#define NJ_SW_CF_W1_STAG		(1U << 4)
#define NJ_SW_CF_W1_CTAG		(1U << 3)
#define NJ_SW_CF_W1_UNI_MASK		0x7U

#define NJ_SW_CF_A1_CPRI_ACT_SHIFT	21
#define NJ_SW_CF_A1_CVID_ACT_SHIFT	18
#define NJ_SW_CF_A1_C_PRI_SHIFT		15
#define NJ_SW_CF_A1_C_VID_SHIFT		3
#define NJ_SW_CF_A1_CACT_SHIFT		1
#define NJ_SW_CF_A2_US_FLOW_SHIFT	24	/* 7 bits */
#define NJ_SW_CF_A2_US_SID_ACT		(1U << 23)
#define NJ_SW_CF_A2_DS_PMSK_SHIFT	27	/* 4 bits */
#define NJ_SW_CF_A2_CSVID_ACT_SHIFT	21
#define NJ_SW_CF_A2_CSPRI_ACT_SHIFT	18
#define NJ_SW_CF_A2_CS_PRI_SHIFT	15
#define NJ_SW_CF_A2_CS_VID_SHIFT	3

#define NJ_SW_CF_CACT_ADD		1U
#define NJ_SW_CF_CACT_DEL		2U
#define NJ_SW_CF_CACT_TRANSPARENT	3U
#define NJ_SW_CF_CSACT_ADD		1U	/* TPID 0x88a8 */
#define NJ_SW_CF_CSACT_DEL		3U
#define NJ_SW_CF_CSACT_TRANSPARENT	4U
#define NJ_SW_CF_DS_UNI_ACT_FWD		3U	/* bits 32:31, in two words */

/* A row of the VLAN table: members, and those that send without a tag */
#define NJ_SW_VLAN_ROW(mbr, untag)	(((mbr) & 0xfU) | (((untag) & 0xfU) << 4))
#define NJ_SW_VLAN_LAST_ROW		4094U

/* The state that the rules need, once before the first one */
int nj_sw_cf_start(void);
/* The first row that can compare an EtherType */
u32 nj_sw_cf_layout1_row(void);
int nj_sw_cf_write(u32 row, const struct nj_sw_cf_entry *e, bool first);
int nj_sw_cf_del(u32 row, bool is_us);
int nj_sw_vlan_row_set(u32 vid, u32 val);

/* --- switch_qos.c */

/* 65 queues: T-CONT 0 to 7 have the queues 0 to 31, 8 to 15 the queues 32 to 63 */
#define NJ_SW_PONQ_TCONTS		16U
#define NJ_SW_PONQ_GROUP_TCONTS		8U
#define NJ_SW_PONQ_GROUP_QUEUES		32U
#define NJ_SW_PONQ_WEIGHT_MAX		0x3ffU
#define NJ_SW_PONQ_RATE_MAX		0x3ffffU	/* no limit */

/* lq: the queue in its group, pq: its number. A strict queue has the weight 1. */
void nj_sw_ponq_queue_add(u32 t, u32 lq, u32 pq, bool wfq, u32 weight, u32 cir, u32 pir);
/* Its flows are off before this */
void nj_sw_ponq_queue_del(u32 t, u32 lq, u32 pq);
void nj_sw_ponq_us_gem_set(u32 flow, u32 gem_port_id);
void nj_sw_ponq_sidvalid_set(u32 flow, bool valid);
void nj_sw_ponq_sid2qid_set(u32 flow, u32 pq);
void nj_sw_ponq_glb_th_set(u32 nflows);

#endif
