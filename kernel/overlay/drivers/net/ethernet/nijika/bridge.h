/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef NJ_BRIDGE_H
#define NJ_BRIDGE_H
#include <linux/types.h>
#include <linux/nijika_bridge.h>

/* The number of queues that wait, or an error */
int nj_bridge_set(const struct nj_bridge *want);

/* ponnet.c. The PPPoE client of this unit has this VLAN and flow. 0: none */
void nj_ponnet_role(u16 vlan, u8 flow);

/* gpon.c. Data GEM ports: rows 0 to 63 of the table. type 0 takes a row out. */
int nj_gpon_data_port(unsigned int row, u16 gem, u8 type);
/* The T-CONT of an Alloc-ID that the OLT assigned, else -1 */
int nj_gpon_tcont(u16 alloc_id);
/* 0 when not in O5. Else a number that changes when the tables of the MAC were cleared */
u32 nj_gpon_ready(void);

#endif
