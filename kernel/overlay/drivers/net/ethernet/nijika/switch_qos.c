/* SPDX-FileCopyrightText: 2026 Andre Ziviani */
/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Source: https://github.com/AndreZiviani/odi-oss, kernel/extra/drivers/net/ethernet/odi/, */
/* commit 6aa8212479e2f3312003a5075f4791d95570694a, odi_switch_qos.c. */
/* Changed for Nijika Luna, 2026-12-26: names, only the queues and flows to the PON. */
/* The upstream queues of the PON. Facts: docs/hw/gpon.md and docs/hw/bridge.md. Each field is
 * changed alone: the start of the switch leaves the weight 1 on each queue, and T-CONT 16 with
 * queue 64 belongs to OMCI (gpon.c).
 */
#include <linux/kernel.h>
#include <linux/printk.h>

#include "gpon_cam.h"
#include "switch.h"
#include "switch_dal.h"

#define NJ_SW_PONQ_DRN_CMD		15U	/* DRN_CMD */
#define NJ_SW_PONQ_SID2QID		20U	/* PON_SID2QID: 7 bits per flow, 4 per word */
#define NJ_SW_PONQ_SIDVALID		37U	/* PON_SIDVALID: 1 bit per flow, 32 per word */
#define NJ_SW_PONQ_CIR_RATE		60U	/* PON_QID_CIR_RATE[queue] */
#define NJ_SW_PONQ_PIR_RATE		125U	/* PON_QID_PIR_RATE[queue] */
#define NJ_SW_PONQ_SCH_QMAP		190U	/* PON_SCH_QMAP[T-CONT]: its queue mask */
#define NJ_SW_PONQ_TCONT_EN		207U	/* PON_TCONT_EN: 1 bit per T-CONT */
#define NJ_SW_PONQ_WFQ_TYPE		208U	/* PON_WFQ_TYPE: 1 bit per queue, 1 = WFQ */
#define NJ_SW_PONQ_WFQ_WEIGHT		212U	/* PON_WFQ_WEIGHT: 10 bits per queue, 3 per word */
#define NJ_SW_PONQ_SID_GLB_TH		235U	/* PON_SID_GLB_TH: ON_TH 28:16, OFF_TH 12:0 */
#define NJ_SW_PONQ_SID_RPV_TH		236U	/* PON_SID_RPV_TH[flow]: same fields */

/* DRN_CMD: DRN_IDX 9:3 the queue, QUEUE_MODE 2 (drain one queue, not a
 * T-CONT), DRN_PS 1 (start), DRN_FLG 0 (set while the drain runs).
 */
#define NJ_SW_DRN_IDX_SHIFT		3U
#define NJ_SW_DRN_QUEUE_MODE		(1U << 2)
#define NJ_SW_DRN_PS			(1U << 1)
#define NJ_SW_DRN_FLG			(1U << 0)
/* The stock driver polls DRN_FLG up to 10000 times with no delay. */
#define NJ_SW_DRN_POLL_DELAY_US	1U
#define NJ_SW_DRN_POLL_US		10000U

#define NJ_SW_PONQ_WEIGHT_BITS		10U
#define NJ_SW_PONQ_WEIGHTS_PER_WORD	3U
#define NJ_SW_PONQ_TH_MASK		0x1fffU
#define NJ_SW_PONQ_TH_ON_SHIFT		16U
#define NJ_SW_PONQ_SID2QID_BITS	7U
#define NJ_SW_PONQ_SID2QID_PER_WORD	4U

/* The global PBO thresholds: ON = 7904 - (n - 1) * step and OFF = 7744 -
 * (n - 1) * step for n upstream data flows, where step is the per-flow ON
 * threshold of flow 0 (PON_SID_RPV_TH[0]); ON never goes below 2000, and
 * OFF is then 1840. The stock firmware computes them again for each flow
 * that comes or goes.
 */
#define NJ_SW_PONQ_GLB_ON_BASE		7904U
#define NJ_SW_PONQ_GLB_OFF_BASE	7744U
#define NJ_SW_PONQ_GLB_ON_FLOOR	2000U
#define NJ_SW_PONQ_GLB_OFF_FLOOR	1840U

static u32 ponq_off(u32 idx)
{
	return 0xf020a8U + 4U * idx;
}

static void ponq_rmw(u32 idx, u32 mask, u32 val)
{
	u32 v = nj_switch_read(ponq_off(idx));

	nj_switch_write(ponq_off(idx), (v & ~mask) | (val & mask));
}

static void ponq_drain(u32 pq)
{
	u32 last = 0;

	nj_switch_write(ponq_off(NJ_SW_PONQ_DRN_CMD),
		      (pq << NJ_SW_DRN_IDX_SHIFT) | NJ_SW_DRN_QUEUE_MODE | NJ_SW_DRN_PS);
	/* The stock driver gives up on the queue when the drain does not
	 * finish. This goes on with a warning instead: the replay this
	 * replaced never waited, and a queue not drained is an empty queue
	 * on every path that reaches here (a queue is added before any flow
	 * maps to it, and deleted after its flows are).
	 */
	if (nj_switch_wait(ponq_off(NJ_SW_PONQ_DRN_CMD), NJ_SW_DRN_FLG, 0,
			 NJ_SW_DRN_POLL_DELAY_US, NJ_SW_DRN_POLL_US, &last))
		pr_warn("nijika-bridge: PON queue %u: drain not done (DRN_CMD 0x%08x)\n",
			    pq, last);
}

static void ponq_wfq_type_set(u32 pq, bool wfq)
{
	ponq_rmw(NJ_SW_PONQ_WFQ_TYPE + pq / 32U, 1U << (pq % 32U), wfq ? 1U << (pq % 32U) : 0U);
}

static void ponq_wfq_weight_set(u32 pq, u32 weight)
{
	u32 shift = (pq % NJ_SW_PONQ_WEIGHTS_PER_WORD) * NJ_SW_PONQ_WEIGHT_BITS;

	ponq_rmw(NJ_SW_PONQ_WFQ_WEIGHT + pq / NJ_SW_PONQ_WEIGHTS_PER_WORD,
		 NJ_SW_PONQ_WEIGHT_MAX << shift, weight << shift);
}

/* A CIR or PIR in the register's units: one less than asked, except for
 * 0, 1 and the maximum, as the stock driver writes it.
 */
static void ponq_rate_set(u32 idx, u32 rate)
{
	if (rate > NJ_SW_PONQ_RATE_MAX)
		rate = NJ_SW_PONQ_RATE_MAX;
	if (rate != 0U && rate != 1U && rate != NJ_SW_PONQ_RATE_MAX)
		rate--;
	ponq_rmw(idx, NJ_SW_PONQ_RATE_MAX, rate);
}

void nj_sw_ponq_queue_add(u32 t, u32 lq, u32 pq, bool wfq,
			   u32 weight, u32 cir, u32 pir)
{
	u32 qmap = nj_switch_read(ponq_off(NJ_SW_PONQ_SCH_QMAP + t));

	if (qmap == 0U)
		ponq_rmw(NJ_SW_PONQ_TCONT_EN, 1U << t, 1U << t);
	if (!(qmap & (1U << lq))) {
		ponq_drain(pq);
		nj_switch_write(ponq_off(NJ_SW_PONQ_SCH_QMAP + t), qmap | (1U << lq));
	}
	/* Strict: the type, then weight 1. WFQ: the weight, then the type. */
	if (!wfq) {
		ponq_wfq_type_set(pq, 0);
		ponq_wfq_weight_set(pq, 1U);
	} else {
		ponq_wfq_weight_set(pq, weight);
		ponq_wfq_type_set(pq, 1);
	}
	ponq_rate_set(NJ_SW_PONQ_CIR_RATE + pq, cir);
	ponq_rate_set(NJ_SW_PONQ_PIR_RATE + pq, pir);
}

void nj_sw_ponq_queue_del(u32 t, u32 lq, u32 pq)
{
	u32 qmap;

	if (!(nj_switch_read(ponq_off(NJ_SW_PONQ_TCONT_EN)) & (1U << t)))
		return;
	qmap = nj_switch_read(ponq_off(NJ_SW_PONQ_SCH_QMAP + t));
	if (!(qmap & (1U << lq)))
		return;
	ponq_drain(pq);
	qmap &= ~(1U << lq);
	nj_switch_write(ponq_off(NJ_SW_PONQ_SCH_QMAP + t), qmap);
	if (qmap == 0U)
		ponq_rmw(NJ_SW_PONQ_TCONT_EN, 1U << t, 0U);
}

void nj_sw_ponq_sidvalid_set(u32 sid, bool valid)
{
	u32 bit = 1U << (sid % 32U);

	ponq_rmw(NJ_SW_PONQ_SIDVALID + sid / 32U, bit, valid ? bit : 0U);
}

void nj_sw_ponq_us_gem_set(u32 slot, u32 gem_port_id)
{
	nj_switch_write(NJ_US_GEM_PORT(slot), gem_port_id);
}

void nj_sw_ponq_sid2qid_set(u32 sid, u32 pq)
{
	u32 shift = (sid % NJ_SW_PONQ_SID2QID_PER_WORD) * NJ_SW_PONQ_SID2QID_BITS;

	ponq_rmw(NJ_SW_PONQ_SID2QID + sid / NJ_SW_PONQ_SID2QID_PER_WORD,
		 0x7fU << shift, pq << shift);
}

void nj_sw_ponq_glb_th_set(u32 nflows)
{
	u32 step = (nj_switch_read(ponq_off(NJ_SW_PONQ_SID_RPV_TH)) >> NJ_SW_PONQ_TH_ON_SHIFT) &
			NJ_SW_PONQ_TH_MASK;
	u32 on = NJ_SW_PONQ_GLB_ON_FLOOR, off = NJ_SW_PONQ_GLB_OFF_FLOOR;
	u32 drop;

	if (nflows == 0U)
		nflows = 1U;
	drop = (nflows - 1U) * step;
	if (drop <= NJ_SW_PONQ_GLB_ON_BASE - NJ_SW_PONQ_GLB_ON_FLOOR) {
		on = NJ_SW_PONQ_GLB_ON_BASE - drop;
		off = NJ_SW_PONQ_GLB_OFF_BASE - drop;
	}
	ponq_rmw(NJ_SW_PONQ_SID_GLB_TH, NJ_SW_PONQ_TH_MASK << NJ_SW_PONQ_TH_ON_SHIFT,
		 on << NJ_SW_PONQ_TH_ON_SHIFT);
	ponq_rmw(NJ_SW_PONQ_SID_GLB_TH, NJ_SW_PONQ_TH_MASK, off);
}
