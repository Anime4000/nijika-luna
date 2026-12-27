/* SPDX-License-Identifier: GPL-2.0-only */
/* SPDX-FileCopyrightText: 2026 Anime4000, ryukura (https://github.com/ryukora) */
#ifndef NJ_BRIDGE_H
#define NJ_BRIDGE_H
#include <linux/types.h>
#include <linux/nijika_bridge.h>

/* The number of queues that wait, or an error */
int nj_bridge_set(const struct nj_bridge *want);

/* ponnet.c. The PPPoE client of this unit has this VLAN and flow, and a flow for all that is
 * not IP. 0: none
 */
void nj_ponnet_role(u16 vlan, u8 flow, u8 control);
void nj_ponnet_scan(u16 vlan, u8 flow);	/* a search: discovery only. 0: closed */
/* The VLAN and the flow that are set. False: off */
bool nj_ponnet_get(u16 *vlan, u8 *flow);
/* The bridge, its tables and the routing engine */
void nj_bridge_lock(void);
void nj_bridge_unlock(void);

/* gpon.c. Data GEM ports: rows 0 to 63 of the table. type 0 takes a row out. */
int nj_gpon_data_port(unsigned int row, u16 gem, u8 type);
/* The T-CONT of an Alloc-ID that the OLT assigned, else -1 */
int nj_gpon_tcont(u16 alloc_id);
/* 0 when not in O5. Else a number that changes when the tables of the MAC were cleared */
u32 nj_gpon_ready(void);

#endif
