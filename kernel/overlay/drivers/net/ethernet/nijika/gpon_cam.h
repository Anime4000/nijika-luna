/* SPDX-License-Identifier: GPL-2.0-only */
/* SPDX-FileCopyrightText: 2026 Anime4000, ryukura (https://github.com/ryukora) */
/* The tables of the GPON MAC, see docs/hw/gpon.md, "Tables for GEM ports and Alloc-IDs". */
#ifndef NIJIKA_GPON_CAM_H
#define NIJIKA_GPON_CAM_H

#include <linux/bits.h>
#include <linux/types.h>

/* The three tables with a control word, by the offset of that word */
#define NJ_CAM_ALLOC		0x7010c0
#define NJ_CAM_GEM		0x701100
#define NJ_CAM_MCAST		0x704084
#define NJ_CAM_ALLOC_ROWS	32
#define NJ_CAM_GEM_ROWS		128
#define NJ_CAM_MCAST_ROWS	256
/* From the control word to the value that is written, and to the one that was read */
#define NJ_CAM_TO_WRITE		0x4
#define NJ_CAM_WAS_READ		0xc
#define NJ_CAM_ID		0xfff	/* GEM port or Alloc-ID in both */

enum nj_cam_op { NJ_CAM_WRITE = 1, NJ_CAM_READ, NJ_CAM_CLEAR };

#define NJ_GEM_TYPE(row)	(0x701400 + 4 * (row))
#define  NJ_GEM_TYPE_OMCI	BIT(2)
#define  NJ_GEM_TYPE_DECRYPT	BIT(4)
#define NJ_US_GEM_PORT(flow)	(0x706400 + 4 * (flow))
#define NJ_OMCI_QUEUE_ON	0xf02144	/* flow 64 may send */
/* The upstream side of OMCI: T-CONT 16, queue 64. docs/hw/gpon.md, "Upstream queues" */
#define NJ_PONQ_DRAIN		0xf020e4
#define  NJ_PONQ_DRAIN_RUNS	BIT(0)
#define NJ_PONQ_TCONT_QUEUES(t)	(0xf023a0 + 4 * (t))
#define NJ_PONQ_TCONT_ON	0xf023e4

/* One request. value is for a write. used, when given, says after a read whether the
 * row is in use. 0, or -ETIMEDOUT. The caller holds the lock of the GPON driver.
 */
int nj_cam(u32 cam, enum nj_cam_op op, u32 row, u32 value, bool *used);
/* What the last read found */
u32 nj_cam_value(u32 cam);

#endif
